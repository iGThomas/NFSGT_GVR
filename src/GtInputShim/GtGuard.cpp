// ============================================================================
//  GtGuard.cpp  -  what NFS GT may change on the machine (part of the shim)
//
//  [General] Mode in nfsgt_settings.ini:
//    game     (default) a normal Windows PC: the cabinet's tools stay off
//    cabinet  a real GVR arcade cabinet running a current Windows: the operator
//             menu's tools work again (each still switchable)
//
//  1. Programs the front end starts (CreateProcessA in UniverShell2.exe): the
//     race, nameset, the score-reset scripts and anything unknown run (logged);
//     the cabinet tools follow the table below, overridable per tool in
//     [CabinetTools] (allow / block). A blocked tool gets a stand-in process that
//     exits at once, so the front end sees a normal, finished program.
//  2. The race's per-user folder (SHGetSpecialFolderPathA, My Documents ->
//     "EA Games\Need For Speed Hot Pursuit 2") is <install>\UserData instead, in
//     both modes, so nothing lands in the player's Documents.
//  3. The race's own system changes (gamma, mixer, display mode, keyboard hook,
//     ...), see "the race's own system changes" below.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "GtPad.h"

extern char g_root[MAX_PATH];                                         // GtInputShim.cpp
void* patch_import(const char* dll, const char* name, void* hook);   // GtInputShim.cpp

bool g_cabinet = false;                                               // [General] Mode = cabinet

static const struct { const char* exe; const char* key; bool game, cabinet; const char* what; } TOOLS[] = {
    { "SetIpAddress.exe", "SetIpAddress", false, false, "changes the network adapter's IP address" },
    { "SetVolume.exe",    "SetVolume",    false, true,  "sets the Windows master volume" },
    { "GammaSet.exe",     "GammaSet",     false, false, "sets gamma through the old NVIDIA control panel (NvCpl.dll)" },
    { "shutdown.exe",     "Shutdown",     false, false, "restarts Windows at once (operator menu: shutdown -r -t 0 -f after a cabinet-number change)" },
};
static char g_settings[MAX_PATH];

typedef BOOL (WINAPI* CreateProcessA_t)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL,
                                        DWORD, LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);
typedef BOOL (WINAPI* SHGetSpecialFolderPathA_t)(HWND, LPSTR, int, BOOL);
static CreateProcessA_t          g_createProcess;
static SHGetSpecialFolderPathA_t g_getFolder;

// The program a command line starts: the first token, quoted or not, without its folder.
static void program_of(LPCSTR app, LPCSTR cmd, char* out, size_t n)
{
    char t[MAX_PATH] = "";
    const char* s = app && *app ? app : cmd ? cmd : "";
    while (*s == ' ') ++s;
    if (*s == '"') { ++s; size_t i = 0; while (*s && *s != '"' && i + 1 < sizeof t) t[i++] = *s++; t[i] = 0; }
    else           { size_t i = 0; while (*s && *s != ' ' && i + 1 < sizeof t) t[i++] = *s++; t[i] = 0; }
    const char* b = strrchr(t, '\\'); b = b ? b + 1 : t;
    lstrcpynA(out, b, (int)n);
}

static bool tool_allowed(const char* program, const char** what)
{
    for (size_t i = 0; i < sizeof TOOLS / sizeof TOOLS[0]; ++i) {
        if (_stricmp(program, TOOLS[i].exe) != 0) continue;
        *what = TOOLS[i].what;
        char v[16] = "";
        GetPrivateProfileStringA("CabinetTools", TOOLS[i].key, "", v, sizeof v, g_settings);
        if (_stricmp(v, "allow") == 0) return true;
        if (_stricmp(v, "block") == 0) return false;
        return g_cabinet ? TOOLS[i].cabinet : TOOLS[i].game;
    }
    *what = NULL;
    return true;
}

static bool reroot(const char* in, char* out, size_t n);           // below: paths of another install
static void reroot_log(const char* what, const char* from, const char* to);

static BOOL WINAPI create_process_hook(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                       BOOL inherit, DWORD flags, LPVOID env, LPCSTR dir,
                                       LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi)
{
    // A program of another install folder (the menus' data files): start ours instead.
    char newApp[MAX_PATH], newDir[MAX_PATH], newCmd[4096];
    if (reroot(app, newApp, sizeof newApp)) { reroot_log("program", app, newApp); app = newApp; }
    if (reroot(dir, newDir, sizeof newDir)) { reroot_log("start folder", dir, newDir); dir = newDir; }
    if (cmd) {                                                  // the program at the start of the command line
        const char* s = cmd; while (*s == ' ') ++s;
        bool q = *s == '"';
        const char* b = q ? s + 1 : s;
        const char* e = q ? strchr(b, '"') : strchr(b, ' ');
        if (!e) e = b + strlen(b);
        char exe[MAX_PATH], moved[MAX_PATH];
        size_t len = (size_t)(e - b) < sizeof exe ? (size_t)(e - b) : sizeof exe - 1;
        memcpy(exe, b, len); exe[len] = 0;
        if (reroot(exe, moved, sizeof moved)) {
            const char* rest = q && *e == '"' ? e + 1 : e;
            _snprintf(newCmd, sizeof newCmd, "\"%s\"%s", moved, rest); newCmd[sizeof newCmd - 1] = 0;
            reroot_log("command", exe, moved);
            cmd = newCmd;
        }
    }
    static char raceCmd[4096];                                  // the lobby's player number and name (GtLobby.cpp)
    bool lobby_race_command(const char* cmd, char* out, size_t n);
    if (lobby_race_command(cmd, raceCmd, sizeof raceCmd)) cmd = raceCmd;
    char program[MAX_PATH];
    program_of(app, cmd, program, sizeof program);
    const char* what = NULL;
    if (tool_allowed(program, &what)) {
        shim_log("guard: starts %s%s%s", cmd ? cmd : app ? app : "?", what ? " - " : "", what ? what : "");
        BOOL ok = g_createProcess(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
        if (ok && pi) AllowSetForegroundWindow(pi->dwProcessId);   // the race may take the front from the menus
        return ok;
    }
    shim_log("guard: BLOCKED %s (%s; %s mode, [CabinetTools] to change)", program, what, g_cabinet ? "cabinet" : "game");
    char stand[] = "cmd.exe /c exit 0";
    STARTUPINFOA s2 = { sizeof s2 };
    s2.dwFlags = STARTF_USESHOWWINDOW; s2.wShowWindow = SW_HIDE;
    return g_createProcess(NULL, stand, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &s2, pi);
}

static BOOL WINAPI get_folder_hook(HWND owner, LPSTR path, int csidl, BOOL create)
{
    if ((csidl & 0xFF) == 0x05 && g_root[0] && path) {          // CSIDL_PERSONAL (My Documents)
        _snprintf(path, MAX_PATH, "%s\\UserData", g_root);
        path[MAX_PATH - 1] = 0;
        CreateDirectoryA(path, NULL);
        static bool logged;
        if (!logged) { logged = true; shim_log("guard: My Documents -> %s", path); }
        return TRUE;
    }
    return g_getFolder(owner, path, csidl, create);
}

// ------------------------------------------------------------------ the race's own system changes
// NFSHP2.exe is retail Hot Pursuit 2 code. Game mode keeps the desktop as it was; cabinet mode
// lets the cabinet behaviour through. Every call is logged ([Debug] Log=true).
//   SetDeviceGammaRamp       whole-screen brightness   full screen only (a window would dim the desktop)
//   mixerSetControlDetails   Windows mixer volume      blocked (it stays changed after the game)
//   ChangeDisplaySettingsA,  display mode, cursor trap full screen only
//   ClipCursor
//   SystemParametersInfoA    sticky keys, screensaver  "set" actions blocked, "get" passes
//   SetWindowsHookExA        Win2kHook.dll's low-level keyboard hook (no Windows key / Alt-Tab): blocked
bool display_fullscreen(void);                                        // GtInputShim.cpp

typedef BOOL  (WINAPI* SetDeviceGammaRamp_t)(HDC, LPVOID);
typedef UINT  (WINAPI* mixerSetControlDetails_t)(HANDLE, LPVOID, DWORD);
typedef LONG  (WINAPI* ChangeDisplaySettingsA_t)(DEVMODEA*, DWORD);
typedef BOOL  (WINAPI* ClipCursor_t)(const RECT*);
typedef BOOL  (WINAPI* SystemParametersInfoA_t)(UINT, UINT, PVOID, UINT);
typedef HHOOK (WINAPI* SetWindowsHookExA_t)(int, HOOKPROC, HINSTANCE, DWORD);
typedef void  (WINAPI* keybd_event_t)(BYTE, BYTE, DWORD, ULONG_PTR);
static SetDeviceGammaRamp_t     o_gamma;
static mixerSetControlDetails_t o_mixer;
static ChangeDisplaySettingsA_t o_display;
static ClipCursor_t             o_clip;
static SystemParametersInfoA_t  o_spi;
static SetWindowsHookExA_t      o_hook;
static keybd_event_t            o_keybd;

// Log a call the first few times only (some run every frame).
static bool log_once(int* n) { return (*n)++ < 5; }

static BOOL WINAPI gamma_hook(HDC dc, LPVOID ramp)
{
    static int n; bool ok = g_cabinet || display_fullscreen();
    if (log_once(&n)) shim_log("guard: race SetDeviceGammaRamp %s", ok ? "allowed" : "BLOCKED (window / borderless)");
    return ok ? o_gamma(dc, ramp) : TRUE;
}
static UINT WINAPI mixer_hook(HANDLE mx, LPVOID details, DWORD flags)
{
    static int n;
    if (log_once(&n)) shim_log("guard: race mixerSetControlDetails %s", g_cabinet ? "allowed" : "BLOCKED (game mode)");
    return g_cabinet ? o_mixer(mx, details, flags) : 0;
}
static LONG WINAPI display_hook(DEVMODEA* dm, DWORD flags)
{
    static int n; bool ok = display_fullscreen();
    if (log_once(&n)) shim_log("guard: race ChangeDisplaySettingsA(%s, 0x%lx) %s",
                               dm ? "mode" : "restore", flags, ok ? "allowed" : "BLOCKED (window / borderless)");
    return ok ? o_display(dm, flags) : 0;              // DISP_CHANGE_SUCCESSFUL
}
static BOOL WINAPI clip_hook(const RECT* r)
{
    static int n; bool ok = display_fullscreen() || !r;   // releasing the clip always passes
    if (log_once(&n)) shim_log("guard: race ClipCursor(%s) %s", r ? "rect" : "release", ok ? "allowed" : "BLOCKED");
    return ok ? o_clip(r) : TRUE;
}
static bool spi_is_set(UINT a)
{
    switch (a) {
    case 0x0004: case 0x0011: case 0x0015: case 0x001B: case 0x0033: case 0x0035: case 0x003B:
    case 0x0047: case 0x0061: case 0x0071: case 0x0073: case 0x0097: case 0x1001: case 0x2001: return true;
    }
    return false;
}
static BOOL WINAPI spi_hook(UINT action, UINT ui, PVOID pv, UINT win)
{
    static int n; bool block = !g_cabinet && spi_is_set(action);
    if (log_once(&n) || block) shim_log("guard: race SystemParametersInfoA(0x%x) %s", action, block ? "BLOCKED (a set, game mode)" : "passed");
    return block ? TRUE : o_spi(action, ui, pv, win);
}
static HHOOK WINAPI hook_hook(int id, HOOKPROC proc, HINSTANCE mod, DWORD thread)
{
    if (g_cabinet) { shim_log("guard: race SetWindowsHookExA(%d) allowed", id); return o_hook(id, proc, mod, thread); }
    shim_log("guard: race SetWindowsHookExA(%d) BLOCKED (game mode: the Windows key and Alt-Tab keep working)", id);
    return (HHOOK)(ULONG_PTR)0x4D47;                   // a stand-in handle; UnhookWindowsHookEx on it is harmless
}
static void WINAPI keybd_hook(BYTE vk, BYTE scan, DWORD flags, ULONG_PTR extra)
{
    static int n;
    if (log_once(&n)) shim_log("guard: race keybd_event(vk 0x%02x, scan 0x%02x, flags 0x%lx)", vk, scan, flags);
    o_keybd(vk, scan, flags, extra);
}

// Files in the root of drive C: (the front end's c:\interpreter.trace and c:\video.log, the cabinet's
// debug logs): a normal user cannot write there on Windows 10/11, so they go to <install>\LOG.
typedef HANDLE (WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static CreateFileA_t o_createFile;
// ------------------------------------------------------------------ paths of another install
// The menus' data files carry absolute paths of the folder the game was set up in (the race exe,
// nameset.exe). A copied or moved install then started <old folder>\Games\HP2\NFSHP2\NFSHP2.EXE, which
// did not exist: the menus retried for half a minute and closed (fresh VM, 2026-12-28). Any
// absolute path that reaches into "\Games\HP2\" or "\GvrRoot\" of a different folder is moved to
// this install. true = out holds the new path.
static bool reroot(const char* in, char* out, size_t n)
{
    if (!in || !g_root[0]) return false;
    bool abs = (in[0] && in[1] == ':' && in[2] == '\\') || (in[0] == '\\' && in[1] == '\\');
    if (!abs) return false;
    size_t rl = strlen(g_root);                         // already inside this install (its own folder may be
    if (_strnicmp(in, g_root, rl) == 0 && (in[rl] == '\\' || in[rl] == 0)) return false;   // ...\Games\HP2\x)
    static const char* const marks[] = { "\\Games\\HP2\\", "\\GvrRoot\\" };
    for (int m = 0; m < 2; ++m) {
        const char* hit = NULL;
        size_t ml = strlen(marks[m]);
        for (const char* p = in; *p; ++p) if (_strnicmp(p, marks[m], ml) == 0) { hit = p; break; }
        if (!hit) continue;
        size_t base = (size_t)(hit - in);
        if (base == strlen(g_root) && _strnicmp(in, g_root, base) == 0) return false;   // already ours
        _snprintf(out, n, "%s%s", g_root, hit); out[n - 1] = 0;
        return true;
    }
    return false;
}

static void reroot_log(const char* what, const char* from, const char* to)
{
    static int n;
    if (n++ < 20) shim_log("guard: %s of another install %s -> %s", what, from, to);
}

static HANDLE WINAPI create_file_hook(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                      DWORD disp, DWORD flags, HANDLE tmpl)
{
    char moved[MAX_PATH];
    if (reroot(name, moved, sizeof moved)) { reroot_log("file", name, moved); name = moved; }
    if (name && g_root[0] && (name[0] == 'c' || name[0] == 'C') && name[1] == ':' && name[2] == '\\'
        && name[3] && !strchr(name + 3, '\\')) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path, "%s\\LOG", g_root); path[sizeof path - 1] = 0;
        CreateDirectoryA(path, NULL);
        _snprintf(path, sizeof path, "%s\\LOG\\%s", g_root, name + 3); path[sizeof path - 1] = 0;
        static int n;
        if (n++ < 10) shim_log("guard: %s -> %s", name, path);
        return o_createFile(path, access, share, sa, disp, flags, tmpl);
    }
    HANDLE h = o_createFile(name, access, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE && name) {             // a file the program could not open ([Debug] Log=true)
        DWORD e = GetLastError();
        static int n;
        if (n++ < 60) shim_log("guard: cannot open %s (error %lu)", name, e);
        SetLastError(e);
    }
    return h;
}

// The menus change into the race's folder (c:\gvr\games\hp2\nfshp2 on a tree straight from the disc)
// before they start it with no start folder: a failed change left the race in GvrRoot\NFS, where it
// found none of its data and crashed (0xC0000005 at NFSHP2.EXE+0x1BD774, 2026-12-28). The menus
// also look files up with FindFirstFileA. Both go through the same move as CreateFileA.
typedef BOOL (WINAPI* SetCurrentDirectoryA_t)(LPCSTR);
typedef HANDLE (WINAPI* FindFirstFileA_t)(LPCSTR, LPWIN32_FIND_DATAA);
static SetCurrentDirectoryA_t o_setCurDir;
static FindFirstFileA_t       o_findFirst;
static BOOL WINAPI set_cur_dir_hook(LPCSTR dir)
{
    char moved[MAX_PATH];
    if (reroot(dir, moved, sizeof moved)) { reroot_log("folder", dir, moved); dir = moved; }
    BOOL ok = o_setCurDir(dir);
    if (!ok && dir) { DWORD e = GetLastError(); shim_log("guard: cannot change into %s (error %lu)", dir, e); SetLastError(e); }
    return ok;
}
static HANDLE WINAPI find_first_hook(LPCSTR name, LPWIN32_FIND_DATAA data)
{
    char moved[MAX_PATH];
    if (reroot(name, moved, sizeof moved)) { reroot_log("search", name, moved); name = moved; }
    return o_findFirst(name, data);
}

// The mouse pointer: both programs hide it (a cabinet has no mouse). In game mode, in a window or
// borderless, it stays visible so the player can reach the rest of the desktop.
typedef int (WINAPI* ShowCursor_t)(BOOL);
static ShowCursor_t o_showCursor;
static int WINAPI show_cursor_hook(BOOL show)
{
    if (!show && !g_cabinet && !display_fullscreen()) {
        static bool logged;
        if (!logged) { logged = true; shim_log("guard: ShowCursor(FALSE) ignored - the pointer stays visible (game mode, not full screen)"); }
        // Answer "hidden" (-1): the race hides the pointer with while (ShowCursor(FALSE) >= 0) {} -
        // answering 0 kept that loop running forever (race froze on its first frame, 2026-11-02).
        return -1;
    }
    return o_showCursor(show);
}

// The menus judge a finished race by its exit code (GetExitCodeProcess): logged once per process,
// so a race that ends early can be told from one that finished (2026-12-24 investigation).
typedef BOOL (WINAPI* GetExitCodeProcess_t)(HANDLE, LPDWORD);
static GetExitCodeProcess_t o_getExitCode;
static BOOL WINAPI get_exit_code_hook(HANDLE h, LPDWORD code)
{
    BOOL ok = o_getExitCode(h, code);
    if (ok && code && *code != STILL_ACTIVE) {
        static DWORD lastPid;
        DWORD pid = GetProcessId(h);
        if (pid != lastPid) { lastPid = pid; shim_log("guard: process %lu ended with code %lu (0x%08lx)", pid, *code, *code); }
    }
    return ok;
}

// Called from attach() in GtInputShim.cpp, after the private registry.
void guard_attach(const char* settingsIni)
{
    lstrcpynA(g_settings, settingsIni, MAX_PATH);
    char v[16] = "";
    GetPrivateProfileStringA("General", "Mode", "game", v, sizeof v, settingsIni);
    g_cabinet = _stricmp(v, "cabinet") == 0;
    g_createProcess = (CreateProcessA_t)patch_import("kernel32.dll", "CreateProcessA", (void*)create_process_hook);
    g_getFolder = (SHGetSpecialFolderPathA_t)patch_import("shell32.dll", "SHGetSpecialFolderPathA", (void*)get_folder_hook);
    o_getExitCode = (GetExitCodeProcess_t)patch_import("kernel32.dll", "GetExitCodeProcess", (void*)get_exit_code_hook);
    o_setCurDir = (SetCurrentDirectoryA_t)patch_import("kernel32.dll", "SetCurrentDirectoryA", (void*)set_cur_dir_hook);
    o_findFirst = (FindFirstFileA_t)patch_import("kernel32.dll", "FindFirstFileA", (void*)find_first_hook);
    shim_log("guard: %s mode; launch guard %s, user folder %s", g_cabinet ? "cabinet" : "game",
             g_createProcess ? "on" : "n/a", g_getFolder ? "redirected" : "n/a");
    o_gamma   = (SetDeviceGammaRamp_t)patch_import("gdi32.dll", "SetDeviceGammaRamp", (void*)gamma_hook);
    o_mixer   = (mixerSetControlDetails_t)patch_import("winmm.dll", "mixerSetControlDetails", (void*)mixer_hook);
    o_display = (ChangeDisplaySettingsA_t)patch_import("user32.dll", "ChangeDisplaySettingsA", (void*)display_hook);
    o_clip    = (ClipCursor_t)patch_import("user32.dll", "ClipCursor", (void*)clip_hook);
    o_spi     = (SystemParametersInfoA_t)patch_import("user32.dll", "SystemParametersInfoA", (void*)spi_hook);
    o_hook    = (SetWindowsHookExA_t)patch_import("user32.dll", "SetWindowsHookExA", (void*)hook_hook);
    o_keybd   = (keybd_event_t)patch_import("user32.dll", "keybd_event", (void*)keybd_hook);
    o_showCursor = (ShowCursor_t)patch_import("user32.dll", "ShowCursor", (void*)show_cursor_hook);
    o_createFile = (CreateFileA_t)patch_import("kernel32.dll", "CreateFileA", (void*)create_file_hook);
    if (o_gamma || o_mixer || o_display || o_hook)
        shim_log("guard: race hooks: gamma %d, mixer %d, display %d, clip %d, spi %d, hook %d, keybd %d",
                 !!o_gamma, !!o_mixer, !!o_display, !!o_clip, !!o_spi, !!o_hook, !!o_keybd);
}
