#ifndef SHADERCPU_V75_PROFILES_HPP
#define SHADERCPU_V75_PROFILES_HPP

// ShaderCPU V7.5 REAL — SHCP v4 Binary Profile Format + Safe Migration from SHCP v3.
// Stores:
//   - Hardware identity + CPUID/OSXSAVE ISA capabilities
//   - Cache/Memory lab metrics + DRAM buffer validation metadata (did buffer exceed LLC?)
//   - Execution unit metrics (strictly separating native SIMD from scalar fallback)
//   - 11 modular CPU kernel class records (winner + non-duplicate alt + independent validation + uncertainty)
//   - Windows environment + explicit opt-in background throttling allowlist
//   - Evidence-backed per-game profiles & restore policy
// CRC32 verifies file integrity against accidental corruption (NOT cryptographic authentication).

#include "shadercpu_v7_profiles.hpp"
#include "shadercpu_v75_isa.hpp"
#include "shadercpu_v75_kernels.hpp"
#include "shadercpu_v75_stats.hpp"
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace shadercpu {
namespace v75 {

constexpr char kShcpV4Magic[4] = {'S', 'H', 'C', 'P'};
constexpr std::uint32_t kShcpV4Version = 4u;
constexpr std::size_t kMaxBgAllowlist = 8;
constexpr std::size_t kMaxPerGameV4 = 16;

#pragma pack(push, 1)
struct KernelProfileV4 {
    std::uint8_t kernel_class = 0;         // KernelClass
    std::uint8_t used_target = 0;          // IsaTarget
    std::uint8_t used_strategy = 0;        // SchedStrategy
    std::uint8_t alt_strategy = 0;         // non-duplicate alternative
    std::uint8_t verdict = 0;              // PromotionVerdict
    std::uint8_t validated_independent = 0;// 1 = passed hold-out seed/buffer
    std::uint8_t align64 = 1;
    std::uint8_t reserved = 0;
    std::uint16_t winner_workers = 1;
    std::uint16_t alt_workers = 1;
    std::uint16_t winner_tile_kb = 64;
    std::uint16_t winner_batch = 16;
    SampleStats train_stats{};
    SampleStats holdout_stats{};
    double delta_vs_baseline_pct = 0.0;
    double avg_overhead_us = 0.0;
};

struct LabMetaV4 {
    std::uint32_t detected_llc_mb = 0;
    std::uint32_t dram_buffer_mb = 0;
    std::uint8_t dram_exceeds_llc = 0;     // 1 only when dram_buffer_mb >= 2 * detected_llc_mb
    std::uint8_t shared_llc_contention_test = 0;
    std::uint8_t reserved[2]{};
};

struct PerGameProfileV4 {
    char exe_name[64]{};
    std::uint8_t kernel_class = 10;        // default MixedWorkload
    std::uint8_t preferred_strategy = 1;   // Static
    std::uint8_t promoted = 0;             // 1 only if independent evidence passed
    std::uint8_t reserved = 0;
    std::uint16_t worker_hint = 0;
    std::uint16_t tile_kb_hint = 64;
    double measured_delta_pct = 0.0;
};

struct BgAllowlistEntry {
    char exe_name[48]{};
};

struct RestorePolicyV4 {
    std::uint8_t allow_ideal_processor_hints = 1;
    std::uint8_t allow_timer_1ms = 1;
    std::uint8_t allow_high_perf_power = 1;
    std::uint8_t allow_bg_opt_in_throttle = 0; // DEFAULT OFF — explicit opt-in positive allowlist required!
    std::uint8_t allow_cpu_sets = 1;
    std::uint8_t allow_main_prio_above_normal = 1;
    std::uint8_t migrated_from_v3 = 0;
    std::uint8_t reserved = 0;
    std::uint16_t num_bg_allowlist = 0;
    BgAllowlistEntry bg_allowlist[kMaxBgAllowlist]{};
};

struct BinaryProfileHeaderV4 {
    char magic[4]{'S', 'H', 'C', 'P'};
    std::uint32_t version = kShcpV4Version;
    std::uint32_t payload_size = 0;
    std::uint32_t crc32 = 0;               // Corruption check (not cryptographic auth)
};

struct BinaryProfileV4 {
    BinaryProfileHeaderV4 header{};
    std::uint32_t training_generation = 0;
    std::uint32_t training_budget_sec = 600;
    std::uint64_t created_unix_time = 0;
    std::uint8_t passes_conservative_gate = 0;
    std::uint8_t num_kernels = static_cast<std::uint8_t>(kNumKernelClasses);
    std::uint16_t num_per_game = 0;
    std::uint16_t num_win_experiments = 0;
    std::uint16_t preferred_core_order[32]{};
    HardwareFingerprint hardware{};
    IsaCapabilities isa{};
    LabMetaV4 lab_meta{};
    CacheAndMemoryLabReport lab{};
    ExecutionUnitReport exec_units{};
    WindowsEnvironmentInfo windows_env{};
    WindowsExperimentRecord win_experiments[kMaxWinExperiments]{};
    KernelProfileV4 kernels[kNumKernelClasses]{};
    PerGameProfileV4 per_game[kMaxPerGameV4]{};
    RestorePolicyV4 restore_policy{};
    char notes[128]{};
};
#pragma pack(pop)

inline std::uint32_t computeProfileCrc32V4(const BinaryProfileV4& p) {
    const std::uint8_t* ptr = reinterpret_cast<const std::uint8_t*>(&p) + sizeof(BinaryProfileHeaderV4);
    const std::size_t len = sizeof(BinaryProfileV4) - sizeof(BinaryProfileHeaderV4);
    return shadercpu::crc32(ptr, len);
}

inline bool saveBinaryProfileV4(const std::string& path, BinaryProfileV4 p, std::string& err) {
    std::memcpy(p.header.magic, kShcpV4Magic, 4);
    p.header.version = kShcpV4Version;
    p.header.payload_size = static_cast<std::uint32_t>(sizeof(BinaryProfileV4) - sizeof(BinaryProfileHeaderV4));
    p.header.crc32 = computeProfileCrc32V4(p);

    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { err = "Cannot open temp file for SHCP v4 write: " + tmp; return false; }
        out.write(reinterpret_cast<const char*>(&p), static_cast<std::streamsize>(sizeof(BinaryProfileV4)));
        if (!out.good()) { err = "Write error while saving SHCP v4: " + tmp; return false; }
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        err = "Failed to rename temp SHCP v4 profile into place: " + path;
        return false;
    }
    return true;
}

inline bool loadBinaryProfileV4(const std::string& path, BinaryProfileV4& out, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { err = "Cannot open profile file: " + path; return false; }
    in.seekg(0, std::ios::end);
    const std::streamoff sz = in.tellg();
    in.seekg(0, std::ios::beg);
    if (sz != static_cast<std::streamoff>(sizeof(BinaryProfileV4))) {
        err = "Unexpected file size for SHCP v4 (got " + std::to_string(sz) +
              ", expected " + std::to_string(sizeof(BinaryProfileV4)) + ")";
        return false;
    }
    BinaryProfileV4 tmp{};
    in.read(reinterpret_cast<char*>(&tmp), static_cast<std::streamsize>(sizeof(BinaryProfileV4)));
    if (!in.good()) { err = "Read error while loading SHCP v4."; return false; }
    if (std::memcmp(tmp.header.magic, kShcpV4Magic, 4) != 0) {
        err = "Invalid magic (expected SHCP).";
        return false;
    }
    if (tmp.header.version != kShcpV4Version) {
        err = "Unsupported SHCP version: " + std::to_string(tmp.header.version);
        return false;
    }
    const std::uint32_t expectedPayload =
        static_cast<std::uint32_t>(sizeof(BinaryProfileV4) - sizeof(BinaryProfileHeaderV4));
    if (tmp.header.payload_size != expectedPayload) {
        err = "Payload size mismatch in SHCP v4.";
        return false;
    }
    if (tmp.header.crc32 != computeProfileCrc32V4(tmp)) {
        err = "CRC32 mismatch in SHCP v4 (file may be corrupted).";
        return false;
    }
    out = tmp;
    return true;
}

// Explicit, safe field-by-field migration from SHCP v3 -> SHCP v4 (never raw struct cast!).
// Migrated kernels are marked unvalidated (verdict=Hold, validated_independent=0) so v7.5
// never pretends old v7.4 synthetic runs passed v7.5 independent validation.
inline BinaryProfileV4 migrateFromV3(const BinaryProfileV3& v3) {
    BinaryProfileV4 v4{};
    std::memcpy(v4.header.magic, kShcpV4Magic, 4);
    v4.header.version = kShcpV4Version;
    v4.header.payload_size = static_cast<std::uint32_t>(sizeof(BinaryProfileV4) - sizeof(BinaryProfileHeaderV4));

    v4.training_generation = v3.training_generation;
    v4.training_budget_sec = v3.budget_seconds;
    v4.created_unix_time = v3.created_unix_utc;
    v4.passes_conservative_gate = 0; // Require fresh v7.5 validation before gate pass
    v4.hardware = v3.hardware;
    v4.isa = detectIsaCapabilities();
    v4.lab = v3.lab;
    v4.exec_units = v3.exec_units;
    v4.windows_env = v3.windows_env;

    v4.lab_meta.detected_llc_mb = static_cast<std::uint32_t>(v3.hardware.l3_mb);
    v4.lab_meta.dram_buffer_mb = 32u; // v7.4 used 32 MB buffer
    v4.lab_meta.dram_exceeds_llc = (v3.hardware.l3_mb > 0 && 32u >= static_cast<std::uint32_t>(v3.hardware.l3_mb * 2)) ? 1u : 0u;
    v4.lab_meta.shared_llc_contention_test = 0u;

    for (std::size_t i = 0; i < 32; ++i) v4.preferred_core_order[i] = static_cast<std::uint16_t>(v3.preferred_core_order[i]);

    v4.num_win_experiments = std::min<std::uint16_t>(v3.num_win_experiments, static_cast<std::uint16_t>(kMaxWinExperiments));
    for (std::uint16_t i = 0; i < v4.num_win_experiments; ++i) {
        v4.win_experiments[i] = v3.win_experiments[i];
    }

    for (std::size_t k = 0; k < kNumKernelClasses; ++k) {
        auto& kp = v4.kernels[k];
        kp.kernel_class = static_cast<std::uint8_t>(k);
        kp.verdict = static_cast<std::uint8_t>(PromotionVerdict::Hold);
        kp.validated_independent = 0;
        kp.winner_workers = 1;
        kp.alt_workers = 1;
        kp.used_strategy = static_cast<std::uint8_t>(SchedStrategy::Serial);
        kp.alt_strategy = static_cast<std::uint8_t>(SchedStrategy::Static);
        if (k < kNumSpecializedProfiles) {
            kp.winner_workers = std::max<std::uint16_t>(1, static_cast<std::uint16_t>(v3.profiles[k].winner_config.worker_count));
            kp.winner_tile_kb = std::max<std::uint16_t>(16, static_cast<std::uint16_t>(v3.profiles[k].winner_config.tile_kb));
        }
    }

    v4.restore_policy.allow_ideal_processor_hints = v3.restore_policy.allow_ideal_processor_hints;
    v4.restore_policy.allow_timer_1ms = 1u;
    v4.restore_policy.allow_bg_opt_in_throttle = 0; // Explicitly disabled after migration until user opts in!
    v4.restore_policy.migrated_from_v3 = 1;

    const char* msg = "Migrated from SHCP v3; retrain in v7.5 for independent validation.";
    std::strncpy(v4.notes, msg, sizeof(v4.notes) - 1);
    v4.header.crc32 = computeProfileCrc32V4(v4);
    return v4;
}

inline bool loadBinaryProfileV4OrMigrate(const std::string& path,
                                         BinaryProfileV4& out,
                                         bool& outMigratedFromV3,
                                         std::string& err) {
    outMigratedFromV3 = false;
    std::string v4Err;
    if (loadBinaryProfileV4(path, out, v4Err)) return true;

    BinaryProfileV3 v3{};
    std::string v3Err;
    if (loadBinaryProfileV3(path, v3, v3Err)) {
        out = migrateFromV3(v3);
        outMigratedFromV3 = true;
        err.clear();
        return true;
    }
    err = "V4 error: " + v4Err + " | V3 migration error: " + v3Err;
    return false;
}

inline bool saveReportV4(const std::string& path, const BinaryProfileV4& p, std::string& err) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) { err = "Cannot open report file: " + path; return false; }

    out << "=== ShaderCPU X99 FPS OPT — V7.5 REAL Report (SHCP v4) ===\n";
    out << "Generation: #" << p.training_generation
        << " | Budget: " << p.training_budget_sec << "s"
        << " | Gate: " << (p.passes_conservative_gate ? "PASS" : "HOLD") << "\n";
    out << "Hardware: " << p.hardware.cpu_brand
        << " | Physical Cores: " << p.hardware.active_physical_cores
        << " | Logical: " << p.hardware.active_logical_threads
        << " | LLC: " << p.hardware.l3_mb << " MB\n";
    out << "ISA: " << formatIsaSummary(p.isa) << "\n";
    out << "DRAM Buffer: " << p.lab_meta.dram_buffer_mb << " MB"
        << " | Exceeds 2x LLC: " << (p.lab_meta.dram_exceeds_llc ? "YES" : "NO (L3 contamination possible)") << "\n\n";

    out << "[Cache & Memory Lab]\n";
    out << std::fixed << std::setprecision(2)
        << "  L1: " << p.lab.l1_ns << " ns (" << p.lab.l1_bw_gbps << " GB/s)\n"
        << "  L2: " << p.lab.l2_ns << " ns (" << p.lab.l2_bw_gbps << " GB/s)\n"
        << "  L3: " << p.lab.l3_ns << " ns (" << p.lab.l3_bw_gbps << " GB/s)\n"
        << "  DRAM R/W: " << p.lab.dram_read_ns << " / " << p.lab.dram_write_ns << " ns"
        << " (" << p.lab.dram_read_bw_gbps << " / " << p.lab.dram_write_bw_gbps << " GB/s)\n"
        << "  L3 contention ratio: " << p.lab.l3_contention_ratio
        << " | Ping-pong: " << p.lab.core_pingpong_ns << " ns"
        << " | False-sharing penalty: " << p.lab.false_sharing_penalty << "x\n\n";

    out << "[Execution Units]\n";
    out << "  INT: " << p.exec_units.int_mops << " | INT-dep: " << p.exec_units.int_dep_mops
        << " | FP scalar: " << p.exec_units.fp_scalar_mops << " Mops/s\n"
        << "  SSE: " << p.exec_units.sse_mops << " (native=" << (int)p.exec_units.sse_native << ")"
        << " | AVX2: " << p.exec_units.avx2_mops << " (native=" << (int)p.exec_units.avx2_native << ")"
        << " | FMA: " << p.exec_units.fma_mops << " (native=" << (int)p.exec_units.fma_native << ")\n\n";

    out << "[11 Modular CPU Kernels (Independent Hold-Out Validation)]\n";
    for (std::size_t k = 0; k < kNumKernelClasses; ++k) {
        const auto& kp = p.kernels[k];
        out << "  " << kernelClassName(static_cast<KernelClass>(k))
            << " | strat=" << schedStrategyName(static_cast<SchedStrategy>(kp.used_strategy))
            << " (alt=" << schedStrategyName(static_cast<SchedStrategy>(kp.alt_strategy)) << ")"
            << " | workers=" << kp.winner_workers
            << " | ISA=" << isaTargetName(static_cast<IsaTarget>(kp.used_target))
            << " | med=" << kp.holdout_stats.median << " us"
            << " (±" << kp.holdout_stats.uncertainty_hw_pct << "%)"
            << " | delta=" << kp.delta_vs_baseline_pct << "%"
            << " | indep=" << (kp.validated_independent ? "Y" : "N")
            << " | " << promotionVerdictName(static_cast<PromotionVerdict>(kp.verdict)) << "\n";
    }
    out << "\nNote: CRC32 checks corruption only (not cryptographic authentication).\n";
    if (p.restore_policy.migrated_from_v3) {
        out << "Migration: loaded from SHCP v3; retrain recommended for full V7.5 validation.\n";
    }
    return true;
}

} // namespace v75
} // namespace shadercpu

#endif
