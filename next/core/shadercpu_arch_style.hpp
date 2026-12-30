#ifndef SHADERCPU_ARCH_STYLE_HPP
#define SHADERCPU_ARCH_STYLE_HPP

// ShaderCPU Official — Portable Microarchitectural Code-Style Primitives
// Grounded in the Haswell/Broadwell Best Practice Guide (2017):
//   - 64-byte cache-line isolation to eliminate false sharing (pp. 43-44)
//   - Pointer aliasing hints for auto-vectorization (pp. 37-38, 42)
//   - Straight-line / branch-prediction friendly hot-path hints (p. 37)
//   - AVX-to-SSE transition guard (vzeroupper, pp. 30-31)
//   - Denormal flush-to-zero RAII scope (FTZ/DAZ, p. 30)
//   - Portable software prefetch hints for streaming / tiled loops (pp. 36-39)
// Compatible with MSVC 2022, GCC, and Clang (C++17). Zero external dependencies.

#include <cstddef>
#include <cstdint>

#if defined(SHADERCPU_PORTABLE_SCALAR)
#  ifndef SHADERCPU_NO_AVX_INTRINSICS
#    define SHADERCPU_NO_AVX_INTRINSICS 1
#  endif
#  ifndef SHADERCPU_NO_SSE_INTRINSICS
#    define SHADERCPU_NO_SSE_INTRINSICS 1
#  endif
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#  define SCPU_HAS_SSE_INTRINSICS 1
#else
#  define SCPU_HAS_SSE_INTRINSICS 0
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#  define SCPU_HAS_AVX_INTRINSICS 1
#else
#  define SCPU_HAS_AVX_INTRINSICS 0
#endif

#if SCPU_HAS_AVX_INTRINSICS
#  include <immintrin.h>
#endif
#if SCPU_HAS_SSE_INTRINSICS
#  include <xmmintrin.h>
#endif

namespace shadercpu {
namespace arch {

constexpr std::size_t kCacheLineBytes = 64;

#if defined(_MSC_VER)
#  define SCPU_RESTRICT __restrict
#  define SCPU_FORCE_INLINE __forceinline
#  define SCPU_LIKELY(x) (x)
#  define SCPU_UNLIKELY(x) (x)
#elif defined(__GNUC__) || defined(__clang__)
#  define SCPU_RESTRICT __restrict__
#  define SCPU_FORCE_INLINE inline __attribute__((always_inline))
#  define SCPU_LIKELY(x) __builtin_expect(!!(x), 1)
#  define SCPU_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define SCPU_RESTRICT
#  define SCPU_FORCE_INLINE inline
#  define SCPU_LIKELY(x) (x)
#  define SCPU_UNLIKELY(x) (x)
#endif

#define SCPU_ALIGNAS_CACHELINE alignas(64)

SCPU_FORCE_INLINE void prefetchT0(const void* ptr) noexcept {
#if SCPU_HAS_SSE_INTRINSICS
    _mm_prefetch(reinterpret_cast<const char*>(ptr), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(ptr, 0, 3);
#else
    (void)ptr;
#endif
}

SCPU_FORCE_INLINE void prefetchNta(const void* ptr) noexcept {
#if SCPU_HAS_SSE_INTRINSICS
    _mm_prefetch(reinterpret_cast<const char*>(ptr), _MM_HINT_NTA);
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(ptr, 0, 0);
#else
    (void)ptr;
#endif
}

SCPU_FORCE_INLINE void zeroUpperIfAvx2() noexcept {
#if SCPU_HAS_AVX_INTRINSICS && defined(__AVX2__)
    _mm256_zeroupper();
#endif
}

// Branchless ring/cluster index wrap: avoids expensive integer division/modulo
// inside worker loops when off < count.
SCPU_FORCE_INLINE std::size_t wrapIndex(std::size_t sum, std::size_t count) noexcept {
    return (sum >= count) ? (sum - count) : sum;
}

// Cache-line isolated wrapper to prevent false sharing across concurrently
// written worker slots or atomics (BPG pp. 43-44).
template <typename T>
struct alignas(kCacheLineBytes) CacheLinePadded {
    T value{};
    CacheLinePadded() = default;
    explicit CacheLinePadded(const T& v) : value(v) {}
    T& get() noexcept { return value; }
    const T& get() const noexcept { return value; }
};

// RAII scope that enables FTZ (Flush-To-Zero) and DAZ (Denormals-Are-Zero)
// inside hot floating-point compute kernels to avoid subnormal microcode
// assists (BPG p. 30). Restores prior MXCSR cleanly on scope exit.
class ScopedFlushDenormals {
public:
    ScopedFlushDenormals() noexcept {
#if SCPU_HAS_SSE_INTRINSICS
        saved_ = _mm_getcsr();
        // Bit 15 = FTZ (0x8000), Bit 6 = DAZ (0x0040)
        _mm_setcsr(saved_ | 0x8040u);
#endif
    }
    ~ScopedFlushDenormals() noexcept {
#if SCPU_HAS_SSE_INTRINSICS
        _mm_setcsr(saved_);
#endif
    }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;

private:
#if SCPU_HAS_SSE_INTRINSICS
    unsigned int saved_ = 0;
#endif
};

} // namespace arch
} // namespace shadercpu

#endif
