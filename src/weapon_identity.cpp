#include "weapon_identity.h"
#include "loadout_sync.h"
#include "runtime.h"

#include <climits>
#include <cstring>
#include <string>
#include <unordered_map>

namespace weapon_identity {

namespace {

using namespace ac7;

struct CdoOriginRecord {
    u8  OriginalWeaponID;
    u64 ClassNameKey;
};

enum class TupleSource : u8 {
    None      = 0,
    Heuristic = 1, // inferred from PWDT::WeaponDurabilityCategory
    LiveCdo   = 2, // captured directly from loaded Blueprint CDO's vanilla WeaponID
    IniPinned = 3, // explicitly set in TrueOrdnance.ini [DonorParts]
};

hook::Detour g_HookActivatorInit;
hook::Detour g_HookHangarPartsCompat;
hook::Detour g_HookHudShowMessage;

using FnActivatorInit     = void (*)(UWeaponActivator* self, i32 selectedSpWeaponIndex);
using FnHangarPartsCompat = u8   (*)(i32 weaponId, i32 partRowId, i32 statGraphIndex);
using FnHudShowMessage    = void (*)(UHUDMessageWidget* self, u8 msgId, FString* extraText);

bool        g_PartsSeeded = false;
TupleSource g_TupleSources[kPartsTableCount] = {};
std::unordered_map<UClassBase*, CdoOriginRecord> g_CdoOriginMap;

bool IsPartsTableInitialized() {
    // Vanilla 0x0084f3a0 writes {2, 2, 0, 0, 0} for WID_msl (1).
    return rt::g_PartsTable != nullptr && rt::g_PartsTable[kWeaponID_Msl].BaseCategory == 2;
}

bool IsVanillaOrChildWeaponID(u8 wid) {
    return wid < static_cast<u8>(kMinCustomWeaponID) || (wid >= 100 && wid <= 104);
}

bool IsForcedMissionSpWeaponActive(APlayerPlane* ownerPlane) {
    if (!ownerPlane || !rt::g_FnGetMissionOverride || !rt::g_FnWeaponBaseClass) {
        return false;
    }
    APlayerControllerSlice* ctrl = ownerPlane->Controller;
    if (!ctrl || !((ctrl->ControllerFlags >> 1) & 1u)) {
        return false;
    }
    using IsLocalFn = bool (*)(APlayerControllerSlice*);
    if (!reinterpret_cast<IsLocalFn>(ctrl->Base.VTable[0x698 / sizeof(void*)])(ctrl)) {
        return false;
    }
    const FMissionOverrideSlice* ov = rt::g_FnGetMissionOverride(0);
    if (!ov || !ov->ForcedSpecialWeaponClass) {
        return false;
    }
    return IsChildOfSuperWalk(ov->ForcedSpecialWeaponClass, rt::g_FnWeaponBaseClass());
}

AWeaponBase* GetOrCreateWeaponCdo(UClassBase* cls) {
    if (!cls || !rt::g_FnWeaponBaseClass) {
        return nullptr;
    }
    if (!cls->ClassDefaultObject) {
        using CreateCdoFn = UObjectHeader* (*)(UClassBase*);
        reinterpret_cast<CreateCdoFn>(cls->Base.VTable[0x318 / sizeof(void*)])(cls);
    }
    UObjectHeader* cdo = cls->ClassDefaultObject;
    if (!cdo || !IsAObject(cdo, rt::g_FnWeaponBaseClass())) {
        return nullptr;
    }
    return reinterpret_cast<AWeaponBase*>(cdo);
}

UClassBase* GetSlotWeaponClass(UWeaponActivator* self, i32 slot) {
    if (slot < 0 || slot > 2) {
        return nullptr;
    }
    if (self->SpecialWeaponConfigs.Data && slot < self->SpecialWeaponConfigs.ArrayNum
        && self->SpecialWeaponConfigs.Data[slot]) {
        return self->SpecialWeaponConfigs.Data[slot]->WeaponClass;
    }
    switch (slot) {
    case 0: return self->SpecialWeaponConfig1.WeaponClass;
    case 1: return self->SpecialWeaponConfig2.WeaponClass;
    case 2: return self->SpecialWeaponConfig3.WeaponClass;
    default: return nullptr;
    }
}

u8 Detour_Parts_CheckHangarWeaponCompatibility(i32 weaponId, i32 partRowId, i32 statGraphIndex) {
    if (!g_PartsSeeded) {
        ::EnterCriticalSection(&rt::g_Lock);
        TrySeedPartsTableLocked("HangarPartsCompat");
        ::LeaveCriticalSection(&rt::g_Lock);
    }
    // Guard against the vanilla OOB read past g_PartsWeaponCategoryTable[102] (0x03a6e9ee).
    if (rt::g_Store.SettingsData.FixHangarPartsOob && weaponId >= kPartsTableCount) {
        return 0;
    }
    return g_HookHangarPartsCompat.Original<FnHangarPartsCompat>()(weaponId, partRowId, statGraphIndex);
}

void Detour_UHUDMessageWidget_ShowMessage(UHUDMessageWidget* self, u8 msgId, FString* extraText) {
    // Forward untouched first so vanilla alive/priority/visibility checks, audio cues,
    // and by-value FString destruction (`extraText` is callee-freed) execute normally.
    g_HookHudShowMessage.Original<FnHudShowMessage>()(self, msgId, extraText);

    if (!rt::g_Store.SettingsData.SyncHudWeaponToasts || !self
        || !rt::g_FnGetWeaponNameString || !rt::g_FnFStringCopy
        || !rt::g_FnMemoryFree || !rt::g_FnPlayerPlaneClass) {
        return;
    }
    if (msgId != kHudMsg_Weapon1Select && msgId != kHudMsg_GunEmpty && msgId != kHudMsg_MslReloading) {
        return;
    }
    if (self->ActiveWeaponMessageId != msgId
        || !self->ActiveWeaponMessageText.Data
        || self->ActiveWeaponMessageText.ArrayNum <= 1) {
        return;
    }

    APlayerPlane* plane = self->PlayerPlane;
    if (!plane || !IsSafeObject(&plane->Base) || !IsAObject(&plane->Base, rt::g_FnPlayerPlaneClass())) {
        return;
    }
    UWeaponActivator* activator = plane->PlayerWeaponActivator;
    if (!activator || !IsSafeObject(&activator->Base)) {
        return;
    }

    const u8 weaponNumber = (msgId == kHudMsg_GunEmpty) ? 0u : 1u;
    FString slotName{};
    rt::g_FnGetWeaponNameString(activator, &slotName, weaponNumber);
    const std::wstring wpnName = rt::ReadFStringWide(slotName);
    if (slotName.Data) {
        rt::g_FnMemoryFree(slotName.Data);
        slotName.Data = nullptr;
    }

    const std::wstring currentText = rt::ReadFStringWide(self->ActiveWeaponMessageText);
    std::wstring rewritten;
    if (!cfg::TryRewriteHudWeaponToast(msgId, currentText, wpnName, rewritten)) {
        return;
    }

    FString srcFs{};
    srcFs.Data     = const_cast<wchar_t*>(rewritten.c_str());
    srcFs.ArrayNum = static_cast<i32>(rewritten.size() + 1);
    srcFs.ArrayMax = srcFs.ArrayNum;
    rt::g_FnFStringCopy(&self->ActiveWeaponMessageText, &srcFs);

    if (rt::g_Store.SettingsData.VerboseLog) {
        const std::string wpnAscii = cfg::WideToLowerAscii(wpnName.c_str(), static_cast<int>(wpnName.size()));
        ::EnterCriticalSection(&rt::g_Lock);
        rt::LogLine(true, "HUD toast sync: plane=%d msg=0x%02X -> %s",
            plane->PlaneID, static_cast<unsigned>(msgId), wpnAscii.c_str());
        ::LeaveCriticalSection(&rt::g_Lock);
    }
}

void SyncCachedHudWeaponNames(
    UWeaponActivator* self,
    APlayerPlane* ownerPlane,
    i32 selectedSpWeaponIndex,
    i32 effectiveSpwDtWid,
    bool forcedSpwActive)
{
    if (!self || !ownerPlane || !rt::g_FnGetLocMgr || !rt::g_FnFindLocString || !rt::g_FnFStringCopy) {
        return;
    }
    const int mode = rt::g_Store.SettingsData.SyncVanillaHudNames;
    if (mode <= 0 || !self->CachedWeaponNames.Data || self->CachedWeaponNames.ArrayNum <= 0) {
        return;
    }

    const i32 planeId = ownerPlane->PlaneID;
    const i32 activeSkinNo = rt::g_ActiveLoadoutSync ? loadout_sync::GetActiveSkinNo(planeId) : -1;
    const bool spwForced = forcedSpwActive || (self->bUsingForcedMissionSpWeapon != 0);

    UClassBase* slotClasses[3] = {
        self->MachineGunClass,
        self->MainWeaponClass,
        (!spwForced && selectedSpWeaponIndex >= 0 && selectedSpWeaponIndex <= 2)
            ? GetSlotWeaponClass(self, selectedSpWeaponIndex)
            : nullptr
    };

    std::string classNames[3];
    i32 cdoWids[3] = { -1, -1, -1 };
    for (int i = 0; i < 3; ++i) {
        if (i >= self->CachedWeaponNames.ArrayNum || !slotClasses[i]) {
            continue;
        }
        classNames[i] = rt::ReadObjectNameLower(&slotClasses[i]->Base);
        AWeaponBase* cdo = GetOrCreateWeaponCdo(slotClasses[i]);
        if (cdo) {
            cdoWids[i] = static_cast<i32>(cdo->WeaponID);
        }
    }

    std::string targets[3];
    const char* sources[3] = { nullptr, nullptr, nullptr };
    {
        ::EnterCriticalSection(&rt::g_Lock);
        rt::EnsurePwdtIndexLocked(false);
        const std::string planeStrLower = rt::LookupPlaneStringIdLowerLocked(planeId);

        std::string ruleSpw[3], ruleGun, ruleMain;
        rt::g_Store.EvaluateExplicitRuleWeaponIds(planeId, planeStrLower, activeSkinNo, ruleSpw, ruleGun, ruleMain);

        const std::string ruleForHud[3] = {
            ruleGun,
            ruleMain,
            (selectedSpWeaponIndex >= 0 && selectedSpWeaponIndex <= 2) ? ruleSpw[selectedSpWeaponIndex] : std::string()
        };

        for (int i = 0; i < 3; ++i) {
            if (i >= self->CachedWeaponNames.ArrayNum || !slotClasses[i]) {
                continue;
            }
            const bool isSpw = (i == 2);
            targets[i] = cfg::ResolveHudNameOverrideToken(
                mode,
                classNames[i],
                cdoWids[i],
                ruleForHud[i],
                isSpw ? effectiveSpwDtWid : -1,
                isSpw,
                rt::g_Store.ManualAliases,
                rt::g_PwdtIndex,
                &sources[i]);
        }
        ::LeaveCriticalSection(&rt::g_Lock);
    }

    void* locMgr = nullptr;
    static const char* const kSlotLabels[3] = { "GUN", "MSL", "SPW" };
    for (int i = 0; i < 3; ++i) {
        if (targets[i].empty() || i >= self->CachedWeaponNames.ArrayNum) {
            continue;
        }
        if (!locMgr) {
            locMgr = rt::g_FnGetLocMgr();
            if (!locMgr) {
                return;
            }
        }
        std::wstring keyBuf = L"WeaponShort_Name_" + cfg::AsciiToWide(targets[i]);
        FString keyFs{};
        keyFs.Data     = &keyBuf[0];
        keyFs.ArrayNum = static_cast<i32>(keyBuf.size()) + 1;
        keyFs.ArrayMax = keyFs.ArrayNum;

        bool found = false;
        const FString* locRes = rt::g_FnFindLocString(locMgr, 0, &keyFs, &found);
        if (!found || !locRes || !locRes->Data || locRes->ArrayNum <= 1) {
            continue;
        }
        const std::wstring newText = rt::ReadFStringWide(*locRes);
        if (newText.empty() || newText == L"(DUMMY)") {
            continue;
        }
        const std::wstring oldText = rt::ReadFStringWide(self->CachedWeaponNames.Data[i]);
        if (newText == oldText) {
            continue;
        }

        rt::g_FnFStringCopy(&self->CachedWeaponNames.Data[i], locRes);

        const std::string oldUtf8 = rt::WidePathToUtf8(oldText);
        const std::string newUtf8 = rt::WidePathToUtf8(newText);
        ::EnterCriticalSection(&rt::g_Lock);
        rt::LogLine(false, "HUD name sync: plane=%d slot=%s (%s) '%s' -> '%s' (tok=%s via %s)",
            planeId, kSlotLabels[i],
            classNames[i].empty() ? "?" : classNames[i].c_str(),
            oldUtf8.c_str(), newUtf8.c_str(),
            targets[i].c_str(), sources[i] ? sources[i] : "?");
        ::LeaveCriticalSection(&rt::g_Lock);
    }
}

// Scoped restore of AWeaponBase::MaxLoadedCount — independent of WeaponID restore paths.
struct MaxLoadedCountGuard {
    AWeaponBase* cdo;
    i32          saved;
    bool         armed;

    MaxLoadedCountGuard() : cdo(nullptr), saved(0), armed(false) {}

    void Arm(AWeaponBase* target) {
        if (!target) {
            return;
        }
        cdo = target;
        saved = target->MaxLoadedCount;
        target->MaxLoadedCount = INT_MAX;
        armed = true;
    }

    ~MaxLoadedCountGuard() {
        if (armed && cdo) {
            cdo->MaxLoadedCount = saved;
        }
    }

    MaxLoadedCountGuard(const MaxLoadedCountGuard&) = delete;
    MaxLoadedCountGuard& operator=(const MaxLoadedCountGuard&) = delete;
};

void Detour_UWeaponActivator_Initialize(UWeaponActivator* self, i32 selectedSpWeaponIndex) {
    AWeaponBase* touchedCdo = nullptr;
    u8 restoreWeaponId = kWeaponID_None;
    bool bRestoreAfterInit = false;
    APlayerPlane* localPlayerPlane = nullptr;
    bool forcedSpwActive = false;
    i32 effectiveSpwDtWid = -1;
    AWeaponBase* unlimitedCdo = nullptr;
    UClassBase* unlimitedSpwClass = nullptr;
    bool unlimitedEligible = false;

    if (self && self->OwnerPrivate && selectedSpWeaponIndex >= 0 && selectedSpWeaponIndex <= 2
        && rt::g_FnPlayerPlaneClass) {
        if (IsAObject(self->OwnerPrivate, rt::g_FnPlayerPlaneClass())) {
            auto* ownerPlane = reinterpret_cast<APlayerPlane*>(self->OwnerPrivate);
            using IsPlayerControlledFn = bool (*)(APlayerPlane*);
            const bool isPlayer = reinterpret_cast<IsPlayerControlledFn>(
                ownerPlane->Base.VTable[0x6A0 / sizeof(void*)])(ownerPlane);

            if (isPlayer) {
                localPlayerPlane = ownerPlane;
                forcedSpwActive = IsForcedMissionSpWeaponActive(ownerPlane);
            }

            // UnlimitedMaxLoadedCount: player SPW slots only; never GUN/MSL/AI/forced/online MP.
            if (rt::g_ActiveUnlimitedMaxLoadedCount && isPlayer && !forcedSpwActive
                && !IsOnlineMultiplayerWorld(rt::g_GameBase)) {
                UClassBase* spwClass = GetSlotWeaponClass(self, selectedSpWeaponIndex);
                AWeaponBase* cdo = GetOrCreateWeaponCdo(spwClass);
                if (spwClass && cdo) {
                    unlimitedSpwClass = spwClass;
                    unlimitedCdo = cdo;
                    unlimitedEligible = true;
                }
            }

            if (rt::g_ActiveWeaponIdentity && isPlayer && !forcedSpwActive && rt::g_FnGetPlaneSpWeaponID) {
                UClassBase* spwClass = GetSlotWeaponClass(self, selectedSpWeaponIndex);
                AWeaponBase* cdo = GetOrCreateWeaponCdo(spwClass);
                if (spwClass && cdo) {
                    // Calls through LoadoutSync's GetPlaneSpWeaponID detour when EnableLoadoutSync=1,
                    // or stock 0x004F7D40 when EnableLoadoutSync=0 (always invoked outside rt::g_Lock).
                    const i32 dtWeaponId = rt::g_FnGetPlaneSpWeaponID(ownerPlane->PlaneID, selectedSpWeaponIndex);
                    effectiveSpwDtWid = dtWeaponId;

                    ::EnterCriticalSection(&rt::g_Lock);
                    TrySeedPartsTableLocked("WeaponActivator_Initialize");

                    const u8 currentWid = cdo->WeaponID;
                    u8 donorWid = currentWid;
                    auto it = g_CdoOriginMap.find(spwClass);
                    if (IsVanillaOrChildWeaponID(currentWid)) {
                        g_CdoOriginMap[spwClass] = CdoOriginRecord{ currentWid, spwClass->Base.NamePrivate };
                        donorWid = currentWid;
                    } else if (it != g_CdoOriginMap.end() && it->second.ClassNameKey == spwClass->Base.NamePrivate) {
                        donorWid = it->second.OriginalWeaponID;
                    }

                    if (dtWeaponId >= kMinCustomWeaponID && dtWeaponId <= kMaxCustomWeaponID) {
                        const u8 customWid = static_cast<u8>(dtWeaponId);
                        const std::string wstr = rt::LookupWeaponStringIdLowerLocked(dtWeaponId);

                        if (IsPartsTableInitialized()
                            && donorWid < static_cast<u8>(kPartsTableCount)
                            && g_TupleSources[customWid] < TupleSource::IniPinned) {
                            const FPartsWeaponCategoryEntry donorTuple = rt::g_PartsTable[donorWid];
                            rt::g_PartsTable[customWid] = donorTuple;
                            g_TupleSources[customWid]   = TupleSource::LiveCdo;
                            rt::LogLine(true, "Captured parts tuple wid=%u (%s) <- donor=%u : {%u,%u,%u,%u,%u}",
                                static_cast<unsigned>(customWid), wstr.c_str(), static_cast<unsigned>(donorWid),
                                donorTuple.BaseCategory, donorTuple.MissileCategory,
                                donorTuple.BombCategory, donorTuple.LaserCategory, donorTuple.GunBeamCategory);
                        }

                        cdo->WeaponID   = customWid;
                        touchedCdo      = cdo;
                        restoreWeaponId = donorWid;

                        const bool forcedHudOnly = (!wstr.empty() && rt::g_Store.HudOnlyWeapons.count(wstr) != 0);
                        const bool forcedFull    = (!wstr.empty() && rt::g_Store.ForceFullIdentityWeapons.count(wstr) != 0);
                        const bool specialDonor  = cfg::IsSpecialCaseDonorWeaponID(donorWid);
                        bRestoreAfterInit = forcedHudOnly
                            || (rt::g_Store.SettingsData.RestoreSpecialDonorCdoAfterInit && specialDonor && !forcedFull);

                        rt::LogLine(false, "SPW sync: plane=%d slot=%d (%s) CDO=%p donor=%u -> custom=%u mode=%s",
                            ownerPlane->PlaneID, selectedSpWeaponIndex,
                            wstr.empty() ? "?" : wstr.c_str(),
                            static_cast<void*>(cdo),
                            static_cast<unsigned>(donorWid),
                            static_cast<unsigned>(customWid),
                            bRestoreAfterInit ? "init-only (restore CDO after)" : "full-identity");
                    } else if (cdo->WeaponID != donorWid && IsVanillaOrChildWeaponID(donorWid)) {
                        cdo->WeaponID = donorWid;
                        rt::LogLine(false, "SPW restore: plane=%d slot=%d dtWid=%d CDO=%p -> vanilla=%u",
                            ownerPlane->PlaneID, selectedSpWeaponIndex, dtWeaponId,
                            static_cast<void*>(cdo), static_cast<unsigned>(donorWid));
                    }
                    ::LeaveCriticalSection(&rt::g_Lock);
                }
            }
        }
    }

    // Blacklist check under lock (snapshot), then Arm / original / restore without holding the lock.
    // Scoped guard restores MaxLoadedCount immediately after original, independent of WeaponID paths.
    {
        MaxLoadedCountGuard maxLoadedGuard;
        if (unlimitedEligible && unlimitedCdo && unlimitedSpwClass) {
            bool blacklisted = false;
            const std::string className = rt::ReadObjectNameLower(&unlimitedSpwClass->Base);
            const i32 cdoWid = static_cast<i32>(unlimitedCdo->WeaponID);
            ::EnterCriticalSection(&rt::g_Lock);
            rt::EnsurePwdtIndexLocked(false);
            const std::string alias = cfg::AliasFromClassShortName(
                className, rt::g_Store.ManualAliases, rt::g_PwdtIndex, cdoWid);
            blacklisted = cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias(
                    alias, rt::g_Store.UnlimitedMaxLoadedCountBlacklistAliases)
                || cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix(
                    className, rt::g_Store.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes);
            if (!blacklisted) {
                rt::LogLine(true, "UnlimitedMaxLoadedCount: arming CDO=%p slot=%d alias=%s class=%s (saved=%d)",
                    static_cast<void*>(unlimitedCdo), selectedSpWeaponIndex,
                    alias.empty() ? "?" : alias.c_str(),
                    className.empty() ? "?" : className.c_str(),
                    unlimitedCdo->MaxLoadedCount);
            } else {
                rt::LogLine(true, "UnlimitedMaxLoadedCount: blacklist skip CDO=%p slot=%d alias=%s class=%s",
                    static_cast<void*>(unlimitedCdo), selectedSpWeaponIndex,
                    alias.empty() ? "?" : alias.c_str(),
                    className.empty() ? "?" : className.c_str());
            }
            ::LeaveCriticalSection(&rt::g_Lock);
            if (!blacklisted) {
                maxLoadedGuard.Arm(unlimitedCdo);
            }
        }
        g_HookActivatorInit.Original<FnActivatorInit>()(self, selectedSpWeaponIndex);
    }

    if (bRestoreAfterInit && touchedCdo && IsVanillaOrChildWeaponID(restoreWeaponId)) {
        touchedCdo->WeaponID = restoreWeaponId;
        ::EnterCriticalSection(&rt::g_Lock);
        rt::LogLine(true, "Restored CDO=%p WeaponID back to donor=%u after init (HUD & CachedParameters kept custom).",
            static_cast<void*>(touchedCdo), static_cast<unsigned>(restoreWeaponId));
        ::LeaveCriticalSection(&rt::g_Lock);
    }

    if (rt::g_ActiveWeaponIdentity && localPlayerPlane) {
        SyncCachedHudWeaponNames(self, localPlayerPlane, selectedSpWeaponIndex, effectiveSpwDtWid, forcedSpwActive);
    }
}

} // namespace

void TrySeedPartsTableLocked(const char* trigger) {
    if (g_PartsSeeded || !IsPartsTableInitialized() || !rt::g_GameDataManagerPtr) {
        return;
    }
    const UGameDataManager* mgr = *rt::g_GameDataManagerPtr;
    if (!mgr || !mgr->PlayerWeaponMap.Data || mgr->PlayerWeaponMap.ArrayNum <= 0) {
        return;
    }

    const FPlayerWeaponMap& map = mgr->PlayerWeaponMap;
    int iniCount    = 0;
    int heurCount   = 0;
    int skippedHigh = 0;

    for (i32 i = 0; i < map.ArrayNum; ++i) {
        if (!map.AllocationFlags.IsAllocated(i)) {
            continue;
        }
        const FPlayerWeaponDataTable* row = map.Data[i].Value;
        if (!row) {
            continue;
        }
        const i32 wid = row->WeaponID;
        if (wid >= 101 && wid <= 104) {
            ++skippedHigh;
            continue;
        }
        if (wid < kMinCustomWeaponID || wid > kMaxCustomWeaponID) {
            continue;
        }

        const std::string wstr = (row->WeaponStringID.Data && row->WeaponStringID.ArrayNum > 0)
            ? cfg::WideToLowerAscii(row->WeaponStringID.Data, row->WeaponStringID.ArrayNum)
            : std::string();

        auto it = rt::g_Store.DonorPartsOverrides.find(wstr);
        if (it != rt::g_Store.DonorPartsOverrides.end()) {
            rt::g_PartsTable[wid] = it->second;
            g_TupleSources[wid]   = TupleSource::IniPinned;
            ++iniCount;
            rt::LogLine(true, "  [seed:ini]  wid=%d (%s) -> {%u,%u,%u,%u,%u}",
                wid, wstr.c_str(),
                it->second.BaseCategory, it->second.MissileCategory,
                it->second.BombCategory, it->second.LaserCategory, it->second.GunBeamCategory);
            continue;
        }

        if (rt::g_Store.SettingsData.SeedHangarPartsFromDurability && g_TupleSources[wid] < TupleSource::LiveCdo) {
            FPartsWeaponCategoryEntry inferred{};
            if (cfg::InferTupleFromDurabilityCategory(row->WeaponDurabilityCategory, inferred)) {
                rt::g_PartsTable[wid] = inferred;
                g_TupleSources[wid]   = TupleSource::Heuristic;
                ++heurCount;
                rt::LogLine(true, "  [seed:dur]  wid=%d (%s, durCat=%u) -> {%u,%u,%u,%u,%u}",
                    wid, wstr.c_str(), static_cast<unsigned>(row->WeaponDurabilityCategory),
                    inferred.BaseCategory, inferred.MissileCategory,
                    inferred.BombCategory, inferred.LaserCategory, inferred.GunBeamCategory);
            }
        }
    }

    g_PartsSeeded = true;
    rt::LogLine(false, "Seeded g_PartsWeaponCategoryTable[35..99] via %s (ini=%d, durability=%d, skipped_101_104=%d).",
        trigger, iniCount, heurCount, skippedHigh);
}

bool IsPartsSeededLocked() {
    return g_PartsSeeded;
}

void OnDataTablesReloadedLocked() {
    g_PartsSeeded = false;
    std::memset(g_TupleSources, 0, sizeof(g_TupleSources));
    TrySeedPartsTableLocked("LoadDataTables");
}

void OnConfigReloadedLocked() {
    g_PartsSeeded = false;
    for (int i = kMinCustomWeaponID; i <= kMaxCustomWeaponID; ++i) {
        if (g_TupleSources[i] == TupleSource::IniPinned || g_TupleSources[i] == TupleSource::Heuristic) {
            g_TupleSources[i] = TupleSource::None;
        }
    }
    TrySeedPartsTableLocked("Reload");
}

int InstallActivatorInitHookLocked() {
    std::uint8_t* base = rt::g_GameBase;
    const bool okInit = g_HookActivatorInit.Install(
        rt::g_Pool, base + rva::UWeaponActivator_Initialize,
        reinterpret_cast<void*>(&Detour_UWeaponActivator_Initialize),
        kPrologue_UWeaponActivator_Initialize, sizeof(kPrologue_UWeaponActivator_Initialize));
    if (!okInit) {
        rt::LogLine(false, "ERROR: UnlimitedMaxLoadedCount hook install failed (UWeaponActivator_Initialize).");
        return -1;
    }
    rt::LogLine(false,
        "Installed UnlimitedMaxLoadedCount (1 hook): UWeaponActivator_Initialize (0x%08X).",
        rva::UWeaponActivator_Initialize);
    return 1;
}

int InstallHooksLocked() {
    std::uint8_t* base = rt::g_GameBase;

    const bool okInit = g_HookActivatorInit.Install(
        rt::g_Pool, base + rva::UWeaponActivator_Initialize,
        reinterpret_cast<void*>(&Detour_UWeaponActivator_Initialize),
        kPrologue_UWeaponActivator_Initialize, sizeof(kPrologue_UWeaponActivator_Initialize));

    const bool okHangar = g_HookHangarPartsCompat.Install(
        rt::g_Pool, base + rva::Parts_CheckHangarWeaponCompatibility,
        reinterpret_cast<void*>(&Detour_Parts_CheckHangarWeaponCompatibility),
        kPrologue_Parts_CheckHangarWeaponCompatibility, sizeof(kPrologue_Parts_CheckHangarWeaponCompatibility));

    const bool okToast = g_HookHudShowMessage.Install(
        rt::g_Pool, base + rva::UHUDMessageWidget_ShowMessage,
        reinterpret_cast<void*>(&Detour_UHUDMessageWidget_ShowMessage),
        kPrologue_UHUDMessageWidget_ShowMessage, sizeof(kPrologue_UHUDMessageWidget_ShowMessage));

    if (!okInit || !okHangar || !okToast) {
        rt::LogLine(false,
            "ERROR: WeaponIdentity hook install failed (ActivatorInit=%d HangarCompat=%d HudShowMsg=%d).",
            okInit ? 1 : 0, okHangar ? 1 : 0, okToast ? 1 : 0);
        return -1;
    }

    rt::LogLine(false,
        "Installed WeaponIdentity (3 hooks): UWeaponActivator_Initialize (0x%08X), Parts_CheckHangarWeaponCompatibility (0x%08X), UHUDMessageWidget_ShowMessage (0x%08X).",
        rva::UWeaponActivator_Initialize,
        rva::Parts_CheckHangarWeaponCompatibility,
        rva::UHUDMessageWidget_ShowMessage);
    return 3;
}

void RemoveHooksLocked() {
    g_HookHudShowMessage.Remove();
    g_HookHangarPartsCompat.Remove();
    g_HookActivatorInit.Remove();
}

void ShutdownLocked() {
    RemoveHooksLocked();
    g_CdoOriginMap.clear();
    g_PartsSeeded = false;
    std::memset(g_TupleSources, 0, sizeof(g_TupleSources));
}

} // namespace weapon_identity
