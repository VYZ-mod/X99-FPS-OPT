#include "../core/shadercpu_r9_runtime.hpp"
#include "../core/shadercpu_engine.hpp"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace shadercpu;

namespace {

int runPgoWorkload(int iters, std::size_t n) {
    std::vector<float> in(n), out(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        in[i] = static_cast<float>(i % 1024) * 0.001f - 0.5f;
    }
    const float a = 1.0005f;
    const float b = 0.0012f;

    const auto t0 = std::chrono::steady_clock::now();
    volatile float sink = 0.0f;
    for (int r = 0; r < iters; ++r) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            float v = in[i] * a + b;
            // Realistic hot-branch pattern suited for PGO branch layout
            if (v < 0.75f) {
                v = (v > -0.75f) ? v : -0.75f;
            } else {
                v = 0.75f + (v - 0.75f) * 0.125f;
            }
            out[i] = v;
            acc += v;
        }
        sink = acc;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    std::printf("[PGO_BENCH] iters=%d n=%zu time_ms=%.3f sink=%.4f\n",
                iters, n, us / 1000.0, static_cast<double>(sink));
    return (sink > -1e9f && sink < 1e9f) ? 0 : 1;
}

void testLargePagesArena() {
    const auto cap = r9::queryLargePageSupport();
    assert(cap.base_page_bytes == 4096u);
    assert(cap.tlb_coverage_ratio == 512u);

    const char* constraint = r9::describeClosedGameLargePageConstraint();
    assert(constraint && std::strlen(constraint) > 20);

    // Request large pages; must succeed either with 2 MB pages or silent 4 KB fallback.
    r9::LargePageArena arena;
    std::string err;
    assert(arena.allocate(r9::kLargePageSize2MB, true, err));
    assert(arena.data() != nullptr);
    assert(arena.capacity() >= r9::kLargePageSize2MB);
    assert(arena.pageSizeBytes() == r9::kLargePageSize2MB || arena.pageSizeBytes() == r9::kBasePageSize4KB);

    // Place real x86-64 native leaf kernel inside arena and execute via W^X (RW -> RX).
    const auto isa = static_cast<v75::IsaTarget>(v75::detectIsaCapabilities().max_target);
    const auto code = r8::emitFmaAffineNativeX64(isa, r8::hostAbiTarget());
    std::uint8_t* slot = arena.bumpAlloc(code.size(), 64);
    assert(slot != nullptr);
    std::memcpy(slot, code.data(), code.size());
    assert(arena.sealExecutable(err));
    assert(arena.isExecutable());
    assert(arena.bumpAlloc(16) == nullptr); // Must refuse writes after sealing RX.

    auto fn = reinterpret_cast<r8::NativeFmaFn>(slot);
    constexpr std::size_t N = 131; // Non-multiple of 8 to test SIMD + scalar tail.
    std::vector<float> in(N), out(N, 0.0f);
    for (std::size_t i = 0; i < N; ++i) in[i] = static_cast<float>(i) * 0.25f - 4.0f;
    const float params[2] = {1.75f, -0.5f};
    fn(in.data(), out.data(), N, params);
    for (std::size_t i = 0; i < N; ++i) {
        const float expected = in[i] * params[0] + params[1];
        assert(std::fabs(out[i] - expected) < 1e-4f);
    }

    std::printf("[PASS] testLargePagesArena (used_large_pages=%s page=%zuKB tlb_4k=%zu tlb_used=%zu)\n",
                arena.usedLargePages() ? "YES" : "NO_FALLBACK_4KB",
                arena.pageSizeBytes() / 1024u,
                arena.estimatedTlbEntries4KB(),
                arena.estimatedTlbEntriesUsed());
}

void testWorkingSetStabilityController() {
    r9::WorkingSetPolicyConfig cfg{};
    r9::WorkingSetStabilityController ctrl;

    constexpr std::uint64_t GB = 1024ull * 1024ull * 1024ull;
    // Healthy RAM on F1 attach -> prefetch & raise floor
    r9::MemoryTelemetrySample s1{32 * GB, 16 * GB, 4 * GB, 1000, 1000};
    auto d1 = ctrl.evaluateAndApplyMockOrLive(cfg, s1);
    assert(d1.action == r9::WorkingSetAction::PrefetchAndRaiseFloor);
    assert(d1.prefetch_requested);
    assert(ctrl.floorActive());

    // Healthy RAM, low faults -> hold floor
    r9::MemoryTelemetrySample s2{32 * GB, 15 * GB, 4 * GB, 1020, 2000};
    auto d2 = ctrl.evaluateAndApplyMockOrLive(cfg, s2);
    assert(d2.action == r9::WorkingSetAction::HoldFloor);
    assert(ctrl.floorActive());

    // Tight RAM -> automatic backoff to avoid worsening paging
    r9::MemoryTelemetrySample s3{32 * GB, 1 * GB, 4 * GB, 1100, 3000};
    auto d3 = ctrl.evaluateAndApplyMockOrLive(cfg, s3);
    assert(d3.action == r9::WorkingSetAction::AutoBackoffRestore);
    assert(!ctrl.floorActive());

    // F1 re-entry when RAM recovers
    r9::MemoryTelemetrySample s4{32 * GB, 14 * GB, 4 * GB, 1500, 4000};
    auto d4 = ctrl.evaluateAndApplyMockOrLive(cfg, s4);
    assert(d4.action == r9::WorkingSetAction::PrefetchAndRaiseFloor);
    assert(ctrl.floorActive());

    // F2 reversible restore
    auto d5 = ctrl.restoreOnF2();
    assert(d5.action == r9::WorkingSetAction::RestoreOnF2);
    assert(!ctrl.floorActive());

    // Verify live OS memory sampling works on Linux/Windows
    const auto live = r9::sampleSystemMemory();
    assert(live.total_phys_bytes > 0);
    std::printf("[PASS] testWorkingSetStabilityController (live_total_MB=%llu live_avail_MB=%llu)\n",
                static_cast<unsigned long long>(live.total_phys_bytes / (1024ull * 1024ull)),
                static_cast<unsigned long long>(live.avail_phys_bytes / (1024ull * 1024ull)));
}

void testAntiCheatGuardAndCentralizedApi() {
    // Anti-cheat detection matrix
    assert(r9::detectAntiCheatSignature("start_protected_game.exe").detected);
    assert(r9::detectAntiCheatSignature("game.exe", {"BEClient_x64.dll"}).detected);
    assert(r9::detectAntiCheatSignature("valorant.exe", {}, {"vgk.sys"}).detected);
    assert(r9::detectAntiCheatSignature("cod.exe", {}, {"randgrid.sys"}).detected);
    assert(r9::detectAntiCheatSignature("cs2.exe", {"faceitclient.dll"}).detected);
    assert(r9::detectAntiCheatSignature("fc25.exe", {"EAAntiCheat.GameServiceLauncher.exe"}).detected);
    assert(!r9::detectAntiCheatSignature("gow3_pc.exe", {"vulkan-1.dll", "kernel32.dll"}).detected);

    // Prepare real SHCC v2 native code artifact
    const auto isa = static_cast<v75::IsaTarget>(v75::detectIsaCapabilities().max_target);
    auto code = r8::emitFmaAffineNativeX64(isa, r8::hostAbiTarget());
    const std::uint64_t backendHash = 0xB40AD123456789ULL;

    r9::CentralizedManifestEntry good{};
    good.api_name = "FmaAffine";
    good.expected_backend_key_hash = backendHash;
    good.expected_crc32 = shadercpu::crc32(code.data(), code.size());
    good.expected_fnv1a64 = r8::computeCodeFnv64(code);
    good.artifact_bytes = code;

    r9::CentralizedApiLayer layer("X99FPSOPT_CENTRAL_CACHE");

    // 1. Corrupt CRC must be rejected (INVALID)
    auto corrupt = good;
    corrupt.artifact_bytes[0] ^= 0xFF;
    assert(!layer.registerArtifact(corrupt, backendHash));
    assert(layer.counters().invalids == 1);

    // 2. Wrong backend_key_hash must be rejected (INVALID)
    assert(!layer.registerArtifact(good, backendHash + 1));
    assert(layer.counters().invalids == 2);

    // 3. Valid artifact registers cleanly
    assert(layer.registerArtifact(good, backendHash));

    // 4. Anti-cheat game MUST fall back to EXTERNAL_SAFE_ONLY (0 DLL load)
    assert(layer.attachForGame("game.exe", {"EasyAntiCheat_EOS.dll"}) ==
           r9::CentralizedRuntimeMode::ExternalSafeOnly);
    assert(layer.counters().anti_cheat_blocks == 1);
    assert(layer.counters().game_folder_files_written == 0);

    // 5. Non-anti-cheat game attaches centralized API layer & dispatches real kernel (HIT)
    assert(layer.attachForGame("gow3_pc.exe", {"vulkan-1.dll"}) ==
           r9::CentralizedRuntimeMode::CentralizedApiAttached);
    constexpr std::size_t N = 259;
    std::vector<float> in(N), out(N, 0.0f);
    for (std::size_t i = 0; i < N; ++i) in[i] = static_cast<float>(i) * 0.1f;
    const float params[2] = {2.0f, 3.0f};
    assert(layer.dispatchFmaAffine("FmaAffine", in.data(), out.data(), N, params));
    assert(layer.counters().hits == 1);
    for (std::size_t i = 0; i < N; ++i) {
        assert(std::fabs(out[i] - (in[i] * 2.0f + 3.0f)) < 1e-4f);
    }

    // 6. Unknown API call records MISS cleanly
    assert(!layer.dispatchFmaAffine("UnknownOp", in.data(), out.data(), N, params));
    assert(layer.counters().misses == 1);

    // 7. F2 detaches cleanly and leaves 0 files in game folder
    layer.detachAndRestore();
    assert(layer.mode() == r9::CentralizedRuntimeMode::DetachedRestored);
    assert(layer.counters().game_folder_files_written == 0);

    std::printf("[PASS] testAntiCheatGuardAndCentralizedApi (hits=%llu misses=%llu invalids=%llu ac_blocks=%llu)\n",
                static_cast<unsigned long long>(layer.counters().hits),
                static_cast<unsigned long long>(layer.counters().misses),
                static_cast<unsigned long long>(layer.counters().invalids),
                static_cast<unsigned long long>(layer.counters().anti_cheat_blocks));
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--pgo-train") {
        return runPgoWorkload(400, 16384);
    }
    if (argc >= 2 && std::string(argv[1]) == "--pgo-bench") {
        return runPgoWorkload(800, 16384);
    }

    testLargePagesArena();
    testWorkingSetStabilityController();
    testAntiCheatGuardAndCentralizedApi();
    std::printf("ALL SHADERCPU R9 PRIORITY TESTS PASSED!\n");
    return 0;
}
