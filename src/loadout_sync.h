#pragma once

// Loadout Sync subsystem (11 hooks, gated by [Modules] EnableLoadoutSync):
//   - Non-destructive shadow FPlayerPlaneDataTable overrides (per-skin SPW & ammo rules)
//   - Event-driven hangar pawn discovery on AHangarManager::SpawnLoadedPlayerPlane
//   - SaveData unlock & UDlcManager validation bypass via _ReturnAddress() + TLS guard
//   - Instant Hangar & Aircraft Viewer/Tree UI refresh (Tick1 + Tick2)
//   - Hangar, Aircraft Viewer, and VR Viewer GUN/MSL label sync + MSL ammo preview
//   - Win32 FindFirstFileW legacy .lua config manifest generator

namespace loadout_sync {

int  InstallHooksLocked(); // Returns 11 on success, -1 on failure (caller rolls back).
void RemoveHooksLocked();
void ShutdownLocked();

void OnDataTablesReloadedLocked();
void OnConfigReloadedLocked();
void ClearCacheLocked();

int  WriteLuaManifest();

} // namespace loadout_sync
