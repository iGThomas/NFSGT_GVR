// ============================================================================
//  GtInputShim.cpp  -  GVRInputRaw.dll for NFS GT (the GlobalVR arcade build of
//                      the Hot Pursuit 2 engine)
//
//  Every export is forwarded to the renamed OEM DLL GVRInputRaw_oem.dll
//  (GtForwards.h). This DLL only adds the private registry: the EA and
//  GVRShell keys the engine and the shell read are answered from
//  <install>\nfsgt_registry.ini instead of HKLM, so the install needs no
//  administrator rights and writes nothing machine-wide.
//
//  NFSHP2.exe and UniverShell2.exe both import this DLL; NfsgtLaunch.exe also
//  preloads it into the suspended process so the hooks are in place before the
//  program's own code runs.
//
//  Install layout (<install> = the cabinet's C:\gvr and C:\GvrRoot in one folder):
//    <install>\Games\HP2\NFSHP2\   the engine
//    <install>\GvrRoot\NFS\        the front end
//    <install>\system\nfshp2.ini   the input ini (GVRShell "Ini" value)
//    <install>\nfsgt_settings.ini  settings; [Debug] Log / RegTrace
//
//  GVR_NO_PRIVATE_REGISTRY=1 turns the private registry off (diagnosis).
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <intrin.h>
#include <math.h>
#include "GvrPrivReg.h"
#include "GtForwards.h"

#define GAME "%ROOT%\\Games\\HP2\\NFSHP2\\"

static const char* const kRoots[] = { "EA Games", "Electronic Arts", "GVRShell" };

// From the disc's _Registry\update\*.reg (the game keys only; GVRShell.reg is the
// cabinet's operator payload and is not used).
static const PrivRegDefault kDefaults[] = {
    { "EA Games\\Need For Speed Hot Pursuit 2", "Installed From", GAME },
    { "EA Games\\Need For Speed Hot Pursuit 2", "CacheSize", "dword:00085635" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "SwapSize", "dword:00000000" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "DisplayName", "Need For Speed Hot Pursuit 2" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Language", "English US" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "CD Drive", GAME },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Install Dir", GAME },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Product GUID", "{76F4DD9B-C246-4BE0-00B6-3DE9ABF72299}" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Region", "en-us" },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Folder", GAME },
    { "EA Games\\Need For Speed Hot Pursuit 2", "Patch URL", "" },
    { "EA Games\\Need For Speed Hot Pursuit 2\\1.0", "Language", "dword:00000001" },
    { "EA Games\\Need For Speed Hot Pursuit 2\\1.0", "DisplayName", "Need For Speed Hot Pursuit 2" },
    { "EA Games\\Need For Speed Hot Pursuit 2\\1.0", "LanguageName", "English US" },
    // ...\\ergc (the CD key, default value "@"): copied from the player's disc 1 into nfsgt_registry.ini by
    // the installer (Install-CdKey), never built in here.
    { "GVRShell\\Operator\\Games\\NFSHP2", "Ini", "%ROOT%\\system\\nfshp2.ini" },
    { "GVRShell\\Operator\\Games\\Univershell 2.0 Demo", "Ini", "%ROOT%\\system\\nfshp2.ini" },
    { "GVRShell\\Operator\\Games\\Univershell 2.0 Demo", "NoDongle", "%ROOT%\\GvrRoot\\NoDongle\\NoDongle.html" },
    { "GVRShell\\Operator\\Games\\Univershell 2.0 Demo", "Code1", "N4SFT" },   // OEM: REG_BINARY 4e,34,53,46,54
    { "GVRShell\\Operator\\Games\\Univershell 2.0 Demo", "Dir", "%ROOT%\\GvrRoot\\NFS" },
};

static const PrivRegConfig kNfsgt = {
    "nfsgt_registry.ini",
    kRoots, (int)(sizeof(kRoots) / sizeof(kRoots[0])),
    kDefaults, (int)(sizeof(kDefaults) / sizeof(kDefaults[0])),
    false,  // only these keys (and ones the game creates) exist
    true,   // never copy the real registry: a retail Hot Pursuit 2 may own the EA keys
};

char g_root[MAX_PATH] = "";          // also read by GtInput.cpp
void input_attach(const char* settingsIni);   // GtInput.cpp
void guard_attach(const char* settingsIni);   // GtGuard.cpp
void diag_attach(void);                        // GtDiag.cpp
void diag_adapter(void* d3d, UINT adapter);    // GtDiag.cpp
static char g_log[MAX_PATH] = "";

bool g_logPid;                            // GtNet.cpp, [Debug] SecondRace: two races share one log
void shim_log(const char* fmt, ...)
{
    if (!g_log[0]) return;
    char line[2048];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = _snprintf(line, sizeof line, "%02d:%02d:%02d.%03d ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (g_logPid) n += _snprintf(line + n, sizeof line - n, "[%lu] ", GetCurrentProcessId());
    va_list ap; va_start(ap, fmt);
    _vsnprintf(line + n, sizeof line - n - 3, fmt, ap);
    va_end(ap);
    line[sizeof line - 3] = 0;
    lstrcatA(line, "\r\n");
    HANDLE h = CreateFileA(g_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(h, line, lstrlenA(line), &w, NULL);
    CloseHandle(h);
}

static bool is_dir(const char* path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// The install folder: the first folder above this DLL that holds both Games and GvrRoot.
static bool find_root(HMODULE self)
{
    char p[MAX_PATH], t[MAX_PATH];
    if (!GetModuleFileNameA(self, p, MAX_PATH)) return false;
    for (char* s = strrchr(p, '\\'); s; s = strrchr(p, '\\')) {
        *s = 0;
        _snprintf(t, sizeof t, "%s\\Games", p);   t[sizeof t - 1] = 0;
        if (!is_dir(t)) continue;
        _snprintf(t, sizeof t, "%s\\GvrRoot", p); t[sizeof t - 1] = 0;
        if (is_dir(t)) { lstrcpynA(g_root, p, MAX_PATH); return true; }
    }
    return false;
}

// ---- engine diagnostics (NFSHP2.exe 2004-05-03, stamp 0x4096D691; [Debug] Log=true) ----
// The release engine still formats its log messages (level <= 10) but, with no handler
// installed, writes them to the C runtime's stdout, which a GUI program does not have.
// Its own handler pointer (0x8D466C, set by 0x55B160) gets ours instead:
//   <install>\LOG\engine-<exe>.log
// 0x4D0C30 turns an error code into the "Problem initializing graphics" text; the code
// itself is logged too.
static char g_englog[MAX_PATH] = "";

static void __cdecl engine_log(const char* fmt, va_list ap)
{
    char line[2048];
    int n = _vsnprintf(line, sizeof line - 1, fmt, ap);
    if (n < 0) n = sizeof line - 1;
    line[n] = 0;
    HANDLE h = CreateFileA(g_englog, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(h, line, (DWORD)n, &w, NULL);
    CloseHandle(h);
}

static void __stdcall log_error_code(DWORD code)
{
    shim_log("engine: graphics error code 0x%08lx (%ld)", code, (long)code);
}

static const DWORD kFmtErr = 0x4D0C30, kFmtErrBack = 0x4D0C35;
static __declspec(naked) void fmt_err_detour(void)
{
    __asm {
        pushad
        push ecx
        call log_error_code
        popad
        push ecx            // the 5 bytes the jump replaced: push ecx; push 0; push 0
        push 0
        push 0
        jmp [kFmtErrBack]
    }
}

// Direct3D 8 device creation, logged: IDirect3D8::CreateDevice (vtable slot 15) gets a
// wrapper that writes the presentation parameters and the result.
struct PresentParams8 {   // D3DPRESENT_PARAMETERS (d3d8.h)
    UINT  width, height; DWORD format; UINT backBufferCount; DWORD multiSample, swapEffect;
    HWND  window; BOOL windowed, autoDepthStencil; DWORD depthFormat, flags; UINT refreshHz, presentInterval;
};
typedef HRESULT (__stdcall* CreateDevice_t)(void* self, UINT adapter, DWORD type, HWND focus, DWORD behavior,
                                             PresentParams8* pp, void** device);
typedef void* (__stdcall* Direct3DCreate8_t)(UINT sdk);
static CreateDevice_t    g_createDevice;
static Direct3DCreate8_t g_d3dCreate;
// [Display] Mode: window | borderless | fullscreen (default: window, cabinet mode: fullscreen)
enum DisplayMode { DM_WINDOW, DM_BORDERLESS, DM_FULLSCREEN };
static DisplayMode       g_display = DM_WINDOW;
extern bool              g_cabinet;       // GtGuard.cpp: [General] Mode = cabinet

// The arcade engine asks for a 16-bit full-screen mode (the cabinet desktop ran at 16 bits).
// Old GeForce cards / XP drivers have it; Windows 8 and later have no 16-bit display modes,
// so CreateDevice fails with D3DERR_INVALIDCALL ("Unknown problem initializing graphics").
// The original request is tried first; only when it fails is it retried at 32 bits.
static const DWORD R5G6B5 = 23, X1R5G5B5 = 24, A1R5G5B5 = 25, X8R8G8B8 = 22;

static bool to_32bit(PresentParams8* pp)
{
    if (pp->format != R5G6B5 && pp->format != X1R5G5B5 && pp->format != A1R5G5B5) return false;
    pp->format = X8R8G8B8;
    return true;
}

// window / borderless: D3D8 wants the desktop's format and default refresh / interval in a window.
static void make_windowed(PresentParams8* pp)
{
    HDC dc = GetDC(NULL);
    int bpp = GetDeviceCaps(dc, BITSPIXEL);
    ReleaseDC(NULL, dc);
    pp->windowed = TRUE;
    pp->format = bpp == 16 ? R5G6B5 : X8R8G8B8;
    pp->refreshHz = 0;
    pp->presentInterval = 0;
}

static void log_present_params(const char* what, UINT adapter, DWORD type, DWORD behavior, const PresentParams8* pp)
{
    shim_log("d3d8: %s adapter %u type %lu behavior 0x%lx: %ux%u format %lu buffers %u msaa %lu swap %lu "
             "windowed %d depth %d/%lu flags 0x%lx refresh %u interval 0x%x",
             what, adapter, type, behavior, pp->width, pp->height, pp->format, pp->backBufferCount,
             pp->multiSample, pp->swapEffect, pp->windowed, pp->autoDepthStencil, pp->depthFormat,
             pp->flags, pp->refreshHz, pp->presentInterval);
}

// Fog: IDirect3DDevice8::SetRenderState (slot 50). The engine enables fog with both fog
// modes NONE ("take the fog factor from the vertex") and its vertices carry none; current
// drivers then fog everything (a brown screen with only the HUD and the mirror drawn).
// Its geometry is pre-transformed, so only per-pixel (table) fog can apply. It does set a
// density (stored negative, e.g. -0.0008). [Display] Fog in nfsgt_settings.ini:
//   fixed  (default) per-pixel exponential fog at the engine's density - for current GPUs
//   arcade the engine's own calls, untouched - for old GeForce cards / drivers
//   off    no fog
// With [Debug] Log=true the fog states and the projection (slot 37) are logged.
typedef HRESULT (__stdcall* SetRenderState_t)(void* dev, DWORD state, DWORD value);
typedef HRESULT (__stdcall* SetTransform_t)(void* dev, DWORD type, const float* m);
enum FogMode { FOG_FIXED, FOG_ARCADE, FOG_OFF };
static SetRenderState_t g_setRenderState;
static SetTransform_t   g_setTransform;
static FogMode          g_fogMode = FOG_FIXED;
static int              g_fogLogged, g_projLogged;
static DWORD            g_lighting = 1;   // draw census: D3DRS_LIGHTING
static void*            g_tex0;           // draw census: the texture on stage 0
static bool             g_census;         // [Debug] Census
// Front-end 3D highlights. Any specular highlight from the front end's lights comes out white on
// current GPUs (car, turntable and frame draw white; lighting alone is fine - A/B 2026-11-02).
// [Display] MenuHighlights: off (default) = no specular in UniverShell2; arcade = original calls
// (old GeForce cards). The race is not affected.
static bool             g_menuNoHighlights;

static const char* fog_state_name(DWORD s)
{
    switch (s) {
    case 28: return "FOGENABLE";  case 34: return "FOGCOLOR";  case 35: return "FOGTABLEMODE";
    case 36: return "FOGSTART";   case 37: return "FOGEND";    case 38: return "FOGDENSITY";
    case 48: return "RANGEFOGENABLE"; case 140: return "FOGVERTEXMODE";
    }
    return NULL;
}

static HRESULT __stdcall set_render_state_hook(void* dev, DWORD state, DWORD value)
{
    const char* n = fog_state_name(state);
    if (n && g_log[0] && g_fogLogged < 60) {
        static DWORD last[256]; static bool seen[256];
        if (!seen[state] || last[state] != value) {
            seen[state] = true; last[state] = value; g_fogLogged++;
            if (state == 36 || state == 37 || state == 38) shim_log("d3d8: %s = %g", n, *(float*)&value);
            else shim_log("d3d8: %s = 0x%lx", n, value);
        }
    }
    if (state == 137) g_lighting = value;             // D3DRS_LIGHTING (draw census)
    if (state == 29 && g_menuNoHighlights) value = FALSE;   // D3DRS_SPECULARENABLE
    if (g_census) {                                    // every distinct render state once
        static DWORD seen[300][2]; static int n;
        bool known = false;
        for (int i = 0; i < n && !known; ++i) known = seen[i][0] == state && seen[i][1] == value;
        if (!known && n < 300) { seen[n][0] = state; seen[n][1] = value; ++n; shim_log("census: RS %lu = 0x%lx", state, value); }
    }
    const DWORD FOGENABLE = 28, FOGTABLEMODE = 35, FOGDENSITY = 38, FOGVERTEXMODE = 140, D3DFOG_EXP = 1;
    if (g_fogMode == FOG_OFF && state == FOGENABLE) value = FALSE;
    if (g_fogMode == FOG_FIXED) {
        if (state == FOGDENSITY) { float d = *(float*)&value; if (d < 0) d = -d; value = *(DWORD*)&d; }
        if (state == FOGTABLEMODE && value == 0) value = D3DFOG_EXP;
        if (state == FOGENABLE && value) {               // the engine never sets a mode itself
            g_setRenderState(dev, FOGVERTEXMODE, 0);
            g_setRenderState(dev, FOGTABLEMODE, D3DFOG_EXP);
        }
    }
    return g_setRenderState(dev, state, value);
}

static HRESULT __stdcall set_transform_hook(void* dev, DWORD type, const float* m)
{
    if (type >= 16 && type <= 23 && m && g_census) {        // D3DTS_TEXTURE0..7 (draw census)
        static int n;
        if (n++ < 40) shim_log("census: texture matrix %lu: %g %g %g %g / %g %g %g %g / %g %g %g %g", type - 16,
                               m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
    }
    if (type == 3 && m && g_log[0] && g_projLogged < 4) {   // D3DTS_PROJECTION
        g_projLogged++;
        shim_log("d3d8: projection _11 %g _22 %g _33 %g _34 %g _43 %g _44 %g", m[0], m[5], m[10], m[11], m[14], m[15]);
    }
    return g_setTransform(dev, type, m);
}

// Borderless: the game window covers its monitor and the picture keeps its aspect, centred
// with black bars (IDirect3DDevice8::Present, slot 15, gets the destination rectangle).
// The engine's own window moves are undone on the next frames.
typedef HRESULT (__stdcall* Present_t)(void* dev, const RECT* src, const RECT* dst, HWND wnd, const void* dirty);
typedef HRESULT (__stdcall* Reset_t)(void* dev, PresentParams8* pp);
static Present_t g_present;
static Reset_t   g_reset;
static HWND      g_gameWnd;
static bool      g_isRace;                // NFSHP2.exe
static DWORD     g_raceShownAt;           // the race's device came up (front-window window starts)
static UINT      g_bbW = 800, g_bbH = 600;

// [Display] Screen: 1 = the main screen (default), 2, 3 ... = the other screens in Windows' order.
// A screen that is not there falls back to the main one (logged).
static int g_screen = 1;
static HMONITOR screen_monitor(void)
{
    static HMONITOR cached; static bool logged;
    if (cached) return cached;
    HMONITOR primary = MonitorFromPoint(POINT(), MONITOR_DEFAULTTOPRIMARY);
    cached = primary;
    if (g_screen > 1) {
        int n = 1;
        DISPLAY_DEVICEA dd; dd.cb = sizeof dd;
        for (DWORD i = 0; EnumDisplayDevicesA(NULL, i, &dd, 0); ++i, dd.cb = sizeof dd) {
            if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
            if (++n != g_screen) continue;
            DEVMODEA dm; dm.dmSize = sizeof dm; dm.dmDriverExtra = 0;
            if (EnumDisplaySettingsA(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
                POINT p = { dm.dmPosition.x + 1, dm.dmPosition.y + 1 };
                cached = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
            }
            break;
        }
    }
    if (!logged) {
        logged = true;
        MONITORINFOEXA mi; mi.cbSize = sizeof mi; GetMonitorInfoA(cached, &mi);
        shim_log("display: screen %d = %s, %ldx%ld at %ld,%ld%s", g_screen, mi.szDevice,
                 mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, mi.rcMonitor.left,
                 mi.rcMonitor.top, g_screen > 1 && cached == primary ? " (asked screen not found - the main screen)" : "");
    }
    return cached;
}

static void cover_monitor(HWND w, RECT* mon)
{
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(screen_monitor(), &mi);
    *mon = mi.rcMonitor;
    RECT r; GetWindowRect(w, &r);
    LONG style = GetWindowLongA(w, GWL_STYLE);
    if ((style & (WS_CAPTION | WS_THICKFRAME)) || !EqualRect(&r, mon)) {
        SetWindowLongA(w, GWL_STYLE, (style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU)) | WS_POPUP | WS_VISIBLE);
        SetWindowPos(w, HWND_TOP, mon->left, mon->top, mon->right - mon->left, mon->bottom - mon->top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
}

// Window mode: the front end's window is a bare 800x600 popup at the top-left corner (a cabinet
// screen). Give it a title bar, size its picture area to [Display] WindowSize - auto (default) = the
// largest picture of the game's shape (4:3) that fits the chosen screen, WxH = that size (never larger
// than the screen, same shape) - and centre it on [Display] Screen. Direct3D scales the picture to the
// window. The race's window too.
static UINT g_winW, g_winH;                     // [Display] WindowSize WxH (0 = auto)
static void window_target(LONG style, const RECT& work, int* cw, int* ch)
{
    RECT probe = { 0, 0, 100, 100 };
    AdjustWindowRect(&probe, style, FALSE);
    int maxW = work.right - work.left - (probe.right - probe.left - 100);
    int maxH = work.bottom - work.top - (probe.bottom - probe.top - 100);
    *cw = g_winW ? (int)g_winW : (int)g_bbW; *ch = g_winH ? (int)g_winH : (int)g_bbH;
    if (!g_winW || *cw > maxW || *ch > maxH) {   // auto: grow to fit; a set size: only shrink to fit
        double s = min((double)maxW / *cw, (double)maxH / *ch);
        *cw = (int)(*cw * s); *ch = (int)(*ch * s);
    }
}

static void frame_window(HWND w)
{
    // The race sizes its own window back to 800x600 after we did: re-apply while the picture area is
    // not the size asked for, at most 5 times per window (never a fight with the player).
    static HWND last; static int tries;
    if (w != last) { last = w; tries = 0; }
    if (tries >= 5) return;
    LONG style = GetWindowLongA(w, GWL_STYLE);
    if (!(style & WS_CAPTION)) style = (style & ~WS_POPUP) | WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(screen_monitor(), &mi);
    int cw, ch;
    window_target(style, mi.rcWork, &cw, &ch);
    RECT now; GetClientRect(w, &now);
    if (tries > 0 && now.right == cw && now.bottom == ch) return;
    ++tries;
    SetWindowLongA(w, GWL_STYLE, style);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2;
    SetWindowPos(w, HWND_NOTOPMOST, x, y, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    shim_log("display: window %dx%d picture (game %ux%u), centred at %d,%d", cw, ch, g_bbW, g_bbH, x, y);
}

static void count_frame(void)              // log line "speed: N frames a second" every 10 s (the GPU check)
{
    static DWORD start, frames;
    DWORD now = GetTickCount();
    if (!start) start = now;
    ++frames;
    if (now - start >= 10000) {
        shim_log("speed: %.1f frames a second (%ux%u picture)", frames * 1000.0 / (now - start), g_bbW, g_bbH);
        start = now; frames = 0;
    }
}

// The menus start the race, but Windows keeps the menus in front (a new program may not take the
// front by itself; the menus allow it, GtGuard.cpp). During its first 20 s the race brings its
// window to the front until it is there, then never again - switching away on purpose still works.
static void race_to_front(void)
{
    static bool done;
    static DWORD last;
    if (!g_isRace || done || !g_gameWnd || !g_raceShownAt) return;
    DWORD now = GetTickCount();
    if (now - g_raceShownAt > 20000) { done = true; shim_log("display: race window not brought to the front within 20 s"); return; }
    if (now - last < 500) return;
    last = now;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) { done = true; shim_log("display: race window in front"); return; }
    DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
    BringWindowToTop(g_gameWnd);
    SetForegroundWindow(g_gameWnd);
    SetFocus(g_gameWnd);
    if (attached) AttachThreadInput(me, other, FALSE);
}

// Borderless: on top of the taskbar while this program is in front, like a real full-screen game.
// The taskbar is "always on top" too and the last one raised wins, so this is set again every
// 120 ms, not only when it changes. Another window in front (alt-tab, the race
// over the menus): back to a normal window at once.
static void topmost_follows_focus(void)
{
    static DWORD last;
    static int state = -1;                    // -1 unknown, 0 normal, 1 on top
    if (g_display != DM_BORDERLESS || !g_gameWnd) return;
    DWORD now = GetTickCount();
    if (now - last < 120) return;
    last = now;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    bool front = pid == GetCurrentProcessId();
    if (front) SetWindowPos(g_gameWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    else if (state != 0) SetWindowPos(g_gameWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if ((int)front != state) shim_log("display: %s", front ? "in front - over the taskbar" : "not in front - a normal window");
    state = front;
}

void overlay_lineup(void* dev, int bbW, int bbH);       // GtOverlay.cpp: names on the menus' line-up
void overlay_new_device(void);
static bool g_isShell;                                    // UniverShell2.exe

// Borderless menus: a black window just under the game window, over the whole screen. Between the race
// and the menus the menus' window is hidden or not yet resized for a few seconds; without this the
// desktop showed there (player feedback 2026-12-30). Own thread, so it paints while the menus load.
// It never takes the focus and has no taskbar button. Hidden while a race window is open: alt-tab
// from a paused race otherwise left it in front of the race (owner, 2026-12-30). Checked every
// 250 ms on its own thread, because the menus may not draw while the race runs.
static HWND g_backdrop;
static RECT g_backdropMon;
static BOOL CALLBACK backdrop_race_window(HWND w, LPARAM found)
{
    static DWORD pids[16]; static bool race[16]; static int n;
    if (!IsWindowVisible(w)) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    int k = 0;
    while (k < 16 && pids[k] != pid) ++k;
    if (k == 16) {                                         // not seen yet: look at its program name once
        k = n++ % 16; pids[k] = pid; race[k] = false;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            char path[MAX_PATH]; DWORD len = MAX_PATH;
            if (QueryFullProcessImageNameA(h, 0, path, &len)) {
                const char* b = strrchr(path, '\\');
                race[k] = _stricmp(b ? b + 1 : path, "NFSHP2.exe") == 0;
            }
            CloseHandle(h);
        }
    }
    if (race[k]) { *(bool*)found = true; return FALSE; }
    return TRUE;
}
static LRESULT CALLBACK backdrop_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_TIMER) {
        static int shown = 1;
        bool raceUp = false;
        EnumWindows(backdrop_race_window, (LPARAM)&raceUp);
        if (raceUp) {
            if (shown) { ShowWindow(w, SW_HIDE); shown = 0; shim_log("display: black backdrop hidden (race window open)"); }
        } else {
            const RECT& r = g_backdropMon;
            SetWindowPos(w, g_gameWnd, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            if (!shown) { shown = 1; shim_log("display: black backdrop shown (no race window)"); }
        }
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
static DWORD WINAPI backdrop_thread(LPVOID)
{
    RECT mon = g_backdropMon;
    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = backdrop_proc; wc.hInstance = GetModuleHandleA(NULL);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); wc.lpszClassName = "NfsgtBackdrop";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    HWND w = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "NfsgtBackdrop", "", WS_POPUP,
                             mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top, NULL, NULL, wc.hInstance, NULL);
    if (!w) { shim_log("display: black backdrop not created (%lu)", GetLastError()); return 0; }
    g_backdrop = w;
    SetWindowPos(w, g_gameWnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(w, 1, 250, NULL);
    shim_log("display: black backdrop under the menus");
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) DispatchMessageA(&msg);
    return 0;
}
static void backdrop_follow(const RECT& mon)
{
    static bool started;
    g_backdropMon = mon;                                   // the timer places it (or hides it)
    if (!started) {
        started = true;
        HANDLE t = CreateThread(NULL, 0, backdrop_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
}

// The mouse pointer hides after [Display] HidePointer seconds without moving over the game window
// (window and borderless; full screen hides it already) and comes back when the mouse moves.
static int g_hidePointerMs = 3000;            // 0 = always visible
static bool g_pointerHidden;
// Alt-tab (or any other window in front): the pointer back at once. The race pauses and may stop
// drawing frames in the background, so this cannot wait for the next frame (owner, 2026-12-30).
static WNDPROC g_pointerProc;
static LRESULT CALLBACK pointer_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (((m == WM_ACTIVATEAPP && !w) || (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE)) && g_pointerHidden) {
        g_pointerHidden = false;
        int guard = 0; while (ShowCursor(TRUE) < 0 && ++guard < 50) {}
    }
    return CallWindowProcA(g_pointerProc, h, m, w, l);
}
static void pointer_window(HWND w)
{
    if (!g_hidePointerMs || g_display == DM_FULLSCREEN || g_pointerProc || !w) return;
    g_pointerProc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)pointer_wndproc);
}

static void pointer_tick(void)
{
    if (!g_hidePointerMs || g_display == DM_FULLSCREEN || !g_gameWnd) return;
    static POINT last; static DWORD movedAt; static bool said;
    bool& hidden = g_pointerHidden;
    POINT pt; GetCursorPos(&pt);
    DWORD now = GetTickCount();
    if (pt.x != last.x || pt.y != last.y || !movedAt) { last = pt; movedAt = now; }
    HWND under = WindowFromPoint(pt);
    HWND root = under ? GetAncestor(under, GA_ROOT) : NULL;
    bool over = (root == g_gameWnd || (root && root == g_backdrop)) && GetForegroundWindow() == g_gameWnd;
    bool hide = over && now - movedAt >= (DWORD)g_hidePointerMs;
    if (hide == hidden) return;
    hidden = hide;
    if (hide) { int guard = 0; while (ShowCursor(FALSE) >= 0 && ++guard < 50) {} }
    else      { int guard = 0; while (ShowCursor(TRUE) < 0 && ++guard < 50) {} }
    if (!said) { said = true; shim_log("display: mouse pointer hidden after %d s without moving (%s)", g_hidePointerMs / 1000,
                                GetWindowThreadProcessId(g_gameWnd, NULL) == GetCurrentThreadId() ? "window thread" : "NOT the window thread - may have no effect"); }
}

static HRESULT __stdcall present_hook(void* dev, const RECT* src, const RECT* dst, HWND wnd, const void* dirty)
{
    pointer_tick();
    if (g_isShell) overlay_lineup(dev, g_bbW, g_bbH);
    count_frame();
    race_to_front();
    topmost_follows_focus();
    if (g_display == DM_WINDOW && g_gameWnd && !dst) {
        static int frames;
        if (frames++ % 60 == 0) frame_window(g_gameWnd);
        return g_present(dev, src, dst, wnd, dirty);
    }
    if (g_display != DM_BORDERLESS || !g_gameWnd || dst) return g_present(dev, src, dst, wnd, dirty);
    static int frame;
    RECT mon;
    if (frame++ % 30 == 0) { cover_monitor(g_gameWnd, &mon); if (g_isShell) backdrop_follow(mon); }
    RECT c; GetClientRect(g_gameWnd, &c);
    int cw = c.right, ch = c.bottom;
    if (cw <= 0 || ch <= 0) return g_present(dev, src, dst, wnd, dirty);
    int w = cw, h = (int)((double)cw * g_bbH / g_bbW);
    if (h > ch) { h = ch; w = (int)((double)ch * g_bbW / g_bbH); }
    RECT d = { (cw - w) / 2, (ch - h) / 2, (cw - w) / 2 + w, (ch - h) / 2 + h };
    if (frame % 15 == 1) {                                     // the bars
        HDC dc = GetDC(g_gameWnd);
        HBRUSH b = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RECT l = { 0, 0, d.left, ch }, r = { d.right, 0, cw, ch }, t = { 0, 0, cw, d.top }, bo = { 0, d.bottom, cw, ch };
        FillRect(dc, &l, b); FillRect(dc, &r, b); FillRect(dc, &t, b); FillRect(dc, &bo, b);
        ReleaseDC(g_gameWnd, dc);
    }
    return g_present(dev, src, &d, wnd, dirty);
}

bool display_fullscreen(void) { return g_display == DM_FULLSCREEN; }   // GtGuard.cpp

// Graphics settings (both programs, any display mode; the game still renders 800x600):
//   [Graphics] Antialias = 4 (default) | 2 | 8 | max | off - smoothed edges: the highest level up to that
//              the card offers for this picture and depth format (IDirect3D8::CheckDeviceMultiSampleType,
//              slot 11). Needs the discard swap (both programs use it) and no lockable back buffer.
//   [Graphics] TextureFilter = anisotropic (default, 16x) | arcade - the game's "smooth" texture
//              filter (MINFILTER LINEAR) becomes anisotropic, and nearest-mip blends (trilinear), so the
//              road and walls stay sharp into the distance.
static int   g_aa = 4;                 // 0 = off
static bool  g_aniso = true;
static void* g_d3d;                    // the IDirect3D8 the device came from (for Reset)
static UINT  g_d3dAdapter; static DWORD g_d3dType = 1;

static void apply_antialias(PresentParams8* pp)
{
    if (!g_aa || !g_d3d) return;
    if (pp->swapEffect != 1 /*DISCARD*/ || (pp->flags & 1 /*LOCKABLE_BACKBUFFER*/)) return;
    typedef HRESULT (__stdcall* CheckMS_t)(void*, UINT, DWORD, DWORD, BOOL, DWORD);
    CheckMS_t check = (CheckMS_t)(*(void***)g_d3d)[11];
    int asked = g_aa;
    for (int level = g_aa; level >= 2; --level) {
        if (check(g_d3d, g_d3dAdapter, g_d3dType, pp->format, pp->windowed, level) != 0) continue;
        if (pp->autoDepthStencil && check(g_d3d, g_d3dAdapter, g_d3dType, pp->depthFormat, pp->windowed, level) != 0) continue;
        if ((DWORD)level != pp->multiSample) shim_log("graphics: antialiasing %dx (asked %dx, the program wanted %lux)", level, asked, pp->multiSample);
        pp->multiSample = level;
        return;
    }
    shim_log("graphics: antialiasing not offered for this format - off");
}

// The menus (UniverShell2) at [Display] Resolution too. They draw everything - panels, text, the 3D
// car - as textured geometry through the projection (FVF 0x112, no pre-transformed 2D), so a bigger back
// buffer renders them sharper by itself; a viewport set in 800x600 units (slot 40) is scaled to it.
static DWORD g_menuW, g_menuH;          // 0 = the menus' own 800x600
typedef HRESULT (__stdcall* SetViewport_t)(void* dev, const DWORD* vp);
static SetViewport_t o_setViewport;
static HRESULT __stdcall set_viewport_hook(void* dev, const DWORD* vp)
{
    if (g_menuW && vp && vp[0] + vp[2] <= 800 && vp[1] + vp[3] <= 600) {
        DWORD s[6]; memcpy(s, vp, sizeof s);           // X, Y, Width, Height, MinZ, MaxZ
        s[0] = vp[0] * g_menuW / 800; s[2] = vp[2] * g_menuW / 800;
        s[1] = vp[1] * g_menuH / 600; s[3] = vp[3] * g_menuH / 600;
        static int n;
        if (n++ < 3) shim_log("display: menu viewport %lu,%lu %lux%lu -> %lu,%lu %lux%lu", vp[0], vp[1], vp[2], vp[3], s[0], s[1], s[2], s[3]);
        return o_setViewport(dev, s);
    }
    return o_setViewport(dev, vp);
}

// The display settings, applied to every CreateDevice and Reset.
static void apply_display(PresentParams8* pp)
{
    if (g_menuW && pp->width == 800 && pp->height == 600) {
        pp->width = g_menuW; pp->height = g_menuH;
        static bool logged;
        if (!logged) { logged = true; shim_log("display: menus render at %lux%lu", g_menuW, g_menuH); }
    }
    if (g_display != DM_FULLSCREEN) make_windowed(pp);
    apply_antialias(pp);
    g_bbW = pp->width ? pp->width : 800;
    g_bbH = pp->height ? pp->height : 600;
}

static HRESULT __stdcall reset_hook(void* dev, PresentParams8* pp)
{
    if (!pp) return g_reset(dev, pp);
    apply_display(pp);
    log_present_params("Reset", 0, 0, 0, pp);
    HRESULT hr = g_reset(dev, pp);
    if (hr != 0 && to_32bit(pp)) hr = g_reset(dev, pp);
    shim_log("d3d8: Reset -> 0x%08lx", hr);
    return hr;
}

// Texture creation (slot 20), logged with [Debug] Log=true: each format the first time, and every
// failure (a texture that cannot be created draws as plain white).
typedef HRESULT (__stdcall* CreateTexture_t)(void* dev, UINT w, UINT h, UINT levels, DWORD usage, DWORD format,
                                             DWORD pool, void** tex);
static CreateTexture_t g_createTexture;

static HRESULT __stdcall create_texture_hook(void* dev, UINT w, UINT h, UINT levels, DWORD usage, DWORD format,
                                             DWORD pool, void** tex)
{
    HRESULT hr = g_createTexture(dev, w, h, levels, usage, format, pool, tex);
    if (g_log[0]) {
        static DWORD seen[64]; static int nSeen, nFail;
        bool known = false;
        for (int i = 0; i < nSeen; ++i) if (seen[i] == format) known = true;
        if (!known && nSeen < 64) seen[nSeen++] = format;
        static int nAll;
        if (!known || (hr != 0 && nFail++ < 40) || (g_census && nAll++ < 400))
            shim_log("d3d8: CreateTexture %ux%u levels %u usage 0x%lx format %lu pool %lu -> 0x%08lx",
                     w, h, levels, usage, format, pool, hr);
    }
    return hr;
}

// Texture stages (slots 61 SetTexture, 63 SetTextureStageState), logged with [Debug] Log=true:
// every distinct (stage, state, value) once - how the program combines its textures.
typedef HRESULT (__stdcall* SetTexture_t)(void* dev, DWORD stage, void* tex);
typedef HRESULT (__stdcall* SetTSS_t)(void* dev, DWORD stage, DWORD type, DWORD value);
static SetTexture_t g_setTexture;
static SetTSS_t     g_setTSS;

static HRESULT __stdcall set_tss_hook(void* dev, DWORD stage, DWORD type, DWORD value)
{
    if (g_log[0]) {
        static DWORD seen[400][3]; static int n;
        bool known = false;
        for (int i = 0; i < n && !known; ++i) known = seen[i][0] == stage && seen[i][1] == type && seen[i][2] == value;
        if (!known && n < 400) { seen[n][0] = stage; seen[n][1] = type; seen[n][2] = value; ++n;
            shim_log("d3d8: TSS stage %lu type %lu = 0x%lx", stage, type, value); }
    }
    if (g_aniso) {
        const DWORD MINFILTER = 17, MIPFILTER = 18, MAXANISOTROPY = 21, LINEAR = 2, POINT = 1, ANISOTROPIC = 3;
        if (type == MINFILTER && value == LINEAR) {
            g_setTSS(dev, stage, MAXANISOTROPY, 16);
            value = ANISOTROPIC;
        } else if (type == MIPFILTER && value == POINT) value = LINEAR;
    }
    return g_setTSS(dev, stage, type, value);
}

static HRESULT __stdcall set_texture_hook(void* dev, DWORD stage, void* tex)
{
    if (g_log[0]) {
        static unsigned used; static int nNull;
        if (!(used & (1u << (stage & 31)))) { used |= 1u << (stage & 31); shim_log("d3d8: SetTexture stage %lu used", stage); }
        if (!tex && stage == 0 && nNull++ < 3) shim_log("d3d8: SetTexture stage 0 = none");
    }
    if (stage == 0) g_tex0 = tex;
    return g_setTexture(dev, stage, tex);
}

// Draw census ([Debug] Census=true, with Log): how each draw is set up - vertex shader / FVF,
// pixel shader, texture on stage 0, lighting - summed per combination and logged every 3 s.
// Slots: 70-73 Draw*, 75 CreateVertexShader, 76 SetVertexShader, 87 CreatePixelShader, 88 SetPixelShader.
// DrawPrimitive(type, startVertex, primCount) has 3 arguments, DrawIndexedPrimitive(type, minIndex,
// numVertices, startIndex, primCount) 5 - a wrong count corrupts the caller's stack (__stdcall).
typedef HRESULT (__stdcall* DrawPrim_t)(void* dev, DWORD type, UINT start, UINT count);
typedef HRESULT (__stdcall* Draw_t)(void* dev, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e);
typedef HRESULT (__stdcall* DrawUP_t)(void* dev, DWORD type, UINT count, const void* data, UINT stride);
typedef HRESULT (__stdcall* DrawIUP_t)(void* dev, DWORD type, UINT minI, UINT nV, UINT count, const void* idx,
                                       DWORD fmt, const void* data, UINT stride);
typedef HRESULT (__stdcall* CreateVS_t)(void* dev, const DWORD* decl, const DWORD* func, DWORD* handle, DWORD usage);
typedef HRESULT (__stdcall* SetShader_t)(void* dev, DWORD handle);
typedef HRESULT (__stdcall* CreatePS_t)(void* dev, const DWORD* func, DWORD* handle);
static DrawPrim_t  o_drawPrim;
static Draw_t      o_drawIdx;
static DrawUP_t    o_drawUP;
static DrawIUP_t   o_drawIUP;
static CreateVS_t  o_createVS;
static SetShader_t o_setVS, o_setPS;
static CreatePS_t  o_createPS;
static DWORD       g_curVS, g_curPS;
// One row per (vertex shader / FVF, pixel shader, texture on stage 0, lighting, draw call, caller):
// the caller is the return address into the program, so Ghidra can take it from there.
struct CensusRow { DWORD vs, ps, tex, lit, kind, caller, draws, prims; };
static CensusRow   g_rows[96];
static int         g_nRows;
static DWORD       g_censusTick;

static void census(DWORD prims, char kind, void* caller)
{
    if (!g_census) return;
    DWORD tex = g_tex0 ? 1 : 0, c = (DWORD)(DWORD_PTR)caller;
    int i = 0;
    for (; i < g_nRows; ++i)
        if (g_rows[i].vs == g_curVS && g_rows[i].ps == g_curPS && g_rows[i].tex == tex && g_rows[i].lit == g_lighting &&
            g_rows[i].kind == (DWORD)kind && g_rows[i].caller == c) break;
    if (i == g_nRows && g_nRows < 96) {
        CensusRow r = { g_curVS, g_curPS, tex, g_lighting, (DWORD)kind, c, 0, 0 };
        g_rows[i] = r; ++g_nRows;
    }
    if (i < 96) { g_rows[i].draws++; g_rows[i].prims += prims; }
    DWORD now = GetTickCount();
    if (now - g_censusTick > 3000) {
        g_censusTick = now;
        for (int r = 0; r < g_nRows; ++r)
            if (g_rows[r].draws)
                shim_log("census: %c from 0x%08lx vs/fvf 0x%lx ps 0x%lx tex0 %lu lighting %lu - %lu draws, %lu primitives",
                         (char)g_rows[r].kind, g_rows[r].caller, g_rows[r].vs, g_rows[r].ps, g_rows[r].tex, g_rows[r].lit,
                         g_rows[r].draws, g_rows[r].prims);
        shim_log("census: ----");
        memset(g_rows, 0, sizeof g_rows); g_nRows = 0;
    }
}
// P DrawPrimitive, I DrawIndexedPrimitive, U DrawPrimitiveUP, X DrawIndexedPrimitiveUP
static HRESULT __stdcall draw_prim_hook(void* d, DWORD t, UINT s, UINT n) { census(n, 'P', _ReturnAddress()); return o_drawPrim(d, t, s, n); }
static HRESULT __stdcall draw_idx_hook(void* d, DWORD a, DWORD b, DWORD c, DWORD x, DWORD y) { census(y, 'I', _ReturnAddress()); return o_drawIdx(d, a, b, c, x, y); }
static HRESULT __stdcall draw_up_hook(void* d, DWORD t, UINT n, const void* p, UINT s) { census(n, 'U', _ReturnAddress()); return o_drawUP(d, t, n, p, s); }
static HRESULT __stdcall draw_iup_hook(void* d, DWORD t, UINT a, UINT b, UINT n, const void* i, DWORD f, const void* p, UINT s)
{ census(n, 'X', _ReturnAddress()); return o_drawIUP(d, t, a, b, n, i, f, p, s); }
static HRESULT __stdcall create_vs_hook(void* d, const DWORD* decl, const DWORD* func, DWORD* h, DWORD usage)
{
    HRESULT hr = o_createVS(d, decl, func, h, usage);
    if (g_census) {
        char line[512] = ""; int n = 0;
        for (int i = 0; decl && i < 24 && decl[i] != 0xFFFFFFFF; ++i) n += _snprintf(line + n, sizeof line - n - 1, " %08lx", decl[i]);
        shim_log("census: CreateVertexShader -> 0x%08lx handle 0x%lx, %s program, decl%s", hr, h ? *h : 0,
                 func ? "with a" : "no (fixed function)", line);
    }
    return hr;
}
static HRESULT __stdcall set_vs_hook(void* d, DWORD h) { g_curVS = h; return o_setVS(d, h); }

// Lights (slot 44 SetLight, 46 LightEnable), logged with [Debug] Census.
// D3DLIGHT8: type, diffuse RGBA, specular RGBA, ambient RGBA, position, direction, range, ...
typedef HRESULT (__stdcall* SetLight_t)(void* dev, DWORD index, const float* light);
typedef HRESULT (__stdcall* LightEnable_t)(void* dev, DWORD index, BOOL on);
static SetLight_t    o_setLight;
static LightEnable_t o_lightEnable;
static HRESULT __stdcall set_light_hook(void* d, DWORD i, const float* l)
{
    if (g_census && l) {
        static int n;
        if (n++ < 30) shim_log("census: SetLight %lu type %lu diffuse %.2f %.2f %.2f specular %.2f %.2f %.2f "
                               "position %g %g %g direction %g %g %g range %g att %g %g %g",
                               i, *(const DWORD*)l, l[1], l[2], l[3], l[5], l[6], l[7],
                               l[13], l[14], l[15], l[16], l[17], l[18], l[19], l[21], l[22], l[23]);
    }
    return o_setLight(d, i, l);
}
static HRESULT __stdcall light_enable_hook(void* d, DWORD i, BOOL on)
{
    if (g_census) {
        static DWORD maxOn; static int n;
        if (on && i + 1 > maxOn) { maxOn = i + 1; shim_log("census: LightEnable index %lu on (highest so far)", i); }
        if (n++ < 10) shim_log("census: LightEnable(%lu, %d)", i, on);
    }
    return o_lightEnable(d, i, on);
}

// Materials (slot 42 SetMaterial; D3DMATERIAL8 = diffuse, ambient, specular, emissive RGBA + power),
// logged with [Debug] Census.
typedef HRESULT (__stdcall* SetMaterial_t)(void* dev, const float* m);
static SetMaterial_t o_setMaterial;
static HRESULT __stdcall set_material_hook(void* d, const float* m)
{
    if (g_census && m) {
        static float seen[40][17]; static int n;
        bool known = false;
        for (int i = 0; i < n && !known; ++i) known = memcmp(seen[i], m, sizeof seen[i]) == 0;
        if (!known && n < 40) {
            memcpy(seen[n++], m, sizeof seen[0]);
            shim_log("census: material diffuse %.2f %.2f %.2f %.2f ambient %.2f %.2f %.2f specular %.2f %.2f %.2f emissive %.2f %.2f %.2f power %g",
                     m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14], m[16]);
        }
    }
    return o_setMaterial(d, m);
}
static HRESULT __stdcall create_ps_hook(void* d, const DWORD* func, DWORD* h)
{
    HRESULT hr = o_createPS(d, func, h);
    if (g_census) shim_log("census: CreatePixelShader -> 0x%08lx handle 0x%lx, version 0x%lx", hr, h ? *h : 0, func ? func[0] : 0);
    return hr;
}
static HRESULT __stdcall set_ps_hook(void* d, DWORD h) { g_curPS = h; return o_setPS(d, h); }

static void hook_device(void* device)
{
    if (!device) return;
    void** vt = *(void***)device;           // each device may have its own table: patch every one
    if (vt[50] == (void*)set_render_state_hook) return;
    DWORD old;
    if (VirtualProtect(&vt[14], 80 * sizeof(void*), PAGE_READWRITE, &old)) {
        if (!g_reset) g_reset = (Reset_t)vt[14];
        if (!g_present) g_present = (Present_t)vt[15];
        if (!g_createTexture) g_createTexture = (CreateTexture_t)vt[20];
        vt[20] = (void*)create_texture_hook;
        if (!g_setTexture) g_setTexture = (SetTexture_t)vt[61];
        if (!g_setTSS) g_setTSS = (SetTSS_t)vt[63];
        vt[61] = (void*)set_texture_hook;
        if (!o_drawPrim) { o_drawPrim = (DrawPrim_t)vt[70]; o_drawIdx = (Draw_t)vt[71]; o_drawUP = (DrawUP_t)vt[72]; o_drawIUP = (DrawIUP_t)vt[73];
                           o_createVS = (CreateVS_t)vt[75]; o_setVS = (SetShader_t)vt[76]; o_createPS = (CreatePS_t)vt[87]; o_setPS = (SetShader_t)vt[88]; }
        if (!o_setMaterial) o_setMaterial = (SetMaterial_t)vt[42];
        vt[42] = (void*)set_material_hook;
        if (!o_setLight) { o_setLight = (SetLight_t)vt[44]; o_lightEnable = (LightEnable_t)vt[46]; }
        vt[44] = (void*)set_light_hook; vt[46] = (void*)light_enable_hook;
        vt[70] = (void*)draw_prim_hook; vt[71] = (void*)draw_idx_hook; vt[72] = (void*)draw_up_hook; vt[73] = (void*)draw_iup_hook;
        vt[75] = (void*)create_vs_hook; vt[76] = (void*)set_vs_hook; vt[87] = (void*)create_ps_hook; vt[88] = (void*)set_ps_hook;
        vt[63] = (void*)set_tss_hook;
        if (!g_setTransform) g_setTransform = (SetTransform_t)vt[37];
        if (!g_setRenderState) g_setRenderState = (SetRenderState_t)vt[50];
        vt[14] = (void*)reset_hook;
        vt[15] = (void*)present_hook;
        vt[37] = (void*)set_transform_hook;
        if (!o_setViewport) o_setViewport = (SetViewport_t)vt[40];
        vt[40] = (void*)set_viewport_hook;
        vt[50] = (void*)set_render_state_hook;
        VirtualProtect(&vt[14], 80 * sizeof(void*), old, &old);
        shim_log("d3d8: device hooked, fog %s", g_fogMode == FOG_FIXED ? "fixed" : g_fogMode == FOG_ARCADE ? "arcade" : "off");
    }
}

static HRESULT __stdcall create_device_hook(void* self, UINT adapter, DWORD type, HWND focus, DWORD behavior,
                                            PresentParams8* pp, void** device)
{
    if (!pp) return g_createDevice(self, adapter, type, focus, behavior, pp, device);
    // Full screen on [Display] Screen: the Direct3D adapter whose monitor that is (slots 4
    // GetAdapterCount, 14 GetAdapterMonitor). Windowed needs no change - the window is placed there.
    if (g_display == DM_FULLSCREEN && g_screen > 1) {
        void** vt = *(void***)self;
        UINT n = ((UINT (__stdcall*)(void*))vt[4])(self);
        for (UINT a = 0; a < n; ++a)
            if (((HMONITOR (__stdcall*)(void*, UINT))vt[14])(self, a) == screen_monitor()) {
                if (a != adapter) shim_log("display: full screen on adapter %u (screen %d) instead of %u", a, g_screen, adapter);
                adapter = a;
                break;
            }
    }
    if (g_log[0]) diag_adapter(self, adapter);
    g_d3d = self; g_d3dAdapter = adapter; g_d3dType = type;    // for the antialiasing check (also on Reset)
    apply_display(pp);
    log_present_params("CreateDevice", adapter, type, behavior, pp);
    overlay_new_device();
    HRESULT hr = g_createDevice(self, adapter, type, focus, behavior, pp, device);
    shim_log("d3d8: CreateDevice -> 0x%08lx", hr);
    if (hr != 0 && to_32bit(pp)) {
        log_present_params("retry at 32 bits:", adapter, type, behavior, pp);
        hr = g_createDevice(self, adapter, type, focus, behavior, pp, device);
        shim_log("d3d8: CreateDevice -> 0x%08lx", hr);
    }
    if (hr == 0 && device) {
        hook_device(*device);
        g_gameWnd = pp->window ? pp->window : focus;
        if (!g_raceShownAt) g_raceShownAt = GetTickCount();
        void input_menu_window(HWND w);                  // GtInput.cpp: the menus' own keys
        input_menu_window(g_gameWnd);
        void net_race_window(HWND w);                    // GtNet.cpp: [Debug] SecondRace
        if (g_isRace) net_race_window(g_gameWnd);
        pointer_window(g_gameWnd);                       // the pointer back as soon as the game is not in front
        RECT mon;
        if (g_display == DM_BORDERLESS && g_gameWnd) cover_monitor(g_gameWnd, &mon);
    }
    return hr;
}

// Format questions (IDirect3D8::CheckDeviceFormat, slot 10), logged with [Debug] Census: an old
// engine that hears "no" for a texture format may fall back to a plain placeholder texture.
typedef HRESULT (__stdcall* CheckDeviceFormat_t)(void* self, UINT adapter, DWORD type, DWORD adapterFmt,
                                                 DWORD usage, DWORD rtype, DWORD fmt);
static CheckDeviceFormat_t o_checkFormat;
static HRESULT __stdcall check_format_hook(void* self, UINT adapter, DWORD type, DWORD adapterFmt,
                                           DWORD usage, DWORD rtype, DWORD fmt)
{
    HRESULT hr = o_checkFormat(self, adapter, type, adapterFmt, usage, rtype, fmt);
    if (g_census) {
        static int n;
        if (n++ < 80) shim_log("census: CheckDeviceFormat(display %lu, usage 0x%lx, resource %lu, format %lu) -> %s",
                               adapterFmt, usage, rtype, fmt, hr == 0 ? "yes" : "NO");
    }
    return hr;
}

// Display-mode list (IDirect3D8::GetAdapterModeCount slot 6, EnumAdapterModes slot 7).
// D3DDISPLAYMODE = width, height, refresh, format.
typedef UINT    (__stdcall* GetModeCount_t)(void* self, UINT adapter);
typedef HRESULT (__stdcall* EnumModes_t)(void* self, UINT adapter, UINT mode, UINT* m);
static GetModeCount_t o_modeCount;
static EnumModes_t    o_enumModes;
// Supersampling: a [Display] Resolution larger than any mode the screen offers (window / borderless
// only) is added to the end of the list, so the race's picker can choose it; Direct3D then shrinks
// the picture to the window.
static DWORD g_extraW, g_extraH;
static UINT __stdcall mode_count_hook(void* self, UINT adapter)
{
    UINT n = o_modeCount(self, adapter);
    if (g_census) shim_log("census: GetAdapterModeCount(%u) -> %u", adapter, n);
    return n + (g_extraW ? 1 : 0);
}
static HRESULT __stdcall enum_modes_hook(void* self, UINT adapter, UINT mode, UINT* m)
{
    if (g_extraW && m && mode == o_modeCount(self, adapter)) {
        m[0] = g_extraW; m[1] = g_extraH; m[2] = 60; m[3] = 22;   // X8R8G8B8
        return 0;
    }
    HRESULT hr = o_enumModes(self, adapter, mode, m);
    if (g_census && m && mode < 400) shim_log("census: mode %u = %ux%u %uHz format %u", mode, m[0], m[1], m[2], m[3]);
    return hr;
}

static void* __stdcall d3d_create_hook(UINT sdk)
{
    void* d3d = g_d3dCreate(sdk);
    shim_log("d3d8: Direct3DCreate8(%u) -> %p", sdk, d3d);
    if (d3d && !g_createDevice) {
        void** vt = *(void***)d3d;
        DWORD old;
        if (VirtualProtect(&vt[10], 6 * sizeof(void*), PAGE_READWRITE, &old)) {
            g_createDevice = (CreateDevice_t)vt[15];
            vt[15] = (void*)create_device_hook;
            o_checkFormat = (CheckDeviceFormat_t)vt[10];
            vt[10] = (void*)check_format_hook;
            VirtualProtect(&vt[10], 6 * sizeof(void*), old, &old);
        }
        if (VirtualProtect(&vt[6], 2 * sizeof(void*), PAGE_READWRITE, &old)) {
            o_modeCount = (GetModeCount_t)vt[6]; o_enumModes = (EnumModes_t)vt[7];
            vt[6] = (void*)mode_count_hook; vt[7] = (void*)enum_modes_hook;
            VirtualProtect(&vt[6], 2 * sizeof(void*), old, &old);
        }
    }
    return d3d;
}

// Points the host's import of dll!name at hook; returns the original, or NULL.
void* patch_import(const char* dll, const char* name, void* hook)
{
    BYTE* base = (BYTE*)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    HMODULE target = GetModuleHandleA(dll);
    void* real = target ? (void*)GetProcAddress(target, name) : NULL;
    if (!dir.VirtualAddress || !real) return NULL;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((char*)(base + d->Name), dll) != 0) continue;
        for (void** slot = (void**)(base + d->FirstThunk); *slot; slot++) {
            if (*slot != real) continue;
            DWORD old;
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return NULL;
            *slot = hook;
            VirtualProtect(slot, sizeof(void*), old, &old);
            return real;
        }
    }
    return NULL;
}

static bool bytes_are(DWORD va, const char* hex)
{
    const BYTE* p = (const BYTE*)va;
    for (size_t i = 0; hex[2 * i]; i++) {
        unsigned v; sscanf(hex + 2 * i, "%2x", &v);
        if (p[i] != (BYTE)v) return false;
    }
    return true;
}

// The end-race results panel (<STATS>.NetStats): the race sets its x to a fixed 118 layout units when
// the results first show (NFSHP2 0x4E4005 mov [edx+8], 76h; 0x4E3FFD the same into a local), which
// undid the HUD rule's shift - the leaderboard sat left of the middle on a wide screen (player report
// and owner screenshot 2026-12-30). The constant becomes 118 + E. Same-size, original bytes checked.
static void results_panel_centre(int extra)
{
    static bool done;
    if (done || extra <= 0) return;
    done = true;
    const DWORD at[2] = { 0x4E4005, 0x4E3FFD };
    const char* orig[2] = { "c7420876000000", "c744244c76000000" };
    const int imm[2] = { 3, 4 };                              // offset of the imm32 in each instruction
    int patched = 0;
    for (int k = 0; k < 2; ++k) {
        if (!bytes_are(at[k], orig[k])) continue;
        DWORD* p = (DWORD*)(at[k] + imm[k]); DWORD old;
        if (!VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) continue;
        *p = 118 + extra;
        VirtualProtect(p, 4, old, &old);
        ++patched;
    }
    FlushInstructionCache(GetCurrentProcess(), (void*)0x4E3FFD, 16);
    shim_log("widescreen: results panel at x %d (was 118)%s", 118 + extra, patched == 2 ? "" : " - NOT patched, other bytes");
}

static void engine_diagnostics(const char* logDir, const char* exeName)
{
    const BYTE* host = (const BYTE*)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(host + ((const IMAGE_DOS_HEADER*)host)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x4096D691) return;
    if (bytes_are(0x55B170, "a16c468d00")) {           // mov eax,[0x8D466C]
        _snprintf(g_englog, sizeof g_englog, "%s\\engine-%s.log", logDir, exeName);
        g_englog[sizeof g_englog - 1] = 0;
        *(void**)0x8D466C = (void*)engine_log;
        shim_log("engine: log -> %s", g_englog);
    }
    if (bytes_are(kFmtErr, "516a006a00")) {            // push ecx; push 0; push 0
        DWORD old;
        if (VirtualProtect((void*)kFmtErr, 5, PAGE_EXECUTE_READWRITE, &old)) {
            BYTE* p = (BYTE*)kFmtErr;
            p[0] = 0xE9;
            *(DWORD*)(p + 1) = (DWORD)fmt_err_detour - (kFmtErr + 5);
            VirtualProtect((void*)kFmtErr, 5, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)kFmtErr, 5);
        }
    }
}

// ---- widescreen, part 1: the 3D view ([Display] Widescreen=on (default) / off, NFSHP2.exe stamp 0x4096D691) ----
// 0x54A870 (EAGL viewport "set perspective", thiscall: horizontal field of view in degrees, aspect,
// near, far) builds the projection matrix and the culling planes. The arcade passes 4:3 shapes.
// For the main camera (its call returns to 0x407E28) the hook keeps the height of the view and
// widens it to the picture's shape (Hor+): tan(fov'/2) = tan(fov/2) * k, aspect' = aspect * k,
// k = (width / height) / (4 / 3). Mirror, reflections and other callers stay as they are.
// Every caller is logged once with its values (for the HUD work).
static bool g_widescreen;              // [Display] Widescreen
static const DWORD kPersp = 0x54A870, kPerspMainCam = 0x407E28;
typedef void (__fastcall* persp_t)(void* vp, void* edx, float fov, float aspect, float zn, float zf);
static persp_t g_persp;                  // trampoline: the 5 moved bytes + jump back

static void __fastcall persp_hook(void* vp, void* edx, float fov, float aspect, float zn, float zf)
{
    DWORD from = (DWORD)_ReturnAddress();
    static DWORD seen[16]; static int nSeen;
    bool known = false;
    for (int i = 0; i < nSeen; ++i) if (seen[i] == from) known = true;
    if (!known && nSeen < 16) {
        seen[nSeen++] = from;
        shim_log("widescreen: view set from 0x%08lx: fov %.2f, aspect %.4f, near %.2f, far %.0f", from, fov, aspect, zn, zf);
    }
    if (from == kPerspMainCam && g_bbH) {
        double k = ((double)g_bbW / g_bbH) / (4.0 / 3.0);
        if (k > 1.01) {
            const double pi = 3.14159265358979;
            fov = (float)(atan(tan(fov * pi / 360.0) * k) * 360.0 / pi);
            aspect = (float)(aspect * k);
        }
    }
    g_persp(vp, edx, fov, aspect, zn, zf);
}

// Widescreen, part 2: the HUD. 0x58F100 (cdecl: 800x600 layout rect, screen rect) sets the 2D
// layer's scale: x 0x6C59F0, y 0x6C59F4, offset x 0x8D8848 (screen pixels: screen = layout * scale
// + offset), inverses 0x6C59F8 / 0x6C59FC. Same globals as retail HP2's FE scale (hp2wsfix).
// After it: the x scale = the y scale, so the layout is wider than 800 (1067 at 16:9) and the HUD
// keeps its shape; guiload_hook spreads the elements over that width.
static const DWORD kFeView = 0x58F100;
typedef void (__cdecl* feview_t)(int layout, int screen);
static feview_t g_feView;

static void __cdecl feview_hook(int layout, int screen)
{
    // The 800x600 layout rect ("VIEWSPACE") is also the 2D layer's clip area: widen it to the
    // screen's shape first (1067 at 16:9), so the scale comes out equal both ways.
    int* lw = (int*)(layout + 0xC); int lh = *(int*)(layout + 0x10);
    int sw = *(int*)(screen + 0xC), sh = *(int*)(screen + 0x10);
    if (*lw == 800 && lh > 0 && sh > 0 && sw * 3 > sh * 4 + 8) {
        *lw = (int)((double)sw * lh / sh + 0.5);
        shim_log("widescreen: HUD layout %dx%d (was 800x%d)", *lw, lh, lh);
        results_panel_centre((*lw - 800) / 2);
    }
    g_feView(layout, screen);
    float* xs = (float*)0x6C59F0; float* ys = (float*)0x6C59F4; float* xinv = (float*)0x6C59F8;
    if (*ys > 0 && (*xs > *ys * 1.001f || *xs < *ys * 0.999f)) { *xs = *ys; *xinv = 1.0f / *xs; }   // rounding
}

// HUD at the screen edges. 0x58DE10 = GUI element load (thiscall: this = element, arg = its settings
// section, whose name such as "s1.HudText" is at section+8). The box is read early, the children are
// loaded at the end of the same call. Element: parent at +0x38, box at +0x60 = { vtable, y, x, w, h }
// relative to the parent. A parent clips its children to its box. With the layout E units wider at
// each side (feview_hook):
//   - a full-width container (x 0, w 800, not a picture) widens by 2E: "wide";
//   - a child of a wide element that touches the outer fifth moves to that edge: left (x < 160,
//     wholly left of the middle) 0, right (x + w > 640, wholly right of it) +2E; everything else
//     keeps its place in the middle 4:3 picture, +E. Parked boxes (x >= 800) stay.
//     (Until 2026-12-30 every element left / right of the middle went to the edge: groups in the
//     middle came apart - "5th        Place", the rating stars, the countdown lights; player report.)
//   - children of other elements are relative to them and stay.
static const DWORD kGuiLoad = 0x58DE10;
static bool g_hudLog;                    // [Debug] HudLayout = true
typedef int (__fastcall* guiload_t)(BYTE* el, void* edx, BYTE* section);
static guiload_t g_guiLoad;
struct GuiEl { BYTE* el; signed char picture, wide; char name[40]; };   // wide: -1 unknown
static GuiEl g_els[4096]; static int g_elNext;

static GuiEl* gui_el(BYTE* el, bool add)
{
    for (int i = 0; i < 4096; ++i) if (g_els[i].el == el) return &g_els[i];
    if (!add) return NULL;
    GuiEl* e = &g_els[g_elNext]; g_elNext = (g_elNext + 1) % 4096;
    e->el = el; e->picture = 0; e->wide = -1; e->name[0] = 0;
    return e;
}

static bool gui_wide(BYTE* el)                 // decided from the box as loaded (before our change)
{
    GuiEl* e = gui_el(el, false);
    if (!e) return false;
    if (e->wide < 0) {
        int* box = (int*)(el + 0x60);
        BYTE* parent = *(BYTE**)(el + 0x38);
        e->wide = !e->picture && box[2] == 0 && box[3] == 800 && (!parent || gui_wide(parent));
    }
    return e->wide == 1;
}

static int __fastcall guiload_hook(BYTE* el, void* edx, BYTE* section)
{
    const char* name = "";
    __try { name = *(const char**)(section + 8); if (!name) name = ""; (void)strlen(name); } __except (1) { name = ""; }
    const char* cls = strrchr(name, '.');
    GuiEl* e = gui_el(el, true);
    e->wide = -1;
    e->picture = cls && (strstr(cls, "Image") || strstr(cls, "Art"));
    lstrcpynA(e->name, name, sizeof e->name);
    int r = g_guiLoad(el, edx, section);
    if (!g_bbH) return r;
    int extra = (int)((g_bbW * 600.0 / g_bbH - 800.0) / 2.0 + 0.5);   // layout units at each side
    if (extra <= 0) return r;
    int* box = (int*)(el + 0x60);
    BYTE* parent = *(BYTE**)(el + 0x38);
    bool wide = gui_wide(el);
    int x = box[2], w = box[3], move = 0;
    if (!wide && parent && gui_wide(parent) && x < 800 && x + w > 0)
        move = (x + w <= 400 && x < 160) ? 0 : (x >= 400 && x + w > 640) ? 2 * extra : extra;
    box[2] += move;
    if (wide) box[3] += 2 * extra;
    static int lines;
    if (g_hudLog && lines++ < 600) {                     // [Debug] HudLayout: every element with its box
        GuiEl* pe = parent ? gui_el(parent, false) : NULL;
        shim_log("widescreen: HUD %s in %s box x %d y %d w %d h %d%s %+d", name, pe ? pe->name : "-", x, box[1], w, box[4], wide ? " wider" : "", move);
    } else if ((move || wide) && lines++ < 80) shim_log("widescreen: HUD %s%s %+d", name, wide ? " wider" : "", move);
    return r;
}

// Jump patch with a trampoline: the first n bytes (whole instructions, no relative jumps) move.
static void* jump_patch(DWORD at, int n, void* to)
{
    BYTE* t = (BYTE*)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    DWORD old;
    if (!t || !VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old)) return NULL;
    memcpy(t, (const void*)at, n);
    t[n] = 0xE9; *(DWORD*)(t + n + 1) = (at + n) - ((DWORD)t + n + 5);
    BYTE* p = (BYTE*)at;
    p[0] = 0xE9; *(DWORD*)(p + 1) = (DWORD)to - (at + 5);
    for (int i = 5; i < n; ++i) p[i] = 0x90;
    VirtualProtect((void*)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, n);
    return t;
}

// ---- the race's pause menu labels (Esc in the race) ----
// The arcade starts the race with -nofrontend, so the pause menu's "Quit to Windows" really goes
// back to the arcade menus (they save the records, like a finished race), and "Quit Race" makes
// the menus start the same race again (measured 2026-12-24). The English texts say so instead.
// Text\text.ENG (ASCII) and Text\unicodeText.ENG (UTF-16) are tables of offsets + zero-ended
// strings, so each new text replaces the old one in place (same length or shorter, rest zeros).
// The original file is kept as <file>.oem the first time. Runs before the race reads them.
static const struct { const char* from; const char* to; } kLabels[] = {
    { "Quit to Windows", "Back to Menu" },
    { "Quit Race", "Try Again" },
    { "Are you sure you want to exit to Windows?", "Go back to the menus?" },
    { "Do you really want to quit the race?", "Start this race again?" },
};

static int relabel(BYTE* d, DWORD n, bool wide)
{
    int done = 0;
    DWORD cw = wide ? 2 : 1;
    for (size_t k = 0; k < sizeof kLabels / sizeof kLabels[0]; ++k) {
        const char* from = kLabels[k].from; const char* to = kLabels[k].to;
        DWORD lf = (DWORD)strlen(from), lt = (DWORD)strlen(to);
        for (DWORD i = cw; i + (lf + 1) * cw <= n; i += cw) {
            bool hit = true;
            for (DWORD c = 0; c < cw && hit; ++c) if (d[i - cw + c]) hit = false;          // a string starts here
            for (DWORD j = 0; j < lf && hit; ++j)
                if (d[i + j * cw] != (BYTE)from[j] || (wide && d[i + j * cw + 1])) hit = false;
            for (DWORD c = 0; c < cw && hit; ++c) if (d[i + lf * cw + c]) hit = false;     // and ends there
            if (!hit) continue;
            memset(d + i, 0, lf * cw);
            for (DWORD j = 0; j < lt; ++j) d[i + j * cw] = (BYTE)to[j];
            ++done;
        }
    }
    return done;
}

static void pause_menu_labels(void)
{
    const char* files[2] = { "text.ENG", "unicodeText.ENG" };
    for (int f = 0; f < 2; ++f) {
        char path[MAX_PATH], oem[MAX_PATH];
        _snprintf(path, sizeof path, "%s\\Games\\HP2\\NFSHP2\\Text\\%s", g_root, files[f]); path[MAX_PATH - 1] = 0;
        HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD n = GetFileSize(h, NULL), got = 0;
        BYTE* d = n && n < (8u << 20) ? (BYTE*)malloc(n) : NULL;
        bool ok = d && ReadFile(h, d, n, &got, NULL) && got == n;
        CloseHandle(h);
        int changed = ok ? relabel(d, n, f == 1) : 0;
        if (changed) {
            _snprintf(oem, sizeof oem, "%s.oem", path); oem[MAX_PATH - 1] = 0;
            CopyFileA(path, oem, TRUE);                    // keeps the first original
            h = CreateFileA(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            DWORD w = 0;
            bool wrote = h != INVALID_HANDLE_VALUE && WriteFile(h, d, n, &w, NULL) && w == n;
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            shim_log("race: pause menu texts in %s %s (%d replaced; original kept as .oem)", files[f], wrote ? "renamed" : "NOT written", changed);
        }
        free(d);
    }
}

// The rear-view mirror: Cars\RearView.ini [texture] is a 128x128, 16-bit picture redrawn every third
// frame ([rendering] rate) - blurry on today's screens (player feedback 2026-12-30).
// [Graphics] Mirror = sharp (default: 512x512, 32-bit, every frame) | arcade (the disc's values).
// 512 stays below the depth buffer of the smallest window (800x600), which the mirror shares.
// The original file is kept as RearView.ini.oem the first time. Runs before the race reads it.
static void mirror_quality(const char* ini)
{
    char v[16] = "sharp";
    GetPrivateProfileStringA("Graphics", "Mirror", "sharp", v, sizeof v, ini);
    bool sharp = _stricmp(v, "arcade") != 0;
    char path[MAX_PATH], oem[MAX_PATH];
    _snprintf(path, sizeof path, "%s\\Games\\HP2\\NFSHP2\\Cars\\RearView.ini", g_root); path[MAX_PATH - 1] = 0;
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return;
    _snprintf(oem, sizeof oem, "%s.oem", path); oem[MAX_PATH - 1] = 0;
    CopyFileA(path, oem, TRUE);                            // keeps the first original
    const char* w = sharp ? "512" : "128";
    const char* bpp = sharp ? "32" : "16";
    const char* rate = sharp ? "1" : "3";
    char have[16];
    GetPrivateProfileStringA("texture", "width", "", have, sizeof have, path);
    if (strcmp(have, w) == 0) return;                      // already set
    WritePrivateProfileStringA("texture", "width", w, path);
    WritePrivateProfileStringA("texture", "height", w, path);
    WritePrivateProfileStringA("texture", "bpp", bpp, path);
    WritePrivateProfileStringA("rendering", "rate", rate, path);
    shim_log("race: rear-view mirror %s (%sx%s, %s-bit, redrawn every %s frame)", sharp ? "sharp" : "arcade", w, w, bpp,
             sharp ? "" : "3rd");
}

static void widescreen_attach(void)
{
    if (!g_widescreen) return;
    const BYTE* host = (const BYTE*)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(host + ((const IMAGE_DOS_HEADER*)host)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x4096D691 || !bytes_are(kPersp, "53568bf157")       // push ebx; push esi; mov esi,ecx; push edi
        || !bytes_are(kFeView, "558bec518b4508")) {                                        // push ebp; mov ebp,esp; push ecx; mov eax,[ebp+8]
        shim_log("widescreen: not this NFSHP2.exe build - left at 4:3");
        return;
    }
    g_persp = (persp_t)jump_patch(kPersp, 5, (void*)persp_hook);
    g_feView = (feview_t)jump_patch(kFeView, 7, (void*)feview_hook);
    if (bytes_are(kGuiLoad, "558bec6aff")) g_guiLoad = (guiload_t)jump_patch(kGuiLoad, 5, (void*)guiload_hook);   // push ebp; mov ebp,esp; push -1
    shim_log("widescreen: %s", g_persp && g_feView ? "on - 3D view and HUD follow the picture's shape" : "cannot patch - left at 4:3");
}

// ---- race resolution ([Display] Resolution, NFSHP2.exe stamp 0x4096D691) ----
// HP2's mode picker (0x5374C0 finds a mode in the adapter's list) is fixed to the cabinet's 800x600 in
// this build: it asks for 800x600 (16 then 32 bit), stores it, and a validator accepts only 800x600 -
// rendercaps.ini's ScreenModeIndex / Width / Height are overwritten. These 16 immediates, swapped in
// memory before the engine starts, make it pick the player's mode instead; the engine renders at that
// size itself (sharper 3D, not a stretched picture). The mode must be one the screen offers.
// The race's own rendercaps.ini ([Graphics] / [GraphicsFE] Width, Height) must say the same size:
// with 800x600 left there the race reset the device back to 800x600 two seconds in, its shader and
// texture cache went stale and the world drew untextured in the brown fog colour (2026-11-02).
static const struct { DWORD va; DWORD orig; } kResSites[] = {
    { 0x5375A3, 600 }, { 0x5375A8, 800 }, { 0x5375BF, 600 }, { 0x5375C4, 800 },   // push h, push w (16 / 32 bit)
    { 0x5375F8, 800 }, { 0x5375FF, 600 },                                         // mode.width / height = 800 / 600
    { 0x537712, 600 }, { 0x537717, 800 }, { 0x537730, 800 }, { 0x537737, 600 },   // second picker
    { 0x53788D, 800 }, { 0x537899, 600 },                                         // validator: mode == 800x600
    { 0x537D9D, 600 }, { 0x537DA2, 800 }, { 0x537DB9, 800 }, { 0x537DC0, 600 },   // third picker
};

// The modes the chosen screen ([Display] Screen) offers.
static bool screen_offers(DWORD w, DWORD h)
{
    MONITORINFOEXA mi; mi.cbSize = sizeof mi; GetMonitorInfoA(screen_monitor(), &mi);
    DEVMODEA dm; dm.dmSize = sizeof dm; dm.dmDriverExtra = 0;
    for (DWORD i = 0; EnumDisplaySettingsA(mi.szDevice, i, &dm); ++i)
        if (dm.dmPelsWidth == w && dm.dmPelsHeight == h && dm.dmBitsPerPel == 32) return true;
    return false;
}

// auto: the largest 4:3 mode (32 bit) the chosen screen offers, at most its current height.
// wide (the race with [Display] Widescreen=on): the screen's own shape instead of 4:3.
static bool auto_resolution(DWORD* w, DWORD* h, bool wide = false)
{
    MONITORINFOEXA mi; mi.cbSize = sizeof mi; GetMonitorInfoA(screen_monitor(), &mi);
    DWORD maxH = (DWORD)(mi.rcMonitor.bottom - mi.rcMonitor.top), bestH = 0, bestW = 0;
    DWORD sw = (DWORD)(mi.rcMonitor.right - mi.rcMonitor.left), sh = maxH;
    if (!wide) { sw = 4; sh = 3; }
    DEVMODEA dm; dm.dmSize = sizeof dm; dm.dmDriverExtra = 0;
    for (DWORD i = 0; EnumDisplaySettingsA(mi.szDevice, i, &dm); ++i)
        if (dm.dmBitsPerPel == 32 && dm.dmPelsWidth * sh == dm.dmPelsHeight * sw && dm.dmPelsHeight <= maxH && dm.dmPelsHeight > bestH)
            { bestH = dm.dmPelsHeight; bestW = dm.dmPelsWidth; }
    if (!bestH) return false;
    *w = bestW; *h = bestH;
    return true;
}

// [Display] Resolution = auto (default) | WxH | 800x600, for this screen: the size to render at.
// race = false (the menus): always 4:3, a wide size becomes 4:3 at its height (the menus have no
// wide layout). race with [Display] Widescreen=on: auto = the screen's own shape.
static void resolve_resolution(const char* ini, DWORD* pw, DWORD* ph, bool race = true)
{
    char v[32] = "";
    GetPrivateProfileStringA("Display", "Resolution", "auto", v, sizeof v, ini);
    DWORD w = 0, h = 0;
    bool parsed = sscanf(v, "%lux%lu", &w, &h) == 2 && w >= 320 && h >= 200;
    if (parsed && !race && w * 3 != h * 4) {         // menus: the 4:3 size at that height
        w = h * 4 / 3 / 8 * 8; h = w * 3 / 4;
        shim_log("display: menus at %lux%lu (4:3)", w, h);
    }
    if (_stricmp(v, "auto") == 0) {
        if (!auto_resolution(&w, &h, race && g_widescreen)) { w = 800; h = 600; }
    } else if (!parsed) {
        shim_log("display: Resolution=%s not understood - 800x600", v); w = 800; h = 600;
    } else if ((w != 800 || h != 600) && !screen_offers(w, h)) {
        if (g_display == DM_FULLSCREEN || w > 8192 || h > 8192) {
            shim_log("display: the screen does not offer %lux%lu - 800x600", w, h); w = 800; h = 600;
        } else {
            g_extraW = w; g_extraH = h;              // window / borderless: supersampling
            shim_log("display: %lux%lu is larger than the screen offers - drawn at that size and shrunk to the window", w, h);
        }
    }
    *pw = w; *ph = h;
}

// The race: the 16 picker immediates and its rendercaps.ini (rc) must say the same size.
static void patch_resolution(const char* ini, const char* rc)
{
    DWORD w, h;
    resolve_resolution(ini, &w, &h);
    if (w != 800 || h != 600) {
        const BYTE* host = (const BYTE*)GetModuleHandleA(NULL);
        const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(host + ((const IMAGE_DOS_HEADER*)host)->e_lfanew);
        if (nt->FileHeader.TimeDateStamp != 0x4096D691) { shim_log("display: unknown race build - 800x600"); w = 800; h = 600; }
        for (size_t i = 0; (w != 800 || h != 600) && i < sizeof kResSites / sizeof kResSites[0]; ++i)
            if (*(const DWORD*)kResSites[i].va != kResSites[i].orig) {
                shim_log("display: resolution code differs at 0x%06lX - 800x600", kResSites[i].va);
                w = 800; h = 600;
            }
    }
    char n[16];
    _snprintf(n, sizeof n, "%lu", w);
    WritePrivateProfileStringA("Graphics", "Width", n, rc); WritePrivateProfileStringA("GraphicsFE", "Width", n, rc);
    _snprintf(n, sizeof n, "%lu", h);
    WritePrivateProfileStringA("Graphics", "Height", n, rc); WritePrivateProfileStringA("GraphicsFE", "Height", n, rc);
    if (w == 800 && h == 600) { shim_log("display: race renders at 800x600"); return; }
    for (size_t i = 0; i < sizeof kResSites / sizeof kResSites[0]; ++i) {
        DWORD* p = (DWORD*)kResSites[i].va, old;
        if (VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) {
            *p = kResSites[i].orig == 800 ? w : h;
            VirtualProtect(p, 4, old, &old);
        }
    }
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    shim_log("display: race renders at %lux%lu", w, h);
}

static bool setting_on(const char* ini, const char* section, const char* key)
{
    char v[16] = "";
    GetPrivateProfileStringA(section, key, "", v, sizeof v, ini);
    return _stricmp(v, "true") == 0 || _stricmp(v, "on") == 0 || strcmp(v, "1") == 0;
}

static void attach(HMODULE self)
{
    if (!find_root(self)) return;   // not inside an install: leave the real registry alone
    char ini[MAX_PATH], exe[MAX_PATH] = "", dir[MAX_PATH];
    _snprintf(ini, sizeof ini, "%s\\nfsgt_settings.ini", g_root); ini[sizeof ini - 1] = 0;
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    char* b = strrchr(exe, '\\'); b = b ? b + 1 : exe;
    char* dot = strrchr(b, '.'); if (dot) *dot = 0;
    _snprintf(dir, sizeof dir, "%s\\LOG", g_root); dir[sizeof dir - 1] = 0;
    // [Debug] Log=true: <install>\LOG\gvrinput-<exe>.log
    if (setting_on(ini, "Debug", "Log")) {
        CreateDirectoryA(dir, NULL);
        _snprintf(g_log, sizeof g_log, "%s\\gvrinput-%s.log", dir, b); g_log[sizeof g_log - 1] = 0;
        WIN32_FILE_ATTRIBUTE_DATA fa;                       // every log file capped: start over above 8 MB
        if (GetFileAttributesExA(g_log, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (8u << 20)) DeleteFileA(g_log);
        shim_log("==== GVRInputRaw shim in %s (pid %lu), install %s", b, GetCurrentProcessId(), g_root);
        diag_attach();                                      // GtDiag.cpp: build, crash catcher, module scan
        engine_diagnostics(dir, b);
    }
    // [Debug] RegTrace=true: every registry call -> <install>\LOG\regtrace-<exe>-<pid>.log
    if (setting_on(ini, "Debug", "RegTrace")) {
        char path[MAX_PATH];
        CreateDirectoryA(dir, NULL);
        _snprintf(path, sizeof path, "%s\\regtrace-%s-%lu.log", dir, b, GetCurrentProcessId()); path[sizeof path - 1] = 0;
        privreg_trace(path);
        shim_log("registry: call trace -> %s", path);
    }
    privreg_attach(g_root, &kNfsgt, shim_log);
    guard_attach(ini);   // GtGuard.cpp: [General] Mode, cabinet tools, the per-user folder
    // Direct3D 8: 32-bit when 16-bit fails; [Display] Mode = window | borderless | fullscreen
    char dm[16] = "";
    GetPrivateProfileStringA("Display", "Mode", g_cabinet ? "fullscreen" : "borderless", dm, sizeof dm, ini);
    g_screen = GetPrivateProfileIntA("Display", "Screen", 1, ini);
    { int hp = GetPrivateProfileIntA("Display", "HidePointer", 3, ini); g_hidePointerMs = hp < 0 ? 0 : hp * 1000; }
    if (g_screen < 1) g_screen = 1;
    g_display = _stricmp(dm, "fullscreen") == 0 ? DM_FULLSCREEN : _stricmp(dm, "borderless") == 0 ? DM_BORDERLESS : DM_WINDOW;
    g_census = g_log[0] && setting_on(ini, "Debug", "Census");
    char ws[32] = "";
    GetPrivateProfileStringA("Display", "WindowSize", "", ws, sizeof ws, ini);
    if (ws[0] && _stricmp(ws, "auto") != 0 && sscanf(ws, "%ux%u", &g_winW, &g_winH) != 2) {
        g_winW = g_winH = 0;
        shim_log("display: WindowSize=%s not understood - auto", ws);
    }
    char hl[16] = "";
    GetPrivateProfileStringA("Display", "MenuHighlights", "off", hl, sizeof hl, ini);
    g_menuNoHighlights = _strnicmp(b, "UniverShell", 11) == 0 && _stricmp(hl, "arcade") != 0;
    char wsv[16] = "";                                // default on: no change on a 4:3 screen
    GetPrivateProfileStringA("Display", "Widescreen", "on", wsv, sizeof wsv, ini);
    g_widescreen = _stricmp(wsv, "off") != 0 && _stricmp(wsv, "false") != 0 && strcmp(wsv, "0") != 0;
    { char hl[8] = ""; GetPrivateProfileStringA("Debug", "HudLayout", "", hl, sizeof hl, ini); g_hudLog = _stricmp(hl, "true") == 0; }
    if (_strnicmp(b, "UniverShell", 11) == 0) {      // the menus at [Display] Resolution too
        DWORD w, h;
        resolve_resolution(ini, &w, &h, false);
        if (w != 800 || h != 600) { g_menuW = w; g_menuH = h; }
    }
    char fog[16] = "";
    GetPrivateProfileStringA("Display", "Fog", "fixed", fog, sizeof fog, ini);
    char gv[16] = "";
    GetPrivateProfileStringA("Graphics", "Antialias", "4", gv, sizeof gv, ini);
    g_aa = _stricmp(gv, "off") == 0 ? 0 : _stricmp(gv, "max") == 0 ? 16 : atoi(gv);   // max = the card's highest
    if (g_aa < 2) g_aa = 0; if (g_aa > 16) g_aa = 16;
    GetPrivateProfileStringA("Graphics", "TextureFilter", "anisotropic", gv, sizeof gv, ini);
    g_aniso = _stricmp(gv, "arcade") != 0;
    g_fogMode = _stricmp(fog, "arcade") == 0 ? FOG_ARCADE : _stricmp(fog, "off") == 0 ? FOG_OFF : FOG_FIXED;
    // The race builds its window from its own rendercaps.ini ([Graphics] Fullscreen=1: a screen-sized
    // popup; 0: an 800x600 window with a frame). Keep it in step with [Display] Mode before it reads it.
    g_isRace = _stricmp(b, "NFSHP2") == 0;
    if (_stricmp(b, "NFSHP2") == 0) {
        char rc[MAX_PATH];
        _snprintf(rc, sizeof rc, "%s\\UserData", g_root);                                  CreateDirectoryA(rc, NULL);
        _snprintf(rc, sizeof rc, "%s\\UserData\\EA Games", g_root);                        CreateDirectoryA(rc, NULL);
        _snprintf(rc, sizeof rc, "%s\\UserData\\EA Games\\Need For Speed Hot Pursuit 2", g_root); CreateDirectoryA(rc, NULL);
        lstrcatA(rc, "\\rendercaps.ini");
        WritePrivateProfileStringA("Graphics", "Fullscreen", g_display == DM_FULLSCREEN ? "1" : "0", rc);
        patch_resolution(ini, rc);                       // [Display] Resolution
        widescreen_attach();                             // [Display] Widescreen: wider 3D view
        pause_menu_labels();                             // "Quit to Windows" -> "Back to Menu" ...
        mirror_quality(ini);                             // [Graphics] Mirror
        void net_attach(const char* ini);               // GtNet.cpp: [Debug] Net / SecondRace
        net_attach(ini);
    }
    g_d3dCreate = (Direct3DCreate8_t)patch_import("d3d8.dll", "Direct3DCreate8", (void*)d3d_create_hook);
    shim_log("d3d8: device fix %s, display %s", g_d3dCreate ? "on" : "unavailable (no d3d8 import)",
             g_display == DM_FULLSCREEN ? "fullscreen" : g_display == DM_BORDERLESS ? "borderless" : "window");
    void lobby_attach(const char* ini, bool isShell);    // GtLobby.cpp: [Multiplayer] Mode
    g_isShell = _strnicmp(b, "UniverShell", 11) == 0;
    lobby_attach(ini, g_isShell);
    void overlay_attach(const char* ini);                // GtOverlay.cpp: [Multiplayer] LineupNames
    overlay_attach(ini);
    void sound_attach(const char* ini);                  // GtSound.cpp: [Sound] Background
    sound_attach(ini);
    {   // display scaling: the launcher passes HighDpiAware down (NfsgtLaunch setup_dpi); log what Windows gave us
        typedef HANDLE (WINAPI* GetCtx_t)(void); typedef int (WINAPI* Aware_t)(HANDLE);
        HMODULE u = GetModuleHandleA("user32.dll");
        GetCtx_t getCtx = u ? (GetCtx_t)GetProcAddress(u, "GetThreadDpiAwarenessContext") : NULL;
        Aware_t aware = u ? (Aware_t)GetProcAddress(u, "GetAwarenessFromDpiAwarenessContext") : NULL;
        int a = getCtx && aware ? aware(getCtx()) : -1;
        shim_log("display scaling: this program is %s, screen %dx%d", a > 0 ? "DPI-aware (sharp, real pixels)" : a == 0 ? "NOT DPI-aware (Windows stretches it)" : "of unknown DPI awareness",
                 GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    }
    input_attach(ini);   // GtInput.cpp: Xbox / PlayStation pad as the arcade wheel
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        // Pinned: the shim's own threads (pad, pause keys, backdrop, quit watcher, lobby, online) must
        // never run after the host frees the DLL - that crashes the program while it closes
        // (the event log then names "<dll>_unloaded", 2026-12-30).
        HMODULE self = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&DllMain, &self);
        attach(h);
    } else if (reason == DLL_PROCESS_DETACH) {
        void rumble_stop(void);                 // GtRumble.cpp: the pad motors off at the end
        rumble_stop();
    }
    return TRUE;
}
