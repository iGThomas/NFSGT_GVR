// ============================================================================
//  GtLobby.cpp  -  the menus' linked-cabinet lobby on a normal network (part of the shim)
//
//  The arcade menus (UniverShell2.exe 2004) find the other cabinets themselves: every second
//  each cabinet broadcasts a 426-byte copy of TRANSACTION\cabinet.gvr (its id, track, car,
//  state) and lists what it hears; the lowest id hosts the race (-server), the others get
//  -join <host's LocalIP>. The broadcast is IPX (socket(AF_IPX=6, SOCK_DGRAM, NSPROTO_IPX)
//  at 0x406073), which Windows no longer has: on a PC the lobby stays silent and every race
//  is single-player. Map: NFSGT_PLAN.md 2026-12-30 "lobby".
//
//  [Multiplayer] Mode in nfsgt_settings.ini:
//    off  (default) as before: no lobby, single-player races
//    lan  the lobby's IPX broadcast becomes a UDP broadcast on the local network
//         (port [Multiplayer] LanPort, default 8513); the race itself links by IP as before
//         (TCP 8511 + UDP 8512 to the host)
//    online  the lobby and the race go through an internet relay ([Multiplayer] Relay, Room):
//         GtOnline.cpp. The menus' socket then only talks to 127.0.0.1.
//  Every message carries a short name block after the menus' 426 bytes ("GTN1" + name), and
//  the menus are always handed exactly 426 bytes.
//  What changes in the menus (only with a mode on, only this build of UniverShell2):
//    * identity: the network card id (0x405320, the sort key that picks the host) is mixed
//      with the PC name and install folder - unique per install, also for two on one PC
//    * received messages carry the SENDER's real address as LocalIP, so -join reaches it
//      (the menus wrote the first address of gethostbyname, often a VPN / VM adapter)
//    * the cabinet checks are off: LocalIP must be 192.168.1.8<cabinet> (0x406970) and
//      two cabinets may not share a number (0x406f47); both raised an error screen
//    * the race command: -playernumber / -clientname follow the id order of the ready
//      cabinets (host 1, then 2, 3 ...), [Multiplayer] PlayerName replaces "Player<n>"
//    * the cabinet number in each message: 1 + the ids heard that are lower (the line-up
//      screen is indexed by it; every PC install says 1)
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void  shim_log(const char* fmt, ...);                               // GtInputShim.cpp
void* patch_import(const char* dll, const char* name, void* hook);  // GtInputShim.cpp
extern char g_root[MAX_PATH];                                        // GtInputShim.cpp

typedef SOCKET (WINAPI* socket_t)(int, int, int);
typedef int    (WINAPI* bind_t)(SOCKET, const sockaddr*, int);
typedef int    (WINAPI* sendto_t)(SOCKET, const char*, int, int, const sockaddr*, int);
typedef int    (WINAPI* recvfrom_t)(SOCKET, char*, int, int, sockaddr*, int*);
typedef int    (WINAPI* closesocket_t)(SOCKET);
static socket_t o_socket; static bind_t o_bind; static sendto_t o_sendto;
static recvfrom_t o_recvfrom; static closesocket_t o_close;

static bool  g_on;                     // a mode is on and this is the known menus build
static bool  g_online;                 // [Multiplayer] Mode = online (relay)
static char  g_ini[MAX_PATH];
static unsigned short g_loopPort;      // online: the menus' socket on 127.0.0.1
bool online_start(const char* ini, unsigned short menusPort);       // GtOnline.cpp
void online_bcast(const char* b, int n);
static SOCKET g_sock = INVALID_SOCKET; // the lobby socket (was IPX)
static unsigned short g_port = 8513;
static char  g_name[24];               // [Multiplayer] PlayerName (or Name)
static char  g_selfId[13];             // our id as the menus use it

// ---- the message (packet_layout: blob [size][id][len][cap][chars]) ----
enum { PKT_LEN = 426, OFF_MAC = 0x10, OFF_PRODUCT = 0x2E, OFF_IP_LEN = 0x40, OFF_IP = 0x48, IP_CAP = 16,
       OFF_VERSION = 0x122, OFF_NETSTATE = 0x146, OFF_NUMBER = 0x19A, NAME_LEN = 20, TRAILER = 4 + NAME_LEN };

// cabinets heard lately: id, state, time (for the race's player numbers)
static CRITICAL_SECTION g_cs;
static struct Peer { char id[13]; int state; DWORD at; char name[NAME_LEN + 1]; int number; } g_peer[8];   // number: its own cabinet number (0x19A)
static bool  g_autoJoin;   // [Debug] AutoJoin
static DWORD g_raceAt;     // when our last linked race started

static void heard(const char* id, int state, const char* name, int number)
{
    EnterCriticalSection(&g_cs);
    DWORD now = GetTickCount();
    int free_ = -1, i;
    for (i = 0; i < 8; ++i) {
        if (g_peer[i].id[0] && strncmp(g_peer[i].id, id, 12) == 0) break;
        if (free_ < 0 && (!g_peer[i].id[0] || now - g_peer[i].at > 10000)) free_ = i;
    }
    if (i == 8) i = free_;
    if (i >= 0) {
        bool fresh = !g_peer[i].id[0] || strncmp(g_peer[i].id, id, 12) != 0;
        memcpy(g_peer[i].id, id, 12); g_peer[i].id[12] = 0;
        bool self = strncmp(id, g_selfId, 12) == 0;
        if (!fresh && (g_peer[i].state != state || g_peer[i].number != number))   // when the line-up shows, for the name overlay
            shim_log("lobby: %s state %d -> %d, cabinet number %d", self ? "this cabinet" : g_peer[i].id, g_peer[i].state, state, number);
        g_peer[i].state = state; g_peer[i].at = now; g_peer[i].number = number;
        char clean[NAME_LEN + 1] = "";                                  // a name from the internet: printable letters only
        if (name) { int k = 0; for (const char* c = name; *c && k < NAME_LEN; ++c) if (*c >= 32 && *c < 127) clean[k++] = *c; clean[k] = 0; name = clean; }
        if (name && strcmp(name, g_peer[i].name)) { lstrcpynA(g_peer[i].name, name, sizeof g_peer[i].name); fresh = true; }
        if (fresh && !self)
            shim_log("lobby: another cabinet %s (id %s%s%s)", g_online ? "online" : "on the network", g_peer[i].id,
                     g_peer[i].name[0] ? ", " : "", g_peer[i].name);
    }
    LeaveCriticalSection(&g_cs);
}

// ---- the socket calls of the menus ----
static SOCKET WINAPI h_socket(int af, int type, int proto)
{
    if (af != 6 || type != SOCK_DGRAM) return o_socket(af, type, proto);   // only the lobby's IPX socket
    SOCKET s = o_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { shim_log("lobby: no UDP socket (%d)", WSAGetLastError()); return s; }
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof yes);   // a second install on this PC shares the port
    g_sock = s;
    return s;
}

static int WINAPI h_bind(SOCKET s, const sockaddr* a, int n)
{
    if (s != g_sock) return o_bind(s, a, n);
    if (g_online) {                                    // only the relay thread talks to this socket
        sockaddr_in lo = { 0 }; lo.sin_family = AF_INET; lo.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int r = o_bind(s, (const sockaddr*)&lo, sizeof lo);
        int ln = sizeof lo; getsockname(s, (sockaddr*)&lo, &ln);
        g_loopPort = ntohs(lo.sin_port);
        if (r == 0) { shim_log("lobby: online mode - the menus' lobby goes through the relay, id %s", g_selfId); online_start(g_ini, g_loopPort); }
        else shim_log("lobby: no local socket (%d) - no lobby", WSAGetLastError());
        return r;
    }
    sockaddr_in in = { 0 };
    in.sin_family = AF_INET; in.sin_port = htons(g_port); in.sin_addr.s_addr = htonl(INADDR_ANY);
    int r = o_bind(s, (const sockaddr*)&in, sizeof in);
    if (r == 0) shim_log("lobby: LAN mode - the menus look for other cabinets on UDP %u (broadcast), id %s", g_port, g_selfId);
    else shim_log("lobby: UDP %u is taken (%d) - no lobby", g_port, WSAGetLastError());
    return r;
}

// Windows sends 255.255.255.255 out of ONE adapter (on a PC with VirtualBox or a VPN often the
// wrong one), so the lobby goes to every adapter's own broadcast address (e.g. 192.168.1.255).
static DWORD g_bcast[16]; static int g_nBcast; static DWORD g_bcastAt;
static void refresh_broadcasts(void)
{
    DWORD now = GetTickCount();
    if (g_nBcast && now - g_bcastAt < 10000) return;
    g_bcastAt = now;
    BYTE buf[16384]; ULONG len = sizeof buf;
    MIB_IPADDRTABLE* t = (MIB_IPADDRTABLE*)buf;
    int n = 0;
    if (GetIpAddrTable(t, &len, FALSE) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries && n < 16; ++i) {
            DWORD a = t->table[i].dwAddr, m = t->table[i].dwMask;
            if (!a || (ntohl(a) >> 24) == 127 || !m) continue;
            g_bcast[n++] = a | ~m;
        }
    if (n != g_nBcast) {
        char list[256] = ""; size_t o = 0;
        for (int i = 0; i < n && o < sizeof list - 20; ++i) { in_addr x; x.s_addr = g_bcast[i]; o += _snprintf(list + o, sizeof list - o, " %s", inet_ntoa(x)); }
        shim_log("lobby: broadcasting on%s", n ? list : " 255.255.255.255 (no adapter list)");
    }
    g_nBcast = n;
}

// This install's cabinet number: 1 + the cabinets heard lately with a lower id. Real cabinets had
// operator-set numbers 1..8; on PCs every install says 1, and the line-up screen (tables indexed by
// cabinet number) then drew all players in slot 1.
static int my_number()
{
    DWORD now = GetTickCount(); int rank = 0;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 8; ++i)
        if (g_peer[i].id[0] && now - g_peer[i].at < 3000 && strncmp(g_peer[i].id, g_selfId, 12) < 0) ++rank;
    LeaveCriticalSection(&g_cs);
    return rank < 8 ? rank + 1 : 8;
}

static int WINAPI h_sendto(SOCKET s, const char* b, int n, int f, const sockaddr* to, int tl)
{
    if (s != g_sock) return o_sendto(s, b, n, f, to, tl);
    if (n >= PKT_LEN && memcmp(b + OFF_PRODUCT, "NFS", 4) == 0) {
        int num = my_number();
        static int said;
        if (num != said) { said = num; shim_log("lobby: cabinet number %d (was %d in the menus)", num, *(int*)(b + OFF_NUMBER)); }
        *(int*)(b + OFF_NUMBER) = num;                                  // the menus' own value too
    }
    char msg[PKT_LEN + TRAILER];
    if (n == PKT_LEN) {                                                 // + the name block
        memcpy(msg, b, PKT_LEN); memcpy(msg + PKT_LEN, "GTN1", 4);
        memset(msg + PKT_LEN + 4, 0, NAME_LEN); memcpy(msg + PKT_LEN + 4, g_name, strlen(g_name));
        b = msg; n = PKT_LEN + TRAILER;
    }
    if (g_online) {
        online_bcast(b, n);
        sockaddr_in me = { 0 }; me.sin_family = AF_INET; me.sin_addr.s_addr = htonl(INADDR_LOOPBACK); me.sin_port = htons(g_loopPort);
        o_sendto(s, b, n, f, (const sockaddr*)&me, sizeof me);          // the menus hear themselves, as on IPX
        return n < PKT_LEN + TRAILER ? n : PKT_LEN;
    }
    refresh_broadcasts();
    sockaddr_in in = { 0 };
    in.sin_family = AF_INET; in.sin_port = htons(g_port);
    int r = -1, ok = 0;
    for (int i = 0; i < (g_nBcast ? g_nBcast : 1); ++i) {
        in.sin_addr.s_addr = g_nBcast ? g_bcast[i] : htonl(INADDR_BROADCAST);
        int k = o_sendto(s, b, n, f, (const sockaddr*)&in, sizeof in);
        if (k >= 0) { r = k; ++ok; }
    }
    static DWORD logged;
    if (!ok && GetTickCount() - logged > 30000) { logged = GetTickCount(); shim_log("lobby: broadcast failed (%d)", WSAGetLastError()); }
    return ok ? (n == PKT_LEN + TRAILER ? PKT_LEN : n) : -1;
}

static int WINAPI h_recvfrom(SOCKET s, char* b, int n, int f, sockaddr* from, int* fl)
{
    if (s != g_sock) return o_recvfrom(s, b, n, f, from, fl);
    sockaddr_in src = { 0 }; int sl = sizeof src;
    char m[1500];                                                       // ours: the menus get 426 bytes, the name stays here
    int r = o_recvfrom(s, m, sizeof m, f, (sockaddr*)&src, &sl);
    if (r >= PKT_LEN && memcmp(m + OFF_PRODUCT, "NFS", 4) == 0) {
        if (!g_online && strncmp(m + OFF_MAC, g_selfId, 12) != 0) {      // LAN: the sender's real address (online: the relay thread wrote it)
            char ip[IP_CAP];
            lstrcpynA(ip, inet_ntoa(src.sin_addr), IP_CAP);
            memset(m + OFF_IP, 0, IP_CAP + 1);
            memcpy(m + OFF_IP, ip, strlen(ip));
            *(DWORD*)(m + OFF_IP_LEN) = (DWORD)strlen(ip);
        }
        char id[13]; memcpy(id, m + OFF_MAC, 12); id[12] = 0;
        char name[NAME_LEN + 1] = "";
        if (r >= PKT_LEN + TRAILER && memcmp(m + PKT_LEN, "GTN1", 4) == 0) { memcpy(name, m + PKT_LEN + 4, NAME_LEN); name[NAME_LEN] = 0; }
        heard(id, *(int*)(m + OFF_NETSTATE), name, *(int*)(m + OFF_NUMBER));
        r = PKT_LEN;
    }
    if (r > 0) memcpy(b, m, r < n ? r : n);
    if (r > n) r = n;
    if (from && fl && *fl >= (int)sizeof(sockaddr_in) && r >= 0) { memcpy(from, &src, sizeof src); *fl = sizeof src; }
    return r;
}

static int WINAPI h_close(SOCKET s)
{
    if (s == g_sock) g_sock = INVALID_SOCKET;
    return o_close(s);
}

// ---- identity: the network card id, made unique per install ----
static void (__cdecl* o_getMac)(char*);
static void __cdecl h_getMac(char* out)
{
    o_getMac(out);                                     // the menus' own: SNMP, "%02x" x 6, or "012345678901"
    char pc[64] = ""; DWORD pn = sizeof pc; GetComputerNameA(pc, &pn);
    unsigned long long h = 1469598103934665603ULL;     // FNV-1a over card id + PC name + install folder
    const char* parts[3] = { out, pc, g_root };
    for (int p = 0; p < 3; ++p) for (const char* c = parts[p]; *c; ++c) { h ^= (unsigned char)*c; h *= 1099511628211ULL; }
    char id[13];
    _snprintf(id, sizeof id, "%012llx", h & 0xFFFFFFFFFFFFULL); id[12] = 0;
    shim_log("lobby: cabinet id %s (network card %s, made unique for this PC and folder)", id, out);
    memcpy(out, id, 13);
    memcpy(g_selfId, id, 13);
}

// ---- in-memory patches of the menus (UniverShell2.exe 2004, checked byte by byte) ----
static bool same(DWORD va, const BYTE* b, size_t n) { return memcmp((const void*)va, b, n) == 0; }
static bool put(DWORD va, const BYTE* b, size_t n)
{
    DWORD old;
    if (!VirtualProtect((void*)va, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)va, b, n);
    VirtualProtect((void*)va, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)va, n);
    return true;
}

static bool patch_menus(void)
{
    static const BYTE ipCheck[]   = { 0x83, 0xEC, 0x10, 0x53, 0x56 };        // 0x406970 sub esp,10 / push ebx / push esi
    static const BYTE numCheck[]  = { 0xA1, 0x74, 0x64, 0x46, 0x00 };        // 0x406f47 mov eax,[466474]
    static const BYTE macCall[]   = { 0xE8 };                                // 0x405a8a call 0x405320
    static const BYTE socketArgs[] = { 0x68, 0xE8, 0x03, 0x00, 0x00, 0x6A, 0x02, 0x6A, 0x06 };  // 0x406062 push 3e8/2/6
    if (!same(0x406062, socketArgs, sizeof socketArgs) || !same(0x406970, ipCheck, sizeof ipCheck) ||
        !same(0x406f47, numCheck, sizeof numCheck) || !same(0x405a8a, macCall, 1) ||
        *(LONG*)0x405a8b != (LONG)(0x405320 - 0x405a8f)) return false;
    static const BYTE ret0[] = { 0x31, 0xC0, 0xC3 };                         // xor eax,eax / ret: "address fine"
    static const BYTE zero[] = { 0x31, 0xC0, 0x90, 0x90, 0x90 };             // xor eax,eax: "no number clash"
    BYTE call[5] = { 0xE8 };
    *(LONG*)(call + 1) = (LONG)((DWORD)h_getMac - 0x405a8f);
    o_getMac = (void (__cdecl*)(char*))0x405320;
    return put(0x406970, ret0, sizeof ret0) && put(0x406f47, zero, sizeof zero) && put(0x405a8a, call, sizeof call);
}

void lobby_attach(const char* ini, bool isShell)
{
    if (!isShell) return;
    InitializeCriticalSection(&g_cs);
    char v[16] = "";
    GetPrivateProfileStringA("Multiplayer", "Mode", "off", v, sizeof v, ini);
    g_online = !_stricmp(v, "online") || !_stricmp(v, "lobby");
    if (_stricmp(v, "lan") != 0 && !g_online) {
        if (_stricmp(v, "off") != 0 && v[0]) shim_log("lobby: [Multiplayer] Mode=%s not known (off, lan, online) - off", v);
        return;
    }
    lstrcpynA(g_ini, ini, sizeof g_ini);
    g_port = (unsigned short)GetPrivateProfileIntA("Multiplayer", "LanPort", 8513, ini);
    GetPrivateProfileStringA("Multiplayer", "PlayerName", "", g_name, sizeof g_name, ini);
    if (!g_name[0]) GetPrivateProfileStringA("Multiplayer", "Name", "", g_name, sizeof g_name, ini);
    g_name[NAME_LEN] = 0;
    for (char* c = g_name; *c; ++c) if (*c == ' ' || *c == '"' || *c == '-') *c = '_';   // one word on the race's command line
    if (!patch_menus()) { shim_log("lobby: this UniverShell2.exe is not the known 2004 build - lobby off"); return; }
    o_socket   = (socket_t)patch_import("ws2_32.dll", "socket", (void*)h_socket);
    o_bind     = (bind_t)patch_import("ws2_32.dll", "bind", (void*)h_bind);
    o_sendto   = (sendto_t)patch_import("ws2_32.dll", "sendto", (void*)h_sendto);
    o_recvfrom = (recvfrom_t)patch_import("ws2_32.dll", "recvfrom", (void*)h_recvfrom);
    o_close    = (closesocket_t)patch_import("ws2_32.dll", "closesocket", (void*)h_close);
    char aj[16] = "";
    GetPrivateProfileStringA("Debug", "AutoJoin", "", aj, sizeof aj, ini);
    g_autoJoin = !_stricmp(aj, "true") || !_stricmp(aj, "on") || !strcmp(aj, "1");
    g_on = o_socket && o_bind && o_sendto && o_recvfrom && o_close;
    shim_log("lobby: [Multiplayer] Mode=%s %s", g_online ? "online" : "lan", g_on ? "on (cabinet checks off, identity per install)" : "FAILED: socket imports not found");
    if (g_on && g_autoJoin) shim_log("lobby: [Debug] AutoJoin - START is pressed while another cabinet waits on the line-up");
}

// The race command the menus build: player numbers and names from the id order of the ready
// cabinets (host = lowest id = 1). Returns true when out holds a changed command.
// [Debug] AutoJoin = true (tests): the menus press START by themselves while another cabinet is
// on the line-up (state 4 / 5), so one person can test a linked race against a second PC.
bool lobby_auto_start()
{
    if (!g_on || !g_autoJoin) return false;
    DWORD now = GetTickCount();
    if (g_raceAt && now - g_raceAt < 240000) return false;      // our race runs: no presses behind it
    bool waiting = false;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 8; ++i)
        if (g_peer[i].id[0] && strncmp(g_peer[i].id, g_selfId, 12) != 0 && now - g_peer[i].at < 3000 &&
            (g_peer[i].state == 4 || g_peer[i].state == 5)) waiting = true;
    LeaveCriticalSection(&g_cs);
    return waiting && (now / 300) % 6 == 0;                      // 0.3 s press every 1.8 s
}

// The line-up for the name overlay (GtOverlay.cpp): the cabinets heard in the last 3 s that are in the
// session (state 4 / 5), each with its own cabinet number and name ("Player<number>" when it has none).
// Returns how many; this cabinet is one of them when the menus are on the line-up.
int lobby_lineup(int* numbers, char (*names)[NAME_LEN + 1], int max, bool* selfIn)
{
    int n = 0; *selfIn = false;
    if (!g_on) return 0;
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 8 && n < max; ++i) {
        const Peer& p = g_peer[i];
        // state 5 = ready: the line-up screen (state 4 = still choosing a car, colour and gearbox)
        if (!p.id[0] || now - p.at > 3000 || p.state != 5 || p.number < 1 || p.number > 8) continue;
        if (strncmp(p.id, g_selfId, 12) == 0) *selfIn = true;
        numbers[n] = p.number;
        if (p.name[0]) lstrcpynA(names[n], p.name, NAME_LEN + 1); else _snprintf(names[n], NAME_LEN + 1, "Player%d", p.number);
        names[n][NAME_LEN] = 0; ++n;
    }
    LeaveCriticalSection(&g_cs);
    for (int i = 1; i < n; ++i)                           // by cabinet number: the line-up's row order
        for (int j = i; j > 0 && numbers[j] < numbers[j - 1]; --j) {
            int t = numbers[j]; numbers[j] = numbers[j - 1]; numbers[j - 1] = t;
            char tn[NAME_LEN + 1]; memcpy(tn, names[j], sizeof tn); memcpy(names[j], names[j - 1], sizeof tn); memcpy(names[j - 1], tn, sizeof tn);
        }
    return n;
}

// This cabinet's own number as it last went out (0 = not heard yet).
int lobby_self_number(void)
{
    int n = 0;
    if (!g_on) return 0;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 8; ++i) if (g_peer[i].id[0] && strncmp(g_peer[i].id, g_selfId, 12) == 0) n = g_peer[i].number;
    LeaveCriticalSection(&g_cs);
    return n;
}

bool lobby_race_command(const char* cmd, char* out, size_t n)
{
    if (!g_on || !cmd || (!strstr(cmd, " -server") && !strstr(cmd, " -join"))) return false;
    EnterCriticalSection(&g_cs);
    DWORD now = GetTickCount();
    int rank = 0, ready = 0;
    for (int i = 0; i < 8; ++i) {
        if (!g_peer[i].id[0] || now - g_peer[i].at > 3000 || g_peer[i].state != 5) continue;
        ++ready;
        if (strncmp(g_peer[i].id, g_selfId, 12) < 0) ++rank;
    }
    LeaveCriticalSection(&g_cs);
    g_raceAt = GetTickCount();
    int number = rank + 1;
    char name[32];
    if (g_name[0]) lstrcpynA(name, g_name, sizeof name); else _snprintf(name, sizeof name, "Player%d", number);
    name[sizeof name - 1] = 0;
    // rebuild: drop the menus' -playernumber / -clientname values, add ours
    char tmp[4096]; size_t o = 0;
    const char* s = cmd;
    while (*s && o + 1 < sizeof tmp) {
        if (*s == ' ' && (_strnicmp(s, " -playernumber ", 15) == 0 || _strnicmp(s, " -clientname ", 13) == 0)) {
            s += (s[2] == 'p' || s[2] == 'P') ? 15 : 13;
            while (*s == ' ') ++s;
            while (*s && *s != ' ') ++s;                       // the old value
            continue;
        }
        tmp[o++] = *s++;
    }
    tmp[o] = 0;
    while (o && tmp[o - 1] == ' ') tmp[--o] = 0;
    _snprintf(out, n, "%s -playernumber %d -clientname %s", tmp, number, name); out[n - 1] = 0;
    shim_log("lobby: race as player %d of %d ready (%s)", number, ready, name);
    return true;
}
