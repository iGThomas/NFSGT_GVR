// ============================================================================
//  GtPad.cpp  -  pad reader for the NFS GT shim (GVRInputRaw.dll)
//
//  Xbox pads (or anything Steam Input presents as one) through XInput, and a
//  PS4 DualShock 4 or a Switch Pro Controller through raw HID, over USB or
//  Bluetooth. Found on a background thread, so the game threads never pay for
//  a device scan. A steering wheel (GtWheel.cpp) is found on the same thread and
//  merged into pad_read: its steering and pedals win, its buttons add to a pad's.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "GtPad.h"

#include "GtWheel.h"

static bool    g_isShell = false;
static CRITICAL_SECTION g_cs;              // pad state and the HID pad handle
static volatile LONG g_started = 0, g_ready = 0, g_firstPass = 0;
// pad buttons (UB_*) and PadState: GtPad.h

// steering -> -127..127 with the dead zone cut out (no jump at its edge)
static int scale_stick(int v, int deadzone, int full)
{
    int a = v < 0 ? -v : v;
    if (a <= deadzone) return 0;
    int s = (a - deadzone) * 127 / (full - deadzone);
    if (s > 127) s = 127;
    return v < 0 ? -s : s;
}
// trigger -> 0..255; a resting trigger must read exactly 0, because the race takes
// ANY nonzero pedal value over the keyboard
static int scale_trigger(int t)
{
    if (t <= 8) return 0;
    int s = (t - 8) * 255 / (255 - 8);
    return s > 255 ? 255 : s;
}

// ------------------------------------------------------------------ XInput (Xbox)
// Loaded dynamically so the DLL still loads where XInput is absent.
struct XINPUT_GAMEPAD_ { WORD wButtons; BYTE bLeftTrigger, bRightTrigger;
                         SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XINPUT_STATE_   { DWORD dwPacketNumber; XINPUT_GAMEPAD_ Gamepad; };
typedef DWORD (WINAPI *PFN_XInputGetState)(DWORD, XINPUT_STATE_*);
static PFN_XInputGetState pXInputGetState = NULL;
struct XINPUT_VIBRATION_ { WORD wLeftMotorSpeed, wRightMotorSpeed; };      // left = strong, right = light
typedef DWORD (WINAPI *PFN_XInputSetState)(DWORD, XINPUT_VIBRATION_*);
static PFN_XInputSetState pXInputSetState = NULL;
// The connected XInput user index, found by the discovery thread. XInputGetState on an
// EMPTY slot re-enumerates devices on every call (a 100%-CPU trap), so the
// game threads only ever ask a slot that is known to be connected.
static volatile LONG g_xiSlot = -1;

static void load_xinput(void)
{
    const char* names[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    for (int i = 0; i < 3; ++i) {
        HMODULE h = LoadLibraryA(names[i]);
        if (!h) continue;
        pXInputGetState = (PFN_XInputGetState)GetProcAddress(h, "XInputGetState");
        if (pXInputGetState) {
            pXInputSetState = (PFN_XInputSetState)GetProcAddress(h, "XInputSetState");
            shim_log("pad: XInput via %s", names[i]); return;
        }
    }
    shim_log("pad: XInput not available");
}

// ------------------------------------------------------------------ raw HID pads (DS4, Switch Pro)
// A PlayStation DS4 or a Nintendo Switch Pro Controller, read straight from HID. One pad at
// a time; the discovery thread opens it, the game threads drain its reports.
enum { HID_NONE, HID_DS4, HID_SWITCH };
static int        g_hidKind = HID_NONE;
static HANDLE     g_hid = INVALID_HANDLE_VALUE;
static OVERLAPPED g_ov;
static HANDLE     g_ev = NULL;
static bool       g_readPending = false;
// HID ReadFile must be given the collection's InputReportByteLength: USB = 64,
// Bluetooth much larger (547 seen). A short buffer makes the Bluetooth read fail.
static BYTE       g_rpt[1024];
static DWORD      g_rptLen = 78;
// For rumble (pad_rumble): the open pad's device path and output report size; the rumble thread
// writes through its own handle, so it never waits on the game threads' lock.
static char       g_hidPath[512];
static DWORD      g_hidOut = 0;
static bool       g_hidUsb = true;
static volatile LONG g_hidGen = 0;          // +1 each time a pad is opened
static int        g_hidSteer = 0, g_hidGas = 0, g_hidBrake = 0, g_hidRx = 0, g_hidRy = 0;
static unsigned   g_hidBtn = 0;

static const char* hid_name(int kind)
{
    return kind == HID_SWITCH ? "Switch Pro Controller" : "PlayStation controller";
}

// Switch Pro output: report 0x80 = USB-only commands; report 0x01 = a subcommand, after a
// packet counter and 8 bytes of neutral rumble. Written on the discovery thread before the
// pad is handed to the game threads, so nothing else uses the handle yet.
static bool switch_write(HANDLE h, DWORD outLen, const BYTE* data, DWORD n)
{
    BYTE buf[128] = { 0 };
    if (outLen > sizeof buf) outLen = sizeof buf;
    if (n > outLen) n = outLen;
    memcpy(buf, data, n);
    OVERLAPPED ov; memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    DWORD wr = 0;
    bool ok = WriteFile(h, buf, outLen, &wr, &ov) != 0;
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, 300) == WAIT_OBJECT_0) ok = GetOverlappedResult(h, &ov, &wr, FALSE) != 0;
        else { CancelIo(h); ok = false; }
    }
    CloseHandle(ov.hEvent);
    return ok;
}
static bool switch_subcommand(HANDLE h, DWORD outLen, BYTE cmd, BYTE arg)
{
    static BYTE counter = 0;
    BYTE r[12] = { 0x01, (BYTE)(counter++ & 0x0F), 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, cmd, arg };
    return switch_write(h, outLen, r, sizeof r);
}

// Wake a Switch Pro pad. Over USB it sends nothing until the handshake (0x80 0x02 / 0x03 /
// 0x02 / 0x04 = handshake, 3 Mbit, handshake, USB only - the order SDL uses). On both links,
// subcommand 0x03 0x30 switches it to the full report (12-bit sticks, 60 Hz+) and 0x30 0x01
// lights player LED 1, a visible sign that it worked. Without write access a Bluetooth pad
// still sends its simple report (0x3F), which latch_switch also reads.
static void switch_init(HANDLE h, DWORD outLen, bool usb)
{
    if (!outLen) { shim_log("pad: Switch Pro Controller is read-only - simple Bluetooth mode only"); return; }
    if (usb) {
        static const BYTE seq[4] = { 0x02, 0x03, 0x02, 0x04 };
        for (int i = 0; i < 4; ++i) {
            BYTE c[2] = { 0x80, seq[i] };
            if (!switch_write(h, outLen, c, 2)) { shim_log("pad: Switch Pro USB handshake step %d failed", i); return; }
            Sleep(60);
        }
    }
    bool full = switch_subcommand(h, outLen, 0x03, 0x30);
    Sleep(60);
    switch_subcommand(h, outLen, 0x30, 0x01);
    shim_log("pad: Switch Pro Controller over %s - full report mode %s", usb ? "USB" : "Bluetooth",
             full ? "requested" : "NOT set (simple Bluetooth mode)");
}

// Runs on the discovery thread. A pad exposes several HID top-level collections; open the
// GAMEPAD one (usage page 1, usage 5/4), falling back to the first interface of the vendor.
static void open_hid(void)
{
    GUID hidGuid; HidD_GetHidGuid(&hidGuid);
    HDEVINFO di = SetupDiGetClassDevsA(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (di == INVALID_HANDLE_VALUE) return;
    HANDLE found = INVALID_HANDLE_VALUE, fallback = INVALID_HANDLE_VALUE;
    char foundPath[512] = "", fallbackPath[512] = "";
    DWORD foundLen = 78, fallbackLen = 78, foundOut = 0, fallbackOut = 0;
    int foundKind = HID_NONE, fallbackKind = HID_NONE;
    bool foundUsb = false, fallbackUsb = false;

    SP_DEVICE_INTERFACE_DATA ifd; ifd.cbSize = sizeof(ifd);
    for (DWORD i = 0; found == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(di, NULL, &hidGuid, i, &ifd); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailA(di, &ifd, NULL, 0, &need, NULL);
        if (!need) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_A* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_A*)malloc(need);
        if (!det) continue;
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (SetupDiGetDeviceInterfaceDetailA(di, &ifd, det, need, NULL, NULL)) {
            HANDLE h = CreateFileA(det->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES at; at.Size = sizeof(at);
                int kind = HID_NONE;
                if (HidD_GetAttributes(h, &at)) {
                    if (at.VendorID == 0x054C) kind = HID_DS4;
                    else if (at.VendorID == 0x057E && at.ProductID == 0x2009) kind = HID_SWITCH;
                }
                if (kind == HID_SWITCH) {
                    // the Switch pad needs output reports: reopen with write access if allowed
                    HANDLE rw = CreateFileA(det->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                            FILE_FLAG_OVERLAPPED, NULL);
                    if (rw != INVALID_HANDLE_VALUE) { CloseHandle(h); h = rw; }
                }
                if (kind != HID_NONE) {
                    unsigned inLen = 0, outLen = 0, page = 0, usage = 0;
                    PHIDP_PREPARSED_DATA pp = NULL;
                    if (HidD_GetPreparsedData(h, &pp)) {
                        HIDP_CAPS caps;
                        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                            inLen = caps.InputReportByteLength; outLen = caps.OutputReportByteLength;
                            page = caps.UsagePage; usage = caps.Usage;
                        }
                        HidD_FreePreparsedData(pp);
                    }
                    DWORD len = (inLen > 0 && inLen <= sizeof(g_rpt)) ? inLen : 78;
                    // Bluetooth HID interfaces carry the HID service class GUID 00001124-... in their path
                    bool usb = strstr(det->DevicePath, "00001124") == NULL;
                    if (page == 0x01 && (usage == 0x05 || usage == 0x04)) {
                        found = h; foundLen = len; foundOut = outLen; foundKind = kind; foundUsb = usb;
                        lstrcpynA(foundPath, det->DevicePath, sizeof foundPath);
                        h = INVALID_HANDLE_VALUE;
                        shim_log("pad: %s VID %04X PID %04X, report %lu bytes", hid_name(kind), at.VendorID, at.ProductID, len);
                    } else if (fallback == INVALID_HANDLE_VALUE) {
                        fallback = h; fallbackLen = len; fallbackOut = outLen; fallbackKind = kind; fallbackUsb = usb;
                        lstrcpynA(fallbackPath, det->DevicePath, sizeof fallbackPath);
                        h = INVALID_HANDLE_VALUE;
                    }
                }
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            }
        }
        free(det);
    }
    SetupDiDestroyDeviceInfoList(di);

    if (found == INVALID_HANDLE_VALUE && fallback != INVALID_HANDLE_VALUE) {
        found = fallback; foundLen = fallbackLen; foundOut = fallbackOut; foundKind = fallbackKind; foundUsb = fallbackUsb;
        lstrcpynA(foundPath, fallbackPath, sizeof foundPath);
        fallback = INVALID_HANDLE_VALUE;
        shim_log("pad: %s HID interface without gamepad usage - using it as a fallback", hid_name(foundKind));
    }
    if (fallback != INVALID_HANDLE_VALUE) CloseHandle(fallback);
    if (found == INVALID_HANDLE_VALUE) return;

    if (foundKind == HID_DS4) {
        // Bluetooth DS4 sends only the basic report until feature 0x02 is read; that read
        // switches it to the full report (id 0x11) the decoder needs. Harmless over USB.
        BYTE feat[64] = { 0x02 };
        HidD_GetFeature(found, feat, sizeof(feat));
    } else {
        switch_init(found, foundOut, foundUsb);
    }

    EnterCriticalSection(&g_cs);
    g_hid = found; g_hidKind = foundKind; g_rptLen = foundLen; g_readPending = false;
    lstrcpynA(g_hidPath, foundPath, sizeof g_hidPath); g_hidOut = foundOut; g_hidUsb = foundUsb;
    InterlockedIncrement(&g_hidGen);
    memset(&g_ov, 0, sizeof g_ov); g_ov.hEvent = g_ev;
    g_hidSteer = 0; g_hidGas = 0; g_hidBrake = 0; g_hidRx = 0; g_hidRy = 0; g_hidBtn = 0;
    LeaveCriticalSection(&g_cs);
}

static unsigned hat_buttons(int hat)                 // 0 = up, clockwise; 8+ = centred
{
    unsigned ub = 0;
    if (hat == 0 || hat == 1 || hat == 7) ub |= UB_DUP;
    if (hat == 1 || hat == 2 || hat == 3) ub |= UB_DRIGHT;
    if (hat == 3 || hat == 4 || hat == 5) ub |= UB_DDOWN;
    if (hat == 5 || hat == 6 || hat == 7) ub |= UB_DLEFT;
    return ub;
}

// One DS4 input report -> latched state. USB: report 0x01, payload at +1.
// Bluetooth: report 0x11, the same block 2 bytes later.
static void latch_ds4(DWORD len)
{
    int o;
    if (g_rpt[0] == 0x11)      o = 2;
    else if (g_rpt[0] == 0x01) o = 0;
    else return;
    if ((DWORD)(o + 10) > len) return;

    g_hidSteer = scale_stick((int)g_rpt[o + 1] - 128, 8, 127);   // left stick X
    g_hidRx    = scale_stick((int)g_rpt[o + 3] - 128, 8, 127);   // right stick X
    g_hidRy    = scale_stick(128 - (int)g_rpt[o + 4], 8, 127);   // right stick Y (HID: 0 = up)
    g_hidBrake = scale_trigger(g_rpt[o + 8]);                    // L2
    g_hidGas   = scale_trigger(g_rpt[o + 9]);                    // R2

    // byte 5 = hat (low nibble) + face buttons, byte 6 = shoulders/sticks, byte 7 = PS
    int b5 = g_rpt[o + 5], b6 = g_rpt[o + 6], b7 = g_rpt[o + 7];
    unsigned ub = hat_buttons(b5 & 0x0F);
    if (b5 & 0x10) ub |= UB_SQUARE;   if (b5 & 0x20) ub |= UB_CROSS;
    if (b5 & 0x40) ub |= UB_CIRCLE;   if (b5 & 0x80) ub |= UB_TRIANGLE;
    if (b6 & 0x01) ub |= UB_L1;       if (b6 & 0x02) ub |= UB_R1;
    if (b6 & 0x04) ub |= UB_L2;       if (b6 & 0x08) ub |= UB_R2;
    if (b6 & 0x10) ub |= UB_SHARE;    if (b6 & 0x20) ub |= UB_OPTIONS;
    if (b6 & 0x40) ub |= UB_L3;       if (b6 & 0x80) ub |= UB_R3;
    if (b7 & 0x01) ub |= UB_PS;
    g_hidBtn = ub;
}

// One Switch Pro input report -> latched state. Buttons map by POSITION, like the Xbox pad:
// B (bottom) = Cross, A (right) = Circle, Y (left) = Square, X (top) = Triangle.
//   0x30 full report (and the 0x21 subcommand replies, which carry the same block):
//     3 = Y X B A SR SL R ZR, 4 = - + RS LS Home Capture, 5 = down up right left SR SL L ZL,
//     6..8 / 9..11 = left / right stick, two 12-bit values each (centre ~2048, up = larger).
//   0x3F simple Bluetooth report (before the mode switch):
//     1 = B A Y X L R ZL ZR, 2 = - + LS RS Home Capture, 3 = hat, 4..11 = 16-bit LX LY RX RY.
// ZL / ZR are digital: full gas / brake while held ([Controller] Pedals = rightstick for analog).
static void latch_switch(DWORD len)
{
    unsigned ub = 0;
    if ((g_rpt[0] == 0x30 || g_rpt[0] == 0x21) && len >= 12) {
        int r = g_rpt[3], s = g_rpt[4], l = g_rpt[5];
        if (r & 0x01) ub |= UB_SQUARE;   if (r & 0x02) ub |= UB_TRIANGLE;
        if (r & 0x04) ub |= UB_CROSS;    if (r & 0x08) ub |= UB_CIRCLE;
        if (r & 0x40) ub |= UB_R1;       if (r & 0x80) ub |= UB_R2;
        if (s & 0x01) ub |= UB_SHARE;    if (s & 0x02) ub |= UB_OPTIONS;
        if (s & 0x04) ub |= UB_R3;       if (s & 0x08) ub |= UB_L3;
        if (s & 0x10) ub |= UB_PS;       if (s & 0x20) ub |= UB_CAPTURE;
        if (l & 0x01) ub |= UB_DDOWN;    if (l & 0x02) ub |= UB_DUP;
        if (l & 0x04) ub |= UB_DRIGHT;   if (l & 0x08) ub |= UB_DLEFT;
        if (l & 0x40) ub |= UB_L1;       if (l & 0x80) ub |= UB_L2;
        const BYTE* L = g_rpt + 6; const BYTE* R = g_rpt + 9;
        int lx = L[0] | ((L[1] & 0x0F) << 8);
        int rx = R[0] | ((R[1] & 0x0F) << 8), ry = (R[1] >> 4) | (R[2] << 4);
        g_hidSteer = scale_stick(lx - 2048, 200, 1500);
        g_hidRx    = scale_stick(rx - 2048, 200, 1500);
        g_hidRy    = scale_stick(ry - 2048, 200, 1500);
    } else if (g_rpt[0] == 0x3F && len >= 12) {
        int b1 = g_rpt[1], b2 = g_rpt[2];
        ub = hat_buttons(g_rpt[3]);
        if (b1 & 0x01) ub |= UB_CROSS;   if (b1 & 0x02) ub |= UB_CIRCLE;
        if (b1 & 0x04) ub |= UB_SQUARE;  if (b1 & 0x08) ub |= UB_TRIANGLE;
        if (b1 & 0x10) ub |= UB_L1;      if (b1 & 0x20) ub |= UB_R1;
        if (b1 & 0x40) ub |= UB_L2;      if (b1 & 0x80) ub |= UB_R2;
        if (b2 & 0x01) ub |= UB_SHARE;   if (b2 & 0x02) ub |= UB_OPTIONS;
        if (b2 & 0x04) ub |= UB_L3;      if (b2 & 0x08) ub |= UB_R3;
        if (b2 & 0x10) ub |= UB_PS;      if (b2 & 0x20) ub |= UB_CAPTURE;
        int lx = g_rpt[4] | (g_rpt[5] << 8), rx = g_rpt[8] | (g_rpt[9] << 8), ry = g_rpt[10] | (g_rpt[11] << 8);
        g_hidSteer = scale_stick(lx - 32768, 3000, 32767);
        g_hidRx    = scale_stick(rx - 32768, 3000, 32767);
        g_hidRy    = scale_stick(32768 - ry, 3000, 32767);           // HID: 0 = up
    } else return;
    g_hidGas   = (ub & UB_R2) ? 255 : 0;
    g_hidBrake = (ub & UB_L2) ? 255 : 0;
    // Menus only: on a Switch pad the operator menu is on Minus, not Plus (Plus stays the race's
    // Start). So in the front end the two report each other's position: Minus = Options.
    if (g_isShell) {
        unsigned plus = ub & UB_OPTIONS, minus = ub & UB_SHARE;
        ub &= ~(UB_OPTIONS | UB_SHARE);
        if (minus) ub |= UB_OPTIONS;
        if (plus)  ub |= UB_SHARE;
    }
    g_hidBtn = ub;
}

static void latch_hid(DWORD len)
{
    if (g_hidKind == HID_SWITCH) latch_switch(len);
    else                         latch_ds4(len);
}

static void close_hid(const char* why)
{
    CancelIo(g_hid);
    CloseHandle(g_hid);
    g_hid = INVALID_HANDLE_VALUE; g_readPending = false;
    shim_log("pad: %s closed (%s)", hid_name(g_hidKind), why);
}

// Non-blocking overlapped pump, under g_cs: drain finished reports, keep one read pending.
static void pump_hid(void)
{
    for (int guard = 0; guard < 16 && g_hid != INVALID_HANDLE_VALUE; ++guard) {
        if (g_readPending) {
            DWORD rd = 0;
            if (!GetOverlappedResult(g_hid, &g_ov, &rd, FALSE)) {
                if (GetLastError() == ERROR_IO_INCOMPLETE) return;      // still waiting
                close_hid("read failed - unplugged?");
                return;
            }
            g_readPending = false;
            if (rd >= 10) latch_hid(rd);
        }
        ResetEvent(g_ev);
        DWORD rd = 0;
        if (ReadFile(g_hid, g_rpt, g_rptLen, &rd, &g_ov)) {
            if (rd >= 10) latch_hid(rd);        // completed at once; loop for a fresher one
        } else if (GetLastError() == ERROR_IO_PENDING) {
            g_readPending = true;
            return;
        } else {
            close_hid("device gone");
            return;
        }
    }
}

// Finds pads in the background (and again after an unplug), so the game threads never pay
// for an XInput slot scan or a HID enumeration.
static DWORD WINAPI discovery_thread(LPVOID)
{
    for (;;) {
        if (g_xiSlot < 0 && pXInputGetState) {
            for (DWORD i = 0; i < 4; ++i) {
                XINPUT_STATE_ xs;
                if (pXInputGetState(i, &xs) == ERROR_SUCCESS) {
                    InterlockedExchange(&g_xiSlot, (LONG)i);
                    shim_log("pad: Xbox controller on XInput user %lu", i);
                    break;
                }
            }
        }
        if (g_xiSlot < 0 && g_hid == INVALID_HANDLE_VALUE) open_hid();
        wheel_discover();                       // GtWheel.cpp: a DirectInput steering wheel
        InterlockedExchange(&g_firstPass, 1);
        Sleep(1500);
    }
}

// Under g_cs. XInput first (an Xbox pad, or a pad that Steam Input presents as one),
// then the raw-HID pad (DS4 or Switch Pro).
static void read_pad(PadState* p)
{
    memset(p, 0, sizeof *p);
    LONG slot = g_xiSlot;
    if (slot >= 0 && pXInputGetState) {
        XINPUT_STATE_ xs;
        if (pXInputGetState((DWORD)slot, &xs) == ERROR_SUCCESS) {
            const XINPUT_GAMEPAD_& g = xs.Gamepad;
            p->steer = scale_stick(g.sThumbLX, 6000, 32767);
            p->rx    = scale_stick(g.sThumbRX, 6000, 32767);
            p->ry    = scale_stick(g.sThumbRY, 6000, 32767);
            p->gas   = scale_trigger(g.bRightTrigger);
            p->brake = scale_trigger(g.bLeftTrigger);
            WORD w = g.wButtons; unsigned ub = 0;
            if (w & 0x1000) ub |= UB_CROSS;    if (w & 0x2000) ub |= UB_CIRCLE;
            if (w & 0x4000) ub |= UB_SQUARE;   if (w & 0x8000) ub |= UB_TRIANGLE;
            if (w & 0x0100) ub |= UB_L1;       if (w & 0x0200) ub |= UB_R1;
            if (w & 0x0020) ub |= UB_SHARE;    if (w & 0x0010) ub |= UB_OPTIONS;
            if (w & 0x0040) ub |= UB_L3;       if (w & 0x0080) ub |= UB_R3;
            if (w & 0x0001) ub |= UB_DUP;      if (w & 0x0002) ub |= UB_DDOWN;
            if (w & 0x0004) ub |= UB_DLEFT;    if (w & 0x0008) ub |= UB_DRIGHT;
            if (g.bLeftTrigger  > 30) ub |= UB_L2;
            if (g.bRightTrigger > 30) ub |= UB_R2;
            p->btn = ub;
            p->present = true;
            return;
        }
        InterlockedExchange(&g_xiSlot, -1);    // unplugged: the discovery thread looks again
        shim_log("pad: Xbox controller disconnected");
    }
    if (g_hid != INVALID_HANDLE_VALUE) {
        pump_hid();
        if (g_hid != INVALID_HANDLE_VALUE) {
            p->steer = g_hidSteer; p->gas = g_hidGas; p->brake = g_hidBrake;
            p->rx = g_hidRx; p->ry = g_hidRy; p->btn = g_hidBtn;
            p->present = true;
        }
    }
}

// ------------------------------------------------------------------ interface (GtPad.h)
void pad_start(bool isShell)
{
    if (InterlockedExchange(&g_started, 1)) return;
    g_isShell = isShell;
    InitializeCriticalSection(&g_cs);
    g_ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    load_xinput();
    wheel_attach();
    CreateThread(NULL, 0, discovery_thread, NULL, 0, NULL);
    InterlockedExchange(&g_ready, 1);
}

bool pad_read(PadState* p)
{
    if (!g_ready) { memset(p, 0, sizeof *p); return false; }
    EnterCriticalSection(&g_cs);
    read_pad(p);
    LeaveCriticalSection(&g_cs);
    // A steering wheel drives steering and the pedals; its buttons add to a pad's.
    int ws, wg, wb; unsigned wbtn;
    wheel_test_feed(p->present, p->steer, p->gas, p->brake);   // developer test only (NFSGT_TEST_PAD_AS_WHEEL)
    if (wheel_read(&ws, &wg, &wb, &wbtn)) {
        if (wheel_steers()) p->steer = ws;       // a pedal box alone leaves steering to the pad
        p->gas = wg; p->brake = wb; p->btn |= wbtn; p->present = true;
    }
    return p->present;
}

// ------------------------------------------------------------------ helpers for GtWheel.cpp / GtInput.cpp
static const struct { const char* name; unsigned ub; } PAD_BUTTONS[] = {
    { "cross", UB_CROSS }, { "circle", UB_CIRCLE }, { "square", UB_SQUARE }, { "triangle", UB_TRIANGLE },
    { "a", UB_CROSS }, { "b", UB_CIRCLE }, { "x", UB_SQUARE }, { "y", UB_TRIANGLE },
    { "l1", UB_L1 }, { "r1", UB_R1 }, { "l2", UB_L2 }, { "r2", UB_R2 },
    { "lb", UB_L1 }, { "rb", UB_R1 }, { "lt", UB_L2 }, { "rt", UB_R2 },
    { "share", UB_SHARE }, { "back", UB_SHARE }, { "select", UB_SHARE }, { "options", UB_OPTIONS }, { "start", UB_OPTIONS },
    { "l3", UB_L3 }, { "r3", UB_R3 }, { "ps", UB_PS }, { "home", UB_PS }, { "capture", UB_CAPTURE },
    { "dup", UB_DUP }, { "ddown", UB_DDOWN }, { "dleft", UB_DLEFT }, { "dright", UB_DRIGHT },
    { "gear1", UB_GEAR1 }, { "gear2", UB_GEAR2 }, { "gear3", UB_GEAR3 }, { "gear4", UB_GEAR4 },
};

unsigned pad_button_bit(const char* name)
{
    for (size_t i = 0; i < sizeof PAD_BUTTONS / sizeof PAD_BUTTONS[0]; ++i)
        if (_stricmp(PAD_BUTTONS[i].name, name) == 0) return PAD_BUTTONS[i].ub;
    return 0;
}

unsigned pad_hat_bits(int hat) { return hat_buttons(hat); }

extern char g_root[MAX_PATH];        // GtInputShim.cpp: the install folder ("" = none)

bool shim_settings_path(char* out, size_t n)
{
    if (!g_root[0]) return false;
    _snprintf(out, n, "%s\\nfsgt_settings.ini", g_root);
    out[n - 1] = 0;
    return true;
}

bool pad_process_has_focus(void)
{
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// Waits (at most maxMs) until the discovery thread has looked for pads once.
void pad_wait_first_scan(DWORD maxMs)
{
    for (DWORD t = 0; !g_firstPass && t < maxMs; t += 20) Sleep(20);
}

// ------------------------------------------------------------------ rumble
// strong = the heavy (left) motor, light = the small (right) motor, 0..255. Called from one thread
// only (GtRumble.cpp). Xbox: XInputSetState. PS4 pad: output report 0x05 (USB) or 0x11 with a
// CRC (Bluetooth), rumble flag only, so the light bar keeps its colour. The Switch Pro pad has no
// rumble here (its encoding is a separate job).
static DWORD crc32_ds4(const BYTE* p, size_t n)
{
    DWORD c = 0xFFFFFFFF;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
static HANDLE g_rumbleHid = INVALID_HANDLE_VALUE;
static LONG   g_rumbleGen = -1;
bool pad_rumble(int strong, int light)
{
    if (strong < 0) strong = 0; if (strong > 255) strong = 255;
    if (light < 0) light = 0;   if (light > 255) light = 255;
    LONG slot = g_xiSlot;
    if (slot >= 0 && pXInputSetState) {
        XINPUT_VIBRATION_ v = { (WORD)(strong * 257), (WORD)(light * 257) };
        return pXInputSetState((DWORD)slot, &v) == ERROR_SUCCESS;
    }
    if (g_hid == INVALID_HANDLE_VALUE || g_hidKind != HID_DS4) return false;
    if (g_rumbleGen != g_hidGen) {                          // a (new) PS4 pad: open our own write handle
        if (g_rumbleHid != INVALID_HANDLE_VALUE) CloseHandle(g_rumbleHid);
        g_rumbleGen = g_hidGen;
        g_rumbleHid = CreateFileA(g_hidPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        shim_log("pad: rumble on the PlayStation controller (%s, %s)", g_hidUsb ? "USB" : "Bluetooth",
                 g_rumbleHid != INVALID_HANDLE_VALUE ? "ready" : "no write access");
    }
    if (g_rumbleHid == INVALID_HANDLE_VALUE) return false;
    BYTE buf[600] = { 0 };
    DWORD len;
    if (g_hidUsb) {
        buf[0] = 0x05; buf[1] = 0x01; buf[4] = (BYTE)light; buf[5] = (BYTE)strong;
        len = g_hidOut >= 32 && g_hidOut <= sizeof buf ? g_hidOut : 32;
    } else {
        buf[0] = 0x11; buf[1] = 0xC0; buf[3] = 0x01; buf[6] = (BYTE)light; buf[7] = (BYTE)strong;
        BYTE tmp[75]; tmp[0] = 0xA2; memcpy(tmp + 1, buf, 74);
        DWORD c = crc32_ds4(tmp, 75); memcpy(buf + 74, &c, 4);
        len = g_hidOut >= 78 && g_hidOut <= sizeof buf ? g_hidOut : 78;
    }
    DWORD wr = 0;
    if (WriteFile(g_rumbleHid, buf, len, &wr, NULL)) return true;
    if (HidD_SetOutputReport(g_rumbleHid, buf, g_hidUsb ? 32 : 78)) return true;
    static int fails;
    if (fails++ < 3) shim_log("pad: rumble write to the PlayStation controller failed (%lu, %lu bytes)", GetLastError(), len);
    return false;
}
