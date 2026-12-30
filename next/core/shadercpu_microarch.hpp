#ifndef SHADERCPU_MICROARCH_HPP
#define SHADERCPU_MICROARCH_HPP

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <random>
#include <sstream>
#include <iomanip>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace shadercpu {

struct CacheLatencyReport {
    double l1_ns = 0.0;      // 16 KB working set (fits Broadwell 32 KB L1d)
    double l2_ns = 0.0;      // 128 KB working set (fits Broadwell 256 KB L2)
    double l3_ns = 0.0;      // 1024 KB working set (fits 2.5 MB L3 slice)
    double dram_ns = 0.0;    // 32 MB working set (exceeds single slice / hits DRAM)
    double tlb_ratio = 1.0;  // 4 KB page-stride vs 64 B sequential stride ratio
};

struct CoreBoostSample {
    int core_index = 0;
    double score_mops = 0.0;
};

/* Pointer-chasing benchmark using a Sattolo single-cycle permutation on 64 B
   cache-line nodes. Defeats Broadwell-EP hardware stream prefetchers so the
   measured time reflects real load-to-use latency across L1d/L2/L3/DRAM. */
inline double measurePointerChaseNs(std::size_t bytes, std::size_t steps) {
    struct alignas(64) Node {
        std::uint32_t next;
        std::uint32_t pad[15];
    };
    const std::size_t count = std::max<std::size_t>(16, bytes / sizeof(Node));
    std::vector<Node> ring(count);
    std::vector<std::uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);

    // Deterministic Sattolo cycle shuffle
    std::mt19937 rng(0xB40AD1E7u ^ static_cast<std::uint32_t>(count));
    for (std::size_t i = count - 1; i > 0; --i) {
        const std::size_t j = rng() % i;
        std::swap(order[i], order[j]);
    }
    for (std::size_t i = 0; i < count; ++i) {
        ring[order[i]].next = order[(i + 1) % count];
    }

    // Warmup
    std::uint32_t idx = 0;
    const std::size_t warm = std::min<std::size_t>(count * 2, 16384);
    for (std::size_t i = 0; i < warm; ++i) idx = ring[idx].next;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < steps; ++i) {
        idx = ring[idx].next;
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile std::uint32_t sink = idx;
    (void)sink;

    const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
    return ns / static_cast<double>(std::max<std::size_t>(1, steps));
}

/* Measures DTLB/STLB sensitivity (Broadwell Table 1-7: 64-entry L1 DTLB, 1536-entry STLB). */
inline double measureTlbStrideRatio(std::size_t bufferBytes) {
    const std::size_t count = std::max<std::size_t>(1024, bufferBytes / sizeof(std::uint64_t));
    std::vector<std::uint64_t> buf(count, 1ULL);

    constexpr std::size_t kIters = 131072;
    const std::size_t mask = count - 1;
    // Ensure power-of-two mask fallback using modulo when not power of two
    auto seqRun = [&](std::size_t stride) -> double {
        std::uint64_t acc = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < kIters; ++i) {
            const std::size_t pos = ((i * stride) % count);
            acc += buf[pos];
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile std::uint64_t sink = acc;
        (void)sink;
        (void)mask;
        return std::chrono::duration<double, std::nano>(t1 - t0).count();
    };

    const double seqNs = std::max(1.0, seqRun(8));      // 64 B (same page)
    const double pageNs = std::max(1.0, seqRun(512));   // 4096 B (new page each step)
    return pageNs / seqNs;
}

inline CacheLatencyReport measureCacheHierarchy(bool quick) {
    CacheLatencyReport r{};
    const std::size_t steps = quick ? 200000u : 800000u;
    r.l1_ns = measurePointerChaseNs(16u * 1024u, steps);
    r.l2_ns = measurePointerChaseNs(128u * 1024u, steps);
    r.l3_ns = measurePointerChaseNs(1024u * 1024u, steps / 2);
    r.dram_ns = measurePointerChaseNs(quick ? (16u * 1024u * 1024u) : (32u * 1024u * 1024u), steps / 4);
    r.tlb_ratio = measureTlbStrideRatio(8u * 1024u * 1024u);
    return r;
}

/* Single-thread FP+ALU micro-kernel inspired by Broadwell-EP 3-cycle FP multiply
   latency (Optimization Manual V2). Used to rank physical cores by sustained
   effective clock / boost under a short load — disposable thread only. */
inline double runSingleCoreBoostKernel(int iters) {
    double a = 1.000123, b = 1.000456, c = 0.999789, d = 1.000321;
    std::uint64_t x = 0x9E3779B97F4A7C15ULL;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) {
        a = a * 1.000001 + c;
        b = b * 0.999999 + d;
        c = c * 1.000002 - a * 0.000001;
        d = d * 0.999998 + b * 0.000001;
        x ^= (x << 13);
        x ^= (x >> 7);
        x ^= (x << 17);
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile double dsink = a + b + c + d;
    volatile std::uint64_t xsink = x;
    (void)dsink; (void)xsink;
    const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
    return (static_cast<double>(iters) * 10.0) / us; // Mops/s proxy
}

/* Ranks physical cores from fastest sustained single-thread boost to slowest.
   Writes up to 32 entries into preferredOut (unused filled with -1). */
inline std::vector<CoreBoostSample> rankPhysicalCores(int coreCount,
                                                      std::int32_t preferredOut[32],
                                                      bool quick) {
    for (int i = 0; i < 32; ++i) preferredOut[i] = -1;
    const int n = std::max(1, std::min(32, coreCount));
    std::vector<CoreBoostSample> samples;
    samples.reserve(static_cast<std::size_t>(n));

#if defined(_WIN32)
    // Enumerate primary LP of each active physical core (Group 0)
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<int> primaryLp;
    if (bytes > 0) {
        std::vector<BYTE> data(bytes);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data.data()),
                &bytes)) {
            BYTE* p = data.data();
            BYTE* end = p + bytes;
            while (p < end) {
                auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p);
                if (!e->Size || p + e->Size > end) break;
                if (e->Relationship == RelationProcessorCore && e->Processor.GroupCount >= 1 &&
                    e->Processor.GroupMask[0].Group == 0) {
                    const uint64_t mask = static_cast<uint64_t>(e->Processor.GroupMask[0].Mask);
                    for (int b = 0; b < 64; ++b) {
                        if (mask & (1ULL << b)) { primaryLp.push_back(b); break; }
                    }
                }
                p += e->Size;
            }
        }
    }
    const int iters = quick ? 250000 : 750000;
    const int count = std::min(n, static_cast<int>(primaryLp.size()));
    for (int c = 0; c < count; ++c) {
        double best = 0.0;
        std::thread th([&]() {
            SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR(1) << primaryLp[c]));
            Sleep(0);
            runSingleCoreBoostKernel(iters / 4); // warmup
            const double s1 = runSingleCoreBoostKernel(iters);
            const double s2 = quick ? s1 : runSingleCoreBoostKernel(iters);
            best = std::max(s1, s2);
        });
        th.join();
        samples.push_back({c, best});
    }
#else
    const int iters = quick ? 150000 : 400000;
    for (int c = 0; c < n; ++c) {
        samples.push_back({c, runSingleCoreBoostKernel(iters)});
    }
#endif

    std::sort(samples.begin(), samples.end(), [](const CoreBoostSample& a, const CoreBoostSample& b) {
        if (std::fabs(a.score_mops - b.score_mops) > 1e-6) return a.score_mops > b.score_mops;
        return a.core_index < b.core_index;
    });
    for (std::size_t i = 0; i < samples.size() && i < 32; ++i) {
        preferredOut[i] = static_cast<std::int32_t>(samples[i].core_index);
    }
    return samples;
}

inline std::string formatMicroarchSection(const CacheLatencyReport& lat,
                                          const std::vector<CoreBoostSample>& ranking) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    oss << "\n=== Broadwell-EP Microarchitecture & Cache Probe ===\n";
    oss << "Pointer-Chase L1d (16 KB)   : " << lat.l1_ns << " ns\n";
    oss << "Pointer-Chase L2  (128 KB)  : " << lat.l2_ns << " ns\n";
    oss << "Pointer-Chase L3  (1 MB)    : " << lat.l3_ns << " ns\n";
    oss << "Pointer-Chase DRAM (16-32M) : " << lat.dram_ns << " ns\n";
    oss << "TLB 4KB-stride / 64B ratio  : " << lat.tlb_ratio << "x\n";
    if (!ranking.empty()) {
        oss << "Physical Core Boost Ranking : ";
        for (std::size_t i = 0; i < ranking.size(); ++i) {
            if (i > 0) oss << " > ";
            oss << "C" << ranking[i].core_index << "(" << static_cast<int>(ranking[i].score_mops) << ")";
        }
        oss << "\n";
    }
    return oss.str();
}

} // namespace shadercpu

#endif
