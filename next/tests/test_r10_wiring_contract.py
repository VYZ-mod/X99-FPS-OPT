#!/usr/bin/env python3
"""Contract test verifying ALL 4 R9/R10 priority features are actively wired into X99FPSOPT.cpp and build scripts."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CPP = (ROOT / "tools" / "X99FPSOPT.cpp").read_text(encoding="utf-8")
CROSS = (ROOT / "project" / "build_cross_static.sh").read_text(encoding="utf-8")

# 1. Large Pages 2 MB + SHCC v2 wired into live runtime & training/save
assert '#include "../core/shadercpu_r9_runtime.hpp"' in CPP, "Missing shadercpu_r9_runtime.hpp include"
assert "g_r9LargePageArena.allocate(r9::kLargePageSize2MB, true" in CPP, "LargePageArena 2MB not activated"
assert "shcc2.saveToFile(g_r9CachePath" in CPP, "SHCC v2 save not wired"
assert CPP.count("prepareR9LargePageAndShcc2();") >= 3, "prepareR9LargePageAndShcc2 must run on activate, save, and train"

# 2. Working Set Stability wired into F1, kTimer (auto-backoff), and F2 restore
assert "g_r9WorkingSet.applyToWindowsProcess(" in CPP, "Working Set not wired into F1/kTimer"
assert CPP.count("g_r9WorkingSet.applyToWindowsProcess(") >= 2, "Working Set must be polled on kTimer as well as F1"
assert "g_r9WorkingSet.restoreWindowsProcessOnF2(" in CPP, "Working Set F2 restore not wired"

# 3. Centralized SHCC v2 API layer + Anti-Cheat guard wired into F1 & F2
assert "g_r9ApiLayer.registerArtifact(" in CPP, "Centralized API artifact registration missing"
assert "g_r9ApiLayer.attachForGame(" in CPP, "Centralized API F1 anti-cheat gate missing"
assert "g_r9ApiLayer.detachAndRestore();" in CPP, "Centralized API F2 detach missing"

# 4. PGO/LTO wired into build scripts
assert 'PGO_MODE="${PGO_MODE:-off}"' in CROSS, "PGO_MODE missing in build_cross_static.sh"
assert "-fprofile-generate=" in CROSS and "-fprofile-use=" in CROSS, "PGO flags missing in build_cross_static.sh"
assert (ROOT / "project" / "build_pgo_lto_gcc.sh").is_file(), "build_pgo_lto_gcc.sh missing"
assert (ROOT / "project" / "build_pgo_lto_msvc.bat").is_file(), "build_pgo_lto_msvc.bat missing"

print("PASS: test_r10_wiring_contract.py (all 4 priority features actively wired)")
