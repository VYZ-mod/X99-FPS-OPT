#ifndef SHADERCPU_PROFILE_HPP
#define SHADERCPU_PROFILE_HPP

#include "rb_x99_v4.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace shadercpu {

constexpr char kProfileMagic[4] = {'S', 'H', 'C', 'P'};
constexpr std::uint32_t kProfileFormatVersion = 1;
constexpr const char* kDefaultProfileFilename = "X99_OPT_PROFILE.bin";
constexpr const char* kDefaultReportFilename = "X99_OPT_PROFILE_report.txt";

enum class SmtState : std::uint8_t {
    Off = 0,
    On = 1,
    Mixed = 2,
    Unknown = 3
};

enum class SchedulerMode : std::uint8_t {
    StaticContiguous = 0,
    WorkStealingDeque = 1,
    ClusterLocalSteal = 2
};

inline const char* toString(SmtState s) {
    switch (s) {
        case SmtState::Off: return "OFF";
        case SmtState::On: return "ON";
        case SmtState::Mixed: return "MIXED";
        default: return "UNKNOWN";
    }
}

inline const char* toString(SchedulerMode m) {
    switch (m) {
        case SchedulerMode::StaticContiguous: return "STATIC_CONTIGUOUS";
        case SchedulerMode::WorkStealingDeque: return "WORK_STEALING_DEQUE";
        case SchedulerMode::ClusterLocalSteal: return "CLUSTER_LOCAL_STEAL";
        default: return "UNKNOWN";
    }
}

/* Standard IEEE 802.3 CRC32 (1 KB L1D-resident 64B-aligned LUT).
   Replaces 8-step serial bitwise loop per byte with 1 table lookup per byte
   while preserving 100% bit-identical CRC32 output for SHCP v3/v4/v5 profiles. */
inline const std::uint32_t* crc32Table() noexcept {
    struct alignas(64) Table { std::uint32_t e[256]; };
    static const Table kTbl = []() noexcept {
        Table t{};
        for (std::uint32_t i = 0; i < 256u; ++i) {
            std::uint32_t c = i;
            for (int b = 0; b < 8; ++b) {
                const std::uint32_t mask = 0u - (c & 1u);
                c = (c >> 1) ^ (0xEDB88320u & mask);
            }
            t.e[i] = c;
        }
        return t;
    }();
    return kTbl.e;
}

inline std::uint32_t crc32(const std::uint8_t* data, std::size_t len) noexcept {
    const std::uint32_t* tbl = crc32Table();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc = tbl[(crc ^ static_cast<std::uint32_t>(data[i])) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

#pragma pack(push, 1)
struct HardwareFingerprint {
    char cpu_brand[64]{};
    std::uint16_t cpu_family = 0;
    std::uint16_t cpu_model = 0;
    std::uint16_t active_physical_cores = 0;
    std::uint16_t active_logical_threads = 0;
    std::uint8_t smt_state = static_cast<std::uint8_t>(SmtState::Unknown);
    std::uint8_t numa_nodes = 1;
    std::uint8_t cache_line_bytes = 64;
    std::uint8_t broadwell_ep_eligible = 0;
    std::uint32_t l1d_kb = 32;
    std::uint32_t l2_kb = 256;
    std::uint32_t l3_mb = 0;
    char os_tag[32]{};
};

struct MeasuredConfig {
    std::uint16_t worker_count = 1;
    std::uint8_t use_smt_threads = 0;
    std::uint8_t scheduler_mode = static_cast<std::uint8_t>(SchedulerMode::WorkStealingDeque);
    std::uint32_t tile_kb = 256;
    std::uint16_t steal_batch = 1;
    std::uint16_t align_bytes = 64;
    std::uint32_t reserved = 0;
};

struct BenchmarkMetrics {
    double throughput_mops = 0.0;
    double latency_p50_us = 0.0;
    double latency_p95_us = 0.0;
    double latency_p99_us = 0.0;
    double mad_us = 0.0;
    double efficiency_score = 0.0;
    double composite_score = 0.0;
    std::uint32_t repetitions = 0;
    std::uint32_t reserved = 0;
};

struct RestorePolicy {
    std::uint8_t allow_ideal_processor_hints = 1;
    std::uint8_t allow_bg_memory_priority = 0;
    std::uint8_t never_modify_msr = 1;
    std::uint8_t never_patch_executables = 1;
    std::uint8_t never_force_frequency = 1;
    std::uint8_t never_disable_cores = 1;
    std::uint16_t original_process_priority_class = 0;
    std::uint32_t restore_flags = 0;
};

struct BinaryProfile {
    char magic[4]{'S', 'H', 'C', 'P'};
    std::uint32_t format_version = kProfileFormatVersion;
    std::uint32_t payload_size = 0;
    std::uint32_t crc32_checksum = 0;

    std::uint64_t created_unix_utc = 0;
    std::uint32_t training_generation = 1;
    std::uint8_t passes_conservative_gate = 0;
    std::uint8_t has_pairlat_matrix = 0;
    std::uint16_t pairlat_core_count = 0;

    HardwareFingerprint hardware{};
    MeasuredConfig best_config{};
    BenchmarkMetrics best_metrics{};
    MeasuredConfig baseline_config{};
    BenchmarkMetrics baseline_metrics{};
    RestorePolicy restore_policy{};

    double previous_best_score = 0.0;
    double relative_gain_vs_baseline = 0.0;
    double relative_gain_vs_previous = 0.0;
    std::int32_t preferred_core_order[32]{}; // -1 when unused
};
#pragma pack(pop)

inline void copyFixedString(char* dst, std::size_t dstSize, const std::string& src) {
    if (!dst || dstSize == 0) return;
    std::memset(dst, 0, dstSize);
    const std::size_t n = std::min(dstSize - 1, src.size());
    std::memcpy(dst, src.data(), n);
}

inline void initPreferredCoreOrder(BinaryProfile& p) {
    for (int i = 0; i < 32; ++i) p.preferred_core_order[i] = -1;
}

inline std::uint32_t computeProfileCrc(const BinaryProfile& p) {
    const std::uint8_t* raw = reinterpret_cast<const std::uint8_t*>(&p);
    constexpr std::size_t kPayloadOffset = offsetof(BinaryProfile, created_unix_utc);
    return crc32(raw + kPayloadOffset, sizeof(BinaryProfile) - kPayloadOffset);
}

inline bool hardwareMatches(const HardwareFingerprint& a, const HardwareFingerprint& b, std::string& reason) {
    if (std::strncmp(a.cpu_brand, b.cpu_brand, sizeof(a.cpu_brand)) != 0) {
        reason = "CPU brand string changed";
        return false;
    }
    if (a.cpu_family != b.cpu_family || a.cpu_model != b.cpu_model) {
        reason = "CPUID family/model changed";
        return false;
    }
    if (a.active_physical_cores != b.active_physical_cores ||
        a.active_logical_threads != b.active_logical_threads) {
        reason = "Active physical core or logical thread count changed (BIOS/SMT change)";
        return false;
    }
    if (a.smt_state != b.smt_state || a.numa_nodes != b.numa_nodes) {
        reason = "SMT state or NUMA node topology changed";
        return false;
    }
    if (a.l3_mb != b.l3_mb) {
        reason = "Reported L3 cache size changed";
        return false;
    }
    reason.clear();
    return true;
}

inline bool validateProfile(const BinaryProfile& p, std::string& error) {
    if (std::memcmp(p.magic, kProfileMagic, 4) != 0) {
        error = "invalid profile magic bytes (expected SHCP)";
        return false;
    }
    if (p.format_version != kProfileFormatVersion) {
        error = "unsupported profile format version";
        return false;
    }
    constexpr std::uint32_t expectedPayload =
        static_cast<std::uint32_t>(sizeof(BinaryProfile) - offsetof(BinaryProfile, created_unix_utc));
    if (p.payload_size != expectedPayload) {
        error = "profile payload size mismatch";
        return false;
    }
    const std::uint32_t actualCrc = computeProfileCrc(p);
    if (actualCrc != p.crc32_checksum) {
        error = "profile CRC32 checksum mismatch (file corrupted or modified)";
        return false;
    }
    if (p.hardware.active_physical_cores == 0 ||
        p.hardware.active_logical_threads < p.hardware.active_physical_cores) {
        error = "invalid hardware topology stored in profile";
        return false;
    }
    if (p.best_config.worker_count == 0 ||
        p.best_config.worker_count > p.hardware.active_logical_threads * 2) {
        error = "invalid worker count in profile";
        return false;
    }
    if (p.best_config.scheduler_mode > static_cast<std::uint8_t>(SchedulerMode::ClusterLocalSteal)) {
        error = "invalid scheduler mode in profile";
        return false;
    }
    if (p.restore_policy.never_modify_msr != 1 ||
        p.restore_policy.never_patch_executables != 1 ||
        p.restore_policy.never_force_frequency != 1 ||
        p.restore_policy.never_disable_cores != 1) {
        error = "profile violates mandatory safety invariants";
        return false;
    }
    if (!std::isfinite(p.best_metrics.composite_score) ||
        !std::isfinite(p.baseline_metrics.composite_score)) {
        error = "non-finite benchmark metric in profile";
        return false;
    }
    error.clear();
    return true;
}

inline bool saveBinaryProfile(const std::string& path, BinaryProfile& p, std::string& error) {
    std::memcpy(p.magic, kProfileMagic, 4);
    p.format_version = kProfileFormatVersion;
    p.payload_size = static_cast<std::uint32_t>(
        sizeof(BinaryProfile) - offsetof(BinaryProfile, created_unix_utc));
    p.restore_policy.never_modify_msr = 1;
    p.restore_policy.never_patch_executables = 1;
    p.restore_policy.never_force_frequency = 1;
    p.restore_policy.never_disable_cores = 1;
    p.crc32_checksum = computeProfileCrc(p);

    if (!validateProfile(p, error)) return false;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "failed to open profile path for writing: " + path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(&p), sizeof(BinaryProfile));
    if (!out.good()) {
        error = "failed to write binary profile data";
        return false;
    }
    error.clear();
    return true;
}

inline bool loadBinaryProfile(const std::string& path, BinaryProfile& out, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "failed to open profile path for reading: " + path;
        return false;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff sz = in.tellg();
    in.seekg(0, std::ios::beg);
    if (sz != static_cast<std::streamoff>(sizeof(BinaryProfile))) {
        error = "profile file size does not match SHCP v1 layout";
        return false;
    }
    in.read(reinterpret_cast<char*>(&out), sizeof(BinaryProfile));
    if (!in.good()) {
        error = "failed to read binary profile data";
        return false;
    }
    return validateProfile(out, error);
}

inline std::string formatProfileSummary(const BinaryProfile& p) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3);
    oss << "=== ShaderCPU Optimization Profile (X99_OPT_PROFILE.bin) ===\n";
    oss << "Format Version      : SHCP v" << p.format_version << " (CRC32: 0x"
        << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
        << p.crc32_checksum << std::dec << std::setfill(' ') << ")\n";
    oss << "Training Generation : #" << p.training_generation << "\n";
    oss << "Conservative Gate   : " << (p.passes_conservative_gate ? "PASS" : "HOLD (baseline kept/marginal)") << "\n";
    oss << "\n[Hardware Fingerprint]\n";
    oss << "CPU Brand           : " << p.hardware.cpu_brand << "\n";
    oss << "CPUID Family/Model  : " << p.hardware.cpu_family << " / 0x"
        << std::hex << std::uppercase << p.hardware.cpu_model << std::dec << "\n";
    oss << "Active Cores/Threads: " << p.hardware.active_physical_cores << "C / "
        << p.hardware.active_logical_threads << "T\n";
    oss << "SMT State           : " << toString(static_cast<SmtState>(p.hardware.smt_state)) << "\n";
    oss << "NUMA Nodes          : " << static_cast<int>(p.hardware.numa_nodes) << "\n";
    oss << "Cache Hierarchy     : L1d " << p.hardware.l1d_kb << " KB | L2 "
        << p.hardware.l2_kb << " KB | L3 " << p.hardware.l3_mb << " MB | Line "
        << static_cast<int>(p.hardware.cache_line_bytes) << " B\n";
    oss << "Broadwell-EP 10-22C : " << (p.hardware.broadwell_ep_eligible ? "ELIGIBLE" : "GENERIC/NON-E5V4") << "\n";
    oss << "OS Tag              : " << p.hardware.os_tag << "\n";

    oss << "\n[Winning Engine Configuration]\n";
    oss << "Workers             : " << p.best_config.worker_count
        << (p.best_config.use_smt_threads ? " (SMT logical threads allowed)" : " (physical-core budget)") << "\n";
    oss << "Scheduler Mode      : " << toString(static_cast<SchedulerMode>(p.best_config.scheduler_mode)) << "\n";
    oss << "Tile Size           : " << p.best_config.tile_kb << " KB\n";
    oss << "Steal Batch         : " << p.best_config.steal_batch << "\n";
    oss << "Pool Alignment      : " << p.best_config.align_bytes << " bytes\n";

    oss << "\n[Measured Metrics (Winner vs Baseline)]\n";
    oss << "Throughput (Mops/s) : " << p.best_metrics.throughput_mops
        << " vs " << p.baseline_metrics.throughput_mops << "\n";
    oss << "Latency p50 (us)    : " << p.best_metrics.latency_p50_us
        << " vs " << p.baseline_metrics.latency_p50_us << "\n";
    oss << "Latency p99 (us)    : " << p.best_metrics.latency_p99_us
        << " vs " << p.baseline_metrics.latency_p99_us << "\n";
    oss << "Jitter MAD (us)     : " << p.best_metrics.mad_us
        << " vs " << p.baseline_metrics.mad_us << "\n";
    oss << "Composite Score     : " << p.best_metrics.composite_score
        << " vs " << p.baseline_metrics.composite_score << "\n";
    oss << "Gain vs Baseline    : " << (p.relative_gain_vs_baseline * 100.0) << "%\n";
    if (p.training_generation > 1 && p.previous_best_score > 0.0) {
        oss << "Gain vs Previous    : " << (p.relative_gain_vs_previous * 100.0) << "%\n";
    }

    oss << "\n[Safety & Restore Policy]\n";
    oss << "Reversible Ideal-CPU Hints : " << (p.restore_policy.allow_ideal_processor_hints ? "ALLOWED" : "OFF") << "\n";
    oss << "BG Memory Priority Lease   : " << (p.restore_policy.allow_bg_memory_priority ? "ALLOWED" : "OFF (opt-in)") << "\n";
    oss << "No MSR writes / No patching / No forced clocks / No disabled cores : ENFORCED\n";
    return oss.str();
}

} // namespace shadercpu

#endif
