// ============================================================================
//  NfsgtLaunch.cpp  -  starts NFS GT from its install folder
//
//  NfsgtLaunch.exe          the front end (GvrRoot\NFS\UniverShell2.exe)
//  NfsgtLaunch.exe race     the engine alone, with the cabinet's nfshp2.bat
//                           arguments (support / bring-up)
//  NfsgtLaunch.exe race <options>   the engine with these options (linked races)
//
//  The child starts suspended and GVRInputRaw.dll (our shim, next to the exe)
//  is loaded by an APC before any of the program's own code, so the private
//  registry answers the first registry read. The cabinet watchdog Cerberus.exe
//  (HASP dongle check) is not used.
//
//  [Debug] Log=true in nfsgt_settings.ini -> <install>\LOG:
//    launch.log        PC configuration, screens, install check, launch, exit code,
//                      and after the session Windows' crash records for the game
//    debug-output.log  every OutputDebugString line of the game's programs during
//                      the session (this launcher is the DBWIN listener)
//    race-*            the race's own traces of this session (command.txt, netlog.txt)
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <ctype.h>
#include <string>

static char g_root[MAX_PATH] = "";
static char g_log[MAX_PATH] = "";

static void logf(const char* fmt, ...)
{
    if (!g_log[0]) return;
    FILE* f = fopen(g_log, "a");
    if (!f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void die(const char* fmt, ...)
{
    char msg[1024];
    va_list ap; va_start(ap, fmt); _vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    msg[sizeof msg - 1] = 0;
    logf("ERROR: %s", msg);
    MessageBoxA(NULL, msg, "NFS GT", MB_OK | MB_ICONERROR);
    ExitProcess(1);
}

static bool exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---------------------------------------------------------------- PC configuration ([Debug] Log)
// Pure registry + Win32 (no WMI), so it runs on everything from XP to Windows 11.
static bool reg_read_sz(HKEY root, const char* sub, const char* val, char* out, DWORD n)
{
    out[0] = 0;
    HKEY k;
    if (RegOpenKeyExA(root, sub, 0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = n - 1;
    LONG r = RegQueryValueExA(k, val, NULL, &type, (BYTE*)out, &cb);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) { out[0] = 0; return false; }
    if (type == REG_DWORD && cb == 4) { DWORD d = *(DWORD*)out; _snprintf(out, n, "%lu", d); return true; }
    out[(cb < n) ? cb : n - 1] = 0;
    return true;
}

static void log_pc_config(void)
{
    logf("---- PC configuration ----");
    static const char* NT = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    char prod[256], disp[64], build[32], ubr[32];
    reg_read_sz(HKEY_LOCAL_MACHINE, NT, "ProductName", prod, sizeof prod);
    reg_read_sz(HKEY_LOCAL_MACHINE, NT, "DisplayVersion", disp, sizeof disp);
    reg_read_sz(HKEY_LOCAL_MACHINE, NT, "CurrentBuildNumber", build, sizeof build);
    reg_read_sz(HKEY_LOCAL_MACHINE, NT, "UBR", ubr, sizeof ubr);
    logf("os      : %s %s (build %s.%s)", prod, disp, build, ubr[0] ? ubr : "0");
    SYSTEM_INFO si; GetNativeSystemInfo(&si);
    const char* arch = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "x64" :
                       si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? "x86" :
                       si.wProcessorArchitecture == 12 ? "ARM64" : "?";
    logf("arch    : %s, %lu logical CPUs", arch, si.dwNumberOfProcessors);
    char cpu[256];
    reg_read_sz(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", cpu, sizeof cpu);
    logf("cpu     : %s", cpu[0] ? cpu : "?");
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) logf("ram     : %.1f GB total, %.1f GB free", ms.ullTotalPhys / 1073741824.0, ms.ullAvailPhys / 1073741824.0);
    static const char* BIOS = "HARDWARE\\DESCRIPTION\\System\\BIOS";
    char sysman[128], sysprod[128], bbman[128], bbprod[128], bios[128], biosdate[64];
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "SystemManufacturer", sysman, sizeof sysman);
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "SystemProductName", sysprod, sizeof sysprod);
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "BaseBoardManufacturer", bbman, sizeof bbman);
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "BaseBoardProduct", bbprod, sizeof bbprod);
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "BIOSVersion", bios, sizeof bios);
    reg_read_sz(HKEY_LOCAL_MACHINE, BIOS, "BIOSReleaseDate", biosdate, sizeof biosdate);
    logf("system  : %s %s, mainboard %s %s, bios %s (%s)", sysman, sysprod, bbman, bbprod, bios, biosdate);
    static const char* CLS = "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";
    for (int i = 0; i < 16; ++i) {
        char key[320]; _snprintf(key, sizeof key, "%s\\%04d", CLS, i);
        char desc[256];
        if (!reg_read_sz(HKEY_LOCAL_MACHINE, key, "DriverDesc", desc, sizeof desc) || !desc[0]) continue;
        char ver[64], date[64], prov[128];
        reg_read_sz(HKEY_LOCAL_MACHINE, key, "DriverVersion", ver, sizeof ver);
        reg_read_sz(HKEY_LOCAL_MACHINE, key, "DriverDate", date, sizeof date);
        reg_read_sz(HKEY_LOCAL_MACHINE, key, "ProviderName", prov, sizeof prov);
        logf("gpu[%d]  : %s  driver %s (%s, %s)", i, desc, ver[0] ? ver : "?", date[0] ? date : "?", prov[0] ? prov : "?");
    }
    // which adapter drives which screen (a virtual display as the primary is a classic trap)
    for (DWORD i = 0; i < 16; ++i) {
        DISPLAY_DEVICEA dd; dd.cb = sizeof dd;
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) { logf("screen  : %s on '%s' - not in use", dd.DeviceName, dd.DeviceString); continue; }
        DEVMODEA m; m.dmSize = sizeof m; m.dmDriverExtra = 0;
        bool have = EnumDisplaySettingsA(dd.DeviceName, ENUM_CURRENT_SETTINGS, &m) != FALSE;
        logf("screen  : %s on '%s' - %lux%lu %lubpp %luHz at %ld,%ld%s", dd.DeviceName, dd.DeviceString,
             have ? m.dmPelsWidth : 0, have ? m.dmPelsHeight : 0, have ? m.dmBitsPerPel : 0, have ? m.dmDisplayFrequency : 0,
             have ? m.dmPosition.x : 0, have ? m.dmPosition.y : 0, (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? " (primary)" : "");
    }
    HDC dc = GetDC(NULL);
    logf("dpi     : %d (100%% = 96)", GetDeviceCaps(dc, LOGPIXELSX));
    ReleaseDC(NULL, dc);
    WCHAR loc[LOCALE_NAME_MAX_LENGTH] = L"", sd[64] = L"";
    GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH);
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTDATE, sd, 64);
    logf("region  : %ls (date %ls)", loc, sd);
    logf("---- end PC configuration ----");
}

// The pieces an install needs; a missing one is named, so a report shows it at once.
static void log_install_check(const std::string& root)
{
    static const char* parts[] = {
        "GvrRoot\\NFS\\UniverShell2.exe", "GvrRoot\\NFS\\GVRInputRaw.dll", "GvrRoot\\NFS\\GVRInputRaw_oem.dll",
        "GvrRoot\\NFS\\GVR_Resources.dll", "GvrRoot\\NFS\\ir50_32.dll", "GvrRoot\\NFS\\GVR\\scriptData.gvr",
        "Games\\HP2\\NFSHP2\\NFSHP2.exe", "Games\\HP2\\NFSHP2\\GVRInputRaw.dll", "Games\\HP2\\NFSHP2\\GVRInputRaw_oem.dll",
        "nfsgt_settings.ini",
    };
    std::string missing;
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i)
        if (!exists(root + "\\" + parts[i])) missing += std::string(" ") + parts[i];
    logf("install : %s", missing.empty() ? "all expected files present" : ("MISSING:" + missing).c_str());
}

// ---------------------------------------------------------------- session diagnostics ([Debug] Log)
// Debug output: the programs report errors and progress only through OutputDebugString, which a
// player cannot capture. During the session this launcher is the DBWIN listener and keeps every
// line from a program inside the install folder (8 MB cap). If another listener (a debugger,
// DebugView) already owns DBWIN it steps aside.
static FILE*      g_dbgFile;
static SYSTEMTIME g_sessionStart;
static FILETIME   g_sessionStartFt;

struct DbwinCtx { HANDLE ready, data; const char* view; };

typedef BOOL (WINAPI* QueryImage_t)(HANDLE, DWORD, LPSTR, PDWORD);
static QueryImage_t query_image(void)
{
    static QueryImage_t q = (QueryImage_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "QueryFullProcessImageNameA");
    return q;
}

static bool pid_is_ours(DWORD pid, char* name, size_t nameSize)
{
    static DWORD cachePid[64]; static char cacheOk[64]; static char cacheName[64][64]; static int n;
    for (int i = 0; i < n; ++i)
        if (cachePid[i] == pid) { lstrcpynA(name, cacheName[i], (int)nameSize); return cacheOk[i] != 0; }
    char path[MAX_PATH] = ""; DWORD len = MAX_PATH;
    bool ok = false;
    HANDLE h = OpenProcess(0x1000 /*PROCESS_QUERY_LIMITED_INFORMATION*/, FALSE, pid);
    if (h) { ok = query_image() && query_image()(h, 0, path, &len) && _strnicmp(path, g_root, strlen(g_root)) == 0; CloseHandle(h); }
    if (pid == GetCurrentProcessId()) ok = false;
    const char* b = strrchr(path, '\\'); b = b ? b + 1 : (path[0] ? path : "?");
    int slot = n < 64 ? n++ : (int)(pid % 64);
    cachePid[slot] = pid; cacheOk[slot] = ok; lstrcpynA(cacheName[slot], b, 64);
    lstrcpynA(name, cacheName[slot], (int)nameSize);
    return ok;
}

static DWORD WINAPI dbwin_thread(LPVOID p)
{
    DbwinCtx* c = (DbwinCtx*)p;
    long written = 0;
    for (;;) {
        SetEvent(c->ready);
        if (WaitForSingleObject(c->data, INFINITE) != WAIT_OBJECT_0) return 0;
        DWORD pid = *(const DWORD*)c->view;
        char msg[4096 - sizeof(DWORD) + 1];
        memcpy(msg, c->view + sizeof(DWORD), sizeof msg - 1); msg[sizeof msg - 1] = 0;
        char name[64];
        if (!pid_is_ours(pid, name, sizeof name) || written > (8L << 20)) continue;
        size_t n = strlen(msg);
        while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = 0;
        if (!n) continue;
        SYSTEMTIME t; GetLocalTime(&t);
        written += fprintf(g_dbgFile, "[%02d:%02d:%02d.%03d] %s %lu: %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, name, pid, msg);
        fflush(g_dbgFile);                     // a crash or a kill must not lose the last lines
    }
}

static void debug_capture_start(void)
{
    HANDLE probe = OpenEventA(SYNCHRONIZE, FALSE, "DBWIN_BUFFER_READY");
    if (probe) { CloseHandle(probe); logf("debug output: another listener (a debugger / DebugView) is running - not captured"); return; }
    static DbwinCtx c;
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, "DBWIN_BUFFER");
    c.ready = CreateEventA(NULL, FALSE, FALSE, "DBWIN_BUFFER_READY");
    c.data  = CreateEventA(NULL, FALSE, FALSE, "DBWIN_DATA_READY");
    c.view  = map ? (const char*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
    char path[MAX_PATH]; _snprintf(path, sizeof path, "%s\\LOG\\debug-output.log", g_root); path[sizeof path - 1] = 0;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (8u << 20)) DeleteFileA(path);
    g_dbgFile = fopen(path, "a");
    if (!c.view || !c.ready || !c.data || !g_dbgFile) { logf("debug output: could not start the listener (%lu)", GetLastError()); return; }
    fprintf(g_dbgFile, "==== session %04d-%02d-%02d %02d:%02d:%02d ====\n", g_sessionStart.wYear, g_sessionStart.wMonth,
            g_sessionStart.wDay, g_sessionStart.wHour, g_sessionStart.wMinute, g_sessionStart.wSecond);
    fflush(g_dbgFile);
    HANDLE th = CreateThread(NULL, 0, dbwin_thread, &c, 0, NULL);
    if (th) CloseHandle(th);
    logf("debug output: captured to LOG\\debug-output.log");
}

// Runs a console command hidden and returns what it printed (at most ~256 KB).
static std::string run_capture(const char* cmd)
{
    std::string out;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return out;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = { sizeof si }; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = wr; si.hStdError = wr; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = { 0 };
    std::string c = cmd;
    if (CreateProcessA(NULL, &c[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(wr); wr = NULL;
        char buf[4096]; DWORD got;
        while (out.size() < 256 * 1024 && ReadFile(rd, buf, sizeof buf, &got, NULL) && got) out.append(buf, got);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    if (wr) CloseHandle(wr);
    CloseHandle(rd);
    return out;
}

// Copies a trace the race writes outside LOG into LOG\race-<name>, if it changed this session.
static void copy_trace(const std::string& src, const char* name)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExA(src.c_str(), GetFileExInfoStandard, &fa)) return;
    if (CompareFileTime(&fa.ftLastWriteTime, &g_sessionStartFt) < 0) return;
    std::string dst = std::string(g_root) + "\\LOG\\race-" + name;
    if (CopyFileA(src.c_str(), dst.c_str(), FALSE)) logf("race trace of this session copied: LOG\\race-%s", name);
}

static void session_report(void)
{
    if (g_dbgFile) fflush(g_dbgFile);
    std::string root = g_root;
    copy_trace(root + "\\Games\\HP2\\NFSHP2\\command.txt", "command.txt");
    copy_trace(root + "\\UserData\\EA Games\\Need For Speed Hot Pursuit 2\\netlog.txt", "netlog.txt");
    Sleep(3000);                               // Windows' crash records arrive a moment after the exit
    SYSTEMTIME now; GetLocalTime(&now);
    FILETIME a, b; SystemTimeToFileTime(&g_sessionStart, &a); SystemTimeToFileTime(&now, &b);
    ULONGLONG ms = ((((ULONGLONG)b.dwHighDateTime << 32) | b.dwLowDateTime) -
                    (((ULONGLONG)a.dwHighDateTime << 32) | a.dwLowDateTime)) / 10000 + 60000;
    char cmd[700];
    _snprintf(cmd, sizeof cmd, "wevtutil.exe qe Application /rd:true /c:40 /f:text \"/q:*[System[(Provider[@Name='Application Error'] "
              "or Provider[@Name='Application Hang'] or Provider[@Name='Windows Error Reporting']) "
              "and TimeCreated[timediff(@SystemTime) <= %llu]]]\"", ms);
    cmd[sizeof cmd - 1] = 0;
    std::string ev = run_capture(cmd);
    int shown = 0;
    for (size_t pos = 0; (pos = ev.find("Event[", pos)) != std::string::npos; ) {
        size_t end = ev.find("Event[", pos + 6);
        std::string one = ev.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? ev.size() : end;
        std::string low = one; for (size_t i = 0; i < low.size(); i++) low[i] = (char)tolower((unsigned char)low[i]);
        if (low.find("univershell2") == std::string::npos && low.find("nfshp2") == std::string::npos &&
            low.find("nfsgtlaunch") == std::string::npos) continue;
        if (++shown > 6) break;
        logf("windows crash record %d:", shown);
        size_t ls = 0; int lines = 0;
        while (ls < one.size() && lines < 40) {
            size_t le = one.find('\n', ls); if (le == std::string::npos) le = one.size();
            std::string line = one.substr(ls, le - ls);
            while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' ')) line.erase(line.size() - 1);
            if (!line.empty()) { logf("    %s", line.c_str()); ++lines; }
            ls = le + 1;
        }
    }
    if (!shown) logf("windows crash records: none for UniverShell2 / NFSHP2 in this session");
}

// ---------------------------------------------------------------- graphics chip ([Display] Gpu)
// On a PC with two graphics chips (most gaming laptops) Windows runs an unknown old program on the
// built-in, power-saving one. auto (default) = ask Windows for the high-performance chip for the menus
// and the race - the same setting as Windows' Settings > Display > Graphics (HKCU, no administrator
// rights); a choice already made there is kept. high / low = always that chip; windows = remove our
// choice again. Only the GpuPreference token of an entry is touched (Windows stores other options there
// too).
static int count_graphics_chips(void)
{
    char seen[8][128]; int n = 0;
    for (DWORD i = 0; i < 16; ++i) {
        DISPLAY_DEVICEA dd; dd.cb = sizeof dd;
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        if (strstr(dd.DeviceString, "Basic") || strstr(dd.DeviceString, "Virtual")) continue;
        bool known = false;
        for (int k = 0; k < n; ++k) if (strcmp(seen[k], dd.DeviceString) == 0) known = true;
        if (!known && n < 8) lstrcpynA(seen[n++], dd.DeviceString, 128);
    }
    return n;
}

static std::string with_gpu_token(const std::string& have, const char* token)   // token "" = remove
{
    std::string out, item;
    for (size_t i = 0; i <= have.size(); ++i) {
        if (i == have.size() || have[i] == ';') {
            if (!item.empty() && _strnicmp(item.c_str(), "GpuPreference=", 14) != 0) out += item + ";";
            item.clear();
        } else item += have[i];
    }
    if (*token) out = std::string(token) + ";" + out;
    return out;
}

[[maybe_unused]] static void apply_gpu_preference(const std::string& root, const std::string& ini)
{
    char v[16] = "";
    GetPrivateProfileStringA("Display", "Gpu", "auto", v, sizeof v, ini.c_str());
    std::string want = v;
    for (size_t i = 0; i < want.size(); ++i) want[i] = (char)tolower((unsigned char)want[i]);
    int chips = count_graphics_chips();
    if (want == "auto" && chips < 2) { logf("gpu: one graphics chip - nothing to choose"); return; }
    HKEY k;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\DirectX\\UserGpuPreferences", 0, NULL, 0,
                        KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) { logf("gpu: cannot open the Windows setting"); return; }
    const char* token = want == "low" ? "GpuPreference=1" : want == "windows" ? "" : "GpuPreference=2";
    const char* rel[] = { "GvrRoot\\NFS\\UniverShell2.exe", "Games\\HP2\\NFSHP2\\NFSHP2.exe" };
    // What the launcher itself wrote last time: auto keeps only a choice the player made in Windows,
    // not our own (else Gpu=low once and auto afterwards would stay on the slow chip).
    CreateDirectoryA((root + "\\UserData").c_str(), NULL);
    std::string state = root + "\\UserData\\launcher_state.ini";
    for (int i = 0; i < 2; ++i) {
        std::string path = root + "\\" + rel[i];
        char have[256] = ""; DWORD t = 0, n = sizeof have - 1;
        bool exists = RegQueryValueExA(k, path.c_str(), NULL, &t, (BYTE*)have, &n) == ERROR_SUCCESS;
        char mine[64] = "";
        GetPrivateProfileStringA("Gpu", rel[i], "", mine, sizeof mine, state.c_str());
        const char* hp = exists ? strstr(have, "GpuPreference=") : NULL;
        std::string haveTok = hp ? std::string(hp, strcspn(hp, ";")) : "";
        bool ours = !haveTok.empty() && haveTok == mine;
        if (want == "auto" && !haveTok.empty() && !ours) { logf("gpu: %s keeps the choice made in Windows (%s)", rel[i], have); continue; }
        std::string now = with_gpu_token(exists ? have : "", token);
        WritePrivateProfileStringA("Gpu", rel[i], *token ? token : NULL, state.c_str());
        if ((exists && now == have) || (!exists && now.empty())) continue;
        if (now.empty()) { RegDeleteValueA(k, path.c_str()); logf("gpu: Windows decides again for %s", rel[i]); continue; }
        RegSetValueExA(k, path.c_str(), 0, REG_SZ, (const BYTE*)now.c_str(), (DWORD)now.size() + 1);
        logf("gpu: %s -> %s (%s)", rel[i], want == "low" ? "power-saving chip" : "high-performance chip", now.c_str());
    }
    RegCloseKey(k);
}

// ---------------------------------------------------------------- taskbar back after the game
// The taskbar can stay hidden after the game ends (seen 2026-11-15 after a killed race). Game mode
// shows again only the taskbars that were visible before the start: Windows keeps some hidden on
// purpose (secondary or virtual screens), and re-showing those made a taskbar flicker.
// Cabinet mode leaves the cabinet's desktop alone.
static HWND g_bars[8]; static int g_barCount;
static void snapshot_taskbar(void)
{
    const char* cls[] = { "Shell_TrayWnd", "Shell_SecondaryTrayWnd" };
    for (int i = 0; i < 2; ++i)
        for (HWND w = FindWindowExA(NULL, NULL, cls[i], NULL); w && g_barCount < 8; w = FindWindowExA(NULL, w, cls[i], NULL))
            if (IsWindowVisible(w)) g_bars[g_barCount++] = w;
}

static void restore_taskbar(const std::string& ini)
{
    char m[16] = "";
    GetPrivateProfileStringA("General", "Mode", "game", m, sizeof m, ini.c_str());
    if (_stricmp(m, "cabinet") == 0) return;
    for (int i = 0; i < g_barCount; ++i)
        if (IsWindow(g_bars[i]) && !IsWindowVisible(g_bars[i])) {
            ShowWindow(g_bars[i], SW_SHOWNA);
            logf("taskbar: hidden after the game - shown again");
        }
}

// ---------------------------------------------------------------- display scaling (DPI)
// With Windows display scaling above 100% (125% is the
// laptop default), a program that does not declare itself DPI-aware is shown a SMALLER screen
// (1920x1080 at 125% -> 1536x864) and Windows stretches its window: soft graphics. The launcher
// declares itself DPI-aware, and the menus and the race inherit the HighDpiAware compatibility
// layer through __COMPAT_LAYER: no exe is changed. [Display] DpiAware=false turns it off.
static void setup_dpi(const std::string& ini)
{
    char v[16] = "";
    GetPrivateProfileStringA("Display", "DpiAware", "true", v, sizeof v, ini.c_str());
    if (_stricmp(v, "false") == 0 || _stricmp(v, "off") == 0 || strcmp(v, "0") == 0) { logf("display scaling: DpiAware=false - Windows stretches the game"); return; }
    typedef BOOL (WINAPI *PFN_SetCtx)(HANDLE);
    PFN_SetCtx setCtx = (PFN_SetCtx)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext");
    if (!(setCtx && setCtx((HANDLE)-4 /*PER_MONITOR_AWARE_V2*/))) SetProcessDPIAware();
    char cur[512] = "";
    GetEnvironmentVariableA("__COMPAT_LAYER", cur, sizeof(cur));
    if (!strstr(cur, "HighDpiAware")) {
        char layer[600];
        _snprintf(layer, sizeof(layer), "%s%sHighDpiAware", cur, cur[0] ? " " : "");
        layer[sizeof layer - 1] = 0;
        SetEnvironmentVariableA("__COMPAT_LAYER", layer);
    }
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    logf("display scaling: %d%% - launcher DPI-aware, menus and race run HighDpiAware (no Windows stretching)", dpi * 100 / 96);
}

// ---------------------------------------------------------------- launching
// The engine's command line from the cabinet's own nfshp2.bat (first line, exe name dropped).
static std::string race_args(const std::string& gameDir)
{
    std::string args = "-nofrontend -car corvz06 -track 4 -checkpoints 0 -cardetail 4 -trackdetail 4 "
                       "-aicars 2 -aicops 0 -clientname Player1 -trans 1";
    FILE* f = fopen((gameDir + "\\nfshp2.bat").c_str(), "r");
    if (f) {
        char line[1024] = "";
        if (fgets(line, sizeof line, f)) {
            std::string s(line);
            size_t sp = s.find(' ');
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            if (sp != std::string::npos) args = s.substr(sp + 1);
        }
        fclose(f);
    }
    return args;
}

// Starts the child suspended and queues LoadLibraryA(preload) on its main thread: it runs
// while the loader initialises the process, before the program's own code.
static void preload_dll(const PROCESS_INFORMATION& pi, const std::string& dll)
{
    SIZE_T n = dll.size() + 1;
    void* mem = VirtualAllocEx(pi.hProcess, NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem || !WriteProcessMemory(pi.hProcess, mem, dll.c_str(), n, NULL) ||
        !QueueUserAPC((PAPCFUNC)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA"),
                      pi.hThread, (ULONG_PTR)mem))
        logf("could not preload %s (%lu) - the registry falls back to the real one", dll.c_str(), GetLastError());
    else logf("preloading %s", dll.c_str());
}

#include "OnlineAsk.h"
static int ask_box(const char* text, const char* title)
{
    return MessageBoxA(NULL, text, title, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST);
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int)
{
    GetModuleFileNameA(NULL, g_root, MAX_PATH);
    if (char* s = strrchr(g_root, '\\')) *s = 0;
    std::string root = g_root, ini = root + "\\nfsgt_settings.ini";
    char v[16] = "";
    GetPrivateProfileStringA("Debug", "Log", "", v, sizeof v, ini.c_str());
    bool log = _stricmp(v, "true") == 0 || strcmp(v, "1") == 0;
    GetLocalTime(&g_sessionStart);
    GetSystemTimeAsFileTime(&g_sessionStartFt);
    if (log) {
        CreateDirectoryA((root + "\\LOG").c_str(), NULL);
        _snprintf(g_log, sizeof g_log, "%s\\LOG\\launch.log", g_root);
        g_log[sizeof g_log - 1] = 0;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExA(g_log, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (8u << 20)) DeleteFileA(g_log);
        logf("==== NfsgtLaunch build %s %s, install %s", __DATE__, __TIME__, g_root);
    }
    setup_dpi(ini);                                  // first: everything after reads real pixels
    if (log) {
        log_pc_config();
        log_install_check(root);
        debug_capture_start();
    }

    snapshot_taskbar();
    // apply_gpu_preference(root, ini);   // off: Windows ignores it for Direct3D 8 (test 2026-11-15). Could help with a Direct3D 9 layer
    bool race = cmd && _strnicmp(cmd, "race", 4) == 0;
    if (!race) {                                     // first start: online multiplayer yes / no (once)
        int asked = online_first_start_question(ini.c_str(), ask_box);
        if (asked) logf("first start: online multiplayer question answered %s", asked == 1 ? "Yes (Mode = online)" : "No (Mode = off)");
    }
    std::string dir = race ? root + "\\Games\\HP2\\NFSHP2" : root + "\\GvrRoot\\NFS";
    std::string exe = dir + (race ? "\\NFSHP2.exe" : "\\UniverShell2.exe");
    std::string shim = dir + "\\GVRInputRaw.dll";
    if (!exists(exe)) die("NFS GT is not installed here:\n%s is missing.", exe.c_str());
    if (!exists(shim)) die("%s is missing.\nRun Install.bat again.", shim.c_str());

    std::string cmdline = "\"" + exe + "\"";
    if (race) {
        std::string extra = cmd + 4;               // "race -server ...": these options instead of the .bat's
        size_t from = extra.find_first_not_of(" ");
        cmdline += " " + (from == std::string::npos ? race_args(dir) : extra.substr(from));
    }
    logf("launching: %s", cmdline.c_str());
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    if (!CreateProcessA(NULL, (LPSTR)cmdline.c_str(), NULL, NULL, FALSE, CREATE_SUSPENDED, NULL,
                        dir.c_str(), &si, &pi))
        die("Could not start:\n%s\n\nWindows error %lu.", exe.c_str(), GetLastError());
    preload_dll(pi, shim);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    logf("exited with code %lu (0x%08lx)", code, code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    restore_taskbar(ini);
    if (log) session_report();
    return 0;
}
