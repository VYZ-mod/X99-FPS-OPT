#ifndef SHADERCPU_ENGINE_HPP
#define SHADERCPU_ENGINE_HPP

#include "shadercpu_profile.hpp"
#include "shadercpu_microarch.hpp"
#include "rb_x99_v4.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <intrin.h>
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#  include <cpuid.h>
#  include <unistd.h>
#else
#  include <unistd.h>
#endif

namespace shadercpu {

struct TrainingOptions {
    bool quick_mode = false;
    int repetitions = 5;
    int warmup_runs = 2;
    double work_scale = 1.0;        // adjusted automatically for quick vs full
    double min_promotion_gain = 0.02; // 2% minimum improvement over prior profile
    double mad_sigma = 1.5;
};

struct SweepRecord {
    std::string phase;
    std::string label;
    MeasuredConfig config{};
    BenchmarkMetrics metrics{};
};

struct TrainingResult {
    bool ok = false;
    bool promoted_new_winner = false;
    std::string status_message;
    BinaryProfile profile{};
    std::vector<SweepRecord> sweep_log;
    CacheLatencyReport cache_latency{};
    std::vector<CoreBoostSample> core_ranking;
};

inline double computeMedian(std::vector<double> vals) {
    if (vals.empty()) return 0.0;
    std::sort(vals.begin(), vals.end());
    const std::size_t n = vals.size();
    return (n % 2 == 1) ? vals[n / 2] : 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
}

inline double computePercentile(std::vector<double> vals, double p) {
    if (vals.empty()) return 0.0;
    std::sort(vals.begin(), vals.end());
    const double idx = std::max(0.0, std::min(1.0, p)) * static_cast<double>(vals.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(idx));
    const std::size_t hi = std::min(vals.size() - 1, lo + 1);
    const double frac = idx - static_cast<double>(lo);
    return vals[lo] * (1.0 - frac) + vals[hi] * frac;
}

inline double computeMad(const std::vector<double>& vals, double med) {
    if (vals.empty()) return 0.0;
    std::vector<double> dev;
    dev.reserve(vals.size());
    for (double v : vals) dev.push_back(std::fabs(v - med));
    return computeMedian(dev);
}

/* Cache-line aligned per-worker slot to avoid false sharing (Broadwell-EP 64B line). */
struct alignas(64) WorkerSlot {
    alignas(64) std::atomic<std::int64_t> cursor{0};
    alignas(64) std::atomic<std::int64_t> end{0};
    std::uint64_t checksum = 0;
    std::uint64_t ops_done = 0;
};

/* Cross-platform live hardware diagnosis. Never assumes fixed SKU core count. */
inline HardwareFingerprint detectHardware() {
    HardwareFingerprint hw{};
    hw.cache_line_bytes = 64;
    hw.l1d_kb = 32;
    hw.l2_kb = 256;
    hw.numa_nodes = 1;

    std::string brand = "Unknown CPU";
    int family = 0, model = 0;
    int physCores = 0, logThreads = 0;
    int l3MB = 0, numaNodes = 1;
    SmtState smt = SmtState::Unknown;

#if defined(_WIN32)
    copyFixedString(hw.os_tag, sizeof(hw.os_tag), "Windows x64");
    int r[4]{};
    __cpuid(r, 0x80000000);
    const unsigned maxExt = static_cast<unsigned>(r[0]);
    if (maxExt >= 0x80000004u) {
        char b[49]{};
        for (unsigned leaf = 0; leaf < 3; ++leaf) {
            __cpuid(r, static_cast<int>(0x80000002u + leaf));
            std::memcpy(b + leaf * 16, r, 16);
        }
        brand.assign(b, std::strlen(b));
    }
    __cpuid(r, 1);
    const unsigned eax = static_cast<unsigned>(r[0]);
    const int baseFam = (eax >> 8) & 0xF;
    const int extFam = (eax >> 20) & 0xFF;
    const int baseMod = (eax >> 4) & 0xF;
    const int extMod = (eax >> 16) & 0xF;
    family = (baseFam == 0xF) ? (baseFam + extFam) : baseFam;
    model = (baseFam == 6 || baseFam == 0xF) ? ((extMod << 4) | baseMod) : baseMod;

    // Live per-core topology from Windows
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    if (bytes > 0) {
        std::vector<BYTE> data(bytes);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data.data()),
                &bytes)) {
            int single = 0, dual = 0;
            BYTE* p = data.data();
            BYTE* end = p + bytes;
            while (p < end) {
                auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p);
                if (!e->Size || p + e->Size > end) break;
                if (e->Relationship == RelationProcessorCore) {
                    ++physCores;
                    int nlp = 0;
                    for (WORD i = 0; i < e->Processor.GroupCount; ++i) {
                        nlp += static_cast<int>(__popcnt64(e->Processor.GroupMask[i].Mask));
                    }
                    logThreads += nlp;
                    if (nlp == 1) ++single;
                    else if (nlp >= 2) ++dual;
                }
                p += e->Size;
            }
            if (single > 0 && dual > 0) smt = SmtState::Mixed;
            else if (dual > 0) smt = SmtState::On;
            else if (single > 0) smt = SmtState::Off;
        }
    }

    // NUMA node count
    DWORD nbytes = 0;
    GetLogicalProcessorInformationEx(RelationNumaNode, nullptr, &nbytes);
    if (nbytes > 0) {
        std::vector<BYTE> ndata(nbytes);
        if (GetLogicalProcessorInformationEx(
                RelationNumaNode,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(ndata.data()),
                &nbytes)) {
            int nc = 0;
            BYTE* p = ndata.data();
            BYTE* end = p + nbytes;
            while (p < end) {
                auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p);
                if (!e->Size || p + e->Size > end) break;
                if (e->Relationship == RelationNumaNode) ++nc;
                p += e->Size;
            }
            if (nc > 0) numaNodes = nc;
        }
    }

    // Deterministic CPUID leaf 4 for L1d/L2/L3 sizes
    for (int sub = 0; sub < 16; ++sub) {
        int q[4]{};
        __cpuidex(q, 4, sub);
        const int type = q[0] & 0x1F;
        if (type == 0) break;
        const int level = (q[0] >> 5) & 7;
        const unsigned long long ways = static_cast<unsigned long long>((q[1] >> 22) & 0x3FF) + 1;
        const unsigned long long parts = static_cast<unsigned long long>((q[1] >> 12) & 0x3FF) + 1;
        const unsigned long long line = static_cast<unsigned long long>(q[1] & 0xFFF) + 1;
        const unsigned long long sets = static_cast<unsigned long long>(q[2]) + 1;
        const unsigned long long sz = ways * parts * line * sets;
        if (level == 1 && type == 1) hw.l1d_kb = static_cast<std::uint32_t>(sz / 1024);
        else if (level == 2) hw.l2_kb = static_cast<std::uint32_t>(sz / 1024);
        else if (level == 3) l3MB = static_cast<int>(sz / (1024 * 1024));
        if (line >= 32 && line <= 256) hw.cache_line_bytes = static_cast<std::uint8_t>(line);
    }
#else
    copyFixedString(hw.os_tag, sizeof(hw.os_tag), "Linux/POSIX");
    const unsigned hc = std::thread::hardware_concurrency();
    logThreads = hc > 0 ? static_cast<int>(hc) : 1;
    physCores = logThreads;

    // Parse /proc/cpuinfo best-effort
    std::ifstream ci("/proc/cpuinfo");
    std::string line;
    int siblings = 0, cpuCores = 0;
    while (std::getline(ci, line)) {
        if (brand == "Unknown CPU" && line.find("model name") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) {
                brand = line.substr(pos + 1);
                const auto first = brand.find_first_not_of(" \t");
                if (first != std::string::npos) brand = brand.substr(first);
            }
        } else if (family == 0 && line.find("cpu family") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) family = std::atoi(line.substr(pos + 1).c_str());
        } else if (model == 0 && line.find("model\t") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) model = std::atoi(line.substr(pos + 1).c_str());
        } else if (siblings == 0 && line.find("siblings") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) siblings = std::atoi(line.substr(pos + 1).c_str());
        } else if (cpuCores == 0 && line.find("cpu cores") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) cpuCores = std::atoi(line.substr(pos + 1).c_str());
        } else if (l3MB == 0 && line.find("cache size") == 0) {
            const auto pos = line.find(':');
            if (pos != std::string::npos) {
                const int kb = std::atoi(line.substr(pos + 1).c_str());
                if (kb >= 1024) l3MB = kb / 1024;
            }
        }
    }
    if (cpuCores > 0 && siblings > 0) {
        physCores = std::max(1, (logThreads * cpuCores) / siblings);
        smt = (siblings > cpuCores) ? SmtState::On : SmtState::Off;
    } else {
        smt = SmtState::Off;
    }
#endif

    // Trim leading/trailing spaces from CPU brand
    const auto first = brand.find_first_not_of(" \t\r\n");
    const auto last = brand.find_last_not_of(" \t\r\n");
    if (first != std::string::npos && last != std::string::npos) {
        brand = brand.substr(first, last - first + 1);
    }

    copyFixedString(hw.cpu_brand, sizeof(hw.cpu_brand), brand);
    hw.cpu_family = static_cast<std::uint16_t>(std::max(0, family));
    hw.cpu_model = static_cast<std::uint16_t>(std::max(0, model));
    hw.active_physical_cores = static_cast<std::uint16_t>(std::max(1, physCores));
    hw.active_logical_threads = static_cast<std::uint16_t>(std::max(hw.active_physical_cores, static_cast<std::uint16_t>(std::max(1, logThreads))));
    hw.smt_state = static_cast<std::uint8_t>(smt);
    hw.numa_nodes = static_cast<std::uint8_t>(std::max(1, std::min(8, numaNodes)));
    hw.l3_mb = static_cast<std::uint32_t>(std::max(0, l3MB));
    hw.broadwell_ep_eligible = (
        hw.cpu_family == 6 &&
        hw.cpu_model == 0x4F &&
        rbx99v4::supportedSku(brand) &&
        rbx99v4::supportedActiveCoreCount(static_cast<int>(hw.active_physical_cores)) &&
        hw.active_logical_threads >= hw.active_physical_cores &&
        hw.active_logical_threads <= hw.active_physical_cores * 2
    ) ? 1 : 0;
    return hw;
}

/* Executes one controlled parallel tile kernel mimicking ShaderCPU work:
   cache-friendly FP/int transform over tiles of `tile_kb` with configurable
   worker count, scheduler distribution, and steal batch. */
inline double runSingleKernelTrial(const MeasuredConfig& cfg,
                                   const std::vector<std::uint64_t>& buffer,
                                   std::size_t totalOpsOut[]) {
    const std::size_t workers = std::max<std::size_t>(1, cfg.worker_count);
    const std::size_t tileElems = std::max<std::size_t>(
        64, (static_cast<std::size_t>(cfg.tile_kb) * 1024u) / sizeof(std::uint64_t));
    const std::size_t numTiles = std::max<std::size_t>(1, buffer.size() / tileElems);
    const std::size_t batch = std::max<std::size_t>(1, cfg.steal_batch);
    const SchedulerMode mode = static_cast<SchedulerMode>(cfg.scheduler_mode);

    std::vector<WorkerSlot> slots(workers);
    // Partition tiles across workers (intentionally slightly uneven on high core counts
    // to let work-stealing demonstrate real load-balancing value).
    std::size_t assigned = 0;
    for (std::size_t w = 0; w < workers; ++w) {
        const std::size_t rem = numTiles - assigned;
        const std::size_t left = workers - w;
        std::size_t share = rem / left;
        if (rem % left != 0) ++share;
        slots[w].cursor.store(static_cast<std::int64_t>(assigned), std::memory_order_relaxed);
        slots[w].end.store(static_cast<std::int64_t>(assigned + share), std::memory_order_relaxed);
        assigned += share;
    }

    auto processTile = [&](std::size_t tileIdx, std::uint64_t& acc, std::uint64_t& ops) {
        const std::size_t start = tileIdx * tileElems;
        const std::size_t end = std::min(buffer.size(), start + tileElems);
        // Simulate compute + L1/L2/L3 streaming intensity with mild skew
        const std::uint64_t mix = (tileIdx & 7u) == 0 ? 3u : 1u;
        std::uint64_t local = acc;
        for (std::size_t i = start; i < end; i += 4) {
            std::uint64_t v = buffer[i];
            for (std::uint64_t r = 0; r < mix; ++r) {
                v ^= (v << 13);
                v ^= (v >> 7);
                v ^= (v << 17);
            }
            local += v;
            ++ops;
        }
        acc = local;
    };

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    pool.reserve(workers > 1 ? workers - 1 : 0);

    auto workerFn = [&](std::size_t wid) {
        std::uint64_t acc = 0;
        std::uint64_t ops = 0;

        // 1. Drain own local chunk
        while (true) {
            const std::int64_t idx = slots[wid].cursor.fetch_add(static_cast<std::int64_t>(batch), std::memory_order_relaxed);
            const std::int64_t end = slots[wid].end.load(std::memory_order_relaxed);
            if (idx >= end) break;
            const std::int64_t stop = std::min(end, idx + static_cast<std::int64_t>(batch));
            for (std::int64_t t = idx; t < stop; ++t) {
                processTile(static_cast<std::size_t>(t), acc, ops);
            }
        }

        // 2. Work stealing phase depending on scheduler policy
        if (mode == SchedulerMode::WorkStealingDeque || mode == SchedulerMode::ClusterLocalSteal) {
            for (std::size_t offset = 1; offset < workers; ++offset) {
                std::size_t victim = (wid + offset) % workers;
                if (mode == SchedulerMode::ClusterLocalSteal) {
                    // Prefer nearest neighbor core indices first (proxy for ring/cluster locality)
                    const std::size_t step = (offset + 1) / 2;
                    victim = (offset % 2 == 1)
                        ? ((wid + step) % workers)
                        : ((wid + workers - (step % workers)) % workers);
                }
                while (true) {
                    const std::int64_t idx = slots[victim].cursor.fetch_add(static_cast<std::int64_t>(batch), std::memory_order_relaxed);
                    const std::int64_t end = slots[victim].end.load(std::memory_order_relaxed);
                    if (idx >= end) break;
                    const std::int64_t stop = std::min(end, idx + static_cast<std::int64_t>(batch));
                    for (std::int64_t t = idx; t < stop; ++t) {
                        processTile(static_cast<std::size_t>(t), acc, ops);
                    }
                }
            }
        }

        slots[wid].checksum = acc;
        slots[wid].ops_done = ops;
    };

    for (std::size_t w = 1; w < workers; ++w) {
        pool.emplace_back(workerFn, w);
    }
    workerFn(0);
    for (auto& th : pool) th.join();

    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();

    std::uint64_t totalOps = 0;
    std::uint64_t totalCheck = 0;
    for (std::size_t w = 0; w < workers; ++w) {
        totalOps += slots[w].ops_done;
        totalCheck ^= slots[w].checksum;
    }
    // Prevent dead-code elimination using volatile sink
    volatile std::uint64_t sink = totalCheck;
    (void)sink;
    if (totalOpsOut) *totalOpsOut = static_cast<std::size_t>(totalOps);
    return std::max(1.0, us);
}

inline BenchmarkMetrics evaluateConfig(const MeasuredConfig& cfg,
                                       const std::vector<std::uint64_t>& buffer,
                                       int warmupRuns,
                                       int repetitions) {
    BenchmarkMetrics m{};
    m.repetitions = static_cast<std::uint32_t>(std::max(1, repetitions));
    std::size_t ops = 0;
    for (int i = 0; i < warmupRuns; ++i) {
        runSingleKernelTrial(cfg, buffer, &ops);
    }
    std::vector<double> latencies;
    latencies.reserve(m.repetitions);
    for (std::uint32_t i = 0; i < m.repetitions; ++i) {
        latencies.push_back(runSingleKernelTrial(cfg, buffer, &ops));
    }
    m.latency_p50_us = computeMedian(latencies);
    m.latency_p95_us = computePercentile(latencies, 0.95);
    m.latency_p99_us = computePercentile(latencies, 0.99);
    m.mad_us = computeMad(latencies, m.latency_p50_us);
    m.throughput_mops = (static_cast<double>(ops) / m.latency_p50_us); // ops/us == Mops/s

    // Efficiency penalizes tail latency (p99) and jitter (MAD) relative to p50.
    const double jitterRatio = m.mad_us / std::max(1.0, m.latency_p50_us);
    const double tailRatio = (m.latency_p99_us - m.latency_p50_us) / std::max(1.0, m.latency_p50_us);
    m.efficiency_score = 1.0 / (1.0 + 1.5 * jitterRatio + 0.5 * tailRatio);
    m.composite_score = m.throughput_mops * (0.75 + 0.25 * m.efficiency_score);
    return m;
}

inline std::vector<std::uint16_t> buildWorkerCandidates(const HardwareFingerprint& hw, bool quick) {
    std::vector<std::uint16_t> c;
    const int p = static_cast<int>(hw.active_physical_cores);
    const int t = static_cast<int>(hw.active_logical_threads);
    auto add = [&](int v) {
        if (v < 1) v = 1;
        if (v > t) v = t;
        const std::uint16_t uv = static_cast<std::uint16_t>(v);
        if (std::find(c.begin(), c.end(), uv) == c.end()) c.push_back(uv);
    };
    if (quick) {
        add(std::max(1, p / 2));
        add(p);
        if (t > p) add(t);
    } else {
        add(std::max(1, p / 2));
        add(std::max(1, p - 2));
        add(std::max(1, p - 1));
        add(p);
        if (t > p) {
            add(p + std::max(1, (t - p) / 2));
            add(t);
        }
    }
    std::sort(c.begin(), c.end());
    return c;
}

inline std::vector<std::uint32_t> buildTileCandidatesKB(const HardwareFingerprint& hw, bool quick) {
    // Broadwell-EP cache hierarchy: 32 KB L1d, 256 KB L2, 2.5 MB (2560 KB) L3 slice per core.
    (void)hw;
    if (quick) {
        return {32u, 256u, 1024u};
    }
    return {8u, 16u, 32u, 64u, 128u, 256u, 512u, 1024u, 2560u};
}

inline bool saveTrainingReport(const std::string& path,
                               const TrainingResult& tr,
                               std::string& error) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "failed to open report file for writing: " + path;
        return false;
    }
    out << formatProfileSummary(tr.profile);
    out << formatMicroarchSection(tr.cache_latency, tr.core_ranking) << "\n";
    out << "=== Full Training Sweep Log ===\n";
    out << std::left << std::setw(18) << "Phase"
        << std::setw(28) << "Candidate"
        << std::right << std::setw(12) << "Mops/s"
        << std::setw(12) << "p50(us)"
        << std::setw(12) << "p99(us)"
        << std::setw(11) << "MAD(us)"
        << std::setw(10) << "Eff"
        << std::setw(12) << "Score" << "\n";
    out << std::fixed << std::setprecision(2);
    for (const auto& rec : tr.sweep_log) {
        out << std::left << std::setw(18) << rec.phase
            << std::setw(28) << rec.label
            << std::right << std::setw(12) << rec.metrics.throughput_mops
            << std::setw(12) << rec.metrics.latency_p50_us
            << std::setw(12) << rec.metrics.latency_p99_us
            << std::setw(11) << rec.metrics.mad_us
            << std::setw(10) << rec.metrics.efficiency_score
            << std::setw(12) << rec.metrics.composite_score << "\n";
    }
    error.clear();
    return true;
}

inline TrainingResult runAdaptiveTraining(const std::string& profilePath,
                                          const TrainingOptions& opts = {}) {
    TrainingResult tr;
    const HardwareFingerprint hw = detectHardware();

    // Allocate deterministic working set proportional to quick/full mode.
    // ~4 MB in quick mode, ~16 MB in full mode (spans L1/L2/L3 slice boundaries).
    const std::size_t bufBytes = opts.quick_mode ? (4u * 1024u * 1024u) : (16u * 1024u * 1024u);
    const std::size_t bufElems = bufBytes / sizeof(std::uint64_t);
    std::vector<std::uint64_t> buffer(bufElems);
    std::uint64_t seed = 0x9E3779B97F4A7C15ULL;
    for (std::size_t i = 0; i < bufElems; ++i) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        buffer[i] = seed;
    }

    const int reps = opts.quick_mode ? std::max(3, std::min(5, opts.repetitions)) : std::max(5, opts.repetitions);
    const int warmups = opts.quick_mode ? 1 : std::max(2, opts.warmup_runs);

    // Baseline: static contiguous, physical cores, 256 KB L2-sized tile.
    MeasuredConfig baselineCfg{};
    baselineCfg.worker_count = hw.active_physical_cores;
    baselineCfg.use_smt_threads = 0;
    baselineCfg.scheduler_mode = static_cast<std::uint8_t>(SchedulerMode::StaticContiguous);
    baselineCfg.tile_kb = 256;
    baselineCfg.steal_batch = 1;
    baselineCfg.align_bytes = hw.cache_line_bytes;

    const BenchmarkMetrics baselineMetrics = evaluateConfig(baselineCfg, buffer, warmups, reps);
    tr.sweep_log.push_back({"BASELINE", "static_phys_256KB", baselineCfg, baselineMetrics});

    MeasuredConfig bestCfg = baselineCfg;
    BenchmarkMetrics bestMetrics = baselineMetrics;

    // Sweep A: Worker count & SMT policy
    const auto workerCands = buildWorkerCandidates(hw, opts.quick_mode);
    for (std::uint16_t wc : workerCands) {
        MeasuredConfig c = bestCfg;
        c.worker_count = wc;
        c.use_smt_threads = (wc > hw.active_physical_cores) ? 1 : 0;
        const BenchmarkMetrics m = evaluateConfig(c, buffer, warmups, reps);
        tr.sweep_log.push_back({"SWEEP_WORKERS", std::to_string(wc) + (c.use_smt_threads ? "w_SMT" : "w_PHYS"), c, m});
        if (m.composite_score > bestMetrics.composite_score) {
            bestCfg = c;
            bestMetrics = m;
        }
    }

    // Sweep B: Scheduler mode & work-stealing batch
    const std::vector<SchedulerMode> modes = {
        SchedulerMode::StaticContiguous,
        SchedulerMode::WorkStealingDeque,
        SchedulerMode::ClusterLocalSteal
    };
    const std::vector<std::uint16_t> batches = opts.quick_mode ? std::vector<std::uint16_t>{1, 2} : std::vector<std::uint16_t>{1, 2, 4};
    for (SchedulerMode sm : modes) {
        for (std::uint16_t b : batches) {
            if (sm == SchedulerMode::StaticContiguous && b != 1) continue;
            MeasuredConfig c = bestCfg;
            c.scheduler_mode = static_cast<std::uint8_t>(sm);
            c.steal_batch = b;
            const BenchmarkMetrics m = evaluateConfig(c, buffer, warmups, reps);
            std::string label = std::string(toString(sm)) + "_b" + std::to_string(b);
            tr.sweep_log.push_back({"SWEEP_SCHEDULER", label, c, m});
            if (m.composite_score > bestMetrics.composite_score) {
                bestCfg = c;
                bestMetrics = m;
            }
        }
    }

    // Sweep C: Cache tile sizing (L1d 32KB / L2 256KB / L3 slice 2560KB)
    const auto tileCands = buildTileCandidatesKB(hw, opts.quick_mode);
    for (std::uint32_t tkb : tileCands) {
        MeasuredConfig c = bestCfg;
        c.tile_kb = tkb;
        const BenchmarkMetrics m = evaluateConfig(c, buffer, warmups, reps);
        tr.sweep_log.push_back({"SWEEP_TILE", std::to_string(tkb) + "KB", c, m});
        if (m.composite_score > bestMetrics.composite_score) {
            bestCfg = c;
            bestMetrics = m;
        }
    }

    // Build candidate profile
    BinaryProfile next{};
    initPreferredCoreOrder(next);
    tr.cache_latency = measureCacheHierarchy(opts.quick_mode);
    tr.core_ranking = rankPhysicalCores(static_cast<int>(hw.active_physical_cores), next.preferred_core_order, opts.quick_mode);
    next.created_unix_utc = static_cast<std::uint64_t>(std::time(nullptr));
    next.training_generation = 1;
    next.hardware = hw;
    next.baseline_config = baselineCfg;
    next.baseline_metrics = baselineMetrics;
    next.best_config = bestCfg;
    next.best_metrics = bestMetrics;
    next.relative_gain_vs_baseline =
        (baselineMetrics.composite_score > 0.0)
            ? (bestMetrics.composite_score - baselineMetrics.composite_score) / baselineMetrics.composite_score
            : 0.0;
    next.passes_conservative_gate = (next.relative_gain_vs_baseline >= opts.min_promotion_gain) ? 1 : 0;

    // Multi-generation promotion: compare with existing profile if it matches this machine
    BinaryProfile prev{};
    std::string loadErr;
    if (!profilePath.empty() && loadBinaryProfile(profilePath, prev, loadErr)) {
        std::string mismatch;
        if (hardwareMatches(prev.hardware, hw, mismatch)) {
            next.training_generation = prev.training_generation + 1;
            next.previous_best_score = prev.best_metrics.composite_score;
            next.relative_gain_vs_previous =
                (prev.best_metrics.composite_score > 0.0)
                    ? (bestMetrics.composite_score - prev.best_metrics.composite_score) / prev.best_metrics.composite_score
                    : 0.0;
            if (next.relative_gain_vs_previous >= opts.min_promotion_gain) {
                tr.promoted_new_winner = true;
                tr.status_message = "Promoted new generation #" + std::to_string(next.training_generation) + " profile";
            } else {
                // Keep previous winning config while recording the new generation audit
                next.best_config = prev.best_config;
                next.best_metrics = prev.best_metrics;
                if (prev.preferred_core_order[0] >= 0) {
                    std::memcpy(next.preferred_core_order, prev.preferred_core_order, sizeof(next.preferred_core_order));
                }
                next.passes_conservative_gate = prev.passes_conservative_gate;
                tr.promoted_new_winner = false;
                tr.status_message = "Retained previous generation winner (new run did not beat noise margin)";
            }
        } else {
            tr.promoted_new_winner = true;
            tr.status_message = "Hardware changed (" + mismatch + "); started new generation #1 profile";
        }
    } else {
        tr.promoted_new_winner = true;
        tr.status_message = "Created initial generation #1 profile";
    }

    tr.profile = next;
    tr.ok = true;
    return tr;
}

} // namespace shadercpu

#endif
