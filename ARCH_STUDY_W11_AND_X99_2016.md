# Estudo Arquitetural — Windows 11 & X99 2011-3 E5 v4 (Broadwell-EP, 2016)

Este documento consolida os achados técnicos extraídos dos PDFs fornecidos (`BROADWELLEP.zip` e `nãosei.zip`) que fundamentam o **ShaderCPU v7 — Deep Gaming Optimizer**.

## 1. Documentos Estudados
- **Broadwell-EP / X99 2011-3 E5-2600 v4 (2016)**:
  - `E5_2680V4.pdf.pdf` — especificações do E5-2680 v4 (14C/28T, 35 MB LLC).
  - `X99 2011-3 E5-2600 v4 SU 333811-008.pdf` — specification update oficial.
  - `e5-2016-brief.pdf` — visão geral da família E5 v4 (10–22 núcleos físicos ativos).
  - `Best-Practice-Guide_Haswell.pdf` — boas práticas de afinidade, cache e memória para Haswell/Broadwell-EP.
  - `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` — latência determinística e ruído de escalonamento.
  - `all-products_...white-papers59_en-us.pdf` — comparação Cluster-on-Die (CoD) vs Home Snoop (HS) em Broadwell-EP.
- **Otimização e Windows 11**:
  - `356477-Software-Optimization-Manual_V2.pdf` (153 págs., Tabela 1-7 — hierarquia Broadwell TLB/cache/latência).
  - `Windows System Internals 7e Part 1` (1120 págs., págs. 285–292 — nós NUMA e fatias de processadores lógicos no scheduler do Windows).
  - `windows-11-security-ebook.pdf2.pdf` (23 págs. — segurança baseada em hardware / VBS / Defender no Windows 11).

## 2. Principais Fatos Arquiteturais Aplicados no v7
1. **Topologia Broadwell-EP (10–22 núcleos físicos ativos)**:
   - CPUID `Family 0x06`, `Model 0x4F`, processo 14 nm, anel bidirecional (Ring Bus) + Cbo.
   - Cache por núcleo: **32 KB L1d**, **32 KB L1i**, **256 KB L2 privado**, linha de **64 B**, **2.5 MB de fatia L3 (LLC) por núcleo** (até 55 MB em 22C).
   - Suporte dinâmico para qualquer configuração entre **10 e 22 núcleos físicos ativos**, com SMT ON, OFF ou MISTO — sem assumir 14C/28T fixo.
2. **Hierarquia TLB & Latência (Tabela 1-7, `356477-Software-Optimization-Manual_V2.pdf`)**:
   - L1 ITLB 4 KB: 128 entradas, 4-way, **particionamento dinâmico** entre irmãos SMT.
   - L1 DTLB 4 KB: 64 entradas, 4-way, **particionamento fixo** por thread.
   - L2 Unified STLB: **1536 entradas** compartilhadas entre páginas de 4 KB e 2 MB.
   - Multiplicação FP melhorada de 5 → **3 ciclos** (SSE/AVX/FP); 72 load buffers e 42 store buffers.
   - *Implicação direta*: o v7 mede **INT, FP e SIMD** (`ExecutionUnitMetrics`) além de latência L1d/L2/L3/DRAM via pointer-chasing aleatório (Sattolo) e razão TLB 4 KB / 64 B.
3. **NUMA, Cluster-on-Die (CoD) & Windows Scheduler (`Windows System Internals 7e Part 1`)**:
   - O scheduler do Windows organiza processadores lógicos por **nó NUMA** e prefere manter threads quentes dentro do mesmo nó para evitar tráfego cross-domain.
   - Em Broadwell-EP com CoD/múltiplos nós, manter threads agrupadas no maior nó NUMA com `preferred_core_order[]` (núcleos de melhor boost single-thread primeiro) reduz contenção de anel e latência de memória.
   - `RelationProcessorDie == 1` **não** é exigido (evita falso positivo no E5-2680 v4 no Windows 11).
4. **Segurança Windows 11 (`windows-11-security-ebook.pdf2.pdf`)**:
   - VBS, Defender e proteções baseadas em hardware não devem ser desabilitados por otimizadores de jogos.
   - Por isso o ShaderCPU v7 opera **100% em modo usuário reversível**: sem MSRs, sem drivers de kernel, sem patch em executáveis, sem forçar clock, sem desligar núcleos/SMT, sem telemetria.
5. **Resolução de Timer Reversível (`timeBeginPeriod(1)`)**:
   - Aplicada somente durante a sessão ativa (F1 → F2 / perda de foco / saída), e **desabilitada automaticamente** se o experimento `TIMER_1MS_RESOLUTION` for classificado como `HARMFUL` no perfil SHCP v2.

## 3. Como Isso Vira os 9 Perfis (`SHCP v2`)
Em vez de um único número genérico, o v7 salva 9 perfis especializados (com **vencedor + segundo colocado + confiança %**):
`SINGLE_THREAD`, `MULTI_THREAD`, `CACHE_BOUND`, `MEMORY_BOUND`, `SMT`, `GAMING_MAIN`, `GAMING_WORKERS`, `GAMING_STREAMING`, `GAMING_MIXED`.

Durante o jogo (F1), **nenhum benchmark é executado**: o `A2_0_ForegroundAutoLease.cpp` carrega o `X99_OPT_PROFILE.bin` em memória e aplica dicas reversíveis instantâneas (`SetThreadIdealProcessorEx`) guiadas pelo orçamento de `GAMING_MIXED` (ou todos os núcleos físicos, se marcado) e pelo ranking de boost `preferred_core_order[]`.
