// ============================================================================
//  GtSound.cpp  -  sound keeps playing when the game window is not active (part of the shim)
//
//  DirectSound mutes every buffer made without DSBCAPS_GLOBALFOCUS as soon as another
//  window is active: alt-tab to a browser and the menus and the race go silent. Both
//  programs make their buffers through IDirectSound(8)::CreateSoundBuffer; we add the
//  flag to every secondary buffer (a primary buffer must not carry it).
//  [Sound] Background = off keeps the original behaviour.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <string.h>

void  shim_log(const char* fmt, ...);                              // GtInputShim.cpp
void* patch_import(const char* dll, const char* name, void* hook); // GtInputShim.cpp

typedef HRESULT (WINAPI* DirectSoundCreate_t)(LPCGUID, LPDIRECTSOUND*, LPUNKNOWN);
typedef HRESULT (WINAPI* DirectSoundCreate8_t)(LPCGUID, LPDIRECTSOUND8*, LPUNKNOWN);
typedef HRESULT (STDMETHODCALLTYPE* CreateSoundBuffer_t)(void*, LPCDSBUFFERDESC, LPDIRECTSOUNDBUFFER*, LPUNKNOWN);

static DirectSoundCreate_t  o_create;
static DirectSoundCreate8_t o_create8;
static struct { void** vtbl; CreateSoundBuffer_t orig; } g_patched[4];   // IDirectSound and IDirectSound8 vtables
static volatile LONG g_buffers, g_global, g_already, g_made;

static CreateSoundBuffer_t original_for(void* self)
{
    void** vtbl = *(void***)self;
    for (int i = 0; i < 4; ++i) if (g_patched[i].vtbl == vtbl) return g_patched[i].orig;
    return NULL;
}

static HRESULT STDMETHODCALLTYPE create_buffer_hook(void* self, LPCDSBUFFERDESC desc, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN unk)
{
    CreateSoundBuffer_t orig = original_for(self);
    if (!orig) return DSERR_GENERIC;
    LONG n = InterlockedIncrement(&g_buffers);
    if (desc && desc->dwSize >= sizeof(DWORD) * 2 && (desc->dwFlags & DSBCAPS_GLOBALFOCUS) && InterlockedIncrement(&g_already) == 1)
        shim_log("sound: the program's own buffers already keep playing in the background");
    if (desc && desc->dwSize >= sizeof(DWORD) * 2 && !(desc->dwFlags & (DSBCAPS_PRIMARYBUFFER | DSBCAPS_GLOBALFOCUS))) {
        DSBUFFERDESC d;
        memset(&d, 0, sizeof d);
        memcpy(&d, desc, desc->dwSize < sizeof d ? desc->dwSize : sizeof d);
        d.dwFlags |= DSBCAPS_GLOBALFOCUS;
        HRESULT hr = orig(self, &d, out, unk);
        if (SUCCEEDED(hr)) {
            if (InterlockedIncrement(&g_global) == 1) shim_log("sound: buffers keep playing when the window is not active ([Sound] Background)");
            return hr;
        }
        if (n <= 3) shim_log("sound: a buffer refused the background flag (0x%08lx) - made without it", (unsigned long)hr);
    }
    return orig(self, desc, out, unk);
}

static void patch_object(void* obj)
{
    if (!obj) return;
    void** vtbl = *(void***)obj;
    for (int i = 0; i < 4; ++i) {
        if (g_patched[i].vtbl == vtbl) return;                       // done already
        if (g_patched[i].vtbl) continue;
        DWORD old;
        if (!VirtualProtect(&vtbl[3], sizeof(void*), PAGE_READWRITE, &old)) { shim_log("sound: could not change the DirectSound table (%lu)", GetLastError()); return; }
        g_patched[i].orig = (CreateSoundBuffer_t)vtbl[3];
        g_patched[i].vtbl = vtbl;
        vtbl[3] = (void*)create_buffer_hook;
        VirtualProtect(&vtbl[3], sizeof(void*), old, &old);
        return;
    }
}

// The program may ask the object for its other interface (IDirectSound <-> IDirectSound8),
// which can have its own table: patch both.
static void patch_both(IUnknown* obj, const char* how)
{
    patch_object(obj);
    void* other = NULL;
    if (SUCCEEDED(obj->QueryInterface(IID_IDirectSound8, &other)) && other) { patch_object(other); ((IUnknown*)other)->Release(); }
    other = NULL;
    if (SUCCEEDED(obj->QueryInterface(IID_IDirectSound, &other)) && other) { patch_object(other); ((IUnknown*)other)->Release(); }
    if (InterlockedIncrement(&g_made) == 1) shim_log("sound: %s made, background flag added to new buffers", how);
}

static HRESULT WINAPI create_hook(LPCGUID dev, LPDIRECTSOUND* ds, LPUNKNOWN unk)
{
    HRESULT hr = o_create(dev, ds, unk);
    if (SUCCEEDED(hr) && ds && *ds) patch_both(*ds, "DirectSound");
    else shim_log("sound: DirectSoundCreate failed (0x%08lx)", (unsigned long)hr);
    return hr;
}

static HRESULT WINAPI create8_hook(LPCGUID dev, LPDIRECTSOUND8* ds, LPUNKNOWN unk)
{
    HRESULT hr = o_create8(dev, ds, unk);
    if (SUCCEEDED(hr) && ds && *ds) patch_both(*ds, "DirectSound8");
    else shim_log("sound: DirectSoundCreate8 failed (0x%08lx)", (unsigned long)hr);
    return hr;
}

void sound_attach(const char* ini)
{
    char v[16] = "";
    GetPrivateProfileStringA("Sound", "Background", "on", v, sizeof v, ini);
    if (_stricmp(v, "off") == 0 || _stricmp(v, "false") == 0) { shim_log("sound: [Sound] Background = off - silent when the window is not active (original)"); return; }
    o_create  = (DirectSoundCreate_t)patch_import("dsound.dll", "DirectSoundCreate", (void*)create_hook);
    o_create8 = (DirectSoundCreate8_t)patch_import("dsound.dll", "DirectSoundCreate8", (void*)create8_hook);
    if (!o_create && !o_create8) shim_log("sound: no DirectSoundCreate import in this program - background sound not available");
    else shim_log("sound: watching %s%s%s", o_create ? "DirectSoundCreate" : "", o_create && o_create8 ? " and " : "", o_create8 ? "DirectSoundCreate8" : "");
}
