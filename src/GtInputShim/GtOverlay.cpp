// ============================================================================
//  GtOverlay.cpp  -  player names drawn over the menus' line-up screen (part of the shim)
//
//  The line-up before a linked race shows each cabinet as a picture ("Player 1", "Player 2" ...);
//  the menus have no text for names. This draws [Multiplayer] PlayerName of every cabinet there
//  ("Player<n>" when one has none). [Multiplayer] LineupNames = off keeps the arcade's look.
//  How: each name is rendered once with GDI into a 32-bit picture (white text, dark outline,
//  alpha from the glyphs), copied into a managed A8R8G8B8 texture, and drawn every frame as a
//  pre-transformed quad between our own BeginScene / EndScene, just before Present. A state block
//  saves and restores every device state (the menus' device is not a pure device).
//  Direct3D 8 is called through its vtables (no d3d8.h in current SDKs); slot numbers from d3d8.h.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <stdio.h>

void shim_log(const char* fmt, ...);
int lobby_lineup(int* numbers, char (*names)[21], int max, bool* selfIn);   // GtLobby.cpp

// IDirect3DDevice8 slots
enum { D_CreateTexture = 20, D_BeginScene = 34, D_EndScene = 35, D_SetRenderState = 50, D_ApplyStateBlock = 54,
       D_DeleteStateBlock = 56, D_CreateStateBlock = 57, D_SetTexture = 61, D_SetTextureStageState = 63,
       D_DrawPrimitiveUP = 72, D_SetVertexShader = 76 };
// IDirect3DTexture8 slots
enum { T_Release = 2, T_LockRect = 16, T_UnlockRect = 17 };
struct LockedRect { int pitch; void* bits; };

#define VT(obj) (*(void***)(obj))
typedef ULONG   (__stdcall* Release_t)(void*);
typedef HRESULT (__stdcall* CreateTexture_t)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (__stdcall* Dev0_t)(void*);
typedef HRESULT (__stdcall* DevDW_t)(void*, DWORD);
typedef HRESULT (__stdcall* DevDW2_t)(void*, DWORD, DWORD);
typedef HRESULT (__stdcall* DevSB_t)(void*, DWORD, DWORD*);
typedef HRESULT (__stdcall* SetTexture_t)(void*, DWORD, void*);
typedef HRESULT (__stdcall* SetTSS_t)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (__stdcall* DrawUP_t)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (__stdcall* Lock_t)(void*, UINT, LockedRect*, const RECT*, DWORD);
typedef HRESULT (__stdcall* Unlock_t)(void*, UINT);

// ---------------------------------------------------------------- one name = one texture
struct Label { char text[24]; int px; void* tex; int texW, texH, w, h; };
static Label g_labels[8];
static void* g_dev;                       // the device the textures belong to

static void label_free(Label& l) { if (l.tex) ((Release_t)VT(l.tex)[T_Release])(l.tex); l.tex = NULL; l.text[0] = 0; }
// A new device: the old pictures belonged to the old one, which may be gone, so they are only forgotten.
void overlay_new_device(void) { for (int i = 0; i < 8; ++i) { g_labels[i].tex = NULL; g_labels[i].text[0] = 0; } g_dev = NULL; }

static int pow2(int v) { int p = 16; while (p < v) p <<= 1; return p; }

// Renders text at px pixels high into a texture. False when Direct3D refuses.
static bool label_make(void* dev, Label& l, const char* text, int px)
{
    label_free(l);
    HDC dc = CreateCompatibleDC(NULL);
    HFONT f = CreateFontA(-px, 0, 0, 0, FW_HEAVY, 0, 0, 0, ANSI_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, VARIABLE_PITCH | FF_SWISS, "Arial Black");
    HGDIOBJ of = SelectObject(dc, f);
    SIZE sz; GetTextExtentPoint32A(dc, text, (int)strlen(text), &sz);
    int pad = px / 8 + 2, w = sz.cx + 2 * pad, h = sz.cy + 2 * pad;
    int tw = pow2(w), th = pow2(h);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), tw, -th, 1, 32, BI_RGB } };
    void* bits = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ ob = SelectObject(dc, bm);
    SetBkMode(dc, TRANSPARENT);
    // pass 1: the outline (text moved around in a ring) in the blue channel; pass 2: the fill in green
    int o = px / 14 + 1;
    SetTextColor(dc, RGB(0, 0, 255));
    for (int dy = -o; dy <= o; ++dy) for (int dx = -o; dx <= o; ++dx)
        if (dx * dx + dy * dy <= o * o + 1) TextOutA(dc, pad + dx, pad + dy, text, (int)strlen(text));
    SetTextColor(dc, RGB(0, 255, 0));
    TextOutA(dc, pad, pad, text, (int)strlen(text));
    GdiFlush();
    // to premultiplied-free ARGB: fill = warm white, outline = near black, alpha = coverage
    DWORD* px32 = (DWORD*)bits;
    for (int i = 0; i < tw * th; ++i) {
        DWORD c = px32[i]; int fill = (c >> 8) & 255, line = c & 255;
        int a = fill > line ? fill : line;
        int r = fill, g = fill, b = fill;                                        // white over the dark outline, like the arcade's text
        px32[i] = ((DWORD)a << 24) | (r << 16) | (g << 8) | b;
    }
    void* tex = NULL;
    HRESULT hr = ((CreateTexture_t)VT(dev)[D_CreateTexture])(dev, tw, th, 1, 0, 21 /*A8R8G8B8*/, 1 /*MANAGED*/, &tex);
    if (hr == 0 && tex) {
        LockedRect lr;
        if (((Lock_t)VT(tex)[T_LockRect])(tex, 0, &lr, NULL, 0) == 0) {
            for (int y = 0; y < th; ++y) memcpy((BYTE*)lr.bits + y * lr.pitch, px32 + y * tw, tw * 4);
            ((Unlock_t)VT(tex)[T_UnlockRect])(tex, 0);
        }
        lstrcpynA(l.text, text, sizeof l.text); l.px = px; l.tex = tex; l.texW = tw; l.texH = th; l.w = w; l.h = h;
    } else {
        static int said; if (said++ < 3) shim_log("overlay: texture %dx%d refused (0x%08lx)", tw, th, hr);
    }
    SelectObject(dc, ob); DeleteObject(bm); SelectObject(dc, of); DeleteObject(f); DeleteDC(dc);
    return l.tex != NULL;
}

// ---------------------------------------------------------------- drawing
struct Vtx { float x, y, z, rhw; DWORD color; float u, v; };

// A plain coloured box drawn before the labels (covers the arcade's own "PLAYER n" text).
struct Plate { float x0, y0, x1, y1; DWORD argb; };

// Draws the plates, then the labels at their places (x, y = centre in back-buffer pixels; sx = width
// squeeze, 1 = none). Restores every state.
static void draw_labels(void* dev, const Label* const* labels, const float* xs, const float* ys, int n,
                        const float* sx = NULL, const Plate* plates = NULL, int nPlates = 0)
{
    void** vt = VT(dev);
    DWORD sb = 0;
    if (((DevSB_t)vt[D_CreateStateBlock])(dev, 1 /*D3DSBT_ALL*/, &sb) != 0) return;
    if (((Dev0_t)vt[D_BeginScene])(dev) == 0) {
        DevDW2_t rs = (DevDW2_t)vt[D_SetRenderState];
        SetTSS_t tss = (SetTSS_t)vt[D_SetTextureStageState];
        rs(dev, 7, 0);    rs(dev, 14, 0);  rs(dev, 15, 0);   // ZENABLE, ZWRITEENABLE, ALPHATESTENABLE off
        rs(dev, 8, 3);                                       // FILLMODE solid
        rs(dev, 27, 1);   rs(dev, 19, 5);  rs(dev, 20, 6);   // ALPHABLEND on: SRCALPHA, INVSRCALPHA
        rs(dev, 22, 1);   rs(dev, 28, 0);  rs(dev, 137, 0);  // CULL none, FOG off, LIGHTING off
        rs(dev, 52, 0);   rs(dev, 161, 0); rs(dev, 168, 15); // STENCIL off, MULTISAMPLEANTIALIAS off, all colours written
        tss(dev, 0, 1, 2); tss(dev, 0, 2, 2);                // stage 0 colour: SELECTARG1 texture
        tss(dev, 0, 4, 2); tss(dev, 0, 5, 2);                // stage 0 alpha: SELECTARG1 texture
        tss(dev, 0, 13, 3); tss(dev, 0, 14, 3);              // ADDRESSU / V clamp
        tss(dev, 0, 16, 2); tss(dev, 0, 17, 2); tss(dev, 0, 18, 0);   // MAG / MIN linear, no mips
        tss(dev, 0, 11, 0);                                  // TEXCOORDINDEX 0
        tss(dev, 0, 24, 0);                                  // TEXTURETRANSFORMFLAGS off
        tss(dev, 1, 1, 1); tss(dev, 1, 4, 1);                // stage 1 off
        ((DevDW_t)vt[D_SetVertexShader])(dev, 0x144);        // XYZRHW | DIFFUSE | TEX1
        if (nPlates > 0) {                                   // plates: the vertex colour only
            ((SetTexture_t)vt[D_SetTexture])(dev, 0, NULL);
            tss(dev, 0, 2, 0); tss(dev, 0, 5, 0);            // COLORARG1 / ALPHAARG1 = DIFFUSE
            for (int i = 0; i < nPlates; ++i) {
                const Plate& p = plates[i];
                Vtx q[4] = { { p.x0, p.y0, 0, 1, p.argb, 0, 0 }, { p.x1, p.y0, 0, 1, p.argb, 1, 0 },
                             { p.x0, p.y1, 0, 1, p.argb, 0, 1 }, { p.x1, p.y1, 0, 1, p.argb, 1, 1 } };
                ((DrawUP_t)vt[D_DrawPrimitiveUP])(dev, 5 /*TRIANGLESTRIP*/, 2, q, sizeof(Vtx));
            }
            tss(dev, 0, 2, 2); tss(dev, 0, 5, 2);            // back to the texture
        }
        for (int i = 0; i < n; ++i) {
            const Label* l = labels[i];
            if (!l || !l->tex) continue;
            float k = sx ? sx[i] : 1.0f;
            float x0 = xs[i] - l->w * 0.5f * k - 0.5f, y0 = ys[i] - l->h * 0.5f - 0.5f;
            float x1 = x0 + l->texW * k, y1 = y0 + l->texH;
            Vtx q[4] = { { x0, y0, 0, 1, 0xFFFFFFFF, 0, 0 }, { x1, y0, 0, 1, 0xFFFFFFFF, 1, 0 },
                         { x0, y1, 0, 1, 0xFFFFFFFF, 0, 1 }, { x1, y1, 0, 1, 0xFFFFFFFF, 1, 1 } };
            ((SetTexture_t)vt[D_SetTexture])(dev, 0, l->tex);
            ((DrawUP_t)vt[D_DrawPrimitiveUP])(dev, 5 /*TRIANGLESTRIP*/, 2, q, sizeof(Vtx));
        }
        ((SetTexture_t)vt[D_SetTexture])(dev, 0, NULL);
        ((Dev0_t)vt[D_EndScene])(dev);
    }
    ((DevDW_t)vt[D_ApplyStateBlock])(dev, sb);
    ((DevDW_t)vt[D_DeleteStateBlock])(dev, sb);
}

// Draws texts (each centred at xf, yf = fractions of the picture, hf = text height as a fraction).
// Used by the line-up below and by the offline test.
void overlay_draw_texts(void* dev, int bbW, int bbH, const char* const* texts, const float* xf, const float* yf, float hf, int n)
{
    if (!dev || bbW <= 0 || bbH <= 0 || n <= 0) return;
    if (n > 8) n = 8;
    if (dev != g_dev) { overlay_new_device(); g_dev = dev; }
    int px = (int)(hf * bbH + 0.5f); if (px < 8) px = 8;
    const Label* use[8]; float xs[8], ys[8];
    for (int i = 0; i < n; ++i) {
        Label& l = g_labels[i];
        if (!l.tex || l.px != px || strcmp(l.text, texts[i]) != 0) label_make(dev, l, texts[i], px);
        use[i] = &l; xs[i] = xf[i] * bbW; ys[i] = yf[i] * bbH;
    }
    draw_labels(dev, use, xs, ys, n);
}

// ---------------------------------------------------------------- the line-up
static int g_lineupNames = -1;            // -1 = not read yet
static char g_ini[MAX_PATH];
void overlay_attach(const char* ini) { lstrcpynA(g_ini, ini, sizeof g_ini); }

// The line-up is a list, one row per cabinet, in cabinet-number order: car picture, "PLAYER n",
// READY. Measured on an 800x600 capture with two linked cabinets (VM, 2026-12-30,
// Reports\lineup-off\038.png): "PLAYER n" starts at x 253, rows 1 and 2 at y 147 and 203; the
// lane lines below give rows 3 to 6; 7 and 8 continue the step. READY starts at x 496.
static const float kRowY[8] = { 147, 203, 255, 307, 360, 414, 467, 520 };
static const float kNameX = 253, kNameMaxW = 236, kPlateX0 = 246, kPlateX1 = 490, kPlateH = 34;
static const float kTextH = 0.045f;

// Called by the menus' Present hook before the frame is shown.
void overlay_lineup(void* dev, int bbW, int bbH)
{
    if (g_lineupNames < 0) {
        char v[16] = "on";
        if (g_ini[0]) GetPrivateProfileStringA("Multiplayer", "LineupNames", "on", v, sizeof v, g_ini);
        g_lineupNames = _stricmp(v, "off") != 0 && strcmp(v, "0") != 0 && _stricmp(v, "false") != 0;
        if (!g_lineupNames) shim_log("overlay: [Multiplayer] LineupNames = off - the line-up keeps its pictures only");
    }
    if (!g_lineupNames) return;
    int numbers[8]; char names[8][21]; bool selfIn;
    int n = lobby_lineup(numbers, names, 8, &selfIn);
    static bool shown;
    if (!selfIn || n < 2) {                               // not on the line-up, or alone there
        if (shown) { shown = false; shim_log("overlay: line-up names hidden"); }
        return;
    }
    if (!shown) {
        shown = true;
        char all[200] = ""; for (int i = 0; i < n; ++i) { char t[40]; _snprintf(t, sizeof t, "%s%d=%s", i ? ", " : "", numbers[i], names[i]); strncat(all, t, sizeof all - strlen(all) - 1); }
        shim_log("overlay: line-up names shown (%s)", all);
    }
    if (dev != g_dev) { overlay_new_device(); g_dev = dev; }
    float fx = bbW / 800.0f, fy = bbH / 600.0f;
    int px = (int)(kTextH * bbH + 0.5f);
    const Label* use[8]; float xs[8], ys[8], sx[8]; Plate plates[8];
    for (int i = 0; i < n; ++i) {
        Label& l = g_labels[i];
        if (!l.tex || l.px != px || strcmp(l.text, names[i]) != 0) label_make(dev, l, names[i], px);
        float y = kRowY[i] * fy, maxW = kNameMaxW * fx;
        float pad = (float)(px / 8 + 2);                  // label_make's margin around the glyphs
        float textW = l.w - 2 * pad;
        sx[i] = textW > maxW ? maxW / textW : 1.0f;
        xs[i] = kNameX * fx - pad * sx[i] + l.w * 0.5f * sx[i]; ys[i] = y; use[i] = &l;
        plates[i].x0 = kPlateX0 * fx; plates[i].x1 = kPlateX1 * fx;
        plates[i].y0 = y - kPlateH * 0.5f * fy; plates[i].y1 = y + kPlateH * 0.5f * fy;
        // One colour for every row: the arcade's green bar is not this cabinet's own row (VM capture
        // 2026-12-30: cabinet 2's screen highlights row 1), so no guess at it.
        plates[i].argb = 0xFF1A1A1Au;
    }
    draw_labels(dev, use, xs, ys, n, sx, plates, n);
}
