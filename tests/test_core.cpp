// Offline unit, trampoline, and reference-image verification tests for TrueOrdnance v1.0.0.
// Optional argv[1]: path to unpacked Ace7Game.exe reference image (verifies PE GUID, 16 prologues, 3 relocations).

#include "../src/ac7_offsets.h"
#include "../src/config.h"
#include "../src/trampoline.h"

#include <climits>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace {

int g_Failures = 0;

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #expr); \
            ++g_Failures;                                                           \
        }                                                                           \
    } while (0)

// ---------- 1. Standard RIP-independent trampoline test ----------
using FnAdd = std::int64_t (*)(std::int64_t a, std::int64_t b);
hook::Detour g_PlainDetour;
int g_PlainCalls = 0;

std::int64_t PlainDetourFn(std::int64_t a, std::int64_t b) {
    ++g_PlainCalls;
    return g_PlainDetour.Original<FnAdd>()(a, b) + 1000;
}

// ---------- 2. Relocated MovRbxRip64 trampoline test ----------
using FnLoadGlobal = std::uint64_t (*)(std::uint64_t addend);
hook::Detour g_RipDetour;
int g_RipCalls = 0;

std::uint64_t RipDetourFn(std::uint64_t addend) {
    ++g_RipCalls;
    return g_RipDetour.Original<FnLoadGlobal>()(addend) ^ 0x55ULL;
}

// ---------- 3. Relocated CallRel32Rax trampoline test ----------
using FnCallHelper = std::uint64_t (*)(std::uint64_t* state);
hook::Detour g_CallDetour;
int g_CallCalls = 0;

std::uint64_t CallDetourFn(std::uint64_t* state) {
    ++g_CallCalls;
    return g_CallDetour.Original<FnCallHelper>()(state) + 7;
}

void TestTrampolines() {
    std::uint8_t* page = static_cast<std::uint8_t*>(
        ::VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(page != nullptr);
    if (!page) {
        return;
    }

    hook::TrampolinePool pool;
    CHECK(pool.Init(24));

    // (a) Standard 15-byte RIP-independent routine: 15 NOPs; lea rax, [rcx+rdx]; ret
    std::uint8_t* fnPlain = page + 0x000;
    std::uint8_t plainPrologue[15];
    std::memset(plainPrologue, 0x90, sizeof(plainPrologue));
    std::memcpy(fnPlain, plainPrologue, sizeof(plainPrologue));
    const std::uint8_t plainTail[] = { 0x48, 0x8D, 0x04, 0x11, 0xC3 };
    std::memcpy(fnPlain + 15, plainTail, sizeof(plainTail));

    std::uint8_t badPrologue[15];
    std::memset(badPrologue, 0xCC, sizeof(badPrologue));
    CHECK(!g_PlainDetour.Install(pool, fnPlain, reinterpret_cast<void*>(&PlainDetourFn), badPrologue, 15));
    CHECK(std::memcmp(fnPlain, plainPrologue, sizeof(plainPrologue)) == 0);
    CHECK(g_PlainDetour.Install(pool, fnPlain, reinterpret_cast<void*>(&PlainDetourFn), plainPrologue, 15));

    // (b) MovRbxRip64 routine mimicking 0x004F7A10.
    std::uint8_t* fnRip = page + 0x100;
    std::uint64_t* globalSlot = reinterpret_cast<std::uint64_t*>(page + 0x200);
    *globalSlot = 0x1122334455667700ULL;
    const std::int32_t disp = static_cast<std::int32_t>(
        reinterpret_cast<std::intptr_t>(globalSlot) - reinterpret_cast<std::intptr_t>(fnRip + 17));
    std::uint8_t ripPrologue[17] = {
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x48, 0x8B, 0x1D, 0, 0, 0, 0
    };
    std::memcpy(ripPrologue + 13, &disp, sizeof(disp));
    std::memcpy(fnRip, ripPrologue, sizeof(ripPrologue));
    const std::uint8_t ripTail[] = {
        0x48, 0x8D, 0x04, 0x0B,
        0x48, 0x83, 0xC4, 0x20,
        0x5F,
        0x48, 0x8B, 0x5C, 0x24, 0x08,
        0xC3
    };
    std::memcpy(fnRip + 17, ripTail, sizeof(ripTail));
    CHECK(g_RipDetour.Install(
        pool, fnRip, reinterpret_cast<void*>(&RipDetourFn), ripPrologue, 17,
        hook::RelocKind::MovRbxRip64, 10));

    // (c) CallRel32Rax routine mimicking 0x006EC540 / 0x006EC5C0.
    std::uint8_t* fnHelper = page + 0x380;
    const std::uint8_t helperBytes[] = {
        0x48, 0x83, 0x01, 0x0A,
        0xB8, 0xAD, 0xDE, 0x00, 0x00,
        0xC3
    };
    std::memcpy(fnHelper, helperBytes, sizeof(helperBytes));

    std::uint8_t* fnCall = page + 0x300;
    const std::int32_t rel = static_cast<std::int32_t>(
        reinterpret_cast<std::intptr_t>(fnHelper) - reinterpret_cast<std::intptr_t>(fnCall + 14));
    std::uint8_t callPrologue[14] = {
        0x40, 0x53,
        0x48, 0x83, 0xEC, 0x20,
        0x48, 0x8B, 0xD9,
        0xE8, 0, 0, 0, 0
    };
    std::memcpy(callPrologue + 10, &rel, sizeof(rel));
    std::memcpy(fnCall, callPrologue, sizeof(callPrologue));
    const std::uint8_t callTail[] = {
        0x48, 0x8B, 0x03,
        0x48, 0x83, 0xC4, 0x20,
        0x5B,
        0xC3
    };
    std::memcpy(fnCall + 14, callTail, sizeof(callTail));
    CHECK(g_CallDetour.Install(
        pool, fnCall, reinterpret_cast<void*>(&CallDetourFn), callPrologue, 14,
        hook::RelocKind::CallRel32Rax, 9));

    CHECK(pool.LockReadExec());
    ::FlushInstructionCache(::GetCurrentProcess(), page, 4096);

    CHECK(reinterpret_cast<FnAdd>(fnPlain)(19, 23) == 1042);
    CHECK(g_PlainCalls == 1);

    CHECK(reinterpret_cast<FnLoadGlobal>(fnRip)(0x22ULL) == (0x1122334455667722ULL ^ 0x55ULL));
    CHECK(g_RipCalls == 1);

    std::uint64_t stateVal = 30;
    CHECK(reinterpret_cast<FnCallHelper>(fnCall)(&stateVal) == 47);
    CHECK(stateVal == 40);
    CHECK(g_CallCalls == 1);

    CHECK(g_CallDetour.Remove());
    CHECK(g_RipDetour.Remove());
    CHECK(g_PlainDetour.Remove());
    CHECK(std::memcmp(fnPlain, plainPrologue, 15) == 0);
    CHECK(std::memcmp(fnRip, ripPrologue, 17) == 0);
    CHECK(std::memcmp(fnCall, callPrologue, 14) == 0);
    CHECK(reinterpret_cast<FnAdd>(fnPlain)(19, 23) == 42);
    CHECK(reinterpret_cast<FnLoadGlobal>(fnRip)(0x22ULL) == 0x1122334455667722ULL);
    CHECK(reinterpret_cast<FnCallHelper>(fnCall)(&stateVal) == 50);

    pool.Destroy();
    ::VirtualFree(page, 0, MEM_RELEASE);
}

void TestLoadoutSyncAndCache() {
    // Underscore & `s<digits>` PlaneStringID handling (`f15_mtd`, `s44`, `s32`, `s75`).
    CHECK(cfg::ExtractPlaneStringFromPawnClass("AcePlayerPawn_f22a_s11_C") == "f22a");
    CHECK(cfg::ExtractPlaneStringFromPawnClass("AcePlayerPawn_f15_mtd_s12_C") == "f15_mtd");
    CHECK(cfg::ExtractPlaneStringFromPawnClass("AcePlayerPawn_su30_sm_C") == "su30_sm");
    CHECK(cfg::IsBasePawnClassName("AcePlayerPawn_f15_mtd_C", "f15_mtd"));
    CHECK(!cfg::IsBasePawnClassName("AcePlayerPawn_f15_mtd_s05_C", "f15_mtd"));
    CHECK(!cfg::IsBasePawnClassName("AcePlayerPawn_f18f_s05_C", "f18f"));
    CHECK(cfg::IsBasePawnClassName("AcePlayerPawn_s44_C", "s44"));
    CHECK(cfg::IsBasePawnClassName("AcePlayerPawn_s44_C", ""));
    CHECK(!cfg::IsBasePawnClassName("AcePlayerPawn_s44_s05_C", "s44"));
    CHECK(!cfg::IsBasePawnClassName("AcePlayerPawn_s44_s05_C", ""));
    CHECK(cfg::IsBasePawnClassName("AcePlayerPawn_s32_C", "s32"));
    CHECK(cfg::ExtractPlaneStringFromPawnClass("AcePlayerPawn_s44_s05_C") == "s44");
    CHECK(cfg::ExtractPlaneStringFromPawnClass("AcePlayerPawn_s44_C") == "s44");

    // Case-insensitive sort order: `~` sorts after `z`.
    CHECK(cfg::CaseInsensitiveLess("skies_rebalanced.lua", "~aces_choice_f22a.lua"));
    CHECK(cfg::CaseInsensitiveLess("A_pack.ini", "b_pack.ini"));

    // Unified main INI parsing ([Modules], [General], [Aliases], [DonorParts], [HudOnly], [FullIdentity]).
    cfg::ConfigStore store;
    CHECK(store.SettingsData.EnableLoadoutSync);
    CHECK(store.SettingsData.EnableCustomWeaponIdentity);
    CHECK(!store.SettingsData.UnlimitedMaxLoadedCount); // OFF by default
    CHECK(store.SettingsData.FixDropTankGunSound); // ON by default
    CHECK(store.SettingsData.SyncHudWeaponToasts);

    int invalidDonors = 0;
    std::istringstream mainIni(
        "[Modules]\n"
        "EnableLoadoutSync = 1\n"
        "EnableCustomWeaponIdentity = 0\n"
        "UnlimitedMaxLoadedCount = 0\n"
        "FixDropTankGunSound = 0\n"
        "\n"
        "[General]\n"
        "AlwaysAutoSync = 1\n"
        "ScanOnly = 0\n"
        "VerboseLog = 0\n"
        "SeedHangarPartsFromDurability = true\n"
        "FixHangarPartsOob = yes\n"
        "RestoreSpecialDonorCdoAfterInit = false\n"
        "SyncHudWeaponToasts = 0\n"
        "\n"
        "[Aliases]\n"
        "plwp_eml_custom = osl\n"
        "\n"
        "[DonorParts]\n"
        "TRNT = LACM ; cruise missile\n"
        "odmm = admm\n"
        "plsl_ex = plsl\n"
        "bad_wpn = nonexistent\n"
        "\n"
        "[HudOnly]\n"
        "shared_msl = 1\n"
        "bare_hud_only\n"
        "disabled_entry = 0\n"
        "\n"
        "[FullIdentity]\n"
        "odmm = true\n"
        "bare_full_id\n"
    );
    store.ParseMainIniStream(mainIni, &invalidDonors);
    CHECK(store.SettingsData.EnableLoadoutSync);
    CHECK(!store.SettingsData.EnableCustomWeaponIdentity);
    CHECK(!store.SettingsData.UnlimitedMaxLoadedCount);
    CHECK(!store.SettingsData.FixDropTankGunSound);
    CHECK(store.SettingsData.AlwaysAutoSync);
    CHECK(!store.SettingsData.VerboseLog);
    CHECK(store.SettingsData.SeedHangarPartsFromDurability);
    CHECK(store.SettingsData.FixHangarPartsOob);
    CHECK(!store.SettingsData.RestoreSpecialDonorCdoAfterInit);
    CHECK(!store.SettingsData.SyncHudWeaponToasts);
    CHECK(store.ManualAliases["plwp_eml_custom"] == "osl");
    CHECK(invalidDonors == 1);
    CHECK(store.DonorPartsOverrides.size() == 3);
    CHECK(store.DonorPartsOverrides["trnt"].BaseCategory == 4 && store.DonorPartsOverrides["trnt"].MissileCategory == 4);
    CHECK(store.DonorPartsOverrides["odmm"].BaseCategory == 15 && store.DonorPartsOverrides["odmm"].MissileCategory == 15);
    CHECK(store.DonorPartsOverrides["plsl_ex"].LaserCategory == 10 && store.DonorPartsOverrides["plsl_ex"].GunBeamCategory == 10);
    CHECK(store.HudOnlyWeapons.count("shared_msl") == 1);
    CHECK(store.HudOnlyWeapons.count("bare_hud_only") == 1);
    CHECK(store.HudOnlyWeapons.count("disabled_entry") == 0);
    CHECK(store.ForceFullIdentityWeapons.count("odmm") == 1);
    CHECK(store.ForceFullIdentityWeapons.count("bare_full_id") == 1);

    // Drop-in rule INI must NOT overwrite startup-gated [Modules].
    {
        std::istringstream ruleMod(
            "[Modules]\n"
            "EnableLoadoutSync = 0\n"
            "EnableCustomWeaponIdentity = 1\n"
            "UnlimitedMaxLoadedCount = 1\n"
            "FixDropTankGunSound = 1\n"
        );
        CHECK(store.ParseRuleIniStream(ruleMod, "mod_attempt.ini", "mod_attempt.ini", false) == 0);
        CHECK(store.SettingsData.EnableLoadoutSync);
        CHECK(!store.SettingsData.EnableCustomWeaponIdentity);
        CHECK(!store.SettingsData.UnlimitedMaxLoadedCount);
        CHECK(!store.SettingsData.FixDropTankGunSound);
    }

    // Per-field layering (`All` + `~All` + `SkinSlot` + discovery).
    std::istringstream allIni(
        "[f22a : All]\n"
        "MainWeaponLoadCount = 150\n"
        "FlareLoadCount = 12\n"
        "SpWeaponLoadCount1 = 30\n"
        "SpWeaponLoadCount2 = 24\n"
        "SpWeaponLoadCount3 = 80\n"
    );
    CHECK(store.ParseRuleIniStream(allIni, "skies_rebalanced.ini", "skies_rebalanced.ini", false) == 1);

    std::istringstream tildeIni(
        "[110 : All]\n"
        "FlareLoadCount = 20\n"
    );
    CHECK(store.ParseRuleIniStream(tildeIni, "~flare_boost.ini", "~flare_boost.ini", false) == 1);

    std::istringstream skinIni(
        "[f22a : 2, 10-12]\n"
        "SpWeaponID2 = lacm\n"
        "SpWeaponLoadCount2 = 15\n"
    );
    CHECK(store.ParseRuleIniStream(skinIni, "peregrine.ini", "peregrine.ini", true) == 1);
    store.SortRules();

    cfg::DiscoveredLoadout dl;
    dl.SpwId[0] = "sod";  dl.ClassShort[0] = "plwp_sod_a0";
    dl.SpwId[1] = "xsdb"; dl.ClassShort[1] = "plwp_xsdb_a0";
    dl.SpwId[2] = "8aam"; dl.ClassShort[2] = "plwp_8aam_a0";
    store.Discovered[cfg::MakePlaneSkinKey(110, 11)] = dl;

    const cfg::EffectiveLoadout e12 = store.Evaluate(110, "f22a", 11);
    CHECK(e12.AnyOverride);
    CHECK(e12.HasMainAmmo && e12.MainAmmo == 150);
    CHECK(e12.HasFlareAmmo && e12.FlareAmmo == 20);
    CHECK(e12.HasSpwAmmo[0] && e12.SpwAmmo[0] == 30);
    CHECK(e12.HasSpwAmmo[1] && e12.SpwAmmo[1] == 15);
    CHECK(e12.HasSpwAmmo[2] && e12.SpwAmmo[2] == 80);
    CHECK(e12.HasSpwId[0] && e12.SpwId[0] == "sod");
    CHECK(e12.HasSpwId[1] && e12.SpwId[1] == "lacm");
    CHECK(e12.HasSpwId[2] && e12.SpwId[2] == "8aam");

    // Non-selected plane (skinNo = -1): ONLY `All` rules apply.
    const cfg::EffectiveLoadout eOther = store.Evaluate(110, "f22a", -1);
    CHECK(eOther.HasMainAmmo && eOther.MainAmmo == 150);
    CHECK(eOther.HasFlareAmmo && eOther.FlareAmmo == 20);
    CHECK(eOther.HasSpwAmmo[1] && eOther.SpwAmmo[1] == 24);
    CHECK(!eOther.HasSpwId[0] && !eOther.HasSpwId[1]);

    // Live PWDT token resolution tests.
    cfg::PwdtIndex pwdt;
    pwdt.Add(0,  "mg");
    pwdt.Add(1,  "msl");
    pwdt.Add(2,  "4aam");
    pwdt.Add(9,  "grkt");
    pwdt.Add(14, "lacm");
    pwdt.Add(18, "qaam");
    pwdt.Add(19, "rkt");
    pwdt.Add(22, "plsl");
    pwdt.Add(24, "sod");
    pwdt.Add(32, "pgun");
    pwdt.Add(33, "mstm");
    pwdt.Add(71, "xlqa");
    pwdt.Add(89, "trnt");
    pwdt.Add(90, "12am");

    const char* src = nullptr;
    CHECK(cfg::ResolveWeaponSlotToken("plwp_trnt_a0_C", 14, "xsdb", false, false, store.ManualAliases, pwdt, &src) == "trnt");
    CHECK(std::string(src) == "live_pwdt_custom");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_eml_custom_C", 7, "8aam", false, false, store.ManualAliases, pwdt, &src) == "osl");
    CHECK(std::string(src) == "alias");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_4aam_a0_C", 2, "xlqa", true, false, store.ManualAliases, pwdt, &src) == "xlqa");
    CHECK(std::string(src) == "base_keep");

    // Default (DetectBaseSkinSwaps = false): base pawn preserves authored PPDT.
    CHECK(cfg::ResolveWeaponSlotToken("plwp_plsl_av_C", 32, "plsl", false, true, store.ManualAliases, pwdt, &src, false) == "plsl");
    CHECK(std::string(src) == "base_keep_ppdt");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_burstmissile_spawner_C", 30, "tgtp", false, true, store.ManualAliases, pwdt, &src, false) == "tgtp");
    CHECK(std::string(src) == "base_keep_ppdt");

    // Opt-in DetectBaseSkinSwaps = true.
    CHECK(cfg::ResolveWeaponSlotToken("plwp_4aam_a0_C", 2, "xlqa", false, true, store.ManualAliases, pwdt, &src, true) == "xlqa");
    CHECK(std::string(src) == "base_keep_custom");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_rkt_qh66_C", 9, "grkt", false, true, store.ManualAliases, pwdt, &src, true) == "grkt");
    CHECK(std::string(src) == "base_keep_wid");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_rkt_qh66_C", -1, "grkt", false, true, store.ManualAliases, pwdt, &src, true) == "grkt");
    CHECK(std::string(src) == "base_keep_nocdo");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_sod_a0_C", 24, "qaam", false, true, store.ManualAliases, pwdt, &src, true) == "sod");
    CHECK(std::string(src) == "cdo_wid");

    // Non-base skin: CDO WeaponID beats mismatched vanilla filenames; unloaded CDO falls back to prefix.
    CHECK(cfg::ResolveWeaponSlotToken("plwp_rkt_qh66_C", 9, "qaam", false, false, store.ManualAliases, pwdt, &src) == "grkt");
    CHECK(std::string(src) == "cdo_wid");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_plsl_qh66_C", 32, "mgp", false, false, store.ManualAliases, pwdt, &src) == "pgun");
    CHECK(std::string(src) == "cdo_wid");
    CHECK(cfg::ResolveWeaponSlotToken("plwp_sod_a0_C", -1, "qaam", false, false, store.ManualAliases, pwdt, &src) == "sod");
    CHECK(std::string(src) == "live_pwdt_vanilla");
    CHECK(cfg::ResolveWeaponSlotToken("bp_custom_missile_C", 14, "qaam", false, false, store.ManualAliases, pwdt, &src) == "lacm");
    CHECK(std::string(src) == "cdo_wid");

    // Auxiliary GUN / MSL resolution tests (e.g. qh66 MSTM, m15b GUN).
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_msl_qh66_C", 33, "msl", store.ManualAliases, pwdt, &src) == "mstm");
    CHECK(std::string(src) == "cdo_wid");
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_23mm_s0_C", 0, "msl", store.ManualAliases, pwdt, &src) == "mg");
    CHECK(std::string(src) == "cdo_wid");
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_msl_a0_C", 1, "msl", store.ManualAliases, pwdt, &src).empty());
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_msl_a0_C", -1, "msl", store.ManualAliases, pwdt, &src).empty());
    CHECK(std::string(src) == "default");
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_pgun_z1_C", 32, "mg", store.ManualAliases, pwdt, &src) == "pgun");
    CHECK(std::string(src) == "cdo_wid");
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_pgun_z1_C", 32, "pgun", store.ManualAliases, pwdt, &src).empty());
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_trnt_a0_C", 14, "msl", store.ManualAliases, pwdt, &src) == "trnt");
    CHECK(std::string(src) == "live_pwdt_custom");
    CHECK(cfg::ResolveAuxWeaponSlotToken("plwp_eml_custom_C", 7, "mg", store.ManualAliases, pwdt, &src) == "osl");
    CHECK(std::string(src) == "alias");

    // GunWeaponID / MainWeaponID rules must NOT set AnyOverride; EvaluateAux falls back to skin 0 on skinNo == -1.
    cfg::DiscoveredAuxLoadout qhAx;
    qhAx.MainId    = "mstm";
    qhAx.GunClass  = "plwp_mg_qh66";
    qhAx.MainClass = "plwp_msl_qh66";
    store.DiscoveredAux[cfg::MakePlaneSkinKey(238, 0)] = qhAx;

    {
        std::istringstream auxIni(
            "[qh66 : 2]\n"
            "GunWeaponID = pgun\n"
            "MainWeaponID = qaam\n"
        );
        store.ParseRuleIniStream(auxIni, "aux_test.ini", "0|aux_test.ini", false);
        store.SortRules();
    }
    CHECK(!store.Evaluate(238, "qh66", 1).AnyOverride);

    std::string auxGun, auxMain;
    store.EvaluateAux(238, "qh66", 0, auxGun, auxMain);
    CHECK(auxGun.empty() && auxMain == "mstm");
    store.EvaluateAux(238, "qh66", -1, auxGun, auxMain);
    CHECK(auxGun.empty() && auxMain == "mstm");
    store.EvaluateAux(238, "qh66", 1, auxGun, auxMain);
    CHECK(auxGun == "pgun" && auxMain == "qaam");

    // Persistent cache round-trip ([BaseSlots], [Discovered], [DiscoveredAux]).
    cfg::BaseSlotCache bc;
    bc.ClassShort[0] = "plwp_qaam_a0";
    bc.ClassShort[1] = "plwp_xsdb_a0";
    bc.ClassShort[2] = "plwp_8aam_a0";
    store.BaseSlots[110] = bc;

    std::ostringstream cacheOut;
    store.SaveCacheStream(cacheOut);
    cfg::ConfigStore store2;
    std::istringstream cacheIn(cacheOut.str());
    CHECK(store2.LoadCacheStream(cacheIn) == 3);
    CHECK(store2.BaseSlots[110].ClassShort[0] == "plwp_qaam_a0");
    CHECK(store2.Discovered[cfg::MakePlaneSkinKey(110, 11)].SpwId[0] == "sod");
    CHECK(store2.DiscoveredAux[cfg::MakePlaneSkinKey(238, 0)].GunId.empty());
    CHECK(store2.DiscoveredAux[cfg::MakePlaneSkinKey(238, 0)].MainId == "mstm");
    CHECK(store2.DiscoveredAux[cfg::MakePlaneSkinKey(238, 0)].MainClass == "plwp_msl_qh66");
}

void TestWeaponIdentityAndToasts() {
    // Durability category inference checks.
    ac7::FPartsWeaponCategoryEntry t{};
    CHECK(cfg::InferTupleFromDurabilityCategory(5, t) && t.BaseCategory == 4 && t.MissileCategory == 4);
    CHECK(cfg::InferTupleFromDurabilityCategory(3, t) && t.BaseCategory == 3 && t.MissileCategory == 3);
    CHECK(cfg::InferTupleFromDurabilityCategory(6, t) && t.BaseCategory == 6 && t.BombCategory == 6);
    CHECK(cfg::InferTupleFromDurabilityCategory(14, t) && t.BaseCategory == 15 && t.MissileCategory == 15);
    CHECK(!cfg::InferTupleFromDurabilityCategory(1, t));
    CHECK(!cfg::InferTupleFromDurabilityCategory(9, t));

    // Special-case donor checks.
    CHECK(!cfg::IsSpecialCaseDonorWeaponID(14)); // WID_lacm
    CHECK(!cfg::IsSpecialCaseDonorWeaponID(13)); // WID_laam
    CHECK(!cfg::IsSpecialCaseDonorWeaponID(8));  // WID_gpb
    CHECK(!cfg::IsSpecialCaseDonorWeaponID(33)); // WID_mstm
    CHECK(cfg::IsSpecialCaseDonorWeaponID(34));  // WID_admm
    CHECK(cfg::IsSpecialCaseDonorWeaponID(7));   // WID_eml
    CHECK(cfg::IsSpecialCaseDonorWeaponID(25));  // WID_tls
    CHECK(cfg::IsSpecialCaseDonorWeaponID(29));  // WID_faeb

    // Inline bit array test.
    ac7::FInlineBitArray ba{};
    ba.InlineData[0] = (1u << 0) | (1u << 5);
    ba.InlineData[1] = (1u << 2);
    ba.NumBits = 64;
    ba.MaxBits = 128;
    CHECK(ba.IsAllocated(0));
    CHECK(!ba.IsAllocated(1));
    CHECK(ba.IsAllocated(5));
    CHECK(ba.IsAllocated(34));
    CHECK(!ba.IsAllocated(64));

    // HUD weapon toast rewrite checks (0x2B WEAPON1 MSL, 0x2D GUN EMPTY, 0x2E MSL RELOADING).
    std::wstring rw;
    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSL", L"MSTM", rw) && rw == L"WEAPON1 MSTM");
    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSL", L"GUN", rw) && rw == L"WEAPON1 GUN");
    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"\u30A6\u30A7\u30DD\u30F31 MSL", L"MSTM", rw)
        && rw == L"\u30A6\u30A7\u30DD\u30F31 MSTM");
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSL", L"MSL", rw));
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSTM", L"GUN", rw));
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSL", L"", rw));
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_Weapon1Select, L"WEAPON1 MSL", L"(DUMMY)", rw));

    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_GunEmpty, L"GUN EMPTY", L"PLSL", rw) && rw == L"PLSL EMPTY");
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_GunEmpty, L"GUN EMPTY", L"GUN", rw));
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_GunEmpty, L"PLSL EMPTY", L"MGP", rw));

    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_MslReloading, L"MSL RELOADING", L"MSTM", rw) && rw == L"MSTM RELOADING");
    CHECK(cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_MslReloading, L"MSL RELOADING", L"GUN", rw) && rw == L"GUN RELOADING");
    CHECK(!cfg::TryRewriteHudWeaponToast(ac7::kHudMsg_MslReloading, L"MSL RELOADING", L"MSL", rw));
    CHECK(!cfg::TryRewriteHudWeaponToast(0x2Cu, L"WEAPON2 QAAM", L"MSTM", rw));

    // SyncVanillaHudNames mode parsing.
    CHECK(cfg::ParseSyncVanillaHudMode("0", 1) == 0);
    CHECK(cfg::ParseSyncVanillaHudMode("false", 1) == 0);
    CHECK(cfg::ParseSyncVanillaHudMode("OFF", 2) == 0);
    CHECK(cfg::ParseSyncVanillaHudMode("no", 1) == 0);
    CHECK(cfg::ParseSyncVanillaHudMode("1", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("true", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("on", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("yes", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("explicit", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("ALIAS", 0) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("2", 1) == 2);
    CHECK(cfg::ParseSyncVanillaHudMode("auto", 1) == 2);
    CHECK(cfg::ParseSyncVanillaHudMode("ALL", 1) == 2);
    CHECK(cfg::ParseSyncVanillaHudMode("bogus", 1) == 1);
    CHECK(cfg::ParseSyncVanillaHudMode("", 2) == 2);

    // Stock vanilla blueprint prefix detection (protects whole-plane vanilla swap mods in mode 2).
    CHECK(cfg::IsStockVanillaBlueprintName("plwp_lacm_a0_C", "lacm"));
    CHECK(cfg::IsStockVanillaBlueprintName("plwp_lacm", "lacm"));
    CHECK(cfg::IsStockVanillaBlueprintName("plwp_ecmp_x1_C", "ecm"));
    CHECK(cfg::IsStockVanillaBlueprintName("plwp_weaponuav_C", "uav"));
    CHECK(cfg::IsStockVanillaBlueprintName("plwp_gun_x0_C", "mg"));
    CHECK(!cfg::IsStockVanillaBlueprintName("plwp_gplsl_crvs_C", "mgp"));
    CHECK(!cfg::IsStockVanillaBlueprintName("plwp_lrasm_C", "hvaa"));
    CHECK(!cfg::IsStockVanillaBlueprintName("plwp_lacmx_a0", "lacm"));
    CHECK(!cfg::IsStockVanillaBlueprintName("", "mgp"));
    CHECK(!cfg::IsStockVanillaBlueprintName("plwp_mgp_a0", ""));

    // ResolveHudNameOverrideToken (modes 0 / 1 / 2, SPW and GUN/MSL).
    cfg::PwdtIndex hudPwdt;
    auto addWpn = [&](ac7::i32 id, const char* s) {
        hudPwdt.IdToString[id] = s;
        hudPwdt.StringToId[s] = id;
    };
    addWpn(0,   "mg");
    addWpn(1,   "msl");
    addWpn(14,  "lacm");
    addWpn(17,  "mgp");
    addWpn(22,  "plsl");
    addWpn(25,  "tls");
    addWpn(28,  "xsdb");
    addWpn(31,  "ecm");
    addWpn(32,  "pgun");
    addWpn(54,  "hgp");
    addWpn(100, "tgtp");

    std::unordered_map<std::string, std::string> hudAliases;
    hudAliases["plwp_gplsl_crvs"] = "plsl";
    hudAliases["plwp_tgtp_pod"]   = "tgtp";
    hudAliases["plwp_custom_gun"] = "hgp";
    hudAliases["plwp_same_plsl"]  = "plsl";
    const std::unordered_map<std::string, std::string> noAliases;

    const char* src = nullptr;
    // Mode 0: disabled.
    CHECK(cfg::ResolveHudNameOverrideToken(0, "plwp_gplsl_crvs_C", 17, "tls", 22, true, hudAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "off") == 0);
    // Mode 1: alias triggers crvs plwp_gplsl_crvs (mgp=17 -> plsl=22).
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gplsl_crvs_C", 17, "", 22, true, hudAliases, hudPwdt, &src) == "plsl"
        && std::strcmp(src, "alias") == 0);
    // Mode 1: explicit rule beats alias.
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gplsl_crvs_C", 17, "tls", 22, true, hudAliases, hudPwdt, &src) == "tls"
        && std::strcmp(src, "rule") == 0);
    // Mode 1 & 2: explicit rule matching CDO WeaponID suppresses alias and auto_ppdt.
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gplsl_crvs_C", 17, "mgp", 22, true, hudAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "rule_matches_cdo") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_gplsl_crvs_C", 17, "mgp", 22, true, noAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "rule_matches_cdo") == 0);
    // Mode 1: ignores unaliased PPDT mismatch.
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gplsl_crvs_C", 17, "", 22, true, noAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "none") == 0);
    // Skips tgtp (wid=100) even when aliased or in explicit rule.
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_tgtp_pod_C", 17, "", 100, true, hudAliases, hudPwdt, &src).empty());
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gplsl_crvs_C", 17, "tgtp", 100, true, noAliases, hudPwdt, &src).empty());
    // Skips same-WID alias (no-op).
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_same_plsl_C", 22, "", 22, true, hudAliases, hudPwdt, &src).empty());
    // Skips custom SPW (35..99) handled by CDO sync.
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_gplsl_crvs_C", 17, "", 54, true, hudAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "custom_cdo_handled") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_custom_gun_C", 17, "", 17, true, hudAliases, hudPwdt, &src).empty());
    // Mode 2: auto-resolves non-stock addon PPDT vanilla mismatch, skips stock prefixes and tgtp.
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_gplsl_crvs_C", 17, "", 22, true, noAliases, hudPwdt, &src) == "plsl"
        && std::strcmp(src, "auto_ppdt") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_lacm_a0_C", 14, "", 28, true, noAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "none") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_ecmp_x1_C", 31, "", 22, true, noAliases, hudPwdt, &src).empty()
        && std::strcmp(src, "none") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_tgtp_pod_C", 17, "", 100, true, noAliases, hudPwdt, &src).empty());
    // GUN / MSL slots: explicit alias & rule support both vanilla and custom 35..99, skip tgtp, no auto_ppdt.
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_custom_gun_C", 0, "", -1, false, hudAliases, hudPwdt, &src) == "hgp"
        && std::strcmp(src, "alias") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gun_a0_C", 0, "pgun", -1, false, noAliases, hudPwdt, &src) == "pgun"
        && std::strcmp(src, "rule") == 0);
    CHECK(cfg::ResolveHudNameOverrideToken(1, "plwp_gun_a0_C", 0, "tgtp", -1, false, noAliases, hudPwdt, &src).empty());
    CHECK(cfg::ResolveHudNameOverrideToken(2, "plwp_gplsl_crvs_C", 0, "", 22, false, noAliases, hudPwdt, &src).empty());

    // EvaluateExplicitRuleWeaponIds: layers All -> SkinSlot, ignores auto-discovered cache.
    {
        cfg::ConfigStore st;
        CHECK(st.SettingsData.SyncVanillaHudNames == 1);
        std::istringstream ini1("[General]\nSyncVanillaHudNames = 2\n");
        st.ParseMainIniStream(ini1);
        CHECK(st.SettingsData.SyncVanillaHudNames == 2);
        std::istringstream ini2("[General]\nSyncVanillaHudNames = explicit\n");
        st.ParseMainIniStream(ini2);
        CHECK(st.SettingsData.SyncVanillaHudNames == 1);
        std::istringstream ini3("[General]\nSyncVanillaHudNames = off\n");
        st.ParseMainIniStream(ini3);
        CHECK(st.SettingsData.SyncVanillaHudNames == 0);

        std::istringstream ruleIni(
            "[crvs : All]\n"
            "SpWeaponID2 = plsl\n"
            "GunWeaponID = pgun\n"
            "[304 : 3]\n"
            "SpWeaponID2 = tls\n"
            "MainWeaponID = lacm\n");
        CHECK(st.ParseRuleIniStream(ruleIni, "test.ini", "test.ini", false) == 2);
        cfg::DiscoveredLoadout dl;
        dl.SpwId[0] = "xsdb";
        st.Discovered[cfg::MakePlaneSkinKey(304, 0)] = dl;
        cfg::DiscoveredAuxLoadout ax;
        ax.MainId = "mgp";
        st.DiscoveredAux[cfg::MakePlaneSkinKey(304, 0)] = ax;

        std::string spw[3], gun, main;
        st.EvaluateExplicitRuleWeaponIds(304, "crvs", 0, spw, gun, main);
        CHECK(spw[0].empty() && spw[1] == "plsl" && spw[2].empty() && gun == "pgun" && main.empty());

        st.EvaluateExplicitRuleWeaponIds(304, "crvs", 2, spw, gun, main);
        CHECK(spw[0].empty() && spw[1] == "tls" && spw[2].empty() && gun == "pgun" && main == "lacm");

        st.EvaluateExplicitRuleWeaponIds(304, "crvs", -1, spw, gun, main);
        CHECK(spw[0].empty() && spw[1] == "plsl" && spw[2].empty() && gun == "pgun" && main.empty());
    }

    // Confirm all 15 hook RVAs are strictly distinct.
    const ac7::u32 allHooks[15] = {
        ac7::rva::UNimbusGameInstance_SetPlaneAndSWP,
        ac7::rva::AHangarManager_SpawnLoadedPlayerPlane,
        ac7::rva::GetPlayerPlaneDataRow,
        ac7::rva::GetPlaneSpWeaponID,
        ac7::rva::GetPlaneSpWeaponStringID,
        ac7::rva::LocalizedTextManager_FindString,
        ac7::rva::UHangarStatusWidget_Tick,
        ac7::rva::UHangarStatusWidget_Tick2,
        ac7::rva::Viewer_SetWeaponLabel,
        ac7::rva::Parts_ComputePreviewWeaponAmmoCount,
        ac7::rva::execSetSelectedPlaneSkinNo,
        ac7::rva::UHUDMessageWidget_ShowMessage,
        ac7::rva::Parts_CheckHangarWeaponCompatibility,
        ac7::rva::UWeaponActivator_Initialize,
        ac7::rva::UGameDataManager_LoadDataTables,
    };
    std::unordered_set<ac7::u32> uniq(allHooks, allHooks + 15);
    CHECK(uniq.size() == 15);
}

void TestFixDropTankGunSound() {
    {
        cfg::ConfigStore st;
        CHECK(st.SettingsData.FixDropTankGunSound); // ON by default
        std::istringstream ini(
            "[Modules]\n"
            "FixDropTankGunSound = 0\n"
        );
        st.ParseMainIniStream(ini);
        CHECK(!st.SettingsData.FixDropTankGunSound);
        std::istringstream onIni(
            "[Modules]\n"
            "FixDropTankGunSound = 1\n"
        );
        st.ParseMainIniStream(onIni);
        CHECK(st.SettingsData.FixDropTankGunSound);
    }
    static_assert(ac7::kWeaponID_DropTank == 0x68u, "WID_droptank");
    static_assert(offsetof(ac7::APlayerPlane, DropTankWeaponClass) == 0x1A38, "DropTankWeaponClass");
    static_assert(offsetof(ac7::AWeaponBase, WeaponNumber) == 0x3F8, "WeaponNumber");
}

void TestUnlimitedMaxLoadedCount() {
    // Default OFF; both blacklist section names; case-insensitive; disabled entries; duplicate normalization.
    {
        cfg::ConfigStore st;
        CHECK(!st.SettingsData.UnlimitedMaxLoadedCount);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.empty());
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.empty());

        std::istringstream ini(
            "[Modules]\n"
            "UnlimitedMaxLoadedCount = 1\n"
            "\n"
            "[UnlimitedMaxLoadedCountBlacklistAliases]\n"
            "XSDB = 1\n"
            "Sod = true\n"
            "lacm = 1\n"
            "lacm = 1\n"
            "disabled_tok = 0\n"
            "off_tok = false\n"
            "\n"
            "[UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes]\n"
            "PLWP_LAGM = 1\n"
            "plwp_xsdb = ON\n"
            "plwp_skip = off\n"
        );
        st.ParseMainIniStream(ini);
        CHECK(st.SettingsData.UnlimitedMaxLoadedCount);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.count("xsdb") == 1);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.count("sod") == 1);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.count("lacm") == 1);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.size() == 3);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.count("disabled_tok") == 0);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.count("off_tok") == 0);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.count("plwp_lagm") == 1);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.count("plwp_xsdb") == 1);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.count("plwp_skip") == 0);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.size() == 2);

        st.ResetConfig();
        CHECK(!st.SettingsData.UnlimitedMaxLoadedCount);
        CHECK(st.UnlimitedMaxLoadedCountBlacklistAliases.empty());
        CHECK(st.UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.empty());
    }

    // Matching: alias-only, prefix-only, both, prefix non-match, mixed-case BP names.
    {
        std::unordered_set<std::string> aliases{ "xsdb", "sod" };
        std::unordered_set<std::string> prefixes{ "plwp_lagm", "plwp_xsdb" };

        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias("xsdb", aliases));
        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias("sod", aliases));
        CHECK(!cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias("lacm", aliases));
        CHECK(!cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias("", aliases));

        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("plwp_lagm_a0_C", prefixes));
        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("PLWP_XSDB_EX", prefixes));
        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("Plwp_Lagm_Custom", prefixes));
        CHECK(!cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("plwp_4aam_a0_C", prefixes));
        CHECK(!cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("plwp_lag", prefixes)); // not a prefix match of plwp_lagm

        // both-hit: alias xsdb + prefix plwp_xsdb
        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias("xsdb", aliases));
        CHECK(cfg::IsUnlimitedMaxLoadedCountBlacklistedPrefix("plwp_xsdb_a0", prefixes));
    }

    // AliasFromClassShortName: ManualAliases → plwp_ PWDT prefix → CDO wid.
    {
        cfg::PwdtIndex pwdt;
        pwdt.Add(14, "lacm");
        pwdt.Add(28, "xsdb");
        pwdt.Add(24, "sod");
        std::unordered_map<std::string, std::string> aliases;
        aliases["plwp_eml_custom"] = "osl";

        CHECK(cfg::AliasFromClassShortName("plwp_eml_custom_C", aliases, pwdt) == "osl");
        CHECK(cfg::AliasFromClassShortName("plwp_xsdb_a0_C", aliases, pwdt) == "xsdb");
        CHECK(cfg::AliasFromClassShortName("bp_mystery_C", aliases, pwdt, 24) == "sod");
        CHECK(cfg::AliasFromClassShortName("bp_mystery_C", aliases, pwdt, -1).empty());
    }

    // INT_MAX write + restore + blacklist skip (scoped guard pattern, no game).
    {
        struct FakeCdo { ac7::i32 MaxLoadedCount; };
        FakeCdo cdo{ 4 };
        const ac7::i32 prior = cdo.MaxLoadedCount;

        struct Guard {
            FakeCdo* t;
            ac7::i32 saved;
            bool armed;
            Guard() : t(nullptr), saved(0), armed(false) {}
            void Arm(FakeCdo* c) {
                t = c; saved = c->MaxLoadedCount; c->MaxLoadedCount = INT_MAX; armed = true;
            }
            ~Guard() { if (armed && t) { t->MaxLoadedCount = saved; } }
        };

        // Eligible path: original sees INT_MAX, then restored.
        {
            Guard g;
            g.Arm(&cdo);
            CHECK(cdo.MaxLoadedCount == INT_MAX);
            CHECK(prior == 4);
        }
        CHECK(cdo.MaxLoadedCount == 4);

        // Blacklist skip: never write.
        const bool blacklisted = cfg::IsUnlimitedMaxLoadedCountBlacklistedAlias(
            "xsdb", std::unordered_set<std::string>{ "xsdb" });
        CHECK(blacklisted);
        {
            Guard g;
            if (!blacklisted) {
                g.Arm(&cdo);
            }
            CHECK(cdo.MaxLoadedCount == 4);
        }
        CHECK(cdo.MaxLoadedCount == 4);
    }

    // Offset contract (volatile keeps MSVC from C4127 under /WX).
    volatile std::size_t maxLoadedOff = ac7::kWeaponBase_MaxLoadedCount;
    volatile std::size_t engineVp = ac7::kEngine_GameViewport;
    volatile std::size_t vpGetWorld = ac7::kViewport_VtblGetWorld;
    volatile std::size_t worldNet = ac7::kWorld_NetDriver;
    volatile ac7::u32 engineRva = ac7::rva::g_Engine;
    volatile std::size_t structOff = offsetof(ac7::AWeaponBase, MaxLoadedCount);
    CHECK(maxLoadedOff == 0x44C);
    CHECK(engineVp == 0x0720);
    CHECK(vpGetWorld == 0x0138);
    CHECK(worldNet == 0x0038);
    CHECK(engineRva == 0x03CBBC28u);
    CHECK(structOff == 0x44C);
}

void TestImagePrologues(const char* imagePath) {
    std::ifstream f(imagePath, std::ios::binary);
    if (!f.is_open()) {
        std::fprintf(stderr, "FAIL: Could not open image %s\n", imagePath);
        ++g_Failures;
        return;
    }

    auto readAt = [&](ac7::u32 rva, void* dst, std::size_t n) {
        f.seekg(static_cast<std::streamoff>(rva), std::ios::beg);
        f.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
        CHECK(static_cast<std::size_t>(f.gcount()) == n);
    };

    ac7::u32 lfanew = 0;
    readAt(0x3C, &lfanew, 4);
    ac7::u32 ts = 0, soi = 0;
    readAt(lfanew + 8, &ts, 4);
    readAt(lfanew + 0x50, &soi, 4);
    CHECK(ts == ac7::kExpectedTimeDateStamp);
    CHECK(soi == ac7::kExpectedSizeOfImage);

    IMAGE_DATA_DIRECTORY dbg{};
    readAt(lfanew + 0x18 + 0x70 + 6 * 8, &dbg, sizeof(dbg));
    bool guidOk = false;
    for (ac7::u32 off = 0; off + sizeof(IMAGE_DEBUG_DIRECTORY) <= dbg.Size; off += sizeof(IMAGE_DEBUG_DIRECTORY)) {
        IMAGE_DEBUG_DIRECTORY ent{};
        readAt(dbg.VirtualAddress + off, &ent, sizeof(ent));
        if (ent.Type == IMAGE_DEBUG_TYPE_CODEVIEW && ent.AddressOfRawData != 0) {
            std::uint8_t cv[24] = {};
            readAt(ent.AddressOfRawData, cv, sizeof(cv));
            ac7::u32 age = 0;
            std::memcpy(&age, cv + 20, 4);
            if (std::memcmp(cv, "RSDS", 4) == 0
                && std::memcmp(cv + 4, ac7::kExpectedPdbGuid, 16) == 0
                && age == ac7::kExpectedPdbAge) {
                guidOk = true;
                break;
            }
        }
    }
    CHECK(guidOk);

    auto checkPrologue = [&](ac7::u32 rva, const ac7::u8* expected, std::size_t len) {
        ac7::u8 buf[32] = {};
        readAt(rva, buf, len);
        CHECK(std::memcmp(buf, expected, len) == 0);
    };

    // Loadout Sync (11 hooks)
    checkPrologue(ac7::rva::UNimbusGameInstance_SetPlaneAndSWP,    ac7::kPrologue_SetPlaneAndSWP,           sizeof(ac7::kPrologue_SetPlaneAndSWP));
    checkPrologue(ac7::rva::AHangarManager_SpawnLoadedPlayerPlane, ac7::kPrologue_SpawnLoadedPlayerPlane,   sizeof(ac7::kPrologue_SpawnLoadedPlayerPlane));
    checkPrologue(ac7::rva::GetPlayerPlaneDataRow,                 ac7::kPrologue_GetPlayerPlaneDataRow,    sizeof(ac7::kPrologue_GetPlayerPlaneDataRow));
    checkPrologue(ac7::rva::GetPlaneSpWeaponID,                    ac7::kPrologue_GetPlaneSpWeaponID,       sizeof(ac7::kPrologue_GetPlaneSpWeaponID));
    checkPrologue(ac7::rva::GetPlaneSpWeaponStringID,              ac7::kPrologue_GetPlaneSpWeaponStringID, sizeof(ac7::kPrologue_GetPlaneSpWeaponStringID));
    checkPrologue(ac7::rva::LocalizedTextManager_FindString,       ac7::kPrologue_FindLocalizedString,      sizeof(ac7::kPrologue_FindLocalizedString));
    checkPrologue(ac7::rva::UHangarStatusWidget_Tick,              ac7::kPrologue_HangarStatusWidgetTick,   sizeof(ac7::kPrologue_HangarStatusWidgetTick));
    checkPrologue(ac7::rva::UHangarStatusWidget_Tick2,             ac7::kPrologue_HangarStatusWidgetTick2,  sizeof(ac7::kPrologue_HangarStatusWidgetTick2));
    checkPrologue(ac7::rva::Viewer_SetWeaponLabel,                 ac7::kPrologue_ViewerSetWeaponLabel,     sizeof(ac7::kPrologue_ViewerSetWeaponLabel));
    checkPrologue(ac7::rva::Parts_ComputePreviewWeaponAmmoCount,   ac7::kPrologue_ComputePreviewAmmo,       sizeof(ac7::kPrologue_ComputePreviewAmmo));
    checkPrologue(ac7::rva::execSetSelectedPlaneSkinNo,            ac7::kPrologue_ExecSetSelectedPlaneSkinNo, sizeof(ac7::kPrologue_ExecSetSelectedPlaneSkinNo));

    // Weapon Identity & HUD (3 hooks)
    checkPrologue(ac7::rva::UHUDMessageWidget_ShowMessage,         ac7::kPrologue_UHUDMessageWidget_ShowMessage,        sizeof(ac7::kPrologue_UHUDMessageWidget_ShowMessage));
    checkPrologue(ac7::rva::Parts_CheckHangarWeaponCompatibility,  ac7::kPrologue_Parts_CheckHangarWeaponCompatibility, sizeof(ac7::kPrologue_Parts_CheckHangarWeaponCompatibility));
    checkPrologue(ac7::rva::UWeaponActivator_Initialize,           ac7::kPrologue_UWeaponActivator_Initialize,          sizeof(ac7::kPrologue_UWeaponActivator_Initialize));

    // Shared (1 hook)
    checkPrologue(ac7::rva::UGameDataManager_LoadDataTables,       ac7::kPrologue_UGameDataManager_LoadDataTables,      sizeof(ac7::kPrologue_UGameDataManager_LoadDataTables));

    // FixDropTankGunSound (1 hook)
    checkPrologue(ac7::rva::UWeaponActivator_NotifyWeaponActivate, ac7::kPrologue_UWeaponActivator_NotifyWeaponActivate, sizeof(ac7::kPrologue_UWeaponActivator_NotifyWeaponActivate));

    // Verify all 3 relocated instruction targets match declared RVAs.
    ac7::i32 disp = 0;
    std::memcpy(&disp, ac7::kPrologue_GetPlayerPlaneDataRow + 13, 4);
    CHECK(ac7::rva::GetPlayerPlaneDataRow + 17u + static_cast<ac7::u32>(disp) == ac7::rva::g_GameDataManager);

    ac7::i32 rel1 = 0;
    std::memcpy(&rel1, ac7::kPrologue_HangarStatusWidgetTick + 10, 4);
    CHECK(ac7::rva::UHangarStatusWidget_Tick + 14u + static_cast<ac7::u32>(rel1) == ac7::rva::UHangarStatusWidget_PreTick);

    ac7::i32 rel2 = 0;
    std::memcpy(&rel2, ac7::kPrologue_HangarStatusWidgetTick2 + 10, 4);
    CHECK(ac7::rva::UHangarStatusWidget_Tick2 + 14u + static_cast<ac7::u32>(rel2) == ac7::rva::UHangarStatusWidget_PreTick);
}

} // namespace

int main(int argc, char** argv) {
    TestTrampolines();
    TestLoadoutSyncAndCache();
    TestWeaponIdentityAndToasts();
    TestUnlimitedMaxLoadedCount();
    TestFixDropTankGunSound();
    if (argc > 1) {
        TestImagePrologues(argv[1]);
    }
    if (g_Failures != 0) {
        std::fprintf(stderr, "FAILED with %d error(s).\n", g_Failures);
        return 1;
    }
    std::printf("ALL TESTS PASSED%s.\n",
        argc > 1 ? " (including reference image GUID, 16-prologue & 3-relocation check)" : "");
    return 0;
}
