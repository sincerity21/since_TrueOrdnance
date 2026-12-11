# FixDropTankGunSound

## Problem

`APlayerPlane::DropTankWeaponClass` is the stock F/A-18E TGM hold-ChangeWeapon drop-tank path. Addon authors reuse it for once-use or reusable alt weapons (IEWS, ECM, etc.).

When the activated payload is **not** `WID_droptank (0x68)`, stock `FUN_00884B80` (`0x00884B80`) still calls continuous-fire start (`FUN_008856B0`) using the weapon’s `WeaponNumber` (`+0x3F8`). DropTank-spawned alt weapons often have `WeaponNumber == 0` (GUN), so the plane’s **GUN** loop starts and sets activator `ContinuousFireActiveFlags` (`+0x428`) without ever setting `MachineGunPressed` (`+0x2A4`). `MachineGunReleased` therefore never posts the stop event until the player fires and releases GUN for real.

## Fix

Module `[Modules] FixDropTankGunSound` (default **1**, restart-gated) installs one detour on `0x00884B80`.

When the activated weapon’s `ClassPrivate` matches `OwnerPlane->DropTankWeaponClass` and `WeaponID != WID_droptank`, the detour calls the original notify **unmodified**, then heals sticky GUN continuous-fire state: if activator `+0x428` is set without `MachineGunPressed` (`+0x2A4`), it briefly sets the pressed flag and calls stock `MachineGunReleased` (`0x00883F80`) so the stop event posts and `+0x428` clears.

**Not used:** spoofing `WeaponID` to `0x68` (stock’s `WID_droptank` branch `je`s straight to the function epilogue, skipping IEWS/ECM registration after the audio site) or spoofing `WeaponNumber` (wrong channel; unnecessary once heal runs). Hook prologue must be **16 bytes** (full `mov rdi, rcx`); a 15-byte steal splits that insn and causes `EXCEPTION_ILLEGAL_INSTRUCTION`.

Real `plwp_droptank` payloads are unchanged (stock `0x68` skip). Real GUN fire is unchanged (does not match `DropTankWeaponClass`).

## Hook count

+1 when the module is on. With default modules (Loadout Sync + Identity + Fix) → **16** hooks.
