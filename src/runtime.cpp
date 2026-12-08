#include "runtime.h"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <share.h>
#include <utility>

namespace rt {

HMODULE           g_SelfModule           = nullptr;
std::uint8_t*     g_GameBase             = nullptr;
CRITICAL_SECTION  g_Lock;
bool              g_LockReady            = false;
std::atomic<bool> g_Initialized{false};

bool              g_ActiveLoadoutSync    = false;
bool              g_ActiveWeaponIdentity = false;

std::wstring      g_ModDir;
std::wstring      g_MainIniPath;
std::wstring      g_LuaBridgePath;
std::wstring      g_LuaManifestPath;
std::wstring      g_CachePath;
std::wstring      g_LogPath;
FILE*             g_LogFile              = nullptr;
char              g_StatusBuf[256]       = "not initialized";

cfg::ConfigStore  g_Store;
cfg::PwdtIndex    g_PwdtIndex;

hook::TrampolinePool g_Pool;

FnGetLocMgr                g_FnGetLocMgr           = nullptr;
FnFindLocString            g_FnFindLocString       = nullptr;
FnGetPlaneSkinRows         g_FnGetPlaneSkinRows    = nullptr;
FnWeaponStrToId            g_FnWeaponStrToId       = nullptr;
FnGetPlaneSpWeaponID       g_FnGetPlaneSpWeaponID  = nullptr;
FnGetMissionOverride       g_FnGetMissionOverride  = nullptr;
FnFStringCopyAssign        g_FnFStringCopy         = nullptr;
FnGetWeaponNameStr         g_FnGetWeaponNameString = nullptr;
FnStaticClass              g_FnPlayerPlaneClass    = nullptr;
FnStaticClass              g_FnWeaponBaseClass     = nullptr;
FnMemoryFree               g_FnMemoryFree          = nullptr;
FnGetObjectName            g_FnGetObjectName       = nullptr;
UGameDataManager**         g_GameDataManagerPtr    = nullptr;
FPartsWeaponCategoryEntry* g_PartsTable            = nullptr;

namespace {

bool EndsWithLower(const std::string& s, const char* suffix) {
    const std::size_t slen = std::strlen(suffix);
    if (s.size() < slen) {
        return false;
    }
    for (std::size_t i = 0; i < slen; ++i) {
        const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(s[s.size() - slen + i])));
        if (ca != suffix[i]) {
            return false;
        }
    }
    return true;
}

void LoadIniConfigsFromDirLocked(
    const std::wstring& dir,
    const std::string& labelPrefix,
    bool fromPerSkin,
    int& totalFiles,
    int& totalRules)
{
    const auto files = EnumerateFilesWithExt(dir, ".ini", false);
    for (const std::wstring& fname : files) {
        const std::wstring full = dir + L"\\" + fname;
        std::ifstream f(full.c_str());
        if (!f.is_open()) {
            continue;
        }
        const std::string utfName = WidePathToUtf8(fname);
        const int added = g_Store.ParseRuleIniStream(f, labelPrefix + utfName, utfName, fromPerSkin);
        if (added > 0) {
            ++totalFiles;
            totalRules += added;
            LogLine(true, "  [cfg:ini] %s%s (%d rule(s))", labelPrefix.c_str(), utfName.c_str(), added);
        }
    }
}

} // namespace

void ResolveModulePaths() {
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD len = ::GetModuleFileNameW(
        g_SelfModule, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    const std::wstring full(buf, len);
    const std::size_t slash = full.find_last_of(L"\\/");
    g_ModDir          = (slash != std::wstring::npos) ? full.substr(0, slash) : L".";
    g_MainIniPath     = g_ModDir + L"\\TrueOrdnance.ini";
    g_LuaBridgePath   = g_ModDir + L"\\TrueOrdnance_lua_bridge.ini";
    g_LuaManifestPath = g_ModDir + L"\\Scripts\\TrueOrdnance_lua_manifest.txt";
    g_CachePath       = g_ModDir + L"\\TrueOrdnance_cache.ini";
    g_LogPath         = g_ModDir + L"\\TrueOrdnance.log";
}

void EnsureLockAndPaths() {
    if (!g_LockReady) {
        ::InitializeCriticalSection(&g_Lock);
        g_LockReady = true;
    }
    if (g_ModDir.empty()) {
        ResolveModulePaths();
    }
}

void OpenLogLocked() {
    if (!g_LogFile) {
        g_LogFile = ::_wfsopen(g_LogPath.c_str(), L"w", _SH_DENYWR);
    }
}

void CloseLogLocked() {
    if (g_LogFile) {
        std::fclose(g_LogFile);
        g_LogFile = nullptr;
    }
}

void SetStatus(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(g_StatusBuf, sizeof(g_StatusBuf), fmt, ap);
    va_end(ap);
}

void LogLine(bool verboseOnly, const char* fmt, ...) {
    if (verboseOnly && !g_Store.SettingsData.VerboseLog) {
        return;
    }
    if (!g_LogFile) {
        return;
    }
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    std::fprintf(g_LogFile, "[%02u:%02u:%02u.%03u] ",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_LogFile, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_LogFile);
    std::fflush(g_LogFile);
}

bool VerifyAce7ImageIdentity(std::uint8_t* base) {
    if (!base) {
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        LogLine(false, "ERROR: Invalid DOS header signature.");
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        LogLine(false, "ERROR: Not a 64-bit PE image.");
        return false;
    }

    const u32 ts  = nt->FileHeader.TimeDateStamp;
    const u32 soi = nt->OptionalHeader.SizeOfImage;
    if (ts != kExpectedTimeDateStamp || soi != kExpectedSizeOfImage) {
        LogLine(false, "ERROR: Unsupported Ace7Game.exe build (TimeDateStamp=0x%08X SizeOfImage=0x%08X; expected 0x%08X / 0x%08X).",
            ts, soi, kExpectedTimeDateStamp, kExpectedSizeOfImage);
        return false;
    }

    const IMAGE_DATA_DIRECTORY& dbgDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (dbgDir.VirtualAddress == 0 || dbgDir.Size < sizeof(IMAGE_DEBUG_DIRECTORY)) {
        LogLine(false, "ERROR: Missing PE debug directory.");
        return false;
    }

    bool guidMatched = false;
    const auto* entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + dbgDir.VirtualAddress);
    const std::size_t count = dbgDir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (std::size_t i = 0; i < count; ++i) {
        if (entries[i].Type == IMAGE_DEBUG_TYPE_CODEVIEW
            && entries[i].AddressOfRawData != 0
            && entries[i].AddressOfRawData <= soi - 24) {
            const std::uint8_t* cv = base + entries[i].AddressOfRawData;
            u32 age = 0;
            std::memcpy(&age, cv + 20, sizeof(age));
            if (std::memcmp(cv, "RSDS", 4) == 0
                && std::memcmp(cv + 4, kExpectedPdbGuid, sizeof(kExpectedPdbGuid)) == 0
                && age == kExpectedPdbAge) {
                guidMatched = true;
                break;
            }
        }
    }
    if (!guidMatched) {
        LogLine(false, "ERROR: PDB GUID/age mismatch; expected BFEE1AE9FC774087834E9CCE6D7D07CA-1.");
        return false;
    }
    LogLine(false, "Verified Ace7Game.exe @ %p (TimeDateStamp=0x%08X, GUID matched).", base, ts);
    return true;
}

bool CheckLegacyDllConflictLocked() {
    const bool hasAutoSpw   = (::GetModuleHandleW(L"AutoSpw.dll") != nullptr);
    const bool hasCustomSpw = (::GetModuleHandleW(L"CustomSPW.dll") != nullptr);
    if (!hasAutoSpw && !hasCustomSpw) {
        return true;
    }
    LogLine(false,
        "ERROR: Conflicting standalone mod DLL already loaded (%s%s%s). "
        "TrueOrdnance replaces both AutoSpw and CustomSPW — disable or remove the standalone mod folder(s) from ue4ss\\Mods\\ and restart.",
        hasAutoSpw ? "AutoSpw.dll" : "",
        (hasAutoSpw && hasCustomSpw) ? ", " : "",
        hasCustomSpw ? "CustomSPW.dll" : "");
    return false;
}

void BindNativeHelpers(std::uint8_t* base) {
    g_FnGetLocMgr           = reinterpret_cast<FnGetLocMgr>(base + rva::GetLocalizedTextManager);
    g_FnFindLocString       = reinterpret_cast<FnFindLocString>(base + rva::LocalizedTextManager_FindString);
    g_FnGetPlaneSkinRows    = reinterpret_cast<FnGetPlaneSkinRows>(base + rva::GetPlaneSkinRows);
    g_FnWeaponStrToId       = reinterpret_cast<FnWeaponStrToId>(base + rva::WeaponStringIDToWeaponID);
    g_FnGetPlaneSpWeaponID  = reinterpret_cast<FnGetPlaneSpWeaponID>(base + rva::GetPlaneSpWeaponID);
    g_FnGetMissionOverride  = reinterpret_cast<FnGetMissionOverride>(base + rva::GetMissionOverride);
    g_FnFStringCopy         = reinterpret_cast<FnFStringCopyAssign>(base + rva::FString_CopyAssign);
    g_FnGetWeaponNameString = reinterpret_cast<FnGetWeaponNameStr>(base + rva::UWeaponActivator_GetWeaponNameString);
    g_FnPlayerPlaneClass    = reinterpret_cast<FnStaticClass>(base + rva::APlayerPlane_StaticClass);
    g_FnWeaponBaseClass     = reinterpret_cast<FnStaticClass>(base + rva::AWeaponBase_StaticClass);
    g_FnMemoryFree          = reinterpret_cast<FnMemoryFree>(base + rva::FMemory_Free);
    g_FnGetObjectName       = reinterpret_cast<FnGetObjectName>(base + rva::UKismetSystemLibrary_GetObjectName);
    g_GameDataManagerPtr    = reinterpret_cast<UGameDataManager**>(base + rva::g_GameDataManager);
    g_PartsTable            = reinterpret_cast<FPartsWeaponCategoryEntry*>(base + rva::g_PartsWeaponCategoryTable);
}

u32 ReturnAddressToRva(void* retAddr) {
    if (!g_GameBase || !retAddr) {
        return 0;
    }
    const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(retAddr);
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(g_GameBase);
    if (addr < base || addr >= base + kExpectedSizeOfImage) {
        return 0;
    }
    return static_cast<u32>(addr - base);
}

std::string WidePathToUtf8(const std::wstring& ws) {
    if (ws.empty()) {
        return {};
    }
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring ReadFStringWide(const FString& fs) {
    if (!fs.Data || fs.ArrayNum <= 0) {
        return {};
    }
    const std::size_t len = ::wcsnlen(fs.Data, static_cast<std::size_t>(fs.ArrayNum));
    return std::wstring(fs.Data, len);
}

std::string ReadObjectNameLower(const UObjectHeader* obj) {
    if (!obj || !g_FnGetObjectName || !g_FnMemoryFree) {
        return {};
    }
    FString fs{};
    g_FnGetObjectName(&fs, obj);
    std::string out;
    if (fs.Data && fs.ArrayNum > 0) {
        out = cfg::WideToLowerAscii(fs.Data, fs.ArrayNum);
    }
    if (fs.Data) {
        g_FnMemoryFree(fs.Data);
    }
    return out;
}

std::vector<std::wstring> EnumerateFilesWithExt(const std::wstring& dir, const char* extLower, bool skipIndexLua) {
    std::vector<std::pair<std::string, std::wstring>> items;
    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = dir + L"\\*";
    HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return {};
    }
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        const std::wstring wname(fd.cFileName);
        const std::string uname = WidePathToUtf8(wname);
        const std::string lower = cfg::ToLowerAscii(uname);
        if (!EndsWithLower(lower, extLower)) {
            continue;
        }
        if (skipIndexLua && lower == "_index.lua") {
            continue;
        }
        items.emplace_back(lower, wname);
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);

    std::sort(items.begin(), items.end(),
        [](const std::pair<std::string, std::wstring>& a, const std::pair<std::string, std::wstring>& b) {
            return cfg::CaseInsensitiveLess(a.first, b.first);
        });

    std::vector<std::wstring> result;
    result.reserve(items.size());
    for (const auto& it : items) {
        result.push_back(it.second);
    }
    return result;
}

void LoadAllConfigsLocked() {
    g_Store.ResetConfig();

    // 1. Legacy Lua bridge first (settings.lua, aliases_manual.lua, Scripts/configs/*.lua)
    //    so TrueOrdnance.ini wins cleanly on any explicit setting or alias conflict.
    int luaRules = 0;
    {
        std::ifstream bf(g_LuaBridgePath.c_str());
        if (bf.is_open()) {
            luaRules = g_Store.ParseRuleIniStream(bf, "lua_bridge", "lua_bridge", false);
        }
    }

    // 2. Primary TrueOrdnance.ini ([Modules], [General], [Aliases], [DonorParts], [HudOnly], [FullIdentity]).
    bool mainIniLoaded = false;
    int invalidDonors = 0;
    {
        std::ifstream f(g_MainIniPath.c_str());
        if (f.is_open()) {
            g_Store.ParseMainIniStream(f, &invalidDonors);
            mainIniLoaded = true;
        }
    }

    if (mainIniLoaded) {
        LogLine(true, "Loaded TrueOrdnance.ini.");
    } else {
        LogLine(false, "TrueOrdnance.ini not found; using defaults (both modules ON).");
    }
    if (luaRules > 0) {
        LogLine(true, "  [cfg:lua] TrueOrdnance_lua_bridge.ini (%d rule(s))", luaRules);
    }

    // 3. Native drop-in *.ini configs in both `configs/` and `Scripts/configs/` (plus `per_skin/`).
    int iniFiles = 0;
    int iniRules = 0;
    LoadIniConfigsFromDirLocked(g_ModDir + L"\\configs",                   "configs/",                   false, iniFiles, iniRules);
    LoadIniConfigsFromDirLocked(g_ModDir + L"\\configs\\per_skin",         "configs/per_skin/",          true,  iniFiles, iniRules);
    LoadIniConfigsFromDirLocked(g_ModDir + L"\\Scripts\\configs",          "Scripts/configs/",           false, iniFiles, iniRules);
    LoadIniConfigsFromDirLocked(g_ModDir + L"\\Scripts\\configs\\per_skin","Scripts/configs/per_skin/",  true,  iniFiles, iniRules);

    g_Store.SortRules();

    const cfg::Settings& s = g_Store.SettingsData;
    LogLine(false,
        "Modules: LoadoutSync=%d CustomWeaponIdentity=%d | Verbose=%d",
        s.EnableLoadoutSync ? 1 : 0,
        s.EnableCustomWeaponIdentity ? 1 : 0,
        s.VerboseLog ? 1 : 0);
    LogLine(false,
        "LoadoutSync cfg: AlwaysAutoSync=%d DetectBaseSwaps=%d SyncMsl=%d SyncGun=%d SyncMslAmmo=%d SyncViewer=%d ScanOnly=%d DiskCache=%d BypassDlc=%d AutoRefresh=%d | rules=%zu (lua=%d ini=%d from %d file(s)) aliases=%zu",
        s.AlwaysAutoSync ? 1 : 0,
        s.DetectBaseSkinSwaps ? 1 : 0,
        s.SyncMainWeaponLabel ? 1 : 0,
        s.SyncGunWeaponLabel ? 1 : 0,
        s.SyncMainWeaponAmmoPreview ? 1 : 0,
        s.SyncViewerLabels ? 1 : 0,
        s.ScanOnly ? 1 : 0,
        s.UseDiskCache ? 1 : 0,
        s.BypassSaveDlcValidation ? 1 : 0,
        s.AutoRefreshHangarUI ? 1 : 0,
        g_Store.Rules.size(), luaRules, iniRules, iniFiles,
        g_Store.ManualAliases.size());
    LogLine(false,
        "WeaponIdentity cfg: seedDur=%d fixOob=%d restoreSpecial=%d syncToasts=%d syncVanillaHud=%d | donorOverrides=%zu hudOnly=%zu fullId=%zu invalidDonors=%d",
        s.SeedHangarPartsFromDurability ? 1 : 0,
        s.FixHangarPartsOob ? 1 : 0,
        s.RestoreSpecialDonorCdoAfterInit ? 1 : 0,
        s.SyncHudWeaponToasts ? 1 : 0,
        s.SyncVanillaHudNames,
        g_Store.DonorPartsOverrides.size(),
        g_Store.HudOnlyWeapons.size(),
        g_Store.ForceFullIdentityWeapons.size(),
        invalidDonors);
}

void LoadDiskCacheLocked() {
    if (!g_Store.SettingsData.UseDiskCache) {
        return;
    }
    std::ifstream f(g_CachePath.c_str());
    if (!f.is_open()) {
        return;
    }
    const int n = g_Store.LoadCacheStream(f);
    LogLine(false, "Loaded TrueOrdnance_cache.ini (%d entries: base=%zu discovered=%zu aux=%zu).",
        n, g_Store.BaseSlots.size(), g_Store.Discovered.size(), g_Store.DiscoveredAux.size());
}

void SaveDiskCacheLocked() {
    if (!g_Store.SettingsData.UseDiskCache) {
        return;
    }
    std::ofstream f(g_CachePath.c_str(), std::ios::trunc);
    if (!f.is_open()) {
        LogLine(true, "WARN: Could not write TrueOrdnance_cache.ini.");
        return;
    }
    g_Store.SaveCacheStream(f);
}

void EnsurePwdtIndexLocked(bool forceRebuild) {
    if (!g_GameDataManagerPtr || !*g_GameDataManagerPtr) {
        return;
    }
    const UGameDataManager* mgr = *g_GameDataManagerPtr;
    const FPlayerWeaponMap& map = mgr->PlayerWeaponMap;
    if (!map.Data || map.ArrayNum <= 0) {
        if (forceRebuild) {
            g_PwdtIndex.Clear();
        }
        return;
    }
    const std::size_t sig = reinterpret_cast<std::size_t>(map.Data)
        ^ (static_cast<std::size_t>(map.ArrayNum) * 2654435761u);
    if (!forceRebuild && g_PwdtIndex.SourceHash == sig && !g_PwdtIndex.StringToId.empty()) {
        return;
    }

    g_PwdtIndex.Clear();
    for (i32 i = 0; i < map.ArrayNum; ++i) {
        if (!map.AllocationFlags.IsAllocated(i)) {
            continue;
        }
        const FPlayerWeaponDataTable* row = map.Data[i].Value;
        if (!row || !row->WeaponStringID.Data || row->WeaponStringID.ArrayNum <= 0) {
            continue;
        }
        const std::string s = cfg::WideToLowerAscii(row->WeaponStringID.Data, row->WeaponStringID.ArrayNum);
        g_PwdtIndex.Add(row->WeaponID, s);
    }
    g_PwdtIndex.SourceHash = sig;
    LogLine(true, "Indexed live PlayerWeaponDataTable (%zu WeaponStringID entries).", g_PwdtIndex.StringToId.size());
}

std::string LookupWeaponStringIdLowerLocked(i32 weaponId) {
    EnsurePwdtIndexLocked(false);
    auto it = g_PwdtIndex.IdToString.find(weaponId);
    if (it != g_PwdtIndex.IdToString.end()) {
        return it->second;
    }
    return {};
}

std::string LookupPlaneStringIdLowerLocked(i32 planeId) {
    if (planeId < 0 || !g_GameDataManagerPtr || !*g_GameDataManagerPtr) {
        return {};
    }
    const FPlayerPlaneMap& map = (*g_GameDataManagerPtr)->PlayerPlaneMap;
    if (!map.Data || map.ArrayNum <= 0) {
        return {};
    }
    for (i32 i = 0; i < map.ArrayNum; ++i) {
        if (!map.AllocationFlags.IsAllocated(i) || map.Data[i].Key != planeId) {
            continue;
        }
        const FPlayerPlaneDataTable* row = map.Data[i].Value;
        if (row && row->PlaneStringID.Data && row->PlaneStringID.ArrayNum > 0) {
            return cfg::WideToLowerAscii(row->PlaneStringID.Data, row->PlaneStringID.ArrayNum);
        }
        break;
    }
    return {};
}

} // namespace rt
