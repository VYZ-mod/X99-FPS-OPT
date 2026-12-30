#include "../core/shadercpu_r11_hook.hpp"
#include "../core/shadercpu_engine.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace shadercpu;

namespace {

int g_fallbackCalls = 0;
int g_detourCalls = 0;

void referenceFallbackFma(const float* in, float* out, std::size_t n, const float* params) {
    ++g_fallbackCalls;
    for (std::size_t i = 0; i < n; ++i) out[i] = in[i] * params[0] + params[1];
}

int originalDummyApi(int x) { return x + 1; }
int detourDummyApi(int x) { ++g_detourCalls; return x + 100; }

r9::CentralizedManifestEntry makeValidShcc2Entry(std::uint64_t backendHash) {
    const auto isa = static_cast<v75::IsaTarget>(v75::detectIsaCapabilities().max_target);
    auto code = r8::emitFmaAffineNativeX64(isa, r8::hostAbiTarget());
    r9::CentralizedManifestEntry e{};
    e.api_name = "FmaAffine";
    e.expected_backend_key_hash = backendHash;
    e.expected_crc32 = shadercpu::crc32(code.data(), code.size());
    e.expected_fnv1a64 = r8::computeCodeFnv64(code);
    e.artifact_bytes = code;
    return e;
}

} // namespace

int main() {
    const std::uint64_t backendHash = 0xB40AD99887766ULL;
    const auto good = makeValidShcc2Entry(backendHash);

    // 1. Anti-cheat guard MUST block hook preparation
    {
        r11::CallInterceptor acHook;
        assert(!acHook.prepareAndGate("game.exe", {"EasyAntiCheat_EOS.dll"}, {}, good, backendHash));
        assert(acHook.counters().anti_cheat_blocks == 1);
        assert(!acHook.active());
        std::printf("[PASS] testHookAntiCheatBlock\n");
    }

    // 2. Corrupted SHCC v2 MUST be rejected (INVALID)
    {
        r11::CallInterceptor badHook;
        auto corrupt = good;
        corrupt.artifact_bytes[0] ^= 0xAA;
        assert(!badHook.prepareAndGate("gow3_pc.exe", {"vulkan-1.dll"}, {}, corrupt, backendHash));
        assert(badHook.counters().shcc2_invalids == 1);
        std::printf("[PASS] testHookRejectsCorruptShcc2\n");
    }

    // 3. Install slot hook -> intercept -> apply SHCC v2 native kernel -> VirtualAlloc 2MB policy
    //    -> affinity guard -> exact detach/rollback restoring original pointer
    {
        r11::CallInterceptor hook;
        assert(hook.prepareAndGate("gow3_pc.exe", {"vulkan-1.dll"}, {}, good, backendHash));

        using DummyFn = int (*)(int);
        DummyFn slot = &originalDummyApi;
        assert(hook.installSlotHook("kernel32!DummyApi", reinterpret_cast<void**>(&slot),
                                    reinterpret_cast<void*>(&detourDummyApi)));
        assert(hook.active());
        assert(slot(5) == 105);
        assert(g_detourCalls == 1);

        // Route FmaAffine call through intercepted SHCC v2 native kernel (HIT, diff == 0)
        constexpr std::size_t N = 263;
        std::vector<float> in(N), out(N, 0.0f);
        for (std::size_t i = 0; i < N; ++i) in[i] = static_cast<float>(i) * 0.125f - 2.0f;
        const float params[2] = {1.5f, -0.25f};
        assert(hook.interceptFmaAffine(in.data(), out.data(), N, params, &referenceFallbackFma));
        assert(hook.counters().shcc2_hits == 1);
        assert(g_fallbackCalls == 0);
        for (std::size_t i = 0; i < N; ++i) {
            assert(std::fabs(out[i] - (in[i] * params[0] + params[1])) < 1e-4f);
        }

        // VirtualAlloc large-page decision: >= 2MB aligned upgrades; small falls back silently
        constexpr std::uint32_t kMemCommit = 0x1000u;
        constexpr std::uint32_t kMemLarge  = 0x20000000u;
        assert(hook.decideLargePageAllocFlags(r9::kLargePageSize2MB, kMemCommit, true, kMemLarge) ==
               (kMemCommit | kMemLarge));
        assert(hook.decideLargePageAllocFlags(4096u, kMemCommit, true, kMemLarge) == kMemCommit);
        assert(hook.counters().large_page_upgrades == 1);
        assert(hook.counters().large_page_fallbacks == 1);

        // Restrictive core affinity override blocked (preserves all cores & SMT)
        assert(hook.interceptAffinityMask(0x0F, 0x0FFFFFFF, true) == 0x0FFFFFFF);
        assert(hook.counters().restrictive_affinity_blocked == 1);

        // Detach MUST restore exact original function pointer
        hook.detachAndRestoreAll();
        assert(!hook.active());
        assert(hook.counters().hooks_restored == 1);
        assert(slot == &originalDummyApi);
        assert(slot(5) == 6);
        assert(g_detourCalls == 1);

        // After detach, FmaAffine falls back safely to original function (MISS)
        assert(!hook.interceptFmaAffine(in.data(), out.data(), N, params, &referenceFallbackFma));
        assert(hook.counters().shcc2_misses == 1);
        assert(g_fallbackCalls == 1);

        std::printf("[PASS] testHookInterceptDispatchAndRollback (hits=%llu misses=%llu lp_up=%llu restored=%llu)\n",
                    static_cast<unsigned long long>(hook.counters().shcc2_hits),
                    static_cast<unsigned long long>(hook.counters().shcc2_misses),
                    static_cast<unsigned long long>(hook.counters().large_page_upgrades),
                    static_cast<unsigned long long>(hook.counters().hooks_restored));
    }

    std::printf("ALL SHADERCPU R11 HOOK TESTS PASSED!\n");
    return 0;
}
