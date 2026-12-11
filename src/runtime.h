#pragma once

// Shared runtime infrastructure for TrueOrdnance: module paths, loaded-image bounds,
// legacy standalone DLL conflict detection, shared-read logger, single lock, native helper
// pointers, config/cache I/O, and live PlayerWeaponDataTable index.

#include "ac7_offsets.h"
#include "config.h"
#include "trampoline.h"

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

namespace rt {

using namespace ac7;

using FnGetLocMgr           = void* (*)(void);
using FnFindLocString       = const FString* (*)(void* locMgr, i32 tableIndex, const FString* key, bool* outFound);
using FnGetPlaneSkinRows    = TArray<const FSkinDataTable*>* (*)(TArray<const FSkinDataTable*>* outArr, i32 planeId);
using FnWeaponStrToId       = i32 (*)(const FString* weaponStr);
using FnGetPlaneSpWeaponID  = i32 (*)(i32 planeId, i32 spWeaponSlot);
using FnGetMissionOverride  = const FMissionOverrideSlice* (*)(i32 index);
using FnFStringCopyAssign   = FString* (*)(FString* dst, const FString* src);
using FnGetWeaponNameStr    = FString* (*)(UWeaponActivator* self, FString* outStr, u8 weaponNumber);
using FnStaticClass         = UStructBase* (*)(void);
using FnMemoryFree          = void (*)(void* ptr);
using FnGetObjectName       = FString* (*)(FString* outStr, const UObjectHeader* obj);

extern HMODULE           g_SelfModule;
extern std::uint8_t*     g_GameBase;
extern CRITICAL_SECTION  g_Lock;
extern bool              g_LockReady;
extern std::atomic<bool> g_Initialized;

// Startup-captured [Modules] flags (immutable until restart).
extern bool              g_ActiveLoadoutSync;
extern bool              g_ActiveWeaponIdentity;
extern bool              g_ActiveUnlimitedMaxLoadedCount;
extern bool              g_ActiveFixDropTankGunSound;

extern std::wstring      g_ModDir;
extern std::wstring      g_MainIniPath;
extern std::wstring      g_LuaBridgePath;
extern std::wstring      g_LuaManifestPath;
extern std::wstring      g_CachePath;
extern std::wstring      g_LogPath;
extern FILE*             g_LogFile;
extern char              g_StatusBuf[256];

extern cfg::ConfigStore  g_Store;
extern cfg::PwdtIndex    g_PwdtIndex;

extern hook::TrampolinePool g_Pool;

// Shared native helpers initialized once after the host image is accepted.
extern FnGetLocMgr                g_FnGetLocMgr;
extern FnFindLocString            g_FnFindLocString;
extern FnGetPlaneSkinRows         g_FnGetPlaneSkinRows;
extern FnWeaponStrToId            g_FnWeaponStrToId;
extern FnGetPlaneSpWeaponID       g_FnGetPlaneSpWeaponID;
extern FnGetMissionOverride       g_FnGetMissionOverride;
extern FnFStringCopyAssign        g_FnFStringCopy;
extern FnGetWeaponNameStr         g_FnGetWeaponNameString;
extern FnStaticClass              g_FnPlayerPlaneClass;
extern FnStaticClass              g_FnWeaponBaseClass;
extern FnMemoryFree               g_FnMemoryFree;
extern FnGetObjectName            g_FnGetObjectName;
extern UGameDataManager**         g_GameDataManagerPtr;
extern FPartsWeaponCategoryEntry* g_PartsTable;

void EnsureLockAndPaths();
void ResolveModulePaths();
void OpenLogLocked();
void CloseLogLocked();
void SetStatus(const char* fmt, ...);
void LogLine(bool verboseOnly, const char* fmt, ...);

bool VerifyAce7ImageIdentity(std::uint8_t* base);
bool CheckLegacyDllConflictLocked();
void BindNativeHelpers(std::uint8_t* base);

u32 ReturnAddressToRva(void* retAddr);
std::string WidePathToUtf8(const std::wstring& ws);
std::wstring ReadFStringWide(const FString& fs);
std::string ReadObjectNameLower(const UObjectHeader* obj);
std::vector<std::wstring> EnumerateFilesWithExt(const std::wstring& dir, const char* extLower, bool skipIndexLua);

void LoadAllConfigsLocked();
void LoadDiskCacheLocked();
void SaveDiskCacheLocked();

void EnsurePwdtIndexLocked(bool forceRebuild = false);
std::string LookupWeaponStringIdLowerLocked(i32 weaponId);
std::string LookupPlaneStringIdLowerLocked(i32 planeId);

} // namespace rt
