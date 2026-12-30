#ifndef SHADERCPU_V77_ADAPTIVE_HPP
#define SHADERCPU_V77_ADAPTIVE_HPP

// ShaderCPU X99 FPS OPT V7.7 REAL — Unified Adaptive Intelligence Engine.
// Evolves V7.6 directly without replacing SHCP v4/v5 or duplicating dispatchers:
//   - Broadwell-EP die classification (LCC <= 8C REJECTED, MCC 10-14C, HCC 16-22C).
//   - Does NOT assume active_logical_threads == 2 * active_physical_cores.
//   - Keeps ALL cores and threads FREE by default (Adaptive mode = reversible hints only).
//   - 3 Intervention Levels: Conservative (observe), Adaptive (default), Experimental (A/B + rollback).
//   - 8-class Game Adaptive Intelligence (GPU_BOUND ONLY with external GPU telemetry!).
//   - Multi-objective continuous learning (1% lows > 0.1% lows > p99/p95 > avg FPS > jitter > power/temp).
//   - Per-game adaptive profile store with hardware/topology fingerprint validation.
//   - Adaptive-frequency polling controller (low CPU overhead when stable).
//   - Direct F1 consumption of SHCP v5 DispatchPlanV5 + lookupDispatch() + executePipelineBytecode().

#include "rb_x99_v4.hpp"
#include "shadercpu_v75_isa.hpp"
#include "shadercpu_v75_profiles.hpp"
#include "shadercpu_v76_dispatch.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace shadercpu {
namespace v77 {

enum class BroadwellDie : std::uint8_t {
    RejectedLcc = 0,  // <= 8 active physical cores (explicitly excluded)
    Mcc         = 1,  // 10 - 14 active physical cores (e.g. E5-2680 v4 = 14C)
    Hcc         = 2,  // 16 - 22 active physical cores (up to E5-2699A v4 = 22C)
    Invalid     = 3
};

inline const char* broadwellDieName(BroadwellDie d) {
    switch (d) {
    case BroadwellDie::RejectedLcc: return "LCC_REJECTED";
    case BroadwellDie::Mcc:         return "MCC_10_14C";
    case BroadwellDie::Hcc:         return "HCC_16_22C";
    case BroadwellDie::Invalid:     return "INVALID";
    }
    return "UNKNOWN";
}

inline BroadwellDie classifyBroadwellDie(int activePhysicalCores, int activeLogicalThreads, bool* outAsymmetricSmt = nullptr) {
    if (activePhysicalCores <= 0 || activeLogicalThreads < activePhysicalCores ||
        activeLogicalThreads > activePhysicalCores * 2) {
        if (outAsymmetricSmt) *outAsymmetricSmt = false;
        return BroadwellDie::Invalid;
    }
    if (outAsymmetricSmt) {
        *outAsymmetricSmt = (activeLogicalThreads != activePhysicalCores &&
                             activeLogicalThreads != activePhysicalCores * 2);
    }
    if (activePhysicalCores <= 8) return BroadwellDie::RejectedLcc;
    if (activePhysicalCores <= 14 && activePhysicalCores >= 10) return BroadwellDie::Mcc;
    if (activePhysicalCores >= 16 && activePhysicalCores <= 22) return BroadwellDie::Hcc;
    // Odd core counts between 14 and 16 (e.g. 15C fused/disabled) treated conservatively as MCC if >= 10
    if (activePhysicalCores == 15) return BroadwellDie::Mcc;
    return BroadwellDie::Invalid;
}

enum class InterventionLevel : std::uint8_t {
    Conservative = 0,  // Observe & recommend only — zero scheduling mutations
    Adaptive     = 1,  // DEFAULT: reversible hints only, ALL cores/threads remain free!
    Experimental = 2   // Controlled A/B comparison with mandatory automatic rollback
};

inline const char* interventionLevelName(InterventionLevel lv) {
    switch (lv) {
    case InterventionLevel::Conservative: return "CONSERVATIVE";
    case InterventionLevel::Adaptive:     return "ADAPTIVE";
    case InterventionLevel::Experimental: return "EXPERIMENTAL";
    }
    return "UNKNOWN";
}

enum class GameBoundClass : std::uint8_t {
    UnknownInsufficientData = 0,
    SingleThreadBound       = 1,
    MixedBound              = 2,
    ParallelBound           = 3,
    MemoryBound             = 4,
    CacheLlcBound           = 5,
    SchedulingBound         = 6,
    GpuBound                = 7   // ONLY valid when external GPU util telemetry is provided!
};

inline const char* gameBoundClassName(GameBoundClass c) {
    switch (c) {
    case GameBoundClass::UnknownInsufficientData: return "UNKNOWN_INSUFFICIENT";
    case GameBoundClass::SingleThreadBound:       return "SINGLE_THREAD_BOUND";
    case GameBoundClass::MixedBound:              return "MIXED_BOUND";
    case GameBoundClass::ParallelBound:           return "PARALLEL_BOUND";
    case GameBoundClass::MemoryBound:             return "MEMORY_BOUND";
    case GameBoundClass::CacheLlcBound:           return "CACHE_LLC_BOUND";
    case GameBoundClass::SchedulingBound:         return "SCHEDULING_BOUND";
    case GameBoundClass::GpuBound:                return "GPU_BOUND";
    }
    return "UNKNOWN";
}

struct GameTelemetryInput {
    std::vector<double> thread_cpu_deltas_desc; // OS thread CPU-time deltas sorted descending
    std::uint32_t migrations = 0;
    std::uint32_t context_switches = 0;
    bool has_frametime = false;
    double frametime_p50_ms = 0.0;
    double frametime_p95_ms = 0.0;
    double frametime_p99_ms = 0.0;
    bool has_external_gpu_util = false;         // MUST come from real external GPU counter
    double external_gpu_util_pct = 0.0;
    double lab_ram_to_l3_bw_ratio = 1.0;        // From SHCP v4 lab (real measured)
    double lab_l3_contention_ratio = 1.0;
};

struct GameBehaviorAssessment {
    GameBoundClass bound_class = GameBoundClass::UnknownInsufficientData;
    v76::GameWorkloadKind base_kind = v76::GameWorkloadKind::Idle;
    float confidence_score = 0.0f;              // [0..1] evidence strength (NOT probability of FPS gain!)
    bool inconclusive = true;
    std::string reason;
};

inline GameBehaviorAssessment classifyGameBehaviorV77(const GameTelemetryInput& in) {
    GameBehaviorAssessment out{};
    out.base_kind = v76::classifyGameThreads(in.thread_cpu_deltas_desc);

    if (out.base_kind == v76::GameWorkloadKind::Idle) {
        out.bound_class = GameBoundClass::UnknownInsufficientData;
        out.confidence_score = 0.0f;
        out.inconclusive = true;
        out.reason = "no_active_thread_deltas";
        return out;
    }

    // Rule 1: GPU_BOUND ONLY when external GPU utilization telemetry actually exists!
    if (in.has_external_gpu_util && in.external_gpu_util_pct >= 94.0) {
        out.bound_class = GameBoundClass::GpuBound;
        out.confidence_score = in.has_frametime ? 0.90f : 0.70f;
        out.inconclusive = false;
        out.reason = "external_gpu_saturated";
        return out;
    }

    // Rule 2: Scheduling bound when thread migrations spike severely
    if (in.migrations >= 400 && in.context_switches >= 2000) {
        out.bound_class = GameBoundClass::SchedulingBound;
        out.confidence_score = 0.65f;
        out.inconclusive = false;
        out.reason = "high_migrations_and_context_switches";
        return out;
    }

    // Rule 3: Memory / LLC bound hint from real measured SHCP v4 lab ratios
    if (in.lab_ram_to_l3_bw_ratio > 0.0 && in.lab_ram_to_l3_bw_ratio < 0.35 &&
        out.base_kind == v76::GameWorkloadKind::ParallelBound) {
        out.bound_class = GameBoundClass::MemoryBound;
        out.confidence_score = 0.60f;
        out.inconclusive = !in.has_frametime;
        out.reason = "low_ram_vs_l3_bw_under_parallel_load";
        return out;
    }
    if (in.lab_l3_contention_ratio > 1.30 && out.base_kind != v76::GameWorkloadKind::SingleThreadBound) {
        out.bound_class = GameBoundClass::CacheLlcBound;
        out.confidence_score = 0.58f;
        out.inconclusive = !in.has_frametime;
        out.reason = "measured_llc_contention_ratio";
        return out;
    }

    // Rule 4: Direct thread distribution classification (reuses V7.6 classifyGameThreads!)
    switch (out.base_kind) {
    case v76::GameWorkloadKind::SingleThreadBound:
        out.bound_class = GameBoundClass::SingleThreadBound;
        out.confidence_score = in.has_frametime ? 0.80f : 0.55f;
        out.inconclusive = !in.has_frametime;
        out.reason = "top1_thread_dominant";
        break;
    case v76::GameWorkloadKind::ParallelBound:
        out.bound_class = GameBoundClass::ParallelBound;
        out.confidence_score = in.has_frametime ? 0.78f : 0.52f;
        out.inconclusive = !in.has_frametime;
        out.reason = "multi_thread_balanced";
        break;
    default:
        out.bound_class = GameBoundClass::MixedBound;
        out.confidence_score = in.has_frametime ? 0.75f : 0.50f;
        out.inconclusive = !in.has_frametime;
        out.reason = "mixed_thread_distribution";
        break;
    }
    return out;
}

// ===== Multi-Objective Continuous Learning =====
struct MultiObjectiveMetrics {
    bool valid = false;
    double fps_avg = 0.0;
    double fps_1pct_low = 0.0;
    double fps_01pct_low = 0.0;
    double frametime_p95_ms = 0.0;
    double frametime_p99_ms = 0.0;
    double jitter_ms = 0.0;
    double temp_c = 0.0;
    double power_w = 0.0;
};

struct MultiObjectiveVerdict {
    v75::PromotionVerdict verdict = v75::PromotionVerdict::Hold;
    double composite_delta_pct = 0.0;
    std::string reason;
};

// Priority order: 1% lows > 0.1% lows > p99/p95 > avg FPS > jitter > power/temp.
// Explicitly rejects an avg FPS gain if 1% lows or 0.1% lows regress noticeably!
inline MultiObjectiveVerdict evaluateMultiObjectiveAB(const MultiObjectiveMetrics& base,
                                                      const MultiObjectiveMetrics& cand,
                                                      double maxLowRegressPct = 2.0,
                                                      double minCompositeGainPct = 1.5) {
    MultiObjectiveVerdict v{};
    if (!base.valid || !cand.valid || base.fps_avg <= 0.0 || base.fps_1pct_low <= 0.0) {
        v.verdict = v75::PromotionVerdict::Hold;
        v.reason = "missing_real_frametime_or_lows";
        return v;
    }

    const double d1Low  = ((cand.fps_1pct_low - base.fps_1pct_low) / base.fps_1pct_low) * 100.0;
    const double d01Low = (base.fps_01pct_low > 0.0)
        ? ((cand.fps_01pct_low - base.fps_01pct_low) / base.fps_01pct_low) * 100.0 : d1Low;
    const double dAvg   = ((cand.fps_avg - base.fps_avg) / base.fps_avg) * 100.0;
    const double dP99   = (base.frametime_p99_ms > 0.0)
        ? ((base.frametime_p99_ms - cand.frametime_p99_ms) / base.frametime_p99_ms) * 100.0 : 0.0; // positive = better
    const double dJit   = (base.jitter_ms > 0.0)
        ? ((base.jitter_ms - cand.jitter_ms) / base.jitter_ms) * 100.0 : 0.0;

    // Hard stability guard: never approve avg FPS bump if 1% or 0.1% lows dropped past threshold
    if (d1Low < -maxLowRegressPct || d01Low < -(maxLowRegressPct * 1.5)) {
        v.verdict = v75::PromotionVerdict::Reject;
        v.composite_delta_pct = d1Low;
        v.reason = "lows_stability_regression";
        return v;
    }

    // Weighted multi-objective score emphasizing stability over peak avg FPS
    const double score = 0.35 * d1Low + 0.25 * d01Low + 0.20 * dP99 + 0.15 * dAvg + 0.05 * dJit;
    v.composite_delta_pct = score;
    if (score >= minCompositeGainPct) {
        v.verdict = v75::PromotionVerdict::Promote;
        v.reason = "multi_objective_gain";
    } else if (score <= -minCompositeGainPct) {
        v.verdict = v75::PromotionVerdict::Reject;
        v.reason = "multi_objective_regression";
    } else {
        v.verdict = v75::PromotionVerdict::Hold;
        v.reason = "inside_noise_band";
    }
    return v;
}

// ===== Per-Game Adaptive Profile Store =====
struct PerGameAdaptiveRecord {
    std::string exe_lower;
    std::uint16_t cpu_family = 0;
    std::uint16_t cpu_model = 0;
    std::uint16_t active_phys_cores = 0;
    GameBoundClass last_bound_class = GameBoundClass::UnknownInsufficientData;
    InterventionLevel level = InterventionLevel::Adaptive;
    std::uint32_t observations = 0;
    std::uint32_t regressions = 0;
    double best_composite_delta_pct = 0.0;
    bool promoted = false;
};

class PerGameAdaptiveStore {
public:
    void upsert(const PerGameAdaptiveRecord& rec) {
        for (auto& r : records_) {
            if (r.exe_lower == rec.exe_lower &&
                r.cpu_family == rec.cpu_family &&
                r.cpu_model == rec.cpu_model &&
                r.active_phys_cores == rec.active_phys_cores) {
                r = rec;
                return;
            }
        }
        if (records_.size() < 32) records_.push_back(rec);
    }

    const PerGameAdaptiveRecord* findCompatible(const std::string& exeLower,
                                                std::uint16_t cpuFamily,
                                                std::uint16_t cpuModel,
                                                std::uint16_t activePhysCores) const {
        for (const auto& r : records_) {
            if (r.exe_lower == exeLower &&
                r.cpu_family == cpuFamily &&
                r.cpu_model == cpuModel &&
                r.active_phys_cores == activePhysCores) {
                return &r;
            }
        }
        return nullptr;
    }

    std::size_t size() const { return records_.size(); }

private:
    std::vector<PerGameAdaptiveRecord> records_;
};

// ===== Adaptive-Frequency Low-Overhead Polling Controller =====
class AdaptivePollingController {
public:
    AdaptivePollingController(std::uint32_t fastMs = 500, std::uint32_t idleMs = 4000)
        : fastMs_(fastMs), idleMs_(idleMs), currentMs_(fastMs) {}

    std::uint32_t nextIntervalMs(bool stable) {
        if (stable) {
            ++stableStreak_;
            if (stableStreak_ >= 3) {
                currentMs_ = std::min<std::uint32_t>(idleMs_, currentMs_ * 2);
            }
        } else {
            stableStreak_ = 0;
            currentMs_ = fastMs_;
        }
        return currentMs_;
    }

    std::uint32_t currentIntervalMs() const { return currentMs_; }

private:
    std::uint32_t fastMs_;
    std::uint32_t idleMs_;
    std::uint32_t currentMs_;
    int stableStreak_ = 0;
};

// ===== Direct F1 Consumption of SHCP v5 DispatchPlanV5 =====
struct F1ExecutionPlanV77 {
    bool valid = false;
    bool keep_all_cores_free = true;       // V7.7 core principle: NEVER globally restrict affinity!
    bool apply_reversible_hints = false;
    InterventionLevel level = InterventionLevel::Adaptive;
    BroadwellDie die = BroadwellDie::Invalid;
    v75::KernelConfig bytecode_cfg{};
    bool bytecode_promoted = false;
    std::size_t hint_thread_budget = 1;    // How many hottest threads get IdealProcessor hints (NOT core cap!)
    std::string summary;
    std::string reject_reason;
};

inline F1ExecutionPlanV77 buildF1ExecutionPlanV77(const v76::DispatchPlanV5& plan,
                                                  const v75::IsaCapabilities& liveIsa,
                                                  std::uint16_t liveFamily,
                                                  std::uint16_t liveModel,
                                                  int livePhysCores,
                                                  int liveLogicalThreads,
                                                  InterventionLevel level,
                                                  const GameBehaviorAssessment& game) {
    F1ExecutionPlanV77 out{};
    out.level = level;
    out.keep_all_cores_free = true;

    bool asymSmt = false;
    out.die = classifyBroadwellDie(livePhysCores, liveLogicalThreads, &asymSmt);
    if (out.die == BroadwellDie::RejectedLcc || out.die == BroadwellDie::Invalid) {
        out.reject_reason = "unsupported_die_or_core_count_le_8";
        return out;
    }

    std::string compatReason;
    if (!v76::isPlanCompatibleWithHardware(plan, liveFamily, liveModel,
                                           static_cast<std::uint16_t>(livePhysCores), liveIsa, &compatReason)) {
        out.reject_reason = compatReason;
        return out;
    }

    // DIRECTLY consume SHCP v5 pipeline bytecode AND O(1) dispatch table lookup!
    out.bytecode_cfg = v76::executePipelineBytecode(plan, liveIsa, &out.bytecode_promoted);
    const auto& mixedEntry = v76::lookupDispatch(plan, v75::KernelClass::MixedWorkload);
    const auto& serialEntry = v76::lookupDispatch(plan, v75::KernelClass::SerialLatency);
    (void)serialEntry;

    if (level == InterventionLevel::Conservative) {
        out.apply_reversible_hints = false;
        out.hint_thread_budget = 0;
        out.valid = true;
        out.summary = "V77|CONSERVATIVE|OBSERVE_ONLY|" + std::string(broadwellDieName(out.die));
        return out;
    }

    // Adaptive / Experimental: reversible IdealProcessor hints ONLY, keeping ALL cores free!
    out.apply_reversible_hints = true;
    std::size_t budget = std::max<std::size_t>(1, mixedEntry.workers);
    if (game.bound_class == GameBoundClass::SingleThreadBound) {
        budget = std::min<std::size_t>(static_cast<std::size_t>(livePhysCores), std::max<std::size_t>(2, budget / 2));
    } else {
        budget = std::min<std::size_t>(static_cast<std::size_t>(livePhysCores), budget);
    }
    out.hint_thread_budget = budget;
    out.valid = true;

    out.summary = "V77|" + std::string(interventionLevelName(level)) +
                  "|" + std::string(broadwellDieName(out.die)) +
                  "|ALL_FREE" +
                  "|SHCPv5=" + (out.bytecode_promoted ? "PROMOTED" : "SAFE_BASE") +
                  "|HINTS=" + std::to_string(out.hint_thread_budget) +
                  "|GAME=" + std::string(gameBoundClassName(game.bound_class));
    return out;
}

} // namespace v77
} // namespace shadercpu

#endif
