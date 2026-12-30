# Relatório de Reestruturação, Microotimização e Remoção de Marcas

## 1. Novo header de primitivas portáteis (`next/core/shadercpu_arch_style.hpp`)
Centraliza macros e utilitários C++17 compatíveis com MSVC 2022, GCC e Clang (zero dependências externas):
- `SCPU_RESTRICT` (`__restrict` / `__restrict__`) para eliminar aliasing conservador em laços quentes.
- `SCPU_LIKELY` / `SCPU_UNLIKELY` para ajudar previsão de saltos e layout de *basic blocks*.
- `SCPU_PREFETCH_T0` / `SCPU_PREFETCH_NTA` (protegidos por `#if defined(__x86_64__) || defined(_M_X64)`).
- `SCPU_ZEROUPPER()` (chama `_mm256_zeroupper()` quando compilado com `__AVX2__`).
- `CacheLinePadded<T>` (`alignas(64)`) para isolamento contra *false sharing*.
- `ScopedFlushDenormals` (RAII configurando bits `FTZ` e `DAZ` no `MXCSR` e restaurando no destrutor).
- `wrapIndex(sum, count)` para evitar módulo inteiro `%` em laços de filas por cluster.

## 2. Refatoração de código-fonte existente
- **`next/core/shadercpu_v75_pool.hpp`**:
  - `ClusterCursor`: separou `next` (escrita atômica frequente) e `end` (somente leitura durante o despacho) em linhas de cache distintas de 64 bytes.
  - `remaining_`: isolado com `alignas(64)` para evitar *cache-line bouncing* com `mtx_`/`generation_`.
  - Laço `ClusterLocal`: substituiu `(home + off) % nc` por `shadercpu::arch::wrapIndex(home + off, nc)`.
  - `workerDone_`: relaxou `memory_order_release` redundante para `memory_order_relaxed` (a publicação ocorre em `remaining_.fetch_sub(1, acq_rel)`).
- **`next/core/shadercpu_v75_kernels.hpp`**:
  - Adicionou `SCPU_RESTRICT` em `simdKernelScalar` e `simdKernelDispatch`.
  - Implementou dois acumuladores independentes (`acc0`/`acc1`) no caminho `AVX2+FMA` (passo 16) e `SSE2` (passo 8), explorando ambos os pipelines FMA (BPG p. 5).
  - Adicionou `ScopedFlushDenormals` e `SCPU_ZEROUPPER()` ao término do bloco `AVX2+FMA`.
  - Eliminou 2 avisos `-Waggressive-loop-optimizations` presentes na versão original sob `g++ -O2 -mavx2 -mfma`.
- **`next/core/shadercpu_v76_dispatch.hpp`**:
  - Incluiu `shadercpu_arch_style.hpp` e qualificou `cpuTiledTransform` com `SCPU_RESTRICT`.

## 3. Remoção de referências comerciais
- **Interface gráfica (`X99FPSOPT.cpp`)**: 0 menções comerciais visíveis às marcas marcas comerciais de CPU.
- **Tabelas de tradução (`shadercpu_i18n.hpp`)**: 0 menções em todos os 4 idiomas (`pt-BR`, `en-US`, `es-ES`, `zh-CN`), validado por asserção em `test_official_arch_i18n.cpp`.
- **Documentação própria (`README_*.md`, `Compile.txt`, comentários de `ShaderCPU.cpp` e `A2_0_ForegroundAutoLease.cpp`)**: referências promocionais substituídas por nomenclatura técnica neutra (`E5 v4 class`, `Broadwell-EP`).
- **Exceção preservada**: `detectCpu()` continua lendo e exibindo verbatim a *brand string* real via `CPUID` (`0x80000002..0x80000004`), e `rb_x99_v4.hpp` mantém o reconhecimento técnico de SKU sem falsificação de hardware.

## 4. Atualização R2 — Abertura, carregamento, GUI e compilação completa
- **`next/core/shadercpu_profile.hpp`**: `crc32()` substituído por tabela lookup de 1 KB alinhada em 64 B (`alignas(64)`) residente em L1D, mantendo saída 100% bit-idêntica (`0x33EDB42F`).
- **`next/tools/X99FPSOPT.cpp`**:
  - Cache único de `shadercpu::HardwareFingerprint g_liveHw` em `wWinMain()` (evita segunda rodada de `CPUID`/topologia ao atualizar banner de perfil).
  - Cache persistente de objetos GDI (`HBRUSH`/`HPEN`) criados em `WM_CREATE` e liberados em `WM_DESTROY` (zero alocações/liberações de kernel GDI por `WM_PAINT`/`WM_DRAWITEM`).
  - `ProgressState` alinhado com `alignas(64)`.
- **`next/tools/A2_0_ForegroundAutoLease.cpp`**: `g_pollCtrl` isolado com `alignas(64)`.
- **`next/project/X99FPSOPT_Combined.vcxproj`**: adicionou `shadercpu_arch_style.hpp` e `shadercpu_i18n.hpp` e bloco explícito `Release|x64` (`MaxSpeed`, `AnySuitable`, `IntrinsicFunctions`, `Speed`, `FunctionLevelLinking`, `StringPooling`, `WholeProgramOptimization`, `EnableCOMDATFolding`, `OptimizeReferences`, `UseLinkTimeCodeGeneration`), mantendo compatibilidade segura SSE2.

## 5. Atualização R3 — Auditoria e isolamento de cache-line em todo o projeto (29 arquivos C/C++)
- **`next/core/shadercpu_v7_lab.hpp`**: isolou os pares de atômicos `ready`/`go` (2 pontos) e `phase`/`arrived` com `alignas(64)`. Manteve `SharedSameLine` propositalmente sem padding porque sua finalidade é medir *false sharing* contra `PaddedSeparateLines`.
- **`next/core/shadercpu_v7_game_kernels.hpp`**: isolou `next` e `checksum` em linhas de 64 bytes distintas em `kernelJobSystem()`.
- **`next/core/shadercpu_engine.hpp`**: separou `cursor` (escrita atômica frequente) e `end` (leitura) em `WorkerSlot` em linhas de cache distintas de 64 bytes.
- **`next/tools/A2_1_BackgroundMemoryLease.cpp`**: isolou `g_pending` com `alignas(64)` fora da mesma linha de `g_foreground`.
