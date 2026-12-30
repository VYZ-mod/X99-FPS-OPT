#ifndef SHADERCPU_V75_KERNELS_HPP
#define SHADERCPU_V75_KERNELS_HPP

// ShaderCPU V7.5 REAL — Modular CPU Kernel Suite (11 workload classes).
// Inspired by HLSL specialized programs + techniques + multipass, properly adapted to x86_64 CPUs:
//   - Every kernel has a descriptive workload class, a ReferenceScalar path, and specialized
//     ISA/strategy variants selected safely via shadercpu_v75_isa.hpp.
//   - Parallel kernels run on PersistentWorkerPool (zero per-rep std::thread spawn/destroy!).
//   - Independent buffer/seed parameter lets training & hold-out validation use different data.
//   - NOT claimed as exact reproductions of commercial game engines.

#include "shadercpu_arch_style.hpp"
#include "shadercpu_v75_isa.hpp"
#include "shadercpu_v75_pool.hpp"
#include "shadercpu_v75_stats.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#    include <immintrin.h>
#  elif !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <xmmintrin.h>
#  endif
#endif

namespace shadercpu {
namespace v75 {

enum class KernelClass : std::uint8_t {
    SerialLatency      = 0,  // 1. Serial & latency-bound pointer/state chain
    BranchHeavy        = 1,  // 2. Branch-heavy AI/rule dispatch
    IntDependency      = 2,  // 3. Dependent integer chain (serial IPC)
    ScalarFp           = 3,  // 4. Scalar floating-point update
    SimdVector         = 4,  // 5. SIMD vector math (SSE2/AVX2/FMA when compiled & supported)
    CacheBound         = 5,  // 6. L1/L2 tile-friendly working set
    MemoryBound        = 6,  // 7. Out-of-LLC memory-bound gather/read
    Streaming          = 7,  // 8. Sequential read/write streaming
    SyncBound          = 8,  // 9. Contended sync/atomic/queue handoff
    ParallelJobs       = 9,  // 10. Persistent worker pool job fan-out/fan-in
    MixedWorkload      = 10  // 11. Combined frame-like multi-stage pipeline
};

constexpr std::size_t kNumKernelClasses = 11;

inline const char* kernelClassName(KernelClass k) {
    switch (k) {
    case KernelClass::SerialLatency: return "SERIAL_LATENCY";
    case KernelClass::BranchHeavy:   return "BRANCH_HEAVY";
    case KernelClass::IntDependency: return "INT_DEPENDENCY";
    case KernelClass::ScalarFp:      return "SCALAR_FP";
    case KernelClass::SimdVector:    return "SIMD_VECTOR";
    case KernelClass::CacheBound:    return "CACHE_BOUND";
    case KernelClass::MemoryBound:   return "MEMORY_BOUND";
    case KernelClass::Streaming:     return "STREAMING";
    case KernelClass::SyncBound:     return "SYNC_BOUND";
    case KernelClass::ParallelJobs:  return "PARALLEL_JOBS";
    case KernelClass::MixedWorkload: return "MIXED_WORKLOAD";
    }
    return "UNKNOWN";
}

struct KernelConfig {
    std::size_t workers = 1;
    std::size_t tile_kb = 64;
    std::size_t batch_size = 16;
    SchedStrategy strategy = SchedStrategy::Serial;
    IsaTarget target = IsaTarget::ReferenceScalar;
    bool align64 = true;
};

struct KernelEvalResult {
    KernelClass kclass = KernelClass::MixedWorkload;
    IsaTarget used_target = IsaTarget::ReferenceScalar;
    SchedStrategy used_strategy = SchedStrategy::Serial;
    double checksum = 0.0;
    SampleStats stats{};
    double avg_overhead_us = 0.0;
};

namespace kdetail {

inline std::uint64_t splitmix64(std::uint64_t& s) {
    s += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = s;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline double simdKernelScalar(const float* SCPU_RESTRICT a,
                               const float* SCPU_RESTRICT b,
                               float* SCPU_RESTRICT out,
                               std::size_t n) {
    // BPG pp. 37-38: unit-stride, alias-free straight-line loop with dual accumulators
    // to break loop-carried dependency and expose ILP.
    float sum0 = 0.0f;
    float sum1 = 0.0f;
    std::size_t i = 0;
    for (; i + 2 <= n; i += 2) {
        const float v0 = a[i]     * 1.0001f + b[i]     * 0.9999f;
        const float v1 = a[i + 1] * 1.0001f + b[i + 1] * 0.9999f;
        out[i]     = v0;
        out[i + 1] = v1;
        sum0 += v0;
        sum1 += v1;
    }
    double sum = static_cast<double>(sum0) + static_cast<double>(sum1);
    if (i < n) {
        const float v = a[i] * 1.0001f + b[i] * 0.9999f;
        out[i] = v;
        sum += static_cast<double>(v);
    }
    return sum;
}

inline double simdKernelDispatch(const float* SCPU_RESTRICT a,
                                 const float* SCPU_RESTRICT b,
                                 float* SCPU_RESTRICT out,
                                 std::size_t n,
                                 IsaTarget requested,
                                 const IsaCapabilities& caps,
                                 IsaTarget& outUsed) {
    const IsaTarget safe = selectSafeTarget(requested, caps); (void)safe;
    const shadercpu::arch::ScopedFlushDenormals ftzGuard;
#if defined(__AVX2__) && defined(__FMA__) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
    if (SCPU_LIKELY(safe == IsaTarget::AVX2_FMA)) {
        outUsed = IsaTarget::AVX2_FMA;
        const __m256 kA = _mm256_set1_ps(1.0001f);
        const __m256 kB = _mm256_set1_ps(0.9999f);
        // BPG p. 5: Broadwell-EP exposes two 256-bit FMA pipelines (Ports 0 & 1).
        // Two independent accumulators hide FMA latency and sustain peak throughput.
        __m256 acc0 = _mm256_setzero_ps();
        __m256 acc1 = _mm256_setzero_ps();
        std::size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            const __m256 va0 = _mm256_loadu_ps(a + i);
            const __m256 vb0 = _mm256_loadu_ps(b + i);
            const __m256 va1 = _mm256_loadu_ps(a + i + 8);
            const __m256 vb1 = _mm256_loadu_ps(b + i + 8);
            const __m256 r0 = _mm256_fmadd_ps(va0, kA, _mm256_mul_ps(vb0, kB));
            const __m256 r1 = _mm256_fmadd_ps(va1, kA, _mm256_mul_ps(vb1, kB));
            _mm256_storeu_ps(out + i, r0);
            _mm256_storeu_ps(out + i + 8, r1);
            acc0 = _mm256_add_ps(acc0, r0);
            acc1 = _mm256_add_ps(acc1, r1);
        }
        for (; i + 8 <= n; i += 8) {
            const __m256 va = _mm256_loadu_ps(a + i);
            const __m256 vb = _mm256_loadu_ps(b + i);
            const __m256 r = _mm256_fmadd_ps(va, kA, _mm256_mul_ps(vb, kB));
            _mm256_storeu_ps(out + i, r);
            acc0 = _mm256_add_ps(acc0, r);
        }
        acc0 = _mm256_add_ps(acc0, acc1);
        alignas(32) float tmp[8]{};
        _mm256_store_ps(tmp, acc0);
        shadercpu::arch::zeroUpperIfAvx2();
        double sum = 0.0;
        for (int k = 0; k < 8; ++k) sum += static_cast<double>(tmp[k]);
        for (; i < n; ++i) {
            const float v = a[i] * 1.0001f + b[i] * 0.9999f;
            out[i] = v;
            sum += static_cast<double>(v);
        }
        return sum;
    }
#endif
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
    if (safe >= IsaTarget::SSE2) {
        outUsed = IsaTarget::SSE2;
        const __m128 kA = _mm_set1_ps(1.0001f);
        const __m128 kB = _mm_set1_ps(0.9999f);
        __m128 acc0 = _mm_setzero_ps();
        __m128 acc1 = _mm_setzero_ps();
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            const __m128 va0 = _mm_loadu_ps(a + i);
            const __m128 vb0 = _mm_loadu_ps(b + i);
            const __m128 va1 = _mm_loadu_ps(a + i + 4);
            const __m128 vb1 = _mm_loadu_ps(b + i + 4);
            const __m128 r0 = _mm_add_ps(_mm_mul_ps(va0, kA), _mm_mul_ps(vb0, kB));
            const __m128 r1 = _mm_add_ps(_mm_mul_ps(va1, kA), _mm_mul_ps(vb1, kB));
            _mm_storeu_ps(out + i, r0);
            _mm_storeu_ps(out + i + 4, r1);
            acc0 = _mm_add_ps(acc0, r0);
            acc1 = _mm_add_ps(acc1, r1);
        }
        for (; i + 4 <= n; i += 4) {
            const __m128 va = _mm_loadu_ps(a + i);
            const __m128 vb = _mm_loadu_ps(b + i);
            const __m128 r = _mm_add_ps(_mm_mul_ps(va, kA), _mm_mul_ps(vb, kB));
            _mm_storeu_ps(out + i, r);
            acc0 = _mm_add_ps(acc0, r);
        }
        acc0 = _mm_add_ps(acc0, acc1);
        alignas(16) float tmp[4]{};
        _mm_store_ps(tmp, acc0);
        double sum = static_cast<double>(tmp[0]) + tmp[1] + tmp[2] + tmp[3];
        for (; i < n; ++i) {
            const float v = a[i] * 1.0001f + b[i] * 0.9999f;
            out[i] = v;
            sum += static_cast<double>(v);
        }
        return sum;
    }
#endif
    outUsed = IsaTarget::ReferenceScalar;
    return simdKernelScalar(a, b, out, n);
}

} // namespace kdetail

inline KernelEvalResult runKernelOnce(KernelClass kc,
                                      const KernelConfig& cfg,
                                      PersistentWorkerPool& pool,
                                      const IsaCapabilities& caps,
                                      std::uint64_t seed,
                                      int reps,
                                      bool quick) {
    KernelEvalResult res{};
    res.kclass = kc;
    res.used_target = IsaTarget::ReferenceScalar;
    res.used_strategy = cfg.strategy;

    const int safeReps = std::max(1, reps);
    std::vector<double> timesUs;
    timesUs.reserve(static_cast<std::size_t>(safeReps));
    double totalOverhead = 0.0;
    double sink = 0.0;

    // Warmup seed derived independently so cold-page noise is reduced
    std::uint64_t rng = seed ^ 0xA5A5A5A55A5A5A5AULL;

    if (kc == KernelClass::SerialLatency) {
        const std::size_t n = quick ? 4096 : 16384;
        std::vector<std::uint32_t> next(n);
        for (std::size_t i = 0; i < n; ++i) next[i] = static_cast<std::uint32_t>(i);
        for (std::size_t i = n - 1; i > 0; --i) {
            const std::size_t j = static_cast<std::size_t>(kdetail::splitmix64(rng) % (i + 1));
            std::swap(next[i], next[j]);
        }
        const int steps = quick ? 40000 : 120000;
        for (int r = -1; r < safeReps; ++r) {
            std::uint32_t idx = static_cast<std::uint32_t>(seed % n);
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < steps; ++i) idx = next[idx];
            const auto t1 = std::chrono::steady_clock::now();
            sink += idx;
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::BranchHeavy) {
        const std::size_t n = quick ? 8192 : 32768;
        std::vector<std::uint32_t> data(n);
        for (std::size_t i = 0; i < n; ++i) data[i] = static_cast<std::uint32_t>(kdetail::splitmix64(rng));
        for (int r = -1; r < safeReps; ++r) {
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t v = data[i];
                if ((v & 7u) == 0u) acc += v * 3u;
                else if ((v & 3u) == 1u) acc ^= (v << 5);
                else if (v & 16u) acc += (v >> 3);
                else acc -= (v & 0xFFu);
            }
            const auto t1 = std::chrono::steady_clock::now();
            sink += static_cast<double>(acc & 0xFFFFu);
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::IntDependency) {
        const int steps = quick ? 80000 : 250000;
        for (int r = -1; r < safeReps; ++r) {
            std::uint64_t x = seed | 1ULL;
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < steps; ++i) {
                x = (x ^ (x >> 13)) * 1274126177ULL + static_cast<std::uint64_t>(i);
            }
            const auto t1 = std::chrono::steady_clock::now();
            sink += static_cast<double>(x & 0xFFFFu);
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::ScalarFp) {
        const int steps = quick ? 80000 : 250000;
        for (int r = -1; r < safeReps; ++r) {
            double a = 1.0001 + static_cast<double>(seed & 7u) * 1e-4;
            double b = 0.9999;
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < steps; ++i) {
                a = a * 1.0000007 + b * 0.000001;
                b = b * 0.9999993 + a * 0.0000005;
            }
            const auto t1 = std::chrono::steady_clock::now();
            sink += a + b;
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::SimdVector) {
        const std::size_t n = quick ? 32768 : 131072;
        std::vector<float> a(n), b(n), out(n, 0.0f);
        for (std::size_t i = 0; i < n; ++i) {
            a[i] = static_cast<float>((kdetail::splitmix64(rng) & 1023u) * 0.001f);
            b[i] = static_cast<float>((kdetail::splitmix64(rng) & 1023u) * 0.002f);
        }
        for (int r = -1; r < safeReps; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            const double cs = kdetail::simdKernelDispatch(a.data(), b.data(), out.data(), n, cfg.target, caps, res.used_target);
            const auto t1 = std::chrono::steady_clock::now();
            sink += cs;
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::CacheBound) {
        const std::size_t bytes = std::max<std::size_t>(16u, std::min<std::size_t>(cfg.tile_kb, 512u)) * 1024u;
        const std::size_t n = bytes / sizeof(float);
        std::vector<float> buf(n, 1.0f);
        for (std::size_t i = 0; i < n; ++i) buf[i] = static_cast<float>((i + seed) & 255u) * 0.01f;
        const int passes = quick ? 4 : 12;
        for (int r = -1; r < safeReps; ++r) {
            double acc = 0.0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int p = 0; p < passes; ++p) {
                for (std::size_t i = 0; i < n; ++i) {
                    buf[i] = buf[i] * 1.0001f + 0.0002f;
                    acc += buf[i];
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            sink += acc;
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::MemoryBound) {
        // Use a buffer large enough to pressure outside L2/L3 when not in quick unit-test mode
        const std::size_t bytes = quick ? (8u * 1024u * 1024u) : (64u * 1024u * 1024u);
        const std::size_t count = bytes / sizeof(std::uint64_t);
        std::vector<std::uint64_t> buf(count, 1ULL);
        const int probes = quick ? 20000 : 120000;
        for (int r = -1; r < safeReps; ++r) {
            std::size_t idx = static_cast<std::size_t>(seed % count);
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < probes; ++i) {
                idx = (idx + 104729ULL) % count;
                acc += buf[idx];
            }
            const auto t1 = std::chrono::steady_clock::now();
            sink += static_cast<double>(acc & 0xFFFFu);
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::Streaming) {
        const std::size_t bytes = quick ? (4u * 1024u * 1024u) : (32u * 1024u * 1024u);
        const std::size_t count = bytes / sizeof(std::uint64_t);
        std::vector<std::uint64_t> src(count, seed | 1ULL);
        std::vector<std::uint64_t> dst(count, 0ULL);
        for (int r = -1; r < safeReps; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < count; ++i) dst[i] = src[i] + 1ULL;
            const auto t1 = std::chrono::steady_clock::now();
            sink += static_cast<double>(dst[count - 1] & 0xFFFFu);
            if (r >= 0) timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
    } else if (kc == KernelClass::SyncBound) {
        struct alignas(64) PaddedCounter { std::atomic<std::uint64_t> v{0}; };
        std::atomic<std::uint64_t> sharedCounter{0};
        const std::size_t w = std::max<std::size_t>(1, cfg.workers);
        std::vector<PaddedCounter> padded(w);
        const std::size_t tasks = quick ? 256 : 1024;
        for (int r = -1; r < safeReps; ++r) {
            const auto pm = pool.parallelFor(tasks, w, cfg.batch_size, cfg.strategy,
                [&](std::size_t wid, std::size_t /*tidx*/) {
                    if (cfg.align64) {
                        padded[wid % w].v.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        sharedCounter.fetch_add(1, std::memory_order_relaxed);
                    }
                });
            if (r >= 0) {
                timesUs.push_back(pm.total_us);
                totalOverhead += pm.overhead_us;
            }
        }
        sink += static_cast<double>(sharedCounter.load() + padded[0].v.load());
    } else if (kc == KernelClass::ParallelJobs) {
        const std::size_t tasks = quick ? 256 : 1024;
        const int inner = quick ? 200 : 800;
        std::vector<double> partials(tasks, 0.0);
        for (int r = -1; r < safeReps; ++r) {
            const auto pm = pool.parallelFor(tasks, cfg.workers, cfg.batch_size, cfg.strategy,
                [&](std::size_t /*wid*/, std::size_t tidx) {
                    double v = static_cast<double>((tidx + seed) & 63u) + 1.0;
                    for (int k = 0; k < inner; ++k) v = v * 1.00001 + 0.0001;
                    partials[tidx] = v;
                });
            double s = 0.0;
            for (double p : partials) s += p;
            sink += s;
            if (r >= 0) {
                timesUs.push_back(pm.total_us);
                totalOverhead += pm.overhead_us;
            }
        }
    } else {
        // MixedWorkload: 3-stage pipeline (serial prep -> parallel job fan-out -> SIMD combine)
        const std::size_t tasks = quick ? 128 : 512;
        const std::size_t vecN = quick ? 8192 : 32768;
        std::vector<float> a(vecN, 1.0f), b(vecN, 0.5f), out(vecN, 0.0f);
        std::vector<double> partials(tasks, 0.0);
        for (int r = -1; r < safeReps; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            // Stage 1: serial prep
            std::uint64_t x = seed | 1ULL;
            for (int i = 0; i < (quick ? 2000 : 8000); ++i) x = (x ^ (x >> 11)) * 2685821657736338717ULL;
            // Stage 2: parallel fan-out on persistent pool
            const auto pm = pool.parallelFor(tasks, cfg.workers, cfg.batch_size, cfg.strategy,
                [&](std::size_t /*wid*/, std::size_t tidx) {
                    double v = static_cast<double>((tidx + x) & 31u) + 1.0;
                    for (int k = 0; k < (quick ? 100 : 400); ++k) v = v * 1.00002 + 0.0001;
                    partials[tidx] = v;
                });
            // Stage 3: SIMD combine
            const double cs = kdetail::simdKernelDispatch(a.data(), b.data(), out.data(), vecN, cfg.target, caps, res.used_target);
            const auto t1 = std::chrono::steady_clock::now();
            sink += cs + partials[0];
            if (r >= 0) {
                timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
                totalOverhead += pm.overhead_us;
            }
        }
    }

    res.checksum = sink;
    res.stats = computeSampleStats(timesUs);
    res.avg_overhead_us = totalOverhead / static_cast<double>(safeReps);
    return res;
}

} // namespace v75
} // namespace shadercpu

#endif
