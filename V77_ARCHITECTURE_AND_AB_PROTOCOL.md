# ShaderCPU X99 FPS OPT — V7.7 REAL: Architecture, Sources, and A/B Protocol

## 1. Additional Sources Studied (`0dfsgpu.zip` + `0dfsgpu2.zip`)
Both packages were synced in full and inspected using `pdfinfo` / `pdftotext`:
- **`0dfsgpu2/cpumemory.pdf`** (114 pp., Ulrich Drepper — *What Every Programmer Should Know About Memory*): TLB associativity and limited size (p. 18); overlapping hardware/software *prefetch* to reduce DRAM *stalls* (p. 12).
- **`0dfsgpu/vtune-profiler_cookbook_2023.0-766316-766317.pdf`** (323 pp., VTune Profiler Performance Analysis Cookbook): *Top-Down* categories (`Front-End Bound`, `Bad Speculation`, `Memory Bound`, `Core Bound`, `Retiring`, p. 9), segmented cache latency (p. 251), and *False Sharing* (p. 257).
- **`0dfsgpu2/CUDA_C_Programming_Guide.pdf`** (598 pp.): SIMT/warp model, *Coalesced Groups*, and *Shared Memory* (pp. 3–9).
- **`0dfsgpu/gpugems3.pdf`** (612 pp.), `gpugems.pdf`, `gpugems2.pdf`: parallel algorithms, *scan*/reduction, and spatial partitioning (note: the `gpugems3.pdf` extraction contains a `[TRIAL VERSION]` mark).
- **`0dfsgpu2/S93c31864138448449253a1697785b762M.pdf`** (2 pp.): physical DDR4 installation guide (contains no software optimization techniques).

## 2. Key Evolutions from V7.6 → V7.7 REAL (`shadercpu_v77_adaptive.hpp`)
- **Dynamic Broadwell-EP classification (`classifyBroadwellDie`)**: rejects **LCC ≤ 8 cores** (`LCC_REJECTED`), supports **MCC 10–14C** (e.g., E5-2680 v4 = 14C/28T) and **HCC 16–22C** (up to E5-2699A v4 = 22C/44T), and detects asymmetric SMT without assuming `threads == 2 × cores`.
- **All cores free by default**: in `ADAPTIVE` mode (the default), **no** rigid global affinity is applied to the game process; only reversible hints (`SetThreadIdealProcessorEx`) are used and restored with F2.
- **Three intervention levels**: `CONSERVATIVE` (observation only), `ADAPTIVE` (default, reversible hints with all cores free), and `EXPERIMENTAL` (controlled A/B with rollback).
- **Game Adaptive Intelligence (`classifyGameBehaviorV77`)**: 8 classes (`UNKNOWN_INSUFFICIENT`, `SINGLE_THREAD_BOUND`, `MIXED_BOUND`, `PARALLEL_BOUND`, `MEMORY_BOUND`, `CACHE_LLC_BOUND`, `SCHEDULING_BOUND`, `GPU_BOUND`—the last **only** with actual external GPU telemetry!).
- **Continuous multi-objective learning (`evaluateMultiObjectiveAB`)**: prioritizes **1% lows (35%) → 0.1% lows (25%) → frametime p99 (20%) → average FPS (15%) → jitter (5%)**, automatically rejecting any average-FPS increase that significantly worsens 1%/0.1% lows.
- **Adaptive per-game profiles (`PerGameAdaptiveStore`)** + **adaptive polling frequency (`AdaptivePollingController`)** (from 500 ms when changes occur to 4000 ms when stable).
- **Direct `SHCP v5` consumption on F1**: `A2_0_ForegroundAutoLease.cpp` loads/compiles `DispatchPlanV5`, runs `buildF1ExecutionPlanV77` (which calls `executePipelineBytecode()` and `lookupDispatch()`), and validates hardware/ISA/CRC32 before applying any hints.

## 3. Actual A/B Validation Protocol on Windows 11
1. Build `next/project/X99FPSOPT.sln` in **`Release | x64`** using Visual Studio 2022 (`X99FPSOPT.exe`).
2. Run the same fixed game segment/scene (at least 3× **OFF** and 3× **F1 ON**, with the same graphics settings and stabilized temperature).
3. Capture with **CapFrameX / PresentMon**: average FPS, **1% low**, **0.1% low**, frametime **p50 / p95 / p99**, jitter, temperature, power consumption (W), clock, and per-thread usage.
4. Compare only equivalent runs; do not mix internal ShaderCPU kernel results with actual in-game FPS.
