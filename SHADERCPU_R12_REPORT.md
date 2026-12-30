# ShaderCPU R12 — Universal X99 2011-3 E5 v4 (Broadwell-EP) Report

Immutable base preserved: `ShaderCPU_X99FPSOPT_OFFICIAL_R11.zip` (`95` files, `0` removals).
Architecture preserved: exactly the **5 official modules** (no 6th module created).

## 1. PDF Sources Verified in This Release
- `X99 2011-3 E5-2600 v4 SU 333811-008.pdf` (April 2022, inside `BROADWELLEP.zip`):
  - Steppings Broadwell-EP: **`B0 / M0 / R0`** (Family `0x06`, Model `0x4F`).
  - Erratum **`BDF103`**: *"When Operating at Maximum Uncore Frequency, The Processor May Hang"*—directly applied as a safety guard in `validateMsrPlan(0x620, ...)`, requiring `min_ratio <= max_ratio - 1`.
- `E5_2680V4.pdf.pdf` (Order No. `333809-003US`, Datasheet Vol. 1, 58 pages / 8,198 extracted lines).
- `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` (CAT, latency, and affinity best practices).

## 2. R11 → R12 Audit Matrix (5 Official Modules)

| Module | Feature | R11 status | R12 status | Evidence / Honest limitation |
|---|---|---|---|---|
| 1. CPU Architecture Backend | Dynamic LCC/MCC/HCC detection + CPUID `0x0B`/`0x06`/`0x07`/`0x0A`/`0x80000007` | Partial (`rb_x99_v4.hpp` focused on MCC/10–22C) | **Complete and functional (user mode)** | `probeUniversalX99V4Topology()` + `classifyDieByCoreCount()` tested for 6C, 10C, 12C, 14C, 18C, and 22C (`direct_ring_id_from_cpuid = false` honestly). |
| 1. CPU Architecture Backend | Dynamic ring clustering from an $N \times N$ latency matrix | Absent | **Complete and functional** | `inferRingClustersFromLatency()` tested on a simulated 18C HCC matrix (`35 ns` intra-ring vs. `62 ns` cross-ring SBox). |
| 2. Workload Optimization Compiler | AVX2 promotion gate accounting for *downclock* | Partial (`vzeroupper` + benchmark without clock-rate measurement) | **Complete and functional** | `evaluateAvx2PromotionGate()`: promotes at `eff=1.57x` with `drop=8.6%` and holds on marginal gains. |
| 2. Workload Optimization Compiler | Adaptive `PREFETCHT0` / `PREFETCHNTA` prefetching | Absent | **Complete and functional** | `prefetchAdaptiveRead()` via `_mm_prefetch` (`_MM_HINT_T0` for hot data, `_MM_HINT_NTA` for streaming). |
| 3. Optimization Cache | Lock-free SPSC queue `alignas(128)` without `LOCK CMPXCHG`/`XCHG` | Partial (`alignas(64)` in pool/lab) | **Complete and functional** | `SpscRingBuffer<T, 64>` + `cpuRelaxPause()` (`_mm_pause()`), validated in `testLockFreeSpscRingBuffer`. |
| 4. Execution Pipeline | Unified dynamic policy for 8 workload classes | Partial | **Complete and functional** | `buildUnifiedWorkloadPolicy()` automatically scales to LCC/MCC/HCC without fixing the core count at 7 or 14, while preserving SMT. |
| 4. Execution Pipeline | `TimingSourceController` (Invariant TSC / QPC / read cache) | Absent | **Complete and functional** | `cachedNowUs()` reduces global reads without disabling HPET or Windows services. |
| 5. Gaming Integration | MSR/PMON allowlist (`0x620` BDF103, `0x770`/`0xDB0` RO, `0x1A4`/`0xC8F`/`0xC90` RO) | Absent | **Complete and functional (user mode)** | `validateMsrPlan()` blocks `0x620` at the absolute limit (`BDF103`), blocks unvalidated writes to `0x770`/`0xDB0`, and measures overhead (`152.0 ns`). Actual reads/writes require a signed Ring 0 driver. |
| 5. Gaming Integration | Reversible PCIe / R2PCIe / DDIO / MSI-X plan | Absent | **Complete and functional (plan/gate)** | `buildPcieGpuDomainPlan()` enables PCIe ring preference only when confirmed by a probe, never pins APIC IDs, and never disables *interrupt coalescing*. |
| 5. Gaming Integration | Hook user-mode IAT + Large Pages 2 MB + Working Set + Anti-cheat | Complete (R11) | **Preserved** | `test_r11_hook` and `test_shadercpu_r9_features` 100% PASS. |

## 3. Actual Verified Results (Linux x86-64, `g++ 12.2.0`)
- **C++ tests**: **`19/19 PASS`** (`pass=19 fail=0`)
  - `test_r12_broadwell_universal`: `PASS` (`eff1=1.57x drop1=8.6%`, `policies=8`, `overhead=152.0ns`, `fam=0x6 mod=0x8F step=8 phys=2 log=2 die=NON_BDW_EP_OR_GENERIC`).
  - `test_r11_hook`: `PASS` (`hits=1 misses=1 lp_up=1 restored=1`).
  - `test_shadercpu_r8_native`: `scalar=46.1us sse2=22.2us avx2_fma=16.0us sse_bytes=102`.
  - `test_shadercpu_r7_arch`: `scalar=47.7us opt=44.7us diff=0.000000 memo=OK`.
- **Persistence across 2 processes (`SHCC v2`)**:
  - Process 1 (`--phase=write`): `MISS->COMPILED 109 bytes in 2.08us`
  - Process 2 (`--phase=read`): `WARM CACHE HIT (no recompile) 109 bytes loaded in 31.26us, verified OK`
- **Python contracts**: `4/4 PASS` (`test_r12_wiring_contract.py`, `test_r10_wiring_contract.py`, `test_v77_wiring_contract.py`, `test_gui_integration_contract.py`).

## 4. Honest Limitations
- **No Ring 0 driver:** actual reads/writes to MSRs (`0x620`, `0x1A4`, `0x770`, `0xDB0`, `0xC8F`, `0xC90`), Uncore PMON (`UNC_CBO_TOR_OCCUPANCY`, `UNC_SBO_RING_BOUNCE`, `UNC_SBO_TXR_INSERTS`), and PCI MMIO (`Device 18 HA0/HA1`, `SAD 0x6FFC`) **require a signed Windows kernel driver**; the project keeps `ring0_driver_present = false` and enforces an allowlist + BDF103 margin.
- **Testing on actual X99 2011-3 E5 v4 hardware:** the Linux VM runs on CPU `0x6 / 0x8F` (2 vCPUs), so FPS / `1% low` / `0.1% low` / temperature / ring occupancy metrics on physical Broadwell-EP hardware must be measured on your Windows system.
