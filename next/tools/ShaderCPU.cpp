// ShaderCPU V7.7 REAL — Adaptive CPU Shader Engine CLI (E5 v4 class Broadwell-EP, 10-22C)
// Uses SHCP v4 (full profile) + SHCP v5 (O(1) pre-compiled dispatch plan & declarative bytecode).
// Strictly read-only hardware diagnostics + reversible OS policies; zero MSR/EXE/clock/core edits.
#include "../core/shadercpu_v7_profiles.hpp"
#include "../core/shadercpu_v7_lab.hpp"
#include "../core/shadercpu_v7_engine.hpp"
#include "../core/shadercpu_v75_isa.hpp"
#include "../core/shadercpu_v75_pool.hpp"
#include "../core/shadercpu_v75_kernels.hpp"
#include "../core/shadercpu_v75_profiles.hpp"
#include "../core/shadercpu_v75_engine.hpp"
#include "../core/shadercpu_v76_dispatch.hpp"
#include "../core/shadercpu_v77_adaptive.hpp"
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>

static void printUsage() {
    std::cout
        << "ShaderCPU V7.7 REAL — Adaptive CPU Shader Engine (E5 v4 class, 10-22C)\n"
        << "Uso:\n"
        << "  ShaderCPU --diagnose\n"
        << "  ShaderCPU --train [--quick | --minutes N] [--profile caminho] [--report caminho]\n"
        << "  ShaderCPU --inspect [--profile caminho]\n"
        << "  ShaderCPU --lab [--quick]\n"
        << "  ShaderCPU --kernels [--quick]\n"
        << "  ShaderCPU --selftest\n";
}

static int runDiagnose() {
    const auto hw = shadercpu::detectHardware();
    const auto isa = shadercpu::v75::detectIsaCapabilities();
    const auto win = shadercpu::detectWindowsEnv();
    std::cout << "=== Diagnostico ShaderCPU V7.7 REAL ===\n";
    std::cout << "CPU Brand       : " << hw.cpu_brand << "\n";
    std::cout << "CPUID Fam/Model : " << hw.cpu_family << " / 0x"
              << std::hex << std::uppercase << hw.cpu_model << std::dec << "\n";
    std::cout << "Nucleos/Threads : " << hw.active_physical_cores << "C / "
              << hw.active_logical_threads << "T | SMT: "
              << shadercpu::toString(static_cast<shadercpu::SmtState>(hw.smt_state))
              << " | NUMA: " << static_cast<int>(hw.numa_nodes) << "\n";
    std::cout << "Caches          : L1d " << hw.l1d_kb << " KB | L2 "
              << hw.l2_kb << " KB | L3 " << hw.l3_mb << " MB | Line "
              << static_cast<int>(hw.cache_line_bytes) << " B\n";
    std::cout << "ISA (CPUID+OS)  : " << shadercpu::v75::formatIsaSummary(isa) << "\n";
    bool asymSmt = false;
    auto die = shadercpu::v77::classifyBroadwellDie((int)hw.active_physical_cores, (int)hw.active_logical_threads, &asymSmt);
    std::cout << "Broadwell-EP    : " << (hw.broadwell_ep_eligible ? "ELIGIBLE (10-22C)" : "GENERIC")
              << " | Die=" << shadercpu::v77::broadwellDieName(die) << (asymSmt ? " (ASYM-SMT)" : "") << "\n";
    std::cout << "SO / Energia    : " << win.os_build << " | " << win.power_scheme << "\n";
    std::cout << "RAM Total/Livre : " << win.total_ram_mb << " MB / " << win.avail_ram_mb << " MB\n";
    std::cout << "Timer 1ms       : " << (win.timer_1ms_supported ? "SUPORTADO" : "N/A") << "\n";
    return 0;
}

static int runTrain(const std::string& profilePath,
                    const std::string& reportPath,
                    bool quick,
                    int minutes) {
    shadercpu::v75::TrainingOptionsV75 opts{};
    opts.quick_mode = quick;
    opts.budget_seconds = quick ? 10 : (minutes > 0 ? minutes * 60 : 600);
    opts.base_repetitions = quick ? 3 : 5;

    std::cout << "Iniciando treinamento ShaderCPU V7.7 REAL ("
              << (quick ? "modo rapido" : (std::to_string(opts.budget_seconds / 60) + " min"))
              << ")...\n";

    auto cb = [](int pct, double elapsed, double budget, const std::string& stage, const std::string& detail) {
        const int e = static_cast<int>(elapsed);
        const int b = static_cast<int>(budget);
        std::cout << "[" << std::setw(3) << pct << "%] "
                  << std::setw(2) << std::setfill('0') << (e / 60) << ":"
                  << std::setw(2) << (e % 60) << " / "
                  << std::setw(2) << (b / 60) << ":"
                  << std::setw(2) << (b % 60) << std::setfill(' ')
                  << " | " << stage << " (" << detail << ")\n";
    };

    auto res = shadercpu::v75::runTrainingV75(profilePath, opts, cb);
    if (res.cancelled) {
        std::cerr << "Treinamento cancelado pelo usuario.\n";
        return 1;
    }
    if (!res.ok) {
        std::cerr << "Falha no treinamento ShaderCPU V7.7 REAL.\n";
        return 2;
    }

    std::string err;
    if (!shadercpu::v75::saveBinaryProfileV4(profilePath, res.profile, err)) {
        std::cerr << "Erro ao salvar SHCP v4 (" << profilePath << "): " << err << "\n";
        return 3;
    }
    const auto plan = shadercpu::v76::compileDispatchPlanV5(res.profile, res.profile.isa);
    const std::string planPath = profilePath + ".plan";
    if (!shadercpu::v76::saveDispatchPlanV5(planPath, plan, err)) {
        std::cerr << "Aviso: nao foi possivel salvar plano SHCP v5 (" << planPath << "): " << err << "\n";
    }
    if (!reportPath.empty()) {
        if (!shadercpu::v75::saveReportV4(reportPath, res.profile, err)) {
            std::cerr << "Aviso: nao foi possivel salvar relatorio: " << err << "\n";
        }
    }

    std::cout << "\n" << res.profile.notes << "\n";
    std::cout << "Plano O(1) SHCP v5: " << plan.summary << " -> " << planPath << "\n";
    std::cout << "Salvo em: " << profilePath
              << " | CRC32: 0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
              << shadercpu::v75::computeProfileCrc32V4(res.profile) << std::dec << std::setfill(' ') << "\n";
    if (!reportPath.empty()) std::cout << "Relatorio: " << reportPath << "\n";
    return 0;
}

static int runInspect(const std::string& profilePath) {
    shadercpu::v75::BinaryProfileV4 p4{};
    bool migrated = false;
    std::string err;
    if (!shadercpu::v75::loadBinaryProfileV4OrMigrate(profilePath, p4, migrated, err)) {
        std::cerr << "Perfil invalido (" << profilePath << "): " << err << "\n";
        return 2;
    }
    std::cout << "=== SHCP v4 Profile Inspection ===\n";
    std::cout << "Generation  : #" << p4.training_generation
              << (migrated ? " (migrado de SHCP v3)" : "") << "\n";
    std::cout << "Hardware    : " << p4.hardware.cpu_brand
              << " (" << p4.hardware.active_physical_cores << "C/"
              << p4.hardware.active_logical_threads << "T, L3=" << p4.hardware.l3_mb << " MB)\n";
    std::cout << "ISA         : " << shadercpu::v75::formatIsaSummary(p4.isa) << "\n";
    std::cout << "DRAM Buffer : " << p4.lab_meta.dram_buffer_mb << " MB | >2x LLC: "
              << (p4.lab_meta.dram_exceeds_llc ? "SIM" : "NAO") << "\n";
    std::cout << "Gate        : " << (p4.passes_conservative_gate ? "PASS" : "HOLD") << "\n";
    std::cout << "Notas       : " << p4.notes << "\n";
    return 0;
}

static int runSelfTest() {
    const std::string tmpProf = "shadercpu_v76_selftest.bin";
    const std::string tmpRep = "shadercpu_v76_selftest.txt";
    int rc = runTrain(tmpProf, tmpRep, true, 0);
    if (rc != 0) return rc;
    rc = runInspect(tmpProf);
    std::remove(tmpProf.c_str());
    std::remove((tmpProf + ".plan").c_str());
    std::remove(tmpRep.c_str());
    return rc;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 0;
    }
    std::string cmd = argv[1];
    std::string profilePath = shadercpu::kDefaultProfileFilename;
    std::string reportPath = "X99_OPT_REPORT.txt";
    bool quick = false;
    int minutes = 10;

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--quick") quick = true;
        else if (a == "--minutes" && i + 1 < argc) minutes = std::atoi(argv[++i]);
        else if (a == "--profile" && i + 1 < argc) profilePath = argv[++i];
        else if (a == "--report" && i + 1 < argc) reportPath = argv[++i];
    }

    if (cmd == "--diagnose") return runDiagnose();
    if (cmd == "--train") return runTrain(profilePath, reportPath, quick, minutes);
    if (cmd == "--inspect") return runInspect(profilePath);
    if (cmd == "--lab") {
        const auto hw = shadercpu::detectHardware();
        const std::uint32_t llcMb = hw.l3_mb > 0 ? hw.l3_mb : 35u;
        const auto lab = shadercpu::runCacheAndMemoryLabV75((int)hw.active_physical_cores, llcMb, quick);
        const auto eu = shadercpu::measureExecutionUnitsFull(quick);
        std::cout << std::fixed << std::setprecision(2)
                  << "=== ShaderCPU V7.7 REAL Lab (LLC-aware) ===\n"
                  << "Latency (ns): L1=" << lab.l1_ns << " L2=" << lab.l2_ns << " L3=" << lab.l3_ns
                  << " DRAM-R=" << lab.dram_read_ns << " DRAM-W=" << lab.dram_write_ns << " TLB=" << lab.tlb_ratio << "x\n"
                  << "BW (GB/s)   : L1=" << lab.l1_bw_gbps << " L2=" << lab.l2_bw_gbps << " L3=" << lab.l3_bw_gbps
                  << " RAM-R=" << lab.dram_read_bw_gbps << " RAM-W=" << lab.dram_write_bw_gbps << " Rand=" << lab.dram_rand_bw_gbps << "\n"
                  << "Contention  : L3_shared=" << lab.l3_contention_ratio << "x PingPong=" << lab.core_pingpong_ns
                  << "ns FalseShare=" << lab.false_sharing_penalty << "x Barrier=" << lab.barrier_sync_us << "us\n"
                  << "Exec (Mops) : INT=" << eu.int_mops << " INT-dep=" << eu.int_dep_mops << " FP=" << eu.fp_scalar_mops
                  << " SSE=" << eu.sse_mops << "(n=" << (int)eu.sse_native << ")"
                  << " AVX2=" << eu.avx2_mops << "(n=" << (int)eu.avx2_native << ")"
                  << " FMA=" << eu.fma_mops << "(n=" << (int)eu.fma_native << ")\n";
        return 0;
    }
    if (cmd == "--kernels" || cmd == "--game-kernels") {
        const auto hw = shadercpu::detectHardware();
        const auto isa = shadercpu::v75::detectIsaCapabilities();
        shadercpu::v75::PersistentWorkerPool pool(std::max<std::size_t>(1, hw.active_physical_cores));
        std::cout << std::fixed << std::setprecision(2) << "=== 11 Modular CPU Kernels (Persistent Pool) ===\n";
        for (std::size_t i = 0; i < shadercpu::v75::kNumKernelClasses; ++i) {
            shadercpu::v75::KernelConfig cfg{};
            cfg.workers = std::max<std::size_t>(1, hw.active_physical_cores / 2);
            cfg.strategy = (i >= 8) ? shadercpu::v75::SchedStrategy::WorkStealing : shadercpu::v75::SchedStrategy::Serial;
            cfg.target = static_cast<shadercpu::v75::IsaTarget>(isa.max_target);
            auto r = shadercpu::v75::runKernelOnce(static_cast<shadercpu::v75::KernelClass>(i), cfg, pool, isa, 0x1234 + i, quick ? 3 : 5, quick);
            std::cout << std::left << std::setw(16) << shadercpu::v75::kernelClassName(static_cast<shadercpu::v75::KernelClass>(i))
                      << " isa=" << shadercpu::v75::isaTargetName(r.used_target)
                      << " strat=" << shadercpu::v75::schedStrategyName(r.used_strategy)
                      << " med=" << r.stats.median << "us"
                      << " (±" << r.stats.uncertainty_hw_pct << "%)\n";
        }
        return 0;
    }
    if (cmd == "--selftest") return runSelfTest();
    printUsage();
    return 1;
}
