#ifndef SHADERCPU_R11_HOOK_HPP
#define SHADERCPU_R11_HOOK_HPP

// ShaderCPU R11 — User-Mode Call Interceptor / IAT Hook Engine (Module 5: Gaming Integration)
//
// Design & Safety Rules:
//   - Strictly user-mode, reversible, anti-cheat gated (NEVER bypasses EAC/BattlEye/Vanguard/Ricochet/FACEIT).
//   - Zero kernel drivers, zero disk modification of system/game binaries, zero files copied to game folders.
//   - Real PE32+ IAT (Import Address Table) patching on Windows with exact original-pointer rollback table.
//   - Cross-platform hook registry & call dispatcher so every interception rule is unit-tested on Linux & Windows.
//   - Applies loaded SHCC v2 native kernels (AVX2+FMA/SSE2 in LargePageArena), 2 MB Large Page preference
//     on >= 2 MB allocations (with silent 4 KB fallback), and never limits physical cores or disables SMT.
//
// Honest limitations:
//   - Does NOT intercept kernel syscalls inside ntoskrnl.exe.
//   - Does NOT automatically rewrite arbitrary closed-game internal functions that never hit a hooked API.
//   - PE IAT patching path requires Windows and cannot be executed inside the Linux sandbox VM.

#include "shadercpu_r9_runtime.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace shadercpu {
namespace r11 {

struct HookCounters {
    std::uint64_t hooks_installed = 0;
    std::uint64_t hooks_restored = 0;
    std::uint64_t calls_intercepted = 0;
    std::uint64_t shcc2_hits = 0;
    std::uint64_t shcc2_misses = 0;
    std::uint64_t shcc2_invalids = 0;
    std::uint64_t large_page_upgrades = 0;
    std::uint64_t large_page_fallbacks = 0;
    std::uint64_t restrictive_affinity_blocked = 0;
    std::uint64_t anti_cheat_blocks = 0;
};

struct IatSavedSlot {
    void** slot_addr = nullptr;
    void* original_fn = nullptr;
    std::string dll_name;
    std::string func_name;
};

// Cross-platform hook slot table for unit testing & deterministic rollback
struct HookSlotRecord {
    std::string target_api;
    void** slot_ptr = nullptr;
    void* original_fn = nullptr;
    void* detour_fn = nullptr;
    bool active = false;
};

class CallInterceptor {
public:
    bool active() const { return active_; }
    const HookCounters& counters() const { return counters_; }
    const std::string& lastStatus() const { return last_status_; }

    // Step 1: Anti-cheat gate FIRST + load/validate SHCC v2 native artifact into LargePageArena/W^X
    bool prepareAndGate(const std::string& exeName,
                        const std::vector<std::string>& loadedModules,
                        const std::vector<std::string>& runningServices,
                        const r9::CentralizedManifestEntry& shcc2Entry,
                        std::uint64_t activeBackendHash) {
        const auto ac = r9::detectAntiCheatSignature(exeName, loadedModules, runningServices);
        if (ac.detected) {
            ++counters_.anti_cheat_blocks;
            last_status_ = "BLOCKED by anti-cheat guard (" + ac.matched_signature + "): zero hooks installed";
            return false;
        }
        if (!api_layer_.registerArtifact(shcc2Entry, activeBackendHash)) {
            ++counters_.shcc2_invalids;
            last_status_ = "SHCC v2 artifact rejected (" + api_layer_.lastStatus() + "): zero hooks installed";
            return false;
        }
        const auto mode = api_layer_.attachForGame(exeName, loadedModules, runningServices);
        if (mode != r9::CentralizedRuntimeMode::CentralizedApiAttached) {
            ++counters_.shcc2_misses;
            last_status_ = "Centralized API layer did not attach: " + api_layer_.lastStatus();
            return false;
        }
        last_status_ = "SHCC v2 validated and anti-cheat guard passed; ready to install hooks";
        return true;
    }

    // Installs a reversible slot hook (used by PE IAT patcher on Windows and slot tests on Linux).
    bool installSlotHook(const std::string& apiName, void** slotPtr, void* detourFn) {
        if (!slotPtr || !detourFn) return false;
        void* original = *slotPtr;
        *slotPtr = detourFn;
        slots_.push_back({apiName, slotPtr, original, detourFn, true});
        ++counters_.hooks_installed;
        active_ = true;
        return true;
    }

    // Restores EVERY hooked slot back to its exact original pointer in LIFO order.
    void detachAndRestoreAll() {
        for (auto it = slots_.rbegin(); it != slots_.rend(); ++it) {
            if (it->active && it->slot_ptr) {
#if defined(_WIN32)
                DWORD oldProt = 0;
                if (VirtualProtect(it->slot_ptr, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                    *it->slot_ptr = it->original_fn;
                    DWORD tmp = 0;
                    VirtualProtect(it->slot_ptr, sizeof(void*), oldProt, &tmp);
                } else {
                    *it->slot_ptr = it->original_fn;
                }
#else
                *it->slot_ptr = it->original_fn;
#endif
                it->active = false;
                ++counters_.hooks_restored;
            }
        }
        slots_.clear();
        api_layer_.detachAndRestore();
        active_ = false;
        last_status_ = "All hooks uninstalled and original pointers restored cleanly";
    }

    // Intercepted handler 1: routes FmaAffine math calls through pre-compiled SHCC v2 native kernel.
    bool interceptFmaAffine(const float* in, float* out, std::size_t n, const float* params,
                            void (*fallbackFn)(const float*, float*, std::size_t, const float*)) {
        ++counters_.calls_intercepted;
        if (active_ && api_layer_.dispatchFmaAffine("FmaAffine", in, out, n, params)) {
            ++counters_.shcc2_hits;
            return true;
        }
        ++counters_.shcc2_misses;
        if (fallbackFn) fallbackFn(in, out, n, params);
        return false;
    }

    // Intercepted handler 2: decides whether a VirtualAlloc call can safely attempt 2 MB Large Pages
    // (returns flags to try first; caller ALWAYS falls back silently to original 4 KB flags on failure).
    std::uint32_t decideLargePageAllocFlags(std::size_t sizeBytes,
                                            std::uint32_t originalFlags,
                                            bool largePageAvailable,
                                            std::uint32_t memLargePagesFlag) {
        ++counters_.calls_intercepted;
        if (active_ && largePageAvailable && sizeBytes >= r9::kLargePageSize2MB &&
            (sizeBytes % r9::kLargePageSize2MB) == 0u &&
            (originalFlags & memLargePagesFlag) == 0u) {
            ++counters_.large_page_upgrades;
            return originalFlags | memLargePagesFlag;
        }
        ++counters_.large_page_fallbacks;
        return originalFlags;
    }

    // Intercepted handler 3: guards against restrictive affinity/core-limiting overrides.
    // Returns fullSystemMask when requestedMask attempts to restrict cores against policy.
    std::uint64_t interceptAffinityMask(std::uint64_t requestedMask,
                                        std::uint64_t fullSystemMask,
                                        bool blockRestrictiveOverrides) {
        ++counters_.calls_intercepted;
        if (active_ && blockRestrictiveOverrides && requestedMask != 0 &&
            requestedMask != fullSystemMask) {
            ++counters_.restrictive_affinity_blocked;
            return fullSystemMask;
        }
        return requestedMask;
    }

#if defined(_WIN32)
    // Real PE32+ Import Address Table (IAT) hook installer for a loaded module on Windows.
    // Never modifies binaries on disk; patches only in-memory IAT thunk pointers with VirtualProtect.
    bool installIatHookWindows(HMODULE targetModule, const char* targetDllName,
                               const char* targetFuncName, void* detourFn,
                               void** outOriginalFn = nullptr) {
        if (!targetModule || !targetDllName || !targetFuncName || !detourFn) return false;
        auto* base = reinterpret_cast<std::uint8_t*>(targetModule);
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dir.VirtualAddress == 0 || dir.Size == 0) return false;

        auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
        for (; desc->Name != 0; ++desc) {
            const char* dllName = reinterpret_cast<const char*>(base + desc->Name);
            if (_stricmp(dllName, targetDllName) != 0) continue;

            auto* origThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
                base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
            auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
            for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++thunk) {
                if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) continue;
                auto* imp = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(imp->Name), targetFuncName) != 0) continue;

                void** slot = reinterpret_cast<void**>(&thunk->u1.Function);
                void* origFn = *slot;
                DWORD oldProt = 0;
                if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                    last_status_ = "VirtualProtect failed on IAT slot";
                    return false;
                }
                *slot = detourFn;
                DWORD tmp = 0;
                VirtualProtect(slot, sizeof(void*), oldProt, &tmp);

                slots_.push_back({std::string(targetDllName) + "!" + targetFuncName,
                                  slot, origFn, detourFn, true});
                if (outOriginalFn) *outOriginalFn = origFn;
                ++counters_.hooks_installed;
                active_ = true;
                return true;
            }
        }
        return false;
    }
#endif

private:
    bool active_ = false;
    std::string last_status_;
    HookCounters counters_{};
    r9::CentralizedApiLayer api_layer_{"X99FPSOPT_CENTRAL_CACHE"};
    std::vector<HookSlotRecord> slots_;
};

} // namespace r11
} // namespace shadercpu

#endif
