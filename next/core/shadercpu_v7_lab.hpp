#ifndef SHADERCPU_V7_LAB_HPP
#define SHADERCPU_V7_LAB_HPP

#include "shadercpu_microarch.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#    include <immintrin.h>
#  elif !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <xmmintrin.h>
#  endif
#endif

namespace shadercpu {

#pragma pack(push, 1)
struct CacheAndMemoryLabReport {
    // Pointer-chase latencies (ns)
    double l1_ns = 0.0;
    double l2_ns = 0.0;
    double l3_ns = 0.0;
    double dram_read_ns = 0.0;
    double dram_write_ns = 0.0;
    double tlb_ratio = 1.0;

    // Measured bandwidths (GB/s)
    double l1_bw_gbps = 0.0;
    double l2_bw_gbps = 0.0;
    double l3_bw_gbps = 0.0;
    double dram_read_bw_gbps = 0.0;
    double dram_write_bw_gbps = 0.0;
    double dram_seq_bw_gbps = 0.0;
    double dram_rand_bw_gbps = 0.0;

    // Multi-core contention & communication
    double l3_contention_ratio = 1.0;      // >1.0 means slowdown under multi-core L3 pressure
    double core_pingpong_ns = 0.0;         // atomic acquire/release round-trip half-latency
    double false_sharing_ns = 0.0;         // 2 threads hitting same 64B cache line
    double padded_sharing_ns = 0.0;        // 2 threads hitting separate 64B cache lines
    double false_sharing_penalty = 1.0;    // false_sharing_ns / padded_sharing_ns
    double barrier_sync_us = 0.0;          // multi-thread synchronization cost

    // SMT & physical core variance
    double smt_gain_ratio = 1.0;           // throughput(phys+SMT) / throughput(phys)
    double smt_latency_penalty_pct = 0.0;  // % p99 latency increase with SMT contention
    double core_spread_pct = 0.0;          // (max - min) / max across physical cores
};

struct ExecutionUnitReport {
    double int_mops = 0.0;
    double int_dep_mops = 0.0;
    double fp_scalar_mops = 0.0;
    double sse_mops = 0.0;
    double avx2_mops = 0.0;
    double fma_mops = 0.0;
    std::uint8_t sse_native = 0;
    std::uint8_t avx2_native = 0;
    std::uint8_t fma_native = 0;
    std::uint8_t reserved = 0;
};
#pragma pack(pop)

inline double measureReadBandwidthGbps(std::size_t bytes, int passes) {
    const std::size_t count = std::max<std::size_t>(64, bytes / sizeof(std::uint64_t));
    std::vector<std::uint64_t> buf(count, 0x0102030405060708ULL);
    const auto t0 = std::chrono::steady_clock::now();
    std::uint64_t sum = 0;
    for (int p = 0; p < passes; ++p) {
        std::uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        std::size_t i = 0;
        for (; i + 4 <= count; i += 4) {
            s0 += buf[i];
            s1 += buf[i + 1];
            s2 += buf[i + 2];
            s3 += buf[i + 3];
        }
        for (; i < count; ++i) s0 += buf[i];
        sum ^= (s0 + s1 + s2 + s3);
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile std::uint64_t sink = sum; (void)sink;
    const double sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
    return (static_cast<double>(count) * sizeof(std::uint64_t) * passes) / (sec * 1e9);
}

inline double measureWriteBandwidthGbps(std::size_t bytes, int passes) {
    const std::size_t count = std::max<std::size_t>(64, bytes / sizeof(std::uint64_t));
    std::vector<std::uint64_t> buf(count, 0);
    const auto t0 = std::chrono::steady_clock::now();
    for (int p = 0; p < passes; ++p) {
        const std::uint64_t v = static_cast<std::uint64_t>(p) + 1ULL;
        std::size_t i = 0;
        for (; i + 4 <= count; i += 4) {
            buf[i] = v;
            buf[i + 1] = v + 1;
            buf[i + 2] = v + 2;
            buf[i + 3] = v + 3;
        }
        if (i < count) { for (std::size_t j = i; j < count; ++j) buf[j] = v; }
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile std::uint64_t sink = buf[count - 1]; (void)sink;
    const double sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
    return (static_cast<double>(count) * sizeof(std::uint64_t) * passes) / (sec * 1e9);
}

inline double measureWriteLatencyNs(std::size_t bytes, int iters) {
    const std::size_t count = std::max<std::size_t>(64, bytes / sizeof(std::uint64_t));
    std::vector<std::uint64_t> buf(count, 0);
    const auto t0 = std::chrono::steady_clock::now();
    std::size_t idx = 0;
    for (int i = 0; i < iters; ++i) {
        idx = (idx * 1103515245ULL + 12345ULL) % count;
        buf[idx] = static_cast<std::uint64_t>(i);
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile std::uint64_t sink = buf[idx]; (void)sink;
    const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
    return ns / std::max(1, iters);
}

inline double measureRandomReadBwGbps(std::size_t bytes, int iters) {
    const std::size_t count = std::max<std::size_t>(64, bytes / sizeof(std::uint64_t));
    std::vector<std::uint64_t> buf(count, 1ULL);
    std::size_t idx = 1;
    std::uint64_t acc = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) {
        idx = (idx + 9973ULL) % count;
        acc += buf[idx];
    }
    const auto t1 = std::chrono::steady_clock::now();
    volatile std::uint64_t sink = acc; (void)sink;
    const double sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
    return (static_cast<double>(iters) * 64.0) / (sec * 1e9);
}

inline double measureL3ContentionRatio(int threads, bool quick) {
    if (threads <= 1) return 1.0;
    const std::size_t bytes = 4u * 1024u * 1024u; // 4 MB fits LLC
    const int passes = quick ? 2 : 6;
    const double bw1 = measureReadBandwidthGbps(bytes, passes);

    alignas(64) std::atomic<int> ready{0};
    alignas(64) std::atomic<bool> go{false};
    std::vector<double> perThread(static_cast<std::size_t>(threads), 0.0);
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&, t]() {
            const std::size_t count = bytes / sizeof(std::uint64_t);
            std::vector<std::uint64_t> buf(count, static_cast<std::uint64_t>(t + 1));
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
            const auto t0 = std::chrono::steady_clock::now();
            std::uint64_t sum = 0;
            for (int p = 0; p < passes; ++p) {
                for (std::size_t i = 0; i < count; i += 8) sum += buf[i];
            }
            const auto t1 = std::chrono::steady_clock::now();
            volatile std::uint64_t sink = sum; (void)sink;
            const double sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
            perThread[static_cast<std::size_t>(t)] =
                (static_cast<double>(count) * sizeof(std::uint64_t) * passes) / (sec * 1e9);
        });
    }
    while (ready.load(std::memory_order_acquire) < threads) std::this_thread::yield();
    go.store(true, std::memory_order_release);
    for (auto& th : pool) th.join();
    double sumBw = 0.0;
    for (double b : perThread) sumBw += b;
    const double avgThread = sumBw / threads;
    return (avgThread > 0.0) ? (bw1 / avgThread) : 1.0;
}

inline double measureCorePingPongNs(bool quick) {
    const int iters = quick ? 20000 : 80000;
    std::atomic<int> flag{0};
    std::thread t2([&]() {
        for (int i = 0; i < iters; ++i) {
            while (flag.load(std::memory_order_acquire) != 1) {}
            flag.store(0, std::memory_order_release);
        }
    });
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) {
        flag.store(1, std::memory_order_release);
        while (flag.load(std::memory_order_acquire) != 0) {}
    }
    const auto t1 = std::chrono::steady_clock::now();
    t2.join();
    const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
    return ns / (static_cast<double>(iters) * 2.0);
}

inline void measureFalseSharing(double& outFalseNs, double& outPaddedNs, double& outPenalty, bool quick) {
    const int iters = quick ? 200000 : 800000;
    struct alignas(64) SharedSameLine {
        std::atomic<std::uint64_t> a{0};
        std::atomic<std::uint64_t> b{0};
    } same;
    struct PaddedSeparateLines {
        alignas(64) std::atomic<std::uint64_t> a{0};
        alignas(64) std::atomic<std::uint64_t> b{0};
    } pad;

    auto runPair = [&](std::atomic<std::uint64_t>& x, std::atomic<std::uint64_t>& y) -> double {
        std::atomic<bool> go{false};
        std::thread t1([&]() {
            while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
            for (int i = 0; i < iters; ++i) x.fetch_add(1, std::memory_order_relaxed);
        });
        std::thread t2([&]() {
            while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
            for (int i = 0; i < iters; ++i) y.fetch_add(1, std::memory_order_relaxed);
        });
        const auto t0 = std::chrono::steady_clock::now();
        go.store(true, std::memory_order_release);
        t1.join();
        t2.join();
        const auto t1_end = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::nano>(t1_end - t0).count() / iters;
    };

    outFalseNs = runPair(same.a, same.b);
    outPaddedNs = runPair(pad.a, pad.b);
    outPenalty = (outPaddedNs > 0.0) ? (outFalseNs / outPaddedNs) : 1.0;
}

inline double measureBarrierSyncUs(int threads, bool quick) {
    if (threads <= 1) return 0.0;
    const int rounds = quick ? 200 : 1000;
    alignas(64) std::atomic<int> phase{0};
    alignas(64) std::atomic<int> arrived{0};
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    const auto t0 = std::chrono::steady_clock::now();
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&]() {
            int localPhase = 0;
            for (int r = 0; r < rounds; ++r) {
                if (arrived.fetch_add(1, std::memory_order_acq_rel) + 1 == threads) {
                    arrived.store(0, std::memory_order_relaxed);
                    phase.store(localPhase + 1, std::memory_order_release);
                } else {
                    while (phase.load(std::memory_order_acquire) == localPhase) std::this_thread::yield();
                }
                ++localPhase;
            }
        });
    }
    for (auto& th : pool) th.join();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(t1 - t0).count() / std::max(1, rounds);
}

inline ExecutionUnitReport measureExecutionUnitsFull(bool quick) {
    ExecutionUnitReport r{};
    const int iters = quick ? 200000 : 800000;

    // 1. INT throughput
    {
        std::uint64_t a = 0x123456789ABCDEF1ULL, b = 0xFEDCBA9876543210ULL;
        std::uint64_t c = 0x0F1E2D3C4B5A6978ULL, d = 0x8796A5B4C3D2E1F0ULL;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            a = a * 6364136223846793005ULL + 1442695040888963407ULL;
            b = b * 2862933555777941757ULL + 3037000493ULL;
            c ^= (a >> 17) ^ (c << 13);
            d += (b ^ c);
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile std::uint64_t sink = a ^ b ^ c ^ d; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.int_mops = (static_cast<double>(iters) * 8.0) / us;
    }

    // 2. INT serial dependency chain
    {
        std::uint64_t x = 0x9E3779B97F4A7C15ULL;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            x = (x ^ (x >> 13)) * 1274126177ULL + 1ULL;
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile std::uint64_t sink = x; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.int_dep_mops = (static_cast<double>(iters) * 3.0) / us;
    }

    // 3. FP scalar multiply-add (Broadwell 3-cycle FP mul)
    {
        double a = 1.0001, b = 0.9999, c = 1.0002, d = 0.9998;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            a = a * 1.000001 + c;
            b = b * 0.999999 + d;
            c = c * 1.000002 - a * 0.000001;
            d = d * 0.999998 + b * 0.000001;
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile double sink = a + b + c + d; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.fp_scalar_mops = (static_cast<double>(iters) * 8.0) / us;
    }

    // 4. SSE (128-bit packed float)
    {
        const int passes = quick ? 200000 : 800000;
#if (defined(__SSE2__) || (defined(_M_X64) && !defined(__clang__))) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
        r.sse_native = 1;
        __m128 a = _mm_set1_ps(1.0001f);
        __m128 b = _mm_set1_ps(0.9999f);
        __m128 c = _mm_set1_ps(0.5f);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < passes; ++i) {
            c = _mm_add_ps(_mm_mul_ps(a, c), b);
            a = _mm_add_ps(a, _mm_set1_ps(1e-7f));
        }
        const auto t1 = std::chrono::steady_clock::now();
        alignas(16) float out[4]{}; _mm_store_ps(out, c);
        volatile float sink = out[0] + out[1]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.sse_mops = (static_cast<double>(passes) * 8.0) / us;
#else
        float a[4] = {1.0f, 1.1f, 1.2f, 1.3f}, b[4] = {0.9f, 0.8f, 0.7f, 0.6f}, c[4] = {0.5f, 0.5f, 0.5f, 0.5f};
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < passes; ++i) {
            for (int k = 0; k < 4; ++k) c[k] = a[k] * c[k] + b[k];
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile float sink = c[0]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.sse_mops = (static_cast<double>(passes) * 8.0) / us;
#endif
    }

    // 5. AVX2 (256-bit packed float)
    {
        const int passes = quick ? 200000 : 800000;
#if defined(__AVX2__) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
        r.avx2_native = 1;
        __m256 a = _mm256_set1_ps(1.0001f);
        __m256 b = _mm256_set1_ps(0.9999f);
        __m256 c = _mm256_set1_ps(0.5f);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < passes; ++i) {
            c = _mm256_add_ps(_mm256_mul_ps(a, c), b);
            a = _mm256_add_ps(a, _mm256_set1_ps(1e-7f));
        }
        const auto t1 = std::chrono::steady_clock::now();
        alignas(32) float out[8]{}; _mm256_store_ps(out, c);
        volatile float sink = out[0]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.avx2_mops = (static_cast<double>(passes) * 16.0) / us;
#else
        float a[8] = {1,1.1f,1.2f,1.3f,1.4f,1.5f,1.6f,1.7f};
        float b[8] = {0.9f,0.8f,0.7f,0.6f,0.5f,0.4f,0.3f,0.2f};
        float c[8] = {0.5f,0.5f,0.5f,0.5f,0.5f,0.5f,0.5f,0.5f};
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < passes; ++i) {
            for (int k = 0; k < 8; ++k) c[k] = a[k] * c[k] + b[k];
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile float sink = c[7]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.avx2_mops = (static_cast<double>(passes) * 16.0) / us;
#endif
    }

    // 6. FMA (256-bit fused multiply-add)
    {
#if defined(__FMA__) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
        const int passes = quick ? 200000 : 800000;
        r.fma_native = 1;
        __m256 a = _mm256_set1_ps(1.0001f);
        __m256 b = _mm256_set1_ps(0.9999f);
        __m256 c = _mm256_set1_ps(0.5f);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < passes; ++i) {
            c = _mm256_fmadd_ps(a, c, b);
            b = _mm256_fmadd_ps(c, _mm256_set1_ps(0.0001f), a);
        }
        const auto t1 = std::chrono::steady_clock::now();
        alignas(32) float out[8]{}; _mm256_store_ps(out, c);
        volatile float sink = out[0]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.fma_mops = (static_cast<double>(passes) * 32.0) / us;
#else
        constexpr std::size_t kN = 1024;
        std::vector<float> va(kN, 1.001f), vb(kN, 0.999f), vc(kN, 0.5f);
        const int p2 = quick ? 200 : 800;
        const auto t0 = std::chrono::steady_clock::now();
        for (int p = 0; p < p2; ++p) {
            for (std::size_t i = 0; i < kN; ++i) vc[i] = std::fma(va[i], vc[i], vb[i]);
        }
        const auto t1 = std::chrono::steady_clock::now();
        volatile float sink = vc[kN - 1]; (void)sink;
        const double us = std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count());
        r.fma_mops = (static_cast<double>(p2) * static_cast<double>(kN) * 2.0) / us;
#endif
    }
    return r;
}

inline CacheAndMemoryLabReport runCacheAndMemoryLab(int activePhysicalCores, bool quick) {
    CacheAndMemoryLabReport lab{};
    const auto lat = measureCacheHierarchy(quick);
    lab.l1_ns = lat.l1_ns;
    lab.l2_ns = lat.l2_ns;
    lab.l3_ns = lat.l3_ns;
    lab.dram_read_ns = lat.dram_ns;
    lab.tlb_ratio = lat.tlb_ratio;

    lab.dram_write_ns = measureWriteLatencyNs(16u * 1024u * 1024u, quick ? 100000 : 400000);
    lab.l1_bw_gbps = measureReadBandwidthGbps(16u * 1024u, quick ? 2000 : 8000);
    lab.l2_bw_gbps = measureReadBandwidthGbps(128u * 1024u, quick ? 400 : 1600);
    lab.l3_bw_gbps = measureReadBandwidthGbps(2u * 1024u * 1024u, quick ? 20 : 80);
    lab.dram_read_bw_gbps = measureReadBandwidthGbps(32u * 1024u * 1024u, quick ? 2 : 6);
    lab.dram_write_bw_gbps = measureWriteBandwidthGbps(32u * 1024u * 1024u, quick ? 2 : 6);
    lab.dram_seq_bw_gbps = lab.dram_read_bw_gbps;
    lab.dram_rand_bw_gbps = measureRandomReadBwGbps(32u * 1024u * 1024u, quick ? 150000 : 600000);

    const int contentThreads = std::max(2, std::min(8, activePhysicalCores));
    lab.l3_contention_ratio = measureL3ContentionRatio(contentThreads, quick);
    lab.core_pingpong_ns = measureCorePingPongNs(quick);
    measureFalseSharing(lab.false_sharing_ns, lab.padded_sharing_ns, lab.false_sharing_penalty, quick);
    lab.barrier_sync_us = measureBarrierSyncUs(contentThreads, quick);
    return lab;
}


// V7.5 REAL: LLC-aware DRAM buffer sizing (> 2x LLC) + shared LLC contention test.
// Fixes v7.4 bug where 32 MB DRAM buffer and 16 MB write buffer fit inside E5-2680 v4's 35 MB L3!
inline double measureSharedLlcContentionRatio(int threads, std::uint32_t llcMb, bool quick) {
    if (threads <= 1) return 1.0;
    const std::size_t safeLlcMb = std::max<std::uint32_t>(8u, llcMb);
    const std::size_t bytes = std::min<std::size_t>(48u, safeLlcMb) * 1024u * 1024u;
    const std::size_t count = bytes / sizeof(std::uint64_t);
    std::vector<std::uint64_t> shared(count, 0x0102030405060708ULL);
    const int passes = quick ? 1 : 3;

    const auto s0 = std::chrono::steady_clock::now();
    std::uint64_t acc1 = 0;
    for (int p = 0; p < passes; ++p) {
        for (std::size_t i = 0; i < count; i += 8) acc1 += shared[i];
    }
    const auto s1 = std::chrono::steady_clock::now();
    volatile std::uint64_t sink1 = acc1; (void)sink1;
    const double bw1 = (static_cast<double>(count) * sizeof(std::uint64_t) * passes) /
                       (std::max(1e-9, std::chrono::duration<double>(s1 - s0).count()) * 1e9);

    alignas(64) std::atomic<int> ready{0};
    alignas(64) std::atomic<bool> go{false};
    std::vector<double> perThread(static_cast<std::size_t>(threads), 0.0);
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&, t]() {
            const std::size_t startOff = (static_cast<std::size_t>(t) * 64u) % count;
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
            const auto t0 = std::chrono::steady_clock::now();
            std::uint64_t sum = 0;
            for (int p = 0; p < passes; ++p) {
                for (std::size_t i = 0; i < count; i += 8) sum += shared[(startOff + i) % count];
            }
            const auto t1 = std::chrono::steady_clock::now();
            volatile std::uint64_t sink = sum; (void)sink;
            const double sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
            perThread[static_cast<std::size_t>(t)] =
                (static_cast<double>(count) * sizeof(std::uint64_t) * passes) / (sec * 1e9);
        });
    }
    while (ready.load(std::memory_order_acquire) < threads) std::this_thread::yield();
    go.store(true, std::memory_order_release);
    for (auto& th : pool) th.join();
    double sumBw = 0.0;
    for (double b : perThread) sumBw += b;
    const double avgThread = sumBw / threads;
    return (avgThread > 0.0) ? (bw1 / avgThread) : 1.0;
}

inline CacheAndMemoryLabReport runCacheAndMemoryLabV75(
    int activePhysicalCores,
    std::uint32_t llcMb,
    bool quick,
    const std::function<void(int, const char*)>& onSubStep = nullptr) {
    CacheAndMemoryLabReport lab{};
    if (onSubStep) onSubStep(12, "Medindo latencia L1/L2/L3/DRAM e TLB...");
    const auto lat = measureCacheHierarchy(quick);
    lab.l1_ns = lat.l1_ns;
    lab.l2_ns = lat.l2_ns;
    lab.l3_ns = lat.l3_ns;
    lab.dram_read_ns = lat.dram_ns;
    lab.tlb_ratio = lat.tlb_ratio;

    const std::uint32_t safeLlc = std::max<std::uint32_t>(8u, llcMb);
    const std::size_t dramMb = quick
        ? std::max<std::size_t>(64u, std::min<std::size_t>(128u, static_cast<std::size_t>(safeLlc) * 2u))
        : std::max<std::size_t>(96u, std::min<std::size_t>(192u, static_cast<std::size_t>(safeLlc) * 3u));
    const std::size_t dramBytes = dramMb * 1024u * 1024u;

    if (onSubStep) onSubStep(14, "Medindo latencia de escrita DRAM e banda L1/L2/L3...");
    lab.dram_write_ns = measureWriteLatencyNs(dramBytes, quick ? 60000 : 250000);
    lab.l1_bw_gbps = measureReadBandwidthGbps(16u * 1024u, quick ? 2000 : 8000);
    lab.l2_bw_gbps = measureReadBandwidthGbps(128u * 1024u, quick ? 400 : 1600);
    lab.l3_bw_gbps = measureReadBandwidthGbps(std::max<std::size_t>(2u, safeLlc / 4u) * 1024u * 1024u, quick ? 8 : 24);
    if (onSubStep) onSubStep(16, "Medindo banda sequencial e aleatoria DRAM...");
    lab.dram_read_bw_gbps = measureReadBandwidthGbps(dramBytes, quick ? 1 : 3);
    lab.dram_write_bw_gbps = measureWriteBandwidthGbps(dramBytes, quick ? 1 : 3);
    lab.dram_seq_bw_gbps = lab.dram_read_bw_gbps;
    lab.dram_rand_bw_gbps = measureRandomReadBwGbps(dramBytes, quick ? 80000 : 350000);

    const int contentThreads = std::max(2, std::min(8, activePhysicalCores));
    if (onSubStep) onSubStep(19, "Medindo contencao de L3 compartilhado...");
    lab.l3_contention_ratio = measureSharedLlcContentionRatio(contentThreads, safeLlc, quick);
    if (onSubStep) onSubStep(21, "Medindo ping-pong, false sharing e barreira...");
    lab.core_pingpong_ns = measureCorePingPongNs(quick);
    measureFalseSharing(lab.false_sharing_ns, lab.padded_sharing_ns, lab.false_sharing_penalty, quick);
    lab.barrier_sync_us = measureBarrierSyncUs(contentThreads, quick);
    if (onSubStep) onSubStep(23, "Lab Cache/DRAM concluido.");
    return lab;
}

} // namespace shadercpu

#endif
