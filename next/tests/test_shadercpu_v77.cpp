#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "../core/shadercpu_v77_adaptive.hpp"
#include "../core/shadercpu_v75_engine.hpp"

using namespace shadercpu;
using namespace shadercpu::v75;
using namespace shadercpu::v76;
using namespace shadercpu::v77;

static void testBroadwellDieAndSmt() {
    bool asym = false;
    // LCC <= 8C MUST be rejected
    assert(classifyBroadwellDie(4, 8, &asym) == BroadwellDie::RejectedLcc);
    assert(classifyBroadwellDie(8, 16, &asym) == BroadwellDie::RejectedLcc);
    // MCC 10-14C (E5-2680 v4 = 14C/28T)
    assert(classifyBroadwellDie(10, 20, &asym) == BroadwellDie::Mcc && !asym);
    assert(classifyBroadwellDie(14, 28, &asym) == BroadwellDie::Mcc && !asym);
    assert(classifyBroadwellDie(14, 14, &asym) == BroadwellDie::Mcc && !asym); // SMT OFF
    // Asymmetric SMT (threads != cores && threads != 2*cores)
    assert(classifyBroadwellDie(14, 20, &asym) == BroadwellDie::Mcc && asym);
    // HCC 16-22C (up to E5-2699A v4 = 22C/44T)
    assert(classifyBroadwellDie(16, 32, &asym) == BroadwellDie::Hcc && !asym);
    assert(classifyBroadwellDie(22, 44, &asym) == BroadwellDie::Hcc && !asym);
    assert(classifyBroadwellDie(22, 22, &asym) == BroadwellDie::Hcc && !asym);
    // Invalid topologies
    assert(classifyBroadwellDie(0, 0, &asym) == BroadwellDie::Invalid);
    assert(classifyBroadwellDie(14, 10, &asym) == BroadwellDie::Invalid);
    assert(classifyBroadwellDie(14, 30, &asym) == BroadwellDie::Invalid);
    std::printf("[PASS] testBroadwellDieAndSmt\n");
}

static void testGameAdaptiveIntelligence() {
    // Empty -> UnknownInsufficientData
    GameTelemetryInput g0{};
    auto a0 = classifyGameBehaviorV77(g0);
    assert(a0.bound_class == GameBoundClass::UnknownInsufficientData && a0.inconclusive);

    // GPU_BOUND ONLY when external GPU counter exists!
    GameTelemetryInput g1{};
    g1.thread_cpu_deltas_desc = {40.0, 20.0, 10.0};
    g1.has_external_gpu_util = false;
    g1.external_gpu_util_pct = 99.0; // must be ignored when flag is false!
    assert(classifyGameBehaviorV77(g1).bound_class != GameBoundClass::GpuBound);
    g1.has_external_gpu_util = true;
    g1.has_frametime = true;
    assert(classifyGameBehaviorV77(g1).bound_class == GameBoundClass::GpuBound);

    // SchedulingBound
    GameTelemetryInput g2{};
    g2.thread_cpu_deltas_desc = {30.0, 28.0, 20.0};
    g2.migrations = 600;
    g2.context_switches = 3000;
    assert(classifyGameBehaviorV77(g2).bound_class == GameBoundClass::SchedulingBound);

    // MemoryBound under parallel load + low RAM/L3 ratio
    GameTelemetryInput g3{};
    g3.thread_cpu_deltas_desc = {18.0, 17.0, 16.0, 15.0, 14.0, 12.0};
    g3.lab_ram_to_l3_bw_ratio = 0.25;
    assert(classifyGameBehaviorV77(g3).bound_class == GameBoundClass::MemoryBound);

    // SingleThreadBound
    GameTelemetryInput g4{};
    g4.thread_cpu_deltas_desc = {80.0, 10.0, 5.0};
    assert(classifyGameBehaviorV77(g4).bound_class == GameBoundClass::SingleThreadBound);

    // CacheLlcBound
    GameTelemetryInput g5{};
    g5.thread_cpu_deltas_desc = {30.0, 28.0, 20.0};
    g5.lab_l3_contention_ratio = 1.45;
    assert(classifyGameBehaviorV77(g5).bound_class == GameBoundClass::CacheLlcBound);
    std::printf("[PASS] testGameAdaptiveIntelligence\n");
}

static void testMultiObjectiveLearning() {
    MultiObjectiveMetrics base{true, 86.0, 67.0, 58.0, 13.5, 16.5, 2.0, 55.0, 23.0};
    // Avg FPS went UP (+5%), BUT 1% lows DROPPED (-6%) -> MUST REJECT!
    MultiObjectiveMetrics badLows{true, 90.3, 63.0, 54.0, 14.2, 18.0, 3.0, 56.0, 24.0};
    assert(evaluateMultiObjectiveAB(base, badLows).verdict == PromotionVerdict::Reject);

    // Better 1%/0.1% lows + better p99 -> PROMOTE!
    MultiObjectiveMetrics good{true, 87.5, 72.0, 63.0, 12.8, 15.2, 1.6, 55.0, 23.0};
    assert(evaluateMultiObjectiveAB(base, good).verdict == PromotionVerdict::Promote);

    // Missing real frametime data -> HOLD (never invent gains!)
    MultiObjectiveMetrics noData{};
    assert(evaluateMultiObjectiveAB(base, noData).verdict == PromotionVerdict::Hold);
    std::printf("[PASS] testMultiObjectiveLearning\n");
}

static void testPerGameStoreAndAdaptivePolling() {
    PerGameAdaptiveStore store;
    PerGameAdaptiveRecord r{};
    r.exe_lower = "tlou-i.exe";
    r.cpu_family = 6;
    r.cpu_model = 0x4F;
    r.active_phys_cores = 14;
    r.last_bound_class = GameBoundClass::MixedBound;
    r.promoted = true;
    store.upsert(r);
    assert(store.findCompatible("tlou-i.exe", 6, 0x4F, 14) != nullptr);
    assert(store.findCompatible("tlou-i.exe", 6, 0x4F, 18) == nullptr); // changed core count!
    assert(store.findCompatible("tlou-i.exe", 6, 0x3F, 14) == nullptr); // changed CPU model!

    AdaptivePollingController poll(500, 4000);
    assert(poll.currentIntervalMs() == 500);
    poll.nextIntervalMs(true);
    poll.nextIntervalMs(true);
    assert(poll.nextIntervalMs(true) == 1000); // backs off when stable
    assert(poll.nextIntervalMs(true) == 2000);
    assert(poll.nextIntervalMs(true) == 4000); // caps at idleMs
    assert(poll.nextIntervalMs(false) == 500); // snaps back fast on change
    std::printf("[PASS] testPerGameStoreAndAdaptivePolling\n");
}

static void testF1ShcpV5EndToEnd() {
    TrainingOptionsV75 opts{};
    opts.quick_mode = true;
    opts.budget_seconds = 30;
    opts.base_repetitions = 3;
    opts.detected_llc_mb = 35;
    auto tr = runTrainingV75("", opts);
    assert(tr.ok);

    auto isa = detectIsaCapabilities();
    auto plan = compileDispatchPlanV5(tr.profile, isa);
    // Simulate a real Broadwell-EP E5-2680 v4 (6/0x4F, 14C/28T)
    plan.cpu_family = 6;
    plan.cpu_model = 0x4F;
    plan.active_physical_cores = 14;

    GameTelemetryInput g{};
    g.thread_cpu_deltas_desc = {35.0, 28.0, 20.0, 10.0};
    auto assess = classifyGameBehaviorV77(g);

    // 1. LCC <= 8C must be rejected
    auto rej = buildF1ExecutionPlanV77(plan, isa, 6, 0x4F, 8, 16, InterventionLevel::Adaptive, assess);
    assert(!rej.valid);

    // 2. Conservative mode = observe only, zero hints
    auto cons = buildF1ExecutionPlanV77(plan, isa, 6, 0x4F, 14, 28, InterventionLevel::Conservative, assess);
    assert(cons.valid && cons.keep_all_cores_free && !cons.apply_reversible_hints);

    // 3. Adaptive mode = ALL CORES FREE, SHCP v5 consumed directly
    auto adap = buildF1ExecutionPlanV77(plan, isa, 6, 0x4F, 14, 28, InterventionLevel::Adaptive, assess);
    assert(adap.valid && adap.keep_all_cores_free && adap.apply_reversible_hints && adap.hint_thread_budget >= 1);
    assert(adap.summary.find("ALL_FREE") != std::string::npos);

    // 4. Hardware mismatch must be rejected
    auto bad = buildF1ExecutionPlanV77(plan, isa, 6, 0x4F, 22, 44, InterventionLevel::Adaptive, assess);
    assert(!bad.valid);
    std::printf("[PASS] testF1ShcpV5EndToEnd (%s)\n", adap.summary.c_str());
}

int main() {
    testBroadwellDieAndSmt();
    testGameAdaptiveIntelligence();
    testMultiObjectiveLearning();
    testPerGameStoreAndAdaptivePolling();
    testF1ShcpV5EndToEnd();
    std::printf("\nALL V7.7 C++ TESTS PASSED!\n");
    return 0;
}
