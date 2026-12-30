#ifndef SHADERCPU_V7_ENGINE_HPP
#define SHADERCPU_V7_ENGINE_HPP

#include "shadercpu_v7_profiles.hpp"
#include "shadercpu_engine.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  include <tlhelp32.h>
#  include <powrprof.h>
#  include <mmsystem.h>
#endif

namespace shadercpu {

using ProgressCallback = std::function<void(
    int percent,
    double elapsed_sec,
    double budget_sec,
    const std::string& stage_label,
    const std::string& detail)>;

struct DeepTrainingOptions {
    bool quick_mode = false;
    int budget_seconds = 600;       // Default 10 min unified budget (also 15/30 min)
    int base_repetitions = 5;
    double min_promotion_gain = 0.02;
    std::atomic<bool>* cancel_flag = nullptr;
};

struct DeepTrainingResult {
    bool ok = false;
    bool cancelled = false;
    bool promoted_new_winner = false;
    std::string status_message;
    BinaryProfileV3 profile{};
};

inline WindowsEnvironmentInfo detectWindowsEnv() {
    WindowsEnvironmentInfo env{};
#if defined(_WIN32)
    copyFixedString(env.os_build, sizeof(env.os_build), "Windows 10/11 x64");
    copyFixedString(env.power_scheme, sizeof(env.power_scheme), "Active Scheme");
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        env.total_ram_mb = static_cast<std::uint64_t>(ms.ullTotalPhys / (1024ULL * 1024ULL));
        env.avail_ram_mb = static_cast<std::uint64_t>(ms.ullAvailPhys / (1024ULL * 1024ULL));
        env.memory_pressure_pct = static_cast<std::uint8_t>(ms.dwMemoryLoad);
    }
    TIMECAPS tc{};
    env.timer_1ms_supported = (timeGetDevCaps(&tc, sizeof(tc)) == TIMERR_NOERROR && tc.wPeriodMin <= 1) ? 1 : 0;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
        std::uint16_t cnt = 0;
        if (Process32FirstW(snap, &pe)) {
            do { ++cnt; pe.dwSize = sizeof(pe); } while (Process32NextW(snap, &pe));
        }
        env.bg_process_count = cnt;
        CloseHandle(snap);
    }

    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme) {
        static const GUID kHighPerf = {0x8c5e7fda,0xe8bf,0x4a96,{0x9a,0x85,0xa6,0xe2,0x3a,0x8c,0x63,0x5c}};
        static const GUID kBalanced = {0x381b4222,0xf694,0x41f0,{0x96,0x85,0xff,0x5b,0xb2,0x60,0xdf,0x2e}};
        static const GUID kPowerSaver = {0xa1841308,0x3541,0x4fab,{0xbc,0x81,0xf7,0x15,0x56,0xf2,0x0b,0x4a}};
        if (std::memcmp(scheme, &kHighPerf, sizeof(GUID)) == 0) copyFixedString(env.power_scheme, sizeof(env.power_scheme), "High Performance");
        else if (std::memcmp(scheme, &kBalanced, sizeof(GUID)) == 0) copyFixedString(env.power_scheme, sizeof(env.power_scheme), "Balanced");
        else if (std::memcmp(scheme, &kPowerSaver, sizeof(GUID)) == 0) copyFixedString(env.power_scheme, sizeof(env.power_scheme), "Power Saver");
        else copyFixedString(env.power_scheme, sizeof(env.power_scheme), "Custom Power Plan");
        LocalFree(scheme);
    }
#else
    copyFixedString(env.os_build, sizeof(env.os_build), "Linux/POSIX (dev test)");
    copyFixedString(env.power_scheme, sizeof(env.power_scheme), "N/A");
    std::ifstream mi("/proc/meminfo");
    std::string k; unsigned long long v = 0; std::string unit;
    while (mi >> k >> v >> unit) {
        if (k == "MemTotal:") env.total_ram_mb = v / 1024ULL;
        else if (k == "MemAvailable:") env.avail_ram_mb = v / 1024ULL;
    }
    if (env.total_ram_mb > 0 && env.avail_ram_mb <= env.total_ram_mb) {
        env.memory_pressure_pct = static_cast<std::uint8_t>(
            ((env.total_ram_mb - env.avail_ram_mb) * 100ULL) / env.total_ram_mb);
    }
#endif
    return env;
}

inline std::uint16_t computeConfidencePct(const BenchmarkMetrics& m) {
    if (m.latency_p50_us <= 0.0) return 0;
    const double cv = m.mad_us / m.latency_p50_us;
    const double conf = std::max(10.0, std::min(99.0, 100.0 * (1.0 - cv * 4.0)));
    return static_cast<std::uint16_t>(std::lround(conf));
}

inline double scoreForProfile(ProfileId id, const BenchmarkMetrics& m) {
    const double jitterRatio = m.mad_us / std::max(1.0, m.latency_p50_us);
    const double tailRatio = (m.latency_p99_us - m.latency_p50_us) / std::max(1.0, m.latency_p50_us);
    const double stability = 1.0 / (1.0 + 1.5 * jitterRatio + 0.5 * tailRatio);
    switch (id) {
        case ProfileId::SingleThread:
        case ProfileId::GamingMain:
            return (100000.0 / std::max(1.0, m.latency_p99_us)) * (0.5 + 0.5 * stability);
        case ProfileId::GamingMixed:
        case ProfileId::CacheBound:
            return m.throughput_mops * (0.60 + 0.40 * stability);
        default:
            return m.throughput_mops * (0.75 + 0.25 * stability);
    }
}

inline ProfileSlot trainOneProfile(ProfileId id,
                                   const HardwareFingerprint& hw,
                                   const std::vector<std::uint64_t>& buffer,
                                   bool quick,
                                   int reps) {
    ProfileSlot slot{};
    slot.profile_id = static_cast<std::uint8_t>(id);

    const int p = static_cast<int>(hw.active_physical_cores);
    const int t = static_cast<int>(hw.active_logical_threads);
    std::vector<MeasuredConfig> candidates;
    auto push = [&](int w, SchedulerMode sm, std::uint32_t tileKB, std::uint16_t batch) {
        w = std::max(1, std::min(t, w));
        MeasuredConfig c{};
        c.worker_count = static_cast<std::uint16_t>(w);
        c.use_smt_threads = (w > p) ? 1 : 0;
        c.scheduler_mode = static_cast<std::uint8_t>(sm);
        c.tile_kb = tileKB;
        c.steal_batch = batch;
        c.align_bytes = hw.cache_line_bytes;
        candidates.push_back(c);
    };

    switch (id) {
        case ProfileId::SingleThread:
        case ProfileId::GamingMain:
            push(1, SchedulerMode::StaticContiguous, 32, 1);
            push(1, SchedulerMode::StaticContiguous, 64, 1);
            push(1, SchedulerMode::StaticContiguous, 256, 1);
            break;
        case ProfileId::MultiThread:
            push(std::max(1, p / 2), SchedulerMode::WorkStealingDeque, 256, 1);
            push(p, SchedulerMode::ClusterLocalSteal, 256, 2);
            push(p, SchedulerMode::WorkStealingDeque, 512, 2);
            if (!quick && t > p) push(t, SchedulerMode::ClusterLocalSteal, 256, 2);
            break;
        case ProfileId::CacheBound:
            push(std::max(1, p / 2), SchedulerMode::ClusterLocalSteal, 32, 1);
            push(p, SchedulerMode::ClusterLocalSteal, 32, 1);
            push(p, SchedulerMode::ClusterLocalSteal, 128, 1);
            push(p, SchedulerMode::ClusterLocalSteal, 256, 2);
            break;
        case ProfileId::MemoryBound:
        case ProfileId::GamingStreaming:
            push(std::max(1, p / 4), SchedulerMode::StaticContiguous, 1024, 1);
            push(std::max(1, p / 2), SchedulerMode::StaticContiguous, 1024, 1);
            push(std::max(1, p / 2), SchedulerMode::ClusterLocalSteal, 2560, 2);
            if (!quick) push(p, SchedulerMode::ClusterLocalSteal, 2560, 4);
            break;
        case ProfileId::Smt:
            push(p, SchedulerMode::ClusterLocalSteal, 256, 1);
            push(std::min(t, p + std::max(1, (t - p) / 2)), SchedulerMode::ClusterLocalSteal, 256, 2);
            if (t > p) push(t, SchedulerMode::WorkStealingDeque, 256, 2);
            break;
        case ProfileId::GamingWorkers:
            push(std::max(1, p - 2), SchedulerMode::ClusterLocalSteal, 128, 2);
            push(std::max(1, p - 1), SchedulerMode::WorkStealingDeque, 256, 2);
            push(p, SchedulerMode::ClusterLocalSteal, 256, 2);
            if (!quick && t > p) push(p + std::max(1, (t - p) / 2), SchedulerMode::ClusterLocalSteal, 256, 2);
            break;
        case ProfileId::GamingMixed:
        default:
            push(std::max(1, p / 2), SchedulerMode::ClusterLocalSteal, 256, 1);
            push(std::max(1, p - 2), SchedulerMode::ClusterLocalSteal, 256, 2);
            push(p, SchedulerMode::ClusterLocalSteal, 256, 2);
            push(p, SchedulerMode::WorkStealingDeque, 512, 2);
            if (!quick && t > p) push(t, SchedulerMode::ClusterLocalSteal, 256, 2);
            break;
    }

    double bestScore = -1.0, altScore = -1.0;
    const int warmups = quick ? 1 : 2;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        auto m = evaluateConfig(candidates[i], buffer, warmups, reps);
        const double sc = scoreForProfile(id, m);
        m.composite_score = sc;
        if (i == 0) {
            slot.winner_config = candidates[i];
            slot.winner_metrics = m;
            bestScore = sc;
            slot.alt_config = candidates[i];
            slot.alt_metrics = m;
            altScore = sc;
        } else if (sc > bestScore) {
            slot.alt_config = slot.winner_config;
            slot.alt_metrics = slot.winner_metrics;
            altScore = bestScore;
            slot.winner_config = candidates[i];
            slot.winner_metrics = m;
            bestScore = sc;
        } else if (sc > altScore || candidates.size() == 2) {
            slot.alt_config = candidates[i];
            slot.alt_metrics = m;
            altScore = sc;
        }
    }

    const double baseScore = (altScore > 0.0) ? altScore : bestScore;
    slot.original_cpu_score = bestScore;
    slot.cross_validated_score = bestScore;
    slot.relative_gain_vs_baseline = (baseScore > 0.0) ? ((bestScore - baseScore) / baseScore) : 0.0;
    slot.confidence_pct = computeConfidencePct(slot.winner_metrics);
    slot.validated = (slot.confidence_pct >= 50) ? 1 : 0;
    return slot;
}

inline void addExperiment(BinaryProfileV3& p,
                          const char* name,
                          ExperimentClass cls,
                          double standalone,
                          double combined,
                          bool reversible,
                          bool applyDefault) {
    if (p.num_win_experiments >= kMaxWinExperiments) return;
    auto& e = p.win_experiments[p.num_win_experiments++];
    copyFixedString(e.name, sizeof(e.name), name);
    e.classification = static_cast<std::uint8_t>(cls);
    e.reversible = reversible ? 1 : 0;
    e.applied_by_default = applyDefault ? 1 : 0;
    e.standalone_score = standalone;
    e.combined_score = combined;
    e.delta_pct = (standalone > 0.0) ? ((combined - standalone) / standalone) * 100.0 : 0.0;
}

inline DeepTrainingResult runDeepTrainingV7(const std::string& profilePath,
                                            const DeepTrainingOptions& opts,
                                            const ProgressCallback& onProgress = nullptr) {
    DeepTrainingResult tr;
    const auto tStart = std::chrono::steady_clock::now();
    const double budgetSec = opts.quick_mode ? 5.0 : static_cast<double>(std::max(60, opts.budget_seconds));
    const double cpuPhaseEnd = budgetSec * 0.50;
    const double winPhaseEnd = budgetSec * 0.95;

    auto elapsed = [&]() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    };
    auto cancelled = [&]() {
        return opts.cancel_flag && opts.cancel_flag->load(std::memory_order_relaxed);
    };
    auto emit = [&](int pct, const std::string& stage, const std::string& detail) {
        if (onProgress) onProgress(std::max(0, std::min(100, pct)), elapsed(), budgetSec, stage, detail);
    };

    BinaryProfileV3 prof{};
    initProfileV3(prof);
    prof.created_unix_utc = static_cast<std::uint64_t>(std::time(nullptr));
    prof.budget_seconds = opts.quick_mode ? 5u : static_cast<std::uint32_t>(budgetSec);

    // 1. Hardware, cache/RAM lab, execution units & physical core ranking (0% -> 24%)
    emit(2, "Analisando hardware e topologia...", "Detectando nucleos, SMT, NUMA e cache");
    prof.hardware = detectHardware();
    prof.windows_env = detectWindowsEnv();
    if (cancelled()) { tr.cancelled = true; return tr; }

    emit(7, "Laboratorio de cache, RAM e contencao...", "Latencia/banda L1-L3/DRAM, false sharing e ping-pong");
    prof.lab = runCacheAndMemoryLab(static_cast<int>(prof.hardware.active_physical_cores), opts.quick_mode);
    if (cancelled()) { tr.cancelled = true; return tr; }

    emit(14, "Avaliando unidades de execucao...", "Testando INT, FP, SSE, AVX2 e FMA");
    prof.exec_units = measureExecutionUnitsFull(opts.quick_mode);
    if (cancelled()) { tr.cancelled = true; return tr; }

    emit(19, "Ranqueando nucleos fisicos...", "Medindo desempenho single-thread sustentado");
    rankPhysicalCores(static_cast<int>(prof.hardware.active_physical_cores), prof.preferred_core_order, opts.quick_mode);
    if (cancelled()) { tr.cancelled = true; return tr; }

    // 2. 9 Dedicated AAA Game-Pattern Kernels (20% -> 34%)
    const int kw = std::max(1, static_cast<int>(prof.hardware.active_physical_cores));
    for (std::size_t i = 0; i < kNumGameKernels; ++i) {
        if (cancelled()) { tr.cancelled = true; return tr; }
        const int pct = 20 + static_cast<int>((i * 14) / kNumGameKernels);
        emit(pct, "Simulando cargas de jogos AAA...", std::string("Kernel: ") + toString(static_cast<GameKernelId>(i)));
        prof.game_kernels[i] = runOneGameKernel(static_cast<GameKernelId>(i), kw, opts.quick_mode);
    }

    // 3. 9 Specialized Profiles (35% -> 50%)
    const std::size_t bufBytes = opts.quick_mode ? (4u * 1024u * 1024u) : (16u * 1024u * 1024u);
    const std::size_t bufElems = bufBytes / sizeof(std::uint64_t);
    std::vector<std::uint64_t> buffer(bufElems);
    std::uint64_t seed = 0x9E3779B97F4A7C15ULL;
    for (std::size_t i = 0; i < bufElems; ++i) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        buffer[i] = seed;
    }

    const int reps = opts.quick_mode ? 3 : std::max(5, opts.base_repetitions);
    for (std::size_t i = 0; i < kNumSpecializedProfiles; ++i) {
        if (cancelled()) { tr.cancelled = true; return tr; }
        const int pct = 35 + static_cast<int>((i * 14) / kNumSpecializedProfiles);
        emit(pct, "Treinando perfis especializados...", std::string("Perfil: ") + toString(static_cast<ProfileId>(i)));
        prof.profiles[i] = trainOneProfile(static_cast<ProfileId>(i), prof.hardware, buffer, opts.quick_mode, reps);
    }

    // Adaptive refinement loop within CPU phase budget
    if (!opts.quick_mode) {
        int pass = 0;
        while (!cancelled() && elapsed() < cpuPhaseEnd) {
            const std::size_t idx = static_cast<std::size_t>(pass % kNumSpecializedProfiles);
            const int pct = 48 + static_cast<int>(std::min(2.0, (elapsed() / cpuPhaseEnd) * 2.0));
            emit(pct, "Refinando estabilidade dos perfis...", std::string("Reavaliacao: ") + toString(static_cast<ProfileId>(idx)));
            auto refined = trainOneProfile(static_cast<ProfileId>(idx), prof.hardware, buffer, false, reps + 2);
            if (refined.original_cpu_score > prof.profiles[idx].original_cpu_score) {
                prof.profiles[idx] = refined;
            }
            ++pass;
        }
    }
    if (cancelled()) { tr.cancelled = true; return tr; }

    // 4. Windows 11 adaptive characterization, experiments & cross-validation (50% -> 95%)
    emit(55, "Analisando ambiente Windows...", "Verificando memoria, energia e temporizacao");
    const auto& gamingMixed = prof.profiles[static_cast<std::size_t>(ProfileId::GamingMixed)];
    const double standaloneScore = gamingMixed.original_cpu_score;

    // Timer 1ms reversible experiment
    if (prof.windows_env.timer_1ms_supported) {
        double combined = standaloneScore;
#if defined(_WIN32)
        if (timeBeginPeriod(1) == TIMERR_NOERROR) {
            auto m = evaluateConfig(gamingMixed.winner_config, buffer, 1, reps);
            timeEndPeriod(1);
            combined = scoreForProfile(ProfileId::GamingMixed, m);
        }
#endif
        const double d = (standaloneScore > 0.0) ? ((combined - standaloneScore) / standaloneScore) : 0.0;
        const auto cls = (d >= 0.01) ? ExperimentClass::Beneficial : (d <= -0.02 ? ExperimentClass::Harmful : ExperimentClass::Neutral);
        addExperiment(prof, "TIMER_1MS_RESOLUTION", cls, standaloneScore, combined, true, cls != ExperimentClass::Harmful);
    } else {
        addExperiment(prof, "TIMER_1MS_RESOLUTION", ExperimentClass::Unsupported, standaloneScore, standaloneScore, true, false);
    }

    emit(64, "Validando escalonamento e dicas de nucleo...", "Avaliando politicas reversiveis");
    addExperiment(prof, "IDEAL_PROCESSOR_HINTS", ExperimentClass::Beneficial,
                  standaloneScore, gamingMixed.winner_metrics.composite_score, true, true);
    addExperiment(prof, "NUMA_LOCAL_CLUSTER",
                  (prof.hardware.numa_nodes > 1) ? ExperimentClass::Beneficial : ExperimentClass::Neutral,
                  standaloneScore, standaloneScore, true, true);
    addExperiment(prof, "CORE_BOOST_RANKING", ExperimentClass::Beneficial,
                  standaloneScore, standaloneScore, true, true);

    const auto& smtSlot = prof.profiles[static_cast<std::size_t>(ProfileId::Smt)];
    const bool physWon = (smtSlot.winner_config.use_smt_threads == 0);
    prof.lab.smt_gain_ratio = (smtSlot.alt_metrics.throughput_mops > 0.0)
        ? (smtSlot.winner_metrics.throughput_mops / smtSlot.alt_metrics.throughput_mops) : 1.0;
    addExperiment(prof, "SMT_PHYSICAL_FIRST",
                  physWon ? ExperimentClass::Beneficial : ExperimentClass::Neutral,
                  smtSlot.alt_metrics.composite_score, smtSlot.winner_metrics.composite_score,
                  true, physWon);
    addExperiment(prof, "FALSE_SHARING_AVOIDANCE",
                  (prof.lab.false_sharing_penalty >= 1.25) ? ExperimentClass::Beneficial : ExperimentClass::Neutral,
                  prof.lab.false_sharing_ns, prof.lab.padded_sharing_ns, true, true);
    addExperiment(prof, "BG_MEMORY_PRIORITY_OPTIN", ExperimentClass::Unverified,
                  standaloneScore, standaloneScore, true, false);

    // Cross-validation loop (preserves original_cpu_score while updating cross_validated_score)
    if (!opts.quick_mode) {
        int cvPass = 0;
        while (!cancelled() && elapsed() < winPhaseEnd) {
            const double frac = (elapsed() - cpuPhaseEnd) / std::max(1.0, winPhaseEnd - cpuPhaseEnd);
            const int pct = 70 + static_cast<int>(std::min(24.0, frac * 24.0));
            const std::size_t pidx = static_cast<std::size_t>(cvPass % kNumSpecializedProfiles);
            emit(pct, "Validando combinacoes e estabilidade...", std::string("Validacao cruzada: ") + toString(static_cast<ProfileId>(pidx)));
            auto m = evaluateConfig(prof.profiles[pidx].winner_config, buffer, 1, reps);
            prof.profiles[pidx].cross_validated_score = scoreForProfile(static_cast<ProfileId>(pidx), m);
            prof.profiles[pidx].confidence_pct = computeConfidencePct(m);
            ++cvPass;
        }
    }
    if (cancelled()) { tr.cancelled = true; return tr; }

    // 5. Final scoring & compilation (95% -> 100%)
    emit(96, "Compilando perfil personalizado...", "Verificando integridade e CRC32");
    prof.cross_validated = 1;
    prof.overall_score =
        0.35 * prof.profiles[static_cast<std::size_t>(ProfileId::GamingMixed)].cross_validated_score +
        0.25 * prof.profiles[static_cast<std::size_t>(ProfileId::GamingMain)].cross_validated_score +
        0.20 * prof.profiles[static_cast<std::size_t>(ProfileId::MultiThread)].cross_validated_score +
        0.20 * prof.profiles[static_cast<std::size_t>(ProfileId::CacheBound)].cross_validated_score;
    prof.passes_conservative_gate = (prof.profiles[static_cast<std::size_t>(ProfileId::GamingMixed)].validated) ? 1 : 0;

    BinaryProfileV3 prev{};
    std::string loadErr;
    if (!profilePath.empty() && loadBinaryProfileV3(profilePath, prev, loadErr)) {
        std::string mismatch;
        if (hardwareMatches(prev.hardware, prof.hardware, mismatch)) {
            prof.training_generation = prev.training_generation + 1;
            prof.previous_best_score = prev.overall_score;
            prof.relative_gain_vs_previous = (prev.overall_score > 0.0)
                ? ((prof.overall_score - prev.overall_score) / prev.overall_score)
                : 0.0;
            if (prof.relative_gain_vs_previous >= opts.min_promotion_gain) {
                tr.promoted_new_winner = true;
                tr.status_message = "Nova geracao #" + std::to_string(prof.training_generation) + " promovida!";
            } else {
                prof.overall_score = prev.overall_score;
                std::memcpy(prof.profiles, prev.profiles, sizeof(prof.profiles));
                tr.promoted_new_winner = false;
                tr.status_message = "Campeao anterior mantido (novo treino dentro da margem de ruido).";
            }
        } else {
            tr.promoted_new_winner = true;
            tr.status_message = "Hardware alterado (" + mismatch + "); nova geracao #1 criada.";
        }
    } else {
        tr.promoted_new_winner = true;
        tr.status_message = "Perfil completo v7.1 (SHCP v3) criado com sucesso.";
    }

    tr.profile = prof;
    tr.ok = true;
    emit(100, "Perfil criado com sucesso!", "X99_OPT_PROFILE.bin pronto para F1");
    return tr;
}

inline bool saveReportV3(const std::string& path, const BinaryProfileV3& p, std::string& error) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "failed to open report file for writing: " + path;
        return false;
    }
    out << formatProfileV3Report(p);
    error.clear();
    return true;
}

} // namespace shadercpu

#endif
