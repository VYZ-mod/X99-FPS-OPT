# Integrity and Functional Preservation Report

## 1. Preserved Controls and Features (`X99FPSOPT.cpp`)
All controls and routines from the official version were retained and remain connected to the same functions:
- `g_budgetCombo` (`10 min` / `15 min` / `30 min`)
- `g_train` → `startShaderCpuTraining()`
- `g_saveBin` → `saveCurrentBin()`
- `g_toggle` → `activate()` / `restore()` (`F1` / `F2`)
- `g_progBar` + `g_progMeta` (double-buffered animation with `kAnimTimer`)
- `g_beepCheck` (Beep F1/F2 + Overlay OSD)
- `g_timer1msCheck` (reversible 1 ms timer)
- `g_autoCheck` (AUTO detectar jogo)
- `g_allCoresCheck` (UI label: `Usar todos os núcleos físicos`)
- `g_cpuzCheck` (Alvo CPU-Z sem maximizar)
- Continuous integration of `ForegroundApplyWithProfile()`, `ForegroundRestoreOnce()`, and `ForegroundTickContinuousLearning()` fully preserved.

## 2. Executed Test Suite Results

| Test | Command / Scope | Result |
| --- | --- | --- |
| `test_official_arch_i18n.cpp` | 64 B alignment, `wrapIndex`, `ScopedFlushDenormals`, `LANGID` mapping (4 languages + fallback), string completeness, and no brand leakage | **PASS** |
| `test_shadercpu_v77.cpp` | Die/SMT, adaptive classification, multi-objective learning, per-game store, adaptive polling, F1 + SHCP v5 | **PASS** |
| `test_shadercpu_v76.cpp` | `DispatchPlanV5` (428 B), bytecode declarativo, classificador, primitivas CPU | **PASS** |
| `test_shadercpu_v75.cpp` | ISA dispatch, persistent pool, statistics/gate, SHCP v4 + migration, F1 reconnect, observer | **PASS** |
| `test_win_runtime.cpp` | Contratos de runtime Windows | **PASS** |
| `test_f1_policy.cpp` | F1 policies and L1/L2/L3/RAM isolation | **PASS** |
| `test_v77_wiring_contract.py` | Static audit of the 3 required points in `A2_0_ForegroundAutoLease.cpp` and `X99FPSOPT.cpp` | **PASS** |
| `ShaderCPU_official --selftest` | Complete CLI flow, `SHCP v4` + `SHCP v5` generation (`CRC32: 0x6E07E40D`) | **PASS** |

## 3. Preserved Safety Rules
- No MSR writes, BIOS/clock/voltage changes, kernel driver, `REALTIME_PRIORITY_CLASS`, telemetry, internet access, or Pairlat; fully reversible with F2/Alt+Tab/close.

## 4. Full C++ Suite (R3 — 14/14 PASS)
- `test_cluster_plan`, `test_f1_policy`, `test_hot_thread_select`, `test_official_arch_i18n`, `test_placement_gate`, `test_shadercpu_engine`, `test_shadercpu_microarch`, `test_shadercpu_profile`, `test_shadercpu_v7`, `test_shadercpu_v75`, `test_shadercpu_v76`, `test_shadercpu_v77`, `test_win_runtime`, `test_x99_v4_sku`: **14 PASS, 0 FAIL**.
- `test_v77_wiring_contract.py`: **PASS**.
- `ShaderCPU_r3 --selftest`: **PASS** (`CRC32: 0x56BF8534`).
