# UnlimitedMaxLoadedCount plan
1. The feature applies to every selected player special-weapon slot.
2. It never applies to GUN or MSL.
3. It never applies to forced mission weapons.
4. It stands down completely in online multiplayer.
5. AC7MultiSP compatibility is out of scope for now.
6. The feature is off by default and requires a restart to toggle.
7. A weapon-alias blacklist can exclude entries such as `sod`, `lacm`, or `xsdb`.
8. A Blueprint-prefix blacklist can exclude names such as `plwp_lagm` or `plwp_xsdb`.
9. A match in either blacklist prevents the `INT_MAX` write for that spawn.
10. The feature does not alter weapon ammo or `SpWeaponLoadCount`.

## Configuration contract

Add `UnlimitedMaxLoadedCount = 0` under `[Modules]`. Treat it like the existing startup-gated module switches: only the main `TrueOrdnance.ini` controls it, and changing it requires restarting AC7.

Use these exact blacklist section names:

```ini
[UnlimitedMaxLoadedCountBlacklistAliases]
sod = 1
lacm = 1
xsdb = 1

[UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes]
plwp_lagm = 1
plwp_xsdb = 1
```

Alias entries are case-insensitive resolved weapon tokens in the same style used by TrueOrdnance (`sod`, `lacm`, `xsdb`, and so on). Blueprint entries are case-insensitive class/name prefixes; for example, `plwp_lagm` matches any selected weapon Blueprint name beginning with `plwp_lagm`. Trim and lowercase both forms while parsing. A hit in either set skips only the temporary `MaxLoadedCount` override; all existing TrueOrdnance behavior continues.

## Hook design

Extend the existing `UWeaponActivator::Initialize` detour; do not add another hook at the same target.

Before calling the original function, qualify the spawn:

1. `UnlimitedMaxLoadedCount` was enabled at startup.
2. `selectedSpWeaponIndex` identifies SPW slot 1, 2, or 3.
3. The owner is a player-controlled plane.
4. No forced mission weapon is active.
5. The game is not in online multiplayer.
6. The selected SPW class and CDO are valid.
7. Neither its resolved weapon alias nor its Blueprint name matches the corresponding blacklist.

Do not special-case or inspect AC7MultiSP layouts. GUN, MSL, AI weapons, forced mission weapons, blacklisted weapons, and all online-MP spawns follow the existing path without a `MaxLoadedCount` write.

For an eligible spawn:

1. Save the CDO's signed 32-bit `MaxLoadedCount` at `+0x44C`.
2. Set it to `INT_MAX` immediately before the original `UWeaponActivator::Initialize` call.
3. Call the original exactly once.
4. Restore the saved CDO value immediately after the call, unconditionally.

Implement restoration with a scoped guard so it remains independent of the detour's existing temporary `WeaponID` handling and cannot be bypassed by later return paths. Do not hold the configuration lock across the original call.

The native initializer already limits the effective group count at `group + 0x10` to `min(cap, slotCount)`. Leave that clamp intact: `INT_MAX` removes the CDO cap while the logical slot count remains the upper bound. Do not patch the clamp, allocate extra logical slots, write `SpWeaponLoadCount`, or change current/reserve ammo.

## Verification plan

- Parser tests: default `0`, startup-only module ownership, both section names, case-insensitive alias/prefix entries, disabled entries, and duplicate normalization.
- Matching tests: alias-only hit, prefix-only hit, both-hit, prefix non-match, and mixed-case Blueprint names.
- Eligibility tests: all three player SPW indices pass; GUN/MSL, AI, forced mission weapons, invalid CDOs, and online MP stand down.
- Hook test: the original sees `INT_MAX` only for an eligible spawn, then the exact prior CDO value is restored; blacklisted and ineligible spawns see the untouched value.
- Regression test: native output remains bounded by logical slot count, existing `WeaponID` restore behavior still works, and no `SpWeaponLoadCount` or ammo fields change.

## Later implementation and release follow-up

After approval, implement and test the change; update INI comments and README documentation; bump `v1.1.1` to `v1.2.0`; run the normal build and test workflow; then commit and push. Produce the distribution `.7z` only as the final release-packaging step. None of those steps are part of this plan-only change.
