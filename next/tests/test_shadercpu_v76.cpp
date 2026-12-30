#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../core/shadercpu_v75_isa.hpp"
#include "../core/shadercpu_v75_profiles.hpp"
#include "../core/shadercpu_v75_engine.hpp"
#include "../core/shadercpu_v76_dispatch.hpp"

using namespace shadercpu;
using namespace shadercpu::v75;
using namespace shadercpu::v76;

static void testDispatchPlanV5AndBytecode() {
    TrainingOptionsV75 opts{};
    opts.quick_mode = true;
    opts.budget_seconds = 30;
    opts.base_repetitions = 3;
    opts.detected_llc_mb = 35;
    auto tr = runTrainingV75("", opts);
    assert(tr.ok);

    auto isa = detectIsaCapabilities();
    auto plan = compileDispatchPlanV5(tr.profile, isa);
    assert(plan.header.version == kShcpV5Version);
    assert(plan.num_bytecode_ops >= 8);
    assert(plan.dram_exceeds_llc == 1);

    // Save & reload SHCP v5
    const std::string path = "/tmp/test_shcp_v5.plan";
    std::string err;
    assert(saveDispatchPlanV5(path, plan, err));
    DispatchPlanV5 reloaded{};
    assert(loadDispatchPlanV5(path, reloaded, err));
    assert(reloaded.source_generation == plan.source_generation);

    // Verify hardware/ISA compatibility check accepts live and rejects mismatched
    std::string reason;
    assert(isPlanCompatibleWithHardware(reloaded, reloaded.cpu_family, reloaded.cpu_model,
                                        reloaded.active_physical_cores, isa, &reason));
    assert(!isPlanCompatibleWithHardware(reloaded, reloaded.cpu_family, reloaded.cpu_model,
                                         static_cast<std::uint16_t>(reloaded.active_physical_cores + 2), isa, &reason));
    IsaCapabilities noAvx{};
    if (reloaded.isa_flags_mask != 0) {
        assert(!isPlanCompatibleWithHardware(reloaded, reloaded.cpu_family, reloaded.cpu_model,
                                             reloaded.active_physical_cores, noAvx, &reason));
    }

    // Execute declarative bytecode with both live ISA and restricted ISA fallback
    bool promoted = false;
    auto cfgLive = executePipelineBytecode(reloaded, isa, &promoted);
    assert(cfgLive.workers >= 1);
    assert(isTargetSupported(cfgLive.target, isa));

    auto cfgFallback = executePipelineBytecode(reloaded, noAvx, &promoted);
    assert(cfgFallback.target == IsaTarget::ReferenceScalar);

    // Corrupt 1 byte and verify CRC32 rejects it
    std::FILE* f = std::fopen(path.c_str(), "r+b");
    assert(f != nullptr);
    std::fseek(f, 40, SEEK_SET);
    unsigned char b = 0;
    assert(std::fread(&b, 1, 1, f) == 1);
    b ^= 0xAA;
    std::fseek(f, 40, SEEK_SET);
    assert(std::fwrite(&b, 1, 1, f) == 1);
    std::fclose(f);
    DispatchPlanV5 bad{};
    assert(!loadDispatchPlanV5(path, bad, err));
    std::remove(path.c_str());

    // O(1) lookup across all 11 kernel classes
    for (std::size_t k = 0; k < kNumKernelClasses; ++k) {
        const auto& e = lookupDispatch(reloaded, static_cast<KernelClass>(k));
        assert(e.kernel_class == k);
        assert(e.workers >= 1);
    }
    std::printf("[PASS] testDispatchPlanV5AndBytecode (%s, %zu bytes)\n",
                plan.summary, sizeof(DispatchPlanV5));
}

static void testGameBehaviorClassifier() {
    assert(classifyGameThreads({}) == GameWorkloadKind::Idle);
    assert(classifyGameThreads({0.0, 0.0}) == GameWorkloadKind::Idle);
    assert(classifyGameThreads({80.0, 10.0, 5.0}) == GameWorkloadKind::SingleThreadBound);
    assert(classifyGameThreads({35.0, 30.0, 20.0}) == GameWorkloadKind::MixedBound);
    assert(classifyGameThreads({18.0, 16.0, 15.0, 14.0, 12.0, 10.0}) == GameWorkloadKind::ParallelBound);
    std::printf("[PASS] testGameBehaviorClassifier\n");
}

static void testGpuToCpuPrimitives() {
    auto isa = detectIsaCapabilities();
    const std::size_t N = 1029; // intentionally not a multiple of 8
    std::vector<float> a(N), b(N), out(N, 0.0f), scan(N, 0.0f);
    for (std::size_t i = 0; i < N; ++i) {
        a[i] = static_cast<float>(i + 1) * 0.25f;
        b[i] = static_cast<float>((i % 7) + 1) * 0.5f;
    }

    IsaTarget uRef = IsaTarget::ReferenceScalar, uSimd = IsaTarget::ReferenceScalar;
    const double sRef = cpuReduceSum(a.data(), N, IsaTarget::ReferenceScalar, isa, &uRef);
    const double sSimd = cpuReduceSum(a.data(), N, static_cast<IsaTarget>(isa.max_target), isa, &uSimd);
    assert(uRef == IsaTarget::ReferenceScalar);
    assert(std::fabs(sRef - sSimd) < 1e-1);

    cpuPrefixSumInclusive(a.data(), scan.data(), N);
    assert(std::fabs(static_cast<double>(scan[N - 1]) - sRef) < 1e-1);

    const double cs = cpuTiledTransform(a.data(), b.data(), out.data(), N, 32, 2);
    assert(std::isfinite(cs) && cs > 0.0);
    std::printf("[PASS] testGpuToCpuPrimitives (reduce=%s, diff=%.4f)\n",
                isaTargetName(uSimd), std::fabs(sRef - sSimd));
}

int main() {
    testDispatchPlanV5AndBytecode();
    testGameBehaviorClassifier();
    testGpuToCpuPrimitives();
    std::printf("\nALL V7.6 C++ TESTS PASSED!\n");
    return 0;
}
