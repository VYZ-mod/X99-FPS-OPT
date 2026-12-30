#ifndef SHADERCPU_V76_DISPATCH_HPP
#define SHADERCPU_V76_DISPATCH_HPP

// ShaderCPU V7.6 REAL — CPU Shader Engine & SHCP v5 Intelligent Dispatch Accelerator.
// Turns the trained .bin from a passive report into an O(1) decision & dispatch accelerator:
//   - Pre-compiled compact DispatchPlanTable (indexed directly by KernelClass, zero runtime heuristic search).
//   - Declarative Pipeline Bytecode (data plan ONLY — ZERO arbitrary executable machine code!).
//   - Real GPU-inspired CPU primitives: Reduction, Inclusive Prefix Sum (Scan), L1/L2 Tiled Transform.
//   - Real Game Behavior Classifier from observed thread CPU-time deltas (never invents FPS from CPU%!).
//   - Staleness & hardware/ISA fingerprint validation (rejects mismatched/corrupted .bin cleanly).

#include "shadercpu_arch_style.hpp"
#include "shadercpu_v75_isa.hpp"
#include "shadercpu_v75_kernels.hpp"
#include "shadercpu_v75_observer.hpp"
#include "shadercpu_v75_profiles.hpp"
#include "shadercpu_v75_pool.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#    include <immintrin.h>
#  elif !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <xmmintrin.h>
#  endif
#endif

namespace shadercpu {
namespace v76 {

constexpr char kShcpV5Magic[4] = {'S', 'H', 'C', 'P'};
constexpr std::uint32_t kShcpV5Version = 5u;
constexpr std::size_t kMaxBytecodeOps = 16;

// Declarative pipeline opcodes (strictly safe data instructions — never native shellcode)
enum class PipelineOp : std::uint8_t {
    OP_NOP          = 0,
    OP_CHECK_ISA    = 1,  // arg0 = required IsaTarget
    OP_SET_KERNEL   = 2,  // arg0 = KernelClass
    OP_SET_WORKERS  = 3,  // arg16 = workgroup / worker count
    OP_SET_TILE_KB  = 4,  // arg16 = L1/L2 blocking tile size in KB
    OP_SET_BATCH    = 5,  // arg16 = work-stealing batch grain
    OP_SET_SCHED    = 6,  // arg0 = SchedStrategy
    OP_SET_ALIGN64  = 7,  // arg0 = 1/0
    OP_EMIT_HINT    = 8,  // arg0 = 1 if validated_independent && Promote
    OP_END          = 255
};

enum class GameWorkloadKind : std::uint8_t {
    Idle              = 0,
    SingleThreadBound = 1,  // Top-1 thread accounts for >= 55% of active CPU time
    MixedBound        = 2,  // Top-2..4 threads share dominant work
    ParallelBound     = 3   // Work spread across >= 5 active threads
};

inline const char* gameWorkloadKindName(GameWorkloadKind k) {
    switch (k) {
    case GameWorkloadKind::Idle:              return "IDLE";
    case GameWorkloadKind::SingleThreadBound: return "SINGLE_THREAD_BOUND";
    case GameWorkloadKind::MixedBound:        return "MIXED_BOUND";
    case GameWorkloadKind::ParallelBound:     return "PARALLEL_BOUND";
    }
    return "UNKNOWN";
}

#pragma pack(push, 1)
struct PipelineInstruction {
    std::uint8_t op = 0;      // PipelineOp
    std::uint8_t arg0 = 0;
    std::uint16_t arg16 = 0;
};

// Pre-calibrated O(1) dispatch table entry for one workload class
struct ShaderDispatchEntry {
    std::uint8_t kernel_class = 0;       // KernelClass
    std::uint8_t target_isa = 0;         // Safe IsaTarget
    std::uint8_t strategy = 0;           // SchedStrategy
    std::uint8_t alt_strategy = 0;       // Non-duplicate fallback strategy
    std::uint8_t promoted = 0;           // 1 only if independent hold-out passed
    std::uint8_t align64 = 1;
    std::uint16_t workers = 1;
    std::uint16_t tile_kb = 64;
    std::uint16_t batch_size = 16;
    float uncertainty_hw_pct = 100.0f;   // Lower is better (NOT a probability)
    float delta_vs_baseline_pct = 0.0f;
};

struct DispatchPlanHeaderV5 {
    char magic[4]{'S', 'H', 'C', 'P'};
    std::uint32_t version = kShcpV5Version;
    std::uint32_t payload_size = 0;
    std::uint32_t crc32 = 0;             // Corruption check (not cryptographic auth)
};

struct DispatchPlanV5 {
    DispatchPlanHeaderV5 header{};
    std::uint32_t source_generation = 0;
    std::uint64_t compiled_unix_utc = 0;
    std::uint16_t cpu_family = 0;
    std::uint16_t cpu_model = 0;
    std::uint16_t active_physical_cores = 0;
    std::uint16_t active_logical_threads = 0;
    std::uint32_t l3_mb = 0;
    std::uint32_t isa_flags_mask = 0;
    std::uint8_t dram_exceeds_llc = 0;
    std::uint8_t migrated_from_v4 = 0;
    std::uint8_t num_entries = static_cast<std::uint8_t>(v75::kNumKernelClasses);
    std::uint8_t num_bytecode_ops = 0;
    ShaderDispatchEntry entries[v75::kNumKernelClasses]{};
    PipelineInstruction bytecode[kMaxBytecodeOps]{};
    char summary[96]{};
};
#pragma pack(pop)

inline std::uint32_t computePlanCrc32V5(const DispatchPlanV5& p) {
    const std::uint8_t* ptr = reinterpret_cast<const std::uint8_t*>(&p) + sizeof(DispatchPlanHeaderV5);
    const std::size_t len = sizeof(DispatchPlanV5) - sizeof(DispatchPlanHeaderV5);
    return shadercpu::crc32(ptr, len);
}

// Compile an O(1) DispatchPlanV5 from a validated SHCP v4 profile + live ISA capabilities.
inline DispatchPlanV5 compileDispatchPlanV5(const v75::BinaryProfileV4& p4,
                                            const v75::IsaCapabilities& liveIsa) {
    DispatchPlanV5 plan{};
    std::memcpy(plan.header.magic, kShcpV5Magic, 4);
    plan.header.version = kShcpV5Version;
    plan.header.payload_size = static_cast<std::uint32_t>(sizeof(DispatchPlanV5) - sizeof(DispatchPlanHeaderV5));

    plan.source_generation = p4.training_generation;
    plan.compiled_unix_utc = p4.created_unix_time;
    plan.cpu_family = p4.hardware.cpu_family;
    plan.cpu_model = p4.hardware.cpu_model;
    plan.active_physical_cores = p4.hardware.active_physical_cores;
    plan.active_logical_threads = p4.hardware.active_logical_threads;
    plan.l3_mb = p4.hardware.l3_mb;
    plan.isa_flags_mask = liveIsa.flags_mask;
    plan.dram_exceeds_llc = p4.lab_meta.dram_exceeds_llc;
    plan.migrated_from_v4 = 0;
    plan.num_entries = static_cast<std::uint8_t>(v75::kNumKernelClasses);

    int promoted = 0;
    for (std::size_t k = 0; k < v75::kNumKernelClasses; ++k) {
        const auto& kp = p4.kernels[k];
        auto& e = plan.entries[k];
        e.kernel_class = static_cast<std::uint8_t>(k);
        // Clamp ISA target to live CPU + OS support so incompatible code is NEVER dispatched
        const auto safeIsa = v75::selectSafeTarget(static_cast<v75::IsaTarget>(kp.used_target), liveIsa);
        e.target_isa = static_cast<std::uint8_t>(safeIsa);
        e.strategy = kp.used_strategy;
        e.alt_strategy = kp.alt_strategy;
        e.promoted = (kp.validated_independent != 0 &&
                      kp.verdict == static_cast<std::uint8_t>(v75::PromotionVerdict::Promote)) ? 1u : 0u;
        e.align64 = kp.align64;
        e.workers = std::max<std::uint16_t>(1, kp.winner_workers);
        e.tile_kb = std::max<std::uint16_t>(16, kp.winner_tile_kb);
        e.batch_size = std::max<std::uint16_t>(1, kp.winner_batch);
        e.uncertainty_hw_pct = static_cast<float>(kp.holdout_stats.uncertainty_hw_pct);
        e.delta_vs_baseline_pct = static_cast<float>(kp.delta_vs_baseline_pct);
        if (e.promoted) ++promoted;
    }

    // Emit declarative bytecode for the MixedWorkload primary pipeline
    const auto& mx = plan.entries[static_cast<std::size_t>(v75::KernelClass::MixedWorkload)];
    std::uint8_t pc = 0;
    auto emit = [&](PipelineOp op, std::uint8_t a0, std::uint16_t a16) {
        if (pc < kMaxBytecodeOps) {
            plan.bytecode[pc].op = static_cast<std::uint8_t>(op);
            plan.bytecode[pc].arg0 = a0;
            plan.bytecode[pc].arg16 = a16;
            ++pc;
        }
    };
    emit(PipelineOp::OP_CHECK_ISA,   mx.target_isa, 0);
    emit(PipelineOp::OP_SET_KERNEL,  mx.kernel_class, 0);
    emit(PipelineOp::OP_SET_WORKERS, 0, mx.workers);
    emit(PipelineOp::OP_SET_TILE_KB, 0, mx.tile_kb);
    emit(PipelineOp::OP_SET_BATCH,   0, mx.batch_size);
    emit(PipelineOp::OP_SET_SCHED,   mx.strategy, 0);
    emit(PipelineOp::OP_SET_ALIGN64, mx.align64, 0);
    emit(PipelineOp::OP_EMIT_HINT,   mx.promoted, 0);
    emit(PipelineOp::OP_END,         0, 0);
    plan.num_bytecode_ops = pc;

    const std::string sum = "SHCP-v5 | gen=" + std::to_string(plan.source_generation) +
                            " | promoted=" + std::to_string(promoted) + "/" +
                            std::to_string(v75::kNumKernelClasses) +
                            " | " + v75::formatIsaSummary(liveIsa);
    std::strncpy(plan.summary, sum.c_str(), sizeof(plan.summary) - 1);
    plan.header.crc32 = computePlanCrc32V5(plan);
    return plan;
}

// Execute declarative bytecode to materialize a KernelConfig in O(num_ops) with zero allocations.
inline v75::KernelConfig executePipelineBytecode(const DispatchPlanV5& plan,
                                                 const v75::IsaCapabilities& liveIsa,
                                                 bool* outPromoted = nullptr) {
    v75::KernelConfig cfg{};
    bool promoted = false;
    for (std::uint8_t i = 0; i < plan.num_bytecode_ops && i < kMaxBytecodeOps; ++i) {
        const auto& ins = plan.bytecode[i];
        switch (static_cast<PipelineOp>(ins.op)) {
        case PipelineOp::OP_CHECK_ISA:
            cfg.target = v75::selectSafeTarget(static_cast<v75::IsaTarget>(ins.arg0), liveIsa);
            break;
        case PipelineOp::OP_SET_WORKERS:
            cfg.workers = std::max<std::size_t>(1, ins.arg16);
            break;
        case PipelineOp::OP_SET_TILE_KB:
            cfg.tile_kb = std::max<std::size_t>(16, ins.arg16);
            break;
        case PipelineOp::OP_SET_BATCH:
            cfg.batch_size = std::max<std::size_t>(1, ins.arg16);
            break;
        case PipelineOp::OP_SET_SCHED:
            cfg.strategy = static_cast<v75::SchedStrategy>(ins.arg0);
            break;
        case PipelineOp::OP_SET_ALIGN64:
            cfg.align64 = (ins.arg0 != 0);
            break;
        case PipelineOp::OP_EMIT_HINT:
            promoted = (ins.arg0 != 0);
            break;
        case PipelineOp::OP_END:
            if (outPromoted) *outPromoted = promoted;
            return cfg;
        default:
            break;
        }
    }
    if (outPromoted) *outPromoted = promoted;
    return cfg;
}

// O(1) lookup from the pre-compiled dispatch table
inline const ShaderDispatchEntry& lookupDispatch(const DispatchPlanV5& plan, v75::KernelClass kc) {
    const std::size_t idx = std::min<std::size_t>(static_cast<std::size_t>(kc), v75::kNumKernelClasses - 1);
    return plan.entries[idx];
}

inline bool saveDispatchPlanV5(const std::string& path, DispatchPlanV5 plan, std::string& err) {
    std::memcpy(plan.header.magic, kShcpV5Magic, 4);
    plan.header.version = kShcpV5Version;
    plan.header.payload_size = static_cast<std::uint32_t>(sizeof(DispatchPlanV5) - sizeof(DispatchPlanHeaderV5));
    plan.header.crc32 = computePlanCrc32V5(plan);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { err = "Cannot open temp SHCP v5 file: " + tmp; return false; }
        out.write(reinterpret_cast<const char*>(&plan), static_cast<std::streamsize>(sizeof(DispatchPlanV5)));
        if (!out.good()) { err = "Write error saving SHCP v5: " + tmp; return false; }
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        err = "Failed to rename temp SHCP v5 file into place: " + path;
        return false;
    }
    return true;
}

inline bool loadDispatchPlanV5(const std::string& path, DispatchPlanV5& out, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { err = "Cannot open SHCP v5 file: " + path; return false; }
    in.seekg(0, std::ios::end);
    const std::streamoff sz = in.tellg();
    in.seekg(0, std::ios::beg);
    if (sz != static_cast<std::streamoff>(sizeof(DispatchPlanV5))) {
        err = "Unexpected SHCP v5 size.";
        return false;
    }
    DispatchPlanV5 tmp{};
    in.read(reinterpret_cast<char*>(&tmp), static_cast<std::streamsize>(sizeof(DispatchPlanV5)));
    if (!in.good()) { err = "Read error loading SHCP v5."; return false; }
    if (std::memcmp(tmp.header.magic, kShcpV5Magic, 4) != 0 || tmp.header.version != kShcpV5Version) {
        err = "Invalid SHCP v5 header/version.";
        return false;
    }
    if (tmp.header.crc32 != computePlanCrc32V5(tmp)) {
        err = "CRC32 mismatch in SHCP v5 (corrupted file).";
        return false;
    }
    out = tmp;
    return true;
}

// Verify that a loaded SHCP v5 plan matches live CPU topology & ISA before accelerating decisions.
inline bool isPlanCompatibleWithHardware(const DispatchPlanV5& plan,
                                         std::uint16_t liveFamily,
                                         std::uint16_t liveModel,
                                         std::uint16_t livePhysCores,
                                         const v75::IsaCapabilities& liveIsa,
                                         std::string* outReason = nullptr) {
    if (plan.cpu_family != liveFamily || plan.cpu_model != liveModel) {
        if (outReason) *outReason = "cpu_family_or_model_mismatch";
        return false;
    }
    if (plan.active_physical_cores != livePhysCores) {
        if (outReason) *outReason = "physical_core_count_changed";
        return false;
    }
    if ((plan.isa_flags_mask & liveIsa.flags_mask) != plan.isa_flags_mask) {
        if (outReason) *outReason = "live_isa_missing_required_features";
        return false;
    }
    return true;
}

// Game Behavior Engine: classifies workload balance from real OS thread CPU-time deltas.
// Never invents FPS from CPU utilization!
inline GameWorkloadKind classifyGameThreads(const std::vector<double>& threadCpuDeltasDesc) {
    double total = 0.0;
    std::size_t active = 0;
    for (double d : threadCpuDeltasDesc) {
        if (d > 1e-6) {
            total += d;
            ++active;
        }
    }
    if (active == 0 || total <= 1e-6) return GameWorkloadKind::Idle;
    const double top1Share = threadCpuDeltasDesc[0] / total;
    if (top1Share >= 0.55) return GameWorkloadKind::SingleThreadBound;
    if (active >= 5 && top1Share < 0.35) return GameWorkloadKind::ParallelBound;
    return GameWorkloadKind::MixedBound;
}

// ===== GPU-inspired CPU Compute Primitives (adapted safely for x86_64) =====

// 1. Reduction (GPU warp/block reduction -> CPU SIMD lane reduction with safe fallback)
inline double cpuReduceSum(const float* data, std::size_t n,
                           v75::IsaTarget requested,
                           const v75::IsaCapabilities& caps,
                           v75::IsaTarget* outUsed = nullptr) {
    const auto safe = v75::selectSafeTarget(requested, caps); (void)safe;
#if defined(__AVX2__) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
    if (safe >= v75::IsaTarget::AVX2 && n >= 8) {
        if (outUsed) *outUsed = v75::IsaTarget::AVX2;
        __m256 acc = _mm256_setzero_ps();
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8) acc = _mm256_add_ps(acc, _mm256_loadu_ps(data + i));
        alignas(32) float tmp[8]{};
        _mm256_store_ps(tmp, acc);
        double sum = 0.0;
        for (int k = 0; k < 8; ++k) sum += tmp[k];
        for (; i < n; ++i) sum += data[i];
        return sum;
    }
#endif
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
    if (safe >= v75::IsaTarget::SSE2 && n >= 4) {
        if (outUsed) *outUsed = v75::IsaTarget::SSE2;
        __m128 acc = _mm_setzero_ps();
        std::size_t i = 0;
        for (; i + 4 <= n; i += 4) acc = _mm_add_ps(acc, _mm_loadu_ps(data + i));
        alignas(16) float tmp[4]{};
        _mm_store_ps(tmp, acc);
        double sum = tmp[0] + tmp[1] + tmp[2] + tmp[3];
        for (; i < n; ++i) sum += data[i];
        return sum;
    }
#endif
    if (outUsed) *outUsed = v75::IsaTarget::ReferenceScalar;
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) sum += data[i];
    return sum;
}

// 2. Inclusive Prefix Sum / Scan (GPUBlelloch/Hillis-Steele -> CPU cache-friendly sequential/tiled scan)
inline void cpuPrefixSumInclusive(const float* in, float* out, std::size_t n) {
    float running = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        running += in[i];
        out[i] = running;
    }
}

// 3. L1/L2 Cache-Blocked Tiled Transform (GPU shared-memory tiling -> CPU L1d/L2 tile blocking)
inline double cpuTiledTransform(const float* a, const float* b, float* out, std::size_t n,
                                std::size_t tileKb, std::size_t passes) {
    const std::size_t tileElems = std::max<std::size_t>(256u, (tileKb * 1024u) / sizeof(float));
    double checksum = 0.0;
    for (std::size_t base = 0; base < n; base += tileElems) {
        const std::size_t end = std::min(n, base + tileElems);
        for (std::size_t p = 0; p < passes; ++p) {
            for (std::size_t i = base; i < end; ++i) {
                const float v = (p == 0 ? a[i] : out[i]) * 1.0001f + b[i] * 0.9999f;
                out[i] = v;
            }
        }
        checksum += out[end - 1];
    }
    return checksum;
}

} // namespace v76
} // namespace shadercpu

#endif
