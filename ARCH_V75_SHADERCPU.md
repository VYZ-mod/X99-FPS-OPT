# Arquitetura ShaderCPU V7.5 REAL

Inspirada nos **princípios** de programação de shaders de GPU apresentados em `EG_04_ProgrammingLanguages.pdf` (Eurographics 2004, Randy Fernando / NVIDIA) — **não** na conversão literal do modelo de execução de GPU para CPU — e adaptada à arquitetura **X99 2011-3 E5 v4 (Broadwell-EP, 10–22 núcleos físicos ativos, L1d 32 KB / L2 256 KB / L3 2,5 MB por slice)**.

## Mapeamento HLSL / HLSL FX → CPU x86_64

| Conceito no PDF HLSL | Adaptação V7.5 REAL na CPU | Arquivo |
|---|---|---|
| Separação aplicação / linguagem / hardware (p. 14) | Separação entre GUI/F1 runtime, pipeline de kernels e detecção de hardware/ISA | `shadercpu_v75_isa.hpp`, `shadercpu_v75_kernels.hpp` |
| *Compilation targets* (`vs_1_1..3_0`, `ps_1_1..3_0`, p. 16) | Dispatch seguro por `CPUID` + `OSXSAVE`/`XGETBV` (`SCALAR_REF`, `SSE2`, `SSE4.2`, `AVX`, `AVX2`, `FMA`). Sem AVX-512 em Broadwell-EP | `shadercpu_v75_isa.hpp` |
| Programas especializados por etapa | 11 classes modulares de workload CPU (`SerialLatency`, `BranchHeavy`, `IntDependency`, `ScalarFp`, `SimdVector`, `CacheBound`, `MemoryBound`, `Streaming`, `SyncBound`, `ParallelJobs`, `MixedWorkload`) | `shadercpu_v75_kernels.hpp` |
| HLSL FX `technique` (versões alternativas, pp. 30–39) | Estratégias alternativas medidas via pool persistente (`SERIAL`, `STATIC`, `WORK_STEAL`, `CLUSTER_LOCAL`, tiles, alinhamento 64 B) | `shadercpu_v75_pool.hpp` |
| HLSL FX `multipass` (`pass` com estado próprio) | Pipeline: Caracterizar → Classificar → Selecionar Kernel → Selecionar Estratégia → Executar → Medir → Validar Hold-Out → Atualizar Perfil | `shadercpu_v75_engine.hpp` |
| Seleção conforme capacidade/desempenho | Gate conservador A/B baseado em mediana, MAD, IQR, p95/p99/p99.9 e intervalo de incerteza — **sem** tratar heurística de CV como probabilidade | `shadercpu_v75_stats.hpp` |
| Loop de feedback / segurança em runtime | Observador adaptativo com histerese, cooldown e rollback (não inventa FPS a partir de CPU%) | `shadercpu_v75_observer.hpp` |

## Garantias de Segurança Preservadas

- **Zero** escritas em MSR, BIOS, clock, tensão, uncore/ring, desativação de núcleos/SMT ou injeção/hooks em jogos.
- **Zero** `REALTIME_PRIORITY_CLASS`.
- **Zero** Pairlat e **zero** strings `"Módulo A/B"` na interface.
- **100% reversível** no F2, Alt+Tab, fechamento ou falha.
- Throttling de processos em segundo plano agora exige **opt-in explícito + allowlist positiva** (`isBgThrottleAllowedOptIn`), mantendo processos essenciais do Windows sempre bloqueados.
