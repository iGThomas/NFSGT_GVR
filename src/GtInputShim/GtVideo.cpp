// ============================================================================
//  GtVideo.cpp  -  the front end's Indeo 5 videos (part of the shim)
//
//  GvrRoot\NFS\Video\*.avi are Indeo Video 5 (IV50). The front end plays them
//  through DirectShow, whose AVI decoder asks Video for Windows for a codec;
//  Windows 10/11 has no Indeo 5 codec. The game disc carries one
//  (_Codec\indeoxp.exe -> Indeo_5_codec\ir50_32.dll, Ligos Indeo XP 5.2), which
//  the installer copies to GvrRoot\NFS. It is registered here for the front end
//  only (ICInstall ICINSTALL_FUNCTION): no registry, no administrator rights,
//  nothing changed in Windows, the videos stay as they are on the disc.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vfw.h>
#include <stdio.h>
#include "GtPad.h"

extern char g_root[MAX_PATH];                                         // GtInputShim.cpp

// The codec's DriverProc behind a thin wrapper. Windows asks every codec for its info
// (ICM_GETINFO, ...) with session id 0, before any DRV_OPEN; a codec installed the normal
// way copes, this one reads its session through the 0 and crashes (ir50_32.dll +0x45761).
// So the wrapper loads / enables the driver once, opens one query session, and hands every
// session-less ICM_* message to it. Proven with Dev\Tools\CodecTest (all 1560 frames of
// NFS_Intro.avi into RGB32, RGB24 and YUY2).
typedef LRESULT (CALLBACK* DriverProc_t)(DWORD_PTR, HDRVR, UINT, LPARAM, LPARAM);
static DriverProc_t      g_codec;
static DWORD_PTR         g_querySession;
static INIT_ONCE         g_codecOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK codec_setup(PINIT_ONCE, PVOID hdrv, PVOID*)
{
    HDRVR h = (HDRVR)hdrv;
    g_codec(0, h, DRV_LOAD, 0, 0);
    g_codec(0, h, DRV_ENABLE, 0, 0);
    ICOPEN io = { sizeof io, ICTYPE_VIDEO, mmioFOURCC('i', 'v', '5', '0'), ICVERSION, ICMODE_QUERY };
    g_querySession = (DWORD_PTR)g_codec(0, h, DRV_OPEN, 0, (LPARAM)&io);
    shim_log("video: Indeo 5 codec ready (query session %p)", (void*)g_querySession);
    return TRUE;
}

static LRESULT CALLBACK codec_proc(DWORD_PTR id, HDRVR h, UINT msg, LPARAM p1, LPARAM p2)
{
    InitOnceExecuteOnce(&g_codecOnce, codec_setup, (PVOID)h, NULL);
    if (id == 0 && msg >= DRV_USER) id = g_querySession;
    return g_codec(id, h, msg, p1, p2);
}

// Called from GVRInputRawInit in the front end (not from DllMain: it loads a DLL).
void video_install(void)
{
    static bool done;
    if (done || !g_root[0]) return;
    done = true;
    char path[MAX_PATH];
    _snprintf(path, sizeof path, "%s\\GvrRoot\\NFS\\ir50_32.dll", g_root);
    path[sizeof path - 1] = 0;
    HMODULE codec = LoadLibraryA(path);
    if (!codec) { shim_log("video: no Indeo 5 codec (%s, error %lu) - the menu videos stay black", path, GetLastError()); return; }
    g_codec = (DriverProc_t)GetProcAddress(codec, "DriverProc");
    if (!g_codec) { shim_log("video: %s has no DriverProc", path); return; }
    // The AVI stream says "iv50", its bitmap header "IV50": register both spellings.
    BOOL a = ICInstall(ICTYPE_VIDEO, mmioFOURCC('i', 'v', '5', '0'), (LPARAM)codec_proc, NULL, ICINSTALL_FUNCTION);
    BOOL b = ICInstall(ICTYPE_VIDEO, mmioFOURCC('I', 'V', '5', '0'), (LPARAM)codec_proc, NULL, ICINSTALL_FUNCTION);
    shim_log("video: Indeo 5 codec for this program %s (%s)", a || b ? "installed" : "NOT installed", path);
}
