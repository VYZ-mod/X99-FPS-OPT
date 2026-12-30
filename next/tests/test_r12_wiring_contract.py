#!/usr/bin/env python3
"""Contract test verifying R12 universal Broadwell-EP extensions are integrated into X99FPSOPT.cpp and vcxproj."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CPP = (ROOT / "tools" / "X99FPSOPT.cpp").read_text(encoding="utf-8")
VCX = (ROOT / "project" / "X99FPSOPT_Combined.vcxproj").read_text(encoding="utf-8")

assert '#include "../core/shadercpu_r12_broadwell.hpp"' in CPP, "Missing shadercpu_r12_broadwell.hpp include"
assert "probeUniversalX99V4Topology()" in CPP, "Dynamic universal topology probe not wired"
assert "buildUnifiedWorkloadPolicy(" in CPP, "Unified 8-class workload policy not wired"
assert "shadercpu_r12_broadwell.hpp" in VCX, "Header not registered in vcxproj"
assert (ROOT / "core" / "shadercpu_r11_hook.hpp").is_file(), "R11 hook header missing"
assert (ROOT / "core" / "shadercpu_r9_runtime.hpp").is_file(), "R9 runtime header missing"
assert (ROOT / "core" / "shadercpu_r8_native.hpp").is_file(), "R8 native header missing"

print("PASS: test_r12_wiring_contract.py (universal Broadwell-EP R12 integrated)")
