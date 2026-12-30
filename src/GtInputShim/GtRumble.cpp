// ============================================================================
//  GtRumble.cpp  -  pad rumble in the race, from the race's own wheel force values
//
//  The arcade race computes force feedback for the cabinet wheel and writes it into
//  the input block it hands to GVRInputRawUpdate (NFSHP2 0x52A380, player 1 only,
//  not in a replay; RE 2026-12-30):
//    +0xA0 byte road rumble on, +0xA4 int its strength, +0xA8 int its period (us)
//    +0xAC byte impact on (one tick), +0xB0 int impact strength 0..100
//  rumble_frame() reads them once per frame on the game thread; a thread of its own
//  sends the motor values (a slow Bluetooth write never holds up the game).
//  [Controller] Rumble = 0..200 (percent; 0 = off, the default: owner 2026-12-30), RumbleCrash and
//  RumbleRoad = 0..200 (percent of each kind), RumbleFade = 50..2000 (ms a crash shake lasts).
//  [Debug] RumbleLog = true logs the values.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include "GtPad.h"

static int   g_pct = 0;                   // [Controller] Rumble (overall, percent; 0 = off)
static int   g_crashPct = 100, g_roadPct = 100, g_fadeMs = 300;
static bool  g_log;
static volatile LONG g_strong, g_light;   // wanted motor values 0..255
static volatile LONG g_lastFrame;         // GetTickCount of the last race frame
static DWORD g_impactEnd, g_impactStart;
static int   g_impactLevel;

// True while the race shows a replay or the pause menu (NFSHP2: [[0x83B4A0]+0x44]+0x8C replay;
// [[G+0x68]+0x2C] / [[G+0x6C]+0x48] paused). The block keeps its last values in a replay.
static bool race_quiet(void)
{
    __try {
        BYTE* g = *(BYTE**)0x83B4A0;
        if (!g) return true;
        BYTE* opt = *(BYTE**)(g + 0x44);
        if (opt && *(int*)(opt + 0x8C)) return true;
        BYTE* a = *(BYTE**)(g + 0x68);
        if (a && *(int*)(a + 0x2C)) return true;
        BYTE* b = *(BYTE**)(g + 0x6C);
        if (b && *(int*)(b + 0x48)) return true;
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

static DWORD WINAPI rumble_thread(LPVOID)
{
    int sentS = -1, sentL = -1;
    DWORD sentAt = 0;
    for (;;) {
        Sleep(15);
        DWORD now = GetTickCount();
        int s = g_strong, l = g_light;
        // No race frame for 250 ms (loading, finished, closing), or the game in the background: still.
        if (now - (DWORD)g_lastFrame > 250 || !pad_process_has_focus()) s = l = 0;
        if (s == sentS && l == sentL && (s + l == 0 || now - sentAt < 1000)) continue;
        if (pad_rumble(s, l) || (s == 0 && l == 0)) { sentS = s; sentL = l; sentAt = now; }
    }
}

void rumble_attach(const char* ini)
{
    auto clampi = [](int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; };
    g_pct      = clampi(GetPrivateProfileIntA("Controller", "Rumble", 0, ini), 0, 200);
    g_crashPct = clampi(GetPrivateProfileIntA("Controller", "RumbleCrash", 100, ini), 0, 200);
    g_roadPct  = clampi(GetPrivateProfileIntA("Controller", "RumbleRoad", 100, ini), 0, 200);
    g_fadeMs   = clampi(GetPrivateProfileIntA("Controller", "RumbleFade", 300, ini), 50, 2000);
    char v[16] = "";
    GetPrivateProfileStringA("Debug", "RumbleLog", "false", v, sizeof v, ini);
    g_log = !_stricmp(v, "true") || !strcmp(v, "1");
    if (!g_pct) { shim_log("rumble: off ([Controller] Rumble = 0)"); return; }
    shim_log("rumble: %d %%, crashes %d %%, rough ground %d %%, crash shake %d ms%s", g_pct, g_crashPct, g_roadPct, g_fadeMs,
             g_log ? ", values logged" : "");
    HANDLE t = CreateThread(NULL, 0, rumble_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

// Race thread, once per GVRInputRawUpdate, before the pad values go into the block.
void rumble_frame(const BYTE* buf)
{
    if (!g_pct || !buf) return;
    DWORD now = GetTickCount();
    InterlockedExchange(&g_lastFrame, (LONG)now);
    bool quiet = race_quiet();
    bool road = buf[0xA0] != 0;
    int roadStr = *(const int*)(buf + 0xA4), period = *(const int*)(buf + 0xA8);
    bool hit = buf[0xAC] != 0;
    int hitStr = *(const int*)(buf + 0xB0);

    if (g_log) {
        static DWORD lastLog; static int lastHit;
        if (hit && hitStr != lastHit) shim_log("rumble: impact %d", hitStr);
        lastHit = hit ? hitStr : 0;
        if (now - lastLog >= 1000) {
            lastLog = now;
            shim_log("rumble: road %d strength %d period %d us, weight %d/%d %d, %s", road, roadStr, period,
                     buf[0x88], *(const int*)(buf + 0x8C), *(const int*)(buf + 0x98), quiet ? "quiet" : "live");
        }
    }
    if (quiet) { InterlockedExchange(&g_strong, 0); InterlockedExchange(&g_light, 0); return; }

    // A crash: the heavy motor, as strong as the hit, fading out over RumbleFade ms.
    if (hit && hitStr > 0) {
        int lvl = hitStr > 100 ? 255 : hitStr * 255 / 100;
        if (now >= g_impactEnd || lvl > g_impactLevel) { g_impactLevel = lvl; g_impactStart = now; }
        g_impactEnd = now + g_fadeMs;
    }
    int strong = 0;
    if (now < g_impactEnd) strong = g_impactLevel * (int)(g_impactEnd - now) / g_fadeMs;
    // Rough ground (grass, gravel, kerbs): the small motor, stronger with speed.
    int light = 0;
    if (road && roadStr > 0) light = 60 + (roadStr > 100 ? 100 : roadStr) * 195 / 100;
    strong = strong * g_crashPct / 100 * g_pct / 100; light = light * g_roadPct / 100 * g_pct / 100;
    InterlockedExchange(&g_strong, strong > 255 ? 255 : strong);
    InterlockedExchange(&g_light, light > 255 ? 255 : light);
}

// Process end: the motors off (a pad keeps its last rumble otherwise).
void rumble_stop(void)
{
    if (g_pct) pad_rumble(0, 0);
}
