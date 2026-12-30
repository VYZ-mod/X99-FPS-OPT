#ifndef SHADERCPU_GAMING_INTEGRATION_HPP
#define SHADERCPU_GAMING_INTEGRATION_HPP

// Module 5: Gaming Integration (reversible, honest boundary between closed EXEs and native SDK).
// Important engineering principle:
//   The OptimizationCache does NOT magically accelerate an unmodified closed-source game binary.
//   To produce additional FPS, compiled kernels must replace real work inside the game, emulator,
//   or linked libraries. For closed EXEs, only lightweight reversible OS policies are safe.

#include "shadercpu_execution_pipeline.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shadercpu {
namespace r7 {

struct ExternalGamePolicy {
    bool limit_cores = false;                // Always false
    bool disable_smt = false;                // Always false
    bool restrictive_affinity = false;       // Always false
    bool mass_ideal_processor_hints = false; // Disabled by default (avoid GoW3 1% low regression)
    bool timer_1ms_reversible = true;        // Optional, restored cleanly on F2 / focus loss
    bool telemetry_enabled = false;          // Always false (zero telemetry)
    bool fully_reversible = true;
};

inline ExternalGamePolicy makeSafeExternalGamePolicy() {
    return ExternalGamePolicy{};
}

// Ahead-of-time precompilation suite (GPU shader precompilation analog for CPU)
inline std::vector<WorkloadIR> standardWorkloadSuite() {
    return {
        {WorkloadOp::FmaAffine,             1.0005f,  0.001f, -1.0f, 1.0f, 0.0f, 256u},
        {WorkloadOp::BranchlessClampSelect, 1.25f,   -0.10f,  -1.0f, 1.0f, 0.15f, 256u},
        {WorkloadOp::TiledReduceSum,        1.0f,     0.0f,   -1.0f, 1.0f, 0.0f, 256u},
        {WorkloadOp::PrefixScanInclusive,   1.0f,     0.0f,   -1.0f, 1.0f, 0.0f, 256u},
        {WorkloadOp::ConstantFoldedLutMap,  1.1f,     0.05f,  -3.0f, 3.0f, 0.0f, 512u},
        {WorkloadOp::SoaTransformVec4,      0.995f,   0.02f,  -1.0f, 1.0f, 0.0f, 256u},
    };
}

inline std::size_t precompileStandardSuite(OptimizationCache& cache,
                                           const BroadwellArchProfile& backend,
                                           v75::IsaTarget requestedIsa = v75::IsaTarget::AVX2_FMA) {
    cache.bindOrInvalidate(backend);
    const auto suite = standardWorkloadSuite();
    for (const auto& ir : suite) {
        const auto v = compileWorkloadVariant(ir, backend, requestedIsa);
        cache.insertOrDeduplicate(v);
    }
    return cache.entries.size();
}

} // namespace r7
} // namespace shadercpu

#endif
