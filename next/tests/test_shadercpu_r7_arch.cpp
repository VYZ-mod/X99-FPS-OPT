#include "../core/shadercpu_engine.hpp"
#include "../core/shadercpu_gaming_integration.hpp"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace shadercpu;
using namespace shadercpu::r7;

static void testArchBackend() {
    auto b = buildBroadwellEpTargetProfile(14, 35, true);
    assert(b.is_broadwell_ep_class);
    assert(b.smt_enabled);
    assert(!b.allow_core_limiting);
    assert(!b.allow_smt_disable);
    assert(!b.allow_restrictive_affinity);
    assert(b.l1d.size_bytes == 32u * 1024u);
    assert(b.l2.size_bytes == 256u * 1024u);
    assert(b.l3.size_bytes == 35u * 1024u * 1024u);
    assert(b.fma_pipes_256 == 2u);
    assert(b.store_addr_ports == 3u);
    assert(computeTileBytes(b, TileLevel::L1D) >= 4096u);
    assert(computeTileBytes(b, TileLevel::L2) >= 32768u);
    assert(compilerFlagsGccClang(b).find("broadwell") != std::string::npos);
    assert(compilerFlagsMsvc(b).find("AVX2") != std::string::npos);

    auto bNoAvx = buildBroadwellEpTargetProfile(14, 35, false);
    assert(b.backend_key_hash != bNoAvx.backend_key_hash);
    assert(selectSafeIsaTarget(bNoAvx, v75::IsaTarget::AVX2_FMA) == v75::IsaTarget::SSE2);
    std::printf("[PASS] testArchBackend\n");
}

static void testCompilerAndCachePersistence() {
    const auto liveHw = detectHardware();
    const auto liveIsa = v75::detectIsaCapabilities();
    const auto backend = detectArchBackend(liveHw, liveIsa);

    OptimizationCache cache;
    const std::size_t n1 = precompileStandardSuite(cache, backend, v75::IsaTarget::AVX2_FMA);
    assert(n1 == 6u);
    // Re-precompiling identical suite must deduplicate (zero growth)
    const std::size_t n2 = precompileStandardSuite(cache, backend, v75::IsaTarget::AVX2_FMA);
    assert(n2 == 6u);
    assert(cache.stats.dedup_hits >= 6u);

    const std::string path = "/tmp/test_shadercpu_r7.shcc";
    std::string err;
    assert(cache.saveToFile(path, err));

    // Reload cleanly on matching backend
    OptimizationCache loaded;
    assert(loaded.loadFromFile(path, backend, err));
    assert(loaded.entries.size() == 6u);

    // Mismatched backend hash must invalidate cache cleanly
    auto diffBackend = backend;
    diffBackend.backend_key_hash ^= 0x12345ULL;
    OptimizationCache badLoad;
    assert(!badLoad.loadFromFile(path, diffBackend, err));
    assert(badLoad.stats.invalidations >= 1u);

    // Corrupted payload must fail CRC32 integrity check
    {
        std::fstream fs(path, std::ios::binary | std::ios::in | std::ios::out);
        fs.seekp(static_cast<std::streamoff>(sizeof(CacheFileHeader)));
        char b = 0;
        fs.get(b);
        fs.seekp(static_cast<std::streamoff>(sizeof(CacheFileHeader)));
        b ^= 0x5A;
        fs.put(b);
    }
    OptimizationCache corruptLoad;
    assert(!corruptLoad.loadFromFile(path, backend, err));
    assert(corruptLoad.stats.invalidations >= 1u);
    std::remove(path.c_str());

    std::printf("[PASS] testCompilerAndCachePersistence (dedup=%llu)\n",
                static_cast<unsigned long long>(cache.stats.dedup_hits));
}

static void testExecutionPipelineEquivalenceAndReuse() {
    const auto liveHw = detectHardware();
    const auto liveIsa = v75::detectIsaCapabilities();
    const auto backend = detectArchBackend(liveHw, liveIsa);

    OptimizationCache cache;
    ExecutionPipeline pipe(backend);
    assert(pipe.workerCount() >= 1u);

    const std::size_t n = 131072u;
    std::vector<float> in(n), outRef(n), outOpt(n);
    for (std::size_t i = 0; i < n; ++i) {
        in[i] = static_cast<float>((static_cast<int>(i % 1000) - 500)) * 0.004f;
    }

    // FmaAffine equivalence
    WorkloadIR fmaIr{WorkloadOp::FmaAffine, 1.0005f, 0.001f, -1.0f, 1.0f, 0.0f, 256u};
    const auto refV = compileWorkloadVariant(fmaIr, backend, v75::IsaTarget::ReferenceScalar);
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < 20; ++r) executeCompiledVariant(refV, in.data(), outRef.data(), n);
    const double scalarUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20.0;

    auto res1 = pipe.run(fmaIr, cache, in.data(), outOpt.data(), n, v75::IsaTarget::AVX2_FMA, true);
    assert(!res1.from_cache); // First run compiled & cached
    auto res2 = pipe.run(fmaIr, cache, in.data(), outOpt.data(), n, v75::IsaTarget::AVX2_FMA, true);
    assert(res2.from_cache);  // Second run reused from cache

    double maxDiff = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(outRef[i] - outOpt[i])));
    }
    assert(maxDiff < 1e-4);

    // BranchlessClampSelect equivalence
    WorkloadIR clampIr{WorkloadOp::BranchlessClampSelect, 1.25f, -0.10f, -1.0f, 1.0f, 0.15f, 256u};
    const auto clampRef = compileWorkloadVariant(clampIr, backend, v75::IsaTarget::ReferenceScalar);
    executeCompiledVariant(clampRef, in.data(), outRef.data(), n);
    auto clampRes = pipe.run(clampIr, cache, in.data(), outOpt.data(), n, v75::IsaTarget::AVX2_FMA, true);
    (void)clampRes;
    double clampDiff = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        clampDiff = std::max(clampDiff, static_cast<double>(std::fabs(outRef[i] - outOpt[i])));
    }
    assert(clampDiff < 1e-4);

    // TiledReduceSum memoization / reuse
    WorkloadIR redIr{WorkloadOp::TiledReduceSum, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f, 256u};
    auto r1 = pipe.run(redIr, cache, in.data(), nullptr, n, v75::IsaTarget::ReferenceScalar, false);
    assert(!r1.from_memo);
    auto r2 = pipe.run(redIr, cache, in.data(), nullptr, n, v75::IsaTarget::ReferenceScalar, false);
    assert(r2.from_memo);
    assert(std::fabs(r1.scalar_result - r2.scalar_result) < 1e-6);

    // ConstantFoldedLutMap execution
    WorkloadIR lutIr{WorkloadOp::ConstantFoldedLutMap, 1.1f, 0.05f, -3.0f, 3.0f, 0.0f, 512u};
    auto lutRes = pipe.run(lutIr, cache, in.data(), outOpt.data(), n, v75::IsaTarget::AVX2_FMA, true);
    (void)lutRes;

    // Gaming Integration safety policy invariants
    const auto pol = makeSafeExternalGamePolicy();
    assert(!pol.limit_cores);
    assert(!pol.disable_smt);
    assert(!pol.restrictive_affinity);
    assert(!pol.mass_ideal_processor_hints);
    assert(!pol.telemetry_enabled);
    assert(pol.fully_reversible);

    std::printf("[PASS] testExecutionPipelineEquivalenceAndReuse (scalar=%.1fus opt=%.1fus diff=%.6f memo=OK)\n",
                scalarUs, res2.elapsed_us, maxDiff);
}

int main() {
    testArchBackend();
    testCompilerAndCachePersistence();
    testExecutionPipelineEquivalenceAndReuse();
    std::printf("ALL SHADERCPU R7 5-MODULE TESTS PASSED!\n");
    return 0;
}
