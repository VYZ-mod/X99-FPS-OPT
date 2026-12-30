# V7.4 Audit and V7.5 REAL Fixes

## Documented Facts vs. Hypotheses vs. Proposals

- **Documented fact (`Best-Practice-Guide_Haswell.pdf`, pp. 5–6; `E5_2680V4.pdf.pdf`, p. 44; user's actual CapFrameX data)**: the E5-2680 v4 has **14 cores / 28 threads**, **32 KB L1d** (4 cycles, 8-way), **256 KB L2** (11 cycles, 64 B/cycle to L1), **35 MB L3**, **AVX2/FMA** support (no AVX-512), and 4 DDR4 channels (although the user's test machine runs **1x16 GB DDR4-2400 single-channel**).
- **Documented fact (`EG_04_ProgrammingLanguages.pdf`)**: a historical 2004 tutorial (pre-compute-shader); the reused principles are abstraction, compilation targets, alternative techniques, and multipass.
- **Fact measured in v7.4 code (actual bugs found and fixed in V7.5)**:
  1. **DRAM buffer smaller than L3**: `shadercpu_v7_lab.hpp` used **32 MB** for DRAM bandwidth and **16 MB** for DRAM write latency—both fit inside the E5-2680 v4's **35 MB L3**! Fixed in `runCacheAndMemoryLabV75` with a buffer `>= 2x LLC` (`64–128 MB` quick, `96–192 MB` full) and an explicit `dram_exceeds_llc` flag.
  2. **Isolated L3 contention measurement**: `measureL3ContentionRatio` allocated a private 4 MB buffer per thread. Added `measureSharedLlcContentionRatio` using a shared buffer.
  3. **Creating/destroying threads on every repetition**: the v7.4 game kernels called `std::thread` on every repetition. Replaced with a 64-byte-aligned `PersistentWorkerPool` and separate measurements of `dispatch_us` and `overhead_us`.
  4. **Hardcoded `Beneficial` experiments**: `shadercpu_v7_engine.hpp` marked `IDEAL_PROCESSOR_HINTS`, `CORE_BOOST_RANKING`, and `NUMA_LOCAL_CLUSTER` as `Beneficial` without a real A/B test. In V7.5 (`shadercpu_v75_engine.hpp`), untested defaults are honestly recorded as `Neutral`.
  5. **Cross-validation on the same buffer**: v7.4 reevaluated the same static buffer. In V7.5, training and hold-out validation use independent seeds/data (`trainSeed` vs. `holdoutSeed`).
  6. **Confidence treated as probability**: replaced with `uncertainty_hw_pct` (robust half-width via MAD × 1.4826 × 1.96 / √n).
  7. **F1 policy ignored kernels**: `computeF1RuntimeDecisionFromV4` reconnects `MixedWorkload` and `SimdVector` results **only** when `validated_independent == 1 && verdict == Promote`.
  8. **SIMD fallback labeled as AVX2/FMA**: `computeF1RuntimeDecisionFromV4` ignores `avx2_mops`/`fma_mops` when `avx2_native == 0`/`fma_native == 0`.
  9. **Background throttling by denylist**: added `isBgThrottleAllowedOptIn`, requiring explicit opt-in and a positive allowlist.
  10. **Relative paths in `X99FPSOPT.cpp`**: added `initExeDirPaths()` with `GetModuleFileNameW` to avoid `C:\Windows\System32` when running as Admin.

## Limitations / Not Verified in This Environment

- MSVC compilation (`X99FPSOPT.exe` / Windows SDK / `PowrProf.lib`) was **not run** here (Linux sandbox). All C++ core and logic tests were compiled and passed with `g++ -std=c++17 -O2 -Wall -Wextra -pthread` (0 warnings).
- Actual **PresentMon/ETW** telemetry (in-game frametime in ms) still depends on external integration in Windows; `AdaptiveObserverLoop` supports the `has_frametime` interface but does **not** invent FPS from `% CPU`.
- FPS gains in real games (e.g., TLOU1, GoW3) remain hypotheses until actual A/B measurements are taken on Windows 11 with the compiled executable.
