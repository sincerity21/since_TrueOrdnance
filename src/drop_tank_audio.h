#pragma once

// FixDropTankGunSound (1 hook, gated by [Modules] FixDropTankGunSound):
//   - UWeaponActivator notify/activate (0x00884B80): when the activated weapon's class
//     matches APlayerPlane::DropTankWeaponClass and is not WID_droptank, suppress the
//     sticky GUN continuous-fire loop that DropTank alt-weapons (IEWS/ECM/etc.) trigger.

namespace drop_tank_audio {

int  InstallHooksLocked(); // Returns 1 on success, -1 on failure.
void RemoveHooksLocked();
void ShutdownLocked();

} // namespace drop_tank_audio
