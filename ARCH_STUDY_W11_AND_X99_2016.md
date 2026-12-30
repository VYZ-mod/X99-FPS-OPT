# Architecture Study — Windows 11 & X99 2011-3 E5 v4 (Broadwell-EP, 2016)

This document consolidates the technical findings extracted from the provided PDFs (`BROADWELLEP.zip` and `nãosei.zip`) that inform **ShaderCPU v7 — Deep Gaming Optimizer**.

## 1. Documents Studied
- **Broadwell-EP / X99 2011-3 E5-2600 v4 (2016)**:
  - `E5_2680V4.pdf.pdf` — E5-2680 v4 specifications (14C/28T, 35 MB LLC).
  - `X99 2011-3 E5-2600 v4 SU 333811-008.pdf` — official specification update.
  - `e5-2016-brief.pdf` — overview of the E5 v4 family (10–22 active physical cores).
  - `Best-Practice-Guide_Haswell.pdf` — affinity, cache, and memory best practices for Haswell/Broadwell-EP.
  - `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` — deterministic latency and scheduling noise.
  - `all-products_...white-papers59_en-us.pdf` — comparison of Cluster-on-Die (CoD) and Home Snoop (HS) on Broadwell-EP.
- **Optimization and Windows 11**:
  - `356477-Software-Optimization-Manual_V2.pdf` (153 pages, Table 1-7 — Broadwell TLB/cache/latency hierarchy).
  - `Windows System Internals 7e Part 1` (1,120 pages, pp. 285–292 — NUMA nodes and logical-processor slices in the Windows scheduler).
  - `windows-11-security-ebook.pdf2.pdf` (23 pages — hardware-based security / VBS / Defender in Windows 11).

## 2. Key Architectural Facts Applied in v7
1. **Broadwell-EP topology (10–22 active physical cores)**:
   - CPUID `Family 0x06`, `Model 0x4F`, 14 nm process, bidirectional ring (Ring Bus) + Cbo.
   - Per-core cache: **32 KB L1d**, **32 KB L1i**, **256 KB private L2**, **64 B** line, **2.5 MB L3 (LLC) slice per core** (up to 55 MB in 22C).
   - Dynamic support for any configuration from **10 to 22 active physical cores**, with SMT ON, OFF, or MIXED—without assuming a fixed 14C/28T configuration.
2. **TLB hierarchy & latency (Table 1-7, `356477-Software-Optimization-Manual_V2.pdf`)**:
   - L1 ITLB 4 KB: 128 entries, 4-way, **dynamic partitioning** between SMT siblings.
   - L1 DTLB 4 KB: 64 entries, 4-way, **fixed partitioning** per thread.
   - L2 Unified STLB: **1536 entries** shared between 4 KB and 2 MB pages.
   - Improved FP multiplication from 5 to **3 cycles** (SSE/AVX/FP); 72 load buffers and 42 store buffers.
   - *Direct implication*: v7 measures **INT, FP, and SIMD** (`ExecutionUnitMetrics`) in addition to L1d/L2/L3/DRAM latency through random pointer chasing (Sattolo) and the 4 KB / 64 B TLB ratio.
3. **NUMA, Cluster-on-Die (CoD) & Windows Scheduler (`Windows System Internals 7e Part 1`)**:
   - The Windows scheduler organizes logical processors by **NUMA node** and prefers to keep hot threads within the same node to avoid cross-domain traffic.
   - On Broadwell-EP with CoD/multiple nodes, keeping threads grouped within the largest NUMA node using `preferred_core_order[]` (highest single-thread boost cores first) reduces ring contention and memory latency.
   - `RelationProcessorDie == 1` is **not** required (avoids a false positive on the E5-2680 v4 in Windows 11).
4. **Windows 11 security (`windows-11-security-ebook.pdf2.pdf`)**:
   - Game optimizers should not disable VBS, Defender, or hardware-based protections.
   - Therefore, ShaderCPU v7 operates **entirely in reversible user mode**: no MSRs, kernel drivers, executable patching, forced clocks, disabling cores/SMT, or telemetry.
5. **Reversible timer resolution (`timeBeginPeriod(1)`)**:
   - Applied only during the active session (F1 → F2 / loss of focus / exit), and **automatically disabled** if the `TIMER_1MS_RESOLUTION` experiment is classified as `HARMFUL` in the SHCP v2 profile.

## 3. How This Produces the 9 Profiles (`SHCP v2`)
Instead of one generic number, v7 saves 9 specialized profiles (with **winner + runner-up + confidence %**):
`SINGLE_THREAD`, `MULTI_THREAD`, `CACHE_BOUND`, `MEMORY_BOUND`, `SMT`, `GAMING_MAIN`, `GAMING_WORKERS`, `GAMING_STREAMING`, `GAMING_MIXED`.

During gameplay (F1), **no benchmark is run**: `A2_0_ForegroundAutoLease.cpp` loads `X99_OPT_PROFILE.bin` into memory and applies immediate, reversible hints (`SetThreadIdealProcessorEx`) guided by the `GAMING_MIXED` budget (or all physical cores, if selected) and the `preferred_core_order[]` boost ranking.
