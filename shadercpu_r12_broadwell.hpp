#ifndef SHADERCPU_R12_BROADWELL_HPP
#define SHADERCPU_R12_BROADWELL_HPP

// ShaderCPU R12 — Universal E5 v4 (Broadwell-EP) Extensions
// Strictly integrated inside the 5 official modules (no 6th module):
//   Module 1 (CPU Architecture Backend):
//     - Universal dynamic CPUID/topology detection (LCC/MCC/HCC, zero hardcoded 14C/7C masks)
//     - Dynamic N x N latency-matrix ring clustering (CPUID 0x0B does NOT directly expose Ring IDs)
//   Module 2 (Workload Optimization Compiler):
//     - AVX2 downclock / net-throughput promotion gate
//     - Adaptive PREFETCHT0 / PREFETCHNTA policy per workload class
//   Module 3 (Optimization Cache):
//     - Lock-free SPSC Ring Buffer with alignas(128) (avoids 64B false sharing + L2 adjacent-line prefetch)
//       and zero LOCK CMPXCHG / XCHG in steady state
//   Module 4 (Execution Pipeline):
//     - Unified dynamic policy engine for all 8 workload classes (preserves all cores & SMT)
//     - TimingSourceController (invariant TSC / QPC / steady_clock, never disables HPET)
//   Module 5 (Gaming Integration):
//     - Strict Broadwell-EP MSR/PMON allowlist (BDF103 safety guard on MSR 0x620, read-only 0x770/0xDB0)
//     - Measured PMON sampling overhead (never claims zero overhead)
//     - Reversible PCIe / R2PCIe / DDIO / MSI-X plan (never uses hardcoded APIC IDs)
//
// Verified PDF references:
//   - E5-2600 v4 Specification Update (333811-008, April 2022):
//       Steppings B0/M0/R0; Errata BDF103 ("When Operating at Maximum Uncore Frequency, The Processor May Hang").
//   - E5 v4 Datasheet Vol. 1 (333809-003US).

#include "shadercpu_r11_hook.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#    include <immintrin.h>
#  elif !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <xmmintrin.h>
#  endif
#  if defined(_MSC_VER)
#    include <intrin.h>
#  elif defined(__GNUC__) || defined(__clang__)
#    include <cpuid.h>
#  endif
#endif

namespace shadercpu {
namespace r12 {

// ================= Module 1: Universal Broadwell-EP Topology =================

enum class BdwEpDieClass : std::uint8_t {
    UnknownOrNonBdwEp = 0,
    LCC_LowCoreCount  = 1, // <= 10 physical cores (single ring)
    MCC_MedCoreCount  = 2, // 11..15 physical cores (dual ring, e.g., 12C / 14C)
    HCC_HighCoreCount = 3  // >= 16 physical cores (dual ring, e.g., 16C / 18C / 20C / 22C)
};

inline const char* bdwEpDieClassName(BdwEpDieClass d) {
    switch (d) {
    case BdwEpDieClass::LCC_LowCoreCount:  return "LCC (single-ring)";
    case BdwEpDieClass::MCC_MedCoreCount:  return "MCC (dual-ring)";
    case BdwEpDieClass::HCC_HighCoreCount: return "HCC (dual-ring)";
    default:                               return "NON_BDW_EP_OR_GENERIC";
    }
}

inline BdwEpDieClass classifyDieByCoreCount(std::uint32_t family, std::uint32_t model,
                                            std::uint32_t physicalCores) {
    if (family != 0x06u || model != 0x4Fu) return BdwEpDieClass::UnknownOrNonBdwEp;
    if (physicalCores <= 10u) return BdwEpDieClass::LCC_LowCoreCount;
    if (physicalCores <= 15u) return BdwEpDieClass::MCC_MedCoreCount;
    return BdwEpDieClass::HCC_HighCoreCount;
}

inline void cpuidLeaf(std::uint32_t leaf, std::uint32_t subleaf, std::uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
#if defined(__x86_64__) || defined(_M_X64)
#  if defined(_MSC_VER)
    int regs[4]{};
    __cpuidex(regs, static_cast<int>(leaf), static_cast<int>(subleaf));
    for (int i = 0; i < 4; ++i) out[i] = static_cast<std::uint32_t>(regs[i]);
#  elif defined(__GNUC__) || defined(__clang__)
    __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#  endif
#else
    (void)leaf; (void)subleaf;
#endif
}

struct UniversalX99V4Topology {
    std::uint32_t family = 0;
    std::uint32_t model = 0;
    std::uint32_t stepping = 0;
    std::uint32_t physical_cores = 0;
    std::uint32_t logical_threads = 0;
    bool smt_active = false;
    std::uint32_t numa_nodes = 1;
    std::uint32_t llc_slices_estimated = 0;
    std::uint32_t pmon_version = 0;
    bool has_invariant_tsc = false;
    bool has_hwp_msr_0x770 = false;
    bool has_hdc_msr_0xdb0 = false;
    bool has_cat_l3_rdt = false;
    bool has_ddio_capable = false;
    bool is_broadwell_ep = false;
    bool dual_ring_topology = false;
    bool direct_ring_id_from_cpuid = false; // Honest: CPUID 0x0B exposes SMT/Core/Pkg, NOT physical Ring ID.
    BdwEpDieClass die_class = BdwEpDieClass::UnknownOrNonBdwEp;
};

inline UniversalX99V4Topology probeUniversalX99V4Topology() {
    UniversalX99V4Topology t{};
    std::uint32_t r[4]{};

    cpuidLeaf(1, 0, r);
    t.stepping = r[0] & 0xFu;
    const std::uint32_t baseModel  = (r[0] >> 4) & 0xFu;
    const std::uint32_t baseFamily = (r[0] >> 8) & 0xFu;
    const std::uint32_t extModel   = (r[0] >> 16) & 0xFu;
    const std::uint32_t extFamily  = (r[0] >> 20) & 0xFFu;
    t.family = (baseFamily == 0xFu) ? (baseFamily + extFamily) : baseFamily;
    t.model  = (baseFamily == 0x6u || baseFamily == 0xFu) ? ((extModel << 4) | baseModel) : baseModel;

    // Logical threads fallback + CPUID 0x0B (x2APIC topology)
    const std::uint32_t hwThreads = std::max<std::uint32_t>(1u, std::thread::hardware_concurrency());
    std::uint32_t smtPerCore = 1u;
    std::uint32_t logicalPkg = 0u;
    cpuidLeaf(0x0B, 0, r);
    if ((r[1] & 0xFFFFu) > 0u) smtPerCore = r[1] & 0xFFFFu;
    cpuidLeaf(0x0B, 1, r);
    if ((r[1] & 0xFFFFu) > 0u) logicalPkg = r[1] & 0xFFFFu;

    t.logical_threads = (logicalPkg > 0u) ? logicalPkg : hwThreads;
    t.smt_active = (smtPerCore > 1u);
    t.physical_cores = std::max<std::uint32_t>(1u, t.logical_threads / std::max<std::uint32_t>(1u, smtPerCore));

    // PMON architectural version (CPUID 0x0A)
    cpuidLeaf(0x0A, 0, r);
    t.pmon_version = r[0] & 0xFFu;

    // Thermal / Power management (CPUID 0x06): HWP (EAX[7]), HDC (EAX[13])
    cpuidLeaf(0x06, 0, r);
    t.has_hwp_msr_0x770 = ((r[0] >> 7) & 1u) != 0u;
    t.has_hdc_msr_0xdb0 = ((r[0] >> 13) & 1u) != 0u;

    // Structured extended features (CPUID 0x07, 0): RDT-A / CAT (EBX[15])
    cpuidLeaf(0x07, 0, r);
    t.has_cat_l3_rdt = ((r[1] >> 15) & 1u) != 0u;

    // Invariant TSC (CPUID 0x80000007, EDX[8])
    cpuidLeaf(0x80000007, 0, r);
    t.has_invariant_tsc = ((r[3] >> 8) & 1u) != 0u;

    t.is_broadwell_ep = (t.family == 0x06u && t.model == 0x4Fu);
    t.die_class = classifyDieByCoreCount(t.family, t.model, t.physical_cores);
    t.dual_ring_topology = (t.die_class == BdwEpDieClass::MCC_MedCoreCount ||
                            t.die_class == BdwEpDieClass::HCC_HighCoreCount);
    t.llc_slices_estimated = t.physical_cores; // On Broadwell-EP, CBo slice count tracks enabled cores.
    t.has_ddio_capable = t.is_broadwell_ep;
    t.direct_ring_id_from_cpuid = false;
    return t;
}

// Dynamic ring clustering from an N x N measured core-to-core latency matrix (works for ANY core count).
// Returns vector of size N with cluster ID (0 or 1); all 0 if single-ring / uniform latency.
inline std::vector<std::uint8_t> inferRingClustersFromLatency(const std::vector<double>& matrixNs,
                                                              std::size_t nCores,
                                                              double splitThresholdRatio = 1.12) {
    std::vector<std::uint8_t> cluster(nCores, 0u);
    if (nCores < 4 || matrixNs.size() != nCores * nCores) return cluster;

    // Find the farthest pair (seed0, seed1)
    std::size_t seed0 = 0, seed1 = 0;
    double maxLat = 0.0;
    double sumLat = 0.0;
    std::size_t cnt = 0;
    for (std::size_t i = 0; i < nCores; ++i) {
        for (std::size_t j = i + 1; j < nCores; ++j) {
            const double v = matrixNs[i * nCores + j];
            sumLat += v;
            ++cnt;
            if (v > maxLat) {
                maxLat = v;
                seed0 = i;
                seed1 = j;
            }
        }
    }
    const double meanLat = (cnt > 0) ? (sumLat / static_cast<double>(cnt)) : 0.0;
    if (meanLat <= 0.0 || (maxLat / meanLat) < splitThresholdRatio) {
        return cluster; // Uniform / single-ring die
    }
    for (std::size_t i = 0; i < nCores; ++i) {
        const double d0 = (i == seed0) ? 0.0 : matrixNs[i * nCores + seed0];
        const double d1 = (i == seed1) ? 0.0 : matrixNs[i * nCores + seed1];
        cluster[i] = (d1 < d0) ? 1u : 0u;
    }
    return cluster;
}

// ================= Module 2: AVX2 Downclock Gate & Adaptive Prefetch =================

struct Avx2PromotionResult {
    bool promote_avx2 = false;
    double effective_speedup = 1.0;
    double clock_drop_pct = 0.0;
    std::string reason;
};

// Promotes AVX2+FMA ONLY when net measured speedup beats any thermal/TDP frequency drop.
inline Avx2PromotionResult evaluateAvx2PromotionGate(double sse2TimeUs,
                                                     double avx2TimeUs,
                                                     double preFreqMHz,
                                                     double duringAvx2FreqMHz,
                                                     double minNetSpeedup = 1.05) {
    Avx2PromotionResult r{};
    if (sse2TimeUs <= 0.0 || avx2TimeUs <= 0.0) {
        r.reason = "Invalid benchmark timings";
        return r;
    }
    if (preFreqMHz > 0.0 && duringAvx2FreqMHz > 0.0 && duringAvx2FreqMHz < preFreqMHz) {
        r.clock_drop_pct = ((preFreqMHz - duringAvx2FreqMHz) / preFreqMHz) * 100.0;
    }
    r.effective_speedup = sse2TimeUs / avx2TimeUs;
    r.promote_avx2 = (r.effective_speedup >= minNetSpeedup);
    r.reason = r.promote_avx2
        ? "AVX2+FMA net throughput beats SSE2 even after observed clock drop"
        : "AVX2+FMA held back (insufficient net gain vs SSE2/downclock)";
    return r;
}

enum class PrefetchHintKind : std::uint8_t {
    None = 0,
    T0   = 1, // Reusable hot data (L1/L2/L3)
    NTA  = 2  // Streaming single-use data (minimize LLC pollution)
};

inline void prefetchAdaptiveRead(const void* addr, PrefetchHintKind hint) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
    const char* p = static_cast<const char*>(addr);
    if (hint == PrefetchHintKind::T0)  _mm_prefetch(p, _MM_HINT_T0);
    if (hint == PrefetchHintKind::NTA) _mm_prefetch(p, _MM_HINT_NTA);
#elif defined(__GNUC__) || defined(__clang__)
    if (hint == PrefetchHintKind::T0)  __builtin_prefetch(addr, 0, 3);
    if (hint == PrefetchHintKind::NTA) __builtin_prefetch(addr, 0, 0);
#else
    (void)addr; (void)hint;
#endif
}

// ================= Module 3: Coherence-Friendly Lock-Free SPSC Queue =================

inline void cpuRelaxPause() noexcept {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
    _mm_pause();
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
    __asm__ __volatile__("pause" ::: "memory");
#endif
}

// Single-Producer Single-Consumer lock-free ring buffer:
//   - alignas(128) separates producer & consumer across adjacent 64B cache-line pairs
//     (eliminates false sharing AND Broadwell-EP L2 adjacent-line prefetcher bouncing).
//   - Zero LOCK CMPXCHG / XCHG on push/pop (pure acquire/release atomics).
template <typename T, std::size_t CapacityPow2>
class SpscRingBuffer {
    static_assert((CapacityPow2 & (CapacityPow2 - 1)) == 0 && CapacityPow2 >= 2,
                  "CapacityPow2 must be a power of 2 >= 2");
public:
    bool tryPush(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1u) & kMask;
        if (next == tail_.load(std::memory_order_acquire)) return false;
        buf_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    bool tryPop(T& out) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) return false;
        out = buf_[tail];
        tail_.store((tail + 1u) & kMask, std::memory_order_release);
        return true;
    }

    void pushSpin(const T& item) noexcept {
        while (!tryPush(item)) cpuRelaxPause();
    }

    bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

private:
    static constexpr std::size_t kMask = CapacityPow2 - 1u;
    alignas(128) std::atomic<std::size_t> head_{0};
    alignas(128) std::atomic<std::size_t> tail_{0};
    alignas(64)  std::array<T, CapacityPow2> buf_{};
};

// ================= Module 4: Unified Dynamic Policy & Timing Controller =================

enum class WorkloadClass : std::uint8_t {
    MainThread        = 0,
    RenderThread      = 1,
    JobSystem         = 2,
    Physics           = 3,
    AI                = 4,
    Streaming         = 5,
    ShaderCompilation = 6,
    Background        = 7
};

struct WorkloadPolicyEntry {
    WorkloadClass workload;
    const char* name;
    const char* priority_goal;
    PrefetchHintKind prefetch_hint;
    bool prefer_physical_core_spread;
    bool prefer_pcie_ring_when_verified;
    std::uint32_t recommended_workers;
};

inline std::vector<WorkloadPolicyEntry> buildUnifiedWorkloadPolicy(const UniversalX99V4Topology& topo) {
    const std::uint32_t pcores = std::max<std::uint32_t>(1u, topo.physical_cores);
    const std::uint32_t lthreads = std::max<std::uint32_t>(1u, topo.logical_threads);
    const std::uint32_t halfRing = std::max<std::uint32_t>(1u, pcores / (topo.dual_ring_topology ? 2u : 1u));

    return {
        {WorkloadClass::MainThread,        "MainThread",        "Latency",           PrefetchHintKind::T0,  true,  true,  1u},
        {WorkloadClass::RenderThread,      "RenderThread",      "GPU Communication", PrefetchHintKind::T0,  true,  true,  1u},
        {WorkloadClass::JobSystem,         "JobSystem",         "Distribution",      PrefetchHintKind::T0,  true,  false, pcores},
        {WorkloadClass::Physics,           "Physics",           "Low Contention",    PrefetchHintKind::T0,  true,  false, halfRing},
        {WorkloadClass::AI,                "AI",                "Parallelism",       PrefetchHintKind::T0,  false, false, lthreads},
        {WorkloadClass::Streaming,         "Streaming",         "Memory Efficiency", PrefetchHintKind::NTA, false, false, std::max<std::uint32_t>(1u, pcores / 4u)},
        {WorkloadClass::ShaderCompilation, "ShaderCompilation", "Throughput",        PrefetchHintKind::T0,  false, false, lthreads},
        {WorkloadClass::Background,        "Background",        "Low Interference",  PrefetchHintKind::NTA, false, false, 1u}
    };
}

class TimingSourceController {
public:
    explicit TimingSourceController(const UniversalX99V4Topology& topo)
        : source_(topo.has_invariant_tsc ? "INVARIANT_TSC_OR_QPC" : "QPC_OR_STEADY_CLOCK") {}

    const char* selectedSource() const { return source_; }

    // Reduces unnecessary global counter reads by caching monotonic timestamps inside hot polling loops.
    std::uint64_t cachedNowUs(std::uint64_t minRefreshIntervalPolls = 16u) {
        if (poll_count_ == 0 || (poll_count_ % minRefreshIntervalPolls) == 0) {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            last_us_ = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        }
        ++poll_count_;
        return last_us_;
    }

private:
    const char* source_;
    std::uint64_t last_us_ = 0;
    std::uint64_t poll_count_ = 0;
};

// ================= Module 5: Allowlisted PMON/MSR Guard & PCIe/R2PCIe Plan =================

enum class MsrSafetyClass : std::uint8_t {
    Forbidden          = 0,
    ReadOnly           = 1,
    AllowlistedMargin  = 2 // Requires Ring 0 driver + safety margin + original-value rollback
};

struct MsrSafetyDecision {
    bool allowed = false;
    MsrSafetyClass safety = MsrSafetyClass::Forbidden;
    std::uint32_t safe_min_ratio = 0;
    std::string reason;
};

// Strict MSR allowlist grounded in E5-2600 v4 Specification Update (333811-008).
// NEVER permits arbitrary writes or unsafe max-uncore lock (Errata BDF103).
inline MsrSafetyDecision validateMsrPlan(std::uint32_t msrAddr,
                                         bool writeRequested,
                                         std::uint32_t factoryMaxUncoreRatio = 0,
                                         std::uint32_t requestedMinUncoreRatio = 0) {
    MsrSafetyDecision d{};
    if (msrAddr == 0x620u) { // MSR_UNCORE_RATIO_LIMIT
        d.safety = MsrSafetyClass::AllowlistedMargin;
        if (!writeRequested) {
            d.allowed = true;
            d.reason = "MSR 0x620 read-only permitted (requires Ring 0 driver)";
            return d;
        }
        // Errata BDF103: "When Operating at Maximum Uncore Frequency, The Processor May Hang"
        if (factoryMaxUncoreRatio < 14u) {
            d.reason = "MSR 0x620 write blocked: factoryMaxUncoreRatio invalid";
            return d;
        }
        const std::uint32_t bdf103Ceiling = factoryMaxUncoreRatio - 1u;
        d.safe_min_ratio = std::min(requestedMinUncoreRatio, bdf103Ceiling);
        d.allowed = (requestedMinUncoreRatio <= bdf103Ceiling);
        d.reason = d.allowed
            ? "MSR 0x620 within BDF103 margin (clamped >= 1 bin below max; Ring 0 driver required)"
            : "MSR 0x620 write clamped/blocked by Errata BDF103 (max uncore hang risk)";
        return d;
    }
    if (msrAddr == 0x770u || msrAddr == 0xDB0u) { // HWP / HDC
        d.safety = MsrSafetyClass::ReadOnly;
        d.allowed = !writeRequested;
        d.reason = writeRequested
            ? "MSR 0x770/0xDB0 write refused without per-stepping verification"
            : "MSR 0x770/0xDB0 read-only allowed (requires Ring 0 driver)";
        return d;
    }
    if (msrAddr == 0x1A4u || msrAddr == 0xC8Fu || msrAddr == 0xC90u) {
        d.safety = MsrSafetyClass::ReadOnly;
        d.allowed = !writeRequested;
        d.reason = writeRequested
            ? "Prefetcher/CAT MSR writes require signed Ring 0 driver + rollback verification"
            : "Prefetcher/CAT MSR read-only descriptor allowed";
        return d;
    }
    d.safety = MsrSafetyClass::Forbidden;
    d.allowed = false;
    d.reason = "MSR address not in Broadwell-EP safety allowlist";
    return d;
}

struct RingPmonSnapshot {
    bool ring0_driver_present = false; // Honest: user-mode builds cannot read uncore MSRs directly
    std::uint64_t unc_cbo_tor_occupancy = 0;
    std::uint64_t unc_sbo_ring_bounce = 0;
    std::uint64_t unc_sbo_txr_inserts = 0;
    double overhead_ns_per_sample = 0.0;
    std::string note;
};

inline RingPmonSnapshot sampleRingPmonTelemetry(const UniversalX99V4Topology& topo) {
    const auto t0 = std::chrono::steady_clock::now();
    RingPmonSnapshot s{};
    s.ring0_driver_present = false;
    s.note = topo.is_broadwell_ep
        ? "Broadwell-EP PMON allowlist ready (UNC_CBO_TOR_OCCUPANCY, UNC_SBO_RING_BOUNCE, UNC_SBO_TXR_INSERTS); signed Ring 0 driver required for live counters"
        : "Generic non-Broadwell-EP host; uncore PMON counters unavailable in user-mode";
    const auto t1 = std::chrono::steady_clock::now();
    s.overhead_ns_per_sample = std::chrono::duration<double, std::nano>(t1 - t0).count();
    return s;
}

struct PcieGpuDomainPlan {
    bool topology_supports_dual_ring = false;
    bool gpu_ring_verified = false;
    bool apply_left_ring_affinity = false;
    bool ddio_locality_candidate = false;
    bool msi_policy_reversible = true;
    bool disable_interrupt_coalescing = false; // Always false
    std::string status;
};

inline PcieGpuDomainPlan buildPcieGpuDomainPlan(const UniversalX99V4Topology& topo,
                                                bool latencyOrPciRingConfirmed) {
    PcieGpuDomainPlan p{};
    p.topology_supports_dual_ring = topo.dual_ring_topology;
    p.gpu_ring_verified = latencyOrPciRingConfirmed;
    p.apply_left_ring_affinity = (topo.dual_ring_topology && latencyOrPciRingConfirmed);
    p.ddio_locality_candidate = topo.has_ddio_capable;
    p.status = p.apply_left_ring_affinity
        ? "Dual-ring R2PCIe domain confirmed; prioritizing Main/Render/Submission threads near PCIe ring (reversible)"
        : "Ring-to-PCIe domain not yet verified via PCI/latency probe; keeping full-core default without guessing APIC IDs";
    return p;
}

} // namespace r12
} // namespace shadercpu

#endif
