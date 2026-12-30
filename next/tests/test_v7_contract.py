from pathlib import Path

root = Path(__file__).resolve().parents[1]
gui = (root / "tools" / "X99FPSOPT.cpp").read_text(encoding="utf-8")
i18n = (root / "core" / "shadercpu_i18n.hpp").read_text(encoding="utf-8")
ui = gui + i18n
a20 = (root / "tools" / "A2_0_ForegroundAutoLease.cpp").read_text(encoding="utf-8")
cli = (root / "tools" / "ShaderCPU.cpp").read_text(encoding="utf-8")
vcx = (root / "project" / "X99FPSOPT_Combined.vcxproj").read_text(encoding="utf-8")

# No Pairlat
for name, txt in [("GUI", gui), ("A2.0", a20), ("CLI", cli)]:
    assert "pairlat" not in txt.lower() or "no pairlat" in txt.lower() or "sem pairlat" in txt.lower(), f"Unexpected Pairlat in {name}"
assert not (root / "tools" / "pairlat.cpp").exists()

# No Module A / B exposed in UI
for forbidden in ["Módulo A", "Modulo A", "Módulo B", "Modulo B", "MODULE A", "MODULE B"]:
    assert forbidden not in gui, f"Forbidden UI string found: {forbidden}"

# v7.1 GUI checks
for required in [
    "kBudgetCombo",
    "TREINAR", "SALVAR BIN", "ATIVAR (ou F1)", "AUTO (detectar jogo)",
    "kProgressClass", "progressWndProc",
    "GetAsyncKeyState(VK_F1)", "GetAsyncKeyState(VK_F2)",
    "RegisterHotKey", "isRunningAsAdmin()",
    "runDeepTrainingV7", "loadBinaryProfileV3", "saveBinaryProfileV3",
]:
    assert required in ui, f"Missing in GUI/i18n: {required}"
for required in ["10 min", "15 min", "30 min"]:
    assert required in i18n, f"Missing in i18n: {required}"

# A2.0 SHCP v3 checks
for required in ["BinaryProfileV3", "loadBinaryProfileV3", "matchPerGameProfile", "computeF1RuntimeDecision", "WinRuntimeLease", "g_winLease.restore()", "g_winLease.apply(", "preferred_core_order", "cpuz_x64.exe", "timeBeginPeriod", "timeEndPeriod"]:
    assert required in a20, f"Missing in A2.0: {required}"

# CLI checks
for required in ["runDeepTrainingV7", "saveBinaryProfileV3", "loadBinaryProfileV3", "saveReportV3", "--lab", "--game-kernels", "--minutes"]:
    assert required in cli, f"Missing in CLI: {required}"

# vcxproj includes all v7.1 headers
for h in ["shadercpu_v7_lab.hpp", "shadercpu_v7_game_kernels.hpp", "shadercpu_v7_profiles.hpp", "shadercpu_v7_f1_policy.hpp", "shadercpu_v7_win_runtime.hpp", "shadercpu_v7_engine.hpp"]:
    assert h in vcx, f"Missing in vcxproj: {h}"

print("ShaderCPU v7.4 contract test: PASS")

# v7.3 WinRuntimeLease checks
win_rt = (root / "core" / "shadercpu_v7_win_runtime.hpp").read_text(encoding="utf-8")
for req in ["SetProcessDefaultCpuSets", "PowerSetActiveScheme", "MEMORY_PRIORITY_LOW", "ABOVE_NORMAL_PRIORITY_CLASS", "BELOW_NORMAL_PRIORITY_CLASS", "isEssentialSystemProcessAscii", "restore()"]:
    assert req in win_rt, f"Missing in shadercpu_v7_win_runtime.hpp: {req}"
assert "l1l2_cache_isolate" in win_rt and "int_dep_boost" in win_rt
f1_pol = (root / "core" / "shadercpu_v7_f1_policy.hpp").read_text(encoding="utf-8")
for req in ["L1L2-ISO", "INT-DEP-BOOST", "l1l2_cache_isolate", "int_dep_boost", "recommended_working_set_kb"]:
    assert req in f1_pol, f"Missing in shadercpu_v7_f1_policy.hpp: {req}"
assert "MAIN-BOOST" in a20 and "THREAD_PRIORITY_ABOVE_NORMAL" in a20 and "SetThreadPriority" in a20
