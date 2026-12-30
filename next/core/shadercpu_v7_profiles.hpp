#ifndef SHADERCPU_V7_PROFILES_HPP
#define SHADERCPU_V7_PROFILES_HPP

#include "shadercpu_profile.hpp"
#include "shadercpu_microarch.hpp"
#include "shadercpu_v7_lab.hpp"
#include "shadercpu_v7_game_kernels.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace shadercpu {

constexpr std::uint32_t kProfileFormatVersionV3 = 3;
constexpr std::size_t kNumSpecializedProfiles = 9;
constexpr std::size_t kMaxWinExperiments = 12;
constexpr std::size_t kMaxPerGameProfiles = 8;

enum class ProfileId : std::uint8_t {
    SingleThread = 0,
    MultiThread = 1,
    CacheBound = 2,
    MemoryBound = 3,
    Smt = 4,
    GamingMain = 5,
    GamingWorkers = 6,
    GamingStreaming = 7,
    GamingMixed = 8
};

inline const char* toString(ProfileId id) {
    switch (id) {
        case ProfileId::SingleThread:    return "SINGLE_THREAD";
        case ProfileId::MultiThread:     return "MULTI_THREAD";
        case ProfileId::CacheBound:      return "CACHE_BOUND";
        case ProfileId::MemoryBound:     return "MEMORY_BOUND";
        case ProfileId::Smt:             return "SMT";
        case ProfileId::GamingMain:      return "GAMING_MAIN";
        case ProfileId::GamingWorkers:   return "GAMING_WORKERS";
        case ProfileId::GamingStreaming: return "GAMING_STREAMING";
        case ProfileId::GamingMixed:     return "GAMING_MIXED";
        default:                         return "UNKNOWN";
    }
}

enum class ExperimentClass : std::uint8_t {
    Unverified = 0,
    Beneficial = 1,
    Neutral = 2,
    Harmful = 3,
    Unsupported = 4
};

inline const char* toString(ExperimentClass c) {
    switch (c) {
        case ExperimentClass::Beneficial:  return "BENEFICIAL";
        case ExperimentClass::Neutral:     return "NEUTRAL";
        case ExperimentClass::Harmful:     return "HARMFUL";
        case ExperimentClass::Unsupported: return "UNSUPPORTED";
        default:                           return "UNVERIFIED";
    }
}

#pragma pack(push, 1)
struct ProfileSlot {
    std::uint8_t profile_id = 0;
    std::uint8_t validated = 0;
    std::uint16_t confidence_pct = 0;
    MeasuredConfig winner_config{};
    BenchmarkMetrics winner_metrics{};
    MeasuredConfig alt_config{};
    BenchmarkMetrics alt_metrics{};
    double original_cpu_score = 0.0;      // preserved standalone CPU phase score
    double cross_validated_score = 0.0;   // re-evaluated inside Windows/mixed phase
    double relative_gain_vs_baseline = 0.0;
};

struct WindowsExperimentRecord {
    char name[32]{};
    std::uint8_t classification = static_cast<std::uint8_t>(ExperimentClass::Unverified);
    std::uint8_t reversible = 1;
    std::uint8_t applied_by_default = 0;
    std::uint8_t reserved = 0;
    double standalone_score = 0.0;
    double combined_score = 0.0;
    double delta_pct = 0.0;
};

struct PerGameProfile {
    char exe_name[48]{};
    std::uint8_t profile_id = static_cast<std::uint8_t>(ProfileId::GamingMixed);
    std::uint8_t use_timer_1ms = 1;
    std::uint8_t use_all_physical = 0;
    std::uint8_t reserved = 0;
};

struct WindowsEnvironmentInfo {
    char os_build[48]{};
    char power_scheme[48]{};
    std::uint64_t total_ram_mb = 0;
    std::uint64_t avail_ram_mb = 0;
    std::uint8_t memory_pressure_pct = 0;
    std::uint8_t timer_1ms_supported = 0;
    std::uint8_t game_mode_hint = 0;
    std::uint8_t reserved = 0;
    std::uint16_t bg_process_count = 0;
    std::uint16_t reserved2 = 0;
};

struct BinaryProfileV3 {
    char magic[4]{'S', 'H', 'C', 'P'};
    std::uint32_t format_version = kProfileFormatVersionV3;
    std::uint32_t payload_size = 0;
    std::uint32_t crc32_checksum = 0;

    std::uint64_t created_unix_utc = 0;
    std::uint32_t training_generation = 1;
    std::uint32_t budget_seconds = 600; // default 10 min unified budget (also 15/30 min)
    std::uint8_t passes_conservative_gate = 0;
    std::uint8_t cross_validated = 0;
    std::uint16_t num_profiles = kNumSpecializedProfiles;

    HardwareFingerprint hardware{};
    WindowsEnvironmentInfo windows_env{};
    CacheAndMemoryLabReport lab{};
    ExecutionUnitReport exec_units{};

    std::int32_t preferred_core_order[32]{};
    GameKernelReport game_kernels[kNumGameKernels]{};
    ProfileSlot profiles[kNumSpecializedProfiles]{};

    std::uint16_t num_win_experiments = 0;
    std::uint16_t num_per_game_profiles = 0;
    WindowsExperimentRecord win_experiments[kMaxWinExperiments]{};
    PerGameProfile per_game_profiles[kMaxPerGameProfiles]{};

    RestorePolicy restore_policy{};
    double overall_score = 0.0;
    double previous_best_score = 0.0;
    double relative_gain_vs_previous = 0.0;
};
#pragma pack(pop)

inline void initProfileV3(BinaryProfileV3& p) {
    p = BinaryProfileV3{};
    std::memcpy(p.magic, kProfileMagic, 4);
    p.format_version = kProfileFormatVersionV3;
    p.training_generation = 1;
    p.budget_seconds = 600;
    p.num_profiles = kNumSpecializedProfiles;
    for (int i = 0; i < 32; ++i) p.preferred_core_order[i] = -1;
    for (std::size_t i = 0; i < kNumSpecializedProfiles; ++i) {
        p.profiles[i].profile_id = static_cast<std::uint8_t>(i);
    }
    for (std::size_t i = 0; i < kNumGameKernels; ++i) {
        p.game_kernels[i].kernel_id = static_cast<std::uint8_t>(i);
    }
    p.restore_policy.allow_ideal_processor_hints = 1;
    p.restore_policy.allow_bg_memory_priority = 0;
    p.restore_policy.never_modify_msr = 1;
    p.restore_policy.never_patch_executables = 1;
    p.restore_policy.never_force_frequency = 1;
    p.restore_policy.never_disable_cores = 1;

    // Seed sensible default per-game executable mappings (user/auto can match)
    auto addGame = [&](const char* exe, ProfileId pid, bool t1ms, bool allPhys) {
        if (p.num_per_game_profiles >= kMaxPerGameProfiles) return;
        auto& g = p.per_game_profiles[p.num_per_game_profiles++];
        copyFixedString(g.exe_name, sizeof(g.exe_name), exe);
        g.profile_id = static_cast<std::uint8_t>(pid);
        g.use_timer_1ms = t1ms ? 1 : 0;
        g.use_all_physical = allPhys ? 1 : 0;
    };
    addGame("tlou-i.exe", ProfileId::GamingMixed, true, true);
    addGame("tlou-ii.exe", ProfileId::GamingMixed, true, true);
    addGame("cpuz_x64.exe", ProfileId::MultiThread, true, true);
    addGame("cpuz.exe", ProfileId::MultiThread, true, true);
}

inline std::uint32_t computeProfileV3Crc(const BinaryProfileV3& p) {
    const std::uint8_t* raw = reinterpret_cast<const std::uint8_t*>(&p);
    constexpr std::size_t kPayloadOffset = offsetof(BinaryProfileV3, created_unix_utc);
    return crc32(raw + kPayloadOffset, sizeof(BinaryProfileV3) - kPayloadOffset);
}

inline bool validateProfileV3(const BinaryProfileV3& p, std::string& error) {
    if (std::memcmp(p.magic, kProfileMagic, 4) != 0) {
        error = "invalid magic bytes (expected SHCP)";
        return false;
    }
    if (p.format_version != kProfileFormatVersionV3) {
        error = "unsupported profile version (expected SHCP v3)";
        return false;
    }
    constexpr std::uint32_t expectedPayload =
        static_cast<std::uint32_t>(sizeof(BinaryProfileV3) - offsetof(BinaryProfileV3, created_unix_utc));
    if (p.payload_size != expectedPayload) {
        error = "SHCP v3 payload size mismatch";
        return false;
    }
    if (computeProfileV3Crc(p) != p.crc32_checksum) {
        error = "SHCP v3 CRC32 checksum mismatch (corrupted or modified)";
        return false;
    }
    if (p.hardware.active_physical_cores == 0 ||
        p.hardware.active_logical_threads < p.hardware.active_physical_cores) {
        error = "invalid hardware topology in SHCP v3 profile";
        return false;
    }
    if (p.restore_policy.never_modify_msr != 1 ||
        p.restore_policy.never_patch_executables != 1 ||
        p.restore_policy.never_force_frequency != 1 ||
        p.restore_policy.never_disable_cores != 1) {
        error = "SHCP v3 profile violates mandatory safety invariants";
        return false;
    }
    error.clear();
    return true;
}

inline bool saveBinaryProfileV3(const std::string& path, BinaryProfileV3& p, std::string& error) {
    std::memcpy(p.magic, kProfileMagic, 4);
    p.format_version = kProfileFormatVersionV3;
    p.payload_size = static_cast<std::uint32_t>(
        sizeof(BinaryProfileV3) - offsetof(BinaryProfileV3, created_unix_utc));
    p.restore_policy.never_modify_msr = 1;
    p.restore_policy.never_patch_executables = 1;
    p.restore_policy.never_force_frequency = 1;
    p.restore_policy.never_disable_cores = 1;
    p.crc32_checksum = computeProfileV3Crc(p);
    if (!validateProfileV3(p, error)) return false;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "failed to open SHCP v3 profile for writing: " + path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(&p), sizeof(BinaryProfileV3));
    if (!out.good()) {
        error = "failed to write SHCP v3 profile";
        return false;
    }
    error.clear();
    return true;
}

inline bool loadBinaryProfileV3(const std::string& path, BinaryProfileV3& out, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "failed to open profile: " + path;
        return false;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff sz = in.tellg();
    in.seekg(0, std::ios::beg);
    if (sz != static_cast<std::streamoff>(sizeof(BinaryProfileV3))) {
        error = "profile size does not match SHCP v3 layout (re-run ShaderCPU v7.1 training)";
        return false;
    }
    in.read(reinterpret_cast<char*>(&out), sizeof(BinaryProfileV3));
    if (!in.good()) {
        error = "failed to read SHCP v3 profile";
        return false;
    }
    return validateProfileV3(out, error);
}

inline std::string formatProfileV3Report(const BinaryProfileV3& p) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    oss << "=== ShaderCPU v7.1 Full Deep Gaming Optimizer Profile (SHCP v3) ===\n";
    oss << "Format / CRC32      : SHCP v" << p.format_version << " (0x"
        << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
        << p.crc32_checksum << std::dec << std::setfill(' ') << ")\n";
    oss << "Generation / Budget : #" << p.training_generation << " (" << p.budget_seconds << " s)\n";
    oss << "Conservative Gate   : " << (p.passes_conservative_gate ? "PASS" : "HOLD (baseline safe)") << "\n";
    oss << "Cross-Validation    : " << (p.cross_validated ? "VERIFIED" : "PARTIAL") << "\n";

    oss << "\n[Hardware Fingerprint]\n";
    oss << "CPU Brand           : " << p.hardware.cpu_brand << "\n";
    oss << "CPUID Family/Model  : " << p.hardware.cpu_family << " / 0x"
        << std::hex << std::uppercase << p.hardware.cpu_model << std::dec << "\n";
    oss << "Active Cores/Threads: " << p.hardware.active_physical_cores << "C / "
        << p.hardware.active_logical_threads << "T | SMT: "
        << toString(static_cast<SmtState>(p.hardware.smt_state))
        << " | NUMA: " << static_cast<int>(p.hardware.numa_nodes) << "\n";
    oss << "Cache Hierarchy     : L1d " << p.hardware.l1d_kb << " KB | L2 "
        << p.hardware.l2_kb << " KB | L3 " << p.hardware.l3_mb << " MB | Line "
        << static_cast<int>(p.hardware.cache_line_bytes) << " B\n";
    oss << "Broadwell-EP 10-22C : " << (p.hardware.broadwell_ep_eligible ? "ELIGIBLE" : "GENERIC") << "\n";

    oss << "\n[Cache, RAM, Contention & Communication Lab]\n";
    oss << "Latency (ns)        : L1d " << p.lab.l1_ns << " | L2 " << p.lab.l2_ns
        << " | L3 " << p.lab.l3_ns << " | DRAM-R " << p.lab.dram_read_ns
        << " | DRAM-W " << p.lab.dram_write_ns << " | TLB " << p.lab.tlb_ratio << "x\n";
    oss << "Bandwidth (GB/s)    : L1 " << p.lab.l1_bw_gbps << " | L2 " << p.lab.l2_bw_gbps
        << " | L3 " << p.lab.l3_bw_gbps << " | RAM-R " << p.lab.dram_read_bw_gbps
        << " | RAM-W " << p.lab.dram_write_bw_gbps << " | Rand " << p.lab.dram_rand_bw_gbps << "\n";
    oss << "Contention & Sync   : L3-Contention " << p.lab.l3_contention_ratio
        << "x | PingPong " << p.lab.core_pingpong_ns << " ns | FalseShare "
        << p.lab.false_sharing_ns << " ns vs Padded " << p.lab.padded_sharing_ns
        << " ns (" << p.lab.false_sharing_penalty << "x) | Barrier " << p.lab.barrier_sync_us << " us\n";

    oss << "\n[Execution Units (Mops/s)]\n";
    oss << "INT " << p.exec_units.int_mops << " | INT-Dep " << p.exec_units.int_dep_mops
        << " | FP " << p.exec_units.fp_scalar_mops
        << " | SSE" << (p.exec_units.sse_native ? "(native)" : "(scalar)") << " " << p.exec_units.sse_mops
        << " | AVX2" << (p.exec_units.avx2_native ? "(native)" : "(scalar)") << " " << p.exec_units.avx2_mops
        << " | FMA" << (p.exec_units.fma_native ? "(native)" : "(scalar)") << " " << p.exec_units.fma_mops << "\n";

    oss << "Core Boost Ranking  : ";
    bool first = true;
    for (int i = 0; i < 32 && p.preferred_core_order[i] >= 0; ++i) {
        if (!first) oss << " > ";
        oss << "C" << p.preferred_core_order[i];
        first = false;
    }
    oss << "\n";

    oss << "\n[9 Dedicated AAA Game-Pattern Kernels]\n";
    oss << std::left << std::setw(18) << "Kernel"
        << std::setw(8) << "Workers"
        << std::right << std::setw(12) << "Mops/s"
        << std::setw(10) << "p50(us)"
        << std::setw(10) << "p95(us)"
        << std::setw(10) << "p99(us)"
        << std::setw(10) << "Jitter" << "\n";
    for (std::size_t i = 0; i < kNumGameKernels; ++i) {
        const auto& k = p.game_kernels[i];
        oss << std::left << std::setw(18) << toString(static_cast<GameKernelId>(k.kernel_id))
            << std::setw(8) << k.workers_used
            << std::right << std::setw(12) << k.throughput_mops
            << std::setw(10) << k.p50_us
            << std::setw(10) << k.p95_us
            << std::setw(10) << k.p99_us
            << std::setw(10) << k.jitter_us << "\n";
    }

    oss << "\n[9 Specialized Profiles (Winner + Runner-Up + Cross-Validation)]\n";
    oss << std::left << std::setw(18) << "Profile"
        << std::setw(7) << "WinW"
        << std::setw(21) << "Scheduler"
        << std::setw(8) << "TileKB"
        << std::right << std::setw(10) << "OrigSc"
        << std::setw(10) << "CVSc"
        << std::setw(8) << "Conf%"
        << std::setw(7) << "AltW" << "\n";
    for (std::size_t i = 0; i < kNumSpecializedProfiles; ++i) {
        const auto& s = p.profiles[i];
        oss << std::left << std::setw(18) << toString(static_cast<ProfileId>(s.profile_id))
            << std::setw(7) << s.winner_config.worker_count
            << std::setw(21) << toString(static_cast<SchedulerMode>(s.winner_config.scheduler_mode))
            << std::setw(8) << s.winner_config.tile_kb
            << std::right << std::setw(10) << s.original_cpu_score
            << std::setw(10) << s.cross_validated_score
            << std::setw(8) << s.confidence_pct
            << std::setw(7) << s.alt_config.worker_count << "\n";
    }

    oss << "\n[Windows Environment & Adaptive Experiments]\n";
    oss << "OS / Power          : " << p.windows_env.os_build << " | " << p.windows_env.power_scheme << "\n";
    oss << "RAM Total / Avail   : " << p.windows_env.total_ram_mb << " MB / " << p.windows_env.avail_ram_mb
        << " MB (pressure " << static_cast<int>(p.windows_env.memory_pressure_pct) << "%)\n";
    for (std::uint16_t i = 0; i < p.num_win_experiments && i < kMaxWinExperiments; ++i) {
        const auto& e = p.win_experiments[i];
        oss << "- " << std::left << std::setw(26) << e.name
            << std::setw(13) << toString(static_cast<ExperimentClass>(e.classification))
            << " delta=" << std::right << std::setw(7) << e.delta_pct << "%"
            << " | apply=" << (e.applied_by_default ? "YES" : "NO")
            << " | reversible=" << (e.reversible ? "YES" : "NO") << "\n";
    }

    oss << "\n[Safety & Restore Invariants]\n";
    oss << "No MSR writes | No EXE patching | No forced clocks | No disabled cores/SMT | Local-only\n";
    oss << "Synthetic note: lab/kernel metrics characterize CPU & OS behavior; validate real FPS & 1% lows in-game.\n";
    return oss.str();
}

} // namespace shadercpu

#endif
