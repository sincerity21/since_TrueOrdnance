// TrueOrdnance v1.2.1 by sincerity2103 — Unified Runtime Loadout Sync & Custom Weapon Identity for Ace Combat 7.
// Self-contained Win64 C++ hook DLL (KERNEL32.dll only, zero UE4SS / Lua C++ ABI coupling).

#include "drop_tank_audio.h"
#include "loadout_sync.h"
#include "runtime.h"
#include "weapon_identity.h"

namespace {

using namespace ac7;

hook::Detour g_HookLoadDataTables;
using FnLoadDataTables = void (*)(UGameDataManager* self);

void Detour_UGameDataManager_LoadDataTables(UGameDataManager* self) {
    g_HookLoadDataTables.Original<FnLoadDataTables>()(self);
    ::EnterCriticalSection(&rt::g_Lock);
    rt::EnsurePwdtIndexLocked(true);
    if (rt::g_ActiveLoadoutSync) {
        loadout_sync::OnDataTablesReloadedLocked();
    }
    if (rt::g_ActiveWeaponIdentity) {
        weapon_identity::OnDataTablesReloadedLocked();
    }
    ::LeaveCriticalSection(&rt::g_Lock);
}

} // namespace

extern "C" {

int __cdecl TrueOrdnance_ListLuaConfigs() {
    return loadout_sync::WriteLuaManifest();
}

bool __cdecl TrueOrdnance_Init() {
    if (rt::g_Initialized.load(std::memory_order_acquire)) {
        return true;
    }
    rt::EnsureLockAndPaths();

    ::EnterCriticalSection(&rt::g_Lock);
    if (rt::g_Initialized.load(std::memory_order_relaxed)) {
        ::LeaveCriticalSection(&rt::g_Lock);
        return true;
    }

    rt::OpenLogLocked();
    rt::LogLine(false, "=== TrueOrdnance v1.2.1 by sincerity2103 initializing ===");
    rt::LoadAllConfigsLocked();

    rt::g_ActiveLoadoutSync             = rt::g_Store.SettingsData.EnableLoadoutSync;
    rt::g_ActiveWeaponIdentity          = rt::g_Store.SettingsData.EnableCustomWeaponIdentity;
    rt::g_ActiveUnlimitedMaxLoadedCount = rt::g_Store.SettingsData.UnlimitedMaxLoadedCount;
    rt::g_ActiveFixDropTankGunSound     = rt::g_Store.SettingsData.FixDropTankGunSound;

    if (rt::g_ActiveLoadoutSync) {
        rt::LoadDiskCacheLocked();
    }

    rt::g_GameBase = reinterpret_cast<std::uint8_t*>(::GetModuleHandleW(nullptr));
    if (!rt::VerifyAce7ImageIdentity(rt::g_GameBase)) {
        rt::SetStatus("error: host executable is not a 64-bit PE (see TrueOrdnance.log)");
        rt::CloseLogLocked();
        ::LeaveCriticalSection(&rt::g_Lock);
        return false;
    }

    if (!rt::CheckLegacyDllConflictLocked()) {
        rt::SetStatus("error: conflicting AutoSpw.dll / CustomSPW.dll already loaded (see TrueOrdnance.log)");
        rt::CloseLogLocked();
        ::LeaveCriticalSection(&rt::g_Lock);
        return false;
    }

    rt::BindNativeHelpers(rt::g_GameBase);

    if (!rt::g_ActiveLoadoutSync && !rt::g_ActiveWeaponIdentity
        && !rt::g_ActiveUnlimitedMaxLoadedCount && !rt::g_ActiveFixDropTankGunSound) {
        rt::g_Initialized.store(true, std::memory_order_release);
        rt::SetStatus("ok: idle (0 hooks installed; all modules disabled)");
        rt::LogLine(false, "All [Modules] toggles are 0 — 0 hooks installed.");
        rt::LogLine(false, "=== TrueOrdnance v1.2.1 active (idle) ===");
        ::LeaveCriticalSection(&rt::g_Lock);
        return true;
    }

    if (!rt::g_Pool.Init(24)) {
        rt::LogLine(false, "ERROR: VirtualAlloc failed for trampoline pool (err=%lu).", ::GetLastError());
        rt::SetStatus("error: trampoline VirtualAlloc failed");
        rt::CloseLogLocked();
        ::LeaveCriticalSection(&rt::g_Lock);
        return false;
    }

    int installedCount = 0;
    bool ok = true;

    // Shared DataTable reload hook: LoadoutSync and/or WeaponIdentity (not Unlimited / DropTank alone).
    const bool needSharedLoadTables = rt::g_ActiveLoadoutSync || rt::g_ActiveWeaponIdentity;
    if (needSharedLoadTables) {
        if (!g_HookLoadDataTables.Install(
                rt::g_Pool,
                rt::g_GameBase + rva::UGameDataManager_LoadDataTables,
                reinterpret_cast<void*>(&Detour_UGameDataManager_LoadDataTables),
                kPrologue_UGameDataManager_LoadDataTables,
                sizeof(kPrologue_UGameDataManager_LoadDataTables))) {
            rt::LogLine(false, "ERROR: Shared hook UGameDataManager_LoadDataTables (0x%08X) install failed.",
                rva::UGameDataManager_LoadDataTables);
            ok = false;
        } else {
            ++installedCount;
            rt::LogLine(false, "Installed Shared (1 hook): UGameDataManager_LoadDataTables (0x%08X).",
                rva::UGameDataManager_LoadDataTables);
        }
    }

    if (ok && rt::g_ActiveLoadoutSync) {
        const int n = loadout_sync::InstallHooksLocked();
        if (n < 0) {
            ok = false;
        } else {
            installedCount += n;
        }
    } else if (!rt::g_ActiveLoadoutSync) {
        rt::LogLine(false, "Skipped LoadoutSync (EnableLoadoutSync = 0; 11 functions left untouched).");
    }

    if (ok && rt::g_ActiveWeaponIdentity) {
        const int n = weapon_identity::InstallHooksLocked();
        if (n < 0) {
            ok = false;
        } else {
            installedCount += n;
        }
    } else if (!rt::g_ActiveWeaponIdentity) {
        if (rt::g_ActiveUnlimitedMaxLoadedCount) {
            // Unlimited alone (or LoadoutSync + Unlimited): Install Init only — MaxLoadedCount lives in shared detour.
            const int n = weapon_identity::InstallActivatorInitHookLocked();
            if (n < 0) {
                ok = false;
            } else {
                installedCount += n;
            }
        } else {
            rt::LogLine(false, "Skipped WeaponIdentity (EnableCustomWeaponIdentity = 0; 3 functions left untouched).");
        }
    }

    if (ok && rt::g_ActiveFixDropTankGunSound) {
        const int n = drop_tank_audio::InstallHooksLocked();
        if (n < 0) {
            ok = false;
        } else {
            installedCount += n;
        }
    } else if (!rt::g_ActiveFixDropTankGunSound) {
        rt::LogLine(false, "Skipped FixDropTankGunSound (FixDropTankGunSound = 0; 1 function left untouched).");
    }

    if (!ok) {
        rt::LogLine(false, "Rolling back all installed hooks...");
        drop_tank_audio::ShutdownLocked();
        weapon_identity::ShutdownLocked();
        loadout_sync::ShutdownLocked();
        g_HookLoadDataTables.Remove();
        rt::g_Pool.Destroy();
        rt::SetStatus("error: prologue mismatch or hook install failed (see TrueOrdnance.log)");
        rt::CloseLogLocked();
        ::LeaveCriticalSection(&rt::g_Lock);
        return false;
    }

    rt::g_Pool.LockReadExec();
    rt::EnsurePwdtIndexLocked(false);

    if (rt::g_ActiveWeaponIdentity) {
        weapon_identity::TrySeedPartsTableLocked("Init");
        if (!weapon_identity::IsPartsSeededLocked()) {
            rt::LogLine(true, "Startup tables not yet populated; will seed automatically on LoadDataTables / HangarPartsCompat / first mission.");
        }
    }

    rt::g_Initialized.store(true, std::memory_order_release);
    rt::SetStatus("ok: active (%d hooks installed)", installedCount);
    rt::LogLine(false, "=== TrueOrdnance v1.2.1 active (%d hooks installed) ===", installedCount);
    ::LeaveCriticalSection(&rt::g_Lock);
    return true;
}

void __cdecl TrueOrdnance_Shutdown() {
    if (!rt::g_LockReady) {
        return;
    }
    ::EnterCriticalSection(&rt::g_Lock);
    if (rt::g_Initialized.load(std::memory_order_relaxed)) {
        drop_tank_audio::ShutdownLocked();
        weapon_identity::ShutdownLocked();
        loadout_sync::ShutdownLocked();
        g_HookLoadDataTables.Remove();
        rt::g_Pool.Destroy();
        rt::g_PwdtIndex.Clear();
        rt::g_ActiveLoadoutSync             = false;
        rt::g_ActiveWeaponIdentity          = false;
        rt::g_ActiveUnlimitedMaxLoadedCount = false;
        rt::g_ActiveFixDropTankGunSound     = false;
        rt::g_Initialized.store(false, std::memory_order_release);
        rt::SetStatus("shutdown");
        rt::LogLine(false, "=== TrueOrdnance v1.2.1 shut down cleanly ===");
    }
    rt::CloseLogLocked();
    ::LeaveCriticalSection(&rt::g_Lock);
}

bool __cdecl TrueOrdnance_Reload() {
    if (!rt::g_Initialized.load(std::memory_order_acquire) || !rt::g_LockReady) {
        return false;
    }
    ::EnterCriticalSection(&rt::g_Lock);
    rt::LogLine(false, "Reloading TrueOrdnance configs...");
    rt::LoadAllConfigsLocked();

    if (rt::g_Store.SettingsData.EnableLoadoutSync != rt::g_ActiveLoadoutSync
        || rt::g_Store.SettingsData.EnableCustomWeaponIdentity != rt::g_ActiveWeaponIdentity
        || rt::g_Store.SettingsData.UnlimitedMaxLoadedCount != rt::g_ActiveUnlimitedMaxLoadedCount
        || rt::g_Store.SettingsData.FixDropTankGunSound != rt::g_ActiveFixDropTankGunSound) {
        rt::LogLine(false,
            "NOTE: [Modules] toggles changed in TrueOrdnance.ini (active: LoadoutSync=%d CustomWeaponIdentity=%d UnlimitedMaxLoadedCount=%d FixDropTankGunSound=%d; file: %d / %d / %d / %d) — restart Ace Combat 7 to change installed hooks.",
            rt::g_ActiveLoadoutSync ? 1 : 0,
            rt::g_ActiveWeaponIdentity ? 1 : 0,
            rt::g_ActiveUnlimitedMaxLoadedCount ? 1 : 0,
            rt::g_ActiveFixDropTankGunSound ? 1 : 0,
            rt::g_Store.SettingsData.EnableLoadoutSync ? 1 : 0,
            rt::g_Store.SettingsData.EnableCustomWeaponIdentity ? 1 : 0,
            rt::g_Store.SettingsData.UnlimitedMaxLoadedCount ? 1 : 0,
            rt::g_Store.SettingsData.FixDropTankGunSound ? 1 : 0);
    }

    if (rt::g_ActiveLoadoutSync) {
        loadout_sync::OnConfigReloadedLocked();
    }
    if (rt::g_ActiveWeaponIdentity) {
        weapon_identity::OnConfigReloadedLocked();
    }
    rt::LogLine(false, "Reload complete.");
    ::LeaveCriticalSection(&rt::g_Lock);
    return true;
}

bool __cdecl TrueOrdnance_ClearCache() {
    if (!rt::g_LockReady) {
        return false;
    }
    ::EnterCriticalSection(&rt::g_Lock);
    loadout_sync::ClearCacheLocked();
    ::LeaveCriticalSection(&rt::g_Lock);
    return true;
}

const char* __cdecl TrueOrdnance_GetStatus() {
    return rt::g_StatusBuf;
}

// ABI-neutral Lua C entry points (ignore lua_State*, return 0 results — zero lua*.lib coupling).
int __cdecl luaopen_TrueOrdnance(void* /*luaState*/) {
    (void)TrueOrdnance_Init();
    return 0;
}

int __cdecl lua_TrueOrdnance_Reload(void* /*luaState*/) {
    (void)TrueOrdnance_Reload();
    return 0;
}

int __cdecl lua_TrueOrdnance_ClearCache(void* /*luaState*/) {
    (void)TrueOrdnance_ClearCache();
    return 0;
}

int __cdecl lua_TrueOrdnance_ListLuaConfigs(void* /*luaState*/) {
    (void)TrueOrdnance_ListLuaConfigs();
    return 0;
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        rt::g_SelfModule = hinstDLL;
        ::DisableThreadLibraryCalls(hinstDLL);
    } else if (fdwReason == DLL_PROCESS_DETACH && lpReserved == nullptr) {
        TrueOrdnance_Shutdown();
        if (rt::g_LockReady) {
            ::DeleteCriticalSection(&rt::g_Lock);
            rt::g_LockReady = false;
        }
    }
    return TRUE;
}
