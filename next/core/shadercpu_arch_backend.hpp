#ifndef SHADERCPU_ARCH_BACKEND_HPP
#define SHADERCPU_ARCH_BACKEND_HPP

// Module 1: CPU Architecture Backend (Broadwell-EP 6/0x4F specialization).
// Grounded in:
//   - Best-Practice-Guide_Haswell.pdf (L1D 32KB/4cyc, 2x FMA 256-bit, 3 store addr ports)
//   - 356477-Software-Optimization-Manual_V2.pdf (DSB/LSD, store forwarding, ring bus)
//   - cpumemory.pdf (64B cache line, false-sharing padding, L1/L2/L3 blocking)
// Hard guarantees: NEVER limits physical cores, NEVER disables SMT, NEVER applies restrictive affinity.

#include "shadercpu_profile.hpp"
#include "shadercpu_v75_isa.hpp"
#include "rb_x99_v4.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace shadercpu {
namespace r7 {

constexpr std::uint32_t kArchBackendVersion = 1u;

struct CacheLevelSpec {
    std::uint32_t size_bytes = 0;
    std::uint16_t ways = 0;
    std::uint16_t latency_cycles = 0;
    std::uint16_t line_bytes = 64;
};

struct BroadwellArchProfile {
    // Hardware identity (from CPUID / detectHardware)
    std::uint16_t cpu_family = 0;
    std::uint16_t cpu_model = 0;
    std::uint16_t active_physical_cores = 1;
    std::uint16_t active_logical_threads = 1;
    bool is_broadwell_ep_class = false;
    bool smt_enabled = false;

    // Cache hierarchy (Broadwell-EP documented defaults when OS does not expose full detail)
    CacheLevelSpec l1d{32u * 1024u, 8u, 4u, 64u};
    CacheLevelSpec l1i{32u * 1024u, 8u, 4u, 64u};
    CacheLevelSpec l2{256u * 1024u, 8u, 11u, 64u};
    CacheLevelSpec l3{35u * 1024u * 1024u, 20u, 40u, 64u};

    // Execution pipeline capabilities
    std::uint8_t fma_pipes_256 = 2u;       // Two 256-bit FMA execution pipelines on Haswell/Broadwell
    std::uint8_t store_addr_ports = 3u;    // Three store address ports
    std::uint8_t simd_register_bytes = 16u;// Upgraded to 32 when AVX2+OSXSAVE confirmed
    bool has_dsb_and_lsd = true;           // Decoded Stream Buffer + Loop Stream Detector

    // Verified runtime ISA capabilities (never assumes AVX-512 on Broadwell-EP)
    v75::IsaCapabilities isa{};

    // Non-negotiable policy locks
    bool allow_core_limiting = false;
    bool allow_smt_disable = false;
    bool allow_restrictive_affinity = false;

    // Deterministic 64-bit fingerprint used by OptimizationCache invalidation
    std::uint64_t backend_key_hash = 0;
};

enum class TileLevel : std::uint8_t {
    L1D = 0,
    L2  = 1,
    L3  = 2
};

inline std::uint64_t fnv1aMix(std::uint64_t h, std::uint64_t v) {
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xFFULL;
        h *= kPrime;
    }
    return h;
}

inline std::uint64_t computeBackendKeyHash(const BroadwellArchProfile& p) {
    std::uint64_t h = 14695981039346656037ULL;
    h = fnv1aMix(h, kArchBackendVersion);
    h = fnv1aMix(h, (static_cast<std::uint64_t>(p.cpu_family) << 16) | p.cpu_model);
    h = fnv1aMix(h, (static_cast<std::uint64_t>(p.active_physical_cores) << 16) | p.active_logical_threads);
    h = fnv1aMix(h, p.l1d.size_bytes);
    h = fnv1aMix(h, p.l2.size_bytes);
    h = fnv1aMix(h, p.l3.size_bytes);
    h = fnv1aMix(h, p.l1d.line_bytes);
    h = fnv1aMix(h, p.isa.max_target);
    h = fnv1aMix(h, (p.isa.has_sse2 ? 1ULL : 0ULL) |
                    (p.isa.has_avx2 ? 2ULL : 0ULL) |
                    (p.isa.has_fma  ? 4ULL : 0ULL) |
                    (p.isa.os_avx_state ? 8ULL : 0ULL));
    return h;
}

inline BroadwellArchProfile detectArchBackend(const HardwareFingerprint& hw,
                                              const v75::IsaCapabilities& isa) {
    BroadwellArchProfile p{};
    p.cpu_family = hw.cpu_family;
    p.cpu_model = hw.cpu_model;
    p.active_physical_cores = static_cast<std::uint16_t>(std::max<std::uint16_t>(1, hw.active_physical_cores));
    p.active_logical_threads = static_cast<std::uint16_t>(std::max<std::uint16_t>(p.active_physical_cores, hw.active_logical_threads));
    p.smt_enabled = (p.active_logical_threads > p.active_physical_cores);
    p.is_broadwell_ep_class = (hw.cpu_family == 6 && hw.cpu_model == 0x4F &&
                               rbx99v4::supportedActiveCoreCount(p.active_physical_cores));
    if (hw.l3_mb > 0) {
        p.l3.size_bytes = static_cast<std::uint32_t>(hw.l3_mb) * 1024u * 1024u;
    }
    p.isa = isa;
    p.simd_register_bytes = (isa.has_avx2 && isa.os_avx_state) ? 32u : 16u;
    p.allow_core_limiting = false;
    p.allow_smt_disable = false;
    p.allow_restrictive_affinity = false;
    p.backend_key_hash = computeBackendKeyHash(p);
    return p;
}

inline BroadwellArchProfile buildBroadwellEpTargetProfile(std::uint16_t activePhysCores = 14,
                                                          std::uint32_t l3Mb = 35,
                                                          bool withAvx2Fma = true) {
    BroadwellArchProfile p{};
    p.cpu_family = 6;
    p.cpu_model = 0x4F;
    p.active_physical_cores = activePhysCores;
    p.active_logical_threads = static_cast<std::uint16_t>(activePhysCores * 2);
    p.is_broadwell_ep_class = rbx99v4::supportedActiveCoreCount(activePhysCores);
    p.smt_enabled = true;
    p.l3.size_bytes = l3Mb * 1024u * 1024u;
    p.isa.has_sse2 = true;
    p.isa.has_avx2 = withAvx2Fma;
    p.isa.has_fma = withAvx2Fma;
    p.isa.os_avx_state = withAvx2Fma;
    p.isa.max_target = withAvx2Fma
        ? static_cast<std::uint8_t>(v75::IsaTarget::AVX2_FMA)
        : static_cast<std::uint8_t>(v75::IsaTarget::SSE2);
    p.simd_register_bytes = withAvx2Fma ? 32u : 16u;
    p.backend_key_hash = computeBackendKeyHash(p);
    return p;
}

// Conservative cache-blocking tile size leaving headroom for stack, metadata & peer SMT thread.
inline std::size_t computeTileBytes(const BroadwellArchProfile& p, TileLevel level) {
    const std::size_t div = p.smt_enabled ? 2u : 1u;
    switch (level) {
    case TileLevel::L1D:
        return std::max<std::size_t>(4096u, (p.l1d.size_bytes * 3u) / (4u * div));
    case TileLevel::L2:
        return std::max<std::size_t>(32768u, (p.l2.size_bytes * 3u) / (4u * div));
    case TileLevel::L3:
        return std::max<std::size_t>(512u * 1024u, p.l3.size_bytes / std::max<std::size_t>(2u, p.active_physical_cores));
    }
    return 16384u;
}

inline v75::IsaTarget selectSafeIsaTarget(const BroadwellArchProfile& p, v75::IsaTarget requested) {
    if (requested == v75::IsaTarget::AVX2_FMA && p.isa.has_avx2 && p.isa.has_fma && p.isa.os_avx_state) {
        return v75::IsaTarget::AVX2_FMA;
    }
    if (requested >= v75::IsaTarget::SSE2 && p.isa.has_sse2) {
        return v75::IsaTarget::SSE2;
    }
    return v75::IsaTarget::ReferenceScalar;
}

inline std::string compilerFlagsGccClang(const BroadwellArchProfile& p) {
    if (p.is_broadwell_ep_class && p.isa.has_avx2 && p.isa.has_fma && p.isa.os_avx_state) {
        return "-std=c++17 -O3 -march=broadwell -mtune=broadwell -mavx2 -mfma -mbmi2 -flto";
    }
    return "-std=c++17 -O2 -mtune=generic";
}

inline std::string compilerFlagsMsvc(const BroadwellArchProfile& p) {
    if (p.is_broadwell_ep_class && p.isa.has_avx2 && p.isa.has_fma && p.isa.os_avx_state) {
        return "/std:c++17 /O2 /Oi /Ot /arch:AVX2 /GL /LTCG /MT";
    }
    return "/std:c++17 /O2 /Oi /Ot /GL /LTCG /MT";
}

} // namespace r7
} // namespace shadercpu

#endif
