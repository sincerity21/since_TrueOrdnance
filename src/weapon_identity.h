#pragma once

// Custom Weapon Identity & HUD subsystem (3 hooks, gated by [Modules] EnableCustomWeaponIdentity):
//   - Mission CDO WeaponID (35..99) sync on UWeaponActivator::Initialize (with donor restoration)
//   - g_PartsWeaponCategoryTable[35..99] seeding (INI pinned > live CDO > durability heuristic)
//   - Hangar upgrade-parts >= 102 out-of-bounds read guard
//   - In-mission HUD weapon toast sync (0x2B WEAPON1 MSL, 0x2E MSL RELOADING, 0x2D GUN EMPTY)

namespace weapon_identity {

int  InstallHooksLocked(); // Returns 3 on success, -1 on failure (caller rolls back).
void RemoveHooksLocked();
void ShutdownLocked();

void TrySeedPartsTableLocked(const char* trigger);
bool IsPartsSeededLocked();
void OnDataTablesReloadedLocked();
void OnConfigReloadedLocked();

} // namespace weapon_identity
