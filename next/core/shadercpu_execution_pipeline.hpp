#ifndef SHADERCPU_EXECUTION_PIPELINE_HPP
#define SHADERCPU_EXECUTION_PIPELINE_HPP

// Module 4: Execution Pipeline (non-restrictive, cache-aligned persistent execution).
// Hard guarantees:
//   - ZERO core limiting
//   - ZERO SMT disabling
//   - ZERO restrictive thread affinity
//   - Reuses PersistentWorkerPool (zero per-frame std::thread spawn/destroy)
//   - Automatic serial fallback for tiny arrays so threading overhead never hurts latency

#include "shadercpu_optimization_cache.hpp"
#include "shadercpu_v75_pool.hpp"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace shadercpu {
namespace r7 {

struct PipelineExecResult {
    double scalar_result = 0.0;
    double elapsed_us = 0.0;
    v75::IsaTarget used_isa = v75::IsaTarget::ReferenceScalar;
    bool from_cache = false;
    bool from_memo = false;
    std::size_t workers_used = 1;
};

class ExecutionPipeline {
public:
    explicit ExecutionPipeline(const BroadwellArchProfile& backend)
        : backend_(backend),
          pool_(std::max<std::size_t>(1, backend.active_physical_cores)) {}

    std::size_t workerCount() const { return pool_.workerCount(); }

    PipelineExecResult run(const WorkloadIR& ir,
                           OptimizationCache& cache,
                           const float* in,
                           float* out,
                           std::size_t n,
                           v75::IsaTarget requestedIsa = v75::IsaTarget::AVX2_FMA,
                           bool allowParallel = true) {
        PipelineExecResult res{};
        const auto t0 = std::chrono::steady_clock::now();

        const std::uint64_t prevHits = cache.stats.hits;
        const CompiledVariant v = cache.lookupOrCompile(ir, backend_, requestedIsa);
        res.from_cache = (cache.stats.hits > prevHits);
        res.used_isa = static_cast<v75::IsaTarget>(v.target_isa);

        const auto op = static_cast<WorkloadOp>(v.op);
        if (op == WorkloadOp::TiledReduceSum && in && n > 0) {
            const std::uint64_t inHash = shadercpu::crc32(
                reinterpret_cast<const std::uint8_t*>(in), std::min<std::size_t>(n, 4096u) * sizeof(float));
            const std::uint64_t keyHash = fnv1aMix(inHash, n);
            double memo = 0.0;
            if (cache.lookupScalarMemo(v.canonical_ir_hash, keyHash, memo)) {
                res.scalar_result = memo;
                res.from_memo = true;
                res.elapsed_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
                return res;
            }
            res.scalar_result = executeCompiledVariant(v, in, out, n, nullptr);
            cache.storeScalarMemo(v.canonical_ir_hash, keyHash, res.scalar_result);
            res.elapsed_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            return res;
        }

        const bool canParallel = allowParallel &&
                                 out != nullptr &&
                                 n >= 65536u &&
                                 pool_.workerCount() >= 2u &&
                                 (op == WorkloadOp::FmaAffine ||
                                  op == WorkloadOp::BranchlessClampSelect ||
                                  op == WorkloadOp::ConstantFoldedLutMap);

        const PrecomputedLut* lut = cache.findLut(v.canonical_ir_hash);

        if (canParallel) {
            const std::size_t workers = pool_.workerCount();
            const std::size_t grain = std::max<std::size_t>(4096u, (n + workers - 1u) / workers);
            // Round chunk up to 16 floats (64B cache line) to eliminate false sharing across worker writes
            const std::size_t alignedGrain = ((grain + 15u) / 16u) * 16u;
            const std::size_t numChunks = (n + alignedGrain - 1u) / alignedGrain;
            res.workers_used = std::min(workers, numChunks);

            pool_.parallelFor(numChunks, res.workers_used, 1u, v75::SchedStrategy::WorkStealing, [&](std::size_t /*workerIdx*/, std::size_t chunkIdx) {
                const std::size_t start = chunkIdx * alignedGrain;
                if (start >= n) return;
                const std::size_t count = std::min(alignedGrain, n - start);
                executeCompiledVariant(v, in + start, out + start, count, lut);
            });
        } else {
            res.workers_used = 1u;
            res.scalar_result = executeCompiledVariant(v, in, out, n, lut);
        }

        res.elapsed_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        return res;
    }

private:
    BroadwellArchProfile backend_;
    v75::PersistentWorkerPool pool_;
};

} // namespace r7
} // namespace shadercpu

#endif
