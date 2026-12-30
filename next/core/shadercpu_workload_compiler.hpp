#ifndef SHADERCPU_WORKLOAD_COMPILER_HPP
#define SHADERCPU_WORKLOAD_COMPILER_HPP

// Module 2: Workload Optimization Compiler (GPU shader compiler principles adapted to CPU).
// Grounded in:
//   - EG_04_ProgrammingLanguages.pdf (IR abstraction, target specialization, multipass)
//   - CUDA_C_Programming_Guide.pdf (PTX->SASS specialization, warp divergence -> branchless, coalescing)
//   - gpugems 1-3 (precomputed tables, eliminating redundant operations, bandwidth reduction)
//   - 356477-Software-Optimization-Manual_V2.pdf (AVX2/FMA 256-bit, DSB/LSD, aligned stores)

#include "shadercpu_arch_backend.hpp"
#include "shadercpu_profile.hpp"
#include <algorithm>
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
namespace r7 {

constexpr std::uint32_t kCompilerVersion = 1u;
constexpr std::uint32_t kCodeVersion = 1u;

enum class WorkloadOp : std::uint8_t {
    FmaAffine            = 0,  // y = a * x + b (vectorized FMA)
    BranchlessClampSelect= 1,  // y = (x > threshold) ? clamp(x*a+b, lo, hi) : lo (eliminates branch divergence)
    TiledReduceSum       = 2,  // L1D/L2 tiled sum reduction
    PrefixScanInclusive  = 3,  // Inclusive prefix sum (GPU scan primitive)
    ConstantFoldedLutMap = 4,  // Precomputed 64B-aligned LUT lookup (eliminates repeated transcendental math)
    SoaTransformVec4     = 5   // Coalesced Structure-of-Arrays vec4 transform
};

inline const char* workloadOpName(WorkloadOp op) {
    switch (op) {
    case WorkloadOp::FmaAffine:             return "FmaAffine";
    case WorkloadOp::BranchlessClampSelect: return "BranchlessClampSelect";
    case WorkloadOp::TiledReduceSum:        return "TiledReduceSum";
    case WorkloadOp::PrefixScanInclusive:   return "PrefixScanInclusive";
    case WorkloadOp::ConstantFoldedLutMap:  return "ConstantFoldedLutMap";
    case WorkloadOp::SoaTransformVec4:      return "SoaTransformVec4";
    }
    return "Unknown";
}

// Optimization pass bitmask (recorded transparently inside CompiledVariant)
enum OptPassBits : std::uint32_t {
    kPassConstantFolding    = 1u << 0,
    kPassBranchlessPred     = 1u << 1,
    kPassCacheTilingL1L2    = 1u << 2,
    kPassAlign64            = 1u << 3,
    kPassSimdVectorize      = 1u << 4,
    kPassLoopUnrollLsd      = 1u << 5,
    kPassPrecomputedLut     = 1u << 6
};

struct WorkloadIR {
    WorkloadOp op = WorkloadOp::FmaAffine;
    float param_a = 1.0005f;
    float param_b = 0.001f;
    float param_lo = -1.0f;
    float param_hi = 1.0f;
    float threshold = 0.0f;
    std::uint32_t lut_size = 256u; // Power-of-two table size for ConstantFoldedLutMap
};

#pragma pack(push, 1)
struct CompiledVariant {
    std::uint64_t canonical_ir_hash = 0;
    std::uint64_t backend_key_hash = 0;
    std::uint32_t compiler_version = kCompilerVersion;
    std::uint32_t code_version = kCodeVersion;
    std::uint8_t op = 0;
    std::uint8_t target_isa = 0;         // Safe resolved v75::IsaTarget
    std::uint8_t unroll_factor = 1;
    std::uint8_t align_bytes = 64;
    std::uint32_t tile_bytes = 16384;
    std::uint32_t passes_mask = 0;
    float folded_scale = 1.0f;
    float folded_bias = 0.0f;
    float param_lo = -1.0f;
    float param_hi = 1.0f;
    float threshold = 0.0f;
    std::uint32_t lut_size = 256;
    std::uint32_t reserved = 0;
};
#pragma pack(pop)

inline std::uint32_t floatBits(float v) {
    std::uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return u;
}

inline std::uint64_t canonicalizeIrHash(const WorkloadIR& ir) {
    std::uint64_t h = 14695981039346656037ULL;
    h = fnv1aMix(h, static_cast<std::uint64_t>(ir.op));
    h = fnv1aMix(h, floatBits(ir.param_a));
    h = fnv1aMix(h, floatBits(ir.param_b));
    h = fnv1aMix(h, floatBits(ir.param_lo));
    h = fnv1aMix(h, floatBits(ir.param_hi));
    h = fnv1aMix(h, floatBits(ir.threshold));
    h = fnv1aMix(h, ir.lut_size);
    return h;
}

inline CompiledVariant compileWorkloadVariant(const WorkloadIR& ir,
                                              const BroadwellArchProfile& backend,
                                              v75::IsaTarget requestedIsa = v75::IsaTarget::AVX2_FMA) {
    CompiledVariant v{};
    const v75::IsaTarget safeIsa = selectSafeIsaTarget(backend, requestedIsa);
    v.canonical_ir_hash = canonicalizeIrHash(ir);
    v.backend_key_hash = backend.backend_key_hash;
    v.compiler_version = kCompilerVersion;
    v.code_version = kCodeVersion;
    v.op = static_cast<std::uint8_t>(ir.op);
    v.target_isa = static_cast<std::uint8_t>(safeIsa);
    v.align_bytes = 64u;
    v.passes_mask = kPassConstantFolding | kPassAlign64;

    // Constant-folded affine bounds
    v.folded_scale = ir.param_a;
    v.folded_bias = ir.param_b;
    v.param_lo = std::min(ir.param_lo, ir.param_hi);
    v.param_hi = std::max(ir.param_lo, ir.param_hi);
    v.threshold = ir.threshold;
    v.lut_size = std::max<std::uint32_t>(16u, ir.lut_size);

    // L1D/L2 tiling selected from BroadwellArchProfile
    const bool largeTile = (ir.op == WorkloadOp::TiledReduceSum || ir.op == WorkloadOp::SoaTransformVec4);
    v.tile_bytes = static_cast<std::uint32_t>(computeTileBytes(backend, largeTile ? TileLevel::L2 : TileLevel::L1D));
    v.passes_mask |= kPassCacheTilingL1L2;

    if (safeIsa >= v75::IsaTarget::SSE2) {
        v.passes_mask |= kPassSimdVectorize;
        // Broadwell-EP has 2x 256-bit FMA pipes & LSD; unroll 2 vectors (16 floats AVX2 / 8 floats SSE2)
        v.unroll_factor = (safeIsa == v75::IsaTarget::AVX2_FMA) ? 2u : 2u;
        v.passes_mask |= kPassLoopUnrollLsd;
    } else {
        v.unroll_factor = 1u;
    }

    if (ir.op == WorkloadOp::BranchlessClampSelect) {
        v.passes_mask |= kPassBranchlessPred;
    }
    if (ir.op == WorkloadOp::ConstantFoldedLutMap) {
        v.passes_mask |= kPassPrecomputedLut;
    }
    return v;
}

// Precomputed 64B-aligned lookup table eliminating repeated sin/tanh/exp math per element
struct alignas(64) PrecomputedLut {
    std::vector<float> table;
    std::uint64_t ir_hash = 0;

    void build(const CompiledVariant& v) {
        ir_hash = v.canonical_ir_hash;
        const std::size_t n = std::max<std::size_t>(16u, v.lut_size);
        table.resize(n);
        const float span = std::max(1e-4f, v.param_hi - v.param_lo);
        for (std::size_t i = 0; i < n; ++i) {
            const float x = v.param_lo + (static_cast<float>(i) / static_cast<float>(n - 1)) * span;
            table[i] = std::tanh(x * v.folded_scale + v.folded_bias);
        }
    }
};

// ---------------- Real Specialized Kernel Implementations ----------------

inline void execFmaAffineScalar(const float* in, float* out, std::size_t n, float a, float b) {
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = in[i] * a + b;
    }
}

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("sse2")))
#endif
inline void execFmaAffineSse2(const float* in, float* out, std::size_t n, float a, float b) {
    const __m128 va = _mm_set1_ps(a);
    const __m128 vb = _mm_set1_ps(b);
    std::size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m128 vx = _mm_loadu_ps(in + i);
        const __m128 vy = _mm_add_ps(_mm_mul_ps(vx, va), vb);
        _mm_storeu_ps(out + i, vy);
    }
    for (; i < n; ++i) out[i] = in[i] * a + b;
}
#else
inline void execFmaAffineSse2(const float* in, float* out, std::size_t n, float a, float b) {
    execFmaAffineScalar(in, out, n, a, b);
}
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("avx2,fma")))
#endif
inline void execFmaAffineAvx2Fma(const float* in, float* out, std::size_t n, float a, float b) {
    const __m256 va = _mm256_set1_ps(a);
    const __m256 vb = _mm256_set1_ps(b);
    std::size_t i = 0;
    // Unroll by 2x8 floats to saturate Broadwell-EP's dual 256-bit FMA pipelines
    for (; i + 16 <= n; i += 16) {
        const __m256 x0 = _mm256_loadu_ps(in + i);
        const __m256 x1 = _mm256_loadu_ps(in + i + 8);
        _mm256_storeu_ps(out + i,     _mm256_fmadd_ps(x0, va, vb));
        _mm256_storeu_ps(out + i + 8, _mm256_fmadd_ps(x1, va, vb));
    }
    for (; i + 8 <= n; i += 8) {
        const __m256 vx = _mm256_loadu_ps(in + i);
        _mm256_storeu_ps(out + i, _mm256_fmadd_ps(vx, va, vb));
    }
    for (; i < n; ++i) out[i] = in[i] * a + b;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("avx2,fma")))
#endif
inline void execBranchlessClampAvx2Fma(const float* in, float* out, std::size_t n,
                                       float a, float b, float lo, float hi, float threshold) {
    const __m256 va = _mm256_set1_ps(a);
    const __m256 vb = _mm256_set1_ps(b);
    const __m256 vlo = _mm256_set1_ps(lo);
    const __m256 vhi = _mm256_set1_ps(hi);
    const __m256 vt = _mm256_set1_ps(threshold);
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m256 vx = _mm256_loadu_ps(in + i);
        const __m256 vy = _mm256_min_ps(vhi, _mm256_max_ps(vlo, _mm256_fmadd_ps(vx, va, vb)));
        const __m256 mask = _mm256_cmp_ps(vx, vt, _CMP_GT_OQ);
        _mm256_storeu_ps(out + i, _mm256_blendv_ps(vlo, vy, mask));
    }
    for (; i < n; ++i) {
        const float y = std::min(hi, std::max(lo, in[i] * a + b));
        out[i] = (in[i] > threshold) ? y : lo;
    }
}
#else
inline void execFmaAffineAvx2Fma(const float* in, float* out, std::size_t n, float a, float b) {
    execFmaAffineScalar(in, out, n, a, b);
}
inline void execBranchlessClampAvx2Fma(const float* in, float* out, std::size_t n,
                                       float a, float b, float lo, float hi, float threshold) {
    for (std::size_t i = 0; i < n; ++i) {
        const float y = std::min(hi, std::max(lo, in[i] * a + b));
        out[i] = (in[i] > threshold) ? y : lo;
    }
}
#endif

inline void execBranchlessClampScalar(const float* in, float* out, std::size_t n,
                                      float a, float b, float lo, float hi, float threshold) {
    for (std::size_t i = 0; i < n; ++i) {
        const float y = std::min(hi, std::max(lo, in[i] * a + b));
        out[i] = (in[i] > threshold) ? y : lo;
    }
}

inline double execTiledReduceSum(const float* in, std::size_t n, std::size_t tileBytes) {
    const std::size_t tileElems = std::max<std::size_t>(256u, tileBytes / sizeof(float));
    double total = 0.0;
    for (std::size_t base = 0; base < n; base += tileElems) {
        const std::size_t end = std::min(n, base + tileElems);
        double local = 0.0;
        for (std::size_t i = base; i < end; ++i) local += static_cast<double>(in[i]);
        total += local;
    }
    return total;
}

inline void execPrefixScanInclusive(const float* in, float* out, std::size_t n) {
    double acc = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        acc += static_cast<double>(in[i]);
        out[i] = static_cast<float>(acc);
    }
}

inline void execLutMap(const float* in, float* out, std::size_t n,
                       const CompiledVariant& v, const PrecomputedLut& lut) {
    const std::size_t tableN = lut.table.size();
    const float span = std::max(1e-4f, v.param_hi - v.param_lo);
    const float invSpan = static_cast<float>(tableN - 1) / span;
    for (std::size_t i = 0; i < n; ++i) {
        const float t = (in[i] - v.param_lo) * invSpan;
        const int idx = std::max(0, std::min(static_cast<int>(tableN - 1), static_cast<int>(t + 0.5f)));
        out[i] = lut.table[static_cast<std::size_t>(idx)];
    }
}

inline void execSoaTransformVec4(const float* x, const float* y, const float* z, const float* w,
                                 float* ox, float* oy, float* oz, float* ow,
                                 std::size_t n, float a, float b, v75::IsaTarget isa) {
    if (isa == v75::IsaTarget::AVX2_FMA) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
        execFmaAffineAvx2Fma(x, ox, n, a, b);
        execFmaAffineAvx2Fma(y, oy, n, a, b);
        execFmaAffineAvx2Fma(z, oz, n, a, b);
        execFmaAffineAvx2Fma(w, ow, n, a, b);
        return;
#endif
    }
    if (isa == v75::IsaTarget::SSE2) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
        execFmaAffineSse2(x, ox, n, a, b);
        execFmaAffineSse2(y, oy, n, a, b);
        execFmaAffineSse2(z, oz, n, a, b);
        execFmaAffineSse2(w, ow, n, a, b);
        return;
#endif
    }
    execFmaAffineScalar(x, ox, n, a, b);
    execFmaAffineScalar(y, oy, n, a, b);
    execFmaAffineScalar(z, oz, n, a, b);
    execFmaAffineScalar(w, ow, n, a, b);
}

inline double executeCompiledVariant(const CompiledVariant& v,
                                     const float* in,
                                     float* out,
                                     std::size_t n,
                                     const PrecomputedLut* lut = nullptr) {
    if (!in || n == 0) return 0.0;
    const auto op = static_cast<WorkloadOp>(v.op);
    const auto isa = static_cast<v75::IsaTarget>(v.target_isa);

    if (op == WorkloadOp::TiledReduceSum) {
        return execTiledReduceSum(in, n, v.tile_bytes);
    }
    if (!out) return 0.0;

    switch (op) {
    case WorkloadOp::FmaAffine:
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
        if (isa == v75::IsaTarget::AVX2_FMA) { execFmaAffineAvx2Fma(in, out, n, v.folded_scale, v.folded_bias); return 0.0; }
#endif
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
        if (isa == v75::IsaTarget::SSE2)     { execFmaAffineSse2(in, out, n, v.folded_scale, v.folded_bias); return 0.0; }
#endif
        execFmaAffineScalar(in, out, n, v.folded_scale, v.folded_bias);
        return 0.0;
    case WorkloadOp::BranchlessClampSelect:
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
        if (isa == v75::IsaTarget::AVX2_FMA) {
            execBranchlessClampAvx2Fma(in, out, n, v.folded_scale, v.folded_bias, v.param_lo, v.param_hi, v.threshold);
            return 0.0;
        }
#endif
        execBranchlessClampScalar(in, out, n, v.folded_scale, v.folded_bias, v.param_lo, v.param_hi, v.threshold);
        return 0.0;
    case WorkloadOp::PrefixScanInclusive:
        execPrefixScanInclusive(in, out, n);
        return static_cast<double>(out[n - 1]);
    case WorkloadOp::ConstantFoldedLutMap:
        if (lut && lut->ir_hash == v.canonical_ir_hash) {
            execLutMap(in, out, n, v, *lut);
        } else {
            PrecomputedLut tmp;
            tmp.build(v);
            execLutMap(in, out, n, v, tmp);
        }
        return 0.0;
    case WorkloadOp::SoaTransformVec4: {
        const std::size_t q = n / 4;
        if (q == 0) { execFmaAffineScalar(in, out, n, v.folded_scale, v.folded_bias); return 0.0; }
        execSoaTransformVec4(in, in + q, in + 2 * q, in + 3 * q,
                             out, out + q, out + 2 * q, out + 3 * q,
                             q, v.folded_scale, v.folded_bias, isa);
        return 0.0;
    }
    default:
        execFmaAffineScalar(in, out, n, v.folded_scale, v.folded_bias);
        return 0.0;
    }
}

} // namespace r7
} // namespace shadercpu

#endif
