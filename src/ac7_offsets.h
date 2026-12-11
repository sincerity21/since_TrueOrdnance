#pragma once

// TrueOrdnance — Verified Steam Ace7Game.exe RVAs, instruction-aligned prologues,
// and minimal ABI-exact UE 4.18 / Nimbus structure layouts.
// Target build: 2022-11-02T13:45:50Z, PDB GUID BFEE1AE9FC774087834E9CCE6D7D07CA-1.

#include <cstddef>
#include <cstdint>

namespace ac7 {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;

static constexpr u32 kExpectedTimeDateStamp = 0x6362748Eu;
static constexpr u32 kExpectedSizeOfImage   = 0x0441A000u;
static constexpr u32 kExpectedPdbAge        = 1u;
static constexpr u8  kExpectedPdbGuid[16]   = {
    0xE9, 0x1A, 0xEE, 0xBF, 0x77, 0xFC, 0x87, 0x40,
    0x83, 0x4E, 0x9C, 0xCE, 0x6D, 0x7D, 0x07, 0xCA
};

// Safe custom player EWeaponID window (avoids vanilla 0..34, child IDs 100..104,
// and the vanilla >= 102 OOB read in 0x0084c070/c350/c6f0/ca80/e8d0).
static constexpr i32 kMinCustomWeaponID = 35;
static constexpr i32 kMaxCustomWeaponID = 99;
static constexpr i32 kPartsTableCount   = 102; // 0x66 (entries 0..101)
static constexpr u8  kWeaponID_Msl      = 1u;
static constexpr u8  kWeaponID_DropTank = 0x68u; // WID_droptank (104)
static constexpr u8  kWeaponID_None     = 0xFEu;
static constexpr u8  kWeaponNumber_Gun  = 0u;
static constexpr u8  kWeaponNumber_Msl  = 1u;
static constexpr u8  kWeaponNumber_Spw  = 2u;

// UHUDMessageWidget hardcoded weapon toast IDs (HUDMessageWidget.cpp, 0x00496020).
static constexpr u8  kHudMsg_Weapon1Select = 0x2Bu; // "{HudAttack_Name_Wpn}1 MSL"
static constexpr u8  kHudMsg_GunEmpty      = 0x2Du; // "GUN {HudAttack_Name_Empty}"
static constexpr u8  kHudMsg_MslReloading  = 0x2Eu; // "MSL {HudAttack_Name_Reloading}"

// UE4 EObjectFlags bits indicating unsafe/teardown objects.
static constexpr u32 kRF_PendingKillOrDestroy = 0x00001000u | 0x00002000u | 0x00008000u | 0x00010000u;

namespace rva {
    // Loadout Sync hooks (11, gated by [Modules] EnableLoadoutSync).
    static constexpr u32 UNimbusGameInstance_SetPlaneAndSWP    = 0x003CFDD0u;
    static constexpr u32 AHangarManager_SpawnLoadedPlayerPlane = 0x00488F40u;
    static constexpr u32 GetPlayerPlaneDataRow                 = 0x004F7A10u;
    static constexpr u32 GetPlaneSpWeaponID                    = 0x004F7D40u;
    static constexpr u32 GetPlaneSpWeaponStringID              = 0x004F7E20u;
    static constexpr u32 LocalizedTextManager_FindString       = 0x00500A60u;
    static constexpr u32 UHangarStatusWidget_Tick              = 0x006EC540u;
    static constexpr u32 UHangarStatusWidget_Tick2             = 0x006EC5C0u;
    static constexpr u32 Viewer_SetWeaponLabel                 = 0x007AD010u;
    static constexpr u32 Parts_ComputePreviewWeaponAmmoCount   = 0x0084DC40u;
    static constexpr u32 execSetSelectedPlaneSkinNo            = 0x00924E50u;

    // Weapon Identity & HUD hooks (3, gated by [Modules] EnableCustomWeaponIdentity).
    static constexpr u32 UHUDMessageWidget_ShowMessage         = 0x00495880u;
    static constexpr u32 Parts_CheckHangarWeaponCompatibility  = 0x0084E8D0u;
    static constexpr u32 UWeaponActivator_Initialize           = 0x00882E40u;

    // DropTank continuous-fire audio fix (1, gated by [Modules] FixDropTankGunSound).
    // Called from DropTank activate notify (0x00821F94) as (activator, weapon, third).
    static constexpr u32 UWeaponActivator_NotifyWeaponActivate = 0x00884B80u;

    // Shared DataTable reload hook (1, installed whenever either module is enabled).
    static constexpr u32 UGameDataManager_LoadDataTables       = 0x004F7FB0u;

    // Native helpers called by TrueOrdnance (never hooked).
    static constexpr u32 GetLocalizedTextManager               = 0x003B1260u;
    static constexpr u32 GetPlaneSkinRows                      = 0x004F7B70u;
    static constexpr u32 WeaponStringIDToWeaponID              = 0x004FA370u;
    static constexpr u32 GetMissionOverride                    = 0x0051C5A0u;
    static constexpr u32 FString_CopyAssign                    = 0x0060A210u;
    static constexpr u32 UHangarStatusWidget_PreTick           = 0x006EC620u;
    static constexpr u32 UWeaponActivator_GetWeaponNameString  = 0x00882750u;
    static constexpr u32 APlayerPlane_StaticClass              = 0x00938FB0u;
    static constexpr u32 AWeaponBase_StaticClass               = 0x00968300u;
    static constexpr u32 FMemory_Free                          = 0x0099AF20u;
    static constexpr u32 UKismetSystemLibrary_GetObjectName    = 0x01818140u;

    // Exact return-address sites inside HangarWeaponsSummary_Update (0x006EFD90)
    // and VR Hangar / Viewer panel init (0x0079EEC0).
    static constexpr u32 Ret_Summary_GetPlaneRow               = 0x006EFF04u; // after call 0x4f7a10 @ 0x6efeff
    static constexpr u32 Ret_Summary_GunPgunLoc                = 0x006F0752u; // after call 0x500a60 @ 0x6f074d
    static constexpr u32 Ret_Summary_GunMgLoc                  = 0x006F0826u; // after call 0x500a60 @ 0x6f0821
    static constexpr u32 Ret_Summary_MslLoc                    = 0x006F0B10u; // after call 0x500a60 @ 0x6f0b0b
    static constexpr u32 Ret_Summary_MslAmmoPreview            = 0x006F0C6Eu; // after call 0x84dc40 @ 0x6f0c69
    static constexpr u32 Ret_Viewer_GunLabel                   = 0x0079F00Eu; // after call 0x7ad010 @ 0x79f009
    static constexpr u32 Ret_Viewer_MslLabel                   = 0x0079F097u; // after call 0x7ad010 @ 0x79f092

    // Globals.
    static constexpr u32 g_GameDataManager                     = 0x03A59B20u;
    static constexpr u32 g_PartsWeaponCategoryTable            = 0x03A6E7F0u;
    static constexpr u32 g_Engine                              = 0x03CBBC28u; // UEngine*

    // Return-address bypass ranges for save-data unlock and DLC validation so
    // per-skin virtual overrides never break unlock records or reset owned sets.
    static constexpr u32 SaveData_UnlockSpecialWeapon_Begin    = 0x003CB9C0u;
    static constexpr u32 SaveData_UnlockSpecialWeapon_End      = 0x003CBB5Eu;
    static constexpr u32 DlcValidate1_Begin                    = 0x004EF3B0u;
    static constexpr u32 DlcValidate1_End                      = 0x004EF646u;
    static constexpr u32 DlcValidate2_Begin                    = 0x004F0050u;
    static constexpr u32 DlcValidate2_End                      = 0x004F09C3u;
    static constexpr u32 DlcValidate3_Begin                    = 0x004F0B05u;
    static constexpr u32 DlcValidate3_End                      = 0x004F0FD1u;
}

// UEngine / UGameViewportClient / UWorld offsets for standalone vs online MP detection
// (ported from UniversalPSM; NetDriver non-null => online multiplayer).
static constexpr std::size_t kEngine_GameViewport      = 0x0720; // UGameViewportClient*
static constexpr std::size_t kViewport_VtblGetWorld    = 0x0138; // UWorld* (__fastcall*)(UGameViewportClient*)
static constexpr std::size_t kWorld_NetDriver          = 0x0038; // UNetDriver* (non-null in online MP)
static constexpr std::size_t kWeaponBase_MaxLoadedCount = 0x44C; // AWeaponBase::MaxLoadedCount (i32)

// Returns true when UWorld has an active UNetDriver* (online multiplayer client or listen server).
inline bool IsOnlineMultiplayerWorld(const u8* gameBase) {
    if (!gameBase) {
        return false;
    }
    const auto* engine = *reinterpret_cast<const u8* const*>(gameBase + rva::g_Engine);
    if (!engine) {
        return false;
    }
    auto* viewport = *reinterpret_cast<void* const*>(engine + kEngine_GameViewport);
    if (!viewport) {
        return false;
    }
    void** vtbl = *reinterpret_cast<void***>(viewport);
    if (!vtbl) {
        return false;
    }
    using FnViewportGetWorld = void* (*)(void*);
    const auto fnGetWorld = reinterpret_cast<FnViewportGetWorld>(vtbl[kViewport_VtblGetWorld / sizeof(void*)]);
    if (!fnGetWorld) {
        return false;
    }
    const auto* world = static_cast<const u8*>(fnGetWorld(viewport));
    if (!world) {
        return false;
    }
    const void* netDriver = *reinterpret_cast<void* const*>(world + kWorld_NetDriver);
    return netDriver != nullptr;
}

// Exact instruction-aligned prologue bytes (verified against Steam Ace7Game.exe 2022-11-02).
// --- Loadout Sync (1..11) ---

// 1. UNimbusGameInstance_SetPlaneAndSWP (0x003CFDD0, 15 B, RIP-independent)
static constexpr u8 kPrologue_SetPlaneAndSWP[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+8], rbx
    0x48, 0x89, 0x74, 0x24, 0x10, // mov qword ptr [rsp+0x10], rsi
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x50        // sub rsp, 0x50
};

// 2. AHangarManager_SpawnLoadedPlayerPlane (0x00488F40, 19 B, RIP-independent)
static constexpr u8 kPrologue_SpawnLoadedPlayerPlane[19] = {
    0x48, 0x89, 0x74, 0x24, 0x18,                   // mov qword ptr [rsp+0x18], rsi
    0x48, 0x89, 0x7C, 0x24, 0x20,                   // mov qword ptr [rsp+0x20], rdi
    0x55,                                           // push rbp
    0x48, 0x8D, 0xAC, 0x24, 0x70, 0xFF, 0xFF, 0xFF  // lea rbp, [rsp-0x90]
};

// 3. GetPlayerPlaneDataRow (0x004F7A10, 17 B; mov rbx, [rip+0x35620ff] at offset 10 relocated)
static constexpr u8 kPrologue_GetPlayerPlaneDataRow[17] = {
    0x48, 0x89, 0x5C, 0x24, 0x08,                   // mov qword ptr [rsp+8], rbx
    0x57,                                           // push rdi
    0x48, 0x83, 0xEC, 0x20,                         // sub rsp, 0x20
    0x48, 0x8B, 0x1D, 0xFF, 0x20, 0x56, 0x03        // mov rbx, qword ptr [rip+0x35620ff]
};

// 4. GetPlaneSpWeaponID (0x004F7D40, 15 B, RIP-independent)
static constexpr u8 kPrologue_GetPlaneSpWeaponID[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+8], rbx
    0x48, 0x89, 0x74, 0x24, 0x10, // mov qword ptr [rsp+0x10], rsi
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x30        // sub rsp, 0x30
};

// 5. GetPlaneSpWeaponStringID (0x004F7E20, 15 B, RIP-independent)
static constexpr u8 kPrologue_GetPlaneSpWeaponStringID[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+8], rbx
    0x48, 0x89, 0x6C, 0x24, 0x10, // mov qword ptr [rsp+0x10], rbp
    0x48, 0x89, 0x74, 0x24, 0x18  // mov qword ptr [rsp+0x18], rsi
};

// 6. LocalizedTextManager_FindString (0x00500A60, 15 B, RIP-independent)
static constexpr u8 kPrologue_FindLocalizedString[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+8], rbx
    0x48, 0x89, 0x74, 0x24, 0x10, // mov qword ptr [rsp+0x10], rsi
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x20        // sub rsp, 0x20
};

// 7. UHangarStatusWidget_Tick (0x006EC540, 14 B; call 0x006EC620 at offset 9 relocated)
static constexpr u8 kPrologue_HangarStatusWidgetTick[14] = {
    0x40, 0x53,                   // push rbx
    0x48, 0x83, 0xEC, 0x20,       // sub rsp, 0x20
    0x48, 0x8B, 0xD9,             // mov rbx, rcx
    0xE8, 0xD2, 0x00, 0x00, 0x00  // call 0x006EC620
};

// 8. UHangarStatusWidget_Tick2 (0x006EC5C0, 14 B; call 0x006EC620 at offset 9 relocated — Viewer/Tree twin)
static constexpr u8 kPrologue_HangarStatusWidgetTick2[14] = {
    0x40, 0x53,                   // push rbx
    0x48, 0x83, 0xEC, 0x20,       // sub rsp, 0x20
    0x48, 0x8B, 0xD9,             // mov rbx, rcx
    0xE8, 0x52, 0x00, 0x00, 0x00  // call 0x006EC620
};

// 9. Viewer_SetWeaponLabel (0x007AD010, 15 B, RIP-independent)
static constexpr u8 kPrologue_ViewerSetWeaponLabel[15] = {
    0x48, 0x83, 0xEC, 0x38,       // sub rsp, 0x38
    0x44, 0x88, 0x4C, 0x24, 0x20, // mov byte ptr [rsp+0x20], r9b
    0x4D, 0x8B, 0xC8,             // mov r9, r8
    0x4C, 0x8B, 0xC2              // mov r8, rdx
};

// 10. Parts_ComputePreviewWeaponAmmoCount (0x0084DC40, 15 B, RIP-independent)
static constexpr u8 kPrologue_ComputePreviewAmmo[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+8], rbx
    0x48, 0x89, 0x74, 0x24, 0x10, // mov qword ptr [rsp+0x10], rsi
    0x48, 0x89, 0x7C, 0x24, 0x18  // mov qword ptr [rsp+0x18], rdi
};

// 11. execSetSelectedPlaneSkinNo (0x00924E50, 15 B, RIP-independent)
static constexpr u8 kPrologue_ExecSetSelectedPlaneSkinNo[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x10, // mov qword ptr [rsp+0x10], rbx
    0x48, 0x89, 0x74, 0x24, 0x18, // mov qword ptr [rsp+0x18], rsi
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x20        // sub rsp, 0x20
};

// --- Weapon Identity & HUD (12..14) ---

// 12. UHUDMessageWidget_ShowMessage (0x00495880, 16 B, RIP-independent)
static constexpr u8 kPrologue_UHUDMessageWidget_ShowMessage[16] = {
    0x88, 0x54, 0x24, 0x10, // mov byte ptr [rsp+0x10], dl
    0x55,                   // push rbp
    0x53,                   // push rbx
    0x56,                   // push rsi
    0x41, 0x54,             // push r12
    0x41, 0x55,             // push r13
    0x41, 0x56,             // push r14
    0x48, 0x8B, 0xEC        // mov rbp, rsp
};

// 13. Parts_CheckHangarWeaponCompatibility (0x0084E8D0, 14 B, RIP-independent)
static constexpr u8 kPrologue_Parts_CheckHangarWeaponCompatibility[14] = {
    0x40, 0x53,             // push rbx
    0x56,                   // push rsi
    0x57,                   // push rdi
    0x41, 0x54,             // push r12
    0x41, 0x55,             // push r13
    0x41, 0x57,             // push r15
    0x48, 0x83, 0xEC, 0x38  // sub rsp, 0x38
};

// 14. UWeaponActivator_Initialize (0x00882E40, 14 B, RIP-independent)
static constexpr u8 kPrologue_UWeaponActivator_Initialize[14] = {
    0x89, 0x54, 0x24, 0x10, // mov dword ptr [rsp+0x10], edx
    0x55,                   // push rbp
    0x53,                   // push rbx
    0x57,                   // push rdi
    0x41, 0x54,             // push r12
    0x41, 0x56,             // push r14
    0x48, 0x8B, 0xEC        // mov rbp, rsp
};

// 15. UWeaponActivator_NotifyWeaponActivate (0x00884B80, 16 B, RIP-independent)
// DropTank / IEWS activate notify — continuous-fire audio skip for WID_droptank only in stock.
// Must steal the full `mov rdi, rcx` (3 B). A 15-byte steal splits it; trampoline then
// decodes `48 8B` + abs-jump `FF` as `mov rdi, rdi` and executes the jump immediate as
// code → EXCEPTION_ILLEGAL_INSTRUCTION on every DropTank activate.
static constexpr u8 kPrologue_UWeaponActivator_NotifyWeaponActivate[16] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, // mov qword ptr [rsp+0x8], rbx
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x20,       // sub rsp, 0x20
    0x48, 0x8B, 0xDA,             // mov rbx, rdx
    0x48, 0x8B, 0xF9              // mov rdi, rcx
};

// --- Shared (16) ---

// 15. UGameDataManager_LoadDataTables (0x004F7FB0, 18 B, RIP-independent)
static constexpr u8 kPrologue_UGameDataManager_LoadDataTables[18] = {
    0x40, 0x55,                   // push rbp
    0x53,                         // push rbx
    0x56,                         // push rsi
    0x57,                         // push rdi
    0x41, 0x54,                   // push r12
    0x41, 0x55,                   // push r13
    0x41, 0x56,                   // push r14
    0x41, 0x57,                   // push r15
    0x48, 0x8D, 0x6C, 0x24, 0xE1  // lea rbp, [rsp-0x1f]
};

// Minimal UE 4.18 containers and reflection headers.
struct FString {
    wchar_t* Data;
    i32      ArrayNum;
    i32      ArrayMax;
};
static_assert(sizeof(FString) == 0x10, "FString size");

template <typename T>
struct TArray {
    T*  Data;
    i32 ArrayNum;
    i32 ArrayMax;
};
static_assert(sizeof(TArray<void*>) == 0x10, "TArray size");

struct FInlineBitArray {
    u32  InlineData[4];
    u32* SecondaryData;
    i32  NumBits;
    i32  MaxBits;

    bool IsAllocated(i32 index) const {
        if (index < 0 || index >= NumBits) {
            return false;
        }
        const u32* words = SecondaryData ? SecondaryData : InlineData;
        return ((words[index >> 5] >> (index & 31)) & 1u) != 0;
    }
};
static_assert(sizeof(FInlineBitArray) == 0x20, "FInlineBitArray size");

template <typename TVal>
struct TInt32MapElement {
    i32  Key;
    u8   Pad04[4];
    TVal Value;
    i32  HashNextId;
    i32  HashIndex;
};
static_assert(sizeof(TInt32MapElement<void*>) == 0x18, "TInt32MapElement size");

template <typename TVal>
struct TInt32PtrMap {
    TInt32MapElement<TVal>* Data;
    i32                     ArrayNum;
    i32                     ArrayMax;
    FInlineBitArray         AllocationFlags;
    i32                     FirstFreeIndex;
    i32                     NumFreeIndices;
    u8                      HashAllocator[0x18];
};
static_assert(sizeof(TInt32PtrMap<void*>) == 0x50, "TInt32PtrMap size");

struct FStructBaseChain {
    FStructBaseChain** StructBaseChainArray;
    i32                NumStructBasesInChainMinusOne;
    i32                Pad0C;
};
static_assert(sizeof(FStructBaseChain) == 0x10, "FStructBaseChain size");

struct UStructBase;

struct UObjectHeader {
    void**         VTable;
    u32            ObjectFlags;
    i32            InternalIndex;
    UStructBase*   ClassPrivate;
    u64            NamePrivate;
    UObjectHeader* OuterPrivate;
};
static_assert(offsetof(UObjectHeader, ObjectFlags)   == 0x08, "UObject::ObjectFlags");
static_assert(offsetof(UObjectHeader, InternalIndex) == 0x0C, "UObject::InternalIndex");
static_assert(offsetof(UObjectHeader, ClassPrivate)  == 0x10, "UObject::ClassPrivate");
static_assert(offsetof(UObjectHeader, NamePrivate)   == 0x18, "UObject::NamePrivate");

struct UStructBase {
    UObjectHeader    Base;
    UObjectHeader*   Next; // UField::Next (+0x28)
    UStructBase*     SuperStruct;
    u8               Pad38[0x50];
    FStructBaseChain BaseChain;
};
static_assert(offsetof(UStructBase, Next)        == 0x28, "UField::Next");
static_assert(offsetof(UStructBase, SuperStruct) == 0x30, "UStruct::SuperStruct");
static_assert(offsetof(UStructBase, BaseChain)   == 0x88, "UStruct::BaseChain");

struct UClassBase : UStructBase {
    u8             Pad98[0xF8 - 0x98];
    UObjectHeader* ClassDefaultObject;
};
static_assert(offsetof(UClassBase, ClassDefaultObject) == 0xF8, "UClass::ClassDefaultObject");

inline bool IsSafeObject(const UObjectHeader* obj) {
    return obj != nullptr
        && obj->VTable != nullptr
        && (obj->ObjectFlags & kRF_PendingKillOrDestroy) == 0;
}

inline bool IsChildOfSuperWalk(const UStructBase* cls, const UStructBase* target) {
    if (!cls || !target) {
        return false;
    }
    for (const UStructBase* cur = cls; cur != nullptr; cur = cur->SuperStruct) {
        if (cur == target) {
            return true;
        }
    }
    return false;
}

inline bool IsAObject(const UObjectHeader* obj, const UStructBase* someBase) {
    if (!obj || !obj->ClassPrivate || !someBase) {
        return false;
    }
    const FStructBaseChain& self = obj->ClassPrivate->BaseChain;
    const FStructBaseChain& parent = someBase->BaseChain;
    const i32 numParent = parent.NumStructBasesInChainMinusOne;
    return numParent >= 0
        && numParent <= self.NumStructBasesInChainMinusOne
        && self.StructBaseChainArray != nullptr
        && self.StructBaseChainArray[numParent] == &parent;
}

// Reflected row struct for PlayerWeaponDataTable (size 0x100).
struct FPlayerWeaponDataTable {
    u8      TableRowBase[0x08];
    i32     WeaponID;
    u8      Pad0C[0x04];
    FString WeaponStringID;
    u8      Category;
    u8      WeaponDurabilityCategory;
    u8      Pad22[0x100 - 0x22];
};
static_assert(sizeof(FPlayerWeaponDataTable) == 0x100, "FPlayerWeaponDataTable size");
static_assert(offsetof(FPlayerWeaponDataTable, WeaponID)                 == 0x08, "PWDT::WeaponID");
static_assert(offsetof(FPlayerWeaponDataTable, WeaponStringID)           == 0x10, "PWDT::WeaponStringID");
static_assert(offsetof(FPlayerWeaponDataTable, Category)                 == 0x20, "PWDT::Category");
static_assert(offsetof(FPlayerWeaponDataTable, WeaponDurabilityCategory) == 0x21, "PWDT::WeaponDurabilityCategory");

// Reflected row struct for PlayerPlaneDataTable (size 0x1E8).
struct FPlayerPlaneDataTable {
    u8      TableRowBase[0x08];
    i32     PlaneID;
    i32     OriginalPlaneID;
    FString PlaneStringID;
    u8      Pad20[0x33];
    u8      GunCaliber; // 4 = pulse laser gun (pgun), verified @ 0x004F9513
    i32     GunLoadCount;
    i32     MainWeaponLoadCount;
    u8      Pad5C[0x04];
    FString SpWeaponID1;
    i32     SpWeaponLoadCount1;
    u8      Pad74[0x04];
    FString SpWeaponID2;
    i32     SpWeaponLoadCount2;
    u8      Pad8C[0x04];
    FString SpWeaponID3;
    i32     SpWeaponLoadCount3;
    i32     FlareLoadCount;
    u8      PadA8[0x1E8 - 0xA8];
};
static_assert(sizeof(FPlayerPlaneDataTable) == 0x1E8, "FPlayerPlaneDataTable size");
static_assert(offsetof(FPlayerPlaneDataTable, PlaneID)             == 0x08, "PPDT::PlaneID");
static_assert(offsetof(FPlayerPlaneDataTable, PlaneStringID)       == 0x10, "PPDT::PlaneStringID");
static_assert(offsetof(FPlayerPlaneDataTable, GunCaliber)          == 0x53, "PPDT::GunCaliber");
static_assert(offsetof(FPlayerPlaneDataTable, GunLoadCount)        == 0x54, "PPDT::GunLoadCount");
static_assert(offsetof(FPlayerPlaneDataTable, MainWeaponLoadCount) == 0x58, "PPDT::MainWeaponLoadCount");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponID1)         == 0x60, "PPDT::SpWeaponID1");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponLoadCount1)  == 0x70, "PPDT::SpWeaponLoadCount1");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponID2)         == 0x78, "PPDT::SpWeaponID2");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponLoadCount2)  == 0x88, "PPDT::SpWeaponLoadCount2");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponID3)         == 0x90, "PPDT::SpWeaponID3");
static_assert(offsetof(FPlayerPlaneDataTable, SpWeaponLoadCount3)  == 0xA0, "PPDT::SpWeaponLoadCount3");
static_assert(offsetof(FPlayerPlaneDataTable, FlareLoadCount)      == 0xA4, "PPDT::FlareLoadCount");

// Reflected row slice for SkinDataTable (verified from 0x0364bf50..0x0364c158 & 0x004f7810).
struct FSkinDataTable {
    u8      TableRowBase[0x08];
    i32     SkinID;
    u8      Pad0C[0x04];
    FString PlaneStringID;
    i32     SkinNo;
    u8      Pad24[0x0C];
    FString PlaneReference;
    FString DLCID;
};
static_assert(offsetof(FSkinDataTable, SkinID)         == 0x08, "SkinDT::SkinID");
static_assert(offsetof(FSkinDataTable, PlaneStringID)  == 0x10, "SkinDT::PlaneStringID");
static_assert(offsetof(FSkinDataTable, SkinNo)         == 0x20, "SkinDT::SkinNo");
static_assert(offsetof(FSkinDataTable, PlaneReference) == 0x30, "SkinDT::PlaneReference");
static_assert(offsetof(FSkinDataTable, DLCID)          == 0x40, "SkinDT::DLCID");

using FPlayerPlaneMap  = TInt32PtrMap<const FPlayerPlaneDataTable*>;
using FPlayerWeaponMap = TInt32PtrMap<const FPlayerWeaponDataTable*>;

struct UGameDataManager {
    u8               Pad00[0x1A0];
    FPlayerPlaneMap  PlayerPlaneMap;
    FPlayerWeaponMap PlayerWeaponMap;
};
static_assert(offsetof(UGameDataManager, PlayerPlaneMap)  == 0x1A0, "UGameDataManager::PlayerPlaneMap");
static_assert(offsetof(UGameDataManager, PlayerWeaponMap) == 0x1F0, "UGameDataManager::PlayerWeaponMap");

struct FPartsWeaponCategoryEntry {
    u8 BaseCategory;
    u8 MissileCategory;
    u8 BombCategory;
    u8 LaserCategory;
    u8 GunBeamCategory;
};
static_assert(sizeof(FPartsWeaponCategoryEntry) == 0x05, "FPartsWeaponCategoryEntry size");

struct FSpecialWeaponConfig {
    UClassBase*    WeaponClass;
    i32            MaxCount;
    u8             Pad0C[0x04];
    u64            MeshComponentName;
    UObjectHeader* MeshComponent;
    void*          SoundOrEffect20;
    void*          SoundOrEffect28;
};
static_assert(sizeof(FSpecialWeaponConfig) == 0x30, "FSpecialWeaponConfig size");

struct APlayerControllerSlice {
    UObjectHeader Base;
    u8            Pad28[0x3A4 - 0x28];
    u32           ControllerFlags;
};
static_assert(offsetof(APlayerControllerSlice, ControllerFlags) == 0x3A4, "APlayerController::ControllerFlags");

struct UWeaponActivator;

struct APlayerPlane {
    UObjectHeader           Base;
    u8                      Pad28[0x3A0 - 0x28];
    APlayerControllerSlice* Controller;
    u8                      Pad3A8[0xB48 - 0x3A8];
    i32                     PlaneID;
    u8                      PadB4C[0x11A8 - 0xB4C];
    UWeaponActivator*       PlayerWeaponActivator;
    u8                      Pad11B0[0x1A38 - 0x11B0];
    UClassBase*             DropTankWeaponClass; // hold-ChangeWeapon DropTank / alt-weapon class
};
static_assert(offsetof(APlayerPlane, Controller)            == 0x3A0,  "APlayerPlane::Controller");
static_assert(offsetof(APlayerPlane, PlaneID)               == 0xB48,  "APlayerPlane::PlaneID");
static_assert(offsetof(APlayerPlane, PlayerWeaponActivator) == 0x11A8, "APlayerPlane::PlayerWeaponActivator");
static_assert(offsetof(APlayerPlane, DropTankWeaponClass)   == 0x1A38, "APlayerPlane::DropTankWeaponClass");

struct UWeaponActivator {
    UObjectHeader                 Base;
    u8                            Pad028[0xE0 - 0x28];
    UObjectHeader*                OwnerPrivate;
    u8                            Pad0E8[0x120 - 0xE8];
    UClassBase*                   MachineGunClass;
    i32                           MaxGunCount;
    u8                            Pad12C[0x04];
    UClassBase*                   MainWeaponClass;
    i32                           MaxMainWeaponCount;
    u8                            Pad13C[0x158 - 0x13C];
    FSpecialWeaponConfig          SpecialWeaponConfig1;
    FSpecialWeaponConfig          SpecialWeaponConfig2;
    FSpecialWeaponConfig          SpecialWeaponConfig3;
    u8                            Pad1E8[0x250 - 0x1E8];
    APlayerPlane*                 OwnerPlane;
    u8                            Pad258[0x280 - 0x258];
    TArray<FSpecialWeaponConfig*> SpecialWeaponConfigs;
    u8                            Pad290[0x430 - 0x290];
    TArray<FString>               CachedWeaponNames; // [0]=GUN, [1]=MSL, [2]=SPW (populated @ 0x00884650)
    u8                            Pad440[0x493 - 0x440];
    u8                            bUsingForcedMissionSpWeapon;
};
static_assert(offsetof(UWeaponActivator, OwnerPrivate)                == 0x0E0, "UWeaponActivator::OwnerPrivate");
static_assert(offsetof(UWeaponActivator, MachineGunClass)             == 0x120, "UWeaponActivator::MachineGunClass");
static_assert(offsetof(UWeaponActivator, MainWeaponClass)             == 0x130, "UWeaponActivator::MainWeaponClass");
static_assert(offsetof(UWeaponActivator, SpecialWeaponConfig1)        == 0x158, "UWeaponActivator::SpecialWeaponConfig1");
static_assert(offsetof(UWeaponActivator, SpecialWeaponConfig2)        == 0x188, "UWeaponActivator::SpecialWeaponConfig2");
static_assert(offsetof(UWeaponActivator, SpecialWeaponConfig3)        == 0x1B8, "UWeaponActivator::SpecialWeaponConfig3");
static_assert(offsetof(UWeaponActivator, OwnerPlane)                  == 0x250, "UWeaponActivator::OwnerPlane");
static_assert(offsetof(UWeaponActivator, SpecialWeaponConfigs)        == 0x280, "UWeaponActivator::SpecialWeaponConfigs");
static_assert(offsetof(UWeaponActivator, CachedWeaponNames)           == 0x430, "UWeaponActivator::CachedWeaponNames");
static_assert(offsetof(UWeaponActivator, bUsingForcedMissionSpWeapon) == 0x493, "UWeaponActivator::bUsingForcedMissionSpWeapon");

struct FMissionOverrideSlice {
    u8          Pad000[0x7B8];
    UClassBase* ForcedSpecialWeaponClass;
};
static_assert(offsetof(FMissionOverrideSlice, ForcedSpecialWeaponClass) == 0x7B8, "ForcedSpecialWeaponClass");

struct AWeaponBase {
    UObjectHeader Base;
    u8            Pad28[0x3B0 - 0x28];
    u8            WeaponID; // EWeaponID (uint8)
    u8            Pad3B1[0x3F8 - 0x3B1];
    u8            WeaponNumber; // 0=GUN, 1=MSL, 2=SPW (set by arming path)
    u8            Pad3F9[0x44C - 0x3F9];
    i32           MaxLoadedCount;
};
static_assert(offsetof(AWeaponBase, WeaponID) == 0x3B0, "AWeaponBase::WeaponID");
static_assert(offsetof(AWeaponBase, WeaponNumber) == 0x3F8, "AWeaponBase::WeaponNumber");
static_assert(offsetof(AWeaponBase, MaxLoadedCount) == 0x44C, "AWeaponBase::MaxLoadedCount");

struct UNimbusGameInstance {
    UObjectHeader Base;
    u8            Pad28[0x4DC - 0x28];
    i32           SelectedPlaneID;
    i32           SelectedSpWeaponSlot;
    i32           SelectedPlaneSkinNo;
};
static_assert(offsetof(UNimbusGameInstance, SelectedPlaneID)     == 0x4DC, "GI::SelectedPlaneID");
static_assert(offsetof(UNimbusGameInstance, SelectedPlaneSkinNo) == 0x4E4, "GI::SelectedPlaneSkinNo");

struct AHangarManager {
    UObjectHeader        Base;
    u8                   Pad28[0x5BC - 0x28];
    i32                  PlaneID;
    i32                  SpWeaponSlot;
    i32                  SkinNo;
    u8                   Pad5C8[0x680 - 0x5C8];
    UNimbusGameInstance* GameInstance;
    u8                   Pad688[0x6A0 - 0x688];
    APlayerPlane*        LoadedPlayerPlane;
};
static_assert(offsetof(AHangarManager, PlaneID)           == 0x5BC, "HangarMgr::PlaneID");
static_assert(offsetof(AHangarManager, SkinNo)            == 0x5C4, "HangarMgr::SkinNo");
static_assert(offsetof(AHangarManager, GameInstance)      == 0x680, "HangarMgr::GameInstance");
static_assert(offsetof(AHangarManager, LoadedPlayerPlane) == 0x6A0, "HangarMgr::LoadedPlayerPlane");

struct UHangarStatusWidget {
    u8 Pad00[0x5C];
    u8 bDirty;
};
static_assert(offsetof(UHangarStatusWidget, bDirty) == 0x5C, "UHangarStatusWidget::bDirty");

struct UHUDMessageWidget {
    UObjectHeader Base;
    u8            Pad28[0x210 - 0x28];
    APlayerPlane* PlayerPlane;
    u8            Pad218[0x3E8 - 0x218];
    u8            ActiveWeaponMessageId;
    u8            Pad3E9[0x07];
    FString       ActiveWeaponMessageText;
};
static_assert(offsetof(UHUDMessageWidget, PlayerPlane)             == 0x210, "UHUDMessageWidget::PlayerPlane");
static_assert(offsetof(UHUDMessageWidget, ActiveWeaponMessageId)   == 0x3E8, "UHUDMessageWidget::ActiveWeaponMessageId");
static_assert(offsetof(UHUDMessageWidget, ActiveWeaponMessageText) == 0x3F0, "UHUDMessageWidget::ActiveWeaponMessageText");

} // namespace ac7
