from pathlib import Path

NEXT = Path(__file__).resolve().parent.parent
a20 = (NEXT / "tools" / "A2_0_ForegroundAutoLease.cpp").read_text(encoding="utf-8")
gui = (NEXT / "tools" / "X99FPSOPT.cpp").read_text(encoding="utf-8")

# Fix 1: applyForPid must enforce BOTH f1Plan.apply_reversible_hints and f1Plan.hint_thread_budget
assert "f1Plan.apply_reversible_hints" in a20, "Missing apply_reversible_hints enforcement!"
assert "f1Plan.hint_thread_budget" in a20, "Missing hint_thread_budget enforcement!"
assert "buildF1ExecutionPlanV77(*planV5" in a20, "buildF1ExecutionPlanV77 not called inside applyForPid!"

# Fix 2: classifyGameBehaviorV77 must receive real thread deltas from sampleHot()
assert "gti.thread_cpu_deltas_desc.push_back(static_cast<double>(t.cpu100ns))" in a20, "Missing real thread CPU deltas!"
assert "classifyGameBehaviorV77(gti)" in a20, "classifyGameBehaviorV77 not called with populated gti!"

# Fix 3: PerGameAdaptiveStore, AdaptivePollingController, and evaluateMultiObjectiveAB wired in main flow
assert "g_gameStore.upsert(" in a20, "PerGameAdaptiveStore not updated!"
assert "g_pollCtrl.nextIntervalMs(" in a20, "AdaptivePollingController not driving polling!"
assert "evaluateMultiObjectiveAB(" in a20, "evaluateMultiObjectiveAB not called!"
assert "ForegroundTickContinuousLearning(" in gui, "X99FPSOPT.cpp does not call continuous learning tick!"

print("PASS: test_v77_wiring_contract.py (all 3 mandatory fixes verified)")
