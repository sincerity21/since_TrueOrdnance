#include "drop_tank_audio.h"

#include "runtime.h"

namespace drop_tank_audio {
namespace {

using namespace ac7;

hook::Detour g_HookNotifyWeaponActivate;

using FnNotifyWeaponActivate = void (*)(UWeaponActivator* activator, AWeaponBase* weapon, void* third);

// Stock 0x00884B80 skips continuous-fire audio only when WeaponID == WID_droptank.
// Spoofing WeaponID for the whole call would also skip IEWS/ECM registration that
// runs after the audio call. Instead, temporarily set WeaponNumber to MSL (1) so
// FUN_008856B0 no-ops continuous start (only 0=GUN and 2=SPW post sounds) while
// the rest of the notify path still runs with the real WeaponID.
bool ShouldSuppressDropTankGunAudio(UWeaponActivator* activator, AWeaponBase* weapon) {
    if (!rt::g_ActiveFixDropTankGunSound || !activator || !weapon) {
        return false;
    }
    if (!IsSafeObject(&activator->Base) || !IsSafeObject(&weapon->Base)) {
        return false;
    }
    if (weapon->WeaponID == kWeaponID_DropTank) {
        return false; // stock skip already handles real drop tanks
    }
    APlayerPlane* plane = activator->OwnerPlane;
    if (!plane || !IsSafeObject(&plane->Base)) {
        if (activator->OwnerPrivate && IsSafeObject(activator->OwnerPrivate)
            && rt::g_FnPlayerPlaneClass
            && IsAObject(activator->OwnerPrivate, rt::g_FnPlayerPlaneClass())) {
            plane = reinterpret_cast<APlayerPlane*>(activator->OwnerPrivate);
        } else {
            return false;
        }
    }
    UClassBase* dropClass = plane->DropTankWeaponClass;
    if (!dropClass || !weapon->Base.ClassPrivate) {
        return false;
    }
    return weapon->Base.ClassPrivate == static_cast<UStructBase*>(dropClass);
}

void Detour_NotifyWeaponActivate(UWeaponActivator* activator, AWeaponBase* weapon, void* third) {
    const auto orig = g_HookNotifyWeaponActivate.Original<FnNotifyWeaponActivate>();
    if (!ShouldSuppressDropTankGunAudio(activator, weapon)) {
        orig(activator, weapon, third);
        return;
    }

    const u8 savedNumber = weapon->WeaponNumber;
    weapon->WeaponNumber = kWeaponNumber_Msl; // neither GUN(0) nor SPW(2) continuous channel
    orig(activator, weapon, third);
    weapon->WeaponNumber = savedNumber;

    if (rt::g_Store.SettingsData.VerboseLog) {
        ::EnterCriticalSection(&rt::g_Lock);
        rt::LogLine(true,
            "FixDropTankGunSound: suppressed continuous-fire start for DropTankWeaponClass payload (wid=%u, restored WeaponNumber=%u)",
            static_cast<unsigned>(weapon->WeaponID),
            static_cast<unsigned>(savedNumber));
        ::LeaveCriticalSection(&rt::g_Lock);
    }
}

} // namespace

int InstallHooksLocked() {
    std::uint8_t* base = rt::g_GameBase;
    const bool ok = g_HookNotifyWeaponActivate.Install(
        rt::g_Pool,
        base + rva::UWeaponActivator_NotifyWeaponActivate,
        reinterpret_cast<void*>(&Detour_NotifyWeaponActivate),
        kPrologue_UWeaponActivator_NotifyWeaponActivate,
        sizeof(kPrologue_UWeaponActivator_NotifyWeaponActivate));
    if (!ok) {
        rt::LogLine(false,
            "ERROR: FixDropTankGunSound hook install failed (NotifyWeaponActivate 0x%08X).",
            rva::UWeaponActivator_NotifyWeaponActivate);
        return -1;
    }
    rt::LogLine(false,
        "Installed FixDropTankGunSound (1 hook): UWeaponActivator_NotifyWeaponActivate (0x%08X).",
        rva::UWeaponActivator_NotifyWeaponActivate);
    return 1;
}

void RemoveHooksLocked() {
    g_HookNotifyWeaponActivate.Remove();
}

void ShutdownLocked() {
    RemoveHooksLocked();
}

} // namespace drop_tank_audio
