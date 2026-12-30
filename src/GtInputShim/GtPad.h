// GtPad - Xbox / PlayStation / Switch Pro pad reader (GtPad.cpp).
#pragma once
#include <windows.h>

// Pad buttons, by POSITION: an Xbox pad is normalised onto the same places
// (A = Cross, B = Circle, X = Square, Y = Triangle, LB = L1, ...).
enum {
    UB_CROSS = 1u<<0, UB_CIRCLE = 1u<<1, UB_SQUARE = 1u<<2, UB_TRIANGLE = 1u<<3,
    UB_L1 = 1u<<4, UB_R1 = 1u<<5, UB_L2 = 1u<<6, UB_R2 = 1u<<7,
    UB_SHARE = 1u<<8, UB_OPTIONS = 1u<<9, UB_L3 = 1u<<10, UB_R3 = 1u<<11,
    UB_PS = 1u<<12, UB_DUP = 1u<<13, UB_DDOWN = 1u<<14, UB_DLEFT = 1u<<15, UB_DRIGHT = 1u<<16,
    UB_CAPTURE = 1u<<17,                    // Switch only
    // a wheel's H-shifter positions (GtWheel.cpp, [Wheel] ButtonN = gear1..gear4)
    UB_GEAR1 = 1u<<18, UB_GEAR2 = 1u<<19, UB_GEAR3 = 1u<<20, UB_GEAR4 = 1u<<21,
};

// steer / rx / ry: -127..127 (ry > 0 = stick pushed up); gas / brake: 0..255
struct PadState { bool present; int steer; int gas; int brake; int rx; int ry; unsigned btn; };

void pad_start(bool isShell);      // starts the discovery thread (once)
bool pad_read(PadState* p);        // current state; false = no pad
void pad_wait_first_scan(DWORD maxMs);   // until the first pad scan has run

void shim_log(const char* fmt, ...);   // GtInputShim.cpp

// For GtWheel.cpp (and GtInput.cpp): a position name (cross, a, l1, dup, gear1 ...) -> its
// UB_ bit (0 = unknown); a hat direction (0 = up, clockwise; 8+ = centred) -> D-pad bits.
unsigned pad_button_bit(const char* name);
unsigned pad_hat_bits(int hat);
// <install>\nfsgt_settings.ini; false without an install folder.
bool shim_settings_path(char* out, size_t n);
// True while a window of this process is the foreground window.
bool pad_process_has_focus(void);
// Rumble on the connected pad: strong = heavy motor, light = small motor, 0..255 (one thread only).
bool pad_rumble(int strong, int light);
