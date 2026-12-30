#ifndef SHADERCPU_V75_ISA_HPP
#define SHADERCPU_V75_ISA_HPP

// ShaderCPU V7.5 REAL — Hardware Target & ISA Dispatch (HLSL "compilation target" analog)
// Checks CPUID AND OS support (OSXSAVE + XGETBV XCR0 bits) before enabling AVX/AVX2/FMA.
// Never assumes AVX-512 on Broadwell-EP (Family 6 / Model 0x4F).
// Every specialized kernel MUST provide a ReferenceScalar fallback so an incompatible target
// is never executed accidentally.

#include <cstdint>
#include <cstring>
#include <string>

#if defined(_MSC_VER)
#  include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#  include <cpuid.h>
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <x86intrin.h>
#  endif
#endif

namespace shadercpu {
namespace v75 {

enum class IsaTarget : std::uint8_t {
    ReferenceScalar = 0,
    SSE2            = 1,
    SSE4_2          = 2,
    AVX             = 3,
    AVX2            = 4,
    FMA             = 5,
    AVX2_FMA        = 6
};

inline const char* isaTargetName(IsaTarget t) {
    switch (t) {
    case IsaTarget::ReferenceScalar: return "SCALAR_REF";
    case IsaTarget::SSE2:            return "SSE2";
    case IsaTarget::SSE4_2:          return "SSE4.2";
    case IsaTarget::AVX:             return "AVX";
    case IsaTarget::AVX2:            return "AVX2";
    case IsaTarget::FMA:             return "FMA";
    case IsaTarget::AVX2_FMA:        return "AVX2+FMA";
    }
    return "UNKNOWN";
}

#pragma pack(push, 1)
struct IsaCapabilities {
    std::uint8_t has_sse2 = 0;
    std::uint8_t has_sse42 = 0;
    std::uint8_t has_osxsave = 0;
    std::uint8_t os_avx_state = 0;     // XCR0[2:1] == 0b11 (XMM + YMM enabled by OS)
    std::uint8_t has_avx = 0;          // CPUID + OS support
    std::uint8_t has_avx2 = 0;         // CPUID + OS support
    std::uint8_t has_fma = 0;          // CPUID + OS support
    std::uint8_t has_avx512f = 0;      // Always 0 on Broadwell-EP; verified via CPUID + XCR0[7:5]
    std::uint8_t has_bmi2 = 0;
    std::uint8_t has_popcnt = 0;
    std::uint8_t max_target = 0;       // IsaTarget enum value
    std::uint8_t reserved = 0;
    std::uint32_t family = 0;
    std::uint32_t model = 0;
    std::uint32_t flags_mask = 0;
};
#pragma pack(pop)

namespace detail {

inline void cpuidEx(int leaf, int subleaf, int out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
#if defined(_MSC_VER)
    __cpuidex(out, leaf, subleaf);
#elif defined(__x86_64__) || defined(__i386__)
    __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#else
    (void)leaf; (void)subleaf;
#endif
}

inline std::uint64_t readXcr0() {
#if defined(_MSC_VER)
    return _xgetbv(0);
#elif defined(__x86_64__) || defined(__i386__)
    std::uint32_t lo = 0, hi = 0;
    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return (static_cast<std::uint64_t>(hi) << 32) | lo;
#else
    return 0;
#endif
}

} // namespace detail

inline IsaCapabilities detectIsaCapabilities() {
    IsaCapabilities caps{};
    int r[4]{};
    detail::cpuidEx(0, 0, r);
    const int maxLeaf = r[0];
    if (maxLeaf < 1) return caps;

    detail::cpuidEx(1, 0, r);
    const std::uint32_t eax = static_cast<std::uint32_t>(r[0]);
    const std::uint32_t ecx = static_cast<std::uint32_t>(r[2]);
    const std::uint32_t edx = static_cast<std::uint32_t>(r[3]);

    const std::uint32_t baseFamily = (eax >> 8) & 0xFu;
    const std::uint32_t extFamily  = (eax >> 20) & 0xFFu;
    const std::uint32_t baseModel  = (eax >> 4) & 0xFu;
    const std::uint32_t extModel   = (eax >> 16) & 0xFu;
    caps.family = (baseFamily == 0xFu) ? (baseFamily + extFamily) : baseFamily;
    caps.model  = (baseFamily == 6u || baseFamily == 0xFu) ? ((extModel << 4) | baseModel) : baseModel;

    caps.has_sse2    = ((edx >> 26) & 1u) ? 1u : 0u;
    caps.has_sse42   = ((ecx >> 20) & 1u) ? 1u : 0u;
    caps.has_popcnt  = ((ecx >> 23) & 1u) ? 1u : 0u;
    caps.has_osxsave = ((ecx >> 27) & 1u) ? 1u : 0u;

    const bool cpuAvx = ((ecx >> 28) & 1u) != 0u;
    const bool cpuFma = ((ecx >> 12) & 1u) != 0u;

    std::uint64_t xcr0 = 0;
    if (caps.has_osxsave) {
        xcr0 = detail::readXcr0();
        caps.os_avx_state = ((xcr0 & 0x6ULL) == 0x6ULL) ? 1u : 0u;
    }

    // Only report AVX/AVX2/FMA when BOTH CPU and OS (XCR0 XMM+YMM) support them.
    if (cpuAvx && caps.os_avx_state) {
        caps.has_avx = 1u;
        if (cpuFma) caps.has_fma = 1u;
    }

    if (maxLeaf >= 7) {
        detail::cpuidEx(7, 0, r);
        const std::uint32_t ebx7 = static_cast<std::uint32_t>(r[1]);
        caps.has_bmi2 = ((ebx7 >> 8) & 1u) ? 1u : 0u;
        const bool cpuAvx2 = ((ebx7 >> 5) & 1u) != 0u;
        if (cpuAvx2 && caps.has_avx) {
            caps.has_avx2 = 1u;
        }
        // Broadwell-EP (6/0x4F) never has AVX-512; still check hardware + XCR0[7:5] faithfully
        const bool cpuAvx512f = ((ebx7 >> 16) & 1u) != 0u;
        const bool osAvx512 = ((xcr0 & 0xE6ULL) == 0xE6ULL);
        caps.has_avx512f = (cpuAvx512f && osAvx512) ? 1u : 0u;
    }

    IsaTarget best = IsaTarget::ReferenceScalar;
    if (caps.has_sse2) best = IsaTarget::SSE2;
    if (caps.has_sse42) best = IsaTarget::SSE4_2;
    if (caps.has_avx) best = IsaTarget::AVX;
    if (caps.has_avx2 && caps.has_fma) best = IsaTarget::AVX2_FMA;
    else if (caps.has_avx2) best = IsaTarget::AVX2;
    else if (caps.has_fma) best = IsaTarget::FMA;
    caps.max_target = static_cast<std::uint8_t>(best);

    caps.flags_mask =
        (caps.has_sse2    ? (1u << 0) : 0u) |
        (caps.has_sse42   ? (1u << 1) : 0u) |
        (caps.has_avx     ? (1u << 2) : 0u) |
        (caps.has_avx2    ? (1u << 3) : 0u) |
        (caps.has_fma     ? (1u << 4) : 0u) |
        (caps.has_avx512f ? (1u << 5) : 0u) |
        (caps.has_bmi2    ? (1u << 6) : 0u) |
        (caps.has_popcnt  ? (1u << 7) : 0u) |
        (caps.os_avx_state? (1u << 8) : 0u);

    return caps;
}

inline bool isTargetSupported(IsaTarget target, const IsaCapabilities& caps) {
    switch (target) {
    case IsaTarget::ReferenceScalar: return true;
    case IsaTarget::SSE2:            return caps.has_sse2 != 0;
    case IsaTarget::SSE4_2:          return caps.has_sse42 != 0;
    case IsaTarget::AVX:             return caps.has_avx != 0;
    case IsaTarget::AVX2:            return caps.has_avx2 != 0;
    case IsaTarget::FMA:             return caps.has_fma != 0;
    case IsaTarget::AVX2_FMA:        return (caps.has_avx2 != 0) && (caps.has_fma != 0);
    }
    return false;
}

// Safely selects the requested target if supported by both CPUID and OS; otherwise falls back.
inline IsaTarget selectSafeTarget(IsaTarget requested, const IsaCapabilities& caps) {
    if (isTargetSupported(requested, caps)) return requested;
    if (requested == IsaTarget::AVX2_FMA && isTargetSupported(IsaTarget::AVX2, caps)) return IsaTarget::AVX2;
    if (requested >= IsaTarget::AVX && isTargetSupported(IsaTarget::AVX, caps)) return IsaTarget::AVX;
    if (requested >= IsaTarget::SSE4_2 && isTargetSupported(IsaTarget::SSE4_2, caps)) return IsaTarget::SSE4_2;
    if (requested >= IsaTarget::SSE2 && isTargetSupported(IsaTarget::SSE2, caps)) return IsaTarget::SSE2;
    return IsaTarget::ReferenceScalar;
}

inline std::string formatIsaSummary(const IsaCapabilities& caps) {
    std::string s = "ISA[";
    s += isaTargetName(static_cast<IsaTarget>(caps.max_target));
    s += "|OS_AVX=";
    s += caps.os_avx_state ? "ON" : "OFF";
    s += "|AVX512=";
    s += caps.has_avx512f ? "YES" : "NO";
    s += "]";
    return s;
}

// Compile-time guard flags (honest reporting of whether this binary actually contains native intrinsics)
inline bool compiledWithSse2() {
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    return true;
#else
    return false;
#endif
}

inline bool compiledWithAvx2() {
#if defined(__AVX2__)
    return true;
#else
    return false;
#endif
}

inline bool compiledWithFma() {
#if defined(__FMA__)
    return true;
#else
    return false;
#endif
}

} // namespace v75
} // namespace shadercpu

#endif
