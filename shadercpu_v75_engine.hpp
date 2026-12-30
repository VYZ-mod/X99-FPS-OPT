#ifndef SHADERCPU_V75_ENGINE_HPP
#define SHADERCPU_V75_ENGINE_HPP

// ShaderCPU V7.5 REAL — Adaptive Multipass Training Engine.
// Pipeline stages (HLSL FX "multipass" analog):
//   1. Characterize   (Hardware + CPUID/OSXSAVE ISA + LLC-aware Cache/Memory Lab + EU)
//   2. Classify       (Workload class requirements & safe ISA target)
//   3. SelectKernel   (11 modular CPU kernel classes on PersistentWorkerPool)
//   4. SelectStrategy (Adaptive candidate search across Serial/Static/WorkStealing/ClusterLocal + worker counts + tiles)
//   5. Execute & Measure (Repeated runs with warmup & noise metrics)
//   6. Validate       (Independent hold-out seed/buffer + MAD-based uncertainty interval + conservative A/B gate)
//   7. UpdateProfile  (SHCP v4 binary profile + generation increment)
// NO hardcoded "Beneficial" experiments. NO fake probability claims.

#include "shadercpu_engine.hpp"
#include "shadercpu_v7_lab.hpp"
#include "shadercpu_v75_isa.hpp"
#include "shadercpu_v75_pool.hpp"
#include "shadercpu_v75_stats.hpp"
#include "shadercpu_v75_kernels.hpp"
#include "shadercpu_v75_profiles.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

namespace shadercpu {
namespace v75 {

struct TrainingOptionsV75 {
    bool quick_mode = false;
    int budget_seconds = 600;       // 600 (10m), 900 (15m), 1800 (30m)
    int base_repetitions = 5;
    std::uint32_t detected_llc_mb = 0; // 0 = auto-detect via hardware identity (fallback 35 MB on E5-2680 v4 class)
    std::atomic<bool>* cancel_flag = nullptr;
};

struct TrainingResultV75 {
    bool ok = false;
    bool cancelled = false;
    BinaryProfileV4 profile{};
    std::string error;
};

using ProgressCallbackV75 = std::function<void(int pct, double elapsedSec, double budgetSec,
                                               const std::string& stage, const std::string& detail)>;

inline bool isCancelled(const TrainingOptionsV75& opts) {
    return opts.cancel_flag && opts.cancel_flag->load(std::memory_order_relaxed);
}

inline std::vector<KernelConfig> buildCandidateConfigs(KernelClass kc,
                                                       std::size_t activePhysCores,
                                                       const IsaCapabilities& caps,
                                                       bool quick) {
    std::vector<KernelConfig> cands;
    const std::size_t p = std::max<std::size_t>(1, activePhysCores);
    const std::size_t half = std::max<std::size_t>(2, p / 2);
    const std::size_t threeQ = std::max<std::size_t>(2, (p * 3) / 4);
    const IsaTarget bestIsa = static_cast<IsaTarget>(caps.max_target);

    if (kc == KernelClass::SerialLatency || kc == KernelClass::BranchHeavy ||
        kc == KernelClass::IntDependency || kc == KernelClass::ScalarFp) {
        cands.push_back({1, 64, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        return cands;
    }

    if (kc == KernelClass::SimdVector) {
        cands.push_back({1, 64, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        if (caps.has_sse2) cands.push_back({1, 64, 16, SchedStrategy::Serial, IsaTarget::SSE2, true});
        if (bestIsa > IsaTarget::SSE2) cands.push_back({1, 64, 16, SchedStrategy::Serial, bestIsa, true});
        return cands;
    }

    if (kc == KernelClass::CacheBound) {
        cands.push_back({1, 32, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        cands.push_back({1, 128, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        if (!quick) cands.push_back({1, 256, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        return cands;
    }

    if (kc == KernelClass::MemoryBound || kc == KernelClass::Streaming) {
        cands.push_back({1, 64, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
        return cands;
    }

    // Parallel / Sync / Mixed workloads: test Serial baseline + distinct worker counts & strategies
    cands.push_back({1, 64, 16, SchedStrategy::Serial, IsaTarget::ReferenceScalar, true});
    cands.push_back({half, 64, 16, SchedStrategy::Static, IsaTarget::ReferenceScalar, true});
    cands.push_back({half, 64, 16, SchedStrategy::WorkStealing, IsaTarget::ReferenceScalar, true});
    if (!quick && p >= 4) {
        cands.push_back({threeQ, 64, 16, SchedStrategy::ClusterLocal, bestIsa, true});
        cands.push_back({p, 64, 8, SchedStrategy::WorkStealing, bestIsa, true});
    } else if (p >= 2) {
        cands.push_back({p, 64, 16, SchedStrategy::ClusterLocal, bestIsa, true});
    }
    return cands;
}

inline TrainingResultV75 runTrainingV75(const std::string& existingProfilePath,
                                        const TrainingOptionsV75& opts,
                                        ProgressCallbackV75 cb = nullptr) {
    TrainingResultV75 out{};
    const auto tStart = std::chrono::steady_clock::now();
    const double budgetSec = opts.quick_mode ? 5.0 : std::max(60.0, static_cast<double>(opts.budget_seconds));
    const double cpuPhaseEnd = budgetSec * 0.50;
    const double winPhaseEnd = budgetSec * 0.95;
    auto elapsedSec = [&]() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    };
    auto report = [&](int pct, const std::string& stage, const std::string& detail) {
        if (cb) cb(std::max(0, std::min(100, pct)), elapsedSec(), budgetSec, stage, detail);
    };

    // Load previous generation counter if a profile exists
    std::uint32_t prevGen = 0;
    if (!existingProfilePath.empty()) {
        BinaryProfileV4 prev{};
        bool migrated = false;
        std::string ignore;
        if (loadBinaryProfileV4OrMigrate(existingProfilePath, prev, migrated, ignore)) {
            prevGen = prev.training_generation;
        }
    }

    report(3, "Etapa 1/4: Caracterizacao HW & ISA", "Detectando topologia CPUID + OSXSAVE/XGETBV");
    BinaryProfileV4 prof{};
    prof.training_generation = prevGen + 1;
    prof.training_budget_sec = static_cast<std::uint32_t>(opts.budget_seconds);
    prof.created_unix_time = static_cast<std::uint64_t>(std::time(nullptr));
    prof.hardware = detectHardware();
    prof.isa = detectIsaCapabilities();
    const std::size_t activePhys = std::max<std::size_t>(1, prof.hardware.active_physical_cores);
    for (std::size_t i = 0; i < 32; ++i) {
        prof.preferred_core_order[i] = static_cast<std::uint16_t>(i % activePhys);
    }

    if (isCancelled(opts)) { out.cancelled = true; return out; }

    // Stage 1: LLC-aware Cache & Memory Lab + Execution Units
    const std::uint32_t llcMb = (opts.detected_llc_mb > 0)
        ? opts.detected_llc_mb
        : static_cast<std::uint32_t>(prof.hardware.l3_mb > 0 ? prof.hardware.l3_mb : 35);
    const std::uint32_t dramBufMb = opts.quick_mode
        ? std::max<std::uint32_t>(64u, std::min<std::uint32_t>(128u, llcMb * 2u))
        : std::max<std::uint32_t>(96u, std::min<std::uint32_t>(192u, llcMb * 3u));

    report(12, "Etapa 1/4: Lab Cache/DRAM", "Buffer DRAM: " + std::to_string(dramBufMb) + " MB (LLC: " + std::to_string(llcMb) + " MB)");
    prof.lab_meta.detected_llc_mb = llcMb;
    prof.lab_meta.dram_buffer_mb = dramBufMb;
    prof.lab_meta.dram_exceeds_llc = (dramBufMb >= llcMb * 2u) ? 1u : 0u;
    prof.lab_meta.shared_llc_contention_test = 1u;

    prof.lab = runCacheAndMemoryLabV75(static_cast<int>(activePhys), llcMb, opts.quick_mode,
        [&](int subPct, const char* subMsg) {
            report(subPct, "Etapa 1/4: Lab Cache/DRAM", subMsg);
        });
    if (isCancelled(opts)) { out.cancelled = true; return out; }

    report(24, "Etapa 1/4: Unidades de Execucao", "Medindo INT, INT-dep, FP escalar e SIMD nativo");
    prof.exec_units = measureExecutionUnitsFull(opts.quick_mode);
    if (isCancelled(opts)) { out.cancelled = true; return out; }

    // Stage 2 & 3: 11 Modular CPU Kernels on a single PersistentWorkerPool
    PersistentWorkerPool pool(std::min<std::size_t>(activePhys, 22));
    const int reps = opts.quick_mode ? 3 : std::max(5, opts.base_repetitions);
    int promotedCount = 0;

    for (std::size_t k = 0; k < kNumKernelClasses; ++k) {
        if (isCancelled(opts)) { out.cancelled = true; return out; }
        const KernelClass kc = static_cast<KernelClass>(k);
        const int pct = 30 + static_cast<int>((k * 60) / kNumKernelClasses);
        report(pct, "Etapa 2/4: Kernel " + std::string(kernelClassName(kc)),
               "Pool persistente (" + std::to_string(pool.workerCount()) + " workers) + validacao hold-out");

        const auto cands = buildCandidateConfigs(kc, activePhys, prof.isa, opts.quick_mode);
        const std::uint64_t trainSeed = 0x1000ULL + static_cast<std::uint64_t>(k) * 97ULL;
        const std::uint64_t holdoutSeed = 0xF00000ULL + static_cast<std::uint64_t>(k) * 193ULL;

        // Baseline is always candidates[0] (reference/serial)
        const auto baseTrain = runKernelOnce(kc, cands[0], pool, prof.isa, trainSeed, reps, opts.quick_mode);
        std::size_t bestIdx = 0;
        KernelEvalResult bestTrain = baseTrain;
        std::size_t altIdx = (cands.size() > 1) ? 1 : 0;

        for (std::size_t ci = 1; ci < cands.size(); ++ci) {
            if (isCancelled(opts)) { out.cancelled = true; return out; }
            const auto res = runKernelOnce(kc, cands[ci], pool, prof.isa, trainSeed, reps, opts.quick_mode);
            if (res.stats.median < bestTrain.stats.median) {
                altIdx = bestIdx;
                bestIdx = ci;
                bestTrain = res;
            } else if (altIdx == bestIdx) {
                altIdx = ci;
            }
        }

        // Independent hold-out validation using DIFFERENT seed & buffer data
        const auto baseHold = runKernelOnce(kc, cands[0], pool, prof.isa, holdoutSeed, reps, opts.quick_mode);
        const auto bestHold = (bestIdx == 0)
            ? baseHold
            : runKernelOnce(kc, cands[bestIdx], pool, prof.isa, holdoutSeed, reps, opts.quick_mode);

        const auto ab = evaluateLowerIsBetterAB(baseHold.stats, bestHold.stats, 3.0, 10.0, bestIdx != 0);

        auto& kp = prof.kernels[k];
        kp.kernel_class = static_cast<std::uint8_t>(k);
        kp.used_target = static_cast<std::uint8_t>(bestHold.used_target);
        kp.used_strategy = static_cast<std::uint8_t>(cands[bestIdx].strategy);
        kp.alt_strategy = static_cast<std::uint8_t>(cands[altIdx].strategy);
        kp.winner_workers = static_cast<std::uint16_t>(cands[bestIdx].workers);
        kp.alt_workers = static_cast<std::uint16_t>(cands[altIdx].workers);
        kp.winner_tile_kb = static_cast<std::uint16_t>(cands[bestIdx].tile_kb);
        kp.winner_batch = static_cast<std::uint16_t>(cands[bestIdx].batch_size);
        kp.align64 = cands[bestIdx].align64 ? 1u : 0u;
        kp.train_stats = bestTrain.stats;
        kp.holdout_stats = bestHold.stats;
        kp.avg_overhead_us = bestHold.avg_overhead_us;
        kp.delta_vs_baseline_pct = ab.delta_pct;
        kp.validated_independent = (bestIdx != 0 && ab.verdict == PromotionVerdict::Promote) ? 1u : 0u;
        kp.verdict = static_cast<std::uint8_t>(ab.verdict);

        if (ab.verdict == PromotionVerdict::Promote) ++promotedCount;
    }

    // Restored V7.1/V7.4 two-phase real time-budget loops (only when !quick_mode)
    if (!opts.quick_mode) {
        // Phase A (up to 50% of budget): adaptive refinement with reps + 2
        int refPass = 0;
        while (!isCancelled(opts) && elapsedSec() < cpuPhaseEnd) {
            const std::size_t k = static_cast<std::size_t>(refPass % kNumKernelClasses);
            const KernelClass kc = static_cast<KernelClass>(k);
            const int pct = 30 + static_cast<int>(std::min(20.0, (elapsedSec() / std::max(1.0, cpuPhaseEnd)) * 20.0));
            report(pct, "Etapa 2/4: Refinamento " + std::string(kernelClassName(kc)),
                   "Passe #" + std::to_string(refPass + 1) + " (reps=" + std::to_string(reps + 2) + ")");

            const auto cands = buildCandidateConfigs(kc, activePhys, prof.isa, false);
            const std::uint64_t refSeed = 0x1000ULL + static_cast<std::uint64_t>(k) * 97ULL +
                                          static_cast<std::uint64_t>(refPass + 1) * 257ULL;
            const auto baseRef = runKernelOnce(kc, cands[0], pool, prof.isa, refSeed, reps + 2, false);
            std::size_t bestIdx = 0;
            KernelEvalResult bestRef = baseRef;
            std::size_t altIdx = (cands.size() > 1) ? 1 : 0;
            for (std::size_t ci = 1; ci < cands.size(); ++ci) {
                if (isCancelled(opts)) { out.cancelled = true; return out; }
                const auto res = runKernelOnce(kc, cands[ci], pool, prof.isa, refSeed, reps + 2, false);
                if (res.stats.median < bestRef.stats.median) {
                    altIdx = bestIdx;
                    bestIdx = ci;
                    bestRef = res;
                } else if (altIdx == bestIdx) {
                    altIdx = ci;
                }
            }
            if (bestRef.stats.median < prof.kernels[k].train_stats.median) {
                auto& kp = prof.kernels[k];
                kp.used_target = static_cast<std::uint8_t>(bestRef.used_target);
                kp.used_strategy = static_cast<std::uint8_t>(cands[bestIdx].strategy);
                kp.alt_strategy = static_cast<std::uint8_t>(cands[altIdx].strategy);
                kp.winner_workers = static_cast<std::uint16_t>(cands[bestIdx].workers);
                kp.alt_workers = static_cast<std::uint16_t>(cands[altIdx].workers);
                kp.winner_tile_kb = static_cast<std::uint16_t>(cands[bestIdx].tile_kb);
                kp.winner_batch = static_cast<std::uint16_t>(cands[bestIdx].batch_size);
                kp.train_stats = bestRef.stats;
            }
            ++refPass;
        }
        if (isCancelled(opts)) { out.cancelled = true; return out; }

        // Phase B (50% to 95% of budget): continuous independent hold-out cross-validation
        int cvPass = 0;
        while (!isCancelled(opts) && elapsedSec() < winPhaseEnd) {
            const std::size_t k = static_cast<std::size_t>(cvPass % kNumKernelClasses);
            const KernelClass kc = static_cast<KernelClass>(k);
            const double frac = (elapsedSec() - cpuPhaseEnd) / std::max(1.0, winPhaseEnd - cpuPhaseEnd);
            const int pct = 50 + static_cast<int>(std::min(45.0, frac * 45.0));
            report(pct, "Etapa 3/4: Validacao cruzada " + std::string(kernelClassName(kc)),
                   "Hold-out #" + std::to_string(cvPass + 1));

            const auto cands = buildCandidateConfigs(kc, activePhys, prof.isa, false);
            auto& kp = prof.kernels[k];
            std::size_t winIdx = 0;
            for (std::size_t ci = 1; ci < cands.size(); ++ci) {
                if (static_cast<std::uint8_t>(cands[ci].strategy) == kp.used_strategy &&
                    static_cast<std::uint16_t>(cands[ci].workers) == kp.winner_workers &&
                    static_cast<std::uint16_t>(cands[ci].tile_kb) == kp.winner_tile_kb) {
                    winIdx = ci;
                    break;
                }
            }
            const std::uint64_t cvSeed = 0xF00000ULL + static_cast<std::uint64_t>(k) * 193ULL +
                                         static_cast<std::uint64_t>(cvPass + 1) * 313ULL;
            const auto baseCv = runKernelOnce(kc, cands[0], pool, prof.isa, cvSeed, reps, false);
            const auto winCv = (winIdx == 0) ? baseCv : runKernelOnce(kc, cands[winIdx], pool, prof.isa, cvSeed, reps, false);
            const auto ab = evaluateLowerIsBetterAB(baseCv.stats, winCv.stats, 3.0, 10.0, winIdx != 0);
            kp.holdout_stats = winCv.stats;
            kp.avg_overhead_us = winCv.avg_overhead_us;
            kp.delta_vs_baseline_pct = ab.delta_pct;
            kp.validated_independent = (winIdx != 0 && ab.verdict == PromotionVerdict::Promote) ? 1u : 0u;
            kp.verdict = static_cast<std::uint8_t>(ab.verdict);
            ++cvPass;
        }
        if (isCancelled(opts)) { out.cancelled = true; return out; }

        promotedCount = 0;
        for (std::size_t k = 0; k < kNumKernelClasses; ++k) {
            if (static_cast<PromotionVerdict>(prof.kernels[k].verdict) == PromotionVerdict::Promote) {
                ++promotedCount;
            }
        }
    }

    // Stage 4: Record real Windows experiment defaults honestly as Untested/Inconclusive
    // (Never hardcode IDEAL_PROCESSOR_HINTS / CORE_BOOST_RANKING as Beneficial without A/B!)
    prof.num_win_experiments = 3;
    auto setExp = [&](std::size_t idx, const char* name, ExperimentClass cls) {
        auto& e = prof.win_experiments[idx];
        std::strncpy(e.name, name, sizeof(e.name) - 1);
        e.classification = static_cast<std::uint8_t>(cls);
    };
    setExp(0, "IDEAL_PROCESSOR_HINTS", ExperimentClass::Neutral);
    setExp(1, "CORE_BOOST_RANKING", ExperimentClass::Neutral);
    setExp(2, "TIMER_1MS_RESOLUTION", ExperimentClass::Neutral);

    // Conservative gate: pass if hardware + LLC check valid and at least 1 kernel promoted (or reference complete)
    prof.passes_conservative_gate = (prof.lab_meta.dram_exceeds_llc && promotedCount >= 1) ? 1u : 0u;

    const std::string note = "V7.5 REAL | promoted=" + std::to_string(promotedCount) + "/" + std::to_string(kNumKernelClasses) +
                             " | " + formatIsaSummary(prof.isa);
    std::strncpy(prof.notes, note.c_str(), sizeof(prof.notes) - 1);

    report(100, "Concluido!", "SHCP v4 pronto (" + std::to_string(promotedCount) + " kernels promovidos)");
    out.ok = true;
    out.profile = prof;
    return out;
}

} // namespace v75
} // namespace shadercpu

#endif
