# Matriz GPU → CPU e Arquitetura V7.6 REAL (`SHCP v4` + `SHCP v5`)

## Limitação Honesta de Fontes
- **`0dfsgpu.zip` (> 45 MiB)**: **não sincronizado na VM** pelo limite de tamanho do ambiente; **não foi aberto nem lido**. Nenhuma citação deste documento inventa conteúdo desse arquivo.
- **Fontes efetivamente lidas e usadas**: `EG_04_ProgrammingLanguages.pdf` (43 pp., Randy Fernando, NVIDIA), `BROADWELLEP.zip` (`Best-Practice-Guide_Haswell.pdf`, `E5_2680V4.pdf.pdf`, `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `e5-2016-brief.pdf`, `737973_best_practices_for_real-time_optimizations_rev1.1.pdf`), `nãosei.zip` (`356477-Software-Optimization-Manual_V2.pdf`, `SCP-KNL.pdf`, whitepaper Broadwell-EP), código completo da V7.5 REAL e capturas reais de CapFrameX/TLOU1 do usuário.

## Matriz Conceito GPU → Adaptação CPU (Broadwell-EP)

| Conceito GPU | Adaptação válida para CPU x86_64 | Implementação V7.6 REAL | Validação |
|---|---|---|---|
| SIMD/SIMT & Warps | Vetorização empacotada `SSE2` / `AVX2` / `FMA` com guard `CPUID + OSXSAVE/XGETBV` (sem AVX-512 em Broadwell-EP) | `shadercpu_v75_isa.hpp`, `simdKernelDispatch` | `testIsaDispatch` |
| Compute Kernels | 11 classes modulares de workload CPU com fallback `SCALAR_REF` obrigatório | `shadercpu_v75_kernels.hpp` | `ShaderCPU --kernels` |
| Workgroups / Grid | Workers no `PersistentWorkerPool` (sem criar/destruir `std::thread` por repetição) | `shadercpu_v75_pool.hpp` | `testPersistentPool` |
| Tiling / Shared Memory | Cache blocking dimensionado para L1d (32 KB) / L2 (256 KB) | `cpuTiledTransform` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Reduction (warp/block) | Redução vetorial SIMD com acúmulo horizontal seguro + fallback escalar | `cpuReduceSum` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Prefix Sum / Scan | Scan inclusivo amigável a cache L1/L2 | `cpuPrefixSumInclusive` (`shadercpu_v76_dispatch.hpp`) | `testGpuToCpuPrimitives` |
| Scheduling / Occupancy | Estratégias `SERIAL`, `STATIC`, `WORK_STEAL`, `CLUSTER_LOCAL` e cap de workers medido | `PersistentWorkerPool` + `buildCandidateConfigs` | `test_shadercpu_v75` |
| Branch Divergence | Isolamento da classe `BranchHeavy` + heurística de thread serial quente | `KernelClass::BranchHeavy` + `int_dep_boost` | `ShaderCPU --train` |
| Coalescing / Alignment | Estruturas alinhadas a 64 bytes (linha de cache Broadwell-EP) e teste de *false sharing* | `alignas(64)` no pool + `measureFalseSharing` | `ShaderCPU --lab` |
| HLSL FX `technique` / `multipass` | Plano binário pré-compilado **O(1)** (`DispatchPlanV5`, **428 bytes**) + bytecode declarativo (somente dados, **zero** código executável arbitrário) | `shadercpu_v76_dispatch.hpp` | `testDispatchPlanV5AndBytecode` |
| Game Behavior / Feedback | Classificação de threads reais (`IDLE` / `SINGLE_THREAD_BOUND` / `MIXED_BOUND` / `PARALLEL_BOUND`) + observador com histerese/cooldown/rollback | `classifyGameThreads` + `AdaptiveObserverLoop` | `testGameBehaviorClassifier`, `testObserverLoop` |

## Integração Corrigida da V7.5 → V7.6 REAL
1. `ShaderCPU.cpp` agora executa diretamente o motor V7.5/V7.6 (`SHCP v4` + plano `SHCP v5` `.plan`), com laboratório `LLC-aware` e 11 kernels no pool persistente.
2. `X99FPSOPT.cpp` agora chama `runTrainingV75`, salva `SHCP v4` + `.plan` (`SHCP v5`), resolve caminhos via `GetModuleFileNameW` e exibe status real de migração `v3 -> v4`.
3. `A2_0_ForegroundAutoLease.cpp` agora carrega `SHCP v4` (ou migra `SHCP v3` de forma segura, campo a campo) e alimenta a política F1 apenas com kernels promovidos independentemente (`validated_independent == 1 && verdict == Promote`).
