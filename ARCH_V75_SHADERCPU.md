# ShaderCPU V7.5 REAL Architecture

Inspired by the **principles** of GPU shader programming presented in `EG_04_ProgrammingLanguages.pdf` (Eurographics 2004, Randy Fernando / NVIDIA)—**not** by literally converting the GPU execution model to a CPU—and adapted to the **X99 2011-3 E5 v4 (Broadwell-EP, 10–22 active physical cores, L1d 32 KB / L2 256 KB / L3 2.5 MB per slice)** architecture.

## Mapeamento HLSL / HLSL FX → CPU x86_64

| Concept in the HLSL PDF | V7.5 REAL CPU adaptation | File |
|---|---|---|
| Application / language / hardware separation (p. 14) | Separation of the GUI/F1 runtime, kernel pipeline, and hardware/ISA detection | `shadercpu_v75_isa.hpp`, `shadercpu_v75_kernels.hpp` |
| *Compilation targets* (`vs_1_1..3_0`, `ps_1_1..3_0`, p. 16) | Safe dispatch using `CPUID` + `OSXSAVE`/`XGETBV` (`SCALAR_REF`, `SSE2`, `SSE4.2`, `AVX`, `AVX2`, `FMA`). No AVX-512 on Broadwell-EP | `shadercpu_v75_isa.hpp` |
| Stage-specialized programs | 11 modular CPU workload classes (`SerialLatency`, `BranchHeavy`, `IntDependency`, `ScalarFp`, `SimdVector`, `CacheBound`, `MemoryBound`, `Streaming`, `SyncBound`, `ParallelJobs`, `MixedWorkload`) | `shadercpu_v75_kernels.hpp` |
| HLSL FX `technique` (alternative versions, pp. 30–39) | Alternative strategies measured through a persistent pool (`SERIAL`, `STATIC`, `WORK_STEAL`, `CLUSTER_LOCAL`, tiles, 64 B alignment) | `shadercpu_v75_pool.hpp` |
| HLSL FX `multipass` (`pass` with its own state) | Pipeline: Characterize → Classify → Select Kernel → Select Strategy → Execute → Measure → Validate Hold-Out → Update Profile | `shadercpu_v75_engine.hpp` |
| Selection according to capability/performance | Conservative A/B gate based on median, MAD, IQR, p95/p99/p99.9, and uncertainty interval—**without** treating the CV heuristic as probability | `shadercpu_v75_stats.hpp` |
| Runtime feedback / safety loop | Adaptive observer with hysteresis, cooldown, and rollback (does not invent FPS from CPU%) | `shadercpu_v75_observer.hpp` |

## Preserved Safety Guarantees

- **Zero** writes to MSRs, BIOS, clock, voltage, uncore/ring, core/SMT disabling, or game injection/hooks.
- **Zero** `REALTIME_PRIORITY_CLASS`.
- **Zero** Pairlat and **zero** `"Módulo A/B"` strings in the interface.
- **Fully reversible** on F2, Alt+Tab, close, or failure.
- Background-process throttling now requires **explicit opt-in + a positive allowlist** (`isBgThrottleAllowedOptIn`), while always blocking essential Windows processes.
