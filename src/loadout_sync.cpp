#include "loadout_sync.h"
#include "runtime.h"

#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <share.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace loadout_sync {

namespace {

using namespace ac7;

struct ShadowRow {
    const FPlayerPlaneDataTable* SourceRow;
    u32                          Epoch;
    bool                         HasOverride;
    std::wstring                 SpwBuf[3];
    FPlayerPlaneDataTable        Row;
};

DWORD g_BypassTls = TLS_OUT_OF_INDEXES;

hook::Detour g_HookSetPlaneAndSWP;
hook::Detour g_HookSpawnLoadedPlane;
hook::Detour g_HookGetPlaneRow;
hook::Detour g_HookGetPlaneSpwId;
hook::Detour g_HookGetPlaneSpwStr;
hook::Detour g_HookFindLocString;
hook::Detour g_HookStatusWidgetTick;
hook::Detour g_HookStatusWidgetTick2;
hook::Detour g_HookViewerSetLabel;
hook::Detour g_HookComputePreviewAmmo;
hook::Detour g_HookExecSetSkinNo;

using FnSetPlaneAndSWP     = void (*)(UNimbusGameInstance* self, i32 planeId, i32 spwSlot);
using FnSpawnLoadedPlane   = void (*)(AHangarManager* self);
using FnGetPlaneRow        = const FPlayerPlaneDataTable* (*)(i32 planeId);
using FnGetPlaneSpwId      = i32 (*)(i32 planeId, i32 slot);
using FnGetPlaneSpwStr     = FString* (*)(FString* outStr, i32 planeId, i32 slot);
using FnFindLocString      = const FString* (*)(void* locMgr, i32 tableIndex, const FString* key, bool* outFound);
using FnStatusWidgetTick   = void (*)(UHangarStatusWidget* self);
using FnViewerSetLabel     = void (*)(void* widget, const FString* widgetName, const FString* locKey, u8 bFlag);
using FnComputePreviewAmmo = bool (*)(u8 weaponId, i32* inOutAmmo, const void* equippedMods, const void* previewMods);
using FnExecSetSkinNo      = void (*)(UNimbusGameInstance* self, void* stack, void* result);

std::atomic<UNimbusGameInstance*> g_GameInstance{nullptr};
std::atomic<u32>                  g_UiEpoch{1};
std::atomic<i32>                  g_SummaryPlaneId{-1};
u32                               g_ShadowEpoch      = 1;
i32                               g_LastSpawnPlaneId = -1;
i32                               g_LastSpawnSkinNo  = -1;

// HangarStatusWidget tick trackers (game thread only; separate for 0x6EC540 & Viewer twin 0x6EC5C0).
UHangarStatusWidget* g_LastStatusWidget       = nullptr;
u32                  g_LastStatusWidgetEpoch  = 0;
UHangarStatusWidget* g_LastStatusWidget2      = nullptr;
u32                  g_LastStatusWidget2Epoch = 0;
i32                  g_LastTickPlaneId        = -1;
i32                  g_LastTickSkinNo         = -1;

// Stable shadow FPlayerPlaneDataTable storage. Retired copies remain valid until shutdown
// so callers holding a returned `const FPlayerPlaneDataTable*` never dangle across reloads.
std::unordered_map<u64, std::unique_ptr<ShadowRow>> g_ShadowRows;
std::vector<std::unique_ptr<ShadowRow>>             g_RetiredRows;

struct ScopedBypass {
    bool Active;
    ScopedBypass() : Active(false) {
        if (g_BypassTls != TLS_OUT_OF_INDEXES) {
            const std::uintptr_t depth = reinterpret_cast<std::uintptr_t>(::TlsGetValue(g_BypassTls));
            ::TlsSetValue(g_BypassTls, reinterpret_cast<LPVOID>(depth + 1));
            Active = true;
        }
    }
    ~ScopedBypass() {
        if (Active && g_BypassTls != TLS_OUT_OF_INDEXES) {
            const std::uintptr_t depth = reinterpret_cast<std::uintptr_t>(::TlsGetValue(g_BypassTls));
            if (depth > 0) {
                ::TlsSetValue(g_BypassTls, reinterpret_cast<LPVOID>(depth - 1));
            }
        }
    }
};

inline bool IsThreadBypassed() {
    if (g_BypassTls == TLS_OUT_OF_INDEXES) {
        return false;
    }
    return reinterpret_cast<std::uintptr_t>(::TlsGetValue(g_BypassTls)) != 0;
}

inline bool IsSaveOrDlcReturnAddress(void* retAddr) {
    if (!rt::g_Store.SettingsData.BypassSaveDlcValidation) {
        return false;
    }
    const u32 r = rt::ReturnAddressToRva(retAddr);
    if (r == 0) {
        return false;
    }
    return (r >= rva::SaveData_UnlockSpecialWeapon_Begin && r < rva::SaveData_UnlockSpecialWeapon_End)
        || (r >= rva::DlcValidate1_Begin && r < rva::DlcValidate1_End)
        || (r >= rva::DlcValidate2_Begin && r < rva::DlcValidate2_End)
        || (r >= rva::DlcValidate3_Begin && r < rva::DlcValidate3_End);
}

void RetireAllShadowRowsLocked() {
    for (auto& kv : g_ShadowRows) {
        if (kv.second) {
            g_RetiredRows.push_back(std::move(kv.second));
        }
    }
    g_ShadowRows.clear();
    ++g_ShadowEpoch;
    g_UiEpoch.fetch_add(1, std::memory_order_release);
}

inline i32 GetActiveSkinNoForPlane(i32 planeId) {
    UNimbusGameInstance* gi = g_GameInstance.load(std::memory_order_acquire);
    if (!gi || !IsSafeObject(&gi->Base)) {
        return -1;
    }
    if (gi->SelectedPlaneID != planeId) {
        return -1; // Only apply `SkinSlot = All` rules to non-selected planes.
    }
    return (gi->SelectedPlaneSkinNo >= 0) ? gi->SelectedPlaneSkinNo : -1;
}

const FPlayerPlaneDataTable* ResolveShadowRow(i32 planeId, const FPlayerPlaneDataTable* origRow) {
    if (!origRow || origRow->PlaneID != planeId || rt::g_Store.SettingsData.ScanOnly) {
        return origRow;
    }
    const i32 skinNo = GetActiveSkinNoForPlane(planeId);
    const u64 key = cfg::MakePlaneSkinKey(planeId, skinNo);

    ::EnterCriticalSection(&rt::g_Lock);
    auto it = g_ShadowRows.find(key);
    if (it != g_ShadowRows.end() && it->second
        && it->second->SourceRow == origRow
        && it->second->Epoch == g_ShadowEpoch) {
        const FPlayerPlaneDataTable* result = it->second->HasOverride ? &it->second->Row : origRow;
        ::LeaveCriticalSection(&rt::g_Lock);
        return result;
    }

    const std::string planeStrLower = (origRow->PlaneStringID.Data && origRow->PlaneStringID.ArrayNum > 0)
        ? cfg::WideToLowerAscii(origRow->PlaneStringID.Data, origRow->PlaneStringID.ArrayNum)
        : std::string();

    const cfg::EffectiveLoadout eff = rt::g_Store.Evaluate(planeId, planeStrLower, skinNo);

    auto sr = std::unique_ptr<ShadowRow>(new ShadowRow());
    sr->SourceRow   = origRow;
    sr->Epoch       = g_ShadowEpoch;
    sr->HasOverride = false;

    if (eff.AnyOverride) {
        std::memcpy(&sr->Row, origRow, sizeof(FPlayerPlaneDataTable));
        bool changed = false;

        const FString* origSpws[3] = { &origRow->SpWeaponID1, &origRow->SpWeaponID2, &origRow->SpWeaponID3 };
        FString*       dstSpws[3]  = { &sr->Row.SpWeaponID1,  &sr->Row.SpWeaponID2,  &sr->Row.SpWeaponID3 };
        i32*           dstAmmo[3]  = { &sr->Row.SpWeaponLoadCount1, &sr->Row.SpWeaponLoadCount2, &sr->Row.SpWeaponLoadCount3 };

        for (int i = 0; i < 3; ++i) {
            if (eff.HasSpwId[i] && !eff.SpwId[i].empty()) {
                const std::string curLower = (origSpws[i]->Data && origSpws[i]->ArrayNum > 0)
                    ? cfg::WideToLowerAscii(origSpws[i]->Data, origSpws[i]->ArrayNum)
                    : std::string();
                if (curLower != eff.SpwId[i]) {
                    sr->SpwBuf[i]        = cfg::AsciiToWide(eff.SpwId[i]);
                    dstSpws[i]->Data     = &sr->SpwBuf[i][0];
                    dstSpws[i]->ArrayNum = static_cast<i32>(sr->SpwBuf[i].size()) + 1;
                    dstSpws[i]->ArrayMax = dstSpws[i]->ArrayNum;
                    changed = true;
                }
            }
            if (eff.HasSpwAmmo[i] && *dstAmmo[i] != eff.SpwAmmo[i]) {
                *dstAmmo[i] = eff.SpwAmmo[i];
                changed = true;
            }
        }
        if (eff.HasGunAmmo && sr->Row.GunLoadCount != eff.GunAmmo) {
            sr->Row.GunLoadCount = eff.GunAmmo;
            changed = true;
        }
        if (eff.HasMainAmmo && sr->Row.MainWeaponLoadCount != eff.MainAmmo) {
            sr->Row.MainWeaponLoadCount = eff.MainAmmo;
            changed = true;
        }
        if (eff.HasFlareAmmo && sr->Row.FlareLoadCount != eff.FlareAmmo) {
            sr->Row.FlareLoadCount = eff.FlareAmmo;
            changed = true;
        }
        sr->HasOverride = changed;
    }

    const FPlayerPlaneDataTable* result = sr->HasOverride ? &sr->Row : origRow;
    if (it != g_ShadowRows.end() && it->second) {
        g_RetiredRows.push_back(std::move(it->second));
        it->second = std::move(sr);
    } else {
        g_ShadowRows.emplace(key, std::move(sr));
    }
    ::LeaveCriticalSection(&rt::g_Lock);
    return result;
}

std::string LookupAuxOverrideToken(i32 planeId, bool wantMain, i32* outWeaponId = nullptr) {
    if (outWeaponId) {
        *outWeaponId = -1;
    }
    if (planeId < 0 || rt::g_Store.SettingsData.ScanOnly) {
        return {};
    }
    const FPlayerPlaneDataTable* origRow = nullptr;
    {
        ScopedBypass bypass;
        origRow = g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    }
    if (!origRow || origRow->PlaneID != planeId) {
        return {};
    }
    const std::string planeStrLower = (origRow->PlaneStringID.Data && origRow->PlaneStringID.ArrayNum > 0)
        ? cfg::WideToLowerAscii(origRow->PlaneStringID.Data, origRow->PlaneStringID.ArrayNum)
        : std::string();
    const i32 skinNo = GetActiveSkinNoForPlane(planeId);

    std::string gunTok, mainTok;
    ::EnterCriticalSection(&rt::g_Lock);
    rt::EnsurePwdtIndexLocked(false);
    rt::g_Store.EvaluateAux(planeId, planeStrLower, skinNo, gunTok, mainTok);
    const std::string chosen = wantMain ? mainTok : gunTok;
    if (outWeaponId && !chosen.empty()) {
        auto it = rt::g_PwdtIndex.StringToId.find(chosen);
        if (it != rt::g_PwdtIndex.StringToId.end()) {
            *outWeaponId = it->second;
        }
    }
    ::LeaveCriticalSection(&rt::g_Lock);
    return chosen;
}

// ---------- Native Detours ----------

void Detour_SetPlaneAndSWP(UNimbusGameInstance* self, i32 planeId, i32 spwSlot) {
    if (self && IsSafeObject(&self->Base)) {
        g_GameInstance.store(self, std::memory_order_release);
    }
    g_HookSetPlaneAndSWP.Original<FnSetPlaneAndSWP>()(self, planeId, spwSlot);
    g_UiEpoch.fetch_add(1, std::memory_order_release);
}

void Detour_ExecSetSelectedPlaneSkinNo(UNimbusGameInstance* self, void* stack, void* result) {
    const i32 prevSkin = (self && IsSafeObject(&self->Base)) ? self->SelectedPlaneSkinNo : -1;
    g_HookExecSetSkinNo.Original<FnExecSetSkinNo>()(self, stack, result);
    if (self && IsSafeObject(&self->Base)) {
        g_GameInstance.store(self, std::memory_order_release);
        if (self->SelectedPlaneSkinNo != prevSkin) {
            g_UiEpoch.fetch_add(1, std::memory_order_release);
            ::EnterCriticalSection(&rt::g_Lock);
            rt::LogLine(true, "Skin selection changed: plane=%d skinNo=%d (SkinSlot=%d)",
                self->SelectedPlaneID, self->SelectedPlaneSkinNo, self->SelectedPlaneSkinNo + 1);
            ::LeaveCriticalSection(&rt::g_Lock);
        }
    }
}

void Detour_SpawnLoadedPlayerPlane(AHangarManager* self) {
    g_HookSpawnLoadedPlane.Original<FnSpawnLoadedPlane>()(self);

    if (!self || !IsSafeObject(&self->Base)) {
        return;
    }
    if (self->GameInstance && IsSafeObject(&self->GameInstance->Base)) {
        g_GameInstance.store(self->GameInstance, std::memory_order_release);
    }

    const i32 planeId = self->PlaneID;
    const i32 skinNo  = self->SkinNo;
    APlayerPlane* plane = self->LoadedPlayerPlane;
    if (planeId < 0 || skinNo < 0 || !plane || !IsSafeObject(&plane->Base)) {
        return;
    }
    UWeaponActivator* activator = plane->PlayerWeaponActivator;
    if (!activator || !IsSafeObject(&activator->Base)) {
        return;
    }

    UClassBase* slotClasses[3] = {
        activator->SpecialWeaponConfig1.WeaponClass,
        activator->SpecialWeaponConfig2.WeaponClass,
        activator->SpecialWeaponConfig3.WeaponClass
    };
    for (int i = 0; i < 3; ++i) {
        if (!slotClasses[i] || !IsSafeObject(&slotClasses[i]->Base)) {
            return;
        }
    }

    ScopedBypass bypass;
    ::EnterCriticalSection(&rt::g_Lock);

    rt::EnsurePwdtIndexLocked(false);
    const FPlayerPlaneDataTable* origRow = g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    if (!origRow || origRow->PlaneID != planeId) {
        ::LeaveCriticalSection(&rt::g_Lock);
        return;
    }

    const std::string planeStr = (origRow->PlaneStringID.Data && origRow->PlaneStringID.ArrayNum > 0)
        ? cfg::WideToLowerAscii(origRow->PlaneStringID.Data, origRow->PlaneStringID.ArrayNum)
        : std::string();

    const FString* stockFs[3] = { &origRow->SpWeaponID1, &origRow->SpWeaponID2, &origRow->SpWeaponID3 };
    std::string stockSpw[3];
    for (int i = 0; i < 3; ++i) {
        stockSpw[i] = (stockFs[i]->Data && stockFs[i]->ArrayNum > 0)
            ? cfg::WideToLowerAscii(stockFs[i]->Data, stockFs[i]->ArrayNum)
            : std::string();
    }

    // Read exact class short names and existing CDO WeaponIDs (never force-create CDOs here).
    UStructBase* weaponBaseCls = rt::g_FnWeaponBaseClass ? rt::g_FnWeaponBaseClass() : nullptr;
    auto inspectWeaponClass = [&](UClassBase* cls, std::string& outShort, i32& outWid) {
        outShort.clear();
        outWid = -1;
        if (!cls || !IsSafeObject(&cls->Base)) {
            return;
        }
        outShort = cfg::NormalizeClassShortName(rt::ReadObjectNameLower(&cls->Base));
        UObjectHeader* cdo = cls->ClassDefaultObject;
        if (cdo && IsSafeObject(cdo) && weaponBaseCls && cdo->ClassPrivate
            && IsChildOfSuperWalk(cdo->ClassPrivate, weaponBaseCls)) {
            outWid = static_cast<i32>(reinterpret_cast<const AWeaponBase*>(cdo)->WeaponID);
        }
    };

    std::string classShort[3];
    i32 cdoWid[3] = { -1, -1, -1 };
    for (int i = 0; i < 3; ++i) {
        inspectWeaponClass(slotClasses[i], classShort[i], cdoWid[i]);
    }

    // Determine whether this skin shares the base plane Blueprint via SkinDataTable::PlaneReference.
    bool isBasePawnSkin = (skinNo == 0);
    if (rt::g_FnGetPlaneSkinRows && rt::g_FnMemoryFree) {
        TArray<const FSkinDataTable*> skinRows{};
        rt::g_FnGetPlaneSkinRows(&skinRows, planeId);
        std::string skin0Ref;
        std::string curSkinRef;
        bool foundCur = false;
        for (i32 i = 0; i < skinRows.ArrayNum && skinRows.Data; ++i) {
            const FSkinDataTable* srow = skinRows.Data[i];
            if (!srow) {
                continue;
            }
            const std::string ref = (srow->PlaneReference.Data && srow->PlaneReference.ArrayNum > 0)
                ? cfg::WideToLowerAscii(srow->PlaneReference.Data, srow->PlaneReference.ArrayNum)
                : std::string();
            if (srow->SkinNo == 0) {
                skin0Ref = ref;
            }
            if (srow->SkinNo == skinNo) {
                curSkinRef = ref;
                foundCur = true;
            }
        }
        if (skinRows.Data) {
            rt::g_FnMemoryFree(skinRows.Data);
        }
        if (foundCur && (curSkinRef.empty() || (!skin0Ref.empty() && curSkinRef == skin0Ref))) {
            isBasePawnSkin = true;
        }
    }

    const std::string actorClassName = plane->Base.ClassPrivate
        ? rt::ReadObjectNameLower(&plane->Base.ClassPrivate->Base)
        : std::string();
    if (!isBasePawnSkin && !actorClassName.empty() && cfg::IsBasePawnClassName(actorClassName, planeStr)) {
        isBasePawnSkin = true;
    }

    bool cacheDirty = false;
    if (isBasePawnSkin) {
        auto bit = rt::g_Store.BaseSlots.find(planeId);
        if (bit == rt::g_Store.BaseSlots.end()
            || bit->second.ClassShort[0] != classShort[0]
            || bit->second.ClassShort[1] != classShort[1]
            || bit->second.ClassShort[2] != classShort[2]) {
            cfg::BaseSlotCache bc;
            for (int i = 0; i < 3; ++i) {
                bc.ClassShort[i] = classShort[i];
            }
            rt::g_Store.BaseSlots[planeId] = bc;
            cacheDirty = true;
        }
    }

    // Optional live base-class pointer comparison via super-struct walk (when base CDO is already loaded).
    UClassBase* baseSlotPtrs[3] = { nullptr, nullptr, nullptr };
    if (!isBasePawnSkin && plane->Base.ClassPrivate) {
        const UStructBase* sup = plane->Base.ClassPrivate->SuperStruct;
        for (int depth = 0; depth < 32 && sup != nullptr; ++depth, sup = sup->SuperStruct) {
            if (!IsSafeObject(&sup->Base)) {
                break;
            }
            const std::string supName = rt::ReadObjectNameLower(&sup->Base);
            if (cfg::IsBasePawnClassName(supName, planeStr)) {
                const auto* baseCls = static_cast<const UClassBase*>(sup);
                if (baseCls->ClassDefaultObject && IsSafeObject(baseCls->ClassDefaultObject)) {
                    const auto* basePlane = reinterpret_cast<const APlayerPlane*>(baseCls->ClassDefaultObject);
                    if (basePlane->PlayerWeaponActivator && IsSafeObject(&basePlane->PlayerWeaponActivator->Base)) {
                        baseSlotPtrs[0] = basePlane->PlayerWeaponActivator->SpecialWeaponConfig1.WeaponClass;
                        baseSlotPtrs[1] = basePlane->PlayerWeaponActivator->SpecialWeaponConfig2.WeaponClass;
                        baseSlotPtrs[2] = basePlane->PlayerWeaponActivator->SpecialWeaponConfig3.WeaponClass;
                    }
                }
                break;
            }
        }
    }

    const auto baseCacheIt = rt::g_Store.BaseSlots.find(planeId);
    cfg::DiscoveredLoadout dl;
    const char* src[3] = { "?", "?", "?" };
    bool differsFromStock = false;
    for (int i = 0; i < 3; ++i) {
        bool matchesBase = false;
        if (!isBasePawnSkin) {
            if (baseSlotPtrs[i] != nullptr && baseSlotPtrs[i] == slotClasses[i]) {
                matchesBase = true;
            } else if (baseCacheIt != rt::g_Store.BaseSlots.end()
                && !baseCacheIt->second.ClassShort[i].empty()
                && baseCacheIt->second.ClassShort[i] == classShort[i]) {
                matchesBase = true;
            }
        }
        dl.ClassShort[i] = classShort[i];
        dl.SpwId[i] = cfg::ResolveWeaponSlotToken(
            classShort[i], cdoWid[i], stockSpw[i],
            matchesBase, isBasePawnSkin,
            rt::g_Store.ManualAliases, rt::g_PwdtIndex, &src[i],
            rt::g_Store.SettingsData.DetectBaseSkinSwaps);
        if (!dl.SpwId[i].empty() && dl.SpwId[i] != stockSpw[i]) {
            differsFromStock = true;
        }
    }

    const u64 psKey = cfg::MakePlaneSkinKey(planeId, skinNo);
    const auto prevIt = rt::g_Store.Discovered.find(psKey);
    bool discoveryChanged = false;
    if (differsFromStock) {
        if (prevIt == rt::g_Store.Discovered.end()
            || prevIt->second.SpwId[0] != dl.SpwId[0]
            || prevIt->second.SpwId[1] != dl.SpwId[1]
            || prevIt->second.SpwId[2] != dl.SpwId[2]
            || prevIt->second.ClassShort[0] != dl.ClassShort[0]
            || prevIt->second.ClassShort[1] != dl.ClassShort[1]
            || prevIt->second.ClassShort[2] != dl.ClassShort[2]) {
            rt::g_Store.Discovered[psKey] = dl;
            discoveryChanged = true;
            cacheDirty = true;
        }
    } else if (prevIt != rt::g_Store.Discovered.end()) {
        rt::g_Store.Discovered.erase(prevIt);
        discoveryChanged = true;
        cacheDirty = true;
    }

    // Inspect GUN (MachineGunClass @ +0x120) and MSL (MainWeaponClass @ +0x130) for Hangar & Viewer labels.
    cfg::DiscoveredAuxLoadout ax;
    const char* gunSrc  = "default";
    const char* mainSrc = "default";
    const std::string defaultGunTok = (origRow->GunCaliber == 4) ? "pgun" : "mg";

    i32 gunWid = -1, mainWid = -1;
    inspectWeaponClass(activator->MachineGunClass, ax.GunClass, gunWid);
    inspectWeaponClass(activator->MainWeaponClass, ax.MainClass, mainWid);

    if (!ax.GunClass.empty()) {
        ax.GunId = cfg::ResolveAuxWeaponSlotToken(
            ax.GunClass, gunWid, defaultGunTok, rt::g_Store.ManualAliases, rt::g_PwdtIndex, &gunSrc);
    }
    if (!ax.MainClass.empty()) {
        ax.MainId = cfg::ResolveAuxWeaponSlotToken(
            ax.MainClass, mainWid, "msl", rt::g_Store.ManualAliases, rt::g_PwdtIndex, &mainSrc);
    }

    const bool hasAuxOverride = !ax.GunId.empty() || !ax.MainId.empty();
    const auto prevAuxIt = rt::g_Store.DiscoveredAux.find(psKey);
    bool auxChanged = false;
    if (hasAuxOverride) {
        if (prevAuxIt == rt::g_Store.DiscoveredAux.end()
            || prevAuxIt->second.GunId != ax.GunId
            || prevAuxIt->second.MainId != ax.MainId
            || prevAuxIt->second.GunClass != ax.GunClass
            || prevAuxIt->second.MainClass != ax.MainClass) {
            rt::g_Store.DiscoveredAux[psKey] = ax;
            auxChanged = true;
            cacheDirty = true;
        }
    } else if (prevAuxIt != rt::g_Store.DiscoveredAux.end()) {
        rt::g_Store.DiscoveredAux.erase(prevAuxIt);
        auxChanged = true;
        cacheDirty = true;
    }

    const bool selectionChanged = (planeId != g_LastSpawnPlaneId || skinNo != g_LastSpawnSkinNo);
    g_LastSpawnPlaneId = planeId;
    g_LastSpawnSkinNo  = skinNo;

    if (discoveryChanged) {
        RetireAllShadowRowsLocked();
        rt::LogLine(false,
            "Spawn sync %s (id=%d) SkinSlot=%d (%s%s): [%s<-%s/%s | %s<-%s/%s | %s<-%s/%s]%s",
            planeStr.c_str(), planeId, skinNo + 1,
            actorClassName.c_str(), isBasePawnSkin ? ", base" : ", skin-bp",
            dl.SpwId[0].c_str(), src[0], classShort[0].c_str(),
            dl.SpwId[1].c_str(), src[1], classShort[1].c_str(),
            dl.SpwId[2].c_str(), src[2], classShort[2].c_str(),
            rt::g_Store.SettingsData.ScanOnly ? " [ScanOnly]" : "");
    } else if (selectionChanged) {
        g_UiEpoch.fetch_add(1, std::memory_order_release);
        rt::LogLine(true,
            "Spawn unchanged %s (id=%d) SkinSlot=%d (%s%s): [%s | %s | %s]",
            planeStr.c_str(), planeId, skinNo + 1,
            actorClassName.c_str(), isBasePawnSkin ? ", base" : ", skin-bp",
            dl.SpwId[0].c_str(), dl.SpwId[1].c_str(), dl.SpwId[2].c_str());
    }

    if (auxChanged) {
        g_UiEpoch.fetch_add(1, std::memory_order_release);
        rt::LogLine(false,
            "Aux sync %s (id=%d) SkinSlot=%d: [gun=%s<-%s/%s | msl=%s<-%s/%s]%s",
            planeStr.c_str(), planeId, skinNo + 1,
            ax.GunId.empty() ? defaultGunTok.c_str() : ax.GunId.c_str(), gunSrc, ax.GunClass.c_str(),
            ax.MainId.empty() ? "msl" : ax.MainId.c_str(), mainSrc, ax.MainClass.c_str(),
            rt::g_Store.SettingsData.ScanOnly ? " [ScanOnly]" : "");
    }

    if (cacheDirty) {
        rt::SaveDiskCacheLocked();
    }
    ::LeaveCriticalSection(&rt::g_Lock);
}

const FPlayerPlaneDataTable* Detour_GetPlayerPlaneDataRow(i32 planeId) {
    void* retAddr = _ReturnAddress();
    if (rt::ReturnAddressToRva(retAddr) == rva::Ret_Summary_GetPlaneRow) {
        g_SummaryPlaneId.store(planeId, std::memory_order_release);
    }
    if (IsThreadBypassed() || IsSaveOrDlcReturnAddress(retAddr)) {
        ScopedBypass bypass;
        return g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    }
    const FPlayerPlaneDataTable* origRow = nullptr;
    {
        ScopedBypass bypass;
        origRow = g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    }
    return ResolveShadowRow(planeId, origRow);
}

i32 Detour_GetPlaneSpWeaponID(i32 planeId, i32 slot) {
    if (slot < 0 || slot > 2 || IsThreadBypassed()
        || IsSaveOrDlcReturnAddress(_ReturnAddress())
        || rt::g_Store.SettingsData.ScanOnly) {
        ScopedBypass bypass;
        return g_HookGetPlaneSpwId.Original<FnGetPlaneSpwId>()(planeId, slot);
    }

    const FPlayerPlaneDataTable* origRow = nullptr;
    {
        ScopedBypass bypass;
        origRow = g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    }
    const FPlayerPlaneDataTable* shadow = ResolveShadowRow(planeId, origRow);
    if (shadow && shadow != origRow && rt::g_FnWeaponStrToId) {
        const FString* fs = (slot == 0) ? &shadow->SpWeaponID1
            : ((slot == 1) ? &shadow->SpWeaponID2 : &shadow->SpWeaponID3);
        if (fs->Data && fs->ArrayNum > 0) {
            ScopedBypass bypass;
            const i32 wid = rt::g_FnWeaponStrToId(fs);
            if (wid >= 0) {
                return wid;
            }
        }
    }

    ScopedBypass bypass;
    return g_HookGetPlaneSpwId.Original<FnGetPlaneSpwId>()(planeId, slot);
}

FString* Detour_GetPlaneSpWeaponStringID(FString* outStr, i32 planeId, i32 slot) {
    if (!outStr || slot < 0 || slot > 2 || IsThreadBypassed()
        || IsSaveOrDlcReturnAddress(_ReturnAddress())
        || rt::g_Store.SettingsData.ScanOnly) {
        ScopedBypass bypass;
        return g_HookGetPlaneSpwStr.Original<FnGetPlaneSpwStr>()(outStr, planeId, slot);
    }

    const FPlayerPlaneDataTable* origRow = nullptr;
    {
        ScopedBypass bypass;
        origRow = g_HookGetPlaneRow.Original<FnGetPlaneRow>()(planeId);
    }
    const FPlayerPlaneDataTable* shadow = ResolveShadowRow(planeId, origRow);
    if (shadow && shadow != origRow && rt::g_FnFStringCopy) {
        const FString* fs = (slot == 0) ? &shadow->SpWeaponID1
            : ((slot == 1) ? &shadow->SpWeaponID2 : &shadow->SpWeaponID3);
        outStr->Data     = nullptr;
        outStr->ArrayNum = 0;
        outStr->ArrayMax = 0;
        ScopedBypass bypass;
        rt::g_FnFStringCopy(outStr, fs);
        return outStr;
    }

    ScopedBypass bypass;
    return g_HookGetPlaneSpwStr.Original<FnGetPlaneSpwStr>()(outStr, planeId, slot);
}

const FString* Detour_FindLocalizedString(void* locMgr, i32 tableIndex, const FString* key, bool* outFound) {
    const u32 r = rt::ReturnAddressToRva(_ReturnAddress());
    if ((r == rva::Ret_Summary_MslLoc || r == rva::Ret_Summary_GunPgunLoc || r == rva::Ret_Summary_GunMgLoc)
        && !rt::g_Store.SettingsData.ScanOnly) {
        const bool isMsl = (r == rva::Ret_Summary_MslLoc);
        const i32 pid = g_SummaryPlaneId.load(std::memory_order_acquire);
        const std::string tok = LookupAuxOverrideToken(pid, isMsl);
        if (!tok.empty()) {
            std::wstring altBuf = L"WeaponShort_Name_" + cfg::AsciiToWide(tok);
            FString altKey{};
            altKey.Data     = &altBuf[0];
            altKey.ArrayNum = static_cast<i32>(altBuf.size()) + 1;
            altKey.ArrayMax = altKey.ArrayNum;
            bool altFound = false;
            const FString* altRes = g_HookFindLocString.Original<FnFindLocString>()(locMgr, tableIndex, &altKey, &altFound);
            if (altFound && altRes && altRes->Data && altRes->ArrayNum > 1) {
                if (outFound) {
                    *outFound = true;
                }
                return altRes;
            }
        }
    }
    return g_HookFindLocString.Original<FnFindLocString>()(locMgr, tableIndex, key, outFound);
}

bool Detour_ComputePreviewAmmo(u8 weaponId, i32* inOutAmmo, const void* equippedMods, const void* previewMods) {
    if (weaponId == kWeaponID_Msl
        && rt::g_Store.SettingsData.SyncMainWeaponAmmoPreview
        && !rt::g_Store.SettingsData.ScanOnly
        && rt::ReturnAddressToRva(_ReturnAddress()) == rva::Ret_Summary_MslAmmoPreview) {
        const i32 pid = g_SummaryPlaneId.load(std::memory_order_acquire);
        i32 mainWid = -1;
        (void)LookupAuxOverrideToken(pid, true, &mainWid);
        if (mainWid >= 0 && mainWid <= kMaxCustomWeaponID) {
            weaponId = static_cast<u8>(mainWid);
        }
    }
    return g_HookComputePreviewAmmo.Original<FnComputePreviewAmmo>()(weaponId, inOutAmmo, equippedMods, previewMods);
}

void Detour_ViewerSetWeaponLabel(void* widget, const FString* widgetName, const FString* locKey, u8 bFlag) {
    const u32 r = rt::ReturnAddressToRva(_ReturnAddress());
    if ((r == rva::Ret_Viewer_MslLabel || r == rva::Ret_Viewer_GunLabel)
        && rt::g_Store.SettingsData.SyncViewerLabels
        && !rt::g_Store.SettingsData.ScanOnly) {
        const bool isMsl = (r == rva::Ret_Viewer_MslLabel);
        i32 pid = -1;
        UNimbusGameInstance* gi = g_GameInstance.load(std::memory_order_acquire);
        if (gi && IsSafeObject(&gi->Base) && gi->SelectedPlaneID >= 0) {
            pid = gi->SelectedPlaneID;
        } else {
            pid = g_SummaryPlaneId.load(std::memory_order_acquire);
        }
        const std::string tok = LookupAuxOverrideToken(pid, isMsl);
        if (!tok.empty() && rt::g_FnGetLocMgr) {
            std::wstring altBuf = L"WeaponShort_Name_" + cfg::AsciiToWide(tok);
            FString altKey{};
            altKey.Data     = &altBuf[0];
            altKey.ArrayNum = static_cast<i32>(altBuf.size()) + 1;
            altKey.ArrayMax = altKey.ArrayNum;
            bool altFound = false;
            void* locMgr = rt::g_FnGetLocMgr();
            if (locMgr) {
                const FString* altRes = g_HookFindLocString.Original<FnFindLocString>()(locMgr, 0, &altKey, &altFound);
                if (altFound && altRes && altRes->Data && altRes->ArrayNum > 1) {
                    g_HookViewerSetLabel.Original<FnViewerSetLabel>()(widget, widgetName, &altKey, bFlag);
                    return;
                }
            }
        }
    }
    g_HookViewerSetLabel.Original<FnViewerSetLabel>()(widget, widgetName, locKey, bFlag);
}

void UpdateSelectionEpochFromGameInstance() {
    UNimbusGameInstance* gi = g_GameInstance.load(std::memory_order_acquire);
    if (gi && IsSafeObject(&gi->Base)) {
        const i32 pid = gi->SelectedPlaneID;
        const i32 sno = gi->SelectedPlaneSkinNo;
        if (pid != g_LastTickPlaneId || sno != g_LastTickSkinNo) {
            g_LastTickPlaneId = pid;
            g_LastTickSkinNo  = sno;
            g_UiEpoch.fetch_add(1, std::memory_order_release);
        }
    }
}

void Detour_HangarStatusWidgetTick(UHangarStatusWidget* self) {
    if (self && rt::g_Store.SettingsData.AutoRefreshHangarUI) {
        UpdateSelectionEpochFromGameInstance();
        const u32 epoch = g_UiEpoch.load(std::memory_order_acquire);
        if (self != g_LastStatusWidget || epoch != g_LastStatusWidgetEpoch) {
            self->bDirty            = 1;
            g_LastStatusWidget      = self;
            g_LastStatusWidgetEpoch = epoch;
        }
    }
    g_HookStatusWidgetTick.Original<FnStatusWidgetTick>()(self);
}

void Detour_HangarStatusWidgetTick2(UHangarStatusWidget* self) {
    if (self && rt::g_Store.SettingsData.AutoRefreshHangarUI) {
        UpdateSelectionEpochFromGameInstance();
        const u32 epoch = g_UiEpoch.load(std::memory_order_acquire);
        if (self != g_LastStatusWidget2 || epoch != g_LastStatusWidget2Epoch) {
            self->bDirty             = 1;
            g_LastStatusWidget2      = self;
            g_LastStatusWidget2Epoch = epoch;
        }
    }
    g_HookStatusWidgetTick2.Original<FnStatusWidgetTick>()(self);
}

} // namespace

int InstallHooksLocked() {
    if (g_BypassTls == TLS_OUT_OF_INDEXES) {
        g_BypassTls = ::TlsAlloc();
        if (g_BypassTls == TLS_OUT_OF_INDEXES) {
            rt::LogLine(false, "ERROR: TlsAlloc failed for LoadoutSync bypass guard.");
            return -1;
        }
    }

    std::uint8_t* base = rt::g_GameBase;
    const bool ok1 = g_HookSetPlaneAndSWP.Install(
        rt::g_Pool, base + rva::UNimbusGameInstance_SetPlaneAndSWP,
        reinterpret_cast<void*>(&Detour_SetPlaneAndSWP),
        kPrologue_SetPlaneAndSWP, sizeof(kPrologue_SetPlaneAndSWP));

    const bool ok2 = g_HookSpawnLoadedPlane.Install(
        rt::g_Pool, base + rva::AHangarManager_SpawnLoadedPlayerPlane,
        reinterpret_cast<void*>(&Detour_SpawnLoadedPlayerPlane),
        kPrologue_SpawnLoadedPlayerPlane, sizeof(kPrologue_SpawnLoadedPlayerPlane));

    const bool ok3 = g_HookGetPlaneRow.Install(
        rt::g_Pool, base + rva::GetPlayerPlaneDataRow,
        reinterpret_cast<void*>(&Detour_GetPlayerPlaneDataRow),
        kPrologue_GetPlayerPlaneDataRow, sizeof(kPrologue_GetPlayerPlaneDataRow),
        hook::RelocKind::MovRbxRip64, 10);

    const bool ok4 = g_HookGetPlaneSpwId.Install(
        rt::g_Pool, base + rva::GetPlaneSpWeaponID,
        reinterpret_cast<void*>(&Detour_GetPlaneSpWeaponID),
        kPrologue_GetPlaneSpWeaponID, sizeof(kPrologue_GetPlaneSpWeaponID));

    const bool ok5 = g_HookGetPlaneSpwStr.Install(
        rt::g_Pool, base + rva::GetPlaneSpWeaponStringID,
        reinterpret_cast<void*>(&Detour_GetPlaneSpWeaponStringID),
        kPrologue_GetPlaneSpWeaponStringID, sizeof(kPrologue_GetPlaneSpWeaponStringID));

    const bool ok6 = g_HookStatusWidgetTick.Install(
        rt::g_Pool, base + rva::UHangarStatusWidget_Tick,
        reinterpret_cast<void*>(&Detour_HangarStatusWidgetTick),
        kPrologue_HangarStatusWidgetTick, sizeof(kPrologue_HangarStatusWidgetTick),
        hook::RelocKind::CallRel32Rax, 9);

    const bool ok7 = g_HookExecSetSkinNo.Install(
        rt::g_Pool, base + rva::execSetSelectedPlaneSkinNo,
        reinterpret_cast<void*>(&Detour_ExecSetSelectedPlaneSkinNo),
        kPrologue_ExecSetSelectedPlaneSkinNo, sizeof(kPrologue_ExecSetSelectedPlaneSkinNo));

    const bool ok8 = g_HookStatusWidgetTick2.Install(
        rt::g_Pool, base + rva::UHangarStatusWidget_Tick2,
        reinterpret_cast<void*>(&Detour_HangarStatusWidgetTick2),
        kPrologue_HangarStatusWidgetTick2, sizeof(kPrologue_HangarStatusWidgetTick2),
        hook::RelocKind::CallRel32Rax, 9);

    const bool ok9 = g_HookFindLocString.Install(
        rt::g_Pool, base + rva::LocalizedTextManager_FindString,
        reinterpret_cast<void*>(&Detour_FindLocalizedString),
        kPrologue_FindLocalizedString, sizeof(kPrologue_FindLocalizedString));

    const bool ok10 = g_HookComputePreviewAmmo.Install(
        rt::g_Pool, base + rva::Parts_ComputePreviewWeaponAmmoCount,
        reinterpret_cast<void*>(&Detour_ComputePreviewAmmo),
        kPrologue_ComputePreviewAmmo, sizeof(kPrologue_ComputePreviewAmmo));

    const bool ok11 = g_HookViewerSetLabel.Install(
        rt::g_Pool, base + rva::Viewer_SetWeaponLabel,
        reinterpret_cast<void*>(&Detour_ViewerSetWeaponLabel),
        kPrologue_ViewerSetWeaponLabel, sizeof(kPrologue_ViewerSetWeaponLabel));

    if (!ok1 || !ok2 || !ok3 || !ok4 || !ok5 || !ok6 || !ok7 || !ok8 || !ok9 || !ok10 || !ok11) {
        rt::LogLine(false,
            "ERROR: LoadoutSync hook install failed (SetPlane=%d Spawn=%d GetRow=%d GetSpwId=%d GetSpwStr=%d Tick1=%d SetSkin=%d Tick2=%d FindLoc=%d PreviewAmmo=%d ViewerLbl=%d).",
            ok1 ? 1 : 0, ok2 ? 1 : 0, ok3 ? 1 : 0, ok4 ? 1 : 0, ok5 ? 1 : 0, ok6 ? 1 : 0,
            ok7 ? 1 : 0, ok8 ? 1 : 0, ok9 ? 1 : 0, ok10 ? 1 : 0, ok11 ? 1 : 0);
        return -1;
    }

    rt::LogLine(false,
        "Installed LoadoutSync (11 hooks): SetPlaneAndSWP (0x%08X), SpawnLoadedPlayerPlane (0x%08X), GetPlayerPlaneDataRow (0x%08X), GetPlaneSpWeaponID (0x%08X), GetPlaneSpWeaponStringID (0x%08X), Tick1 (0x%08X), Tick2 (0x%08X), SetSkin (0x%08X), FindLoc (0x%08X), PreviewAmmo (0x%08X), ViewerLabel (0x%08X).",
        rva::UNimbusGameInstance_SetPlaneAndSWP,
        rva::AHangarManager_SpawnLoadedPlayerPlane,
        rva::GetPlayerPlaneDataRow,
        rva::GetPlaneSpWeaponID,
        rva::GetPlaneSpWeaponStringID,
        rva::UHangarStatusWidget_Tick,
        rva::UHangarStatusWidget_Tick2,
        rva::execSetSelectedPlaneSkinNo,
        rva::LocalizedTextManager_FindString,
        rva::Parts_ComputePreviewWeaponAmmoCount,
        rva::Viewer_SetWeaponLabel);
    return 11;
}

void RemoveHooksLocked() {
    g_HookViewerSetLabel.Remove();
    g_HookComputePreviewAmmo.Remove();
    g_HookFindLocString.Remove();
    g_HookStatusWidgetTick2.Remove();
    g_HookExecSetSkinNo.Remove();
    g_HookStatusWidgetTick.Remove();
    g_HookGetPlaneSpwStr.Remove();
    g_HookGetPlaneSpwId.Remove();
    g_HookGetPlaneRow.Remove();
    g_HookSpawnLoadedPlane.Remove();
    g_HookSetPlaneAndSWP.Remove();
}

void ShutdownLocked() {
    RemoveHooksLocked();
    g_ShadowRows.clear();
    g_RetiredRows.clear();
    g_GameInstance.store(nullptr, std::memory_order_release);
    g_SummaryPlaneId.store(-1, std::memory_order_release);
    g_LastStatusWidget       = nullptr;
    g_LastStatusWidgetEpoch  = 0;
    g_LastStatusWidget2      = nullptr;
    g_LastStatusWidget2Epoch = 0;
    g_LastTickPlaneId        = -1;
    g_LastTickSkinNo         = -1;
    g_LastSpawnPlaneId       = -1;
    g_LastSpawnSkinNo        = -1;
    if (g_BypassTls != TLS_OUT_OF_INDEXES) {
        ::TlsFree(g_BypassTls);
        g_BypassTls = TLS_OUT_OF_INDEXES;
    }
}

void OnDataTablesReloadedLocked() {
    RetireAllShadowRowsLocked();
}

void OnConfigReloadedLocked() {
    RetireAllShadowRowsLocked();
}

void ClearCacheLocked() {
    rt::g_Store.ClearCache();
    ::DeleteFileW(rt::g_CachePath.c_str());
    g_LastSpawnPlaneId = -1;
    g_LastSpawnSkinNo  = -1;
    RetireAllShadowRowsLocked();
    rt::LogLine(false, "Cleared discovered skin cache (TrueOrdnance_cache.ini removed).");
}

int WriteLuaManifest() {
    rt::EnsureLockAndPaths();
    const std::wstring cfgDir     = rt::g_ModDir + L"\\Scripts\\configs";
    const std::wstring perSkinDir = cfgDir + L"\\per_skin";

    const auto baseFiles    = rt::EnumerateFilesWithExt(cfgDir, ".lua", true);
    const auto perSkinFiles = rt::EnumerateFilesWithExt(perSkinDir, ".lua", true);

    FILE* f = ::_wfsopen(rt::g_LuaManifestPath.c_str(), L"w", _SH_DENYWR);
    if (!f) {
        return -1;
    }
    int count = 0;
    for (const auto& w : baseFiles) {
        const std::string u = rt::WidePathToUtf8(w);
        std::fprintf(f, "%s\n", u.c_str());
        ++count;
    }
    for (const auto& w : perSkinFiles) {
        const std::string u = rt::WidePathToUtf8(w);
        std::fprintf(f, "per_skin/%s\n", u.c_str());
        ++count;
    }
    std::fclose(f);
    return count;
}

ac7::i32 GetActiveSkinNo(ac7::i32 planeId) {
    return GetActiveSkinNoForPlane(planeId);
}

} // namespace loadout_sync
