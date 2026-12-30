#ifndef SHADERCPU_V7_F1_POLICY_HPP
#define SHADERCPU_V7_F1_POLICY_HPP

#include "shadercpu_v7_profiles.hpp"
#include "shadercpu_v75_profiles.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace shadercpu {

// Runtime F1 decision derived directly from ALL measured SHCP v3 Lab + Execution Unit metrics:
//   - L1 / L2 bandwidth & latency (L1L2-ISO)
//   - L3 contention (L3-THROTTLE)
//   - L3 vs RAM-R/RAM-W bandwidth balance (RAM-BW-CAP)
//   - False sharing penalty (FS-STRIDE)
//   - Core-to-core ping-pong latency (PP-CLUSTER)
//   - INT vs INT-dep instruction chain latency (INT-DEP-BOOST)
//   - Scalar FP vs SSE/AVX2/FMA throughput (SIMD-ISO)
//   - Windows TIMER_1MS_RESOLUTION safety guard (T1MS-BLOCKED)
// Explicitly EXCLUDES the 9 synthetic game kernels. Zero benchmarks executed at F1 time.
struct F1RuntimeDecision {
    std::size_t max_physical_hints = 1;
    std::size_t recommended_working_set_kb = 256;
    bool allow_timer_1ms = true;
    bool l1l2_cache_isolate = false;
    bool l3_contention_throttle = false;
    bool ram_bw_cap = false;
    bool false_sharing_stride = false;
    bool pingpong_cluster = false;
    bool int_dep_boost = false;
    bool simd_phys_isolate = false;
    std::vector<std::size_t> core_indices; // indices into the base boost+NUMA-sorted core list
    std::string summary;
};

inline F1RuntimeDecision computeF1RuntimeDecision(const BinaryProfileV3& profile,
                                                  ProfileId selectedProfile,
                                                  std::size_t activePhysicalCores,
                                                  bool useAllPhysicalCores,
                                                  bool userRequestedTimer1ms) {
    F1RuntimeDecision d{};
    const std::size_t p = std::max<std::size_t>(1, activePhysicalCores);

    // Base worker budget from specialized profile (or full physical core count if user toggled it)
    if (useAllPhysicalCores) {
        d.max_physical_hints = p;
    } else {
        const std::size_t idx = (static_cast<std::size_t>(selectedProfile) < kNumSpecializedProfiles)
            ? static_cast<std::size_t>(selectedProfile)
            : static_cast<std::size_t>(ProfileId::GamingMixed);
        std::size_t w = profile.profiles[idx].winner_config.worker_count;
        if (w == 0) {
            w = profile.profiles[static_cast<std::size_t>(ProfileId::GamingMain)].winner_config.worker_count;
        }
        d.max_physical_hints = std::min(p, std::max<std::size_t>(1, w));
    }

    const auto& lab = profile.lab;
    const auto& eu = profile.exec_units;
    std::vector<std::string> tags;

    // 1. L1 / L2 bandwidth & latency:
    //    On Broadwell-EP each physical core owns a private 32 KB L1d + 256 KB L2.
    //    If L2 latency cliff vs L1 is steep (>3.5x) OR L2 bandwidth falls sharply vs L1 (<0.72),
    //    isolate hot threads onto distinct physical cores (no SMT sibling contention for L1/L2)
    //    via CPU Sets + Ideal Processor hints so each thread keeps its full private L1/L2 slice.
    const bool l1l2LatCliff = (lab.l1_ns > 0.0 && lab.l2_ns > 0.0 && (lab.l2_ns / lab.l1_ns) > 3.5);
    const bool l1l2BwDrop   = (lab.l1_bw_gbps > 0.0 && lab.l2_bw_gbps > 0.0 && (lab.l2_bw_gbps / lab.l1_bw_gbps) < 0.72);
    if (l1l2LatCliff || l1l2BwDrop) {
        d.l1l2_cache_isolate = true;
        d.recommended_working_set_kb = l1l2LatCliff ? 32 : 256;
        tags.push_back("L1L2-ISO");
    } else if (lab.l2_bw_gbps > 0.0 && lab.l3_bw_gbps > 0.0 && (lab.l3_bw_gbps / lab.l2_bw_gbps) > 0.80) {
        d.recommended_working_set_kb = 2560;
    }

    // 2. L3 contention throttle: if multi-core LLC contention slows per-thread bandwidth > 25%,
    //    avoid saturating every physical core (unless user explicitly forced all physical cores).
    if (lab.l3_contention_ratio > 1.25) {
        d.l3_contention_throttle = true;
        if (!useAllPhysicalCores && p > 4) {
            d.max_physical_hints = std::min(d.max_physical_hints, std::max<std::size_t>(4, p - 2));
        }
        tags.push_back("L3-THROTTLE");
    }

    // 3. Cache (L1/L2/L3) vs RAM R/W bandwidth balance: if RAM is heavily bottlenecked relative to L3,
    //    cap hot-thread placement slightly so the memory controller isn't flooded.
    const double avgRamBw = 0.5 * (lab.dram_read_bw_gbps + lab.dram_write_bw_gbps);
    const double l3Bw = std::max(1.0, lab.l3_bw_gbps);
    if (lab.dram_read_bw_gbps > 0.0 && (avgRamBw / l3Bw) < 0.45) {
        d.ram_bw_cap = true;
        if (!useAllPhysicalCores && p > 4) {
            d.max_physical_hints = std::min(d.max_physical_hints, std::max<std::size_t>(4, (p * 3) / 4));
        }
        tags.push_back("RAM-BW-CAP");
    }

    // 4. False sharing penalty (same 64B line vs padded): space out hot threads using stride-2
    //    across the sorted physical core list so contending writers don't thrash adjacent slices.
    if (lab.false_sharing_penalty >= 1.50) {
        d.false_sharing_stride = true;
        tags.push_back("FS-STRIDE");
    }

    // 5. Core-to-core ping-pong latency: when cross-core sync latency is high (> 120 ns),
    //    keep the hottest pair (#0/#1, e.g. Main + Render) strictly adjacent inside the best NUMA node.
    if (lab.core_pingpong_ns > 120.0) {
        d.pingpong_cluster = true;
        tags.push_back("PP-CLUSTER");
    }

    // 6. Integer execution units (INT vs INT-dep dependency chain):
    //    When dependent integer ops drop below 40% of independent INT throughput, serial/branch-heavy
    //    game logic (main loop, draw-call prep, AI/physics dispatch) is latency-bound.
    //    Pin #0 hottest thread on the #0 highest-IPC physical core, boost its reversible thread
    //    priority (THREAD_PRIORITY_ABOVE_NORMAL), and request High Performance power plan.
    if (eu.int_mops > 0.0 && eu.int_dep_mops > 0.0 && (eu.int_dep_mops / eu.int_mops) < 0.40) {
        d.int_dep_boost = true;
        tags.push_back("INT-DEP-BOOST");
    }

    // 7. SIMD execution units (FP vs SSE/AVX2/FMA): when SIMD/FMA throughput is >= 2x scalar FP,
    //    isolate top hot threads strictly on distinct physical cores (never share SMT sibling ports).
    const double bestSimd = std::max(eu.sse_mops, std::max(eu.avx2_mops, eu.fma_mops));
    if (eu.fp_scalar_mops > 0.0 && (bestSimd / eu.fp_scalar_mops) >= 2.0) {
        d.simd_phys_isolate = true;
        tags.push_back("SIMD-ISO");
    }

    // 8. Reversible 1 ms timer guard: honor user toggle unless classified HARMFUL in Windows experiments
    d.allow_timer_1ms = userRequestedTimer1ms;
    for (std::uint16_t i = 0; i < profile.num_win_experiments && i < kMaxWinExperiments; ++i) {
        const auto& e = profile.win_experiments[i];
        if (std::strcmp(e.name, "TIMER_1MS_RESOLUTION") == 0 &&
            e.classification == static_cast<std::uint8_t>(ExperimentClass::Harmful)) {
            d.allow_timer_1ms = false;
            tags.push_back("T1MS-BLOCKED");
            break;
        }
    }

    // Build final core index permutation over [0..p-1]
    d.core_indices.clear();
    d.core_indices.reserve(p);
    std::vector<bool> used(p, false);
    auto addIdx = [&](std::size_t idx) {
        if (idx < p && !used[idx]) {
            used[idx] = true;
            d.core_indices.push_back(idx);
        }
    };

    if (d.int_dep_boost) {
        // Always lock #0 highest-IPC physical core for the latency-bound Main Thread first
        addIdx(0);
    }
    if (d.pingpong_cluster && p >= 2) {
        // Keep hottest pair #0 and #1 tightly coupled first
        addIdx(0);
        addIdx(1);
    }
    if (d.false_sharing_stride && p >= 4) {
        // Space remaining threads across even indices first, then odd indices
        for (std::size_t i = 0; i < p; i += 2) addIdx(i);
        for (std::size_t i = 1; i < p; i += 2) addIdx(i);
    } else {
        for (std::size_t i = 0; i < p; ++i) addIdx(i);
    }

    // Build concise summary tag string for GUI status bar & X99FPSOPT_F1_log.txt
    if (tags.empty()) {
        d.summary = "BASE";
    } else {
        std::ostringstream oss;
        for (std::size_t i = 0; i < tags.size(); ++i) {
            if (i) oss << "+";
            oss << tags[i];
        }
        d.summary = oss.str();
    }
    return d;
}


// V7.5 REAL: Reconnects VALIDATED kernel results (validated_independent==1 && verdict==Promote)
// to runtime F1 decisions alongside hardware lab/EU metrics. Unvalidated kernels are NOT blindly trusted.
inline F1RuntimeDecision computeF1RuntimeDecisionFromV4(const v75::BinaryProfileV4& p4,
                                                        std::size_t activePhysicalCores,
                                                        bool useAllPhysicalCores,
                                                        bool userRequestedTimer1ms) {
    BinaryProfileV3 shim{};
    shim.hardware = p4.hardware;
    shim.lab = p4.lab;
    shim.exec_units = p4.exec_units;
    shim.num_win_experiments = p4.num_win_experiments;
    for (std::uint16_t i = 0; i < p4.num_win_experiments && i < kMaxWinExperiments; ++i) {
        shim.win_experiments[i] = p4.win_experiments[i];
    }

    const auto& mixed = p4.kernels[static_cast<std::size_t>(v75::KernelClass::MixedWorkload)];
    const std::size_t p = std::max<std::size_t>(1, activePhysicalCores);
    std::size_t baseWorkers = p;
    bool usedValidatedKernel = false;
    if (mixed.validated_independent != 0 &&
        mixed.verdict == static_cast<std::uint8_t>(v75::PromotionVerdict::Promote) &&
        mixed.winner_workers >= 1) {
        baseWorkers = std::min(p, static_cast<std::size_t>(mixed.winner_workers));
        usedValidatedKernel = true;
    } else {
        baseWorkers = std::max<std::size_t>(1, std::min(p, p / 2));
    }
    shim.profiles[static_cast<std::size_t>(ProfileId::GamingMixed)].winner_config.worker_count =
        static_cast<std::uint16_t>(baseWorkers);

    // Only assert SIMD isolation when NATIVE AVX2/FMA was actually measured (not scalar fallback!)
    if (shim.exec_units.avx2_native == 0) shim.exec_units.avx2_mops = 0.0;
    if (shim.exec_units.fma_native == 0) shim.exec_units.fma_mops = 0.0;

    F1RuntimeDecision d = computeF1RuntimeDecision(shim, ProfileId::GamingMixed, activePhysicalCores,
                                                   useAllPhysicalCores, userRequestedTimer1ms);
    if (usedValidatedKernel) {
        if (!d.summary.empty() && d.summary != "BASE") d.summary += "+";
        else d.summary.clear();
        d.summary += "K11-VAL";
    }
    // Check if SIMD kernel itself was independently promoted
    const auto& simd = p4.kernels[static_cast<std::size_t>(v75::KernelClass::SimdVector)];
    if (simd.validated_independent != 0 &&
        simd.verdict == static_cast<std::uint8_t>(v75::PromotionVerdict::Promote)) {
        d.simd_phys_isolate = true;
        if (d.summary.find("SIMD-VAL") == std::string::npos) {
            if (!d.summary.empty()) d.summary += "+";
            d.summary += "SIMD-VAL";
        }
    }
    return d;
}

} // namespace shadercpu

#endif
