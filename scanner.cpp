#include <windows.h>
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cctype>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "../../inc/fontawesome/fa_solid_900_ttf.h"

enum CheatKind {
    CheatUnsigned = 0,
    CheatHash,
    CheatModule,
    CheatAnomaly,
    CheatCert,
    CheatWarn,
    CheatDeleted,
    CheatExcluded,
    CheatProcess
};

struct CheatPathDef {
    const char* path;
    const char* label;
    CheatKind   kind;
};

struct CheatHit {
    char      path[MAX_PATH];
    char      label[MAX_PATH];
    char      extra[80];
    CheatKind kind;
    bool      isDir;
};

static const CheatPathDef kCheatPaths[] = {
    { "C:\\ProgramData\\GoogleLSC", "Sobfox Path Detected", CheatModule },
    { "%ProgramData%\\GoogleLSC",   "Sobfox Path Detected", CheatModule },
};

static bool ExpandCheatPath(const char* in, char* out, DWORD cap) {
    return ExpandEnvironmentStringsA(in, out, cap) != 0;
}

static bool PathExistsWin(const char* p, bool* isDir) {
    DWORD attr = GetFileAttributesA(p);
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    if (isDir) *isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return true;
}

static bool AddHit(CheatHit* out, int& n, int cap, const char* path, const char* label, CheatKind kind, bool isDir) {
    if (n >= cap) return false;
    for (int i = 0; i < n; ++i)
        if (_stricmp(out[i].path, path) == 0) return false;
    lstrcpynA(out[n].path, path, MAX_PATH);
    lstrcpynA(out[n].label, label, MAX_PATH);
    out[n].extra[0] = 0;
    out[n].kind = kind;
    out[n].isDir = isDir;
    ++n;
    return true;
}

static bool GetKnownDir(REFKNOWNFOLDERID id, char* out, int cap) {
    PWSTR w = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &w)) || !w) return false;
    WideCharToMultiByte(CP_ACP, 0, w, -1, out, cap, nullptr, nullptr);
    CoTaskMemFree(w);
    return out[0] != 0;
}

static bool GetProgramDataPath(char* out, int cap) {
    if (GetKnownDir(FOLDERID_ProgramData, out, cap) && out[0]) return true;
    lstrcpynA(out, "C:\\ProgramData", cap);
    return true;
}

static bool PathPrefixed(const char* path, const char* root) {
    int n = (int)strlen(root);
    if (n <= 0 || _strnicmp(path, root, n) != 0) return false;
    return path[n] == 0 || path[n] == '\\';
}

static bool IsUnderProgramData(const char* path) {
    char pd[MAX_PATH];
    GetProgramDataPath(pd, MAX_PATH);
    if (PathPrefixed(path, pd)) return true;
    return PathPrefixed(path, "C:\\ProgramData");
}

static bool ProgramDataChildName(const char* path, char* name, int cap) {
    char pd[MAX_PATH];
    GetProgramDataPath(pd, MAX_PATH);
    const char* root = PathPrefixed(path, pd) ? pd : (PathPrefixed(path, "C:\\ProgramData") ? "C:\\ProgramData" : nullptr);
    if (!root) return false;
    const char* rest = path + strlen(root);
    if (*rest == '\\') ++rest;
    if (!*rest) return false;
    int i = 0;
    while (rest[i] && rest[i] != '\\' && i < cap - 1) {
        name[i] = rest[i];
        ++i;
    }
    name[i] = 0;
    return name[0] != 0;
}

static bool IsDirectProgramDataChild(const char* path) {
    char pd[MAX_PATH];
    GetProgramDataPath(pd, MAX_PATH);
    const char* root = PathPrefixed(path, pd) ? pd : (PathPrefixed(path, "C:\\ProgramData") ? "C:\\ProgramData" : nullptr);
    if (!root) return false;
    const char* rest = path + strlen(root);
    if (*rest == '\\') ++rest;
    if (!*rest) return false;
    return strchr(rest, '\\') == nullptr;
}

static bool HasNoExtension(const char* name) {
    return name && name[0] && strchr(name, '.') == nullptr;
}

static bool NameMentionsSobfox(const char* name) {
    char buf[MAX_PATH];
    lstrcpynA(buf, name, MAX_PATH);
    for (char* p = buf; *p; ++p) *p = (char)tolower((unsigned char)*p);
    return strstr(buf, "sobfox") != nullptr || strstr(buf, "wsibfox") != nullptr;
}

static bool IsGoogleLscName(const char* name) {
    return _stricmp(name, "GoogleLSC") == 0;
}

static bool IsMtaFolderName(const char* name) {
    if (_strnicmp(name, "MTA", 3) != 0) return false;
    unsigned char next = (unsigned char)name[3];
    return next == 0 || next == ' ' || next == '-' || next == '_' || next == '.';
}

static bool IsUnderMtaProgramData(const char* path) {
    char child[MAX_PATH];
    if (!ProgramDataChildName(path, child, MAX_PATH)) return false;
    return IsMtaFolderName(child);
}

static bool IsSobfoxDirName(const char* name) {
    return IsGoogleLscName(name) || NameMentionsSobfox(name);
}

static bool IsSkippedName(const char* name) {
    if (name[0] == '.' || strcmp(name, "..") == 0) return true;
    return _stricmp(name, "desktop.ini") == 0 || _stricmp(name, "thumbs.db") == 0 ||
           _stricmp(name, "hiberfil.sys") == 0 || _stricmp(name, "pagefile.sys") == 0 ||
           _stricmp(name, "swapfile.sys") == 0 || _stricmp(name, "DumpStack.log") == 0 ||
           _stricmp(name, "BOOTNXT") == 0 || _stricmp(name, "bootmgr") == 0;
}

static bool IsSkippedDir(const char* name) {
    return _stricmp(name, "Windows") == 0 ||
           _stricmp(name, "$Recycle.Bin") == 0 ||
           _stricmp(name, "System Volume Information") == 0 ||
           _stricmp(name, "Recovery") == 0 ||
           _stricmp(name, "WinSxS") == 0 ||
           _stricmp(name, "msys64") == 0 ||
           _stricmp(name, "msys32") == 0 ||
           _stricmp(name, "mingw64") == 0 ||
           _stricmp(name, "mingw32") == 0 ||
           _stricmp(name, "ucrt64") == 0 ||
           _stricmp(name, "clang64") == 0 ||
           _stricmp(name, "clangarm64") == 0 ||
           _stricmp(name, "cygwin") == 0 ||
           _stricmp(name, "cygwin64") == 0 ||
           _stricmp(name, "node_modules") == 0 ||
           _stricmp(name, "Application Data") == 0 ||
           _stricmp(name, "Documents and Settings") == 0 ||
           _stricmp(name, "Local Settings") == 0 ||
           _stricmp(name, "All Users") == 0 ||
           _stricmp(name, "Cookies") == 0 ||
           _stricmp(name, "Recent") == 0;
}

static void SetProgress(CRITICAL_SECTION* liveCs, char* progress, int progressCap, const char* dir) {
    if (!progress || progressCap <= 0) return;
    if (liveCs) EnterCriticalSection(liveCs);
    lstrcpynA(progress, dir, progressCap);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static void AddSobfoxHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                         const char* path, const char* label, bool isDir) {
    if (liveCs) EnterCriticalSection(liveCs);
    AddHit(out, n, cap, path, label, CheatModule, isDir);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static void AddExcludedHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                           const char* path, const char* label, bool isDir, const char* extra) {
    if (liveCs) EnterCriticalSection(liveCs);
    if (AddHit(out, n, cap, path, label, CheatExcluded, isDir) && n > 0 && extra && extra[0])
        lstrcpynA(out[n - 1].extra, extra, 80);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static void ScanProgramDataSobfox(CheatHit* out, int& n, int cap,
                                  CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    char pd[MAX_PATH];
    GetProgramDataPath(pd, MAX_PATH);
    SetProgress(liveCs, progress, progressCap, pd);
    char spec[MAX_PATH];
    snprintf(spec, MAX_PATH, "%s\\*", pd);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (IsSkippedName(fd.cFileName) || n >= cap) continue;
        char full[MAX_PATH];
        snprintf(full, MAX_PATH, "%s\\%s", pd, fd.cFileName);
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir) {
            if (IsMtaFolderName(fd.cFileName)) {
                AddExcludedHit(out, n, cap, liveCs, full, "Excluded (MTA)", true, "skipped");
                continue;
            }
            if (IsSobfoxDirName(fd.cFileName))
                AddSobfoxHit(out, n, cap, liveCs, full, "Sobfox Path Detected", true);
            continue;
        }
        if (NameMentionsSobfox(fd.cFileName) || HasNoExtension(fd.cFileName))
            AddSobfoxHit(out, n, cap, liveCs, full, "Sobfox Detected", false);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void ScanDir(const char* dir, int depth, int maxDepth, CheatHit* out, int& n, int cap,
                    CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    if (n >= cap || depth > maxDepth) return;
    SetProgress(liveCs, progress, progressCap, dir);
    char spec[MAX_PATH];
    snprintf(spec, MAX_PATH, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (IsSkippedName(fd.cFileName)) continue;
        char full[MAX_PATH];
        snprintf(full, MAX_PATH, "%s\\%s", dir, fd.cFileName);
        if ((full[1] == ':' && full[2] == '\\') &&
            (_stricmp(full + 3, "BOOTNXT") == 0 || _stricmp(full + 3, "bootmgr") == 0)) continue;
        if (IsUnderMtaProgramData(full)) continue;
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool sobfoxName = NameMentionsSobfox(fd.cFileName);

        if (isDir) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (IsMtaFolderName(fd.cFileName) && IsUnderProgramData(full)) continue;
            if (IsSkippedDir(fd.cFileName) && !sobfoxName) continue;
            if (IsSobfoxDirName(fd.cFileName)) {
                AddSobfoxHit(out, n, cap, liveCs, full, "Sobfox Path Detected", true);
                continue;
            }
            if (depth < maxDepth)
                ScanDir(full, depth + 1, maxDepth, out, n, cap, liveCs, progress, progressCap);
            continue;
        }

        if (sobfoxName) {
            AddSobfoxHit(out, n, cap, liveCs, full, "Sobfox Detected", false);
            continue;
        }
        if (HasNoExtension(fd.cFileName) && IsDirectProgramDataChild(full))
            AddSobfoxHit(out, n, cap, liveCs, full, "Sobfox Detected", false);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void FileTimeAge(const FILETIME& start, char* out, int cap) {
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = start.dwLowDateTime; a.HighPart = start.dwHighDateTime;
    b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
    if (b.QuadPart < a.QuadPart) { snprintf(out, cap, "00:00:00"); return; }
    ULONGLONG sec = (b.QuadPart - a.QuadPart) / 10000000ULL;
    snprintf(out, cap, "%02u:%02u:%02u",
             (unsigned)(sec / 3600), (unsigned)((sec % 3600) / 60), (unsigned)(sec % 60));
}

static FILETIME SystemBootFileTime() {
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER n;
    n.LowPart = now.dwLowDateTime;
    n.HighPart = now.dwHighDateTime;
    n.QuadPart -= GetTickCount64() * 10000ULL;
    FILETIME boot;
    boot.dwLowDateTime = n.LowPart;
    boot.dwHighDateTime = n.HighPart;
    return boot;
}

static bool CollectCreateTime(const wchar_t* exe, FILETIME* oldest) {
    typedef struct _UNI_STR { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } UNI_STR;
    typedef struct _SPI {
        ULONG NextEntryOffset;
        ULONG NumberOfThreads;
        LARGE_INTEGER WorkingSetPrivateSize;
        ULONG HardFaultCount;
        ULONG NumberOfThreadsHighWatermark;
        ULONGLONG CycleTime;
        LARGE_INTEGER CreateTime;
        LARGE_INTEGER UserTime;
        LARGE_INTEGER KernelTime;
        UNI_STR ImageName;
    } SPI;
    typedef LONG (WINAPI *NtQsi)(ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtQsi q = ntdll ? (NtQsi)GetProcAddress(ntdll, "NtQuerySystemInformation") : nullptr;
    if (!q) return false;
    ULONG cap = 1 << 20;
    void* buf = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) return false;
    ULONG ret = 0;
    LONG st = q(5, buf, cap, &ret);
    if (st < 0) {
        VirtualFree(buf, 0, MEM_RELEASE);
        cap = ret + 0x10000;
        buf = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!buf) return false;
        st = q(5, buf, cap, &ret);
        if (st < 0) { VirtualFree(buf, 0, MEM_RELEASE); return false; }
    }
    bool found = false;
    FILETIME best = {};
    BYTE* p = (BYTE*)buf;
    for (;;) {
        SPI* s = (SPI*)p;
        if (s->ImageName.Buffer && s->ImageName.Length) {
            int n = s->ImageName.Length / (int)sizeof(wchar_t);
            int w = (int)wcslen(exe);
            if (n == w && _wcsnicmp(s->ImageName.Buffer, exe, n) == 0) {
                FILETIME c;
                c.dwLowDateTime = s->CreateTime.LowPart;
                c.dwHighDateTime = s->CreateTime.HighPart;
                if (!found || CompareFileTime(&c, &best) > 0) { best = c; found = true; }
            }
        }
        if (!s->NextEntryOffset) break;
        p += s->NextEntryOffset;
    }
    VirtualFree(buf, 0, MEM_RELEASE);
    if (found) *oldest = best;
    return found;
}

static ULONGLONG FtSecDiff(const FILETIME& later, const FILETIME& earlier) {
    ULARGE_INTEGER a, b;
    a.LowPart = later.dwLowDateTime; a.HighPart = later.dwHighDateTime;
    b.LowPart = earlier.dwLowDateTime; b.HighPart = earlier.dwHighDateTime;
    if (a.QuadPart <= b.QuadPart) return 0;
    return (a.QuadPart - b.QuadPart) / 10000000ULL;
}

static void AddTimeHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                       const char* label, const char* extra, CheatKind kind) {
    if (liveCs) EnterCriticalSection(liveCs);
    if (AddHit(out, n, cap, label, label, kind, false) && n > 0)
        lstrcpynA(out[n - 1].extra, extra, 80);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static bool CollectCreateTimeByPid(DWORD pid, FILETIME* outFt) {
    if (!pid || !outFt) return false;
    typedef struct _UNI_STR { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } UNI_STR;
    typedef struct _SPI {
        ULONG NextEntryOffset;
        ULONG NumberOfThreads;
        LARGE_INTEGER WorkingSetPrivateSize;
        ULONG HardFaultCount;
        ULONG NumberOfThreadsHighWatermark;
        ULONGLONG CycleTime;
        LARGE_INTEGER CreateTime;
        LARGE_INTEGER UserTime;
        LARGE_INTEGER KernelTime;
        UNI_STR ImageName;
        LONG BasePriority;
        ULONG AlignPid;
        ULONG_PTR UniqueProcessId;
    } SPI;
    typedef LONG (WINAPI *NtQsi)(ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtQsi q = ntdll ? (NtQsi)GetProcAddress(ntdll, "NtQuerySystemInformation") : nullptr;
    if (!q) return false;
    ULONG cap = 1 << 20;
    void* buf = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) return false;
    ULONG ret = 0;
    LONG st = q(5, buf, cap, &ret);
    if (st < 0) {
        VirtualFree(buf, 0, MEM_RELEASE);
        cap = ret + 0x10000;
        buf = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!buf) return false;
        st = q(5, buf, cap, &ret);
        if (st < 0) { VirtualFree(buf, 0, MEM_RELEASE); return false; }
    }
    bool found = false;
    BYTE* p = (BYTE*)buf;
    for (;;) {
        SPI* s = (SPI*)p;
        DWORD cur = (DWORD)(ULONG_PTR)s->UniqueProcessId;
        if (cur == pid) {
            outFt->dwLowDateTime = s->CreateTime.LowPart;
            outFt->dwHighDateTime = s->CreateTime.HighPart;
            found = true;
            break;
        }
        if (!s->NextEntryOffset) break;
        p += s->NextEntryOffset;
    }
    VirtualFree(buf, 0, MEM_RELEASE);
    return found;
}

struct WatchSvc {
    const char* label;
    const char* names[3];
};

static const WatchSvc kWatchSvcs[] = {
    { "PcaSvc",    { "PcaSvc", nullptr, nullptr } },
    { "PlugPlay",  { "PlugPlay", nullptr, nullptr } },
    { "DPS",       { "DPS", nullptr, nullptr } },
    { "DiagTrack", { "DiagTrack", nullptr, nullptr } },
    { "Sysmain",   { "SysMain", "Sysmain", nullptr } },
    { "Sysmon",    { "Sysmon", "Sysmon64", nullptr } },
    { "Eventlog",  { "EventLog", "Eventlog", nullptr } },
};
static const int kWatchSvcCount = (int)(sizeof(kWatchSvcs) / sizeof(kWatchSvcs[0]));

static DWORD QuerySvcPid(const char* name) {
    if (!name || !name[0]) return 0;
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE svc = OpenServiceA(scm, name, SERVICE_QUERY_STATUS);
    DWORD pid = 0;
    if (svc) {
        SERVICE_STATUS_PROCESS ssp = {};
        DWORD need = 0;
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (LPBYTE)&ssp, sizeof(ssp), &need))
            pid = ssp.dwProcessId;
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return pid;
}

static void ScanBootTimes(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs) {
    FILETIME boot = SystemBootFileTime();
    FILETIME explorer = {}, dwm = {};
    bool hasEx = CollectCreateTime(L"explorer.exe", &explorer);
    bool hasDwm = CollectCreateTime(L"dwm.exe", &dwm);

    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    char bootAge[16], exAge[16], dwmAge[16];
    FileTimeAge(boot, bootAge, sizeof(bootAge));
    AddTimeHit(out, n, cap, liveCs, "Boot Time PC:", bootAge, CheatHash);

    if (hasEx) {
        FileTimeAge(explorer, exAge, sizeof(exAge));
        ULONGLONG exUp = FtSecDiff(now, explorer);
        ULONGLONG vsDwm = hasDwm ? FtSecDiff(explorer, dwm) : 0;
        bool red = (exUp < 120) || (vsDwm >= 30);
        AddTimeHit(out, n, cap, liveCs, "Explorer Time:", exAge, red ? CheatWarn : CheatHash);
    }
    if (hasDwm) {
        FileTimeAge(dwm, dwmAge, sizeof(dwmAge));
        ULONGLONG dwmUp = FtSecDiff(now, dwm);
        ULONGLONG vsEx = hasEx ? FtSecDiff(dwm, explorer) : 0;
        bool red = (dwmUp < 120) || (vsEx >= 30);
        AddTimeHit(out, n, cap, liveCs, "DWM Time:", dwmAge, red ? CheatWarn : CheatHash);
    }

    ULONGLONG pcUp = FtSecDiff(now, boot);
    if (hasDwm) {
        ULONGLONG dwmUp = FtSecDiff(now, dwm);
        ULONGLONG vsEx = hasEx ? FtSecDiff(dwm, explorer) : 0;
        if (vsEx >= 180 || (dwmUp < 120 && pcUp >= 180))
            AddTimeHit(out, n, cap, liveCs, "DWM Restartado!", dwmAge, CheatWarn);
    }

    for (int i = 0; i < kWatchSvcCount && n < cap; ++i) {
        DWORD pid = 0;
        for (int k = 0; k < 3 && kWatchSvcs[i].names[k]; ++k) {
            pid = QuerySvcPid(kWatchSvcs[i].names[k]);
            if (pid) break;
        }
        if (!pid) continue;
        FILETIME ct = {};
        if (!CollectCreateTimeByPid(pid, &ct)) continue;
        char age[16], lab[48];
        FileTimeAge(ct, age, sizeof(age));
        snprintf(lab, sizeof(lab), "%s Time:", kWatchSvcs[i].label);
        ULONGLONG up = FtSecDiff(now, ct);
        ULONGLONG afterBoot = FtSecDiff(ct, boot);
        bool red = (up < 120) || (afterBoot >= 180);
        AddTimeHit(out, n, cap, liveCs, lab, age, red ? CheatWarn : CheatHash);
    }
}

static bool ContainsI(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    for (const char* p = hay; *p; ++p) {
        int k = 0;
        for (; needle[k]; ++k) {
            unsigned char a = (unsigned char)p[k];
            unsigned char b = (unsigned char)needle[k];
            if (!a) return false;
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) break;
        }
        if (!needle[k]) return true;
    }
    return false;
}

static bool IsWindowsMprText(const char* s) {
    if (!s || !ContainsI(s, "mpr.dll")) return false;
    return ContainsI(s, "\\windows\\system32\\") ||
           ContainsI(s, "\\windows\\syswow64\\") ||
           ContainsI(s, "\\windows\\winsxs\\") ||
           ContainsI(s, "\\systemroot\\system32\\") ||
           ContainsI(s, "\\system32\\mpr.dll") ||
           ContainsI(s, "\\syswow64\\mpr.dll");
}

static bool EndsI(const char* s, const char* ext) {
    if (!s || !ext) return false;
    int n = (int)strlen(s), e = (int)strlen(ext);
    if (n < e) return false;
    return _stricmp(s + n - e, ext) == 0;
}

static bool GhostLocationOk(const char* path) {
    if (!path || (path[0] != 'C' && path[0] != 'c')) return false;
    if (!EndsI(path, ".exe")) return false;
    if (ContainsI(path, "\\winsxs\\") || ContainsI(path, "\\installer\\") ||
        ContainsI(path, "\\assembly\\") || ContainsI(path, "\\servicing\\") ||
        ContainsI(path, "\\softwaredistribution\\") || ContainsI(path, "\\$recycle"))
        return false;
    return ContainsI(path, "\\desktop\\") ||
           ContainsI(path, "\\downloads\\") ||
           ContainsI(path, "\\documents\\") ||
           ContainsI(path, "\\videos\\") ||
           ContainsI(path, "\\pictures\\") ||
           ContainsI(path, "\\music\\") ||
           ContainsI(path, "\\system32\\") ||
           ContainsI(path, "\\syswow64\\") ||
           ContainsI(path, "\\windows\\temp\\") ||
           ContainsI(path, "\\temp\\") ||
           ContainsI(path, "\\appdata\\") ||
           ContainsI(path, "\\programdata\\") ||
           ContainsI(path, "\\program files\\") ||
           ContainsI(path, "\\program files (x86)\\") ||
           ContainsI(path, "\\startup\\") ||
           ContainsI(path, "\\public\\");
}

static void CutAtPeExt(char* path) {
    for (char* p = path; p[0] && p[1] && p[2] && p[3]; ++p) {
        if (p[0] != '.') continue;
        char ext[4] = { p[1], p[2], p[3], 0 };
        if (_stricmp(ext, "exe") == 0) {
            p[4] = 0;
            return;
        }
    }
}

static bool IsPathByte(unsigned char c) {
    if (c < 32 || c >= 127) return false;
    if (c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?') return false;
    return true;
}

static void NormalizeGhostPath(char* path) {
    if (!path) return;
    for (char* p = path; *p; ++p) if (*p == '/') *p = '\\';
    if (_strnicmp(path, "\\??\\", 4) == 0 || strncmp(path, "\\\\?\\", 4) == 0)
        memmove(path, path + 4, strlen(path + 4) + 1);
}

static bool LooksLikeWinPath(const char* s) {
    if (!s || !s[0] || s[1] != ':' || s[2] != '\\') return false;
    unsigned char d = (unsigned char)s[0];
    if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z'))) return false;
    int n = (int)strlen(s);
    if (n < 8 || n >= MAX_PATH) return false;
    return EndsI(s, ".exe");
}

static void AddDiskHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                       const char* path, const char* label, CheatKind kind, const char* extra) {
    if (liveCs) EnterCriticalSection(liveCs);
    if (AddHit(out, n, cap, path, label, kind, false) && n > 0 && extra)
        lstrcpynA(out[n - 1].extra, extra, 80);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static void ConsiderGhostPath(const char* path, const char* procName,
                              CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs) {
    if (n >= cap || !LooksLikeWinPath(path) || !GhostLocationOk(path)) return;
    bool dummy = false;
    if (PathExistsWin(path, &dummy)) return;
    char lab[MAX_PATH + 40];
    snprintf(lab, sizeof(lab), "deleted or moved archive %s", path);
    AddDiskHit(out, n, cap, liveCs, path, lab, CheatDeleted, procName && procName[0] ? procName : "unknown");
}

static void HarvestGhostAscii(const char* buf, int len, const char* procName,
                              CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs) {
    for (int i = 0; i + 8 < len && n < cap; ++i) {
        if (buf[i + 1] != ':' || buf[i + 2] != '\\') continue;
        unsigned char d = (unsigned char)buf[i];
        if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z'))) continue;
        char path[MAX_PATH];
        int k = 0;
        while (i + k < len && k < MAX_PATH - 1 && IsPathByte((unsigned char)buf[i + k])) {
            path[k] = buf[i + k];
            ++k;
        }
        path[k] = 0;
        NormalizeGhostPath(path);
        CutAtPeExt(path);
        ConsiderGhostPath(path, procName, out, n, cap, liveCs);
        i += (k > 0 ? k - 1 : 0);
    }
}

static void HarvestGhostUtf16(const char* buf, int len, const char* procName,
                              CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs) {
    for (int i = 0; i + 16 < len && n < cap; ++i) {
        if (buf[i + 2] != ':' || buf[i + 3] != 0 || buf[i + 4] != '\\' || buf[i + 5] != 0) continue;
        unsigned char d = (unsigned char)buf[i];
        if (buf[i + 1] != 0) continue;
        if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z'))) continue;
        char path[MAX_PATH];
        int k = 0, b = 0;
        while (i + b + 1 < len && k < MAX_PATH - 1) {
            unsigned char lo = (unsigned char)buf[i + b];
            unsigned char hi = (unsigned char)buf[i + b + 1];
            if (hi != 0 || !IsPathByte(lo)) break;
            path[k++] = (char)lo;
            b += 2;
        }
        path[k] = 0;
        NormalizeGhostPath(path);
        CutAtPeExt(path);
        ConsiderGhostPath(path, procName, out, n, cap, liveCs);
        i += (b > 0 ? b - 1 : 0);
    }
}

static bool NameEqExe(const char* name, const char* exe) {
    if (!name || !exe) return false;
    if (_stricmp(name, exe) == 0) return true;
    int n = (int)strlen(name), e = (int)strlen(exe);
    if (n == e + 4 && _strnicmp(name, exe, e) == 0 && _stricmp(name + e, ".exe") == 0) return true;
    return false;
}

static bool IsCsrssName(const char* name) {
    return NameEqExe(name, "csrss");
}

static bool ShouldHarvestGhosts(const char* name) {
    if (!name || !name[0]) return false;
    if (NameEqExe(name, "svchost") || NameEqExe(name, "dllhost") ||
        NameEqExe(name, "RuntimeBroker") || NameEqExe(name, "SearchHost") ||
        NameEqExe(name, "SearchIndexer") || NameEqExe(name, "conhost") ||
        NameEqExe(name, "fontdrvhost") || NameEqExe(name, "sihost") ||
        NameEqExe(name, "taskhostw") || NameEqExe(name, "dwm") ||
        NameEqExe(name, "ctfmon") || NameEqExe(name, "smartscreen") ||
        NameEqExe(name, "WmiPrvSE") || NameEqExe(name, "spoolsv"))
        return false;
    return true;
}

static int ProcRank(const char* name) {
    if (!name || !name[0]) return 5;
    if (IsCsrssName(name)) return 99;
    if (NameEqExe(name, "explorer")) return 0;
    if (NameEqExe(name, "chrome") || NameEqExe(name, "brave") || NameEqExe(name, "discord") ||
        NameEqExe(name, "firefox") || NameEqExe(name, "msedge") || NameEqExe(name, "opera"))
        return 1;
    if (NameEqExe(name, "dwm") || NameEqExe(name, "svchost")) return 2;
    static const char* sys[] = {
        "lsass.exe", "services.exe", "smss.exe", "wininit.exe",
        "RuntimeBroker.exe", "SearchHost.exe", "SearchIndexer.exe", "MsMpEng.exe",
        "NisSrv.exe", "dllhost.exe", "taskhostw.exe", "conhost.exe", "sihost.exe",
        "ctfmon.exe", "SecurityHealthService.exe", "WmiPrvSE.exe", "fontdrvhost.exe",
        "spoolsv.exe", "smartscreen.exe", "ShellExperienceHost.exe", "StartMenuExperienceHost.exe",
        nullptr
    };
    for (int i = 0; sys[i]; ++i)
        if (_stricmp(name, sys[i]) == 0) return 4;
    return 3;
}

struct SvcPidMap {
    DWORD pid;
    char  names[96];
};
static SvcPidMap g_svcPids[160];
static int       g_svcPidN = 0;

static void RefreshSvcPids() {
    g_svcPidN = 0;
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) return;
    DWORD needed = 0, returned = 0, resume = 0;
    EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                          nullptr, 0, &needed, &returned, &resume, nullptr);
    if (needed < 4096) needed = 256 * 1024;
    BYTE* buf = (BYTE*)VirtualAlloc(nullptr, needed + 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) { CloseServiceHandle(scm); return; }
    resume = 0;
    BOOL ok = EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                    buf, needed + 8192, &needed, &returned, &resume, nullptr);
    CloseServiceHandle(scm);
    if (!ok) { VirtualFree(buf, 0, MEM_RELEASE); return; }
    ENUM_SERVICE_STATUS_PROCESSA* sv = (ENUM_SERVICE_STATUS_PROCESSA*)buf;
    for (DWORD i = 0; i < returned; ++i) {
        DWORD pid = sv[i].ServiceStatusProcess.dwProcessId;
        const char* nm = sv[i].lpServiceName ? sv[i].lpServiceName : sv[i].lpDisplayName;
        if (!pid || !nm || !nm[0]) continue;
        int slot = -1;
        for (int k = 0; k < g_svcPidN; ++k) if (g_svcPids[k].pid == pid) { slot = k; break; }
        if (slot < 0) {
            if (g_svcPidN >= 160) continue;
            slot = g_svcPidN++;
            g_svcPids[slot].pid = pid;
            g_svcPids[slot].names[0] = 0;
        }
        char* dst = g_svcPids[slot].names;
        int used = (int)strlen(dst);
        int add = (int)strlen(nm);
        if (used + add + 3 >= 96) continue;
        if (used) { dst[used++] = ','; dst[used++] = ' '; dst[used] = 0; }
        lstrcpynA(dst + used, nm, 96 - used);
    }
    VirtualFree(buf, 0, MEM_RELEASE);
}

static void FormatProcLabel(DWORD pid, const char* image, char* out, int cap) {
    const char* base = image ? image : "unknown";
    if (_stricmp(base, "svchost.exe") == 0 || _stricmp(base, "svchost") == 0) {
        for (int i = 0; i < g_svcPidN; ++i) {
            if (g_svcPids[i].pid == pid && g_svcPids[i].names[0]) {
                snprintf(out, cap, "svchost (%s)", g_svcPids[i].names);
                return;
            }
        }
        lstrcpynA(out, "svchost.exe", cap);
        return;
    }
    lstrcpynA(out, base, cap);
}

static void EnableDebugPriv() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return;
    TOKEN_PRIVILEGES tp = {};
    tp.PrivilegeCount = 1;
    if (LookupPrivilegeValueA(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid)) {
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    }
    CloseHandle(tok);
}

static bool IsPplProcess(HANDLE proc) {
    typedef LONG (WINAPI *NtQip)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static NtQip qip = nullptr;
    static bool init = false;
    if (!init) {
        init = true;
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        qip = ntdll ? (NtQip)GetProcAddress(ntdll, "NtQueryInformationProcess") : nullptr;
    }
    if (!qip || !proc) return false;
    UCHAR level = 0;
    ULONG ret = 0;
    LONG st = qip(proc, 61, &level, sizeof(level), &ret);
    if (st < 0) return false;
    return (level & 7) != 0;
}

static bool GetProcBaseName(HANDLE proc, char* out, int cap) {
    if (!out || cap <= 0) return false;
    out[0] = 0;
    wchar_t w[MAX_PATH] = {};
    DWORD wn = MAX_PATH;
    if (QueryFullProcessImageNameW(proc, 0, w, &wn) && w[0]) {
        const wchar_t* base = w;
        for (const wchar_t* pth = w; *pth; ++pth) if (*pth == L'\\') base = pth + 1;
        int nb = WideCharToMultiByte(CP_UTF8, 0, base, -1, out, cap, nullptr, nullptr);
        if (nb > 0 && out[0]) return true;
    }
    char a[MAX_PATH] = {};
    DWORD an = MAX_PATH;
    if (QueryFullProcessImageNameA(proc, 0, a, &an) && a[0]) {
        const char* base = a;
        if (const char* sl = strrchr(a, '\\')) base = sl + 1;
        lstrcpynA(out, base, cap);
        return out[0] != 0;
    }
    return false;
}

static void GetSelfBaseName(char* out, int cap) {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    const char* base = path;
    if (const char* sl = strrchr(path, '\\')) base = sl + 1;
    lstrcpynA(out, base, cap);
}

static bool GetMapName(HANDLE proc, void* addr, char* out, int cap) {
    typedef DWORD (WINAPI *Fn)(HANDLE, LPVOID, LPSTR, DWORD);
    static Fn fn = nullptr;
    static bool init = false;
    if (!init) {
        init = true;
        HMODULE m = GetModuleHandleA("kernel32.dll");
        fn = m ? (Fn)GetProcAddress(m, "K32GetMappedFileNameA") : nullptr;
        if (!fn) {
            m = LoadLibraryA("psapi.dll");
            if (m) fn = (Fn)GetProcAddress(m, "GetMappedFileNameA");
        }
    }
    if (!out || cap <= 0) return false;
    out[0] = 0;
    if (!fn) return false;
    DWORD n = fn(proc, addr, out, (DWORD)cap);
    return n > 0;
}

static int FindAsciiI(const char* buf, int len, const char* needle) {
    int nlen = (int)strlen(needle);
    if (nlen <= 0 || len < nlen) return -1;
    for (int i = 0; i <= len - nlen; ++i) {
        int k = 0;
        for (; k < nlen; ++k) {
            unsigned char a = (unsigned char)buf[i + k];
            unsigned char b = (unsigned char)needle[k];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) break;
        }
        if (k == nlen) return i;
    }
    return -1;
}

static int FindUtf16I(const char* buf, int len, const char* needle) {
    int nlen = (int)strlen(needle);
    int bytes = nlen * 2;
    if (nlen <= 0 || len < bytes) return -1;
    for (int i = 0; i <= len - bytes; ++i) {
        int k = 0;
        for (; k < nlen; ++k) {
            unsigned char lo = (unsigned char)buf[i + k * 2];
            unsigned char hi = (unsigned char)buf[i + k * 2 + 1];
            if (hi != 0) break;
            char a = (char)lo, b = needle[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
        }
        if (k == nlen) return i;
    }
    return -1;
}

static void ToHexLower(const char* s, char* out, int cap) {
    static const char* hx = "0123456789abcdef";
    int o = 0;
    for (int i = 0; s[i] && o + 2 < cap; ++i) {
        unsigned char c = (unsigned char)s[i];
        out[o++] = hx[c >> 4];
        out[o++] = hx[c & 15];
    }
    out[o] = 0;
}

static void ExtractPrintable(const char* buf, int len, int at, int nlen, char* out, int cap) {
    int a = at - 20; if (a < 0) a = 0;
    int b = at + nlen + 28; if (b > len) b = len;
    int o = 0;
    for (int i = a; i < b && o < cap - 1; ++i) {
        unsigned char c = (unsigned char)buf[i];
        out[o++] = (c >= 32 && c < 127) ? (char)c : '.';
    }
    out[o] = 0;
}

static int FindProcessPids(const wchar_t* exe, DWORD* pids, int maxN) {
    typedef struct _UNI_STR { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } UNI_STR;
    typedef struct _SPI {
        ULONG NextEntryOffset;
        ULONG NumberOfThreads;
        LARGE_INTEGER WorkingSetPrivateSize;
        ULONG HardFaultCount;
        ULONG NumberOfThreadsHighWatermark;
        ULONGLONG CycleTime;
        LARGE_INTEGER CreateTime;
        LARGE_INTEGER UserTime;
        LARGE_INTEGER KernelTime;
        UNI_STR ImageName;
        LONG BasePriority;
        ULONG AlignPid;
        ULONG_PTR UniqueProcessId;
    } SPI;
    typedef LONG (WINAPI *NtQsi)(ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtQsi q = ntdll ? (NtQsi)GetProcAddress(ntdll, "NtQuerySystemInformation") : nullptr;
    if (!q || !pids || maxN <= 0) return 0;
    ULONG cap = 1 << 20;
    void* mem = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return 0;
    ULONG ret = 0;
    LONG st = q(5, mem, cap, &ret);
    if (st < 0) {
        VirtualFree(mem, 0, MEM_RELEASE);
        cap = ret + 0x10000;
        mem = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) return 0;
        st = q(5, mem, cap, &ret);
        if (st < 0) { VirtualFree(mem, 0, MEM_RELEASE); return 0; }
    }
    int found = 0;
    BYTE* p = (BYTE*)mem;
    int w = (int)wcslen(exe);
    for (;;) {
        SPI* s = (SPI*)p;
        if (s->ImageName.Buffer && s->ImageName.Length) {
            int n = s->ImageName.Length / (int)sizeof(wchar_t);
            if (n == w && _wcsnicmp(s->ImageName.Buffer, exe, n) == 0) {
                DWORD pid = (DWORD)(ULONG_PTR)s->UniqueProcessId;
                if (pid) {
                    bool dup = false;
                    for (int i = 0; i < found; ++i) if (pids[i] == pid) { dup = true; break; }
                    if (!dup && found < maxN) pids[found++] = pid;
                }
            }
        }
        if (!s->NextEntryOffset) break;
        p += s->NextEntryOffset;
    }
    VirtualFree(mem, 0, MEM_RELEASE);
    if (found == 0) {
        HWND sh = GetShellWindow();
        DWORD pid = 0;
        if (sh) GetWindowThreadProcessId(sh, &pid);
        if (pid) pids[found++] = pid;
    }
    return found;
}

static HANDLE OpenProcRead(DWORD pid) {
    static const DWORD acc[] = {
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
        PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION,
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
        PROCESS_VM_READ,
        0
    };
    for (int i = 0; acc[i]; ++i) {
        HANDLE h = OpenProcess(acc[i], FALSE, pid);
        if (h) return h;
    }
    return nullptr;
}

static void AddProcessHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                          DWORD pid, const char* pretty, const char* extra) {
    char key[64];
    snprintf(key, sizeof(key), "proc:%lu", (unsigned long)pid);
    if (liveCs) EnterCriticalSection(liveCs);
    if (AddHit(out, n, cap, key, pretty, CheatProcess, false) && n > 0)
        lstrcpynA(out[n - 1].extra, extra ? extra : "", 80);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static void AddMemHit(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs,
                      const char* procName, DWORD pid, void* addr, const char* label) {
    char key[MAX_PATH];
    snprintf(key, MAX_PATH, "%s#%lu#%p", procName && procName[0] ? procName : "proc",
             (unsigned long)pid, addr);
    if (liveCs) EnterCriticalSection(liveCs);
    if (AddHit(out, n, cap, key, label, CheatModule, false) && n > 0)
        lstrcpynA(out[n - 1].extra, procName ? procName : "", 80);
    if (liveCs) LeaveCriticalSection(liveCs);
}

static bool ProtReadable(DWORD prot) {
    DWORD p = prot & 0xFF;
    if (prot & PAGE_GUARD) return false;
    return p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
           p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}

struct MemNeedle {
    char ascii[MAX_PATH];
    char hex[160];
    const char* label;
    int alen;
    int hlen;
};

static void PushNeedle(MemNeedle* dst, int& nn, int maxN, const char* ascii, const char* label) {
    if (nn >= maxN || !ascii || !ascii[0]) return;
    for (int i = 0; i < nn; ++i)
        if (_stricmp(dst[i].ascii, ascii) == 0) return;
    lstrcpynA(dst[nn].ascii, ascii, MAX_PATH);
    ToHexLower(dst[nn].ascii, dst[nn].hex, 160);
    dst[nn].label = label;
    dst[nn].alen = (int)strlen(dst[nn].ascii);
    dst[nn].hlen = (int)strlen(dst[nn].hex);
    ++nn;
}

struct ProcEnt {
    DWORD pid;
    char  name[80];
};
static int EnumAllProcs(ProcEnt* out, int maxN);

static void FillSobfoxNeedles(MemNeedle* nd, int& nn, int maxN) {
    char pd[MAX_PATH];
    GetProgramDataPath(pd, MAX_PATH);
    char tmp[MAX_PATH];
    PushNeedle(nd, nn, maxN, "GoogleLSC\\DLC\\MPR.dll", "Sobfox DLC\\MPR.dll (memory)");
    PushNeedle(nd, nn, maxN, "GoogleLSC/DLC/MPR.dll", "Sobfox DLC\\MPR.dll (memory)");
    PushNeedle(nd, nn, maxN, "GoogleLSC\\WinRAR.exe", "Sobfox WinRAR.exe (memory)");
    PushNeedle(nd, nn, maxN, "GoogleLSC/WinRAR.exe", "Sobfox WinRAR.exe (memory)");
    PushNeedle(nd, nn, maxN, "GoogleLSC\\MPR.dll", "Sobfox MPR.dll (memory)");
    PushNeedle(nd, nn, maxN, "GoogleLSC/MPR.dll", "Sobfox MPR.dll (memory)");
    snprintf(tmp, MAX_PATH, "%s\\GoogleLSC\\DLC\\MPR.dll", pd);
    PushNeedle(nd, nn, maxN, tmp, "Sobfox DLC\\MPR.dll (memory)");
    snprintf(tmp, MAX_PATH, "%s\\GoogleLSC\\WinRAR.exe", pd);
    PushNeedle(nd, nn, maxN, tmp, "Sobfox WinRAR.exe (memory)");
    snprintf(tmp, MAX_PATH, "%s\\GoogleLSC\\MPR.dll", pd);
    PushNeedle(nd, nn, maxN, tmp, "Sobfox MPR.dll (memory)");
    PushNeedle(nd, nn, maxN, "C:\\ProgramData\\GoogleLSC\\DLC\\MPR.dll", "Sobfox DLC\\MPR.dll (memory)");
    PushNeedle(nd, nn, maxN, "C:\\ProgramData\\GoogleLSC\\WinRAR.exe", "Sobfox WinRAR.exe (memory)");
    PushNeedle(nd, nn, maxN, "C:\\ProgramData\\GoogleLSC\\MPR.dll", "Sobfox MPR.dll (memory)");
}

static void ScanProcessMemory(HANDLE proc, DWORD pid, const char* pretty,
                              bool ghosts, MemNeedle* nd, int nn, char* buf, SIZE_T chunk,
                              CheatHit* out, int& n, int cap, int& memHits, int memCap,
                              CRITICAL_SECTION* liveCs) {
    BYTE* addr = nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    while (n < cap && VirtualQueryEx(proc, addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        BYTE* next = (BYTE*)mbi.BaseAddress + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
        if (mbi.State != MEM_COMMIT || !ProtReadable(mbi.Protect)) continue;
        if (mbi.Type == MEM_IMAGE) continue;
        if (mbi.Type == MEM_MAPPED && mbi.RegionSize > (SIZE_T)(8 << 20)) continue;

        char map[MAX_PATH] = {};
        if (GetMapName(proc, mbi.BaseAddress, map, MAX_PATH) && IsWindowsMprText(map)) {
            AddExcludedHit(out, n, cap, liveCs, map, "Excluded (Windows mpr.dll)", false, pretty);
            continue;
        }

        SIZE_T left = mbi.RegionSize;
        BYTE* cur = (BYTE*)mbi.BaseAddress;
        while (left && n < cap) {
            SIZE_T want = left > chunk ? chunk : left;
            SIZE_T got = 0;
            if (!ReadProcessMemory(proc, cur, buf, want, &got) || got < 8) break;
            if (ghosts) {
                HarvestGhostAscii(buf, (int)got, pretty, out, n, cap, liveCs);
                HarvestGhostUtf16(buf, (int)got, pretty, out, n, cap, liveCs);
            }
            if (memHits < memCap) {
                int off = 0;
                while (off < (int)got && memHits < memCap && n < cap) {
                    int pick = -1, plen = 0;
                    const char* lab = nullptr;
                    for (int ni = 0; ni < nn; ++ni) {
                        int remain = (int)got - off;
                        int a = FindAsciiI(buf + off, remain, nd[ni].ascii);
                        int u = FindUtf16I(buf + off, remain, nd[ni].ascii);
                        int h = nd[ni].hlen > 0 ? FindAsciiI(buf + off, remain, nd[ni].hex) : -1;
                        if (a >= 0 && (pick < 0 || a < pick)) {
                            pick = a; plen = nd[ni].alen; lab = nd[ni].label;
                        }
                        if (u >= 0 && (pick < 0 || u < pick)) {
                            pick = u; plen = nd[ni].alen * 2; lab = nd[ni].label;
                        }
                        if (h >= 0 && (pick < 0 || h < pick)) {
                            pick = h; plen = nd[ni].hlen; lab = nd[ni].label;
                        }
                    }
                    if (pick < 0 || !lab) break;
                    char ctx[80];
                    ExtractPrintable(buf, (int)got, off + pick, plen > 0 ? plen : 8, ctx, 80);
                    if (!IsWindowsMprText(ctx)) {
                        AddMemHit(out, n, cap, liveCs, pretty, pid, cur + off + pick, lab);
                        ++memHits;
                    }
                    off += pick + (plen > 0 ? plen : 1);
                }
            }
            if (got < want) break;
            cur += got;
            left -= got;
        }
    }
}

static void ScanAllReadableProcesses(CheatHit* out, int& n, int cap,
                                     CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    SetProgress(liveCs, progress, progressCap, "processes");
    EnableDebugPriv();
    RefreshSvcPids();

    char selfName[80] = {};
    GetSelfBaseName(selfName, 80);
    DWORD selfPid = GetCurrentProcessId();

    ProcEnt list[400];
    int np = EnumAllProcs(list, 400);
    for (int i = 1; i < np; ++i) {
        ProcEnt key = list[i];
        int rk = ProcRank(key.name);
        int j = i - 1;
        while (j >= 0 && ProcRank(list[j].name) > rk) {
            list[j + 1] = list[j];
            --j;
        }
        list[j + 1] = key;
    }

    MemNeedle nd[16];
    int nn = 0;
    FillSobfoxNeedles(nd, nn, 16);

    const SIZE_T chunk = 1 << 20;
    char* buf = (char*)VirtualAlloc(nullptr, chunk + 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) {
        AddTimeHit(out, n, cap, liveCs, "memoria: sem buffer", "", CheatWarn);
        return;
    }

    int memHits = 0;
    const int memCap = 32;

    for (int i = 0; i < np && n < cap; ++i) {
        DWORD pid = list[i].pid;
        const char* raw = list[i].name[0] ? list[i].name : "unknown";
        if (pid <= 4 || pid == selfPid) continue;
        if (selfName[0] && _stricmp(raw, selfName) == 0) continue;
        if (IsCsrssName(raw)) {
            AddExcludedHit(out, n, cap, liveCs, "csrss.exe", "Excluded (CSRSS)", false, "protected");
            continue;
        }

        char prog[96];
        snprintf(prog, sizeof(prog), "%s", raw);
        SetProgress(liveCs, progress, progressCap, prog);

        HANDLE probe = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!probe) continue;
        if (IsPplProcess(probe)) {
            char key[96];
            snprintf(key, sizeof(key), "ppl:%s", raw);
            AddExcludedHit(out, n, cap, liveCs, key, "Excluded (PPL)", false, raw);
            CloseHandle(probe);
            continue;
        }
        CloseHandle(probe);

        char pretty[96];
        FormatProcLabel(pid, raw, pretty, 96);
        SetProgress(liveCs, progress, progressCap, pretty);

        HANDLE proc = OpenProcRead(pid);
        char extra[80];
        if (proc) {
            char base[80] = {};
            if (GetProcBaseName(proc, base, 80) && base[0]) {
                FormatProcLabel(pid, base, pretty, 96);
                lstrcpynA(list[i].name, base, 80);
            }
            snprintf(extra, sizeof(extra), "pid %lu", (unsigned long)pid);
            AddProcessHit(out, n, cap, liveCs, pid, pretty, extra);
            ScanProcessMemory(proc, pid, pretty, ShouldHarvestGhosts(list[i].name),
                              nd, nn, buf, chunk, out, n, cap, memHits, memCap, liveCs);
            CloseHandle(proc);
        } else {
            snprintf(extra, sizeof(extra), "pid %lu  no access", (unsigned long)pid);
            AddProcessHit(out, n, cap, liveCs, pid, pretty, extra);
        }
    }
    VirtualFree(buf, 0, MEM_RELEASE);
}


static int EnumAllProcs(ProcEnt* out, int maxN) {
    typedef struct _UNI_STR { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } UNI_STR;
    typedef struct _SPI {
        ULONG NextEntryOffset;
        ULONG NumberOfThreads;
        LARGE_INTEGER WorkingSetPrivateSize;
        ULONG HardFaultCount;
        ULONG NumberOfThreadsHighWatermark;
        ULONGLONG CycleTime;
        LARGE_INTEGER CreateTime;
        LARGE_INTEGER UserTime;
        LARGE_INTEGER KernelTime;
        UNI_STR ImageName;
        LONG BasePriority;
        ULONG AlignPid;
        ULONG_PTR UniqueProcessId;
    } SPI;
    typedef LONG (WINAPI *NtQsi)(ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtQsi q = ntdll ? (NtQsi)GetProcAddress(ntdll, "NtQuerySystemInformation") : nullptr;
    if (!q || !out || maxN <= 0) return 0;
    ULONG cap = 1 << 20;
    void* mem = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return 0;
    ULONG ret = 0;
    LONG st = q(5, mem, cap, &ret);
    if (st < 0) {
        VirtualFree(mem, 0, MEM_RELEASE);
        cap = ret + 0x10000;
        mem = VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) return 0;
        st = q(5, mem, cap, &ret);
        if (st < 0) { VirtualFree(mem, 0, MEM_RELEASE); return 0; }
    }
    int found = 0;
    BYTE* p = (BYTE*)mem;
    for (;;) {
        SPI* s = (SPI*)p;
        DWORD pid = (DWORD)(ULONG_PTR)s->UniqueProcessId;
        if (pid > 4 && found < maxN) {
            out[found].pid = pid;
            out[found].name[0] = 0;
            if (s->ImageName.Buffer && s->ImageName.Length) {
                int wn = s->ImageName.Length / (int)sizeof(wchar_t);
                int nb = WideCharToMultiByte(CP_UTF8, 0, s->ImageName.Buffer, wn,
                                             out[found].name, 79, nullptr, nullptr);
                if (nb < 0) nb = 0;
                if (nb > 79) nb = 79;
                out[found].name[nb] = 0;
            }
            if (!out[found].name[0]) lstrcpynA(out[found].name, "unknown", 80);
            ++found;
        }
        if (!s->NextEntryOffset) break;
        p += s->NextEntryOffset;
    }
    VirtualFree(mem, 0, MEM_RELEASE);
    return found;
}

static void ScanAllProcessGhosts(CheatHit* out, int& n, int cap,
                                 CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    SetProgress(liveCs, progress, progressCap, "explorer.exe (deleted)");
    EnableDebugPriv();
    DWORD pids[8] = {};
    int np = FindProcessPids(L"explorer.exe", pids, 8);
    if (np <= 0) return;
    const SIZE_T chunk = 1 << 20;
    char* buf = (char*)VirtualAlloc(nullptr, chunk + 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) return;
    const int ghostMax = 48;
    int ghost0 = n;
    for (int i = 0; i < np && n < cap && (n - ghost0) < ghostMax; ++i) {
        HANDLE proc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pids[i]);
        if (!proc) continue;
        char img[MAX_PATH] = {};
        DWORD imgN = MAX_PATH;
        if (!QueryFullProcessImageNameA(proc, 0, img, &imgN)) {
            CloseHandle(proc);
            continue;
        }
        const char* base = img;
        if (const char* sl = strrchr(img, '\\')) base = sl + 1;
        if (_stricmp(base, "explorer.exe") != 0) {
            CloseHandle(proc);
            continue;
        }
        BYTE* addr = nullptr;
        MEMORY_BASIC_INFORMATION mbi;
        while (n < cap && (n - ghost0) < ghostMax &&
               VirtualQueryEx(proc, addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
            BYTE* next = (BYTE*)mbi.BaseAddress + mbi.RegionSize;
            if (next <= addr) break;
            addr = next;
            if (mbi.State != MEM_COMMIT || !ProtReadable(mbi.Protect)) continue;
            SIZE_T left = mbi.RegionSize;
            BYTE* cur = (BYTE*)mbi.BaseAddress;
            while (left && n < cap && (n - ghost0) < ghostMax) {
                SIZE_T want = left > chunk ? chunk : left;
                SIZE_T got = 0;
                if (!ReadProcessMemory(proc, cur, buf, want, &got) || got < 8) break;
                HarvestGhostAscii(buf, (int)got, "explorer.exe", out, n, cap, liveCs);
                HarvestGhostUtf16(buf, (int)got, "explorer.exe", out, n, cap, liveCs);
                if (got < want) break;
                cur += got;
                left -= got;
            }
        }
        CloseHandle(proc);
    }
    VirtualFree(buf, 0, MEM_RELEASE);
}

static void ScanAllDrives(CheatHit* out, int& n, int cap,
                          CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    DWORD mask = GetLogicalDrives();
    for (char L = 'C'; L <= 'Z' && n < cap; ++L) {
        if (!(mask & (1u << (L - 'A')))) continue;
        char root[4] = { L, ':', '\\', 0 };
        UINT type = GetDriveTypeA(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        SetProgress(liveCs, progress, progressCap, root);
        ScanDir(root, 0, 20, out, n, cap, liveCs, progress, progressCap);
    }
}

static int ScanCheatPaths(CheatHit* out, int& n, int cap, CRITICAL_SECTION* liveCs, char* progress, int progressCap) {
    n = 0;
    SetProgress(liveCs, progress, progressCap, "boot times");
    ScanBootTimes(out, n, cap, liveCs);
    const int total = (int)(sizeof(kCheatPaths) / sizeof(kCheatPaths[0]));
    for (int i = 0; i < total && n < cap; ++i) {
        char full[MAX_PATH];
        if (!ExpandCheatPath(kCheatPaths[i].path, full, MAX_PATH)) continue;
        bool dir = false;
        if (!PathExistsWin(full, &dir)) continue;
        AddSobfoxHit(out, n, cap, liveCs, full, kCheatPaths[i].label, dir);
    }
    ScanProgramDataSobfox(out, n, cap, liveCs, progress, progressCap);
    ScanAllReadableProcesses(out, n, cap, liveCs, progress, progressCap);
    ScanAllDrives(out, n, cap, liveCs, progress, progressCap);
    return n;
}

static void OpenHitFolder(const CheatHit& hit) {
    char dir[MAX_PATH];
    lstrcpynA(dir, hit.path, MAX_PATH);
    if (!hit.isDir) {
        if (char* slash = strrchr(dir, '\\')) *slash = 0;
    }
    if (dir[0]) ShellExecuteA(nullptr, "open", dir, nullptr, nullptr, SW_SHOWNORMAL);
}

#define ICON_FA_TIMES                 "\xef\x80\x8d"
#define ICON_FA_CHECK                 "\xef\x80\x8c"
#define ICON_FA_SEARCH                "\xef\x80\x82"
#define ICON_FA_COGS                  "\xef\x82\x85"
#define ICON_FA_TOGGLE_ON             "\xef\x88\x85"
#define ICON_FA_TOGGLE_OFF            "\xef\x88\x84"
#define ICON_FA_EXCLAMATION_CIRCLE    "\xef\x81\xaa"
#define ICON_FA_EXCLAMATION_TRIANGLE  "\xef\x81\xb1"
#define ICON_FA_FILE                  "\xef\x85\x9b"
#define ICON_FA_BUG                   "\xef\x86\x88"
#define ICON_FA_SHIELD_ALT            "\xef\x8f\xad"
#define ICON_FA_FOLDER_OPEN           "\xef\x81\xbc"
#define ICON_FA_WINDOW_MINIMIZE       "\xef\x8b\x91"
#define ICON_FA_TRASH                 "\xef\x87\xb8"
#define ICON_FA_LAYER_GROUP           "\xef\x97\xbd"
#define ICON_FA_MEMORY                "\xef\x94\xb8"
#define ICON_FA_BAN                   "\xef\x81\x9e"
#define ICON_FA_CLOCK                 "\xef\x80\x97"
#define ICON_FA_GHOST                 "\xef\x9b\xa2"

#ifndef LWA_ALPHA
#define LWA_ALPHA 0x00000002
#endif

static const float kIconSize  = 16.0f;
static const float kTitleSize = 34.0f;
static const float kWndR      = 14.0f;
static const float kCardR     = 14.0f;
static const float kCardTop   = 84.0f;
static const float kCardW     = 900.0f;
static const float kCardSvcH  = 40.0f;
static const float kCardTabH  = 32.0f;
static const float kCardRowH  = 28.0f;
static const int   kCardRows  = 11;
static const float kCardPad   = 12.0f;
static const float kBtnW      = 252.0f;
static const float kBtnH      = 48.0f;
static const float kBtnGap    = 16.0f;

static float CardH() {
    return kCardSvcH + kCardTabH + 10.f + kCardRowH * (float)kCardRows + kCardPad;
}
static float BtnY(const ImVec2& wp) {
    return wp.y + kCardTop + CardH() + kBtnGap;
}

static ID3D11Device*           g_pd3dDevice = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*         g_pSwapChain = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
static HWND                    g_hWnd = nullptr;
static ImVec2                  g_shellPos(0, 0);
static ImVec2                  g_shellSize(1000, 700);
static bool                    g_running = true;
static bool                    g_scanning = false;
static volatile LONG           g_scanBusy = 0;
static CRITICAL_SECTION        g_hitLock;
static CheatHit                g_hits[256];
static int                     g_hitCount = 0;
static char                    g_scanProgress[MAX_PATH];
static int                     g_resizeW = 0, g_resizeH = 0;
static ImFont*                 g_IconFont = nullptr;
static ImFont*                 g_TitleFont = nullptr;
static ImFont*                 g_VerseFont = nullptr;
static const float             kVerseSize = 28.0f;
static const float             kPraiseSize = 32.0f;
static float                   g_chipHv[8] = {};
static float                   g_tabHv[4] = {};
static float                   g_rowHv[256] = {};
static float                   g_foldHv[256] = {};
static int                     g_logTab = 0;

static float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float Ease(float t) { t = Clampf(t, 0, 1); return t * t * (3 - 2 * t); }
static float Dt() { float d = ImGui::GetIO().DeltaTime; return d > 0.1f ? 0.1f : d; }
static void  Toward(float& v, float target, float spd) {
    v += (target - v) * Dt() * spd;
    if (v < 0.001f) v = 0;
    if (v > 0.999f && target >= 1) v = 1;
}
static ImU32 CA(int r, int g, int b, float a) {
    return IM_COL32(r, g, b, (int)(Clampf(a, 0, 1) * 255));
}
static ImU32 CG(float v, float a) {
    int c = (int)(Clampf(v, 0, 1) * 255);
    return IM_COL32(c, c, c, (int)(Clampf(a, 0, 1) * 255));
}
static ImU32 WithA(ImU32 c, float a) {
    return (c & 0x00FFFFFF) | ((ImU32)(int)(Clampf(a, 0, 1) * 255) << 24);
}
static void Hair(ImDrawList* dl, float x0, float y, float x1, ImU32 col) {
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + 1.f), col);
}
static void VBar(ImDrawList* dl, float x, float y0, float y1, float w, ImU32 col) {
    dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + w, y1), col);
}

static void DrawFa(ImDrawList* dl, const char* icon, ImVec2 p, float sz, ImU32 col) {
    if (!g_IconFont || !icon || !icon[0]) return;
    ImVec2 s = g_IconFont->CalcTextSizeA(sz, FLT_MAX, 0, icon);
    dl->AddText(g_IconFont, sz, ImVec2(p.x - s.x * 0.5f, p.y - s.y * 0.5f), col, icon);
}

static ImFont* LoadFileFont(ImGuiIO& io, float size, const char** paths, const ImWchar* ranges) {
    ImFontConfig cfg;
    cfg.PixelSnapH = true;
    cfg.OversampleH = cfg.OversampleV = 1;
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (char* s = strrchr(exe, '\\')) *s = 0;
    for (int i = 0; paths[i]; ++i) {
        char full[MAX_PATH];
        if (paths[i][0] == '\\')
            snprintf(full, sizeof(full), "%s%s", exe, paths[i]);
        else
            snprintf(full, sizeof(full), "%s", paths[i]);
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(full, size, &cfg, ranges))
            return f;
    }
    return nullptr;
}

static ImFont* LoadFaFont(ImGuiIO& io, float size) {
    static const ImWchar fa[] = { 0xf000, 0xf8ff, 0 };
    const char* paths[] = {
        "\\..\\inc\\fontawesome\\fa-solid-900.ttf",
        "\\inc\\fontawesome\\fa-solid-900.ttf",
        "inc/fontawesome/fa-solid-900.ttf",
        "../inc/fontawesome/fa-solid-900.ttf",
        nullptr
    };
    if (ImFont* f = LoadFileFont(io, size, paths, fa))
        return f;
    ImFontConfig cfg;
    cfg.PixelSnapH = true;
    cfg.OversampleH = cfg.OversampleV = 1;
    cfg.FontDataOwnedByAtlas = false;
    if (ImFont* f = io.Fonts->AddFontFromMemoryTTF((void*)g_faSolid900Ttf, (int)g_faSolid900TtfSize, size, &cfg, fa))
        return f;
    return io.Fonts->AddFontFromMemoryCompressedTTF((void*)g_faSolid900Ttf, (int)g_faSolid900TtfSize, size, &cfg, fa);
}

static void DrawShellTitle() {
    const char* title = "Kernel11 Scanner";
    ImFont* font = g_TitleFont ? g_TitleFont : ImGui::GetFont();
    ImVec2 tsz = font->CalcTextSizeA(kTitleSize, FLT_MAX, 0, title);
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImVec2 tp(wp.x + (ws.x - tsz.x) * 0.5f, wp.y + 18);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddText(font, kTitleSize, tp, IM_COL32(248, 248, 248, 255), title);
    float lineW = tsz.x * 0.28f;
    float cx = tp.x + tsz.x * 0.5f;
    Hair(dl, cx - lineW * 0.5f, tp.y + tsz.y + 5.f, cx + lineW * 0.5f, IM_COL32(255, 255, 255, 48));
}

static void DrawCross(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    float t = s * 0.10f;
    float rnd = t;
    dl->AddRectFilled(ImVec2(c.x - t, c.y - s * 0.64f), ImVec2(c.x + t, c.y + s * 0.64f), col, rnd);
    float by = c.y - s * 0.24f;
    dl->AddRectFilled(ImVec2(c.x - s * 0.38f, by - t), ImVec2(c.x + s * 0.38f, by + t), col, rnd);
}

static void DrawIdleVerse() {
    static float vis;
    Toward(vis, g_scanning ? 0.f : 1.f, 8);
    if (vis < 0.01f) return;
    float fade = Ease(vis);
    ImFont* font = g_VerseFont ? g_VerseFont : ImGui::GetFont();
    ImFont* ui = ImGui::GetFont();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    float cx = wp.x + ws.x * 0.5f;
    float top = wp.y + 88.f;
    float bot = BtnY(wp) - 14.f;
    const char* lines[] = {
        "Confia no Senhor de todo o teu cora\xc3\xa7\xc3\xa3o,",
        "e n\xc3\xa3o te estribes no teu pr\xc3\xb3prio entendimento.",
        "Reconhece-o em todos os teus caminhos,",
        "e ele endireitar\xc3\xa1 as tuas veredas."
    };
    const char* ref = "Prov\xc3\xa9rbios 3:5-6";
    const char* praise = "Deus Seja Louvado";

    float verseH = 0.f;
    ImVec2 lsz[4];
    for (int i = 0; i < 4; ++i) {
        lsz[i] = font->CalcTextSizeA(kVerseSize, FLT_MAX, 0, lines[i]);
        verseH += lsz[i].y + 8.f;
    }
    ImVec2 rsz = ui->CalcTextSizeA(16.f, FLT_MAX, 0, ref);
    ImVec2 psz = font->CalcTextSizeA(kPraiseSize, FLT_MAX, 0, praise);
    float crossS = 48.f;
    float block = crossS + 22.f + verseH + 16.f + rsz.y + 20.f + psz.y;
    float y = top + (bot - top - block) * 0.36f;
    if (y < top) y = top;

    DrawCross(dl, ImVec2(cx, y + crossS * 0.62f), crossS, CA(238, 238, 238, fade));
    y += crossS + 22.f;

    for (int i = 0; i < 4; ++i) {
        dl->AddText(font, kVerseSize, ImVec2(cx - lsz[i].x * 0.5f, y),
                    CA(228, 228, 228, fade), lines[i]);
        y += lsz[i].y + 8.f;
    }
    y += 10.f;
    Hair(dl, cx - 28.f, y, cx + 28.f, CA(255, 255, 255, 0.18f * fade));
    y += 12.f;
    dl->AddText(ui, 16.f, ImVec2(cx - rsz.x * 0.5f, y),
                CA(168, 168, 168, fade), ref);
    y += rsz.y + 20.f;
    dl->AddText(font, kPraiseSize, ImVec2(cx - psz.x * 0.5f, y),
                CA(242, 242, 242, fade), praise);
}

static bool g_svcOn[7] = {};
static float g_svcNextQuery = 0.f;

static bool QueryServiceRunning(const char* name) {
    if (!name || !name[0]) return false;
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceA(scm, name, SERVICE_QUERY_STATUS);
    bool on = false;
    if (svc) {
        SERVICE_STATUS st = {};
        if (QueryServiceStatus(svc, &st))
            on = (st.dwCurrentState == SERVICE_RUNNING);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return on;
}

static void RefreshWatchServices() {
    float now = (float)GetTickCount() * 0.001f;
    if (now < g_svcNextQuery) return;
    g_svcNextQuery = now + 1.5f;
    for (int i = 0; i < kWatchSvcCount; ++i) {
        bool on = false;
        for (int n = 0; n < 3 && kWatchSvcs[i].names[n]; ++n) {
            if (QueryServiceRunning(kWatchSvcs[i].names[n])) { on = true; break; }
        }
        g_svcOn[i] = on;
    }
}

static void DrawServiceStrip(ImDrawList* dl, ImFont* font, float x, float y, float w, float fade) {
    RefreshWatchServices();
    const float chipH = 24.f, gap = 6.f, padX = 9.f;
    float widths[8] = {};
    float total = 0.f;
    ImVec2 nsz[8];
    for (int i = 0; i < kWatchSvcCount; ++i) {
        nsz[i] = font->CalcTextSizeA(12.5f, FLT_MAX, 0, kWatchSvcs[i].label);
        widths[i] = padX + nsz[i].x + 6.f + 14.f + padX;
        total += widths[i];
    }
    total += gap * (float)(kWatchSvcCount - 1);
    float sx = x + (w - total) * 0.5f;
    float cy = y + chipH * 0.5f;
    for (int i = 0; i < kWatchSvcCount; ++i) {
        bool on = g_svcOn[i];
        ImVec2 mn(sx, y), mx(sx + widths[i], y + chipH);
        Toward(g_chipHv[i], ImGui::IsMouseHoveringRect(mn, mx) ? 1.f : 0.f, 14);
        float he = Ease(g_chipHv[i]);
        float rnd = chipH * 0.5f;
        dl->AddRectFilled(mn, mx, CA(255, 255, 255, (0.030f + (on ? 0.018f : 0.008f) + 0.07f * he) * fade), rnd);
        dl->AddText(font, 12.5f, ImVec2(sx + padX, cy - nsz[i].y * 0.5f),
                    CA(200 + (int)(30 * he), 200 + (int)(30 * he), 200 + (int)(30 * he), fade), kWatchSvcs[i].label);
        ImU32 ic = on ? CA(72, 210, 98, fade) : CA(232, 68, 68, fade);
        DrawFa(dl, on ? ICON_FA_CHECK : ICON_FA_TIMES,
               ImVec2(mx.x - padX - 7.f, cy), kIconSize, ic);
        sx += widths[i] + gap;
    }
}

static void DrawShellChrome() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImVec2 mn(wp.x + 1, wp.y + 1), mx(wp.x + ws.x - 1, wp.y + ws.y - 1);
    dl->AddRect(mn, mx, IM_COL32(255, 255, 255, 42), kWndR, 1.2f);
    dl->AddRect(ImVec2(mn.x + 1.f, mn.y + 1.f), ImVec2(mx.x - 1.f, mx.y - 1.f),
                IM_COL32(255, 255, 255, 14), kWndR - 1.f, 1.0f);
    dl->AddRectFilledMultiColor(
        ImVec2(wp.x + 16, wp.y + 2), ImVec2(wp.x + ws.x - 16, wp.y + 58),
        IM_COL32(255, 255, 255, 16), IM_COL32(255, 255, 255, 16),
        IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
    Hair(dl, wp.x + 32, wp.y + 68, wp.x + ws.x - 32, IM_COL32(255, 255, 255, 20));
}

static void ResizeSwapchain(int w, int h) {
    if (!g_pSwapChain || w < 8 || h < 8) return;
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
    g_pSwapChain->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
    ID3D11Texture2D* bb = nullptr;
    const GUID iid = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
    g_pSwapChain->GetBuffer(0, iid, (void**)&bb);
    if (!bb) return;
    g_pd3dDevice->CreateRenderTargetView(bb, nullptr, &g_mainRenderTargetView);
    bb->Release();
}

static bool CaptionBtn(const char* id, const char* icon, ImVec2 p, float size, bool danger) {
    static float hvT[2], prT[2];
    int idx = (id[2] == 'i') ? 0 : 1;
    ImGui::SetCursorScreenPos(p);
    bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    bool hv = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    Toward(hvT[idx], hv ? 1.f : 0.f, 14);
    Toward(prT[idx], held ? 1.f : 0.f, 18);
    float he = Ease(hvT[idx]), pe = Ease(prT[idx]);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    if (he > 0.01f) {
        int fa = (int)(((danger ? 46.f : 22.f) + pe * 24.f) * he);
        ImU32 fill = danger ? IM_COL32(210, 48, 48, fa) : IM_COL32(255, 255, 255, fa);
        dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), fill, 8.f);
    }
    float bright = 0.66f + 0.34f * he;
    ImU32 col = danger
        ? CA((int)(255), (int)(230 + 25 * (1 - he)), (int)(230 + 25 * (1 - he)), 1)
        : CG(bright, 1);
    if (id[2] == 'i') {
        dl->AddRectFilled(ImVec2(c.x - 4.6f, c.y - 0.85f), ImVec2(c.x + 4.6f, c.y + 0.85f), col);
    } else if (g_IconFont) {
        DrawFa(dl, icon, c, kIconSize, col);
    } else {
        dl->AddRectFilled(ImVec2(c.x - 4, c.y - 0.8f), ImVec2(c.x + 4, c.y + 0.8f), col);
    }
    return clicked;
}

static bool ShellCaptionButtons() {
    const float size = 30, gap = 6;
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    float x = wp.x + ws.x - (size * 2 + gap + 14);
    float y = wp.y + 12;
    if (CaptionBtn("##min", ICON_FA_WINDOW_MINIMIZE, ImVec2(x, y), size, false))
        ShowWindow(g_hWnd, SW_MINIMIZE);
    return CaptionBtn("##close", ICON_FA_TIMES, ImVec2(x + size + gap, y), size, true);
}

static bool ShellStartScanButton() {
    const float w = kBtnW, h = kBtnH;
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImVec2 base(wp.x + (ws.x - w) * 0.5f, BtnY(wp));

    static float scanT, hv, pr, searchT, doneT;
    bool busy = g_scanBusy != 0;
    bool finished = g_scanning && !busy;
    Toward(scanT, (g_scanning && busy) ? 1.f : 0.f, 9);
    Toward(doneT, finished ? 1.f : 0.f, 11);
    float ease = Ease(scanT);
    float doneE = Ease(doneT);

    ImGui::SetCursorScreenPos(base);
    ImGui::InvisibleButton("##startscan", ImVec2(w, h));
    bool clicked = ImGui::IsItemClicked();
    bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    Toward(hv, (hovered && !busy) ? 1.f : 0.f, 14);
    Toward(pr, (held && !busy) ? 1.f : 0.f, 18);
    if (busy) searchT += Dt();
    else if (scanT < 0.05f) searchT = 0;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* tf = ImGui::GetFont();

    if (ease < 0.995f) {
        float fade = 1 - ease;
        float lift = -1.6f * hv;
        float shrink = pr * 1.15f;
        ImVec2 bmin(base.x + shrink, base.y + shrink + lift);
        ImVec2 bmax(base.x + w - shrink, base.y + h - shrink + lift);
        float rnd = 999.f;
        dl->AddRectFilled(ImVec2(bmin.x - 1.2f, bmin.y - 1.2f), ImVec2(bmax.x + 1.2f, bmax.y + 1.2f),
                          CG(0.24f + 0.40f * hv, fade), rnd);
        dl->AddRectFilled(bmin, bmax, CG(0.050f + 0.065f * hv + 0.035f * pr, fade), rnd);

        bool showDone = doneE > 0.35f;
        const char* label = showDone ? "Scan Finished" : "Start Scan";
        const char* icn = showDone ? ICON_FA_CHECK : ICON_FA_SEARCH;
        ImVec2 lsz = tf->CalcTextSizeA(16, FLT_MAX, 0, label);
        ImVec2 isz(0, 0);
        float iconW = 0;
        if (g_IconFont) {
            isz = g_IconFont->CalcTextSizeA(kIconSize, FLT_MAX, 0, icn);
            iconW = isz.x + 10;
        }
        float cx = (bmin.x + bmax.x) * 0.5f, cy = (bmin.y + bmax.y) * 0.5f;
        ImU32 fg = showDone ? CA(120, 220, 140, fade) : CG(0.90f + 0.10f * hv, fade);
        float x = cx - (iconW + lsz.x) * 0.5f;
        if (g_IconFont) {
            DrawFa(dl, icn, ImVec2(x + isz.x * 0.5f, cy), kIconSize, fg);
            x += iconW;
        }
        dl->AddText(tf, 16, ImVec2(x, cy - lsz.y * 0.5f), fg, label);
    }

    if (ease > 0.02f) {
        float fade = ease, t = searchT, lupaSize = 32;
        int dots = ((int)(t * 2.6f)) % 4;
        char label[16] = "Scanning";
        for (int i = 0; i < dots; ++i) label[8 + i] = '.';
        label[8 + dots] = 0;

        ImVec2 lsz = tf->CalcTextSizeA(15, FLT_MAX, 0, "Scanning...");
        ImVec2 isz(lupaSize, lupaSize);
        if (g_IconFont) isz = g_IconFont->CalcTextSizeA(lupaSize, FLT_MAX, 0, ICON_FA_SEARCH);

        float limX = 16, limY = 7;
        float ox = Clampf(sinf(t * 0.90f) * limX, -limX, limX);
        float oy = Clampf(sinf(t * 1.35f + 0.6f) * limY, -limY, limY);
        float enter = (1 - ease) * 18;
        float lx = wp.x + ws.x * 0.5f + ox;
        float ly = base.y + 16 + oy + enter;

        if (g_IconFont)
            DrawFa(dl, ICON_FA_SEARCH, ImVec2(lx, ly), lupaSize, CA(245, 245, 245, fade));

        float lensR = lupaSize * 0.34f, bitSize = 8, cellW = bitSize * 0.72f;
        float scroll = t * 14, shift = scroll - floorf(scroll / cellW) * cellW;
        ImVec2 lensC(lx - isz.x * 0.08f, ly - isz.y * 0.10f);
        for (float gy = -lensR + 1; gy <= lensR - 1; gy += bitSize) {
            for (float gx = -lensR - cellW; gx <= lensR + cellW; gx += cellW) {
                float px = gx - shift, dist2 = px * px + gy * gy, rIn = lensR - 1.2f;
                if (dist2 > rIn * rIn) continue;
                float edge = Clampf(1 - sqrtf(dist2) / rIn, 0, 1);
                edge = edge * edge * (3 - 2 * edge);
                int col = (int)floorf((gx + scroll) / cellW);
                int row = (int)floorf(gy / bitSize);
                unsigned hh = (unsigned)(col * 73856093u) ^ (unsigned)(row * 19349663u);
                char ch[2] = { (char)('0' + (hh & 1u)), 0 };
                ImVec2 bsz = tf->CalcTextSizeA(bitSize, FLT_MAX, 0, ch);
                dl->AddText(tf, bitSize, ImVec2(lensC.x + px - bsz.x * 0.5f, lensC.y + gy - bsz.y * 0.5f),
                            IM_COL32(255, 255, 255, (int)(230 * fade * (0.22f + 0.78f * edge))), ch);
            }
        }
        dl->AddText(tf, 15, ImVec2(wp.x + (ws.x - lsz.x) * 0.5f, base.y + h - 2 + enter),
                    CA(210, 210, 210, fade), label);
    }
    return clicked;
}

static const char* KindIcon(CheatKind k) {
    switch (k) {
        case CheatUnsigned: return ICON_FA_EXCLAMATION_TRIANGLE;
        case CheatHash:     return ICON_FA_EXCLAMATION_TRIANGLE;
        case CheatModule:   return ICON_FA_EXCLAMATION_CIRCLE;
        case CheatAnomaly:  return ICON_FA_BUG;
        case CheatCert:     return ICON_FA_SHIELD_ALT;
        case CheatWarn:     return ICON_FA_EXCLAMATION_TRIANGLE;
        case CheatDeleted:  return ICON_FA_TRASH;
        case CheatExcluded: return ICON_FA_TIMES;
        case CheatProcess:  return ICON_FA_COGS;
        default:            return ICON_FA_FILE;
    }
}
static ImU32 KindColor(CheatKind k) {
    switch (k) {
        case CheatUnsigned: return IM_COL32(235, 180, 50, 255);
        case CheatHash:     return IM_COL32(235, 180, 50, 255);
        case CheatModule:   return IM_COL32(235, 64, 64, 255);
        case CheatAnomaly:  return IM_COL32(220, 90, 160, 255);
        case CheatCert:     return IM_COL32(80, 180, 255, 255);
        case CheatWarn:     return IM_COL32(235, 64, 64, 255);
        case CheatDeleted:  return IM_COL32(190, 190, 190, 255);
        case CheatExcluded: return IM_COL32(140, 140, 140, 255);
        case CheatProcess:  return IM_COL32(150, 170, 190, 255);
        default:            return IM_COL32(210, 210, 210, 255);
    }
}

static DWORD WINAPI ScanWorker(LPVOID) {
    ScanCheatPaths(g_hits, g_hitCount, 256, &g_hitLock, g_scanProgress, MAX_PATH);
    InterlockedExchange(&g_scanBusy, 0);
    return 0;
}

static void StartOrStopScan() {
    if (!g_scanning) {
        if (InterlockedCompareExchange(&g_scanBusy, 1, 0) != 0) return;
        EnterCriticalSection(&g_hitLock);
        g_hitCount = 0;
        LeaveCriticalSection(&g_hitLock);
        g_scanning = true;
        HANDLE th = CreateThread(nullptr, 0, ScanWorker, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
        else {
            InterlockedExchange(&g_scanBusy, 0);
            g_scanning = false;
        }
        return;
    }
    if (g_scanBusy) return;
    g_scanning = false;
    EnterCriticalSection(&g_hitLock);
    g_hitCount = 0;
    LeaveCriticalSection(&g_hitLock);
}

static bool IsTimeHit(const CheatHit& h) {
    if (strstr(h.label, "Boot Time")) return true;
    if (strstr(h.label, "DWM Restartado")) return true;
    return strstr(h.label, " Time:") != nullptr;
}

static bool IsBootChild(const char* label) {
    if (!label || strstr(label, "Boot Time PC")) return false;
    if (strstr(label, "DWM Restartado")) return true;
    return strstr(label, " Time:") != nullptr;
}

static bool HitIsMemory(const CheatHit& h) {
    if (h.kind == CheatProcess) return true;
    if (h.kind == CheatDeleted) return false;
    if (ContainsI(h.label, "(memory)")) return true;
    if (ContainsI(h.label, "memoria")) return true;
    if (strncmp(h.path, "proc:", 5) == 0) return true;
    if (strchr(h.path, '#')) return true;
    return false;
}

static bool HitIsExcluded(const CheatHit& h) {
    return h.kind == CheatExcluded;
}

static bool HitVisibleInTab(const CheatHit& h, int tab) {
    if (tab == 0) return h.kind != CheatProcess;
    if (tab == 1) return HitIsMemory(h);
    if (tab == 2) return HitIsExcluded(h) || h.kind == CheatDeleted;
    if (tab == 3) return IsTimeHit(h);
    return true;
}

static int HitRank(const CheatHit& h) {
    if (strstr(h.label, "Boot Time PC")) return 0;
    if (IsTimeHit(h)) return 1;
    if (ContainsI(h.label, "sobfox") || ContainsI(h.path, "sobfox") ||
        ContainsI(h.path, "googlelsc") || ContainsI(h.label, "googlelsc"))
        return 2;
    if (h.kind == CheatModule) return 2;
    if (h.kind == CheatWarn) return 3;
    if (h.kind == CheatDeleted) return 4;
    if (h.kind == CheatExcluded) return 5;
    if (h.kind == CheatProcess) return 7;
    return 6;
}

static void SortHitsForDisplay(CheatHit* a, int n) {
    for (int i = 1; i < n; ++i) {
        CheatHit key = a[i];
        int rk = HitRank(key);
        int j = i - 1;
        while (j >= 0 && HitRank(a[j]) > rk) {
            a[j + 1] = a[j];
            --j;
        }
        a[j + 1] = key;
    }
}

static const char* kLogTabNames[4] = { "All", "Memory", "Ghosts", "Time" };
static const char* kLogTabIcons[4] = {
    ICON_FA_LAYER_GROUP,
    ICON_FA_MEMORY,
    ICON_FA_GHOST,
    ICON_FA_CLOCK
};

static void DrawLogTabs(ImDrawList* dl, ImFont* font, float x, float y, float w, float fade, const int counts[4]) {
    const float h = 26.f, gap = 8.f, padX = 12.f, iconSz = 13.f, iconGap = 7.f;
    float widths[4] = {};
    float total = 0.f;
    ImVec2 nsz[4], csz[4];
    char countStr[4][8];
    for (int i = 0; i < 4; ++i) {
        nsz[i] = font->CalcTextSizeA(13.f, FLT_MAX, 0, kLogTabNames[i]);
        if (counts[i] > 0) {
            snprintf(countStr[i], 8, "%d", counts[i]);
            csz[i] = font->CalcTextSizeA(11.5f, FLT_MAX, 0, countStr[i]);
        } else {
            countStr[i][0] = 0;
            csz[i] = ImVec2(0, 0);
        }
        float iconW = g_IconFont ? iconSz + iconGap : 0.f;
        float cntW = countStr[i][0] ? (6.f + csz[i].x) : 0.f;
        widths[i] = padX + iconW + nsz[i].x + cntW + padX;
        total += widths[i];
    }
    total += gap * 3.f;
    float sx = x + (w - total) * 0.5f;
    float cy = y + h * 0.5f;
    for (int i = 0; i < 4; ++i) {
        ImVec2 mn(sx, y), mx(sx + widths[i], y + h);
        ImGui::PushID(800 + i);
        ImGui::SetCursorScreenPos(mn);
        if (ImGui::InvisibleButton("##tab", ImVec2(widths[i], h)))
            g_logTab = i;
        bool hv = ImGui::IsItemHovered();
        ImGui::PopID();
        Toward(g_tabHv[i], (hv || g_logTab == i) ? 1.f : 0.f, 14);
        float he = Ease(g_tabHv[i]);
        bool on = g_logTab == i;
        float rnd = h * 0.5f;
        float fillA = (on ? 0.12f : 0.028f) + 0.055f * he;
        dl->AddRectFilled(mn, mx, CA(255, 255, 255, fillA * fade), rnd);

        ImU32 tc = on ? CA(244, 244, 244, fade)
                      : CA(162 + (int)(48 * he), 162 + (int)(48 * he), 162 + (int)(48 * he), fade);
        ImU32 ic = tc;
        if (on && i == 1) ic = CA(186, 214, 255, fade);
        else if (on && i == 2) ic = CA(200, 200, 200, fade);
        else if (on && i == 3) ic = CA(230, 222, 200, fade);

        float px = sx + padX;
        if (g_IconFont) {
            DrawFa(dl, kLogTabIcons[i], ImVec2(px + iconSz * 0.5f, cy), iconSz, ic);
            px += iconSz + iconGap;
        }
        dl->AddText(font, 13.f, ImVec2(px, cy - nsz[i].y * 0.5f), tc, kLogTabNames[i]);
        px += nsz[i].x;
        if (countStr[i][0]) {
            dl->AddText(font, 11.5f, ImVec2(px + 6.f, cy - csz[i].y * 0.5f + 0.5f),
                        CA(150, 150, 150, fade), countStr[i]);
        }
        if (on)
            dl->AddRectFilled(ImVec2(sx + 11.f, y + h - 2.f), ImVec2(sx + widths[i] - 11.f, y + h),
                              CA(255, 255, 255, 0.55f * fade), 1.f);
        sx += widths[i] + gap;
    }
}

static void DrawDebugLog() {
    static float vis, scroll;
    Toward(vis, g_scanning ? 1.f : 0.f, 8);
    if (vis < 0.01f) return;
    float ease = Ease(vis), fade = ease;
    int a = (int)(fade * 255);

    CheatHit local[256];
    int count = 0;
    LONG busy = g_scanBusy;
    EnterCriticalSection(&g_hitLock);
    count = g_hitCount;
    if (count > 256) count = 256;
    if (count > 0) memcpy(local, g_hits, sizeof(CheatHit) * (size_t)count);
    LeaveCriticalSection(&g_hitLock);
    if (count > 1) SortHitsForDisplay(local, count);

    const int visRows = kCardRows;
    const float rowH = kCardRowH, svcH = kCardSvcH;
    float viewH = rowH * visRows;
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    float w = kCardW;
    float x = wp.x + (ws.x - w) * 0.5f, y = wp.y + kCardTop + (1 - ease) * 16;
    float h = CardH();
    ImVec2 vmin(x, y), vmax(x + w, y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    dl->AddRectFilled(vmin, vmax, IM_COL32(0, 0, 0, (int)(252 * fade)), kCardR);
    dl->AddRect(vmin, vmax, IM_COL32(255, 255, 255, (int)(38 * fade)), kCardR, 1.15f);
    dl->AddRect(ImVec2(vmin.x + 1, vmin.y + 1), ImVec2(vmax.x - 1, vmax.y - 1),
                IM_COL32(255, 255, 255, (int)(12 * fade)), kCardR - 1.f, 1.0f);
    dl->AddRectFilledMultiColor(
        ImVec2(vmin.x + 10, vmin.y + 1), ImVec2(vmax.x - 10, vmin.y + 22),
        CA(255, 255, 255, 0.06f * fade), CA(255, 255, 255, 0.06f * fade),
        CA(255, 255, 255, 0), CA(255, 255, 255, 0));

    DrawServiceStrip(dl, font, vmin.x + 14, vmin.y + 8, w - 28, fade);

    int tabCounts[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < count; ++i) {
        if (HitVisibleInTab(local[i], 0)) tabCounts[0]++;
        if (HitVisibleInTab(local[i], 1)) tabCounts[1]++;
        if (HitVisibleInTab(local[i], 2)) tabCounts[2]++;
        if (HitVisibleInTab(local[i], 3)) tabCounts[3]++;
    }
    DrawLogTabs(dl, font, vmin.x + 14, vmin.y + svcH, w - 28, fade, tabCounts);

    const float tabH = kCardTabH;
    const float listTop = svcH + tabH + 8.f;
    Hair(dl, vmin.x + 18, vmin.y + svcH + tabH + 1, vmax.x - 18, IM_COL32(255, 255, 255, (int)(22 * fade)));

    int shown[256];
    int nShow = 0;
    for (int i = 0; i < count && nShow < 256; ++i)
        if (HitVisibleInTab(local[i], g_logTab)) shown[nShow++] = i;

    static int prevTab = -1;
    if (prevTab != g_logTab) { scroll = 0; prevTab = g_logTab; }

    ImVec2 clip0(vmin.x + 10, vmin.y + listTop);
    ImVec2 clip1(vmax.x - 16, vmax.y - 10);
    bool hoverCard = ImGui::IsMouseHoveringRect(vmin, vmax);
    float contentH = (nShow > 0 ? nShow : 1) * rowH;
    float maxScroll = contentH > viewH ? contentH - viewH : 0;
    if (hoverCard) scroll -= ImGui::GetIO().MouseWheel * rowH * 2.2f;
    scroll = Clampf(scroll, 0, maxScroll);

    if (busy) {
        float t = (float)GetTickCount() * 0.001f;
        float trackX0 = vmin.x + 20, trackX1 = vmax.x - 20, trackY = vmax.y - 5;
        Hair(dl, trackX0, trackY, trackX1, IM_COL32(255, 255, 255, (int)(16 * fade)));
        float barW = 92.f, span = (trackX1 - trackX0) - barW;
        float bx = trackX0 + (sinf(t * 2.15f) * 0.5f + 0.5f) * span;
        dl->AddRectFilled(ImVec2(bx, trackY - 0.5f), ImVec2(bx + barW, trackY + 1.6f),
                          IM_COL32(255, 255, 255, (int)(110 * fade)), 1.f);
    }

    if (count <= 0) {
        char empty[MAX_PATH + 32];
        if (busy) {
            char cur[MAX_PATH] = {};
            EnterCriticalSection(&g_hitLock);
            lstrcpynA(cur, g_scanProgress, MAX_PATH);
            LeaveCriticalSection(&g_hitLock);
            snprintf(empty, sizeof(empty), "Varrendo  %s", cur[0] ? cur : "C:\\");
        } else {
            snprintf(empty, sizeof(empty), "Nenhum path conhecido encontrado");
        }
        ImVec2 esz = font->CalcTextSizeA(13.f, FLT_MAX, 0, empty);
        dl->AddText(font, 13.f,
                    ImVec2(vmin.x + (w - esz.x) * 0.5f, vmin.y + listTop + 10),
                    IM_COL32(150, 150, 150, a), empty);
        return;
    }

    if (nShow <= 0) {
        const char* empty = "Nenhum resultado nesta aba";
        ImVec2 esz = font->CalcTextSizeA(13.f, FLT_MAX, 0, empty);
        dl->AddText(font, 13.f,
                    ImVec2(vmin.x + (w - esz.x) * 0.5f, vmin.y + listTop + 10),
                    IM_COL32(150, 150, 150, a), empty);
        return;
    }

    dl->PushClipRect(clip0, clip1, true);

    int bootI = -1, lastChild = -1;
    for (int r = 0; r < nShow; ++r) {
        const char* lab = local[shown[r]].label;
        if (strstr(lab, "Boot Time PC")) bootI = r;
        if (bootI >= 0 && IsBootChild(lab)) lastChild = r;
    }
    const float spineX = vmin.x + 22;
    if (bootI >= 0 && lastChild > bootI) {
        float y0 = vmin.y + listTop + 2 + bootI * rowH - scroll + rowH * 0.68f;
        float y1 = vmin.y + listTop + 2 + lastChild * rowH - scroll + rowH * 0.50f;
        if (y1 > y0)
            VBar(dl, spineX, y0, y1, 1.6f, IM_COL32(255, 255, 255, (int)(48 * fade)));
    }

    for (int r = 0; r < nShow; ++r) {
        int i = shown[r];
        float ry = vmin.y + listTop + 2 + r * rowH - scroll;
        if (ry + rowH < clip0.y || ry > clip1.y) continue;
        bool child = IsBootChild(local[i].label);
        float indent = child ? 24.f : 0.f;
        ImVec2 row0(vmin.x + 12, ry + 1);
        ImVec2 row1(vmax.x - 14, ry + rowH - 1);
        Toward(g_rowHv[i], ImGui::IsMouseHoveringRect(row0, row1) ? 1.f : 0.f, 14);
        float re = Ease(g_rowHv[i]);
        if (re > 0.01f)
            dl->AddRectFilled(row0, row1, IM_COL32(255, 255, 255, (int)(16 * re * fade)), 7.f);

        if (child) {
            float midY = ry + rowH * 0.50f;
            dl->AddRectFilled(ImVec2(spineX, midY), ImVec2(vmin.x + 16 + indent, midY + 1.6f),
                              IM_COL32(255, 255, 255, (int)(48 * fade)));
        }

        ImU32 ic = WithA(KindColor(local[i].kind), fade);
        const char* icon = KindIcon(local[i].kind);
        float iconCx = vmin.x + 22 + indent;
        float iconCy = ry + rowH * 0.5f;
        if (g_IconFont)
            DrawFa(dl, icon, ImVec2(iconCx, iconCy), kIconSize, ic);

        ImVec2 tsz = font->CalcTextSizeA(13.5f, FLT_MAX, 0, local[i].label);
        dl->AddText(font, 13.5f, ImVec2(vmin.x + 36 + indent, ry + (rowH - tsz.y) * 0.5f),
                    IM_COL32(232, 232, 232, a), local[i].label);

        float folderSz = 22;
        ImVec2 fp(vmax.x - folderSz - 16, ry + (rowH - folderSz) * 0.5f);
        const char* right = local[i].extra[0] ? local[i].extra :
                            (local[i].kind == CheatModule ? local[i].path : nullptr);
        if (right && right[0]) {
            ImVec2 psz = font->CalcTextSizeA(12, FLT_MAX, 0, right);
            float px = fp.x - 12 - psz.x;
            float minX = vmin.x + 36 + indent + tsz.x + 14;
            if (px < minX) px = minX;
            dl->AddText(font, 12, ImVec2(px, ry + (rowH - psz.y) * 0.5f),
                        IM_COL32(148, 148, 148, a), right);
        }
        bool realPath = local[i].path[0] && local[i].path[1] == ':';
        if (realPath) {
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(fp);
            bool folderClick = ImGui::InvisibleButton("##folder", ImVec2(folderSz, folderSz));
            Toward(g_foldHv[i], ImGui::IsItemHovered() ? 1.f : 0.f, 14);
            float fe = Ease(g_foldHv[i]);
            ImGui::PopID();
            if (fe > 0.01f)
                dl->AddRectFilled(fp, ImVec2(fp.x + folderSz, fp.y + folderSz),
                                  IM_COL32(255, 255, 255, (int)(20 * fe * fade)), 6.f);
            if (g_IconFont) {
                DrawFa(dl, ICON_FA_FOLDER_OPEN,
                       ImVec2(fp.x + folderSz * 0.5f, fp.y + folderSz * 0.5f),
                       kIconSize, CG(0.56f + 0.44f * fe, fade));
            }
            if (folderClick) OpenHitFolder(local[i]);
        }
    }
    dl->PopClipRect();

    if (maxScroll > 1.f) {
        float trackX = vmax.x - 9, trackY = clip0.y, trackH = clip1.y - clip0.y;
        float thumbH = Clampf(trackH * (viewH / contentH), 20, trackH);
        float thumbY = trackY + (trackH - thumbH) * (scroll / maxScroll);
        dl->AddRectFilled(ImVec2(trackX, trackY), ImVec2(trackX + 3.5f, trackY + trackH),
                          IM_COL32(255, 255, 255, (int)(16 * fade)), 2);
        dl->AddRectFilled(ImVec2(trackX, thumbY), ImVec2(trackX + 3.5f, thumbY + thumbH),
                          IM_COL32(255, 255, 255, (int)(100 * fade)), 2);
    }
}

static bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate = { 60, 1 };
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl, fls[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2,
        D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &fl, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED)
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fls, 2,
            D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &fl, &g_pd3dDeviceContext);
    if (FAILED(res)) return false;
    ID3D11Texture2D* bb = nullptr;
    const GUID iid = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
    g_pSwapChain->GetBuffer(0, iid, (void**)&bb);
    if (!bb) return false;
    g_pd3dDevice->CreateRenderTargetView(bb, nullptr, &g_mainRenderTargetView);
    bb->Release();
    return true;
}

static void CleanupDeviceD3D() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        POINT pt = { (SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam) };
        ScreenToClient(hWnd, &pt);
        RECT rc; GetClientRect(hWnd, &rc);
        if (pt.x < 0 || pt.y < 0 || pt.x >= rc.right || pt.y >= rc.bottom) return HTTRANSPARENT;
        float r = 14, dx0 = pt.x - r, dy0 = pt.y - r, dx1 = pt.x - (rc.right - r), dy1 = pt.y - (rc.bottom - r);
        if (pt.x < r && pt.y < r && dx0 * dx0 + dy0 * dy0 > r * r) return HTTRANSPARENT;
        if (pt.x > rc.right - r && pt.y < r && dx1 * dx1 + dy0 * dy0 > r * r) return HTTRANSPARENT;
        if (pt.x < r && pt.y > rc.bottom - r && dx0 * dx0 + dy1 * dy1 > r * r) return HTTRANSPARENT;
        if (pt.x > rc.right - r && pt.y > rc.bottom - r && dx1 * dx1 + dy1 * dy1 > r * r) return HTTRANSPARENT;
        return HTCLIENT;
    }
    if (msg == WM_SIZE) {
        if (wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED) {
            g_resizeW = (int)LOWORD(lParam);
            g_resizeH = (int)HIWORD(lParam);
            SetForegroundWindow(hWnd);
            SetFocus(hWnd);
        } else if (wParam != SIZE_MINIMIZED) {
            g_resizeW = (int)LOWORD(lParam);
            g_resizeH = (int)HIWORD(lParam);
        }
    }
    if (msg == WM_ACTIVATE) {
        if (LOWORD(wParam) != WA_INACTIVE) {
            if (IsIconic(hWnd)) ShowWindow(hWnd, SW_RESTORE);
            SetForegroundWindow(hWnd);
            SetFocus(hWnd);
        }
    }
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    if (msg == WM_SYSCOMMAND) {
        UINT cmd = wParam & 0xFFF0;
        if (cmd == SC_KEYMENU || cmd == SC_MAXIMIZE) return 0;
        if (cmd == SC_RESTORE && !IsIconic(hWnd)) return 0;
    }
    if (msg == WM_NCLBUTTONDBLCLK) return 0;
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0, 0, hInstance, nullptr, nullptr, nullptr, nullptr, L"ImGuiShellClass", nullptr };
    RegisterClassExW(&wc);
    g_shellPos = ImVec2((sw - g_shellSize.x) * 0.5f, (sh - g_shellSize.y) * 0.5f);
    g_hWnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_APPWINDOW, wc.lpszClassName, L"Kernel11 Scanner",
        WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX, (int)g_shellPos.x, (int)g_shellPos.y, (int)g_shellSize.x, (int)g_shellSize.y,
        nullptr, nullptr, hInstance, nullptr);
    SetLayeredWindowAttributes(g_hWnd, 0, 255, LWA_ALPHA);
    MARGINS m = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(g_hWnd, &m);
    if (!CreateDeviceD3D(g_hWnd)) { CleanupDeviceD3D(); UnregisterClassW(wc.lpszClassName, hInstance); return 1; }
    ShowWindow(g_hWnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hWnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = kWndR; st.WindowBorderSize = 0; st.WindowPadding = ImVec2(16, 16); st.WindowMinSize = ImVec2(120, 80);
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 1);
    st.Colors[ImGuiCol_Border] = ImVec4(0, 0, 0, 0);
    st.Colors[ImGuiCol_Text] = ImVec4(0.95f, 0.95f, 0.95f, 1);

    ImFontConfig base; base.PixelSnapH = true; base.OversampleH = base.OversampleV = 1;
    if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 14, &base))
        if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\Arial.ttf", 14, &base))
            io.Fonts->AddFontDefault();
    g_IconFont = LoadFaFont(io, kIconSize);
    const char* titlePaths[] = {
        "\\..\\inc\\fontes\\streetsoul.ttf", "\\inc\\fontes\\streetsoul.ttf",
        "inc/fontes/streetsoul.ttf", "../inc/fontes/streetsoul.ttf",
        "E:/code/cpp/Etc/Scanner/inc/fontes/streetsoul.ttf", nullptr
    };
    g_TitleFont = LoadFileFont(io, kTitleSize, titlePaths, nullptr);
    static const ImWchar verseRange[] = { 0x0020, 0x00FF, 0x2013, 0x2014, 0x201C, 0x201D, 0 };
    const char* versePaths[] = {
        "\\..\\inc\\fontes\\blacksword.otf", "\\inc\\fontes\\blacksword.otf",
        "inc/fontes/blacksword.otf", "../inc/fontes/blacksword.otf",
        "E:/code/cpp/Etc/Scanner/inc/fontes/blacksword.otf",
        "\\..\\inc\\fontes\\blacksword.ttf", "inc/fontes/blacksword.ttf",
        "E:/code/cpp/Etc/Scanner/inc/fontes/blacksword.ttf", nullptr
    };
    g_VerseFont = LoadFileFont(io, kVerseSize, versePaths, verseRange);
    if (g_VerseFont) {
        ImFontConfig merge;
        merge.MergeMode = true;
        merge.PixelSnapH = true;
        merge.OversampleH = merge.OversampleV = 1;
        if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", kVerseSize, &merge, verseRange))
            io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\Arial.ttf", kVerseSize, &merge, verseRange);
    }

    ImGui_ImplWin32_Init(g_hWnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    InitializeCriticalSection(&g_hitLock);

    MSG msg = {};
    while (g_running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g_running = false;
        }
        if (!g_running) break;
        if (GetAsyncKeyState(VK_ESCAPE) & 1) g_running = false;

        if (g_resizeW > 0 && g_resizeH > 0) {
            ResizeSwapchain(g_resizeW, g_resizeH);
            g_resizeW = g_resizeH = 0;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
        ImGui::Begin("##shell", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && ImGui::IsMouseClicked(0)) {
            ReleaseCapture();
            SendMessageW(g_hWnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        DrawShellChrome();
        if (ShellCaptionButtons()) g_running = false;
        DrawShellTitle();
        DrawIdleVerse();
        DrawDebugLog();
        if (ShellStartScanButton())
            StartOrStopScan();
        ImGui::End();

        ImGui::Render();
        const float clear[4] = { 0, 0, 0, 0 };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_pSwapChain->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DeleteCriticalSection(&g_hitLock);
    DestroyWindow(g_hWnd);
    UnregisterClassW(wc.lpszClassName, hInstance);
    return 0;
}
