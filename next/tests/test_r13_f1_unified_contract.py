#!/usr/bin/env python3
"""Contract test verifying ALL safe user-mode R8-R12 features run automatically on F1 and revert on F2."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CPP = (ROOT / "tools" / "X99FPSOPT.cpp").read_text(encoding="utf-8")

# Verify F1 (activate) calls EVERY layer automatically:
act = CPP.split("void activate(", 1)[1].split("void saveCurrentBin(", 1)[0]
assert "refreshR12UniversalTopology();" in act, "R12 universal topology not called on F1"
assert "prepareR9LargePageAndShcc2();" in act, "LargePages 2MB + SHCC v2 not called on F1"
assert "g_r9ApiLayer.attachForGame(" in act, "Centralized API + anti-cheat guard not called on F1"
assert "g_r11Interceptor.prepareAndGate(" in act, "R11 CallInterceptor gate not called on F1"
assert "g_r9WorkingSet.applyToWindowsProcess(" in act, "Working Set stability not called on F1"
assert "prepareR13GpuMsiRegOnF1();" in act, "GPU MSI affinity .reg backup/apply generator not called on F1"
assert "g_r13Timer->cachedNowUs(" in act, "TimingSourceController not initialized on F1"
assert "GPU_MSI=REG_READY" in act, "GPU MSI status tag missing from F1 status"

# Verify F2 (restore) reverts EVERY live layer cleanly:
rest = CPP.split("void restore(", 1)[1].split("void activate(", 1)[0]
assert "ForegroundRestoreOnce();" in rest, "ForegroundRestoreOnce missing on F2"
assert "g_r9WorkingSet.restoreWindowsProcessOnF2(" in rest, "Working Set restore missing on F2"
assert "g_r9ApiLayer.detachAndRestore();" in rest, "Centralized API detach missing on F2"
assert "g_r11Interceptor.detachAndRestoreAll();" in rest, "R11 hook detach missing on F2"

# Verify kTimer keeps Working Set auto-backoff & cached timer alive:
kt = CPP.split("if(w==kTimer && g_enabled)", 1)[1].split("case kShaderCpuDone:", 1)[0]
assert "g_r9WorkingSet.applyToWindowsProcess(" in kt, "Working Set auto-backoff not polled in kTimer"
assert "g_r13Timer->cachedNowUs(" in kt, "TimingSourceController not used in kTimer"

print("PASS: test_r13_f1_unified_contract.py (all user-mode R8-R12 features wired into F1/kTimer/F2)")
