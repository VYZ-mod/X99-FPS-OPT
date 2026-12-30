# GPU → CPU Matrix and V7.6 REAL Architecture (`SHCP v4` + `SHCP v5`)

## Honest Source Limitations
- **`0dfsgpu.zip` (> 45 MiB)**: **not synced to the VM** because of the environment's size limit; it was **not opened or read**. This document does not invent any citations to that file.
- **Sources actually read and used**: `EG_04_ProgrammingLanguages.pdf` (43 pp., Randy Fernando, NVIDIA), `BROADWELLEP.zip` (`Best-Practice-Guide_Haswell.pdf`, `E5_2680V4.pdf.pdf`, `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `e5-2016-brief.pdf`, `737973_best_practices_for_real-time_optimizations_rev1.1.pdf`), `nãosei.zip` (`356477-Software-Optimization-Manual_V2.pdf`, `SCP-KNL.pdf`, Broadwell-EP white paper), the complete V7.5 REAL code, and the user's actual CapFrameX/TLOU1 captures.

## GPU Concept → CPU Adaptation Matrix (Broadwell-EP)

| GPU concept | Valid CPU x86_64 adaptation | V7.6 REAL implementation | Validation |
|---|---|---|---|
| SIMD/SIMT & Warps | Packed `SSE2` / `AVX2` / `FMA` vectorization with `CPUID + OSXSAVE/XGETBV` guard (no AVX-512 on Broadwell-EP) | `shadercpu_v75_isa.hpp`, `simdKernelDispatch` | `testIsaDispatch` |
| Compute Kernels | 11 modular CPU workload classes with required `SCALAR_REF` fallback | `shadercpu_v75_kernels.hpp` | `ShaderCPU --kernels` |
| Workgroups / Grid | Workers in `PersistentWorkerPool` (no `std::thread` creation/destruction per repetition) | `shadercpu_v75_pool.hpp` | `testPersistentPool` |
| Tiling / Shared Memory | Cache blocking sized for L1d (32 KB) / L2 (256 KB) | `cpuTiledTransform` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Reduction (warp/block) | SIMD vector reduction with safe horizontal accumulation + scalar fallback | `cpuReduceSum` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Prefix Sum / Scan | Inclusive scan optimized for L1/L2 cache | `cpuPrefixSumInclusive` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Scheduling / Occupancy | `SERIAL`, `STATIC`, `WORK_STEAL`, and `CLUSTER_LOCAL` strategies with a measured worker cap | `PersistentWorkerPool` + `buildCandidateConfigs` | `test_shadercpu_v75` |
| Branch Divergence | `BranchHeavy` class isolation + hot serial-thread heuristic | `KernelClass::BranchHeavy` + `int_dep_boost` | `ShaderCPU --train` |
| Coalescing / Alignment | 64-byte-aligned structures (Broadwell-EP cache line) and *false sharing* test | `alignas(64)` in pool + `measureFalseSharing` | `ShaderCPU --lab` |
| HLSL FX `technique` / `multipass` | **O(1)** precompiled binary plan (`DispatchPlanV5`, **428 bytes**) + declarative bytecode (data only, **zero** arbitrary executable code) | `shadercpu_v76_dispatch.hpp` | `testDispatchPlanV5AndBytecode` |
| Game Behavior / Feedback | Classification of actual threads (`IDLE` / `SINGLE_THREAD_BOUND` / `MIXED_BOUND` / `PARALLEL_BOUND`) + observer with hysteresis/cooldown/rollback | `classifyGameThreads` + `AdaptiveObserverLoop` | `testGameBehaviorClassifier`, `testObserverLoop` |

## Corrected V7.5 → V7.6 REAL Integration
1. `ShaderCPU.cpp` now directly runs the V7.5/V7.6 engine (`SHCP v4` + `SHCP v5` `.plan` plan), with an `LLC-aware` lab and 11 kernels in the persistent pool.
2. `X99FPSOPT.cpp` now calls `runTrainingV75`, saves `SHCP v4` + `.plan` (`SHCP v5`), resolves paths through `GetModuleFileNameW`, and displays the actual `v3 -> v4` migration status.
3. `A2_0_ForegroundAutoLease.cpp` now loads `SHCP v4` (or safely migrates `SHCP v3`, field by field) and feeds the F1 policy only independently promoted kernels (`validated_independent == 1 && verdict == Promote`).
