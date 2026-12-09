#pragma once

// Minimal, zero-dependency x64 14-byte indirect-jump detour helper.
// Supports RIP-independent prologues plus two explicit, exact instruction relocations:
//   1. `mov rbx, qword ptr [rip + disp32]` (48 8B 1D xx xx xx xx) -> `mov rbx, imm64; mov rbx, [rbx]`
//   2. `call rel32` (E8 xx xx xx xx)                              -> `mov rax, imm64; call rax`

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hook {

static constexpr std::size_t kAbsJumpSize    = 14; // ff 25 00 00 00 00 <abs64>
static constexpr std::size_t kMaxStolenBytes = 32;
static constexpr std::size_t kSlotSize       = 64;

enum class RelocKind : std::uint8_t {
    None         = 0,
    MovRbxRip64  = 1, // 7-byte `48 8B 1D <disp32>` -> 13-byte `48 BB <abs64> 48 8B 1B`
    CallRel32Rax = 2, // 5-byte `E8 <rel32>`       -> 12-byte `48 B8 <abs64> FF D0` (clobbers volatile rax)
};

inline void WriteAbsJump(std::uint8_t* dst, const void* target) {
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = 0x00;
    dst[3] = 0x00;
    dst[4] = 0x00;
    dst[5] = 0x00;
    const std::uint64_t addr = reinterpret_cast<std::uint64_t>(target);
    std::memcpy(dst + 6, &addr, sizeof(addr));
}

inline bool IsCommittedReadable(const void* address, std::size_t length) {
    if (!address || length == 0) {
        return false;
    }
    const auto* cursor = static_cast<const std::uint8_t*>(address);
    const auto* end = cursor + length;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (::VirtualQuery(cursor, &info, sizeof(info)) == 0 || info.State != MEM_COMMIT) {
            return false;
        }
        if ((info.Protect & PAGE_GUARD) != 0 || (info.Protect & 0xFFu) == PAGE_NOACCESS) {
            return false;
        }
        const auto* regionEnd = static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize;
        if (regionEnd <= cursor) {
            return false;
        }
        cursor = regionEnd;
    }
    return true;
}

class TrampolinePool {
public:
    bool Init(std::size_t maxHooks) {
        if (m_Base) {
            return true;
        }
        m_Capacity = maxHooks * kSlotSize;
        if (m_Capacity < 4096) {
            m_Capacity = 4096;
        }
        m_Base = static_cast<std::uint8_t*>(
            ::VirtualAlloc(nullptr, m_Capacity, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        m_Used = 0;
        return m_Base != nullptr;
    }

    std::uint8_t* AllocSlot() {
        if (!m_Base || m_Used + kSlotSize > m_Capacity) {
            return nullptr;
        }
        std::uint8_t* slot = m_Base + m_Used;
        std::memset(slot, 0xCC, kSlotSize);
        m_Used += kSlotSize;
        return slot;
    }

    bool LockReadExec() {
        if (!m_Base) {
            return false;
        }
        DWORD oldProt = 0;
        if (!::VirtualProtect(m_Base, m_Capacity, PAGE_EXECUTE_READ, &oldProt)) {
            return false;
        }
        ::FlushInstructionCache(::GetCurrentProcess(), m_Base, m_Capacity);
        return true;
    }

    void Destroy() {
        if (m_Base) {
            ::VirtualFree(m_Base, 0, MEM_RELEASE);
            m_Base = nullptr;
            m_Capacity = 0;
            m_Used = 0;
        }
    }

private:
    std::uint8_t* m_Base     = nullptr;
    std::size_t   m_Capacity = 0;
    std::size_t   m_Used     = 0;
};

class Detour {
public:
    bool Install(
        TrampolinePool& pool,
        std::uint8_t* target,
        void* detourFn,
        const std::uint8_t* expectedPrologue,
        std::size_t stolenLen,
        RelocKind relocKind = RelocKind::None,
        std::size_t relocOffset = 0)
    {
        if (m_Installed || !target || !detourFn || stolenLen < kAbsJumpSize || stolenLen > kMaxStolenBytes) {
            return false;
        }
        if (!IsCommittedReadable(target, stolenLen)) {
            return false;
        }
        if (expectedPrologue && std::memcmp(target, expectedPrologue, stolenLen) != 0) {
            return false;
        }

        std::uint8_t* stub = pool.AllocSlot();
        if (!stub) {
            return false;
        }

        std::size_t outPos = 0;
        if (relocKind == RelocKind::None) {
            std::memcpy(stub, target, stolenLen);
            outPos = stolenLen;
        } else if (relocKind == RelocKind::MovRbxRip64) {
            if (relocOffset + 7 > stolenLen) {
                return false;
            }
            if (target[relocOffset] != 0x48 || target[relocOffset + 1] != 0x8B || target[relocOffset + 2] != 0x1D) {
                return false;
            }
            std::int32_t disp = 0;
            std::memcpy(&disp, target + relocOffset + 3, sizeof(disp));
            const std::uint64_t absTarget = reinterpret_cast<std::uint64_t>(target + relocOffset + 7)
                + static_cast<std::int64_t>(disp);

            if (relocOffset > 0) {
                std::memcpy(stub + outPos, target, relocOffset);
                outPos += relocOffset;
            }
            // mov rbx, imm64
            stub[outPos++] = 0x48;
            stub[outPos++] = 0xBB;
            std::memcpy(stub + outPos, &absTarget, sizeof(absTarget));
            outPos += sizeof(absTarget);
            // mov rbx, qword ptr [rbx]
            stub[outPos++] = 0x48;
            stub[outPos++] = 0x8B;
            stub[outPos++] = 0x1B;

            const std::size_t tail = stolenLen - (relocOffset + 7);
            if (tail > 0) {
                std::memcpy(stub + outPos, target + relocOffset + 7, tail);
                outPos += tail;
            }
        } else if (relocKind == RelocKind::CallRel32Rax) {
            if (relocOffset + 5 > stolenLen || target[relocOffset] != 0xE8) {
                return false;
            }
            std::int32_t rel = 0;
            std::memcpy(&rel, target + relocOffset + 1, sizeof(rel));
            const std::uint64_t absCallee = reinterpret_cast<std::uint64_t>(target + relocOffset + 5)
                + static_cast<std::int64_t>(rel);

            if (relocOffset > 0) {
                std::memcpy(stub + outPos, target, relocOffset);
                outPos += relocOffset;
            }
            // mov rax, imm64
            stub[outPos++] = 0x48;
            stub[outPos++] = 0xB8;
            std::memcpy(stub + outPos, &absCallee, sizeof(absCallee));
            outPos += sizeof(absCallee);
            // call rax
            stub[outPos++] = 0xFF;
            stub[outPos++] = 0xD0;

            const std::size_t tail = stolenLen - (relocOffset + 5);
            if (tail > 0) {
                std::memcpy(stub + outPos, target + relocOffset + 5, tail);
                outPos += tail;
            }
        } else {
            return false;
        }

        if (outPos + kAbsJumpSize > kSlotSize) {
            return false;
        }
        WriteAbsJump(stub + outPos, target + stolenLen);

        std::memcpy(m_OriginalBytes, target, stolenLen);
        DWORD oldProt = 0;
        if (!::VirtualProtect(target, stolenLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            return false;
        }
        WriteAbsJump(target, detourFn);
        for (std::size_t i = kAbsJumpSize; i < stolenLen; ++i) {
            target[i] = 0x90; // NOP pad unused stolen bytes
        }
        DWORD dummy = 0;
        ::VirtualProtect(target, stolenLen, oldProt, &dummy);
        ::FlushInstructionCache(::GetCurrentProcess(), target, stolenLen);

        m_Target     = target;
        m_Trampoline = stub;
        m_StolenLen  = stolenLen;
        m_Installed  = true;
        return true;
    }

    bool Remove() {
        if (!m_Installed || !m_Target) {
            return true;
        }
        DWORD oldProt = 0;
        if (!::VirtualProtect(m_Target, m_StolenLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            return false;
        }
        std::memcpy(m_Target, m_OriginalBytes, m_StolenLen);
        DWORD dummy = 0;
        ::VirtualProtect(m_Target, m_StolenLen, oldProt, &dummy);
        ::FlushInstructionCache(::GetCurrentProcess(), m_Target, m_StolenLen);
        m_Installed  = false;
        m_Target     = nullptr;
        m_Trampoline = nullptr;
        m_StolenLen  = 0;
        return true;
    }

    template <typename Fn>
    Fn Original() const {
        return reinterpret_cast<Fn>(m_Trampoline);
    }

    bool IsInstalled() const { return m_Installed; }

private:
    std::uint8_t* m_Target        = nullptr;
    std::uint8_t* m_Trampoline    = nullptr;
    std::size_t   m_StolenLen     = 0;
    std::uint8_t  m_OriginalBytes[kMaxStolenBytes]{};
    bool          m_Installed     = false;
};

} // namespace hook
