# FixDropTankGunSound

## Problem

`APlayerPlane::DropTankWeaponClass` is the stock F/A-18E TGM hold-ChangeWeapon drop-tank path. Addon authors reuse it for once-use or reusable alt weapons (IEWS, ECM, etc.).

When the activated payload is **not** `WID_droptank (0x68)`, stock `FUN_00884B80` (`0x00884B80`) still calls continuous-fire start (`FUN_008856B0`) using the weapon’s `WeaponNumber` (`+0x3F8`). DropTank-spawned alt weapons often have `WeaponNumber == 0` (GUN), so the plane’s **GUN** loop starts and sets activator `ContinuousFireActiveFlags` (`+0x428`) without ever setting `MachineGunPressed` (`+0x2A4`). `MachineGunReleased` therefore never posts the stop event until the player fires and releases GUN for real.

## Fix

Module `[Modules] FixDropTankGunSound` (default **1**, restart-gated) installs one detour on `0x00884B80`.

When the activated weapon’s `ClassPrivate` matches `OwnerPlane->DropTankWeaponClass` and `WeaponID != WID_droptank`, the detour temporarily sets `WeaponNumber` to **MSL (1)** for the original call. `FUN_008856B0` only starts continuous audio for GUN (0) or SPW (2), so the sticky GUN loop is skipped while the rest of the notify/register path still runs with the real `WeaponID`.

**Not used:** spoofing `WeaponID` to `0x68` for the whole call — that takes the stock early-out and would also skip IEWS/ECM registration after the audio site.

Real `plwp_droptank` payloads are unchanged (stock `0x68` skip). Real GUN fire is unchanged (does not match `DropTankWeaponClass`).

## Hook count

+1 when the module is on. With default modules (Loadout Sync + Identity + Fix) → **16** hooks.
