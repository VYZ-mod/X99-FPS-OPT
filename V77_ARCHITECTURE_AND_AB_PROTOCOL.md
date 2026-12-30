# ShaderCPU X99 FPS OPT — V7.7 REAL: Arquitetura, Fontes e Protocolo A/B

## 1. Fontes Adicionais Estudadas (`0dfsgpu.zip` + `0dfsgpu2.zip`)
Ambos os pacotes sincronizaram integralmente e foram inspecionados via `pdfinfo` / `pdftotext`:
- **`0dfsgpu2/cpumemory.pdf`** (114 pp., Ulrich Drepper — *What Every Programmer Should Know About Memory*): associatividade e tamanho limitado da TLB (p. 18); sobreposição de *prefetch* de hardware/software para reduzir *stall* de DRAM (p. 12).
- **`0dfsgpu/vtune-profiler_cookbook_2023.0-766316-766317.pdf`** (323 pp., VTune Profiler Performance Analysis Cookbook): categorias *Top-Down* (`Front-End Bound`, `Bad Speculation`, `Memory Bound`, `Core Bound`, `Retiring`, p. 9), latência de cache segmentada (p. 251) e *False Sharing* (p. 257).
- **`0dfsgpu2/CUDA_C_Programming_Guide.pdf`** (598 pp.): modelo SIMT/warp, *Coalesced Groups* e *Shared Memory* (pp. 3–9).
- **`0dfsgpu/gpugems3.pdf`** (612 pp.), `gpugems.pdf`, `gpugems2.pdf`: algoritmos paralelos, *scan*/redução e particionamento espacial (nota: extração de `gpugems3.pdf` contém marca `[TRIAL VERSION]`).
- **`0dfsgpu2/S93c31864138448449253a1697785b762M.pdf`** (2 pp.): guia físico de instalação DDR4 (não contém técnicas de otimização de software).

## 2. Principais Evoluções da V7.6 → V7.7 REAL (`shadercpu_v77_adaptive.hpp`)
- **Classificação dinâmica Broadwell-EP (`classifyBroadwellDie`)**: rejeita **LCC ≤ 8 núcleos** (`LCC_REJECTED`), suporta **MCC 10–14C** (ex.: E5-2680 v4 = 14C/28T) e **HCC 16–22C** (até E5-2699A v4 = 22C/44T), detectando SMT assimétrico sem presumir `threads == 2 × cores`.
- **Todos os núcleos livres por padrão**: no modo `ADAPTIVE` (padrão), **nenhuma** afinidade global rígida é aplicada ao processo do jogo; apenas sugestões reversíveis (`SetThreadIdealProcessorEx`) são usadas e restauradas no F2.
- **Três níveis de intervenção**: `CONSERVATIVE` (observação apenas), `ADAPTIVE` (padrão, dicas reversíveis com todos os núcleos livres) e `EXPERIMENTAL` (A/B controlado com rollback).
- **Game Adaptive Intelligence (`classifyGameBehaviorV77`)**: 8 classes (`UNKNOWN_INSUFFICIENT`, `SINGLE_THREAD_BOUND`, `MIXED_BOUND`, `PARALLEL_BOUND`, `MEMORY_BOUND`, `CACHE_LLC_BOUND`, `SCHEDULING_BOUND`, `GPU_BOUND` — esta **somente** com telemetria externa real de GPU!).
- **Aprendizado contínuo multiobjetivo (`evaluateMultiObjectiveAB`)**: prioriza **1% lows (35%) → 0,1% lows (25%) → frametime p99 (20%) → FPS médio (15%) → jitter (5%)**, rejeitando automaticamente qualquer aumento de FPS médio que piore significativamente 1%/0,1% lows.
- **Perfis adaptativos por jogo (`PerGameAdaptiveStore`)** + **polling de frequência adaptativa (`AdaptivePollingController`)** (de 500 ms quando há mudança até 4000 ms quando estável).
- **Consumo direto do `SHCP v5` no F1**: `A2_0_ForegroundAutoLease.cpp` carrega/compila `DispatchPlanV5`, executa `buildF1ExecutionPlanV77` (que chama `executePipelineBytecode()` e `lookupDispatch()`) e valida hardware/ISA/CRC32 antes de aplicar qualquer dica.

## 3. Protocolo de Validação A/B Real no Windows 11
1. Compile `next/project/X99FPSOPT.sln` em **`Release | x64`** no Visual Studio 2022 (`X99FPSOPT.exe`).
2. Rode o mesmo trecho/cena fixa no jogo (mínimo 3× **OFF** e 3× **F1 ON**, mesmas configurações gráficas, temperatura estabilizada).
3. Capture com **CapFrameX / PresentMon**: FPS médio, **1% low**, **0,1% low**, frametime **p50 / p95 / p99**, jitter, temperatura, consumo (W), clock e uso por thread.
4. Compare apenas execuções equivalentes; não misture resultados de kernels internos do ShaderCPU com FPS real de jogo.
