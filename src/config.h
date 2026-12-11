#pragma once

// TrueOrdnance unified configuration, per-field rule layering, weapon/aux token resolution,
// upgrade-parts donor lookup tables, HUD toast rewriter, and persistent disk cache.
// Pure C++ (zero external dependencies), compiles cleanly under MSVC v140+.

#include "ac7_offsets.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cfg {

using ac7::FPartsWeaponCategoryEntry;
using ac7::i32;
using ac7::u8;
using ac7::u64;

inline std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

inline std::string WideToLowerAscii(const wchar_t* ws, int maxChars = 256) {
    std::string out;
    if (!ws) {
        return out;
    }
    for (int i = 0; i < maxChars && ws[i] != L'\0'; ++i) {
        const wchar_t ch = ws[i];
        if (ch < 0x80) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        } else {
            out.push_back('?');
        }
    }
    return out;
}

inline std::wstring AsciiToWide(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    return out;
}

inline std::string Trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

inline std::string StripUtf8Bom(const std::string& s) {
    if (s.size() >= 3
        && static_cast<unsigned char>(s[0]) == 0xEF
        && static_cast<unsigned char>(s[1]) == 0xBB
        && static_cast<unsigned char>(s[2]) == 0xBF) {
        return s.substr(3);
    }
    return s;
}

inline std::string StripQuotes(const std::string& s) {
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

inline bool ParseBoolValue(const std::string& raw, bool defaultVal) {
    const std::string v = ToLowerAscii(Trim(raw));
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        return false;
    }
    return defaultVal;
}

inline bool ParseIntStrict(const std::string& raw, i32& out) {
    const std::string s = Trim(raw);
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0') {
        return false;
    }
    out = static_cast<i32>(v);
    return true;
}

inline bool CaseInsensitiveLess(const std::string& a, const std::string& b) {
    const std::size_t n = (a.size() < b.size()) ? a.size() : b.size();
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb;
        }
    }
    return a.size() < b.size();
}

inline u64 MakePlaneSkinKey(i32 planeId, i32 skinNo) {
    return (static_cast<u64>(static_cast<std::uint32_t>(planeId)) << 32)
        | static_cast<u64>(static_cast<std::uint32_t>(skinNo));
}

// Strips trailing `_C` / `_c` and any path prefix from a UE class name.
inline std::string NormalizeClassShortName(const std::string& raw) {
    std::string s = Trim(raw);
    const std::size_t sep = s.find_last_of("/. ");
    if (sep != std::string::npos) {
        s = s.substr(sep + 1);
    }
    s = ToLowerAscii(s);
    if (s.size() > 2 && s[s.size() - 2] == '_' && s[s.size() - 1] == 'c') {
        s.erase(s.size() - 2);
    }
    return s;
}

// Checks whether a class short name (with or without `_C`) is the base pawn for planeStringId.
// Supports underscores (`f15_mtd`) and `s<digits>` plane codes (`s44`, `s32`, `s75`).
inline bool IsBasePawnClassName(const std::string& rawClassName, const std::string& planeStringIdLower) {
    const std::string norm = NormalizeClassShortName(rawClassName);
    if (norm.empty()) {
        return false;
    }
    if (!planeStringIdLower.empty()) {
        return norm == ("aceplayerpawn_" + planeStringIdLower);
    }
    if (norm.compare(0, 14, "aceplayerpawn_") != 0 || norm.size() <= 14) {
        return false;
    }
    // Reject trailing skin suffix `_s<digits>` strictly AFTER `aceplayerpawn_` (`us >= 14`).
    const std::size_t us = norm.rfind("_s");
    if (us != std::string::npos && us >= 14 && us + 2 < norm.size()) {
        bool allDigits = true;
        for (std::size_t i = us + 2; i < norm.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(norm[i]))) {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            return false;
        }
    }
    return true;
}

// Extracts PlaneStringID from `AcePlayerPawn_<id>` or `AcePlayerPawn_<id>_sNN[_C]`,
// preserving underscores inside `<id>` (e.g. `AcePlayerPawn_f15_mtd_s12_C` -> `f15_mtd`).
inline std::string ExtractPlaneStringFromPawnClass(const std::string& rawClassName) {
    std::string norm = NormalizeClassShortName(rawClassName);
    const std::string prefix = "aceplayerpawn_";
    if (norm.compare(0, prefix.size(), prefix) != 0) {
        return {};
    }
    std::string body = norm.substr(prefix.size());
    const std::size_t us = body.rfind("_s");
    if (us != std::string::npos && us > 0 && us + 2 < body.size()) {
        bool allDigits = true;
        for (std::size_t i = us + 2; i < body.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(body[i]))) {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            body.erase(us);
        }
    }
    return body;
}

// Parses hangar 1-based SkinSlot spec ("All", "*", "12", "2, 3, 5-12") into 0-based skinNos.
inline void ParseSkinSlotSpec(const std::string& raw, bool isZeroBased, bool& outAll, std::unordered_set<i32>& outSkinNos) {
    const std::string lower = ToLowerAscii(Trim(StripQuotes(raw)));
    if (lower.empty()) {
        return;
    }
    if (lower == "all" || lower == "*") {
        outAll = true;
        return;
    }
    std::stringstream ss(lower);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok = Trim(tok);
        if (tok.empty()) {
            continue;
        }
        if (tok == "all" || tok == "*") {
            outAll = true;
            continue;
        }
        const std::size_t dash = tok.find('-');
        if (dash != std::string::npos && dash > 0) {
            i32 a = 0, b = 0;
            if (ParseIntStrict(tok.substr(0, dash), a) && ParseIntStrict(tok.substr(dash + 1), b)) {
                if (a > b) {
                    std::swap(a, b);
                }
                if (b - a <= 256) {
                    for (i32 v = a; v <= b; ++v) {
                        const i32 s = isZeroBased ? v : (v - 1);
                        if (s >= 0) {
                            outSkinNos.insert(s);
                        }
                    }
                }
            }
        } else {
            i32 v = 0;
            if (ParseIntStrict(tok, v)) {
                const i32 s = isZeroBased ? v : (v - 1);
                if (s >= 0) {
                    outSkinNos.insert(s);
                }
            }
        }
    }
}

// ---------- Custom Weapon Identity tables & HUD toast helpers ----------

// Resolves a vanilla WeaponStringID (lower-case) to its exact 5-byte
// g_PartsWeaponCategoryTable tuple verified from 0x0084f3a0.
inline bool ResolveVanillaDonorTuple(const std::string& nameLower, FPartsWeaponCategoryEntry& out) {
    struct NamedTuple { const char* Name; FPartsWeaponCategoryEntry Tuple; };
    static constexpr NamedTuple kTable[] = {
        { "mg",       {  1,  0,  0,  0,  1 } },
        { "msl",      {  2,  2,  0,  0,  0 } },
        { "4aam",     {  3,  3,  0,  0,  0 } },
        { "6aam",     {  3,  3,  0,  0,  0 } },
        { "8aam",     {  3,  3,  0,  0,  0 } },
        { "hcaa",     {  3,  3,  0,  0,  0 } },
        { "hpaa",     {  3,  3,  0,  0,  0 } },
        { "hvaa",     {  3,  3,  0,  0,  0 } },
        { "laam",     {  3,  3,  0,  0,  0 } },
        { "qaam",     {  3,  3,  0,  0,  0 } },
        { "saam",     {  3,  3,  0,  0,  0 } },
        { "sasm",     {  3,  3,  0,  0,  0 } },
        { "aam",      {  3,  3,  0,  0,  0 } }, // shorthand alias
        { "4agm",     {  4,  4,  0,  0,  0 } },
        { "8agm",     {  4,  4,  0,  0,  0 } },
        { "lacm",     {  4,  4,  0,  0,  0 } },
        { "lagm",     {  4,  4,  0,  0,  0 } },
        { "lasm",     {  4,  4,  0,  0,  0 } },
        { "agm",      {  4,  4,  0,  0,  0 } }, // shorthand alias
        { "mgp",      {  5,  0,  0,  0,  5 } },
        { "gpb",      {  6,  0,  6,  0,  0 } },
        { "sffs",     {  6,  0,  6,  0,  0 } },
        { "sod",      {  6,  0,  6,  0,  0 } },
        { "ugb",      {  6,  0,  6,  0,  0 } },
        { "xsdb",     {  6,  0,  6,  0,  0 } },
        { "faeb",     {  6,  0,  6,  0,  0 } },
        { "bomb",     {  6,  0,  6,  0,  0 } }, // shorthand alias
        { "eml",      {  7,  0,  0,  0,  7 } },
        { "rkt",      {  8,  8,  0,  0,  0 } },
        { "grkt",     {  9,  9,  0,  0,  0 } },
        { "plsl",     { 10,  0,  0, 10, 10 } },
        { "tls",      { 11,  0,  0, 11,  0 } },
        { "uav",      { 12,  0,  0,  0,  0 } },
        { "uav_plsl", { 13,  0,  0,  0, 13 } },
        { "pgun",     { 14,  0,  0,  0, 14 } },
        { "mpbm",     { 15, 15,  0,  0,  0 } },
        { "mstm",     { 15, 15,  0,  0,  0 } },
        { "admm",     { 15, 15,  0,  0,  0 } },
        { "ecm",      {  0,  0,  0,  0,  0 } },
        { "none",     {  0,  0,  0,  0,  0 } },
    };
    for (const NamedTuple& item : kTable) {
        if (nameLower == item.Name) {
            out = item.Tuple;
            return true;
        }
    }
    return false;
}

// Heuristic hangar fallback from FPlayerWeaponDataTable::WeaponDurabilityCategory (+0x21).
// Ambiguous categories (Cat00/Cat01/Cat04/Cat09) return false so they wait for .ini or live CDO capture.
inline bool InferTupleFromDurabilityCategory(u8 durCat, FPartsWeaponCategoryEntry& out) {
    switch (durCat) {
    case 2:  out = {  5,  0,  0,  0,  5 }; return true; // MGP
    case 3:  out = {  3,  3,  0,  0,  0 }; return true; // AAM (4aam, 6aam, 8aam, laam, qaam, ...)
    case 5:  out = {  4,  4,  0,  0,  0 }; return true; // AGM (4agm, 8agm, lacm, lagm, lasm)
    case 6:  out = {  6,  0,  6,  0,  0 }; return true; // Guided bomb (gpb, xsdb, ...)
    case 7:  out = {  6,  0,  6,  0,  0 }; return true; // Unguided/cluster bomb (ugb, sffs, faeb, ...)
    case 8:  out = {  8,  8,  0,  0,  0 }; return true; // Rocket (rkt; grkt refined on mission load)
    case 10: out = {  7,  0,  0,  0,  7 }; return true; // EML
    case 14: out = { 15, 15,  0,  0,  0 }; return true; // MPBM / MSTM / ADMM
    case 15: out = { 12,  0,  0,  0,  0 }; return true; // UAV
    default: return false;
    }
}

// Returns true for vanilla EWeaponIDs that have hardcoded `+0x3b0` gameplay checks in Ace7Game.exe.
// Standard AAMs, AGMs (incl. LACM), and standard bombs (GPB/UGB/XSDB/SFFS/SOD parent) return false.
inline bool IsSpecialCaseDonorWeaponID(u8 wid) {
    switch (wid) {
    case 0:   // WID_mg
    case 7:   // WID_eml
    case 9:   // WID_grkt
    case 17:  // WID_mgp
    case 19:  // WID_rkt
    case 25:  // WID_tls
    case 26:  // WID_uav
    case 29:  // WID_faeb
    case 31:  // WID_ecm
    case 32:  // WID_pgun
    case 34:  // WID_admm
    case 100: // WID_tgtp
    case 101: // WID_uav_plsl
    case 104: // WID_droptank
        return true;
    default:
        return false;
    }
}

// Rewrites vanilla hardcoded ASCII weapon tokens in UHUDMessageWidget::ActiveWeaponMessageText:
//   0x2B (43): "<Wpn>1 MSL"      -> "<Wpn>1 <mainName>"
//   0x2D (45): "GUN <Empty>"     -> "<gunName> <Empty>"
//   0x2E (46): "MSL <Reloading>" -> "<mainName> <Reloading>"
// Preserves localized surrounding text in all languages and avoids mutating Messages[] templates.
inline bool TryRewriteHudWeaponToast(
    u8 msgId,
    const std::wstring& currentText,
    const std::wstring& weaponName,
    std::wstring& outRewritten)
{
    if (weaponName.empty() || weaponName == L"(DUMMY)") {
        return false;
    }
    if (msgId == ac7::kHudMsg_Weapon1Select) {
        if (weaponName == L"MSL" || currentText.size() < 4) {
            return false;
        }
        if (currentText.compare(currentText.size() - 4, 4, L" MSL") != 0) {
            return false;
        }
        outRewritten = currentText.substr(0, currentText.size() - 3) + weaponName;
        return true;
    }
    if (msgId == ac7::kHudMsg_GunEmpty) {
        if (weaponName == L"GUN" || currentText.size() < 4) {
            return false;
        }
        if (currentText.compare(0, 4, L"GUN ") != 0) {
            return false;
        }
        outRewritten = weaponName + currentText.substr(3);
        return true;
    }
    if (msgId == ac7::kHudMsg_MslReloading) {
        if (weaponName == L"MSL" || currentText.size() < 4) {
            return false;
        }
        if (currentText.compare(0, 4, L"MSL ") != 0) {
            return false;
        }
        outRewritten = weaponName + currentText.substr(3);
        return true;
    }
    return false;
}

// ---------- Loadout rules, live PWDT index & token resolution ----------

struct LoadoutRule {
    std::string SourceFile;
    std::string SortKey;
    std::string Name;
    std::string PlaneStringID; // lower-case, optional if PlaneID >= 0
    i32         PlaneID;       // -1 if only PlaneStringID supplied
    bool        AllSkins;
    std::unordered_set<i32> SkinNos; // 0-based (SkinSlot - 1)
    i32         ScanSpwIds;    // -1 = inherit default, 0 = false, 1 = true
    bool        FromPerSkinDir;

    bool        HasSpwId[3];
    std::string SpwId[3];      // lower-case WeaponStringID
    bool        HasGunId;
    std::string GunId;         // optional GunWeaponID label override (e.g. pgun, mg, mgp)
    bool        HasMainId;
    std::string MainId;        // optional MainWeaponID label/ammo override (e.g. mstm, qaam)
    bool        HasSpwAmmo[3];
    i32         SpwAmmo[3];
    bool        HasGunAmmo;
    i32         GunAmmo;
    bool        HasMainAmmo;
    i32         MainAmmo;
    bool        HasFlareAmmo;
    i32         FlareAmmo;

    LoadoutRule()
        : PlaneID(-1), AllSkins(false), ScanSpwIds(-1), FromPerSkinDir(false),
          HasGunId(false), HasMainId(false),
          HasGunAmmo(false), GunAmmo(0), HasMainAmmo(false), MainAmmo(0),
          HasFlareAmmo(false), FlareAmmo(0)
    {
        for (int i = 0; i < 3; ++i) {
            HasSpwId[i] = false;
            HasSpwAmmo[i] = false;
            SpwAmmo[i] = 0;
        }
    }

    bool HasAnyPayload() const {
        return HasSpwId[0] || HasSpwId[1] || HasSpwId[2]
            || HasGunId || HasMainId
            || HasSpwAmmo[0] || HasSpwAmmo[1] || HasSpwAmmo[2]
            || HasGunAmmo || HasMainAmmo || HasFlareAmmo
            || ScanSpwIds != -1;
    }
};

struct DiscoveredLoadout {
    std::string SpwId[3];
    std::string ClassShort[3];
};

struct DiscoveredAuxLoadout {
    std::string GunId;     // empty if matches PPDT GunCaliber default (mg / pgun)
    std::string MainId;    // empty if matches default msl
    std::string GunClass;
    std::string MainClass;
};

struct BaseSlotCache {
    std::string ClassShort[3];
};

struct EffectiveLoadout {
    bool        AnyOverride;
    bool        HasSpwId[3];
    std::string SpwId[3];
    bool        HasSpwAmmo[3];
    i32         SpwAmmo[3];
    bool        HasGunAmmo;
    i32         GunAmmo;
    bool        HasMainAmmo;
    i32         MainAmmo;
    bool        HasFlareAmmo;
    i32         FlareAmmo;
    bool        AllowAutoScan;

    EffectiveLoadout()
        : AnyOverride(false), HasGunAmmo(false), GunAmmo(0),
          HasMainAmmo(false), MainAmmo(0), HasFlareAmmo(false), FlareAmmo(0),
          AllowAutoScan(true)
    {
        for (int i = 0; i < 3; ++i) {
            HasSpwId[i] = false;
            HasSpwAmmo[i] = false;
            SpwAmmo[i] = 0;
        }
    }
};

struct PwdtIndex {
    std::unordered_map<std::string, i32> StringToId;
    std::unordered_map<i32, std::string> IdToString;
    std::size_t SourceHash = 0;

    void Clear() {
        StringToId.clear();
        IdToString.clear();
        SourceHash = 0;
    }

    void Add(i32 wid, const std::string& lowerStr) {
        if (!lowerStr.empty()) {
            StringToId[lowerStr] = wid;
            if (IdToString.find(wid) == IdToString.end()) {
                IdToString[wid] = lowerStr;
            }
        }
    }
};

inline std::string MatchLongestPrefixKey(
    const std::string& normClass,
    const std::unordered_map<std::string, std::string>& map,
    bool requirePlwpPrefix)
{
    auto exact = map.find(normClass);
    if (exact != map.end()) {
        return exact->second;
    }
    if (normClass.compare(0, 5, "plwp_") != 0) {
        return {};
    }
    const std::string body = normClass.substr(5);
    std::vector<std::string> parts;
    std::stringstream ss(body);
    std::string part;
    while (std::getline(ss, part, '_')) {
        if (!part.empty()) {
            parts.push_back(part);
        }
    }
    for (std::size_t count = parts.size(); count >= 1; --count) {
        std::string key = requirePlwpPrefix ? "plwp_" : "";
        for (std::size_t i = 0; i < count; ++i) {
            if (i > 0) {
                key.push_back('_');
            }
            key += parts[i];
        }
        auto it = map.find(key);
        if (it != map.end()) {
            return it->second;
        }
    }
    return {};
}

// Resolves a single SPW Blueprint slot to its WeaponStringID without an offline .pak scanner.
// Priority:
//   1. Base-pawn preserve (hangar-only / custom SPW safety; also keeps stock PPDT when CDO is unloaded)
//   2. Manual [Aliases] longest prefix (`plwp_*` or exact class short name)
//   3. Live PWDT longest prefix for CUSTOM WeaponIDs 35..99 (variation BPs keep donor vanilla CDO WID)
//   4. Live CDO EWeaponID -> PWDT WeaponStringID (beats mismatched vanilla filenames like plwp_rkt -> WID_grkt)
//   5. Live PWDT longest prefix for vanilla WeaponIDs (fallback only when CDO WeaponID is unavailable)
//   6. Stock PPDT fallback
inline std::string ResolveWeaponSlotToken(
    const std::string& rawClassName,
    i32 cdoWeaponId,
    const std::string& stockPpdtSpwLower,
    bool slotMatchesBaseClass,
    bool isBasePawnSkin,
    const std::unordered_map<std::string, std::string>& manualAliases,
    const PwdtIndex& pwdt,
    const char** outSource = nullptr,
    bool detectBaseSkinSwaps = false)
{
    auto ret = [&](const std::string& val, const char* src) {
        if (outSource) {
            *outSource = src;
        }
        return val;
    };

    const std::string norm = NormalizeClassShortName(rawClassName);

    i32 stockWid = -1;
    if (!stockPpdtSpwLower.empty()) {
        auto sit = pwdt.StringToId.find(stockPpdtSpwLower);
        if (sit != pwdt.StringToId.end()) {
            stockWid = sit->second;
        }
    }

    if (slotMatchesBaseClass && !stockPpdtSpwLower.empty()) {
        return ret(stockPpdtSpwLower, "base_keep");
    }

    if (isBasePawnSkin && !stockPpdtSpwLower.empty()) {
        if (!detectBaseSkinSwaps) {
            return ret(stockPpdtSpwLower, "base_keep_ppdt");
        }
        if (stockWid >= ac7::kMinCustomWeaponID && stockWid <= ac7::kMaxCustomWeaponID) {
            return ret(stockPpdtSpwLower, "base_keep_custom");
        }
        if (cdoWeaponId < 0 || cdoWeaponId == ac7::kWeaponID_None) {
            return ret(stockPpdtSpwLower, "base_keep_nocdo");
        }
        if (stockWid >= 0 && stockWid == cdoWeaponId) {
            return ret(stockPpdtSpwLower, "base_keep_wid");
        }
    }

    if (!norm.empty()) {
        const std::string alias = MatchLongestPrefixKey(norm, manualAliases, true);
        if (!alias.empty()) {
            return ret(alias, "alias");
        }
    }

    std::string prefixMatch;
    i32 prefixWid = -1;
    if (norm.compare(0, 5, "plwp_") == 0) {
        const std::string body = norm.substr(5);
        std::vector<std::string> parts;
        std::stringstream ss(body);
        std::string part;
        while (std::getline(ss, part, '_')) {
            if (!part.empty()) {
                parts.push_back(part);
            }
        }
        for (std::size_t count = parts.size(); count >= 1; --count) {
            std::string cand;
            for (std::size_t i = 0; i < count; ++i) {
                if (i > 0) {
                    cand.push_back('_');
                }
                cand += parts[i];
            }
            auto pit = pwdt.StringToId.find(cand);
            if (pit != pwdt.StringToId.end()) {
                prefixMatch = cand;
                prefixWid = pit->second;
                break;
            }
        }
    }

    if (!prefixMatch.empty()
        && prefixWid >= ac7::kMinCustomWeaponID
        && prefixWid <= ac7::kMaxCustomWeaponID) {
        return ret(prefixMatch, "live_pwdt_custom");
    }

    if (cdoWeaponId >= 0 && cdoWeaponId != ac7::kWeaponID_None) {
        auto wit = pwdt.IdToString.find(cdoWeaponId);
        if (wit != pwdt.IdToString.end() && !wit->second.empty()) {
            return ret(wit->second, "cdo_wid");
        }
    }

    if (!prefixMatch.empty()) {
        return ret(prefixMatch, "live_pwdt_vanilla");
    }

    if (!stockPpdtSpwLower.empty()) {
        return ret(stockPpdtSpwLower, "fallback_stock");
    }
    return ret({}, "unresolved");
}

// Resolves a plane's GUN (`MachineGunClass` @ +0x120) or MSL (`MainWeaponClass` @ +0x130) slot
// from [Aliases], custom PWDT prefix (35..99), or authoritative CDO EWeaponID (+0x3B0).
// Returns empty string when it matches `defaultTokenLower` or when the CDO is not loaded.
inline std::string ResolveAuxWeaponSlotToken(
    const std::string& rawClassName,
    i32 cdoWeaponId,
    const std::string& defaultTokenLower,
    const std::unordered_map<std::string, std::string>& manualAliases,
    const PwdtIndex& pwdt,
    const char** outSource = nullptr)
{
    auto ret = [&](const std::string& val, const char* src) {
        if (outSource) {
            *outSource = src;
        }
        return (val == defaultTokenLower) ? std::string() : val;
    };

    const std::string norm = NormalizeClassShortName(rawClassName);

    if (!norm.empty()) {
        const std::string alias = MatchLongestPrefixKey(norm, manualAliases, true);
        if (!alias.empty()) {
            return ret(alias, "alias");
        }
    }

    if (norm.compare(0, 5, "plwp_") == 0) {
        const std::string body = norm.substr(5);
        std::vector<std::string> parts;
        std::stringstream ss(body);
        std::string part;
        while (std::getline(ss, part, '_')) {
            if (!part.empty()) {
                parts.push_back(part);
            }
        }
        for (std::size_t count = parts.size(); count >= 1; --count) {
            std::string cand;
            for (std::size_t i = 0; i < count; ++i) {
                if (i > 0) {
                    cand.push_back('_');
                }
                cand += parts[i];
            }
            auto pit = pwdt.StringToId.find(cand);
            if (pit != pwdt.StringToId.end()
                && pit->second >= ac7::kMinCustomWeaponID
                && pit->second <= ac7::kMaxCustomWeaponID) {
                return ret(cand, "live_pwdt_custom");
            }
        }
    }

    if (cdoWeaponId >= 0 && cdoWeaponId != ac7::kWeaponID_None) {
        auto wit = pwdt.IdToString.find(cdoWeaponId);
        if (wit != pwdt.IdToString.end() && !wit->second.empty()) {
            return ret(wit->second, "cdo_wid");
        }
    }

    if (outSource) {
        *outSource = "default";
    }
    return {};
}

inline int ParseSyncVanillaHudMode(const std::string& raw, int fallback) {
    const std::string l = ToLowerAscii(Trim(raw));
    if (l == "0" || l == "false" || l == "off" || l == "no") {
        return 0;
    }
    if (l == "1" || l == "true" || l == "on" || l == "yes" || l == "explicit" || l == "alias") {
        return 1;
    }
    if (l == "2" || l == "auto" || l == "all") {
        return 2;
    }
    return fallback;
}

// Returns true when `rawClassName` uses a standard stock vanilla prefix matching `donorStrLower`
// (e.g. `plwp_lacm_a0` for `lacm`, `plwp_ecmp_x1` for `ecm`, `plwp_weaponuav` for `uav`).
// Used by SyncVanillaHudNames = 2 so unedited whole-plane vanilla swap mods are not mislabeled.
inline bool IsStockVanillaBlueprintName(const std::string& rawClassName, const std::string& donorStrLower) {
    const std::string norm = NormalizeClassShortName(rawClassName);
    if (norm.empty() || donorStrLower.empty()) {
        return false;
    }
    auto hasPrefix = [&](const std::string& tok) -> bool {
        const std::string p = "plwp_" + tok;
        return norm == p || (norm.size() > p.size() && norm.compare(0, p.size(), p) == 0 && norm[p.size()] == '_');
    };
    if (hasPrefix(donorStrLower)) {
        return true;
    }
    if (donorStrLower == "ecm" && hasPrefix("ecmp")) {
        return true;
    }
    if (donorStrLower == "uav" && hasPrefix("weaponuav")) {
        return true;
    }
    if (donorStrLower == "mg" && hasPrefix("gun")) {
        return true;
    }
    return false;
}

// Resolves a HUD-only display token override for UWeaponActivator::CachedWeaponNames[0..2] (+0x430)
// without altering Blueprint CDO WeaponIDs, stats, or firing behavior.
//   mode == 0 : disabled.
//   mode == 1 : explicit triggers only (INI/Lua config rule override or [Aliases] / aliases_manual.lua).
//   mode == 2 : explicit triggers + automatic non-stock addon PPDT vanilla mismatch (SPW slot only).
// Always skips `tgtp` (WeaponID >= 100) and custom SPW targets 35..99 (already synced on CDO).
inline std::string ResolveHudNameOverrideToken(
    int mode,
    const std::string& rawClassName,
    i32 cdoWeaponId,
    const std::string& explicitRuleTokenLower,
    i32 effectiveDtWeaponId,
    bool isSpwSlot,
    const std::unordered_map<std::string, std::string>& manualAliases,
    const PwdtIndex& pwdt,
    const char** outSource = nullptr)
{
    auto ret = [&](const std::string& val, const char* src) {
        if (outSource) {
            *outSource = src;
        }
        return val;
    };

    if (mode <= 0) {
        return ret({}, "off");
    }

    // Custom SPW targets (35..99) are already handled by CDO sync inside WeaponActivator_Initialize.
    if (isSpwSlot
        && effectiveDtWeaponId >= ac7::kMinCustomWeaponID
        && effectiveDtWeaponId <= ac7::kMaxCustomWeaponID) {
        return ret({}, "custom_cdo_handled");
    }

    auto acceptExplicitToken = [&](const std::string& tok) -> bool {
        if (tok.empty()) {
            return false;
        }
        auto it = pwdt.StringToId.find(tok);
        if (it == pwdt.StringToId.end()) {
            return false;
        }
        const i32 targetWid = it->second;
        const i32 maxAllowed = isSpwSlot ? (ac7::kMinCustomWeaponID - 1) : ac7::kMaxCustomWeaponID;
        if (targetWid < 0 || targetWid > maxAllowed) {
            return false;
        }
        return cdoWeaponId < 0 || targetWid != cdoWeaponId;
    };

    if (!explicitRuleTokenLower.empty()) {
        if (acceptExplicitToken(explicitRuleTokenLower)) {
            return ret(explicitRuleTokenLower, "rule");
        }
        auto rit = pwdt.StringToId.find(explicitRuleTokenLower);
        if (rit != pwdt.StringToId.end() && cdoWeaponId >= 0 && rit->second == cdoWeaponId) {
            return ret({}, "rule_matches_cdo");
        }
    }

    const std::string norm = NormalizeClassShortName(rawClassName);
    if (!norm.empty()) {
        const std::string alias = MatchLongestPrefixKey(norm, manualAliases, true);
        if (acceptExplicitToken(alias)) {
            return ret(alias, "alias");
        }
    }

    if (isSpwSlot && mode >= 2
        && effectiveDtWeaponId >= 0
        && effectiveDtWeaponId < ac7::kMinCustomWeaponID
        && cdoWeaponId >= 0
        && effectiveDtWeaponId != cdoWeaponId) {
        auto dit = pwdt.IdToString.find(effectiveDtWeaponId);
        if (dit != pwdt.IdToString.end() && !dit->second.empty()) {
            std::string donorStr;
            auto cit = pwdt.IdToString.find(cdoWeaponId);
            if (cit != pwdt.IdToString.end()) {
                donorStr = cit->second;
            }
            if (!IsStockVanillaBlueprintName(norm, donorStr)) {
                return ret(dit->second, "auto_ppdt");
            }
        }
    }

    return ret({}, "none");
}

// Returns true when `aliasLower` is listed in UnlimitedMaxLoadedCountBlacklistAliases.
inline bool IsUnlimitedMaxLoadedCountBlacklistedAlias(
    const std::string& aliasLower,
    const std::unordered_set<std::string>& aliases)
{
    return !aliasLower.empty() && aliases.count(aliasLower) != 0;
}

// Returns true when normalized Blueprint short name begins with any listed prefix.
inline bool IsUnlimitedMaxLoadedCountBlacklistedPrefix(
    const std::string& rawClassName,
    const std::unordered_set<std::string>& prefixes)
{
    if (prefixes.empty()) {
        return false;
    }
    const std::string norm = NormalizeClassShortName(rawClassName);
    if (norm.empty()) {
        return false;
    }
    for (const std::string& prefix : prefixes) {
        if (!prefix.empty() && norm.compare(0, prefix.size(), prefix) == 0) {
            return true;
        }
    }
    return false;
}

// Resolves a weapon alias token from a Blueprint class short name (ManualAliases → PWDT
// plwp_ prefix → optional CDO WeaponID → PWDT string). Used by UnlimitedMaxLoadedCount blacklist.
inline std::string AliasFromClassShortName(
    const std::string& rawClassName,
    const std::unordered_map<std::string, std::string>& manualAliases,
    const PwdtIndex& pwdt,
    i32 cdoWeaponId = -1)
{
    const std::string norm = NormalizeClassShortName(rawClassName);
    if (!norm.empty()) {
        const std::string alias = MatchLongestPrefixKey(norm, manualAliases, true);
        if (!alias.empty()) {
            return alias;
        }
    }
    if (norm.compare(0, 5, "plwp_") == 0) {
        const std::string body = norm.substr(5);
        std::vector<std::string> parts;
        std::stringstream ss(body);
        std::string part;
        while (std::getline(ss, part, '_')) {
            if (!part.empty()) {
                parts.push_back(part);
            }
        }
        for (std::size_t count = parts.size(); count >= 1; --count) {
            std::string cand;
            for (std::size_t i = 0; i < count; ++i) {
                if (i > 0) {
                    cand.push_back('_');
                }
                cand += parts[i];
            }
            auto pit = pwdt.StringToId.find(cand);
            if (pit != pwdt.StringToId.end()) {
                return cand;
            }
        }
    }
    if (cdoWeaponId >= 0 && cdoWeaponId != ac7::kWeaponID_None) {
        auto wit = pwdt.IdToString.find(cdoWeaponId);
        if (wit != pwdt.IdToString.end() && !wit->second.empty()) {
            return wit->second;
        }
    }
    return {};
}

struct Settings {
    // [Modules] (startup-gated: skips hooking disabled subsystem entirely; restart AC7 to change).
    bool EnableLoadoutSync               = true;
    bool EnableCustomWeaponIdentity      = true;
    bool UnlimitedMaxLoadedCount         = false; // OFF by default; restart required
    bool FixDropTankGunSound             = true;  // ON by default; restart required

    // [General] — shared.
    bool VerboseLog                      = true;

    // [General] — Loadout Sync (Hangar / Viewer / shadow PPDT).
    bool AlwaysAutoSync                  = true;
    bool DetectBaseSkinSwaps             = false;
    bool SyncMainWeaponLabel             = true;
    bool SyncGunWeaponLabel              = true;
    bool SyncMainWeaponAmmoPreview       = true;
    bool SyncViewerLabels                = true;
    bool ScanOnly                        = false;
    bool UseDiskCache                    = true;
    bool BypassSaveDlcValidation         = true;
    bool AutoRefreshHangarUI             = true;

    // [General] — Custom Weapon Identity & HUD.
    bool SeedHangarPartsFromDurability   = true;
    bool FixHangarPartsOob               = true;
    bool RestoreSpecialDonorCdoAfterInit = true;
    bool SyncHudWeaponToasts             = true;
    int  SyncVanillaHudNames             = 1;    // 0=off, 1=explicit alias/rule only, 2=explicit + auto non-stock PPDT
};

struct ConfigStore {
    Settings SettingsData;

    // Loadout Sync config data.
    std::unordered_map<std::string, std::string> ManualAliases; // key lower (`plwp_foo`), val lower (`foo`)
    std::vector<LoadoutRule> Rules;

    // Custom Weapon Identity config data.
    std::unordered_map<std::string, FPartsWeaponCategoryEntry> DonorPartsOverrides;
    std::unordered_set<std::string> HudOnlyWeapons;
    std::unordered_set<std::string> ForceFullIdentityWeapons;

    // UnlimitedMaxLoadedCount blacklist (trim+lowercase; disabled 0/false/off entries are omitted).
    std::unordered_set<std::string> UnlimitedMaxLoadedCountBlacklistAliases;
    std::unordered_set<std::string> UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes;

    // Runtime & disk-cached discoveries keyed by PlaneID / (PlaneID, SkinNo).
    std::unordered_map<i32, BaseSlotCache> BaseSlots;
    std::unordered_map<u64, DiscoveredLoadout> Discovered;
    std::unordered_map<u64, DiscoveredAuxLoadout> DiscoveredAux;

    void ResetConfig() {
        SettingsData = Settings{};
        ManualAliases.clear();
        Rules.clear();
        DonorPartsOverrides.clear();
        HudOnlyWeapons.clear();
        ForceFullIdentityWeapons.clear();
        UnlimitedMaxLoadedCountBlacklistAliases.clear();
        UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.clear();
    }

    void ClearCache() {
        BaseSlots.clear();
        Discovered.clear();
        DiscoveredAux.clear();
    }

    void ParseMainIniStream(std::istream& in, int* outInvalidDonorCount = nullptr) {
        if (outInvalidDonorCount) {
            *outInvalidDonorCount = 0;
        }
        std::string section;
        std::string line;
        bool first = true;
        while (std::getline(in, line)) {
            if (first) {
                line = StripUtf8Bom(line);
                first = false;
            }
            const std::size_t cpos = line.find_first_of(";#");
            if (cpos != std::string::npos) {
                line.erase(cpos);
            }
            line = Trim(line);
            if (line.empty()) {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = ToLowerAscii(Trim(line.substr(1, line.size() - 2)));
                continue;
            }
            const std::size_t eq = line.find('=');
            std::string key;
            std::string val;
            if (eq == std::string::npos) {
                if (section == "hudonly" || section == "fullidentity") {
                    key = ToLowerAscii(line);
                    val = "1";
                } else {
                    continue;
                }
            } else {
                key = ToLowerAscii(Trim(line.substr(0, eq)));
                val = Trim(StripQuotes(Trim(line.substr(eq + 1))));
            }
            if (key.empty()) {
                continue;
            }

            if (section == "modules") {
                if (key == "enableloadoutsync") {
                    SettingsData.EnableLoadoutSync = ParseBoolValue(val, SettingsData.EnableLoadoutSync);
                } else if (key == "enablecustomweaponidentity") {
                    SettingsData.EnableCustomWeaponIdentity = ParseBoolValue(val, SettingsData.EnableCustomWeaponIdentity);
                } else if (key == "unlimitedmaxloadedcount") {
                    SettingsData.UnlimitedMaxLoadedCount = ParseBoolValue(val, SettingsData.UnlimitedMaxLoadedCount);
                } else if (key == "fixdroptankgunsound") {
                    SettingsData.FixDropTankGunSound = ParseBoolValue(val, SettingsData.FixDropTankGunSound);
                }
            } else if (section == "unlimitedmaxloadedcountblacklistaliases") {
                const std::string tok = ToLowerAscii(Trim(key));
                if (!tok.empty()) {
                    if (ParseBoolValue(val, true)) {
                        UnlimitedMaxLoadedCountBlacklistAliases.insert(tok);
                    } else {
                        UnlimitedMaxLoadedCountBlacklistAliases.erase(tok);
                    }
                }
            } else if (section == "unlimitedmaxloadedcountblacklistblueprintprefixes") {
                const std::string tok = ToLowerAscii(Trim(key));
                if (!tok.empty()) {
                    if (ParseBoolValue(val, true)) {
                        UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.insert(tok);
                    } else {
                        UnlimitedMaxLoadedCountBlacklistBlueprintPrefixes.erase(tok);
                    }
                }
            } else if (section == "general" || section.empty()) {
                if (key == "verboselog" || key == "verboselogging") {
                    SettingsData.VerboseLog = ParseBoolValue(val, SettingsData.VerboseLog);
                } else if (key == "alwaysautosync") {
                    SettingsData.AlwaysAutoSync = ParseBoolValue(val, SettingsData.AlwaysAutoSync);
                } else if (key == "detectbaseskinswaps") {
                    SettingsData.DetectBaseSkinSwaps = ParseBoolValue(val, SettingsData.DetectBaseSkinSwaps);
                } else if (key == "syncmainweaponlabel") {
                    SettingsData.SyncMainWeaponLabel = ParseBoolValue(val, SettingsData.SyncMainWeaponLabel);
                } else if (key == "syncgunweaponlabel") {
                    SettingsData.SyncGunWeaponLabel = ParseBoolValue(val, SettingsData.SyncGunWeaponLabel);
                } else if (key == "syncmainweaponammopreview") {
                    SettingsData.SyncMainWeaponAmmoPreview = ParseBoolValue(val, SettingsData.SyncMainWeaponAmmoPreview);
                } else if (key == "syncviewerlabels") {
                    SettingsData.SyncViewerLabels = ParseBoolValue(val, SettingsData.SyncViewerLabels);
                } else if (key == "scanonly") {
                    SettingsData.ScanOnly = ParseBoolValue(val, SettingsData.ScanOnly);
                } else if (key == "usediskcache") {
                    SettingsData.UseDiskCache = ParseBoolValue(val, SettingsData.UseDiskCache);
                } else if (key == "bypasssavedlcvalidation") {
                    SettingsData.BypassSaveDlcValidation = ParseBoolValue(val, SettingsData.BypassSaveDlcValidation);
                } else if (key == "autorefreshhangarui") {
                    SettingsData.AutoRefreshHangarUI = ParseBoolValue(val, SettingsData.AutoRefreshHangarUI);
                } else if (key == "seedhangarpartsfromdurability") {
                    SettingsData.SeedHangarPartsFromDurability = ParseBoolValue(val, SettingsData.SeedHangarPartsFromDurability);
                } else if (key == "fixhangarpartsoob") {
                    SettingsData.FixHangarPartsOob = ParseBoolValue(val, SettingsData.FixHangarPartsOob);
                } else if (key == "restorespecialdonorcdoafterinit") {
                    SettingsData.RestoreSpecialDonorCdoAfterInit = ParseBoolValue(val, SettingsData.RestoreSpecialDonorCdoAfterInit);
                } else if (key == "synchudweapontoasts") {
                    SettingsData.SyncHudWeaponToasts = ParseBoolValue(val, SettingsData.SyncHudWeaponToasts);
                } else if (key == "syncvanillahudnames") {
                    SettingsData.SyncVanillaHudNames = ParseSyncVanillaHudMode(val, SettingsData.SyncVanillaHudNames);
                }
            } else if (section == "aliases") {
                const std::string vLower = ToLowerAscii(val);
                if (!vLower.empty()) {
                    ManualAliases[NormalizeClassShortName(key)] = vLower;
                }
            } else if (section == "donorparts") {
                FPartsWeaponCategoryEntry tuple{};
                if (ResolveVanillaDonorTuple(ToLowerAscii(val), tuple)) {
                    DonorPartsOverrides[key] = tuple;
                } else if (outInvalidDonorCount) {
                    ++(*outInvalidDonorCount);
                }
            } else if (section == "hudonly") {
                if (ParseBoolValue(val, true)) {
                    HudOnlyWeapons.insert(key);
                } else {
                    HudOnlyWeapons.erase(key);
                }
            } else if (section == "fullidentity") {
                if (ParseBoolValue(val, true)) {
                    ForceFullIdentityWeapons.insert(key);
                } else {
                    ForceFullIdentityWeapons.erase(key);
                }
            }
        }
    }

    // Parses either a native user `configs/*.ini` OR the generated legacy Lua bridge INI.
    // Supports `[f22a : 12]`, `[f22a : 2, 3, 5-12]`, `[f22a : All]`, `[110 : 12]`, `[rule_1]`.
    int ParseRuleIniStream(std::istream& in, const std::string& sourceLabel, const std::string& sortKey, bool fromPerSkinDir) {
        std::vector<LoadoutRule> parsed;
        LoadoutRule cur;
        bool inRule = false;
        std::string currentSection;

        auto flush = [&]() {
            if (!inRule) {
                return;
            }
            if ((!cur.PlaneStringID.empty() || cur.PlaneID >= 0) && cur.HasAnyPayload()) {
                if (!cur.AllSkins && cur.SkinNos.empty()) {
                    cur.AllSkins = true;
                }
                if (cur.SourceFile.empty()) {
                    cur.SourceFile = sourceLabel;
                }
                if (cur.SortKey.empty()) {
                    cur.SortKey = sortKey;
                }
                parsed.push_back(cur);
            }
            cur = LoadoutRule{};
            inRule = false;
        };

        std::string line;
        bool first = true;
        while (std::getline(in, line)) {
            if (first) {
                line = StripUtf8Bom(line);
                first = false;
            }
            const std::size_t cpos = line.find_first_of(";#");
            if (cpos != std::string::npos) {
                line.erase(cpos);
            }
            line = Trim(line);
            if (line.empty()) {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                flush();
                const std::string hdr = Trim(line.substr(1, line.size() - 2));
                currentSection = ToLowerAscii(hdr);
                if (currentSection == "general" || currentSection == "aliases" || currentSection == "modules"
                    || currentSection == "donorparts" || currentSection == "hudonly" || currentSection == "fullidentity"
                    || currentSection == "unlimitedmaxloadedcountblacklistaliases"
                    || currentSection == "unlimitedmaxloadedcountblacklistblueprintprefixes") {
                    continue;
                }
                cur = LoadoutRule{};
                cur.SourceFile = sourceLabel;
                cur.SortKey = sortKey;
                cur.FromPerSkinDir = fromPerSkinDir;
                inRule = true;

                const std::size_t colon = hdr.find(':');
                if (colon != std::string::npos) {
                    const std::string planeTok = Trim(hdr.substr(0, colon));
                    const std::string skinTok  = Trim(hdr.substr(colon + 1));
                    i32 pid = -1;
                    if (ParseIntStrict(planeTok, pid)) {
                        cur.PlaneID = pid;
                    } else if (!planeTok.empty()) {
                        cur.PlaneStringID = ToLowerAscii(planeTok);
                    }
                    ParseSkinSlotSpec(skinTok, false, cur.AllSkins, cur.SkinNos);
                } else if (currentSection.compare(0, 5, "rule_") != 0 && currentSection != "rule") {
                    i32 pid = -1;
                    if (ParseIntStrict(hdr, pid)) {
                        cur.PlaneID = pid;
                    } else if (!hdr.empty()) {
                        cur.PlaneStringID = ToLowerAscii(hdr);
                    }
                }
                continue;
            }

            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string key = ToLowerAscii(Trim(line.substr(0, eq)));
            const std::string val = Trim(StripQuotes(Trim(line.substr(eq + 1))));
            if (key.empty()) {
                continue;
            }

            if (currentSection == "modules") {
                continue; // Only main TrueOrdnance.ini controls startup-gated [Modules].
            }
            if (currentSection == "aliases") {
                const std::string vLower = ToLowerAscii(val);
                if (!vLower.empty()) {
                    ManualAliases[NormalizeClassShortName(key)] = vLower;
                }
                continue;
            }
            if (currentSection == "donorparts") {
                FPartsWeaponCategoryEntry tuple{};
                if (ResolveVanillaDonorTuple(ToLowerAscii(val), tuple)) {
                    DonorPartsOverrides[key] = tuple;
                }
                continue;
            }
            if (currentSection == "hudonly") {
                if (ParseBoolValue(val, true)) {
                    HudOnlyWeapons.insert(key);
                }
                continue;
            }
            if (currentSection == "fullidentity") {
                if (ParseBoolValue(val, true)) {
                    ForceFullIdentityWeapons.insert(key);
                }
                continue;
            }
            if (currentSection == "general") {
                if (key == "alwaysautosync") {
                    SettingsData.AlwaysAutoSync = ParseBoolValue(val, SettingsData.AlwaysAutoSync);
                } else if (key == "detectbaseskinswaps") {
                    SettingsData.DetectBaseSkinSwaps = ParseBoolValue(val, SettingsData.DetectBaseSkinSwaps);
                } else if (key == "syncmainweaponlabel") {
                    SettingsData.SyncMainWeaponLabel = ParseBoolValue(val, SettingsData.SyncMainWeaponLabel);
                } else if (key == "syncgunweaponlabel") {
                    SettingsData.SyncGunWeaponLabel = ParseBoolValue(val, SettingsData.SyncGunWeaponLabel);
                } else if (key == "syncmainweaponammopreview") {
                    SettingsData.SyncMainWeaponAmmoPreview = ParseBoolValue(val, SettingsData.SyncMainWeaponAmmoPreview);
                } else if (key == "syncviewerlabels") {
                    SettingsData.SyncViewerLabels = ParseBoolValue(val, SettingsData.SyncViewerLabels);
                } else if (key == "scanonly") {
                    SettingsData.ScanOnly = ParseBoolValue(val, SettingsData.ScanOnly);
                } else if (key == "verboselog" || key == "verboselogging") {
                    SettingsData.VerboseLog = ParseBoolValue(val, SettingsData.VerboseLog);
                }
                continue;
            }

            if (!inRule) {
                cur = LoadoutRule{};
                cur.SourceFile = sourceLabel;
                cur.SortKey = sortKey;
                cur.FromPerSkinDir = fromPerSkinDir;
                inRule = true;
            }

            i32 iv = 0;
            if (key == "source") {
                cur.SourceFile = val;
            } else if (key == "sortkey") {
                cur.SortKey = val;
            } else if (key == "fromperskin") {
                cur.FromPerSkinDir = ParseBoolValue(val, cur.FromPerSkinDir);
            } else if (key == "name") {
                cur.Name = val;
            } else if (key == "planestringid" || key == "plane") {
                cur.PlaneStringID = ToLowerAscii(val);
            } else if (key == "planeid" || key == "planenumericid") {
                if (ParseIntStrict(val, iv)) {
                    cur.PlaneID = iv;
                }
            } else if (key == "skinslot" || key == "skinslots" || key == "hangarslot" || key == "hangarslots" || key == "hangarskinlabel") {
                ParseSkinSlotSpec(val, false, cur.AllSkins, cur.SkinNos);
            } else if (key == "targetskinno" || key == "targetskinnos" || key == "skinno") {
                ParseSkinSlotSpec(val, true, cur.AllSkins, cur.SkinNos);
            } else if (key == "scanspwids") {
                cur.ScanSpwIds = ParseBoolValue(val, true) ? 1 : 0;
            } else if (key == "spweaponid1" && !val.empty()) {
                cur.HasSpwId[0] = true; cur.SpwId[0] = ToLowerAscii(val);
            } else if (key == "spweaponid2" && !val.empty()) {
                cur.HasSpwId[1] = true; cur.SpwId[1] = ToLowerAscii(val);
            } else if (key == "spweaponid3" && !val.empty()) {
                cur.HasSpwId[2] = true; cur.SpwId[2] = ToLowerAscii(val);
            } else if ((key == "gunweaponid" || key == "gunid") && !val.empty()) {
                cur.HasGunId = true; cur.GunId = ToLowerAscii(val);
            } else if ((key == "mainweaponid" || key == "mainid") && !val.empty()) {
                cur.HasMainId = true; cur.MainId = ToLowerAscii(val);
            } else if (key == "spweaponloadcount1" && ParseIntStrict(val, iv)) {
                cur.HasSpwAmmo[0] = true; cur.SpwAmmo[0] = iv;
            } else if (key == "spweaponloadcount2" && ParseIntStrict(val, iv)) {
                cur.HasSpwAmmo[1] = true; cur.SpwAmmo[1] = iv;
            } else if (key == "spweaponloadcount3" && ParseIntStrict(val, iv)) {
                cur.HasSpwAmmo[2] = true; cur.SpwAmmo[2] = iv;
            } else if (key == "gunloadcount" && ParseIntStrict(val, iv)) {
                cur.HasGunAmmo = true; cur.GunAmmo = iv;
            } else if (key == "mainweaponloadcount" && ParseIntStrict(val, iv)) {
                cur.HasMainAmmo = true; cur.MainAmmo = iv;
            } else if (key == "flareloadcount" && ParseIntStrict(val, iv)) {
                cur.HasFlareAmmo = true; cur.FlareAmmo = iv;
            }
        }
        flush();

        for (const auto& r : parsed) {
            Rules.push_back(r);
        }
        return static_cast<int>(parsed.size());
    }

    void SortRules() {
        std::stable_sort(Rules.begin(), Rules.end(), [](const LoadoutRule& a, const LoadoutRule& b) {
            if (a.FromPerSkinDir != b.FromPerSkinDir) {
                return !a.FromPerSkinDir; // base configs/ first, per_skin/ second
            }
            return CaseInsensitiveLess(a.SortKey, b.SortKey);
        });
    }

    // Computes per-field merged shadow PPDT override for (planeId, planeStringLower, skinNo).
    // If skinNo < 0, only `SkinSlot = All` rules apply (never leaks another plane's skin).
    EffectiveLoadout Evaluate(i32 planeId, const std::string& planeStringLower, i32 skinNo) const {
        EffectiveLoadout eff;
        eff.AllowAutoScan = SettingsData.AlwaysAutoSync;

        auto matchesPlane = [&](const LoadoutRule& r) -> bool {
            if (r.PlaneID >= 0 && r.PlaneID == planeId) {
                return true;
            }
            if (r.PlaneID < 0 && !r.PlaneStringID.empty() && !planeStringLower.empty()
                && r.PlaneStringID == planeStringLower) {
                return true;
            }
            return false;
        };

        auto applyRuleFields = [&](const LoadoutRule& r) {
            for (int i = 0; i < 3; ++i) {
                if (r.HasSpwId[i]) {
                    eff.HasSpwId[i] = true;
                    eff.SpwId[i] = r.SpwId[i];
                    eff.AnyOverride = true;
                }
                if (r.HasSpwAmmo[i]) {
                    eff.HasSpwAmmo[i] = true;
                    eff.SpwAmmo[i] = r.SpwAmmo[i];
                    eff.AnyOverride = true;
                }
            }
            if (r.HasGunAmmo)   { eff.HasGunAmmo = true;   eff.GunAmmo = r.GunAmmo;     eff.AnyOverride = true; }
            if (r.HasMainAmmo)  { eff.HasMainAmmo = true;  eff.MainAmmo = r.MainAmmo;   eff.AnyOverride = true; }
            if (r.HasFlareAmmo) { eff.HasFlareAmmo = true; eff.FlareAmmo = r.FlareAmmo; eff.AnyOverride = true; }
            if (r.ScanSpwIds == 0) {
                eff.AllowAutoScan = false;
            } else if (r.ScanSpwIds == 1) {
                eff.AllowAutoScan = true;
            }
        };

        for (const LoadoutRule& r : Rules) {
            if (r.AllSkins && matchesPlane(r)) {
                applyRuleFields(r);
            }
        }
        if (skinNo >= 0) {
            for (const LoadoutRule& r : Rules) {
                if (!r.AllSkins && r.SkinNos.count(skinNo) != 0 && matchesPlane(r)) {
                    applyRuleFields(r);
                }
            }
        }
        if (skinNo >= 0 && eff.AllowAutoScan) {
            auto dit = Discovered.find(MakePlaneSkinKey(planeId, skinNo));
            if (dit != Discovered.end()) {
                for (int i = 0; i < 3; ++i) {
                    if (!eff.HasSpwId[i] && !dit->second.SpwId[i].empty()) {
                        eff.HasSpwId[i] = true;
                        eff.SpwId[i] = dit->second.SpwId[i];
                        eff.AnyOverride = true;
                    }
                }
            }
        }

        return eff;
    }

    // Resolves effective GUN / MSL WeaponStringID label overrides for (planeId, planeStringLower, skinNo).
    // Falls back to cached skin 0 when `skinNo < 0` (hovering / Aircraft Viewer) or when exact skin has none.
    void EvaluateAux(
        i32 planeId,
        const std::string& planeStringLower,
        i32 skinNo,
        std::string& outGunId,
        std::string& outMainId) const
    {
        outGunId.clear();
        outMainId.clear();

        auto matchesPlane = [&](const LoadoutRule& r) -> bool {
            if (r.PlaneID >= 0 && r.PlaneID == planeId) {
                return true;
            }
            if (r.PlaneID < 0 && !r.PlaneStringID.empty() && !planeStringLower.empty()
                && r.PlaneStringID == planeStringLower) {
                return true;
            }
            return false;
        };

        for (const LoadoutRule& r : Rules) {
            if (r.AllSkins && matchesPlane(r)) {
                if (r.HasGunId)  { outGunId  = r.GunId; }
                if (r.HasMainId) { outMainId = r.MainId; }
            }
        }
        if (skinNo >= 0) {
            for (const LoadoutRule& r : Rules) {
                if (!r.AllSkins && r.SkinNos.count(skinNo) != 0 && matchesPlane(r)) {
                    if (r.HasGunId)  { outGunId  = r.GunId; }
                    if (r.HasMainId) { outMainId = r.MainId; }
                }
            }
        }

        const DiscoveredAuxLoadout* aux = nullptr;
        if (skinNo >= 0) {
            auto it = DiscoveredAux.find(MakePlaneSkinKey(planeId, skinNo));
            if (it != DiscoveredAux.end()) {
                aux = &it->second;
            }
        }
        if (!aux) {
            auto it0 = DiscoveredAux.find(MakePlaneSkinKey(planeId, 0));
            if (it0 != DiscoveredAux.end()) {
                aux = &it0->second;
            }
        }
        if (aux) {
            if (outGunId.empty() && SettingsData.SyncGunWeaponLabel && !aux->GunId.empty()) {
                outGunId = aux->GunId;
            }
            if (outMainId.empty() && SettingsData.SyncMainWeaponLabel && !aux->MainId.empty()) {
                outMainId = aux->MainId;
            }
        }
    }

    // Evaluates ONLY explicit user INI/Lua config rule weapon ID overrides (never auto-discovered cache).
    void EvaluateExplicitRuleWeaponIds(
        i32 planeId,
        const std::string& planeStringLower,
        i32 skinNo,
        std::string outSpw[3],
        std::string& outGun,
        std::string& outMain) const
    {
        outSpw[0].clear();
        outSpw[1].clear();
        outSpw[2].clear();
        outGun.clear();
        outMain.clear();

        auto matchesPlane = [&](const LoadoutRule& r) -> bool {
            if (r.PlaneID >= 0 && r.PlaneID == planeId) {
                return true;
            }
            if (r.PlaneID < 0 && !r.PlaneStringID.empty() && !planeStringLower.empty()
                && r.PlaneStringID == planeStringLower) {
                return true;
            }
            return false;
        };

        auto apply = [&](const LoadoutRule& r) {
            for (int i = 0; i < 3; ++i) {
                if (r.HasSpwId[i]) { outSpw[i] = r.SpwId[i]; }
            }
            if (r.HasGunId)  { outGun  = r.GunId; }
            if (r.HasMainId) { outMain = r.MainId; }
        };

        for (const LoadoutRule& r : Rules) {
            if (r.AllSkins && matchesPlane(r)) {
                apply(r);
            }
        }
        if (skinNo >= 0) {
            for (const LoadoutRule& r : Rules) {
                if (!r.AllSkins && r.SkinNos.count(skinNo) != 0 && matchesPlane(r)) {
                    apply(r);
                }
            }
        }
    }

    // Persistent disk cache (`TrueOrdnance_cache.ini`).
    static std::vector<std::string> SplitPipe(const std::string& s) {
        std::vector<std::string> out;
        std::size_t start = 0;
        while (start <= s.size()) {
            const std::size_t p = s.find('|', start);
            if (p == std::string::npos) {
                out.push_back(s.substr(start));
                break;
            }
            out.push_back(s.substr(start, p - start));
            start = p + 1;
        }
        return out;
    }

    int LoadCacheStream(std::istream& in) {
        ClearCache();
        std::string section;
        std::string line;
        int loaded = 0;
        while (std::getline(in, line)) {
            line = Trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = ToLowerAscii(Trim(line.substr(1, line.size() - 2)));
                continue;
            }
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string key = Trim(line.substr(0, eq));
            const std::string val = Trim(line.substr(eq + 1));
            const auto parts = SplitPipe(val);

            if (section == "baseslots" && parts.size() >= 3) {
                i32 pid = 0;
                if (ParseIntStrict(key, pid)) {
                    BaseSlotCache bc;
                    for (int i = 0; i < 3; ++i) {
                        bc.ClassShort[i] = NormalizeClassShortName(parts[i]);
                    }
                    BaseSlots[pid] = bc;
                    ++loaded;
                }
            } else if (section == "discovered" && parts.size() >= 6) {
                const std::size_t colon = key.find(':');
                i32 pid = 0, sno = 0;
                if (colon != std::string::npos
                    && ParseIntStrict(key.substr(0, colon), pid)
                    && ParseIntStrict(key.substr(colon + 1), sno)
                    && sno >= 0) {
                    DiscoveredLoadout dl;
                    for (int i = 0; i < 3; ++i) {
                        dl.SpwId[i] = ToLowerAscii(Trim(parts[i]));
                        dl.ClassShort[i] = NormalizeClassShortName(parts[i + 3]);
                    }
                    Discovered[MakePlaneSkinKey(pid, sno)] = dl;
                    ++loaded;
                }
            } else if (section == "discoveredaux" && parts.size() >= 4) {
                const std::size_t colon = key.find(':');
                i32 pid = 0, sno = 0;
                if (colon != std::string::npos
                    && ParseIntStrict(key.substr(0, colon), pid)
                    && ParseIntStrict(key.substr(colon + 1), sno)
                    && sno >= 0) {
                    DiscoveredAuxLoadout ax;
                    ax.GunId     = ToLowerAscii(Trim(parts[0]));
                    ax.MainId    = ToLowerAscii(Trim(parts[1]));
                    ax.GunClass  = NormalizeClassShortName(parts[2]);
                    ax.MainClass = NormalizeClassShortName(parts[3]);
                    if (!ax.GunId.empty() || !ax.MainId.empty()) {
                        DiscoveredAux[MakePlaneSkinKey(pid, sno)] = ax;
                        ++loaded;
                    }
                }
            }
        }
        return loaded;
    }

    void SaveCacheStream(std::ostream& out) const {
        out << "; Auto-generated by TrueOrdnance — safe to delete anytime to re-scan skins.\n";
        out << "[BaseSlots]\n";
        std::vector<i32> pids;
        pids.reserve(BaseSlots.size());
        for (const auto& kv : BaseSlots) {
            pids.push_back(kv.first);
        }
        std::sort(pids.begin(), pids.end());
        for (i32 pid : pids) {
            const BaseSlotCache& bc = BaseSlots.at(pid);
            out << pid << " = " << bc.ClassShort[0] << '|' << bc.ClassShort[1] << '|' << bc.ClassShort[2] << '\n';
        }

        out << "\n[Discovered]\n";
        std::vector<u64> dkeys;
        dkeys.reserve(Discovered.size());
        for (const auto& kv : Discovered) {
            dkeys.push_back(kv.first);
        }
        std::sort(dkeys.begin(), dkeys.end());
        for (u64 k : dkeys) {
            const i32 pid = static_cast<i32>(static_cast<std::uint32_t>(k >> 32));
            const i32 sno = static_cast<i32>(static_cast<std::uint32_t>(k & 0xFFFFFFFFu));
            const DiscoveredLoadout& dl = Discovered.at(k);
            out << pid << ':' << sno << " = "
                << dl.SpwId[0] << '|' << dl.SpwId[1] << '|' << dl.SpwId[2] << '|'
                << dl.ClassShort[0] << '|' << dl.ClassShort[1] << '|' << dl.ClassShort[2] << '\n';
        }

        if (!DiscoveredAux.empty()) {
            out << "\n[DiscoveredAux]\n";
            std::vector<u64> akeys;
            akeys.reserve(DiscoveredAux.size());
            for (const auto& kv : DiscoveredAux) {
                akeys.push_back(kv.first);
            }
            std::sort(akeys.begin(), akeys.end());
            for (u64 k : akeys) {
                const i32 pid = static_cast<i32>(static_cast<std::uint32_t>(k >> 32));
                const i32 sno = static_cast<i32>(static_cast<std::uint32_t>(k & 0xFFFFFFFFu));
                const DiscoveredAuxLoadout& ax = DiscoveredAux.at(k);
                out << pid << ':' << sno << " = "
                    << ax.GunId << '|' << ax.MainId << '|'
                    << ax.GunClass << '|' << ax.MainClass << '\n';
            }
        }
    }
};

} // namespace cfg
