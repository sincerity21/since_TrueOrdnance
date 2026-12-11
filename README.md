# TrueOrdnance (`since_TrueOrdnance`) — Runtime Loadout & Custom Weapon Identity

Self-contained Win64 C++ runtime mod (with thin UE4SS v3 Lua shim) for *Ace Combat 7: Skies Unknown* (Steam build `2022-11-02T13:45:50Z`, PDB GUID `BFEE1AE9FC774087834E9CCE6D7D07CA-1`).

**TrueOrdnance** unifies **AutoSpw** ([Nexus Mods #3799](https://www.nexusmods.com/acecombat7skiesunknown/mods/3799)) and **CustomSPW** into a single `KERNEL32.dll`-only hook DLL (up to `15` hooks total, zero `UE4SS.dll` / `lua*.lib` ABI coupling) that keeps **Hangar, Aircraft/VR Viewer, Upgrade Parts, Mission Sorties, HUD labels, and Weapon Toasts** synchronized to every aircraft's true `GUN`, `MSL`, and `SPW` — vanilla or custom (`WeaponID` `35..99`), per-plane or per-skin — with **zero offline `.pak` scanning**, **zero `.uasset` enum edits**, and **zero live `UDataTable` mutation**.

---

## Features

### 1. Loadout Sync (`EnableLoadoutSync = 1`, `11` hooks)
- **Event-driven spawn discovery (`0x00488F40`):** Hooks `AHangarManager::SpawnLoadedPlayerPlane` directly, reading `PlaneID`, `SkinNo`, `UNimbusGameInstance*`, and `LoadedPlayerPlane` atomically when async streaming completes (zero polling, never scans mid-mission).
- **Non-destructive shadow `PPDT` overrides (`0x004F7A10`, `0x004F7D40`, `0x004F7E20`):** Returns stable per-`(planeId, activeSkinNo)` shadow `FPlayerPlaneDataTable` structs for per-skin SPW swaps and per-plane / per-skin ammo overrides without overwriting live `UDataTable` memory.
- **Save-data & DLC validation safe:** Detects `SaveData_UnlockSpecialWeapon` (`0x003CB9C0`) and `UDlcManager` validation ranges (`0x004EF3B0`, `0x004F0050`, `0x004F0B05`) via `_ReturnAddress()` plus a per-thread TLS guard, returning unmodified stock rows so skin swaps never corrupt unlocks or reset owned Aircraft Sets.
- **Instant Hangar & Aircraft Viewer UI refresh (`0x006EC540`, `0x006EC5C0`):** Flags `bDirty` (`+0x5C`) on both the Hangar summary widget and its Aircraft Viewer / Tree twin on the exact frame selection changes or streaming finishes (`0x003CFDD0`, `0x00924E50`).
- **`GUN` & `MSL` label + `MSL` ammo preview sync (`0x00500A60`, `0x007AD010`, `0x0084DC40`):** Reads `UWeaponActivator::MachineGunClass` (`+0x120`) and `MainWeaponClass` (`+0x130`) on spawn so non-default standard missiles and guns (e.g. `MSTM` on `qh66`, `GUN` on `m15b`, `PLSL` without `GunCaliber == 4`) display their real localized labels across Hangar, Aircraft Viewer/Tree, and VR Viewer (falling back cleanly to the vanilla key if unlocalized — never prints `(DUMMY)`), and preview `WeaponsMSSL` ammo against the real `WeaponID`.
- **Exact base-pawn preservation:** Uses `GetPlaneSkinRows` (`0x004F7B70`), super-class CDO comparison (handling underscores like `f15_mtd` and `s<digits>` codes like `s44`/`s32`/`s75`), and cached base slots to keep authored `PPDT` / custom `PWDT` strings intact on base skins by default (`DetectBaseSkinSwaps = 0`; set `= 1` for whole-plane vanilla swap mods).
- **Persistent frame-0 cache (`TrueOrdnance_cache.ini`):** Stores `[BaseSlots]`, `[Discovered]`, and non-default `[DiscoveredAux]` entries across launches and auto-cleans stale entries when mods change.
- **Full config compatibility:** Per-field layering (`All` → `SkinSlot`), case-insensitive alphabetical load order (`~` sorts after `z`), native `*.ini` and legacy AutoSpw v1 `*.lua` packs enumerated via Win32 `FindFirstFileW` (no `cmd.exe` popup).

### 2. Custom Weapon Identity & HUD (`EnableCustomWeaponIdentity = 1`, `3` hooks)
- **Mission SPW CDO sync (`0x00882E40`):** On `UWeaponActivator::Initialize` for player-controlled aircraft (skipped when a mission forces a special weapon such as `WID_tgtp`), resolves the effective `PPDT::SpWeaponID{1..3}` (including per-skin overrides from Loadout Sync). For `35 <= customWid <= 99`, copies the Blueprint CDO's original 5-byte donor tuple into `g_PartsWeaponCategoryTable[customWid]` (`0x03A6E7F0`) and assigns `cdo->WeaponID = customWid`, giving HUD names, upgrade parts, multiplayer `*_MP` `PWDT` rows, durability scaling, threat icons, and online shot-down feeds true custom identity.
- **Safe donor handling:** Standard AAMs, AGMs (incl. `LACM` → `TRNT`), `MPBM`/`MSTM`, and standard bombs use **full identity**. Special-case donors with hardcoded runtime checks (`admm`, `eml`, `tls`, `faeb`, `uav`, `ecm`, `pgun`, `rkt`, `grkt`, `mg`, `mgp`) restore their donor CDO `WeaponID` after init by default (`RestoreSpecialDonorCdoAfterInit = 1`) while retaining custom HUD names and `CachedParameters`. Switching back to a vanilla weapon sharing the same Blueprint automatically restores its donor ID.
- **Hangar upgrade-parts seeding & OOB guard (`0x0084E8D0`):** Seeds `g_PartsWeaponCategoryTable[35..99]` in priority order: explicit `[DonorParts]` INI entries → live Blueprint CDO capture on sortie → optional `PWDT::WeaponDurabilityCategory` heuristic. Blocks the vanilla out-of-bounds read when `WeaponID >= 102` (`FixHangarPartsOob = 1`).
- **HUD weapon toast sync (`0x00495880`):** Hooks `UHUDMessageWidget::ShowMessage` after vanilla alive/priority/visibility/audio checks and replaces hardcoded ASCII tokens inside `ActiveWeaponMessageText` (`+0x3F0`) using `UWeaponActivator::GetWeaponNameString` (`0x00882750`):
  - `0x2B` (`{HudAttack_Name_Wpn}1 MSL`) → e.g. `WEAPON1 MSTM`, `WEAPON1 GUN`
  - `0x2E` (`MSL {HudAttack_Name_Reloading}`) → e.g. `MSTM RELOADING`, `GUN RELOADING`
  - `0x2D` (`GUN {HudAttack_Name_Empty}`) → e.g. `PLSL EMPTY`
  Leaves localized surrounding text across all languages and the underlying `Messages[]` templates unmutated (safe across MP respawns / aircraft swaps).
- **In-mission HUD weapon name sync (`SyncVanillaHudNames`, zero extra hooks):** After `UWeaponActivator::Initialize` populates `CachedWeaponNames[0..2]` (`+0x430`), optionally updates the cached HUD short label via `LocalizedTextManager_FindString` (`tableIndex = 0`, skipping missing/`(DUMMY)` entries and `tgtp`) **without** altering Blueprint CDO `WeaponID`s, firing logic, reticles, or damage. `0` = off; `1` (**default**) = explicit `[Aliases]` / `aliases_manual.lua` or INI/Lua rule overrides (`SpWeaponID1..3`, `GunWeaponID`, `MainWeaponID`); `2` = explicit plus automatic non-stock addon `PPDT` vanilla mismatch on SPW (e.g. `plwp_gplsl_crvs` on a `WID_mgp` donor showing `PLSL` instead of `MGP`, while skipping stock `plwp_<donor>_*` swap mods).

### 3. Shared DataTable Reload (`0x004F7FB0`, `1` hook)
- Installed whenever `EnableLoadoutSync` or `EnableCustomWeaponIdentity` is `1` (not for UnlimitedMaxLoadedCount alone). On `UGameDataManager::LoadDataTables`, rebuilds the shared live `PwdtIndex`, retires stale shadow `PPDT` rows, and re-seeds `g_PartsWeaponCategoryTable[35..99]`.

### 4. UnlimitedMaxLoadedCount (`UnlimitedMaxLoadedCount = 1`, opt-in, OFF by default)
- Shares `UWeaponActivator::Initialize` (`0x00882E40`): for every selected player SPW slot (`0..2`), temporarily writes `INT_MAX` to the SPW CDO `MaxLoadedCount` (`+0x44C`) before the original call and restores it immediately after (scoped guard). Native group clamp at `group+0x10` stays; ammo / `SpWeaponLoadCount` are untouched.
- Stands down for GUN/MSL, forced mission weapons, AI, online multiplayer (`UWorld::NetDriver != nullptr`), and blacklist hits (`[UnlimitedMaxLoadedCountBlacklistAliases]` / `[UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes]`).
- Hook counts: Unlimited alone = `1`; Loadout Sync + Unlimited = `13`; Custom Identity + Unlimited = still `4`; all modules = still `15`.

---

## Installation (UE4SS v3)

Requires the [UE4SS custom build for Ace Combat 7 (Nexus Mods #2474)](https://www.nexusmods.com/acecombat7skiesunknown/mods/2474).

> **Upgrading from standalone `AutoSpw` and/or `CustomSPW`:** Disable or remove both standalone mod folders from `ue4ss\Mods\` before enabling `TrueOrdnance`. If `AutoSpw.dll` or `CustomSPW.dll` is already loaded, `TrueOrdnance` detects it and aborts cleanly without patching any game code.

1. Build from source (or extract a release archive) and copy `TrueOrdnance\` into your game's UE4SS `Mods` folder:
   ```text
   <SteamLibrary>\steamapps\common\ACE COMBAT 7\ue4ss\Mods\TrueOrdnance\
     enabled.txt
     TrueOrdnance.dll
     TrueOrdnance.ini
     configs\
       ... (optional native .ini packs; per_skin\ supported)
     Scripts\
       main.lua
       settings.lua
       aliases_manual.lua
       configs\
         ... (drop native .ini and/or legacy AutoSpw v1 .lua packs here)
   ```
   *(Keep your existing `dwmapi.dll` untouched.)*
2. Launch the game and inspect `ue4ss\Mods\TrueOrdnance\TrueOrdnance.log` (opened with `_SH_DENYWR` shared read access so you can tail it live while AC7 runs):
   - Expect `=== TrueOrdnance v1.2.2 active (16 hooks installed) ===` when Loadout Sync + Custom Weapon Identity + FixDropTankGunSound (default on) are enabled (`13` with only Loadout Sync + Fix, `5` with only Identity + Fix, `1` with only `FixDropTankGunSound = 1`, `1` with only `UnlimitedMaxLoadedCount = 1`, `0` if all modules are `0`).

### Migrating Configs from `AutoSpw` + `CustomSPW`
- Copy any drop-in rule packs from `AutoSpw\configs\` / `AutoSpw\Scripts\configs\` (`.ini` and legacy `.lua`) into `TrueOrdnance\configs\` / `TrueOrdnance\Scripts\configs\`.
- Copy any `[Aliases]` entries from `AutoSpw.ini` (or `Scripts\aliases_manual.lua`) into `TrueOrdnance.ini`.
- Copy any `[DonorParts]`, `[HudOnly]`, and `[FullIdentity]` entries from `CustomSPW.ini` into `TrueOrdnance.ini`.
- No need to copy `AutoSpw_cache.ini` — `TrueOrdnance_cache.ini` populates automatically on first hangar preview.

---

## Configuration (`TrueOrdnance.ini`)

- **`[Modules]` (startup-gated — restart AC7 to apply changes):**
  - `EnableLoadoutSync = 1` (`0` leaves all 11 Hangar/Viewer/shadow-`PPDT` functions completely unpatched)
  - `EnableCustomWeaponIdentity = 1` (`0` leaves all 3 mission/parts/toast functions completely unpatched)
  - `UnlimitedMaxLoadedCount = 0` (opt-in SPW load-window raise; see `docs/unlimited-max-loaded-count.md`)
  - `FixDropTankGunSound = 1` (default on; after DropTank alt-weapon activate, heals sticky GUN continuous-fire via stock `MachineGunReleased`; see `docs/drop-tank-gun-sound.md`)
- **`[General]` (live-reloadable via `trueordnance_reload`):** `VerboseLog`, `AlwaysAutoSync`, `DetectBaseSkinSwaps`, `SyncMainWeaponLabel`, `SyncGunWeaponLabel`, `SyncMainWeaponAmmoPreview`, `SyncViewerLabels`, `ScanOnly`, `UseDiskCache`, `BypassSaveDlcValidation`, `AutoRefreshHangarUI`, `SeedHangarPartsFromDurability`, `FixHangarPartsOob`, `RestoreSpecialDonorCdoAfterInit`, `SyncHudWeaponToasts`, `SyncVanillaHudNames`.
- **`[Aliases]`**, **`[DonorParts]`**, **`[HudOnly]`**, **`[FullIdentity]`** — optional overrides documented inline inside `TrueOrdnance.ini`.

### Native `.ini` Rule Example (`configs/*.ini` or `Scripts/configs/*.ini`)
```ini
; Either PlaneStringID (`f22a`) OR numeric PlaneID (`110`) works.
; SkinSlot supports `All`, single (`12`), list (`2, 3, 12`), or range (`2-12`).
[f22a : 12]
Name = F-22A Skin 12 custom loadout
SpWeaponID1 = sod
SpWeaponID2 = lacm
SpWeaponLoadCount1 = 18
SpWeaponLoadCount2 = 15
SpWeaponLoadCount3 = 76
; Optional Hangar / Viewer label overrides (also accepted as `GunID` / `MainID` in .ini and .lua):
; GunWeaponID = pgun
; MainWeaponID = mstm
```

### Console Commands (UE4SS Console)
- `trueordnance_reload` — re-imports legacy `.lua` packs, reloads `TrueOrdnance.ini` and all `*.ini` configs, re-seeds `[35..99]`, and refreshes hangar UI immediately (logs a note if `[Modules]` changed since launch).
- `trueordnance_clearcache` — clears and removes `TrueOrdnance_cache.ini` so skins re-scan on next hangar preview.

---

## Resolve Priority (Per SPW Slot)
1. Hard config override (`SpWeaponID1..3` from matching `SkinSlot`, then `All` rule).
2. Base-pawn preserve (`base_keep` when a skin slot matches the base plane's `WeaponClass`; on Skin 1 / base-reference skins, preserves authored `PPDT` unconditionally when `DetectBaseSkinSwaps = 0`, or preserves custom `35..99` / matching CDO `WeaponID` / unloaded CDO when `DetectBaseSkinSwaps = 1`).
3. Manual `[Aliases]` longest prefix (`TrueOrdnance.ini` + `Scripts\aliases_manual.lua`).
4. Live `PlayerWeaponDataTable` longest-prefix match for **custom `WeaponID`s (`35..99`)**.
5. Live Blueprint CDO `EWeaponID` (`+0x3B0`) → `PWDT` `WeaponStringID`.
6. Live `PlayerWeaponDataTable` longest-prefix match for **vanilla `WeaponID`s (`0..34`)** (fallback when CDO is unloaded).
7. Stock `PPDT` fallback.

## DataTable & Upgrade-Parts Notes
- Keep custom `PWDT::WeaponID` values strictly in **`35..99`** (avoid `101..103` child sub-munition IDs and `>= 102` vanilla OOB reads).
- Ensure `WeaponShort_Name_<id>`, `Weapon_Name_<id>`, and `Weapon_Description_<id>` exist in `.locres`, plus valid `PWDT::WeaponDurabilityCategory` and `*_MP` fields if used in multiplayer.
- `SOD` is classified as a **Bomb** (`{6,0,6,0,0}`) internally. Custom `PLSL`, `TLS`, `PGUN`, and ambiguous `WeaponDurabilityCategory` rows (`0, 1, 4, 9, 11–13`) show blank weapon-specific part graphs until first sortie unless pinned in `[DonorParts]`. Custom `GRKT` starts as `RKT` until first sortie unless pinned.
- Sub-munition child CDOs (`uav_plsl = 101`, `sod_child = 102`, `sffs_child = 103`) are left untouched.

---

## Building from Source

Requires MSVC x64 `cl.exe` (VS 2015 / `v140` layout expected by default in `build.bat`) and Windows 10 SDK (tested with `10.0.22621.0`). Compiles with `/O2 /MT /W4 /WX` (static CRT, imports **only `KERNEL32.dll`**) and runs `tests\test_core.cpp`.

```bat
build.bat
```

Output is staged to `dist\TrueOrdnance\` (gitignored). To also run offline PE GUID, 15-prologue, and 3-relocation-target verification against a local unpacked reference image, pass its path as an argument or set `AC7_IMAGE_BIN`:

```bat
build.bat path\to\reference_image.bin
```

## Exports (`src/TrueOrdnance.def`)
- `luaopen_TrueOrdnance(void*)` — ABI-neutral Lua entry point (calls `TrueOrdnance_Init()`, returns `0` without touching `lua_State*`).
- `lua_TrueOrdnance_Reload(void*)` / `lua_TrueOrdnance_ClearCache(void*)` / `lua_TrueOrdnance_ListLuaConfigs(void*)`.
- `TrueOrdnance_Init()` / `TrueOrdnance_Shutdown()` / `TrueOrdnance_Reload()` / `TrueOrdnance_ClearCache()` / `TrueOrdnance_ListLuaConfigs()` / `TrueOrdnance_GetStatus()`.

---

## AI Usage & Collaboration

This project and its predecessors were developed with AI assistance:
- **TrueOrdnance (`v1.1.1`), AutoSpw v2, and CustomSPW:** Developed in collaboration with **Antigravity (Google DeepMind)** — assisted with clean-room static analysis of *Ace Combat 7*'s `EWeaponID`, `AHangarManager`, `FSkinDataTable`, `UGameDataManager`, `UHangarStatusWidget`, `UWeaponActivator`, `UPartsManager`, and `UHUDMessageWidget` code paths, modular C++ / trampoline implementation (`src/`), thin Lua compatibility shim (`Scripts/main.lua`), offline tests (`tests/test_core.cpp`), and documentation. Because the AI assistant does not have a GitHub user account and cannot be added as a repository collaborator, collaboration is attributed here and via `Co-Authored-By:` trailers in commit history.
- **TrueOrdnance v1.1.1:** **Grok 4.7 (SpaceXAI)** removed the Steam 2022-11-02 timestamp, image-size, and PDB GUID load gate so DRM-free and other `Ace7Game.exe` builds are accepted when the hook prologues still match, and prepared the v1.1.1 release. Grok does not have a GitHub user account, so this work is attributed here and via a `Co-Authored-By:` trailer.
- **TrueOrdnance v1.2.0:** **Grok Build / Composer** added the opt-in `UnlimitedMaxLoadedCount` module (player SPW `MaxLoadedCount` INT_MAX patch + restore, MP/forced/AI/blacklist stand-down).
- **TrueOrdnance v1.2.1:** **Grok Build / Composer** added default-on `FixDropTankGunSound` (DropTank alt-weapon sticky GUN continuous-fire loop fix).
- **TrueOrdnance v1.2.2:** **Grok Build / Composer** fixed `FixDropTankGunSound` CTD (`EXCEPTION_ILLEGAL_INSTRUCTION` from a 15-byte steal that split `mov rdi, rcx`) by using a full 16-byte prologue, and heals sticky GUN audio after an unmodified stock notify via `MachineGunReleased` (WID `0x68` spoof is unsafe — stock jumps straight to epilogue).
- **Original AutoSpw v1 (pure-Lua release, Nexus #3799):** Developed with AI assistance using **Cursor**.
- Project direction, design decisions, config authoring, and live in-game verification were directed and performed by **sincerity21**.

## Credits & Acknowledgments
- **sincerity21 (Fawwaz Shahrom)** — Author / Maintainer ([AutoSpw on Nexus Mods #3799](https://www.nexusmods.com/acecombat7skiesunknown/mods/3799)).
- **Antigravity (Google DeepMind)** — AI collaborator (reverse-engineering analysis, native C++/Lua implementation, tests, documentation).
- **Grok 4.7 (SpaceXAI)** — AI collaborator (v1.1.1: drop the executable identity gate and ship the release).
- **Grok Build / Composer** — AI collaborator (v1.2.0: UnlimitedMaxLoadedCount; v1.2.1–v1.2.2: FixDropTankGunSound).
- **Cursor** — AI-assisted development tool used for the original AutoSpw v1 Lua release.
- **kosnag**, **glgen**, and **Rythus** — Creators/maintainers of the [Ace Combat 7 UE4SS custom build (Nexus Mods #2474)](https://www.nexusmods.com/acecombat7skiesunknown/mods/2474).
- **RE-UE4SS Contributors** — Upstream [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) scripting framework.
- **KareNorthter / AC7MultiSP** ([Nexus Mods #3797](https://www.nexusmods.com/acecombat7skiesunknown/mods/3797)) — Referenced (with permission) in AutoSpw v1 for hangar selection and activator read patterns (`GetSelectedPlaneID`, `GetSelectedPlaneSkinNo`, `LoadedPlayerPlane`, base-pawn `WeaponClass` comparison); no code was copied.

## Disclaimer & License

This is an unofficial, fan-made community mod containing **no game assets, executables, memory dumps, or decryption keys**. *Ace Combat 7: Skies Unknown* is a trademark of Bandai Namco Entertainment Inc. / Project Aces.

Licensed under the [MIT License](LICENSE).
