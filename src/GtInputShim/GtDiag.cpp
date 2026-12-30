// ============================================================================
//  GtDiag.cpp  -  player diagnostics in the shim ([Debug] Log=true)
//
//  The GVR log standard (gvr-platform-diagnostics, references/log-standard.md):
//  one zipped LOG folder must explain a failure. This part, in every process
//  the shim is loaded into (front end and race), adds to LOG\gvrinput-<exe>.log:
//    * a crash catcher: a first-chance handler for the fatal codes (module +
//      offset + registers, capped) and the unhandled-exception filter;
//    * the DLLs loaded from outside Windows and the game at 15 s and 60 s
//      (overlays and hook DLLs: Discord, RivaTuner, recorders, ReShade, Steam);
//    * the graphics card and driver Direct3D really uses (diag_adapter).
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "GtPad.h"

extern char g_root[MAX_PATH];                                         // GtInputShim.cpp

static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter;
static volatile LONG g_inVeh, g_vehCount;

static void log_fault(const char* what, EXCEPTION_POINTERS* ep)
{
    EXCEPTION_RECORD* er = ep ? ep->ExceptionRecord : NULL;
    void* addr = er ? er->ExceptionAddress : NULL;
    unsigned long code = er ? er->ExceptionCode : 0;
    char mod[MAX_PATH] = "?"; unsigned long off = 0; HMODULE hm = NULL;
    if (addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)addr, &hm) && hm) {
        GetModuleFileNameA(hm, mod, MAX_PATH);
        off = (unsigned long)((DWORD_PTR)addr - (DWORD_PTR)hm);
    }
    const char* b = strrchr(mod, '\\'); b = b ? b + 1 : mod;
    shim_log("%s code 0x%08lX at %s+0x%lX", what, code, b, off);
    if (er && code == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        shim_log("    access violation %s address %p", er->ExceptionInformation[0] ? "writing" : "reading",
                 (void*)er->ExceptionInformation[1]);
    CONTEXT* c = ep ? ep->ContextRecord : NULL;
    if (c) shim_log("    EIP=%08lX ESP=%08lX EBP=%08lX EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX ESI=%08lX EDI=%08lX",
                    (unsigned long)c->Eip, (unsigned long)c->Esp, (unsigned long)c->Ebp, (unsigned long)c->Eax,
                    (unsigned long)c->Ebx, (unsigned long)c->Ecx, (unsigned long)c->Edx, (unsigned long)c->Esi,
                    (unsigned long)c->Edi);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
{
    __try { log_fault("*** CRASH (unhandled)", ep); } __except (EXCEPTION_EXECUTE_HANDLER) { }
    return g_prevFilter ? g_prevFilter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

// First chance, only for codes that mean something is already broken; logs and passes on, so the
// program's own handling is unchanged. A handled one is not always fatal - the last one before the
// program ends is the one that counts. Capped at 60.
static LONG WINAPI veh_handler(EXCEPTION_POINTERS* ep)
{
    unsigned long code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != 0xC0000374UL && code != 0xC00000FDUL &&
        code != 0xC0000409UL && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO)
        return EXCEPTION_CONTINUE_SEARCH;
    // Windows' own IsBadReadPtr / IsBadWritePtr probe memory and catch their own access violations
    // (seen: KERNEL32.DLL+0x1CA9E, dozens a second in the front end) - not a fault. A real crash
    // there still reaches crash_filter.
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        HMODULE hm = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &hm) &&
            (hm == GetModuleHandleA("kernel32.dll") || hm == GetModuleHandleA("kernelbase.dll")))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedExchange(&g_inVeh, 1)) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_vehCount) <= 60) {
        __try { log_fault("fault (first chance)", ep); } __except (EXCEPTION_EXECUTE_HANDLER) { }
    }
    InterlockedExchange(&g_inVeh, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI module_scan(LPVOID)
{
    char win[MAX_PATH] = "";
    GetWindowsDirectoryA(win, MAX_PATH);
    typedef BOOL (WINAPI* Enum_t)(HANDLE, HMODULE*, DWORD, LPDWORD);
    Enum_t enumMods = (Enum_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules");
    if (!enumMods) { HMODULE ps = LoadLibraryA("psapi.dll"); if (ps) enumMods = (Enum_t)GetProcAddress(ps, "EnumProcessModules"); }
    if (!enumMods) return 0;
    static char seen[64][MAX_PATH]; int nSeen = 0;
    static const DWORD waits[2] = { 15000, 45000 };
    for (int pass = 0; pass < 2; ++pass) {
        Sleep(waits[pass]);
        HMODULE mods[512]; DWORD need = 0;
        if (!enumMods(GetCurrentProcess(), mods, sizeof mods, &need)) continue;
        int n = (int)(need / sizeof(HMODULE)), found = 0;
        if (n > 512) n = 512;
        for (int i = 0; i < n; ++i) {
            char p[MAX_PATH];
            if (!GetModuleFileNameA(mods[i], p, MAX_PATH)) continue;
            if ((win[0] && _strnicmp(p, win, strlen(win)) == 0) || (g_root[0] && _strnicmp(p, g_root, strlen(g_root)) == 0)) continue;
            bool old = false;
            for (int k = 0; k < nSeen; ++k) if (_stricmp(seen[k], p) == 0) old = true;
            if (old) continue;
            if (nSeen < 64) lstrcpynA(seen[nSeen++], p, MAX_PATH);
            shim_log("modules: loaded from outside Windows and the game: %s", p);
            ++found;
        }
        if (pass == 0 && !found) shim_log("modules: nothing loaded from outside Windows and the game (no overlay / hook DLLs)");
    }
    return 0;
}

// Called from attach() (GtInputShim.cpp) when [Debug] Log=true.
void diag_attach(void)
{
    shim_log("shim build: %s %s", __DATE__, __TIME__);
    g_prevFilter = SetUnhandledExceptionFilter(crash_filter);
    AddVectoredExceptionHandler(1, veh_handler);
    HANDLE h = CreateThread(NULL, 0, module_scan, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

// The adapter Direct3D renders with (IDirect3D8::GetAdapterIdentifier, slot 5), once per process.
// D3DADAPTER_IDENTIFIER8: Driver[512], Description[512], DriverVersion, VendorId, DeviceId, ...
void diag_adapter(void* d3d, UINT adapter)
{
    static bool done;
    if (done || !d3d) return;
    done = true;
    struct Ident { char driver[512]; char description[512]; LARGE_INTEGER version; DWORD vendor, device, subsys, revision;
                   GUID guid; DWORD whql; } id;
    typedef HRESULT (__stdcall* GetId_t)(void*, UINT, DWORD, Ident*);
    GetId_t get = (GetId_t)(*(void***)d3d)[5];
    memset(&id, 0, sizeof id);
    if (get(d3d, adapter, 0, &id) != 0) { shim_log("graphics: adapter %u - no identifier", adapter); return; }
    shim_log("graphics: adapter %u = %s (vendor %04lX device %04lX), driver %s %u.%u.%u.%u", adapter, id.description,
             id.vendor, id.device, id.driver, HIWORD(id.version.HighPart), LOWORD(id.version.HighPart),
             HIWORD(id.version.LowPart), LOWORD(id.version.LowPart));
}
