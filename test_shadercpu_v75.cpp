#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../core/shadercpu_v75_isa.hpp"
#include "../core/shadercpu_v75_pool.hpp"
#include "../core/shadercpu_v75_stats.hpp"
#include "../core/shadercpu_v75_kernels.hpp"
#include "../core/shadercpu_v75_profiles.hpp"
#include "../core/shadercpu_v75_observer.hpp"
#include "../core/shadercpu_v75_engine.hpp"
#include "../core/shadercpu_v7_f1_policy.hpp"
#include "../core/shadercpu_v7_win_runtime.hpp"

using namespace shadercpu;
using namespace shadercpu::v75;

static void testIsaDispatch() {
    auto caps = detectIsaCapabilities();
    assert(isTargetSupported(IsaTarget::ReferenceScalar, caps));
    // Safe fallback must never select an unsupported target
    auto chosen = selectSafeTarget(IsaTarget::AVX2_FMA, caps);
    assert(isTargetSupported(chosen, caps));
    IsaCapabilities empty{};
    assert(selectSafeTarget(IsaTarget::AVX2_FMA, empty) == IsaTarget::ReferenceScalar);
    std::printf("[PASS] testIsaDispatch (%s)\n", formatIsaSummary(caps).c_str());
}

static void testPersistentPool() {
    PersistentWorkerPool pool(4);
    assert(pool.workerCount() == 4);
    const std::size_t N = 500;
    const SchedStrategy strats[] = {
        SchedStrategy::Serial,
        SchedStrategy::Static,
        SchedStrategy::WorkStealing,
        SchedStrategy::ClusterLocal
    };
    for (auto st : strats) {
        std::vector<std::atomic<int>> hits(N);
        for (std::size_t i = 0; i < N; ++i) hits[i].store(0, std::memory_order_relaxed);
        auto m = pool.parallelFor(N, 4, 8, st, [&](std::size_t /*wid*/, std::size_t tidx) {
            hits[tidx].fetch_add(1, std::memory_order_relaxed);
        });
        assert(m.tasks_executed == N);
        for (std::size_t i = 0; i < N; ++i) {
            assert(hits[i].load(std::memory_order_relaxed) == 1);
        }
    }
    std::printf("[PASS] testPersistentPool\n");
}

static void testStatsAndPromotionGate() {
    auto base = computeSampleStats({100.0, 101.0, 99.5, 100.5, 100.2, 99.8, 100.1});
    auto better = computeSampleStats({85.0, 86.0, 84.5, 85.5, 85.2, 84.8, 85.1});
    auto noisy = computeSampleStats({98.0, 99.0, 97.5, 102.0, 101.0, 98.5, 99.5});
    auto worse = computeSampleStats({120.0, 121.0, 119.0, 122.0, 120.5, 119.5, 121.0});
    assert(base.median > 99.0 && base.median < 101.0);
    assert(base.uncertainty_hw_pct >= 0.0 && base.uncertainty_hw_pct < 5.0);

    auto rProm = evaluateLowerIsBetterAB(base, better, 3.0, 10.0, true);
    assert(rProm.verdict == PromotionVerdict::Promote);
    auto rNoIndep = evaluateLowerIsBetterAB(base, better, 3.0, 10.0, false);
    assert(rNoIndep.verdict == PromotionVerdict::Hold);
    auto rHold = evaluateLowerIsBetterAB(base, noisy, 3.0, 10.0, true);
    assert(rHold.verdict == PromotionVerdict::Hold);
    auto rRej = evaluateLowerIsBetterAB(base, worse, 3.0, 10.0, true);
    assert(rRej.verdict == PromotionVerdict::Reject);
    std::printf("[PASS] testStatsAndPromotionGate\n");
}

static void testShcpV4AndMigration() {
    // Save a dummy SHCP v3 file first
    BinaryProfileV3 v3{};
    initProfileV3(v3);
    v3.training_generation = 7;
    v3.hardware.l3_mb = 35;
    v3.hardware.active_physical_cores = 14;
    v3.hardware.active_logical_threads = 28;
    v3.created_unix_utc = 1700000000ULL;
    v3.profiles[static_cast<std::size_t>(ProfileId::GamingMixed)].winner_config.worker_count = 10;
    std::string err;
    const std::string p3 = "/tmp/test_shcp_v3_to_v4.bin";
    if (!saveBinaryProfileV3(p3, v3, err)) { std::printf("saveV3 err: %s\n", err.c_str()); assert(false); }

    BinaryProfileV4 migrated{};
    bool didMigrate = false;
    assert(loadBinaryProfileV4OrMigrate(p3, migrated, didMigrate, err));
    assert(didMigrate == true);
    assert(migrated.header.version == kShcpV4Version);
    assert(migrated.restore_policy.migrated_from_v3 == 1);
    assert(migrated.restore_policy.allow_bg_opt_in_throttle == 0);
    assert(migrated.lab_meta.dram_exceeds_llc == 0); // v3's 32 MB < 2 * 35 MB LLC!
    assert(migrated.kernels[static_cast<std::size_t>(KernelClass::MixedWorkload)].validated_independent == 0);

    // Save SHCP v4 and reload natively (no migration)
    const std::string p4 = "/tmp/test_shcp_v4.bin";
    assert(saveBinaryProfileV4(p4, migrated, err));
    BinaryProfileV4 reloaded{};
    didMigrate = true;
    assert(loadBinaryProfileV4OrMigrate(p4, reloaded, didMigrate, err));
    assert(didMigrate == false);
    assert(reloaded.training_generation == 7);

    // Corrupt 1 byte and verify CRC32 rejects it
    std::FILE* f = std::fopen(p4.c_str(), "r+b");
    assert(f != nullptr);
    std::fseek(f, 64, SEEK_SET);
    unsigned char b = 0;
    assert(std::fread(&b, 1, 1, f) == 1);
    b ^= 0xFF;
    std::fseek(f, 64, SEEK_SET);
    assert(std::fwrite(&b, 1, 1, f) == 1);
    std::fclose(f);
    BinaryProfileV4 bad{};
    assert(!loadBinaryProfileV4(p4, bad, err));
    std::remove(p3.c_str());
    std::remove(p4.c_str());
    std::printf("[PASS] testShcpV4AndMigration\n");
}

static void testF1ReconnectAndOptInBg() {
    BinaryProfileV4 p4{};
    p4.hardware.active_physical_cores = 14;
    p4.exec_units.fp_scalar_mops = 100.0;
    p4.exec_units.avx2_mops = 999.0; // should be ignored because avx2_native == 0!
    p4.exec_units.avx2_native = 0;
    auto dBase = computeF1RuntimeDecisionFromV4(p4, 14, false, true);
    assert(dBase.simd_phys_isolate == false);
    assert(dBase.summary.find("K11-VAL") == std::string::npos);

    auto& mixed = p4.kernels[static_cast<std::size_t>(KernelClass::MixedWorkload)];
    mixed.validated_independent = 1;
    mixed.verdict = static_cast<std::uint8_t>(PromotionVerdict::Promote);
    mixed.winner_workers = 10;
    auto& simd = p4.kernels[static_cast<std::size_t>(KernelClass::SimdVector)];
    simd.validated_independent = 1;
    simd.verdict = static_cast<std::uint8_t>(PromotionVerdict::Promote);
    auto dVal = computeF1RuntimeDecisionFromV4(p4, 14, false, true);
    assert(dVal.max_physical_hints == 10);
    assert(dVal.simd_phys_isolate == true);
    assert(dVal.summary.find("K11-VAL") != std::string::npos);
    assert(dVal.summary.find("SIMD-VAL") != std::string::npos);

    // Explicit opt-in positive allowlist check
    std::vector<std::string> allow = {"chrome.exe", "csrss.exe"};
    assert(!isBgThrottleAllowedOptIn("chrome.exe", false, allow)); // opt-in OFF
    assert(!isBgThrottleAllowedOptIn("discord.exe", true, allow)); // not in allowlist
    assert(!isBgThrottleAllowedOptIn("csrss.exe", true, allow));   // essential OS process ALWAYS blocked
    assert(isBgThrottleAllowedOptIn("chrome.exe", true, allow));   // allowed only when opt-in + listed + non-essential
    std::printf("[PASS] testF1ReconnectAndOptInBg\n");
}

static void testObserverLoop() {
    ObserverConfig cfg{};
    cfg.cooldown_ms = 2000;
    cfg.regress_strikes_to_revert = 3;
    cfg.frametime_regress_pct = 5.0;
    AdaptiveObserverLoop obs(cfg);

    obs.reset({1000, 200.0, 10, 50, true, 11.0, 16.0});
    std::string reason;
    assert(obs.evaluate({1500, 200.0, 12, 55, true, 11.2, 16.2}, &reason) == ObserverAction::KeepPolicy);
    assert(obs.evaluate({2000, 200.0, 12, 55, true, 12.5, 18.0}, &reason) == ObserverAction::NoChange); // strike 1
    assert(obs.evaluate({2500, 200.0, 12, 55, true, 12.5, 18.0}, &reason) == ObserverAction::NoChange); // strike 2
    assert(obs.evaluate({3000, 200.0, 12, 55, true, 12.5, 18.0}, &reason) == ObserverAction::RevertPolicy); // strike 3 -> revert
    assert(obs.evaluate({3500, 200.0, 12, 55, true, 11.0, 16.0}, &reason) == ObserverAction::CooldownActive);
    assert(obs.evaluate({5500, 200.0, 12, 55, true, 11.0, 16.0}, &reason) == ObserverAction::KeepPolicy);
    // Without frametime telemetry, must NOT invent FPS regression
    assert(obs.evaluate({6000, 150.0, 15, 60, false, 0.0, 0.0}, &reason) == ObserverAction::KeepPolicy);
    std::printf("[PASS] testObserverLoop\n");
}

static void testEndToEndTrainingQuick() {
    TrainingOptionsV75 opts{};
    opts.quick_mode = true;
    opts.budget_seconds = 60;
    opts.base_repetitions = 3;
    opts.detected_llc_mb = 35;
    auto tr = runTrainingV75("", opts);
    assert(tr.ok);
    assert(!tr.cancelled);
    assert(tr.profile.header.version == kShcpV4Version);
    assert(tr.profile.lab_meta.dram_exceeds_llc == 1);
    assert(tr.profile.lab_meta.dram_buffer_mb >= 70);
    // Verify NO hardcoded Beneficial Windows experiments
    for (std::uint16_t i = 0; i < tr.profile.num_win_experiments; ++i) {
        assert(tr.profile.win_experiments[i].classification != static_cast<std::uint8_t>(ExperimentClass::Beneficial));
    }
    std::string err;
    const std::string rp = "/tmp/test_v75_report.txt";
    assert(saveReportV4(rp, tr.profile, err));
    std::remove(rp.c_str());
    std::printf("[PASS] testEndToEndTrainingQuick (%s)\n", tr.profile.notes);
}

int main() {
    testIsaDispatch();
    testPersistentPool();
    testStatsAndPromotionGate();
    testShcpV4AndMigration();
    testF1ReconnectAndOptInBg();
    testObserverLoop();
    testEndToEndTrainingQuick();
    std::printf("\nALL V7.5 C++ TESTS PASSED!\n");
    return 0;
}
