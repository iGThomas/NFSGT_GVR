// ============================================================================
//  GtInput.cpp  -  pad support for NFS GT (part of the GVRInputRaw.dll shim)
//
//  The OEM GVRInputRaw.dll (2004) drives the arcade only as "type 6": the USB I/O
//  board (gas, brake, buttons) plus a force-feedback DirectInput wheel (steering).
//  On a PC it falls back to the mouse (type 2), and NFSHP2.exe then ignores it
//  (it polls only when Init returns 0 with buf+0x30 == 6). The front end's wheel
//  and pedal calibration screen asks GetUncalibratedAxis(0 steer / 1 gas / 2 brake).
//
//  With a pad (GtPad.cpp) these exports become ours; the other 20 stay forwarded:
//    Init    front end (and the race in cabinet mode): OEM Init first; a real board +
//            wheel (type 6) wins and the pad stays off; else type 6 for the pad.
//            Race in game mode: type 6 without the OEM (its mouse driver would take the mouse).
//    Update  front end: OEM Update, then the pad over it.  Race: the pad alone.
//    GetUncalibratedAxis / Clear / Inc, ResetCalibration: the arcade's own rule on
//            the pad - steering is calibrated once swept to <= -118 and >= 117, gas
//            and brake once their travel exceeds 25 - remembered in
//            <install>\nfsgt_calibration.ini, so the screen asks once.
//    Cleanup only reaches the OEM when the OEM was initialised.
//  Front end without a pad: the keyboard is the wheel (read_keyboard) and, with no analog
//  device to calibrate, the calibration screen counts as done - no player gets stuck there.
//  Race without a pad: everything goes to the OEM (the engine's own keyboard driving).
//
//  Buffer (0xF0 bytes, OEM layout): +0x00 steering s16 (-128..127), +0x02 gas
//  0..255, +0x0C buttons, +0x30 type, +0x34 brake 0..255, +0x44/+0x46 raw gas /
//  brake, +0x48..+0x52 min/max steer, gas, brake. Button bits (OEM ini names):
//  4 START, 8 MUSIC, 9 LOOKBACK, 10 HORN, 16 VIEW, 17 EBRAKE, 18 SHIFTDOWN, 19 SHIFTUP.
//
//  Map: nfsgt_settings.ini [Controller] (race) and [Frontend] (menus),
//  action = pad buttons, e.g. "start = options cross". [Controller] Pad=false = off.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <tlhelp32.h>
#include "GtPad.h"
#include "GtWheel.h"

extern char g_root[MAX_PATH];        // GtInputShim.cpp: the install folder ("" = none)

typedef int  (__cdecl* Init_t)(HWND, BYTE*, const char*);
typedef int  (__cdecl* Update_t)(BYTE*);
typedef void (__cdecl* Void_t)(void);
typedef void (__cdecl* Buf_t)(BYTE*);
typedef int  (__cdecl* Axis_t)(short);

static HMODULE g_oem;
static bool    g_isShell, g_padMode, g_oemInit;
static bool    g_padOn;                         // [Controller] Pad (default true): pad reader started
// g_padMode = the shim drives the buffer (type 6): the front end always (pad and / or keyboard,
// unless real arcade hardware answers), the race only with a pad.
static int     g_uncal[3] = { 1, 1, 1 };       // our GetUncalibratedAxis answers (pad mode)
static int     g_seenMin[3], g_seenMax[3];      // pad sweep since the last reset
static unsigned g_map[32];                      // cabinet bit -> pad buttons
static char    g_calIni[MAX_PATH];

static FARPROC oem(const char* name)
{
    if (!g_oem) {
        char p[MAX_PATH];
        HMODULE self = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&oem, &self);
        GetModuleFileNameA(self, p, MAX_PATH);
        char* s = strrchr(p, '\\');
        lstrcpyA(s ? s + 1 : p, "GVRInputRaw_oem.dll");
        g_oem = LoadLibraryA(p);
        if (!g_oem) shim_log("input: cannot load %s (%lu)", p, GetLastError());
    }
    return g_oem ? GetProcAddress(g_oem, name) : NULL;
}

// ------------------------------------------------------------------ the button map
// Race START: the arcade build's manual CAR RESET (one per press; refused with another car close by or
// after the finish), also "continue" on timed screens. Not on Options: Options opens the pause menu
// (Esc), and START with it either reset the car or did nothing (RE 2026-12-30, NFSHP2 0x5268CE: in
// arcade mode the race takes reset from START bit 4 and skips its keyboard R binding). So START =
// Share / Back and the R key. Player report 2026-12-30: "car reset is missing".
static const struct { const char* name; int bit; const char* race; const char* front; } ACTIONS[] = {
    { "start",     4,  "share",    "options cross" },   // race: START = car reset (below)
    { "music",     8,  "dright",   "triangle" },
    { "lookback",  9,  "l1",       "l1" },
    { "horn",      10, "circle",   "circle" },
    { "view",      16, "r1",       "r1" },
    { "ebrake",    17, "cross",    "" },
    { "shiftdown", 18, "triangle", "" },
    { "shiftup",   19, "square",   "" },
};

static unsigned parse_buttons(const char* text)
{
    unsigned ub = 0;
    char buf[128]; lstrcpynA(buf, text, sizeof buf);
    for (char* t = strtok(buf, " ,+"); t; t = strtok(NULL, " ,+")) {
        for (char* c = t; *c; ++c) *c = (char)tolower((unsigned char)*c);
        unsigned bit = pad_button_bit(t);
        if (!bit) shim_log("input: unknown pad button '%s'", t);
        ub |= bit;
    }
    return ub;
}

// ------------------------------------------------------------------ the race's pause menu from a pad
// Esc opens the race's own pause menu (Resume, Try Again, options, Back to Menu); it reads only the
// keyboard. These pad buttons press its keys while held ([Controller], race only):
//   pause = options (Esc), menuup = dup (Up), menudown = ddown (Down), menuselect = cross (Enter).
// The keys are pressed through Windows (keybd_event) with this race in front; the race's driving
// keys (read_keyboard_race) ignore them, so D-pad up does not also accelerate.
static const struct { const char* name; BYTE vk; const char* def; } PAUSE_KEYS[] = {
    { "pause", VK_ESCAPE, "options" }, { "menuup", VK_UP, "dup" },
    { "menudown", VK_DOWN, "ddown" }, { "menuselect", VK_RETURN, "cross" },
};
static unsigned g_pauseMap[4];
static bool     g_pauseHeld[4];
static bool     g_injected[256];                // keys this shim holds down right now

static void load_pause_keys(const char* ini)
{
    char v[64], line[256] = "";
    for (int i = 0; i < 4; ++i) {
        GetPrivateProfileStringA("Controller", PAUSE_KEYS[i].name, PAUSE_KEYS[i].def, v, sizeof v, ini);
        g_pauseMap[i] = parse_buttons(v);
        _snprintf(line + strlen(line), sizeof line - strlen(line) - 1, " %s=%s", PAUSE_KEYS[i].name, v);
    }
    shim_log("input: pause menu keys%s", line);
}

static void press_key(BYTE vk, bool down)
{
    bool ext = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT;
    g_injected[vk] = down;
    keybd_event(vk, (BYTE)MapVirtualKeyA(vk, 0), (ext ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP), 0);
}

static bool our_window_in_front(void);

static void pause_keys(unsigned btn)
{
    bool front = our_window_in_front();
    for (int i = 0; i < 4; ++i) {
        bool want = front && g_pauseMap[i] && (btn & g_pauseMap[i]);
        if (want != g_pauseHeld[i]) {
            press_key(PAUSE_KEYS[i].vk, want); g_pauseHeld[i] = want;
            static int said;
            if (want && said++ < 12) shim_log("input: pad -> pause menu key %s", PAUSE_KEYS[i].name);
        }
    }
}

// The pause menu keys run on their own timer: while paused the race may stop calling Update, and
// then the D-pad never reached the menu (owner, PS4 pad, 2026-12-30: pause opened, up / down did not).
static bool pad_now(PadState* p);
static DWORD WINAPI pause_thread(LPVOID)
{
    for (;;) {
        Sleep(10);
        PadState p;
        pad_now(&p);
        pause_keys(p.btn);
    }
}
static void start_pause_thread(void)
{
    static bool started;
    if (started) return;
    started = true;
    HANDLE t = CreateThread(NULL, 0, pause_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

static void load_map(const char* ini)
{
    const char* section = g_isShell ? "Frontend" : "Controller";
    char v[128], line[512] = "";
    for (size_t i = 0; i < sizeof ACTIONS / sizeof ACTIONS[0]; ++i) {
        GetPrivateProfileStringA(section, ACTIONS[i].name, g_isShell ? ACTIONS[i].front : ACTIONS[i].race,
                                 v, sizeof v, ini);
        g_map[ACTIONS[i].bit] = parse_buttons(v);
        _snprintf(line + strlen(line), sizeof line - strlen(line) - 1, " %s=%s", ACTIONS[i].name, v);
    }
    shim_log("input: [%s]%s", section, line);
    if (!g_isShell) load_pause_keys(ini);
}

static unsigned cabinet_buttons(unsigned ub)
{
    unsigned out = 0;
    for (int bit = 0; bit < 32; ++bit)
        if (g_map[bit] & ub) out |= 1u << bit;
    return out;
}

// ------------------------------------------------------------------ calibration (arcade rule, on the pad)
static void save_calibration(void)
{
    if (!g_calIni[0]) return;
    for (int a = 0; a < 3; ++a) {
        char k[16], v[8];
        _snprintf(k, sizeof k, "Axis%d", a); _snprintf(v, sizeof v, "%d", g_uncal[a] ? 0 : 1);
        WritePrivateProfileStringA("Pad", k, v, g_calIni);
    }
}

static void load_calibration(void)
{
    if (!g_root[0]) return;
    _snprintf(g_calIni, sizeof g_calIni, "%s\\nfsgt_calibration.ini", g_root);
    g_calIni[sizeof g_calIni - 1] = 0;
    for (int a = 0; a < 3; ++a) {
        char k[16]; _snprintf(k, sizeof k, "Axis%d", a);
        g_uncal[a] = GetPrivateProfileIntA("Pad", k, 0, g_calIni) ? 0 : 1;
    }
    shim_log("input: pad calibration steer %s, gas %s, brake %s", g_uncal[0] ? "no" : "yes",
             g_uncal[1] ? "no" : "yes", g_uncal[2] ? "no" : "yes");
}

static void reset_sweep(int a) { g_seenMin[a] = 0x7FFF; g_seenMax[a] = -0x7FFF; }

static void track_sweep(int a, int v)
{
    if (v < g_seenMin[a]) g_seenMin[a] = v;
    if (v > g_seenMax[a]) g_seenMax[a] = v;
    bool done = a == 0 ? (g_seenMin[0] <= -118 && g_seenMax[0] >= 117) : (g_seenMax[a] - g_seenMin[a] > 25);
    if (done && g_uncal[a]) {
        g_uncal[a] = 0;
        shim_log("input: pad axis %d calibrated", a);
        save_calibration();
    }
}

// ------------------------------------------------------------------ overlay
static void put16(BYTE* buf, int off, int v) { *(short*)(buf + off) = (short)v; }

static void overlay(BYTE* buf, const PadState& p, unsigned extraButtons)
{
    int steer = p.steer < -128 ? -128 : p.steer > 127 ? 127 : p.steer;
    if (steer <= -127) steer = -128;                        // full lock reaches the OEM's -128
    int prevSteer = *(short*)(buf + 0x00);
    int prevGas = *(short*)(buf + 0x02), prevBrake = *(short*)(buf + 0x34);
    put16(buf, 0x08, prevSteer);
    put16(buf, 0x00, steer); put16(buf, 0x04, steer); put16(buf, 0x42, steer);
    put16(buf, 0x02, p.gas);   put16(buf, 0x0A, p.gas);   put16(buf, 0x06, p.gas - prevGas);
    put16(buf, 0x34, p.brake); put16(buf, 0x38, p.brake); put16(buf, 0x36, p.brake - prevBrake);
    put16(buf, 0x44, p.gas);   put16(buf, 0x46, p.brake);
    track_sweep(0, steer); track_sweep(1, p.gas); track_sweep(2, p.brake);
    put16(buf, 0x48, g_seenMin[0]); put16(buf, 0x4A, g_seenMax[0]);
    put16(buf, 0x4C, g_seenMin[1]); put16(buf, 0x4E, g_seenMax[1]);
    put16(buf, 0x50, g_seenMin[2]); put16(buf, 0x52, g_seenMax[2]);
    *(DWORD*)(buf + 0x10) = *(DWORD*)(buf + 0x0C);
    *(DWORD*)(buf + 0x0C) = cabinet_buttons(p.btn) | extraButtons;
}

// ------------------------------------------------------------------ the keyboard as an arcade wheel (front end)
// So a player without a pad can get through the menus. "Turn wheel to choose" steps once per turn
// and repeats while the wheel is held over (measured 2026-11-15), so Left / Right (or numpad 4 / 6)
// steer fully while held and centre when released; Up / Down (numpad 8 / 2) = gas / brake;
// Enter / Space = START (confirms like gas), V view, M music, B look back, H horn. Read only while
// this program's window is in front.
static bool key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static bool keyr(int vk) { return key(vk) && !g_injected[vk]; }   // a real key, not one this shim presses

static bool our_window_in_front(void)
{
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// ------------------------------------------------------------------ the menu wheel for keys and D-pad
// The menu screens read the arcade wheel's ANGLE (measured 2026-12-24 with [Debug] InputScript):
//   track select: angle 15 = middle track, 30..45 = one to the side, 64 = the end one;
//   car / colour ring: the highlight follows the angle over the visible cars, and turned far
//   (about 80 and more) the ring scrolls; 64 held for 3 s does not scroll.
// A key that steers only while held sends the track screen back to the middle on release. So the
// arrows / numpad 4 / 6 / D-pad turn a virtual wheel WITHOUT a spring, like the cabinet's:
//   a press turns it one notch (MenuStep) at once; held longer it keeps turning (MenuSpeed per
//   second) up to full lock, so the ring scrolls; released it stays, but at most MenuRest (64),
//   so nothing keeps scrolling. A confirm (START, or gas) centres it for the next screen.
//   A press while it already rests at MenuRest the same way turns it to full lock for MenuScroll ms:
//   the ring scrolls by one car / colour (measured 2026-12-30: 60..330 ms at full lock = exactly one;
//   64 = the last visible car). Before, the cars past the edge needed a held D-pad (owner report).
// A deflected stick or real wheel always wins. [Frontend] MenuStep = 32, MenuRest = 64,
// MenuSpeed = 250, MenuScroll = 120.
static int    g_mStep = 32, g_mRest = 64, g_mSpeed = 250, g_mScroll = 120;
static DWORD  g_menuPulseEnd;                    // full lock until then (a one-car scroll)
static double g_menuAngle;                       // -127..127
static int    g_menuDir;                         // the direction held (-1, 0, 1)
static DWORD  g_menuPressT, g_menuT;

static void load_menu_wheel(const char* ini)
{
    g_mStep  = GetPrivateProfileIntA("Frontend", "MenuStep", 32, ini);
    g_mRest  = GetPrivateProfileIntA("Frontend", "MenuRest", 64, ini);
    g_mSpeed = GetPrivateProfileIntA("Frontend", "MenuSpeed", 250, ini);
    g_mScroll = GetPrivateProfileIntA("Frontend", "MenuScroll", 120, ini);
    if (g_mScroll < 30 || g_mScroll > 300) g_mScroll = 120;
    if (g_mStep < 1 || g_mStep > 127) g_mStep = 32;
    if (g_mRest < g_mStep || g_mRest > 127) g_mRest = 64;
    if (g_mSpeed < 10 || g_mSpeed > 5000) g_mSpeed = 250;
    shim_log("input: menu wheel step %d, rest at most %d, speed %d per second, edge press scrolls %d ms", g_mStep, g_mRest, g_mSpeed, g_mScroll);
}

// dir: -1 / 0 / 1 from keys and D-pad; confirm: a START or gas press this frame. Returns the
// wheel angle, or 0x7FFF when it is centred and nothing is held (the stick / wheel is left alone).
static int menu_wheel(int dir, bool confirm)
{
    DWORD now = GetTickCount(), dt = now - g_menuT;
    g_menuT = now;
    if (dt > 100) dt = 100;
    if (confirm) { g_menuAngle = 0; g_menuPulseEnd = 0; }
    if (dir && dir != g_menuDir) {                       // a new press
        g_menuPressT = now;
        if (dir * g_menuAngle >= g_mRest - 0.5)          // already at the edge: scroll one
            g_menuPulseEnd = now + g_mScroll;
        else {                                           // one notch at once, at most to the edge
            g_menuAngle += dir * g_mStep;
            if (dir * g_menuAngle > g_mRest) g_menuAngle = dir * g_mRest;
        }
    } else if (dir && now - g_menuPressT > 300) {        // held: keep turning
        g_menuAngle += dir * (double)g_mSpeed * dt / 1000.0;
    }
    if (g_menuAngle > 127) g_menuAngle = 127;
    if (g_menuAngle < -127) g_menuAngle = -127;
    if (!dir) {                                          // released: stays, at most the rest angle
        if (g_menuAngle > g_mRest) g_menuAngle = g_mRest;
        if (g_menuAngle < -g_mRest) g_menuAngle = -g_mRest;
    }
    g_menuDir = dir;
    if (g_menuPulseEnd && (int)(now - g_menuPulseEnd) < 0) return g_menuAngle < 0 ? -127 : 127;
    g_menuPulseEnd = 0;
    int a = (int)(g_menuAngle < 0 ? g_menuAngle - 0.5 : g_menuAngle + 0.5);
    return a == 0 && !dir ? 0x7FFF : a;
}

// Merges the keyboard's axes into p (the pad's state, or zeros without a pad); returns the
// cabinet buttons it holds (bit numbers as in the buffer: 4 START, 8 MUSIC, 9 LOOKBACK, 10 HORN, 16 VIEW).
// The menu wheel (arrows, numpad 4 / 6, D-pad) is applied in GVRInputRawUpdate.
static unsigned read_keyboard(PadState* p)
{
    if (!our_window_in_front()) return 0;
    if (key(VK_UP) || key(VK_NUMPAD8))   p->gas = 255;
    if (key(VK_DOWN) || key(VK_NUMPAD2)) p->brake = 255;
    unsigned cab = 0;
    if (key(VK_RETURN) || key(VK_SPACE)) cab |= 1u << 4;
    if (key('M')) cab |= 1u << 8;
    if (key('B')) cab |= 1u << 9;
    if (key('H')) cab |= 1u << 10;
    if (key('V')) cab |= 1u << 16;
    return cab;
}

// ------------------------------------------------------------------ the keyboard in the race (next to a pad / wheel)
// With a pad or wheel the race reads only the arcade buffer, so its own keyboard driving is off.
// The race's keys (Controllers\defaults.ini, "keyboard") come back through the buffer: Left / Right
// steer (eased in: full lock after about 0.15 s, centre faster), Up / Down gas / brake (numpad
// 4 / 6 / 8 / 2 too), Space e-brake, A / Z shift up / down, C view, B look back, H horn, M music,
// R car reset (START). A deflected stick or wheel wins over the keys.
static int   g_kbRaceSteer;
static DWORD g_kbRaceT;

static unsigned read_keyboard_race(PadState* p)
{
    DWORD now = GetTickCount(), dt = now - g_kbRaceT;
    g_kbRaceT = now;
    if (dt > 100) dt = 100;
    if (!our_window_in_front()) { g_kbRaceSteer = 0; return 0; }
    int dir = (keyr(VK_RIGHT) || keyr(VK_NUMPAD6)) - (keyr(VK_LEFT) || keyr(VK_NUMPAD4));
    int target = dir * 127, step = (int)dt * (dir ? 850 : 1500) / 1000;
    if (step < 1) step = 1;
    if (g_kbRaceSteer < target) g_kbRaceSteer = g_kbRaceSteer + step > target ? target : g_kbRaceSteer + step;
    if (g_kbRaceSteer > target) g_kbRaceSteer = g_kbRaceSteer - step < target ? target : g_kbRaceSteer - step;
    if (p->steer == 0) p->steer = g_kbRaceSteer;
    if (keyr(VK_UP) || keyr(VK_NUMPAD8))   p->gas = 255;
    if (keyr(VK_DOWN) || keyr(VK_NUMPAD2)) p->brake = 255;
    unsigned cab = 0;
    if (keyr('R')) cab |= 1u << 4;                     // car reset (START); Enter stays the pause menu's key
    if (keyr('M')) cab |= 1u << 8;
    if (keyr('B')) cab |= 1u << 9;
    if (keyr('H')) cab |= 1u << 10;
    if (keyr('C')) cab |= 1u << 16;
    if (keyr(VK_SPACE)) cab |= 1u << 17;
    if (keyr('Z')) cab |= 1u << 18;
    if (keyr('A')) cab |= 1u << 19;
    return cab;
}

// ------------------------------------------------------------------ the menus' own keys
// UniverShell2 also reads the keyboard itself (window messages and GetKeyState): an arrow press
// stepped twice there (its own step + ours) and toggled AI / Feedback (seen 2026-11-15). The keys
// this shim handles in the menus reach them only through the arcade buffer: their messages are
// dropped and GetKeyState reports them up. Other keys pass unchanged.
static bool menu_key(UINT vk)
{
    switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
    case VK_NUMPAD2: case VK_NUMPAD4: case VK_NUMPAD6: case VK_NUMPAD8:
    case VK_RETURN: case VK_SPACE: case 'V': case 'M': case 'B': case 'H':
        return true;
    }
    return false;
}

typedef SHORT (WINAPI* GetKeyState_t)(int);
static GetKeyState_t g_getKeyState;
static SHORT WINAPI get_key_state_hook(int vk) { return menu_key((UINT)vk) ? 0 : g_getKeyState(vk); }

static WNDPROC g_menuProc;
static LRESULT CALLBACK menu_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if ((m == WM_KEYDOWN || m == WM_KEYUP) && menu_key((UINT)w)) return 0;
    if (m == WM_CHAR && w && (w == 13 || w == ' ' || strchr("vmbhVMBH", (int)w))) return 0;
    return CallWindowProcA(g_menuProc, h, m, w, l);
}

// GtInputShim.cpp, once the menus' Direct3D window exists.
void input_menu_window(HWND w)
{
    if (!g_isShell || g_menuProc || !w) return;
    g_menuProc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)menu_wndproc);
    shim_log("input: menu keys (arrows, numpad, Enter, Space, V M B H) only through the wheel and buttons");
}

// ------------------------------------------------------------------ test script (developer)
// [Debug] InputScript = 12:start 16:start 20:right 24:left*2.5 ... - presses that cabinet button /
// steers at that many seconds after Init, for 0.3 s or *seconds; half-left / half-right steer 50 %.
// So screens behind menus can be tested unattended.
static struct { DWORD at, len; char what[16]; } g_script[24];
static int   g_nScript;
static DWORD g_initTick;

static void load_script(const char* ini)
{
    char v[256] = "";
    GetPrivateProfileStringA("Debug", "InputScript", "", v, sizeof v, ini);
    for (char* t = strtok(v, " ,"); t && g_nScript < 24; t = strtok(NULL, " ,")) {
        char* c = strchr(t, ':');
        if (!c) continue;
        *c = 0;
        g_script[g_nScript].at = (DWORD)(atof(t) * 1000);
        char* star = strchr(c + 1, '*');
        g_script[g_nScript].len = star ? (DWORD)(atof(star + 1) * 1000) : 300;
        if (star) *star = 0;
        lstrcpynA(g_script[g_nScript].what, c + 1, sizeof g_script[0].what);
        ++g_nScript;
    }
    if (g_nScript) shim_log("input: test script with %d steps ([Debug] InputScript)", g_nScript);
}

bool lobby_auto_start();
static unsigned run_script(PadState* p)
{
    unsigned cab = 0;
    DWORD t = GetTickCount() - g_initTick;
    for (int i = 0; i < g_nScript; ++i) {
        if (t < g_script[i].at || t > g_script[i].at + g_script[i].len) continue;
        const char* w = g_script[i].what;
        if (!_stricmp(w, "start")) cab |= 1u << 4;
        else if (!_stricmp(w, "view")) cab |= 1u << 16;
        else if (!_stricmp(w, "left")) p->steer = -128;
        else if (!_stricmp(w, "right")) p->steer = 127;
        else if (!_stricmp(w, "half-left")) p->steer = -64;
        else if (!_stricmp(w, "half-right")) p->steer = 64;
        else if ((w[0] == 's' || w[0] == 'S') && (isdigit((unsigned char)w[1]) || w[1] == '-')) p->steer = atoi(w + 1);   // s40, s-100: exact angle
        else if (!_stricmp(w, "gas")) p->gas = 255;
        else if (!_stricmp(w, "brake")) p->brake = 255;
        else if (pad_button_bit(w)) p->btn |= pad_button_bit(w);   // a pad position: cross, dright ...
    }
    return cab;
}

// ------------------------------------------------------------------ quitting the game
// The arcade has no way out: the race ignores Alt+F4, and when the race dies the menus start it
// again. A watcher thread (both programs, any input mode) ends the whole game when, with this
// program in front: Alt+F4, or Q held 1 s, or the pad's Share + Options (Xbox Back + Start) held
// 2 s. Not Esc: in the race it opens the game's own pause menu, whose "Quit to Windows" returns
// cleanly to the menus (2026-12-24). In the race it ends the menus first (its parent), then itself; the launcher then
// writes its report, shows the taskbar again and exits.
static void quit_game(const char* why)
{
    shim_log("input: quit (%s) - ending the game", why);
    if (!g_isShell) {
        DWORD me = GetCurrentProcessId(), parent = 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32 pe; pe.dwSize = sizeof pe;
        if (snap != INVALID_HANDLE_VALUE) {
            for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
                if (pe.th32ProcessID == me) parent = pe.th32ParentProcessID;
            if (parent && Process32First(snap, &pe))
                do {
                    if (pe.th32ProcessID == parent && _strnicmp(pe.szExeFile, "UniverShell", 11) == 0) {
                        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, parent);
                        if (h) { TerminateProcess(h, 0); CloseHandle(h); shim_log("input: menus ended"); }
                    }
                } while (Process32Next(snap, &pe));
            CloseHandle(snap);
        }
    }
    TerminateProcess(GetCurrentProcess(), 0);
}

static DWORD WINAPI quit_watcher(LPVOID)
{
    DWORD escSince = 0, padSince = 0;
    for (;;) {
        Sleep(50);
        if (!our_window_in_front()) { escSince = padSince = 0; continue; }
        DWORD now = GetTickCount();
        if (key(VK_MENU) && key(VK_F4)) quit_game("Alt+F4");
        if (key('Q')) { if (!escSince) escSince = now; else if (now - escSince >= 1000) quit_game("Q held"); }
        else escSince = 0;
        PadState p;
        bool combo = g_padOn && pad_read(&p) && (p.btn & UB_SHARE) && (p.btn & UB_OPTIONS);
        if (combo) { if (!padSince) padSince = now; else if (now - padSince >= 2000) quit_game("pad Share + Options held"); }
        else padSince = 0;
    }
}

// ------------------------------------------------------------------ H-shifter (race)
// The arcade has only shift up / down (bits 19 / 18). A wheel's H-shifter gives the gear held
// (UB_GEAR1..4, GtWheel.cpp); a new gear becomes that many shift presses from the gear we think
// the car is in (1st at the start; up / down presses from the pad keep it in step). Neutral
// changes nothing. Each press is held 60 ms, then 60 ms released.
static int   g_gearNow = 1, g_shiftQueue = 0, g_lastGearBit = 0;
static DWORD g_shiftT;
static bool  g_shiftDown;

static unsigned hshifter(unsigned btn)
{
    static const unsigned gears[4] = { UB_GEAR1, UB_GEAR2, UB_GEAR3, UB_GEAR4 };
    int g = 0;
    for (int i = 0; i < 4; ++i) if (btn & gears[i]) g = i + 1;
    if (g && g != g_lastGearBit) {
        g_shiftQueue += g - g_gearNow;
        if (g != g_gearNow) shim_log("input: shifter gear %d (from %d)", g, g_gearNow);
        g_gearNow = g;
    }
    g_lastGearBit = g;
    unsigned up = g_map[19] & btn, down = g_map[18] & btn;     // pad shifts keep the count right
    static unsigned prevUp, prevDown;
    if (up && !prevUp && g_gearNow < 6) ++g_gearNow;
    if (down && !prevDown && g_gearNow > 1) --g_gearNow;
    prevUp = up; prevDown = down;
    DWORD now = GetTickCount();
    if (!g_shiftQueue && !g_shiftDown) return 0;
    if (now - g_shiftT < 60) return g_shiftDown ? (g_shiftQueue >= 0 ? 1u << 19 : 1u << 18) : 0;
    g_shiftT = now;
    if (g_shiftDown) {                                         // release, then the next press
        g_shiftDown = false;
        g_shiftQueue += g_shiftQueue > 0 ? -1 : 1;
        return 0;
    }
    if (!g_shiftQueue) return 0;
    g_shiftDown = true;
    return g_shiftQueue > 0 ? 1u << 19 : 1u << 18;
}

// ------------------------------------------------------------------ exports
static void detect_host(void)
{
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    const char* b = strrchr(exe, '\\'); b = b ? b + 1 : exe;
    g_isShell = _strnicmp(b, "UniverShell", 11) == 0;
}

// Called from DllMain (GtInputShim.cpp): start looking for a pad early.
// The arcade input file (<install>\system\nfshp2.ini, the GVRShell "Ini" value). The OEM
// GVRInputRaw tries 8 drivers in a fixed order - joystick, IOWarrior stick (both
// [JOYSTICK_BUTTONS]), the arcade board + wheel [IMMERSION_BUTTONS], mouse, GDI mouse, USB I/O
// stick, USB I/O, keyboard - and the first that starts wins. A driver is on unless its section
// says enabled=0 (GetPrivateProfileIntA default -1), so with no file the MOUSE won on a PC (type 2)
// and held the mouse in the menus. Game mode writes this file once: the PC drivers off (this shim
// reads pads, wheels and the keyboard itself), the arcade board and wheel left on. Cabinet mode
// and an existing file are left alone.
extern bool g_cabinet;              // GtGuard.cpp: [General] Mode = cabinet
extern char g_root[MAX_PATH];       // GtInputShim.cpp
static void write_arcade_input_ini(void)
{
    if (g_cabinet || !g_root[0]) return;
    char dir[MAX_PATH], path[MAX_PATH];
    _snprintf(dir, sizeof dir, "%s\\system", g_root); dir[sizeof dir - 1] = 0;
    _snprintf(path, sizeof path, "%s\\nfshp2.ini", dir); path[sizeof path - 1] = 0;
    CreateDirectoryA(dir, NULL);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;                     // there already (or the other program wrote it)
    static const char text[] =
        "; Arcade input drivers (written once by the GVR shim in game mode; delete it to get it again).\r\n"
        "; enabled=0 = off. Pads, wheels and the keyboard are read by the shim; the arcade I/O board\r\n"
        "; and wheel stay on. The arcade also keeps its wheel calibration here ([IMMERSION]).\r\n"
        "[JOYSTICK_BUTTONS]\r\nenabled=0\r\n[MOUSE_BUTTONS]\r\nenabled=0\r\n"
        "[GDI_MOUSE_BUTTONS]\r\nenabled=0\r\n[KEYBOARD_BUTTONS]\r\nenabled=0\r\n";
    DWORD w = 0;
    WriteFile(h, text, sizeof text - 1, &w, NULL);
    CloseHandle(h);
    shim_log("input: wrote %s (arcade joystick, mouse and keyboard drivers off)", path);
}

void input_attach(const char* settingsIni)
{
    detect_host();
    write_arcade_input_ini();
    char v[16] = "";
    GetPrivateProfileStringA("Controller", "Pad", "true", v, sizeof v, settingsIni);
    g_padOn = !(_stricmp(v, "false") == 0 || strcmp(v, "0") == 0);
    if (!g_padOn) shim_log("input: pad off ([Controller] Pad=false)");
    load_map(settingsIni);
    if (g_isShell) load_menu_wheel(settingsIni);
    load_script(settingsIni);
    load_calibration();
    for (int a = 0; a < 3; ++a) reset_sweep(a);
    if (g_padOn) pad_start(g_isShell);
    void rumble_attach(const char* ini);            // GtRumble.cpp
    if (g_padOn && !g_isShell) rumble_attach(settingsIni);
    if (g_isShell) {
        void* patch_import(const char* dll, const char* name, void* hook);   // GtInputShim.cpp
        g_getKeyState = (GetKeyState_t)patch_import("user32.dll", "GetKeyState", (void*)get_key_state_hook);
        if (!g_getKeyState) shim_log("input: GetKeyState not imported - menu keys not filtered there");
    }
    HANDLE qt = CreateThread(NULL, 0, quit_watcher, NULL, 0, NULL);   // runs once DllMain returns
    if (qt) CloseHandle(qt);
    g_padMode = g_padOn || g_isShell;   // decided for real in Init, once the first scan has run
}


// A pad right now (the front end also runs on the keyboard alone)
static bool pad_now(PadState* p)
{
    if (g_padOn && pad_read(p)) return true;
    memset(p, 0, sizeof *p);
    return false;
}

void video_install(void);           // GtVideo.cpp

extern "C" __declspec(dllexport) int __cdecl GVRInputRawInit(HWND hwnd, BYTE* buf, const char* game)
{
    if (g_isShell) video_install();   // the Indeo 5 codec for the menu videos (outside DllMain)
    g_initTick = GetTickCount();
    PadState p = { 0 };
    bool pad = false;
    if (g_padOn) { pad_wait_first_scan(3000); pad = pad_now(&p); }
    // The front end always runs on the overlay (pad and / or keyboard); the race only with a pad
    // (without one it keeps the engine's own keyboard driving).
    g_padMode = pad || g_isShell || g_nScript;   // a test script drives like a pad
    // The OEM goes first in the front end, in cabinet mode, and without a pad. Real arcade
    // hardware (USB I/O board + wheel = type 6) always wins over the pad.
    if (!g_padMode || g_isShell || g_cabinet) {
        Init_t f = (Init_t)oem("GVRInputRawInit");
        int rc = f ? f(hwnd, buf, game) : 2;
        g_oemInit = rc == 0;
        shim_log("input: OEM Init(%s) -> %d, type %d", game ? game : "?", rc, buf ? *(int*)(buf + 0x30) : -1);
        if (g_padMode && rc == 0 && buf && *(int*)(buf + 0x30) == 6) {
            g_padMode = false;
            shim_log("input: arcade I/O board and wheel found - they drive, the pad is off");
        }
        if (!g_padMode) return rc;
    }
    if (!buf) return 3;
    if (!g_isShell) {
        memset(buf, 0, 0xF0);
        LARGE_INTEGER q; QueryPerformanceFrequency(&q); *(LARGE_INTEGER*)(buf + 0x28) = q;
    }
    *(int*)(buf + 0x30) = 6;
    shim_log("input: %s drives %s as the arcade wheel (type 6)", pad ? (g_isShell ? "pad + keyboard" : "pad") : "keyboard",
             g_isShell ? "the front end" : "the race");
    return 0;
}

void rumble_frame(const BYTE* buf);                  // GtRumble.cpp: the race's wheel force -> pad rumble

extern "C" __declspec(dllexport) int __cdecl GVRInputRawUpdate(BYTE* buf)
{
    if (!g_padMode) { Update_t f = (Update_t)oem("GVRInputRawUpdate"); return f ? f(buf) : 1; }
    if (!buf) return 3;
    if (g_oemInit) {
        Update_t f = (Update_t)oem("GVRInputRawUpdate");
        if (f) f(buf);
        *(int*)(buf + 0x30) = 6;
    } else {
        *(LARGE_INTEGER*)(buf + 0x20) = *(LARGE_INTEGER*)(buf + 0x18);
        QueryPerformanceCounter((LARGE_INTEGER*)(buf + 0x18));
    }
    if (!g_isShell) rumble_frame(buf);
    PadState p;
    pad_now(&p);                      // unplugged: neutral values until it is back
    unsigned kb = (g_isShell ? read_keyboard(&p) : read_keyboard_race(&p)) | run_script(&p);
    if (g_isShell && lobby_auto_start()) kb |= 1u << 4;   // [Debug] AutoJoin
    if (g_isShell) {                                 // menus: arrows / numpad 4 / 6 / D-pad = the menu wheel
        bool front = our_window_in_front();
        int dir = (((p.btn & UB_DRIGHT) != 0) || (front && (key(VK_RIGHT) || key(VK_NUMPAD6))))
                - (((p.btn & UB_DLEFT) != 0) || (front && (key(VK_LEFT) || key(VK_NUMPAD4))));
        static bool prevStart;
        bool start = ((cabinet_buttons(p.btn) | kb) & (1u << 4)) != 0 || p.gas > 128;   // START or gas confirms
        int v = menu_wheel(dir, start && !prevStart);
        prevStart = start;
        if (v != 0x7FFF && (p.steer > -20 && p.steer < 20)) p.steer = v;   // a deflected stick / wheel wins
    }
    if (!g_isShell) { kb |= hshifter(p.btn); start_pause_thread(); }   // race: H-shifter; pad -> pause menu keys on a timer
    overlay(buf, p, kb);
    return 0;
}

extern "C" __declspec(dllexport) void __cdecl GVRInputRawCleanup(void)
{
    if (!g_padMode || g_oemInit) { Void_t f = (Void_t)oem("GVRInputRawCleanup"); if (f) f(); }
    g_oemInit = false;
}

bool wheel_present(void); bool wheel_steers(void);   // GtWheel.cpp

extern "C" __declspec(dllexport) int __cdecl GVRInputRawGetUncalibratedAxis(short axis)
{
    if (g_padMode) {
        // No analog device (keyboard only): nothing to calibrate, so the screen does not trap the player.
        PadState p;
        if (!pad_now(&p)) {
            static bool logged;
            if (!logged) { logged = true; shim_log("input: no pad - calibration reported done (keyboard only)"); }
            return 0;
        }
        // A pad's sticks and triggers have a fixed, known range: nothing to calibrate. The screen stays
        // for a wheel and pedals (their travel differs per model). A player was stuck there with an
        // Xbox pad (2026-12-30 feedback).
        bool wheelAxis = axis == 0 ? wheel_steers() : wheel_present();
        if (!wheelAxis) {
            static bool logged;
            if (!logged) { logged = true; shim_log("input: pad only - calibration reported done (a pad needs none)"); }
            return 0;
        }
        return axis >= 0 && axis < 3 ? g_uncal[axis] : 0;
    }
    Axis_t f = (Axis_t)oem("GVRInputRawGetUncalibratedAxis"); return f ? f(axis) : 0;
}

extern "C" __declspec(dllexport) int __cdecl GVRInputRawClearUncalibratedAxis(short axis)
{
    if (g_padMode && axis >= 0 && axis < 3 && g_uncal[axis]) { g_uncal[axis] = 0; save_calibration(); }
    Axis_t f = (Axis_t)oem("GVRInputRawClearUncalibratedAxis"); return f ? f(axis) : 0;
}

extern "C" __declspec(dllexport) int __cdecl GVRInputRawIncUncalibratedAxis(short axis)
{
    if (g_padMode && axis >= 0 && axis < 3) {
        g_uncal[axis] = 1; reset_sweep(axis); save_calibration();
        shim_log("input: axis %d to be calibrated again", axis);
    }
    Axis_t f = (Axis_t)oem("GVRInputRawIncUncalibratedAxis"); return f ? f(axis) : 0;
}

extern "C" __declspec(dllexport) void __cdecl GVRInputRawResetCalibration(BYTE* buf)
{
    if (!g_padMode || g_oemInit) { Buf_t f = (Buf_t)oem("GVRInputRawResetCalibration"); if (f) f(buf); }
    if (g_padMode) {
        for (int a = 1; a < 3; ++a) { g_uncal[a] = 1; reset_sweep(a); }   // OEM: gas and brake
        save_calibration();
        wheel_cal_reset();                                                 // PC pedals: their range again
        shim_log("input: calibration reset (gas, brake)");
    }
}
