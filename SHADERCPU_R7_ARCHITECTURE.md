# ShaderCPU R7 — Arquitetura "Mod Terno Sob Medida X99 V4"

## Definição
**ShaderCPU** é um sistema de compilação, especialização e cache persistente de workloads para processadores Broadwell-EP (`6/0x4F`), inspirado diretamente no GPU Shader Cache dos drivers gráficos (PTX → cubin/SASS, PSO cache, *coalescing*, redução de divergência e pré-computação), sem remover nenhum componente existente da R6.

## Os 5 Módulos Implementados (`next/core/`)

1. **`shadercpu_arch_backend.hpp` — CPU Architecture Backend**
   - Perfil estático e dinâmico para Broadwell-EP (`L1D 32 KB / 8-way / 4 ciclos`, `L2 256 KB / 11 ciclos`, `L3 35 MB`, linha de cache `64 B`, `2` pipelines FMA de 256-bit, `3` portas de endereço de store, DSB/LSD).
   - Nunca limita núcleos físicos, nunca desativa SMT, nunca impõe afinidade restritiva.
   - Calcula tamanhos de *tiling* L1D/L2/L3 e recomenda flags de compilação (`-march=broadwell -mavx2 -mfma -mbmi2 -flto` / `/arch:AVX2 /GL /LTCG /MT`).
   - Gera `backend_key_hash` determinístico para invalidação automática do cache.

2. **`shadercpu_workload_compiler.hpp` — Workload Optimization Compiler**
   - IR declarativa (`WorkloadIR`) com 6 classes reais: `FmaAffine`, `BranchlessClampSelect`, `TiledReduceSum`, `PrefixScanInclusive`, `ConstantFoldedLutMap`, `SoaTransformVec4`.
   - Compilação antecipada (AOT) gerando `CompiledVariant` com fallback seguro (`AVX2+FMA → SSE2 → ReferenceScalar`).
   - Passes aplicados: *constant folding*, predicação *branchless* (análogo a eliminar *warp divergence* na GPU), *tiling* L1/L2, alinhamento a `64 B`, desenrolamento para DSB/LSD e pré-computação de LUT alinhada a `64 B`.

3. **`shadercpu_optimization_cache.hpp` — Optimization Cache (`SHCC v1`)**
   - Cache binário persistente chaveado por `canonical_ir_hash + backend_key_hash + compiler_version + code_version`.
   - Deduplicação automática de variantes idênticas (`dedup_hits`).
   - Verificação de integridade via IEEE 802.3 `crc32()`.
   - Invalidação automática se mudar CPU, ISA, hierarquia de cache, compilador ou versão do código.
   - Fallback seguro quando a ISA em cache não é suportada pela CPU atual.
   - Memoização opcional de resultados repetidos (`ResultMemoKey`).

4. **`shadercpu_execution_pipeline.hpp` — Execution Pipeline**
   - Reutiliza `PersistentWorkerPool` alinhado a `64 B` (zero criação/destruição de threads por frame).
   - Grão de trabalho alinhado a 16 `float` (`64 B`) para evitar *false sharing*.
   - Fallback automático para execução serial em arrays pequenos.
   - Zero limitação de núcleos, zero desativação de SMT, zero afinidade restritiva.

5. **`shadercpu_gaming_integration.hpp` — Gaming Integration**
   - Separação clara e honesta:
     - **Executável fechado:** apenas políticas externas leves e 100% reversíveis (zero telemetria, zero limitação de núcleos, zero `mass_ideal_processor_hints` por padrão para não regredir `1% low`).
     - **Integração nativa / SDK:** `precompileStandardSuite()` para compilação antecipada no estilo shader cache antes da execução.

## Princípio Fundamental (Sem Ilusão)
O cache **não** acelera automaticamente um executável fechado de jogo só por existir. Ele economiza recompilação e permite reutilizar código especializado em Broadwell-EP; para gerar FPS adicional real dentro de um jogo, os kernels compilados precisam substituir operações reais desse jogo, emulador ou de suas bibliotecas.

## Fontes Estudadas
- NVIDIA: `CUDA_C_Programming_Guide.pdf`, `EG_04_ProgrammingLanguages.pdf`, `gpugems.pdf`, `gpugems2.pdf`, `gpugems3.pdf`.
- Arquitetura 2011-3: `Best-Practice-Guide_Haswell.pdf`, `356477-Software-Optimization-Manual_V2.pdf`, `E5_2680V4.pdf.pdf`, `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `334165-022US_2011-3 E7-8800 4800v4.pdf`, `737973_best_practices_for_real-time_optimizations_rev1.1.pdf`, `cpumemory.pdf`, `vtune-profiler_cookbook_2023.0-766316-766317.pdf`, `SCP-KNL.pdf`, `e5-2016-brief.pdf`.
- Sistema Operacional: `Windows System Internals 7e Part 1`, `windows-11-security-ebook.pdf2.pdf`.
