# Auditoria V7.4 e Correções V7.5 REAL

## Fatos Documentados vs. Hipóteses vs. Propostas

- **Fato documentado (`Best-Practice-Guide_Haswell.pdf`, pp. 5–6; `E5_2680V4.pdf.pdf`, p. 44; CapFrameX real do usuário)**: E5-2680 v4 possui **14 núcleos / 28 threads**, **32 KB L1d** (4 ciclos, 8-way), **256 KB L2** (11 ciclos, 64 B/ciclo para L1), **35 MB L3**, suporte **AVX2/FMA** (sem AVX-512) e 4 canais DDR4 (embora a máquina de teste do usuário opere em **1x16 GB DDR4-2400 single-channel**).
- **Fato documentado (`EG_04_ProgrammingLanguages.pdf`)**: tutorial histórico de 2004 (pré-compute-shader); os princípios reaproveitados são abstração, targets de compilação, técnicas alternativas e multipass.
- **Fato medido no código v7.4 (bugs reais encontrados e corrigidos na V7.5)**:
  1. **DRAM buffer menor que o L3**: `shadercpu_v7_lab.hpp` usava **32 MB** para banda DRAM e **16 MB** para latência de escrita DRAM — ambos cabiam dentro dos **35 MB de L3** do E5-2680 v4! Corrigido em `runCacheAndMemoryLabV75` com buffer `>= 2x LLC` (`64–128 MB` quick, `96–192 MB` full) e flag explícita `dram_exceeds_llc`.
  2. **Contenção L3 isolada**: `measureL3ContentionRatio` alocava um buffer privado de 4 MB por thread. Adicionada `measureSharedLlcContentionRatio` sobre buffer compartilhado.
  3. **Criação/destruição de threads em cada repetição**: os kernels de jogo v7.4 chamavam `std::thread` a cada rep. Substituído por `PersistentWorkerPool` alinhado a 64 bytes com medição separada de `dispatch_us` e `overhead_us`.
  4. **Hardcode de experimentos `Beneficial`**: `shadercpu_v7_engine.hpp` marcava `IDEAL_PROCESSOR_HINTS`, `CORE_BOOST_RANKING` e `NUMA_LOCAL_CLUSTER` como `Beneficial` sem teste A/B real. Na V7.5 (`shadercpu_v75_engine.hpp`), padrões não testados são gravados honestamente como `Neutral`.
  5. **Validação cruzada no mesmo buffer**: v7.4 reavaliava o mesmo buffer estático. Na V7.5, treino e validação *hold-out* usam sementes/dados independentes (`trainSeed` vs `holdoutSeed`).
  6. **Confiança tratada como probabilidade**: substituída por `uncertainty_hw_pct` (meia-largura robusta via MAD × 1,4826 × 1,96 / √n).
  7. **Política F1 ignorava os kernels**: `computeF1RuntimeDecisionFromV4` reconecta os resultados de `MixedWorkload` e `SimdVector` **somente** quando `validated_independent == 1 && verdict == Promote`.
  8. **SIMD fallback rotulado como AVX2/FMA**: `computeF1RuntimeDecisionFromV4` ignora `avx2_mops`/`fma_mops` quando `avx2_native == 0`/`fma_native == 0`.
  9. **Throttling de background por denylist**: adicionado `isBgThrottleAllowedOptIn` exigindo opt-in explícito e allowlist positiva.
  10. **Caminhos relativos em `X99FPSOPT.cpp`**: adicionada `initExeDirPaths()` com `GetModuleFileNameW` para evitar `C:\Windows\System32` ao rodar como Admin.

## Limitações / Não Verificado neste Ambiente

- Compilação MSVC (`X99FPSOPT.exe` / Windows SDK / `PowrProf.lib`) **não foi executada** aqui (sandbox Linux). Todos os testes de lógica e núcleo C++ foram compilados e aprovados em `g++ -std=c++17 -O2 -Wall -Wextra -pthread` (0 avisos).
- Telemetria real de **PresentMon/ETW** (frametime ms em jogo) ainda depende de integração externa no Windows; `AdaptiveObserverLoop` suporta a interface `has_frametime` mas **não** inventa FPS a partir de `% CPU`.
- Os ganhos de FPS em jogos reais (ex.: TLOU1, GoW3) continuam sendo hipóteses até medição A/B real no Windows 11 com o executável compilado.
