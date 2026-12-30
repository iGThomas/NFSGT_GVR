// ============================================================================
//  GtNet.cpp  -  the race's network play, observed (part of the GVRInputRaw.dll shim)
//
//  NFSHP2.exe has HP2's own network game: TCP (port 8511) and UDP (8512) through WS2_32,
//  imported by ordinal. Developer switches in nfsgt_settings.ini [Debug] (race only):
//    Net = true         every socket / bind / listen / accept / connect, and the first packet
//                       to and from each address, in the shim log ("net:" lines).
//    SecondRace = true  a second race may run on this PC (its one-instance mutex
//                       "hp2.exe_RUNNING_MUTEX" gets the process id appended), for tests on
//                       one PC. Never for players.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>

void shim_log(const char* fmt, ...);                               // GtInputShim.cpp
void* patch_import(const char* dll, const char* name, void* hook);  // GtInputShim.cpp

static bool on(const char* ini, const char* key)
{
    char v[16] = "";
    GetPrivateProfileStringA("Debug", key, "", v, sizeof v, ini);
    return _stricmp(v, "true") == 0 || _stricmp(v, "on") == 0 || strcmp(v, "1") == 0;
}

static void addr_text(const sockaddr* a, int len, char* out, size_t n)
{
    if (!a || len < (int)sizeof(sockaddr_in) || a->sa_family != AF_INET) { _snprintf(out, n, "?"); out[n - 1] = 0; return; }
    const sockaddr_in* s = (const sockaddr_in*)a;
    const BYTE* ip = (const BYTE*)&s->sin_addr;
    _snprintf(out, n, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], ntohs(s->sin_port));
    out[n - 1] = 0;
}

// the first packet per address and direction (a small table is enough for a test)
static struct { DWORD key; bool out; } g_seen[64];
static int g_nSeen;
static CRITICAL_SECTION g_ncs;
static bool g_keepActive;                  // [Debug] SecondRace: the race ignores losing the focus
static bool first_time(const sockaddr* a, int len, bool out)
{
    if (!a || len < (int)sizeof(sockaddr_in)) return false;
    const sockaddr_in* s = (const sockaddr_in*)a;
    DWORD key = s->sin_addr.s_addr ^ ((DWORD)s->sin_port << 16) ^ s->sin_port;
    bool fresh = true;
    EnterCriticalSection(&g_ncs);
    for (int i = 0; i < g_nSeen; ++i) if (g_seen[i].key == key && g_seen[i].out == out) fresh = false;
    if (fresh && g_nSeen < 64) { g_seen[g_nSeen].key = key; g_seen[g_nSeen].out = out; ++g_nSeen; }
    LeaveCriticalSection(&g_ncs);
    return fresh;
}

typedef SOCKET (WINAPI* socket_t)(int, int, int);
typedef int    (WINAPI* bind_t)(SOCKET, const sockaddr*, int);
typedef int    (WINAPI* listen_t)(SOCKET, int);
typedef SOCKET (WINAPI* accept_t)(SOCKET, sockaddr*, int*);
typedef int    (WINAPI* connect_t)(SOCKET, const sockaddr*, int);
typedef int    (WINAPI* sendto_t)(SOCKET, const char*, int, int, const sockaddr*, int);
typedef int    (WINAPI* recvfrom_t)(SOCKET, char*, int, int, sockaddr*, int*);
typedef int    (WINAPI* send_t)(SOCKET, const char*, int, int);
typedef int    (WINAPI* recv_t)(SOCKET, char*, int, int);
typedef HANDLE (WINAPI* CreateMutexA_t)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static socket_t o_socket; static bind_t o_bind; static listen_t o_listen; static accept_t o_accept;
static connect_t o_connect; static sendto_t o_sendto; static recvfrom_t o_recvfrom;
static CreateMutexA_t o_createMutex;
static send_t o_send; static recv_t o_recv;
typedef VOID (WINAPI* ExitProcess_t)(UINT);
static ExitProcess_t o_exitProcess;

// Why does a race end? The chain of NFSHP2.exe return addresses that led to ExitProcess.
static VOID WINAPI h_exitProcess(UINT code)
{
    void* frames[48];
    USHORT n = RtlCaptureStackBackTrace(1, 48, frames, NULL);
    char line[600] = ""; int len = 0;
    for (USHORT i = 0; i < n && len < 560; ++i) {
        DWORD a = (DWORD)frames[i];
        if (a >= 0x400000 && a < 0x700000) len += _snprintf(line + len, sizeof line - len, " %08lx", a);
    }
    shim_log("net: ExitProcess(%u) called from:%s", code, line);
    // without frame pointers the chain stops early: also every stack value that points into the
    // race's code (return addresses and some noise), nearest first
    DWORD* sp = (DWORD*)&code; len = 0; line[0] = 0;
    MEMORY_BASIC_INFORMATION mi;
    if (VirtualQuery(sp, &mi, sizeof mi)) {
        DWORD* end = (DWORD*)((BYTE*)mi.BaseAddress + mi.RegionSize);
        for (DWORD* q = sp; q < end && len < 560; ++q)
            if (*q >= 0x401000 && *q < 0x648000) len += _snprintf(line + len, sizeof line - len, " %08lx", *q);
    }
    shim_log("net:   stack:%s", line);
    o_exitProcess(code);
}

// TCP: the first 12 messages each way, with their first bytes (a test needs only the handshake)
static void tcp_log(const char* dir, SOCKET s, const char* b, int n)
{
    // join steps, always logged: refused (0x10), challenge (0x11), answer (0x20)
    if (n >= 21 && memcmp(b, "PKTZ", 4) == 0 && (b[20] == 0x10 || b[20] == 0x11 || b[20] == 0x20))
        shim_log("net: join step %s 0x%02x (%s)", dir, (BYTE)b[20],
                 b[20] == 0x10 ? "join refused" : b[20] == 0x11 ? "host's challenge" : "guest's answer: joined");
    static volatile LONG count[2];
    LONG c = InterlockedIncrement(&count[dir[0] == 's' ? 0 : 1]);
    if (c > 12 || n <= 0) return;
    char hex[3 * 200 + 1] = ""; int k = n < 200 ? n : 200;
    for (int i = 0; i < k; ++i) _snprintf(hex + 3 * i, 4, "%02x ", (BYTE)b[i]);
    char txt[201] = ""; for (int i = 0; i < k; ++i) txt[i] = b[i] >= 32 && b[i] < 127 ? b[i] : '.'; txt[k] = 0;
    shim_log("net: TCP %s %u: %d bytes: %s|%s", dir, (unsigned)s, n, hex, txt);
}
static void stack_scan(const char* what, void* from)
{
    DWORD* sp = (DWORD*)from; char line[600] = ""; int len = 0;
    MEMORY_BASIC_INFORMATION mi;
    if (VirtualQuery(sp, &mi, sizeof mi)) {
        DWORD* end = (DWORD*)((BYTE*)mi.BaseAddress + mi.RegionSize);
        for (DWORD* q = sp; q < end && len < 560; ++q)
            if (*q >= 0x401000 && *q < 0x648000) len += _snprintf(line + len, sizeof line - len, " %08lx", *q);
    }
    shim_log("net:   %s from:%s", what, line);
}
static int WINAPI h_send(SOCKET s, const char* b, int n, int f)
{
    int r = o_send(s, b, n, f); tcp_log("send", s, b, n);
    if (n >= 21 && memcmp(b, "PKTZ", 4) == 0 && (b[20] == 0x05 || b[20] == 0x10)) {   // client removed / disconnected
        char what[48]; _snprintf(what, sizeof what, "message 0x%02x sent", (BYTE)b[20]); what[47] = 0;
        stack_scan(what, &s);
    }
    return r;
}
static int WINAPI h_recv(SOCKET s, char* b, int n, int f) { int r = o_recv(s, b, n, f); if (r > 0) tcp_log("recv", s, b, r); else if (r == 0) shim_log("net: TCP %u closed by the other side", (unsigned)s); return r; }

static SOCKET WINAPI h_socket(int af, int type, int proto)
{
    SOCKET s = o_socket(af, type, proto);
    shim_log("net: socket(af %d, %s, proto %d) -> %u", af, type == SOCK_STREAM ? "TCP" : type == SOCK_DGRAM ? "UDP" : "other", proto, (unsigned)s);
    return s;
}
static int WINAPI h_bind(SOCKET s, const sockaddr* a, int len)
{
    int r = o_bind(s, a, len); char t[32]; addr_text(a, len, t, sizeof t);
    shim_log("net: bind(%u, %s) -> %d%s", (unsigned)s, t, r, r ? " (error)" : "");
    if (r) shim_log("net:   error %d", WSAGetLastError());
    return r;
}
static int WINAPI h_listen(SOCKET s, int n)
{
    int r = o_listen(s, n);
    shim_log("net: listen(%u) -> %d", (unsigned)s, r);
    return r;
}
static SOCKET WINAPI h_accept(SOCKET s, sockaddr* a, int* len)
{
    SOCKET r = o_accept(s, a, len);
    if (r != INVALID_SOCKET) { char t[32]; addr_text(a, len ? *len : 0, t, sizeof t); shim_log("net: accept(%u) <- %s = %u", (unsigned)s, t, (unsigned)r); }
    return r;
}
static int WINAPI h_connect(SOCKET s, const sockaddr* a, int len)
{
    int r = o_connect(s, a, len); char t[32]; addr_text(a, len, t, sizeof t);
    shim_log("net: connect(%u, %s) -> %d (error %d)", (unsigned)s, t, r, r ? WSAGetLastError() : 0);
    return r;
}
// UDP traffic per 2 s: packets sent / received (and the last address each way)
static volatile LONG g_out, g_in; static DWORD g_statT; static char g_lastTo[32], g_lastFrom[32];
static void udp_stats(void)
{
    DWORD now = GetTickCount();
    if (!g_statT) g_statT = now;
    if (now - g_statT < 2000) return;
    g_statT = now;
    LONG o = InterlockedExchange(&g_out, 0), i = InterlockedExchange(&g_in, 0);
    shim_log("net: UDP last 2 s: %ld sent (to %s), %ld received (from %s)", o, g_lastTo, i, g_lastFrom);
}
static int WINAPI h_sendto(SOCKET s, const char* b, int n, int f, const sockaddr* a, int len)
{
    int r = o_sendto(s, b, n, f, a, len);
    InterlockedIncrement(&g_out); addr_text(a, len, g_lastTo, sizeof g_lastTo); udp_stats();
    if (first_time(a, len, true)) { char t[32]; addr_text(a, len, t, sizeof t); shim_log("net: first UDP to %s (%d bytes, socket %u) -> %d", t, n, (unsigned)s, r); }
    return r;
}
static int WINAPI h_recvfrom(SOCKET s, char* b, int n, int f, sockaddr* a, int* len)
{
    int r = o_recvfrom(s, b, n, f, a, len);
    if (r > 0) { InterlockedIncrement(&g_in); addr_text(a, len ? *len : 0, g_lastFrom, sizeof g_lastFrom); }
    udp_stats();
    if (r > 0 && first_time(a, len ? *len : 0, false)) { char t[32]; addr_text(a, len ? *len : 0, t, sizeof t); shim_log("net: first UDP from %s (%d bytes, socket %u)", t, r, (unsigned)s); }
    return r;
}
static HANDLE WINAPI h_createMutex(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name)
{
    if (name && strcmp(name, "hp2.exe_RUNNING_MUTEX") == 0) {
        char n2[64]; _snprintf(n2, sizeof n2, "%s_%lu", name, GetCurrentProcessId()); n2[63] = 0;
        shim_log("net: second race allowed ([Debug] SecondRace) - mutex %s", n2);
        return o_createMutex(sa, own, n2);
    }
    return o_createMutex(sa, own, name);
}

// Race only, from attach() (GtInputShim.cpp).
void net_attach(const char* ini)
{
    InitializeCriticalSection(&g_ncs);
    extern bool g_logPid;
    if (on(ini, "SecondRace")) g_logPid = g_keepActive = true;
    if (on(ini, "SecondRace"))
        o_createMutex = (CreateMutexA_t)patch_import("kernel32.dll", "CreateMutexA", (void*)h_createMutex);
    if (!on(ini, "Net")) return;
    o_socket   = (socket_t)patch_import("WS2_32.dll", "socket", (void*)h_socket);
    o_bind     = (bind_t)patch_import("WS2_32.dll", "bind", (void*)h_bind);
    o_listen   = (listen_t)patch_import("WS2_32.dll", "listen", (void*)h_listen);
    o_accept   = (accept_t)patch_import("WS2_32.dll", "accept", (void*)h_accept);
    o_connect  = (connect_t)patch_import("WS2_32.dll", "connect", (void*)h_connect);
    o_sendto   = (sendto_t)patch_import("WS2_32.dll", "sendto", (void*)h_sendto);
    o_recvfrom = (recvfrom_t)patch_import("WS2_32.dll", "recvfrom", (void*)h_recvfrom);
    o_send     = (send_t)patch_import("WS2_32.dll", "send", (void*)h_send);
    o_exitProcess = (ExitProcess_t)patch_import("kernel32.dll", "ExitProcess", (void*)h_exitProcess);
    o_recv     = (recv_t)patch_import("WS2_32.dll", "recv", (void*)h_recv);
    shim_log("net: logging %s (socket %d bind %d listen %d accept %d connect %d sendto %d recvfrom %d)",
             o_socket ? "on" : "NOT possible", !!o_socket, !!o_bind, !!o_listen, !!o_accept, !!o_connect, !!o_sendto, !!o_recvfrom);
}

// [Debug] SecondRace: two races on one PC - only one window can be in front, and the race pauses
// itself when it is not (the other side then times out after 5 s, client loop 0x4DAB00). The race
// window is told it stays active.
static WNDPROC g_raceProc;
static LRESULT CALLBACK race_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_ACTIVATEAPP && !w) return 0;                         // never "deactivated"
    if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) return 0;
    if (m == WM_KILLFOCUS) return 0;
    return CallWindowProcA(g_raceProc, h, m, w, l);
}

// GtInputShim.cpp, once the race's Direct3D window exists.
void net_race_window(HWND w)
{
    if (!g_keepActive || g_raceProc || !w) return;
    g_raceProc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)race_wndproc);
    shim_log("net: race keeps running in the background ([Debug] SecondRace)");
}
