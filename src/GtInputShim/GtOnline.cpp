// ============================================================================
//  GtOnline.cpp  -  the menus' lobby and the linked race over an internet relay (part of the shim)
//
//  [Multiplayer] Mode = online (nfsgt_settings.ini), Relay = host:port, Room = name (empty = public).
//  The relay (a small UDP server) keeps "link rooms" of up to 10 members (NGR1 protocol):
//    9 LINK_HELLO  every second       10 LINK_STATUS  our member number + who is in
//   11 LINK_BCAST  to every other member   12 LINK_DATA  to one member, with a direction byte
//  Lobby: the menus' 426-byte message goes to the room as BCAST and straight back to the menus
//  (they expect to hear themselves, as on IPX). A message from member m reaches the menus with
//  LocalIP = 127.<20+self>.0.<m+1>, so the race command "-join" points at a local stand-in.
//  Race: the joining race talks TCP 8511 (join) and UDP 8512 (race) to that stand-in; this
//  thread carries both in DATA to the host member. There a socket per remote player
//  (127.0.0.<m+2>) talks to the host's race on 127.0.0.1. TCP travels in a "pipe": byte
//  numbers, acknowledgements and repeats after 250 ms, because relay messages can get lost.
//  Frames inside DATA: 0 + UDP packet, or 1 + flags, connection, seq, ack + bytes (flag 2 = end).
//  The thread lives in the menus, which stay open behind the race, so hellos go on during it.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

void shim_log(const char* fmt, ...);                                // GtInputShim.cpp

enum { T_LINK_HELLO = 9, T_LINK_STATUS = 10, T_LINK_BCAST = 11, T_LINK_DATA = 12, T_ERROR = 5, T_BYE = 6 };
enum { DIR_TO_HOST = 1, DIR_TO_GUEST = 2 };
static const unsigned char kMagic[4] = { 'N', 'G', 'R', '1' };
static const int kMembers = 10, kRoomLen = 16, kHelloLen = 128, kVersion = 1;
static const unsigned short kTcpPort = 8511, kUdpPort = 8512, kDefaultRelayPort = 22600;
enum { PKT_LEN = 426, OFF_PRODUCT = 0x2E, OFF_IP_LEN = 0x40, OFF_IP = 0x48, IP_CAP = 16 };

static CRITICAL_SECTION g_ocs;
static bool   g_started;
static SOCKET g_relay = INVALID_SOCKET;
static sockaddr_in g_relayAddr;
static volatile int g_self = -1;                 // our member number, -1 = not in a room
static unsigned g_mask;                          // members in the room
static unsigned short g_menusPort;               // the menus' lobby socket on 127.0.0.1
static char   g_relayText[128], g_roomKey[kRoomLen];

// ---------------------------------------------------------------- small helpers
static SOCKET udp_bound(unsigned long ipHost, unsigned short port)
{
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(ipHost); a.sin_port = htons(port);
    if (bind(s, (sockaddr*)&a, sizeof a) != 0) { closesocket(s); return INVALID_SOCKET; }
    BOOL off = FALSE; DWORD nb = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &nb, NULL, NULL);   // a closed race port must not end the socket
    return s;
}
static sockaddr_in at(unsigned long ipHost, unsigned short port)
{
    sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(ipHost); a.sin_port = htons(port); return a;
}
static unsigned long stand_in(int self, int member) { return 0x7F000000u | ((20u + self) << 16) | (unsigned)(member + 1); }   // 127.<20+self>.0.<m+1>

static unsigned long g_up, g_down, g_upRace, g_downRace;
static void send_relay(int type, const void* p, int n)
{
    static unsigned char b[8200];
    if (g_relay == INVALID_SOCKET || n > 8000) return;
    memcpy(b, kMagic, 4); b[4] = (unsigned char)type; if (n) memcpy(b + 5, p, n);
    sendto(g_relay, (const char*)b, n + 5, 0, (sockaddr*)&g_relayAddr, sizeof g_relayAddr);
    ++g_up;
}
static void send_data(int dst, int dir, const unsigned char* p, int n)
{
    unsigned char b[4200];
    if (n > 4000) return;
    b[0] = (unsigned char)dst; b[1] = (unsigned char)dir; memcpy(b + 2, p, n);
    send_relay(T_LINK_DATA, b, n + 2); ++g_upRace;
}

// ---------------------------------------------------------------- the TCP pipe
struct Pipe {
    SOCKET s; bool active, heard, fin, peerFin, ackDue; unsigned char conn;
    unsigned una, sent, rcv; unsigned char* out; unsigned outLen; DWORD prog, rs; int dup, resent;
};
static const unsigned kOutCap = 64 * 1024;
static Pipe g_toHost[kMembers];                  // guest side: our race -> host member h
static Pipe g_fromGuest[kMembers];               // host side: guest member g -> our race

static void pipe_reset(Pipe& p)
{
    if (p.s != INVALID_SOCKET && p.s != 0) closesocket(p.s);
    unsigned char* keep = p.out; memset(&p, 0, sizeof p); p.s = INVALID_SOCKET; p.out = keep;
    if (!p.out) p.out = (unsigned char*)malloc(kOutCap);
}
static void pipe_open(Pipe& p, SOCKET s, unsigned char conn) { pipe_reset(p); p.s = s; p.conn = conn; p.active = true; p.prog = GetTickCount(); }

static void pipe_send(Pipe& p, int member, int dir, unsigned char flags, unsigned seq, const unsigned char* d, int n)
{
    unsigned char b[1100];
    b[0] = 1; b[1] = flags; b[2] = p.conn; memcpy(b + 3, &seq, 4); memcpy(b + 7, &p.rcv, 4); if (n) memcpy(b + 11, d, n);
    send_data(member, dir, b, 11 + n); p.ackDue = false;
}
static void pipe_pump(Pipe& p, int member, int dir, bool host)
{
    if (!p.active) return;
    DWORD now = GetTickCount();
    unsigned total = p.una + p.outLen + (p.fin ? 1 : 0);
    // repeat: nothing new confirmed for 250 ms, or the other side keeps asking for the same byte.
    // A guest also repeats its opening until the host side answers (the host's race may still load).
    if (p.sent > p.una || (!host && !p.heard))
        if (now - p.prog > 250 || (p.dup >= 3 && now - p.rs > 250)) {
            if (p.sent > p.una) { ++p.resent; p.rs = now; }
            p.sent = p.una; p.prog = now; p.dup = 0;
            if (!p.outLen && !p.fin) pipe_send(p, member, dir, 0, p.una, NULL, 0);
        }
    while (p.sent < total && p.sent - p.una < 24000) {
        unsigned off = p.sent - p.una;
        int n = (int)(p.outLen > off ? p.outLen - off : 0); if (n > 1000) n = 1000;
        bool end = p.fin && off + n == p.outLen;
        if (p.sent == p.una) p.prog = now;
        pipe_send(p, member, dir, end ? 2 : 0, p.sent, p.out + off, n);
        p.sent += n + (end ? 1 : 0);
        if (!n && !end) break;
    }
    if (p.ackDue) pipe_send(p, member, dir, 0, p.sent, NULL, 0);
}
// A frame from the other side. host = we are the race host (the pipe connects to our race).
static void pipe_rx(Pipe& p, int member, int dirBack, bool host, const unsigned char* b, int n)
{
    if (n < 11) return;
    unsigned seq, ack; memcpy(&seq, b + 3, 4); memcpy(&ack, b + 7, 4);
    unsigned char conn = b[2];
    if (host && (!p.active || (conn != p.conn && (unsigned char)(conn - p.conn) < 128))) {
        if (seq) return;                                               // only an opening starts a connection
        SOCKET c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in me = at(0x7F000002u + member, 0), to = at(0x7F000001u, kTcpPort);
        bind(c, (sockaddr*)&me, sizeof me);
        if (connect(c, (sockaddr*)&to, sizeof to)) { closesocket(c); return; }   // our race still loads: the guest asks again
        BOOL nd = TRUE; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nd, sizeof nd);
        pipe_open(p, c, conn); p.ackDue = true;
        shim_log("online: player %d joins our race (connection %d)", member + 1, conn);
    }
    if (!p.active || conn != p.conn) return;
    p.heard = true;
    if (ack > p.una && ack <= p.sent) {
        unsigned k = ack - p.una; if (k > p.outLen) k = p.outLen;
        memmove(p.out, p.out + k, p.outLen - k); p.outLen -= k; p.una = ack; p.prog = GetTickCount(); p.dup = 0;
    } else if (ack == p.una && p.sent > p.una && n == 11) ++p.dup;
    int len = n - 11; bool end = (b[1] & 2) != 0;
    if (len || end) {
        p.ackDue = true;
        if (seq == p.rcv && !p.peerFin) {
            for (int o = 0; o < len; ) { int k = send(p.s, (const char*)b + 11 + o, len - o, 0); if (k <= 0) break; o += k; }
            p.rcv += len;
            if (end) { ++p.rcv; p.peerFin = true; shutdown(p.s, SD_SEND); }
        }
    }
    (void)dirBack;
}

// ---------------------------------------------------------------- race sockets
static SOCKET g_lisTcp[kMembers], g_lisUdp[kMembers];   // guest side: stand-in for host member i
static sockaddr_in g_raceUdp[kMembers]; static bool g_haveRaceUdp[kMembers];
static SOCKET g_hostUdp[kMembers];                       // host side: remote player i -> our race

static void close_sock(SOCKET& s) { if (s != INVALID_SOCKET) { closesocket(s); s = INVALID_SOCKET; } }

static void open_stand_ins(int self)
{
    for (int i = 0; i < kMembers; ++i) {
        bool want = self >= 0 && i != self && ((g_mask >> i) & 1);
        if (want && g_lisTcp[i] == INVALID_SOCKET) {
            unsigned long ip = stand_in(self, i);
            g_lisUdp[i] = udp_bound(ip, kUdpPort);
            SOCKET t = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in a = at(ip, kTcpPort);
            if (t != INVALID_SOCKET && (bind(t, (sockaddr*)&a, sizeof a) || listen(t, 4))) { closesocket(t); t = INVALID_SOCKET; }
            g_lisTcp[i] = t;
            if (t == INVALID_SOCKET || g_lisUdp[i] == INVALID_SOCKET)
                shim_log("online: cannot open the stand-in 127.%d.0.%d for player %d (%d)", 20 + self, i + 1, i + 1, WSAGetLastError());
        } else if (!want && g_lisTcp[i] != INVALID_SOCKET) {
            close_sock(g_lisTcp[i]); close_sock(g_lisUdp[i]); g_haveRaceUdp[i] = false;
            if (g_toHost[i].active) pipe_reset(g_toHost[i]);
        }
        if (!((g_mask >> i) & 1)) { close_sock(g_hostUdp[i]); if (g_fromGuest[i].active) pipe_reset(g_fromGuest[i]); }
    }
}

static void race_from_net(int src, int dir, const unsigned char* p, int n)
{
    if (src < 0 || src >= kMembers || n < 1) return;
    ++g_downRace;
    if (dir == DIR_TO_HOST) {                                  // a remote player's race -> our race (we host)
        if (p[0] == 0) {
            if (g_hostUdp[src] == INVALID_SOCKET) {
                g_hostUdp[src] = udp_bound(0x7F000002u + src, 0);
                shim_log("online: race data from player %d (we host)", src + 1);
            }
            sockaddr_in race = at(0x7F000001u, kUdpPort);
            if (g_hostUdp[src] != INVALID_SOCKET) sendto(g_hostUdp[src], (const char*)p + 1, n - 1, 0, (sockaddr*)&race, sizeof race);
        } else if (p[0] == 1) pipe_rx(g_fromGuest[src], src, DIR_TO_GUEST, true, p, n);
    } else if (dir == DIR_TO_GUEST) {                          // the host's race -> our race
        if (p[0] == 0) {
            if (g_lisUdp[src] != INVALID_SOCKET && g_haveRaceUdp[src])
                sendto(g_lisUdp[src], (const char*)p + 1, n - 1, 0, (sockaddr*)&g_raceUdp[src], sizeof(sockaddr_in));
        } else if (p[0] == 1) pipe_rx(g_toHost[src], src, DIR_TO_HOST, false, p, n);
    }
}

// ---------------------------------------------------------------- lobby
static void lobby_to_menus(SOCKET loop, int src, const char* b, int n)
{
    if (n < PKT_LEN || memcmp(b + OFF_PRODUCT, "NFS", 4) != 0 || g_self < 0 || !g_menusPort) return;
    char m[1500]; if (n > (int)sizeof m) n = sizeof m;
    memcpy(m, b, n);
    in_addr x; x.s_addr = htonl(stand_in(g_self, src));
    char ip[IP_CAP]; lstrcpynA(ip, inet_ntoa(x), IP_CAP);
    memset(m + OFF_IP, 0, IP_CAP + 1); memcpy(m + OFF_IP, ip, strlen(ip)); *(DWORD*)(m + OFF_IP_LEN) = (DWORD)strlen(ip);
    sockaddr_in to = at(0x7F000001u, g_menusPort);
    sendto(loop, m, n, 0, (sockaddr*)&to, sizeof to);
}

void online_bcast(const char* b, int n)
{
    if (g_self < 0) return;
    EnterCriticalSection(&g_ocs); send_relay(T_LINK_BCAST, b, n); LeaveCriticalSection(&g_ocs);
}
bool online_linked() { return g_self >= 0; }

// ---------------------------------------------------------------- the thread
static DWORD WINAPI net_thread(LPVOID)
{
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    char host[128]; lstrcpynA(host, g_relayText, sizeof host);
    char port[16]; _snprintf(port, sizeof port, "%u", kDefaultRelayPort);
    char* colon = strrchr(host, ':');
    if (colon) { *colon = 0; lstrcpynA(port, colon + 1, sizeof port); }
    for (int i = 0; i < kMembers; ++i) {
        g_lisTcp[i] = g_lisUdp[i] = g_hostUdp[i] = INVALID_SOCKET;
        pipe_reset(g_toHost[i]); pipe_reset(g_fromGuest[i]);
    }
    SOCKET loop = udp_bound(0x7F000001u, 0);                   // hands relay messages to the menus' socket
    // the relay socket is never bound by hand: the first hello picks a port, as any outgoing UDP does,
    // so Windows has no listening port to ask the firewall about
    SOCKET rs = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    { BOOL off = FALSE; DWORD nb = 0; WSAIoctl(rs, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &nb, NULL, NULL); }
    bool resolved = false; int fails = 0;
    DWORD lastResolve = 0, lastHello = 0, lastStatus = 0, lastStat = 0, helloGap = 1000;
    static char buf[8200];
    for (;;) {
        DWORD now = GetTickCount();
        if (!resolved && (!lastResolve || now - lastResolve > (fails < 6 ? 10000u : 60000u))) {
            lastResolve = now;
            addrinfo hints = { 0 }, *res = NULL;
            hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(host, port, &hints, &res) == 0 && res) {
                EnterCriticalSection(&g_ocs);
                g_relayAddr = *(sockaddr_in*)res->ai_addr; g_relay = rs;
                LeaveCriticalSection(&g_ocs);
                freeaddrinfo(res); resolved = rs != INVALID_SOCKET; fails = 0;
                shim_log("online: relay %s = %s:%u, room '%s'", g_relayText, inet_ntoa(g_relayAddr.sin_addr), ntohs(g_relayAddr.sin_port), g_roomKey);
            } else if (++fails <= 3 || fails % 10 == 0)
                shim_log("online: cannot find the relay '%s' (try %d, then every %d s)", g_relayText, fails, fails < 6 ? 10 : 60);
        }
        if (!resolved) { Sleep(200); continue; }
        // hello every second while in the room; without answers slower and slower (at most every 30 s)
        if (now - lastHello >= helloGap) {
            unsigned char h[kHelloLen - 5] = { 0 };
            h[0] = kVersion; memcpy(h + 1, g_roomKey, strlen(g_roomKey));
            EnterCriticalSection(&g_ocs); send_relay(T_LINK_HELLO, h, sizeof h); LeaveCriticalSection(&g_ocs);
            lastHello = now;
            if (g_self < 0 && (!lastStatus || now - lastStatus > 5000)) { helloGap = helloGap < 30000 ? helloGap * 2 : 30000; }
        }
        if (g_self >= 0 && now - lastStatus > 5000) {
            shim_log("online: no answer from the relay - offline (asking again)");
            EnterCriticalSection(&g_ocs); g_self = -1; g_mask = 0; LeaveCriticalSection(&g_ocs);
            open_stand_ins(-1);
        }
        bool racing = false;
        for (int i = 0; i < kMembers; ++i) if (g_toHost[i].active || g_fromGuest[i].active || g_hostUdp[i] != INVALID_SOCKET) racing = true;
        if (racing && now - lastStat > 10000) {
            lastStat = now;
            shim_log("online: traffic - relay out %lu in %lu, race out %lu in %lu", g_up, g_down, g_upRace, g_downRace);
        }

        fd_set rd; FD_ZERO(&rd); FD_SET(rs, &rd);
        for (int i = 0; i < kMembers; ++i) {
            if (g_lisTcp[i] != INVALID_SOCKET) FD_SET(g_lisTcp[i], &rd);
            if (g_lisUdp[i] != INVALID_SOCKET) FD_SET(g_lisUdp[i], &rd);
            if (g_hostUdp[i] != INVALID_SOCKET) FD_SET(g_hostUdp[i], &rd);
            Pipe* ps[2] = { &g_toHost[i], &g_fromGuest[i] };
            for (int k = 0; k < 2; ++k) if (ps[k]->active && !ps[k]->fin && ps[k]->outLen < kOutCap - 4096) FD_SET(ps[k]->s, &rd);
        }
        timeval tv = { 0, 10 * 1000 };
        int ready = select(0, &rd, NULL, NULL, &tv);
        if (ready > 0) {
            if (FD_ISSET(rs, &rd)) {
                int n = recvfrom(rs, buf, sizeof buf, 0, NULL, NULL);
                if (n >= 5 && memcmp(buf, kMagic, 4) == 0) {
                    ++g_down;
                    unsigned char t = (unsigned char)buf[4];
                    if (t == T_LINK_STATUS && n >= 8) {
                        lastStatus = now; helloGap = 1000;
                        int self = (unsigned char)buf[5]; unsigned mask = (unsigned char)buf[6] | ((unsigned char)buf[7] << 8);
                        EnterCriticalSection(&g_ocs);
                        if (self != g_self) shim_log("online: in room '%s' as member %d", g_roomKey, self + 1);
                        for (int i = 0; i < kMembers; ++i)
                            if (i != self && ((mask ^ g_mask) >> i & 1)) shim_log("online: member %d %s", i + 1, (mask >> i & 1) ? "came in" : "left");
                        if (self != g_self) for (int i = 0; i < kMembers; ++i) { close_sock(g_lisTcp[i]); close_sock(g_lisUdp[i]); }
                        g_self = self; g_mask = mask;
                        LeaveCriticalSection(&g_ocs);
                        open_stand_ins(self);
                    } else if (t == T_LINK_BCAST && n >= 6) {
                        lobby_to_menus(loop, (unsigned char)buf[5], buf + 6, n - 6);
                    } else if (t == T_LINK_DATA && n >= 8) {
                        race_from_net((unsigned char)buf[5], (unsigned char)buf[6], (const unsigned char*)buf + 7, n - 7);
                    } else if (t == T_ERROR && n >= 6) {
                        static DWORD said; if (now - said > 30000) { said = now; shim_log("online: the relay refused (code %d: %.40s)", (unsigned char)buf[5], buf + 6); }
                        helloGap = 30000;
                    }
                }
            }
            for (int i = 0; i < kMembers; ++i) {
                if (g_lisTcp[i] != INVALID_SOCKET && FD_ISSET(g_lisTcp[i], &rd)) {   // our race connects to host i
                    SOCKET c = accept(g_lisTcp[i], NULL, NULL);
                    if (c != INVALID_SOCKET) {
                        BOOL nd = TRUE; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nd, sizeof nd);
                        pipe_open(g_toHost[i], c, (unsigned char)(g_toHost[i].conn + 1 ? g_toHost[i].conn + 1 : 1));
                        pipe_send(g_toHost[i], i, DIR_TO_HOST, 0, 0, NULL, 0);
                        static int said; if (said++ < 3) shim_log("online: our race joins player %d's race", i + 1);
                    }
                }
                if (g_lisUdp[i] != INVALID_SOCKET && FD_ISSET(g_lisUdp[i], &rd)) {   // our race -> host i
                    sockaddr_in from; int fl = sizeof from;
                    unsigned char b[4100]; b[0] = 0;
                    int n = recvfrom(g_lisUdp[i], (char*)b + 1, 4000, 0, (sockaddr*)&from, &fl);
                    if (n > 0) { g_raceUdp[i] = from; g_haveRaceUdp[i] = true; send_data(i, DIR_TO_HOST, b, n + 1); }
                }
                if (g_hostUdp[i] != INVALID_SOCKET && FD_ISSET(g_hostUdp[i], &rd)) { // our race (host) -> player i
                    unsigned char b[4100]; b[0] = 0;
                    int n = recvfrom(g_hostUdp[i], (char*)b + 1, 4000, 0, NULL, NULL);
                    if (n > 0) send_data(i, DIR_TO_GUEST, b, n + 1);
                }
                Pipe* ps[2] = { &g_toHost[i], &g_fromGuest[i] };
                for (int k = 0; k < 2; ++k) {
                    Pipe& p = *ps[k];
                    if (p.active && !p.fin && FD_ISSET(p.s, &rd)) {
                        int room = (int)(kOutCap - p.outLen); if (room > 4096) room = 4096;
                        int n = recv(p.s, (char*)p.out + p.outLen, room, 0);
                        if (n > 0) p.outLen += n; else p.fin = true;
                    }
                }
            }
        }
        for (int i = 0; i < kMembers; ++i) {
            pipe_pump(g_toHost[i], i, DIR_TO_HOST, false);
            pipe_pump(g_fromGuest[i], i, DIR_TO_GUEST, true);
        }
    }
}

// Called from the menus' first lobby socket call (never under the loader lock).
bool online_start(const char* ini, unsigned short menusPort)
{
    g_menusPort = menusPort;
    if (g_started) return true;
    InitializeCriticalSection(&g_ocs);
    GetPrivateProfileStringA("Multiplayer", "Relay", "arcade.furioussteel.net:22600", g_relayText, sizeof g_relayText, ini);
    char room[64] = ""; GetPrivateProfileStringA("Multiplayer", "Room", "", room, sizeof room, ini);
    // the room on the relay: "gt-" + the name (letters, digits, - and _; at most 15 in all)
    char key[kRoomLen] = "gt-"; int k = 3;
    for (char* c = room; *c && k < kRoomLen - 1; ++c) {
        char ch = (char)tolower((unsigned char)*c);
        if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') key[k++] = ch;
    }
    if (k == 3) { strcpy(key + 3, "public"); k = 9; }
    key[k] = 0; memcpy(g_roomKey, key, kRoomLen);
    if (!g_relayText[0]) { shim_log("online: [Multiplayer] Relay is empty - online off"); return false; }
    g_started = true;
    HANDLE h = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    shim_log("online: starting - relay %s, room %s", g_relayText, g_roomKey);
    return h != NULL;
}
