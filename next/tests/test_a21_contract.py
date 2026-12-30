from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
s=(ROOT/"tools/A2_1_BackgroundMemoryLease.cpp").read_text(encoding="utf-8")
d=(ROOT/"docs/ENGINEERING_STAGE_A2_1_BACKGROUND_MEMORY_PRIORITY.md").read_text(encoding="utf-8")
assert "--allow" in s and "g_allowNames.empty() && g_allowPaths.empty()" in s
assert "if(!g_apply)" in s and "--apply" in s
assert "ThreadMemoryPriority" in s and "MEMORY_PRIORITY_LOW" in s
assert "GetThreadInformation" in s and "SetThreadInformation" in s
assert "g_leases" in s and "static void restore()" in s
assert "pid==foreground" in s and "visibleWindow(pid)" in s
assert "does NOT alter" in s or "Não altera" in d
assert "does not reserve RAM" in d and "Dry-run" in d
print("A2.1 contract: PASS")

# A2.1-HF1: periodic reconciliation must discover hot-added TIDs and avoid a 16-thread cap.
sel=(ROOT/"core/rb_hot_thread_select.hpp").read_text(encoding="utf-8")
test=(ROOT/"tests/test_hot_thread_select.cpp").read_text(encoding="utf-8")
assert "kMaxSelectedThreads" not in sel  # detection is workload-driven, not capped at 32
assert "MsgWaitForMultipleObjects(2,waits,FALSE,1000,QS_ALLINPUT)" in s
assert "reconcileForForeground(current)" in s
assert "candidates.emplace(te.th32ThreadID,Candidate{pid,created,path})" in s
assert "GetExitCodeThread" in s
assert "processCreated" in s
assert "GetProcessTimes" in s and "GetProcessIdOfThread" in s
assert "GetFullPathNameW" in s and "g_allowPaths" in s
assert "uncapped detection" in test and "96u" in test
print("A2.1-HF1 hot-add + uncapped hot-thread detection contract: PASS")
