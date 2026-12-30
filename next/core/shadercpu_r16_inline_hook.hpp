#ifndef SHADERCPU_R16_INLINE_HOOK_HPP
#define SHADERCPU_R16_INLINE_HOOK_HPP

// ShaderCPU R16.2 — Lightweight Self-Contained x86-64 Inline Hook Engine (No external MinHook needed)
//   - Compiles cleanly on MSVC, MinGW-w64 (w64devkit), and portable Linux unit tests.
//   - Uses 14-byte absolute indirect jump (FF 25 00 00 00 00 <addr64>) so it works anywhere in 64-bit
//     address space regardless of ASLR or ±2 GB distance.
//   - Conservative x86-64 prologue instruction length decoder: refuses to patch any instruction it
//     cannot decode cleanly (e.g. RIP-relative jumps inside prologue), falling back safely to IAT.
//   - 100% reversible: removeAll() restores every original byte and frees every trampoline.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace shadercpu {
namespace r16 {

static constexpr std::size_t kAbsJmpSize = 14u; // FF 25 00 00 00 00 <imm64>

// Conservative x86-64 instruction length decoder covering standard Windows x64 prologues.
// Returns 0 if an instruction is unsafe to relocate (e.g., RIP-relative displacement or unknown opcode).
inline std::size_t decodeSafePrologueInsnLen(const std::uint8_t* p) {
    if (!p) return 0u;
    std::size_t i = 0u;
    // NOP / INT3
    if (p[0] == 0x90 || p[0] == 0xCC) return 1u;
    // 66 90 (2-byte NOP)
    if (p[0] == 0x66 && p[1] == 0x90) return 2u;
    // 0F 1F ... (multi-byte NOPs)
    if (p[0] == 0x0F && p[1] == 0x1F) {
        if (p[2] == 0x00) return 3u;
        if (p[2] == 0x40) return 4u;
        if (p[2] == 0x44) return 5u;
        if (p[2] == 0x80) return 7u;
        if (p[2] == 0x84) return 8u;
        return 0u;
    }
    if (p[0] == 0x66 && p[1] == 0x0F && p[2] == 0x1F && p[3] == 0x44) return 6u;
    if (p[0] == 0x66 && p[1] == 0x0F && p[2] == 0x1F && p[3] == 0x84) return 9u;

    // 1-byte pushes: 50..57 (push rax..rdi)
    if (p[0] >= 0x50 && p[0] <= 0x57) return 1u;
    // REX + push r8..r15: 41 50..57
    if (p[0] == 0x41 && p[1] >= 0x50 && p[1] <= 0x57) return 2u;
    // 40 50..57 (REX push rbx/rbp/rsi/rdi)
    if (p[0] == 0x40 && p[1] >= 0x50 && p[1] <= 0x57) return 2u;

    // REX prefix handling for common mov / sub / lea / cmp / test
    const bool hasRex = (p[0] >= 0x40 && p[0] <= 0x4F);
    if (hasRex) i = 1u;

    const std::uint8_t op = p[i];
    // sub rsp, imm8 (48 83 EC xx) / add/and/cmp r/m, imm8 (non-RIP)
    if (op == 0x83) {
        const std::uint8_t modrm = p[i + 1u];
        const std::uint8_t mod = (modrm >> 6) & 3u;
        const std::uint8_t rm  = modrm & 7u;
        if (mod == 3u) return i + 3u;
        if (mod == 0u && rm == 5u) return 0u; // RIP-relative
        if (mod == 1u && rm == 4u) return i + 4u;
        return 0u;
    }
    // sub rsp, imm32 (48 81 EC xx xx xx xx)
    if (op == 0x81) {
        const std::uint8_t modrm = p[i + 1u];
        const std::uint8_t mod = (modrm >> 6) & 3u;
        if (mod == 3u) return i + 6u;
        return 0u;
    }
    // mov reg, reg (89 /r or 8B /r)
    if (op == 0x89 || op == 0x8B) {
        const std::uint8_t modrm = p[i + 1u];
        const std::uint8_t mod = (modrm >> 6) & 3u;
        const std::uint8_t rm  = modrm & 7u;
        if (mod == 3u) return i + 2u; // reg-reg
        if (mod == 1u && rm == 4u) return i + 4u; // [rsp + disp8], e.g. 48 89 5C 24 08
        if (mod == 2u && rm == 4u) return i + 7u; // [rsp + disp32]
        if (mod == 0u && rm == 4u) return i + 3u; // [rsp]
        if (mod == 1u && rm != 5u) return i + 3u; // [reg + disp8]
        return 0u; // reject RIP-relative or complex SIB
    }
    // mov r32, imm32 (B8..BF)
    if (!hasRex && op >= 0xB8 && op <= 0xBF) return 5u;
    // mov reg, imm32 (48 C7 C0..C7 xx xx xx xx)
    if (op == 0xC7 && ((p[i + 1u] >> 6) & 3u) == 3u) return i + 6u;
    // test reg, reg (85 /r)
    if (op == 0x85 && ((p[i + 1u] >> 6) & 3u) == 3u) return i + 2u;
    // xor reg, reg (31 /r or 33 /r)
    if ((op == 0x31 || op == 0x33) && ((p[i + 1u] >> 6) & 3u) == 3u) return i + 2u;

    return 0u;
}

inline std::size_t computeSafeStolenLength(const std::uint8_t* target, std::size_t minBytes = kAbsJmpSize) {
    if (!target) return 0u;
    std::size_t total = 0u;
    while (total < minBytes) {
        const std::size_t len = decodeSafePrologueInsnLen(target + total);
        if (len == 0u) return 0u;
        total += len;
        if (total > 32u) return 0u;
    }
    return total;
}

inline void writeAbsJmp64(std::uint8_t* dst, std::uintptr_t targetAddr) {
    dst[0] = 0xFF; dst[1] = 0x25;
    dst[2] = 0x00; dst[3] = 0x00; dst[4] = 0x00; dst[5] = 0x00;
    const std::uint64_t addr64 = static_cast<std::uint64_t>(targetAddr);
    std::memcpy(dst + 6u, &addr64, sizeof(addr64));
}

struct InlineHookEntry {
    void* target = nullptr;
    void* detour = nullptr;
    void* trampoline = nullptr;
    std::size_t stolen_len = 0u;
    std::uint8_t orig_bytes[32]{};
    bool active = false;
};

class InlineHookManager {
public:
    InlineHookManager() = default;
    ~InlineHookManager() { removeAll(); }

    InlineHookManager(const InlineHookManager&) = delete;
    InlineHookManager& operator=(const InlineHookManager&) = delete;

    bool install(void* target, void* detour, void** outOriginal) {
#ifdef _WIN32
        if (!target || !detour) return false;
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& h : hooks_) {
            if (h.target == target && h.active) return true;
        }
        auto* tgtBytes = static_cast<std::uint8_t*>(target);
        const std::size_t stolen = computeSafeStolenLength(tgtBytes, kAbsJmpSize);
        if (stolen < kAbsJmpSize || stolen > 32u) return false;

        void* tramp = VirtualAlloc(nullptr, 64u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!tramp) return false;
        auto* trBytes = static_cast<std::uint8_t*>(tramp);
        std::memcpy(trBytes, tgtBytes, stolen);
        writeAbsJmp64(trBytes + stolen, reinterpret_cast<std::uintptr_t>(tgtBytes + stolen));

        DWORD oldTramp = 0;
        if (!VirtualProtect(tramp, 64u, PAGE_EXECUTE_READ, &oldTramp)) {
            VirtualFree(tramp, 0, MEM_RELEASE);
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), tramp, stolen + kAbsJmpSize);

        InlineHookEntry entry{};
        entry.target = target;
        entry.detour = detour;
        entry.trampoline = tramp;
        entry.stolen_len = stolen;
        std::memcpy(entry.orig_bytes, tgtBytes, stolen);

        DWORD oldProt = 0;
        if (!VirtualProtect(target, stolen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            VirtualFree(tramp, 0, MEM_RELEASE);
            return false;
        }
        writeAbsJmp64(tgtBytes, reinterpret_cast<std::uintptr_t>(detour));
        for (std::size_t i = kAbsJmpSize; i < stolen; ++i) tgtBytes[i] = 0x90; // NOP pad
        VirtualProtect(target, stolen, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), target, stolen);

        entry.active = true;
        hooks_.push_back(entry);
        if (outOriginal) *outOriginal = tramp;
        return true;
#else
        (void)target; (void)detour; (void)outOriginal;
        return false;
#endif
    }

    void removeAll() {
#ifdef _WIN32
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto& h : hooks_) {
            if (h.active && h.target) {
                DWORD oldProt = 0;
                if (VirtualProtect(h.target, h.stolen_len, PAGE_EXECUTE_READWRITE, &oldProt)) {
                    std::memcpy(h.target, h.orig_bytes, h.stolen_len);
                    VirtualProtect(h.target, h.stolen_len, oldProt, &oldProt);
                    FlushInstructionCache(GetCurrentProcess(), h.target, h.stolen_len);
                }
                h.active = false;
            }
            if (h.trampoline) {
                VirtualFree(h.trampoline, 0, MEM_RELEASE);
                h.trampoline = nullptr;
            }
        }
        hooks_.clear();
#endif
    }

    std::size_t activeCount() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return hooks_.size();
    }

private:
    mutable std::mutex mtx_;
    std::vector<InlineHookEntry> hooks_;
};

} // namespace r16
} // namespace shadercpu

#endif // SHADERCPU_R16_INLINE_HOOK_HPP
