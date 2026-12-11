#include "drop_tank_audio.h"

#include "runtime.h"

namespace drop_tank_audio {
namespace {

using namespace ac7;

hook::Detour g_HookNotifyWeaponActivate;

using FnNotifyWeaponActivate = void (*)(UWeaponActivator* activator, AWeaponBase* weapon, void* third);
using FnMachineGunReleased   = void (*)(UWeaponActivator* activator);

// UWeaponActivator continuous-fire / MG hold flags (verified @ MachineGunReleased 0x00883F80,
// continuous-fire start 0x008856B0).
static constexpr std::size_t kActivator_MachineGunPressed      = 0x2A4;
static constexpr std::size_t kActivator_ContinuousFireGunActive = 0x428;

bool ShouldHealDropTankGunAudio(UWeaponActivator* activator, AWeaponBase* weapon) {
    if (!rt::g_ActiveFixDropTankGunSound || !activator || !weapon) {
        return false;
    }
    if (!IsSafeObject(&activator->Base) || !IsSafeObject(&weapon->Base)) {
        return false;
    }
    if (weapon->WeaponID == kWeaponID_DropTank) {
        return false;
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

void HealStickyGunContinuousAudio(UWeaponActivator* activator) {
    if (!activator || !rt::g_GameBase) {
        return;
    }
    auto* bytes = reinterpret_cast<u8*>(activator);
    const u8 cont = bytes[kActivator_ContinuousFireGunActive];
    const u8 pressed = bytes[kActivator_MachineGunPressed];
    if (!cont || pressed) {
        return;
    }
    // Stock notify starts GUN continuous-fire for DropTank alt-weapons (WeaponNumber==0).
    // WID=0x68 spoof is unsafe (je skips straight to epilogue / IEWS registration).
    // Heal: briefly set pressed and call MachineGunReleased to post stop + clear +0x428.
    bytes[kActivator_MachineGunPressed] = 1;
    reinterpret_cast<FnMachineGunReleased>(rt::g_GameBase + 0x00883F80u)(activator);
}

void Detour_NotifyWeaponActivate(UWeaponActivator* activator, AWeaponBase* weapon, void* third) {
    const auto orig = g_HookNotifyWeaponActivate.Original<FnNotifyWeaponActivate>();
    const bool heal = ShouldHealDropTankGunAudio(activator, weapon);

    orig(activator, weapon, third);

    if (heal) {
        HealStickyGunContinuousAudio(activator);
        if (rt::g_Store.SettingsData.VerboseLog) {
            ::EnterCriticalSection(&rt::g_Lock);
            rt::LogLine(true,
                "FixDropTankGunSound: healed sticky GUN continuous-fire after DropTankWeaponClass activate (wid=%u wnum=%u)",
                weapon ? static_cast<unsigned>(weapon->WeaponID) : 0u,
                weapon ? static_cast<unsigned>(weapon->WeaponNumber) : 0u);
            ::LeaveCriticalSection(&rt::g_Lock);
        }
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
