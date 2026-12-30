# ShaderCPU R12 — Universal X99 2011-3 E5 v4 (Broadwell-EP) Report

Base imutável preservada: `ShaderCPU_X99FPSOPT_OFFICIAL_R11.zip` (`95` arquivos, `0` remoções).
Arquitetura preservada: exatamente os **5 módulos oficiais** (nenhum 6º módulo criado).

## 1. Fontes PDF verificadas nesta entrega
- `X99 2011-3 E5-2600 v4 SU 333811-008.pdf` (April 2022, dentro de `BROADWELLEP.zip`):
  - Steppings Broadwell-EP: **`B0 / M0 / R0`** (Family `0x06`, Model `0x4F`).
  - Errata **`BDF103`**: *"When Operating at Maximum Uncore Frequency, The Processor May Hang"* — diretamente aplicada como trava de segurança no `validateMsrPlan(0x620, ...)` exigindo `min_ratio <= max_ratio - 1`.
- `E5_2680V4.pdf.pdf` (Order No. `333809-003US`, Datasheet Vol. 1, 58 páginas / 8.198 linhas extraídas).
- `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` (boas práticas de CAT, latência e afinidade).

## 2. Matriz de Auditoria R11 → R12 (5 Módulos Oficiais)

| Módulo | Recurso | Status na R11 | Status na R12 | Evidência / Limite honesto |
|---|---|---|---|---|
| 1. CPU Architecture Backend | Detecção dinâmica LCC/MCC/HCC + CPUID `0x0B`/`0x06`/`0x07`/`0x0A`/`0x80000007` | Parcial (`rb_x99_v4.hpp` focado em MCC/10–22C) | **Completa e funcional (user-mode)** | `probeUniversalX99V4Topology()` + `classifyDieByCoreCount()` testados para 6C, 10C, 12C, 14C, 18C e 22C (`direct_ring_id_from_cpuid = false` honesto). |
| 1. CPU Architecture Backend | Agrupamento dinâmico de anéis por matriz de latência $N \times N$ | Ausente | **Completa e funcional** | `inferRingClustersFromLatency()` testado em matriz 18C HCC simulada (`35 ns` intra-anel vs `62 ns` cross-ring SBox). |
| 2. Workload Optimization Compiler | Gate de promoção AVX2 considerando *downclock* | Parcial (`vzeroupper` + benchmark sem taxa de clock) | **Completa e funcional** | `evaluateAvx2PromotionGate()`: promove em `eff=1.57x` com `drop=8.6%` e segura em ganho marginal. |
| 2. Workload Optimization Compiler | Prefetching adaptativo `PREFETCHT0` / `PREFETCHNTA` | Ausente | **Completa e funcional** | `prefetchAdaptiveRead()` via `_mm_prefetch` (`_MM_HINT_T0` dados quentes, `_MM_HINT_NTA` streaming). |
| 3. Optimization Cache | Fila SPSC lock-free `alignas(128)` sem `LOCK CMPXCHG`/`XCHG` | Parcial (`alignas(64)` no pool/lab) | **Completa e funcional** | `SpscRingBuffer<T, 64>` + `cpuRelaxPause()` (`_mm_pause()`), validado em `testLockFreeSpscRingBuffer`. |
| 4. Execution Pipeline | Política unificada dinâmica para 8 classes de workload | Parcial | **Completa e funcional** | `buildUnifiedWorkloadPolicy()` escala automaticamente para LCC/MCC/HCC sem fixar 7 ou 14 núcleos e preservando SMT. |
| 4. Execution Pipeline | `TimingSourceController` (Invariant TSC / QPC / cache de leituras) | Ausente | **Completa e funcional** | `cachedNowUs()` reduz leituras globais sem desativar HPET nem serviços do Windows. |
| 5. Gaming Integration | Allowlist MSR/PMON (`0x620` BDF103, `0x770`/`0xDB0` RO, `0x1A4`/`0xC8F`/`0xC90` RO) | Ausente | **Completa e funcional (user-mode)** | `validateMsrPlan()` bloqueia `0x620` no teto absoluto (`BDF103`), bloqueia escritas não validadas em `0x770`/`0xDB0` e mede overhead (`152.0 ns`). Leitura/escrita real exige driver Ring 0 assinado. |
| 5. Gaming Integration | Plano reversível PCIe / R2PCIe / DDIO / MSI-X | Ausente | **Completa e funcional (plano/gate)** | `buildPcieGpuDomainPlan()` só ativa preferência de anel PCIe quando confirmado por probe, nunca fixa APIC IDs e nunca desliga *interrupt coalescing*. |
| 5. Gaming Integration | Hook user-mode IAT + Large Pages 2 MB + Working Set + Anti-cheat | Completa (R11) | **Preservada** | `test_r11_hook` e `test_shadercpu_r9_features` 100% PASS. |

## 3. Resultados Reais Verificados (Linux x86-64, `g++ 12.2.0`)
- **Testes C++**: **`19/19 PASS`** (`pass=19 fail=0`)
  - `test_r12_broadwell_universal`: `PASS` (`eff1=1.57x drop1=8.6%`, `policies=8`, `overhead=152.0ns`, `fam=0x6 mod=0x8F step=8 phys=2 log=2 die=NON_BDW_EP_OR_GENERIC`).
  - `test_r11_hook`: `PASS` (`hits=1 misses=1 lp_up=1 restored=1`).
  - `test_shadercpu_r8_native`: `scalar=46.1us sse2=22.2us avx2_fma=16.0us sse_bytes=102`.
  - `test_shadercpu_r7_arch`: `scalar=47.7us opt=44.7us diff=0.000000 memo=OK`.
- **Persistência em 2 processos (`SHCC v2`)**:
  - Processo 1 (`--phase=write`): `MISS->COMPILED 109 bytes in 2.08us`
  - Processo 2 (`--phase=read`): `WARM CACHE HIT (no recompile) 109 bytes loaded in 31.26us, verified OK`
- **Contratos Python**: `4/4 PASS` (`test_r12_wiring_contract.py`, `test_r10_wiring_contract.py`, `test_v77_wiring_contract.py`, `test_gui_integration_contract.py`).

## 4. Limitações Honestas
- **Driver Ring 0 ausente:** leitura/escrita real em MSRs (`0x620`, `0x1A4`, `0x770`, `0xDB0`, `0xC8F`, `0xC90`), PMON Uncore (`UNC_CBO_TOR_OCCUPANCY`, `UNC_SBO_RING_BOUNCE`, `UNC_SBO_TXR_INSERTS`) e PCI MMIO (`Device 18 HA0/HA1`, `SAD 0x6FFC`) **exige driver kernel assinado no Windows**; o projeto mantém `ring0_driver_present = false` e impõe allowlist + margem BDF103.
- **Testes em X99 2011-3 E5 v4 real:** a VM Linux roda em CPU `0x6 / 0x8F` (2 vCPUs), portanto métricas de FPS / `1% low` / `0.1% low` / temperatura / ocupação de anel em hardware Broadwell-EP físico precisam ser medidas no seu Windows.
