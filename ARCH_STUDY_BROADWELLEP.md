# Technical Study of the X99 2011-3 E5 v4 Architecture (Broadwell-EP)

Summary of findings from the PDFs provided in `BROADWELLEP.zip` that informed the **ShaderCPU** project:

1. **Sources studied**
   - `E5_2680V4.pdf.pdf` — *X99 2011-3 E5 v4 Family Technical Datasheet* (58 pages)
   - `Best-Practice-Guide_Haswell.pdf` — *Best Practice Guide Haswell/Broadwell* (95 pages)
   - `e5-2016-brief.pdf` — *X99 2011-3 E5-2600 v4 Product Brief* (6 pages)
   - `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` — *Best Practices for Real-Time Optimizations* (13 pages)
   - `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `334165-022US_2011-3 E7-8800 4800v4.pdf`, `64-ia-32-architectures-software-developer-vol-2a-manual.pdf` (supplementary errata and ISA references).

2. **Key Broadwell-EP microarchitecture characteristics (14 nm)**
   - **CPUID family/model**: Family `0x06`, Model `0x4F`.
   - **Active topologies**: up to **22 cores / 44 threads** per socket in LCC, MCC, and HCC variants. ShaderCPU reads the actual topology through the OS and accepts any configuration with **10 to 22 active physical cores**.
   - **Per-core cache hierarchy**:
     - **L1d / L1i**: 32 KB data + 32 KB instructions (**64-byte** cache line).
     - **L2 (MLC)**: 256 KB dedicated per core.
     - **L3 (LLC)**: **2.5 MB per core** (up to 55 MB in 22C), shared through the **bidirectional Ring Bus** and **Cbo** coherence boxes.
   - **Memory and interconnect**: DDR4 up to 2400 MT/s (quad-channel), QPI up to 9.6 GT/s, AVX2 support, and coherence modes / Cluster-on-Die (CoD exposed as 2 NUMA nodes in the OS).

3. **How each finding informed ShaderCPU engineering decisions**
   - **64-byte alignment (`alignas(64)`)**: each queue slot/worker counter in `shadercpu_engine.hpp` is isolated on its own cache line to eliminate *false sharing* and unnecessary Ring Bus/Cbo traffic.
   - **Tile sweep based on actual cache sizes**: tests `8`, `16`, `32 KB` (fits in L1d), `64`, `128`, `256 KB` (fits in L2), and `512`, `1024`, `2560 KB` (fits in the 2.5 MB L3 slice per core).
   - **SMT vs. physical cores**: because two logical threads on the same physical core share execution units, L1, and L2, training directly compares `workers <= N_physical` with `workers > N_physical`.
   - **Locality and work stealing (`ClusterLocalSteal`)**: when a worker exhausts its queue, it first attempts to steal tasks from neighboring indices (a locality proxy), reducing contention between distant regions of the chip.
   - **Focus on jitter/tail latency**: following the real-time optimization guide, the profile optimizes not only average throughput but also **p99** and **MAD** (median absolute deviation), avoiding fast but unstable configurations.
   - **Conservatism and reversibility**: it does not manipulate MSRs (e.g., CAT/RDT) directly in user mode without a driver or change frequencies; it uses only safe Windows policies and the internal control of the ShaderCPU engine.

4. **Additional refinements (`nãosei.zip` — Software Optimization Manual V2 & HPC Broadwell-EP)**
   - **Table 1-7 (Broadwell Microarchitecture)**:
     - L1 DTLB 4 KB (64 entries, 4-way, **fixed** per thread), L1 DTLB 2 MB/4 MB (32 entries), L1 ITLB 4 KB (128 entries, **dynamically shared** between SMT threads), and unified L2 STLB (1536 entries).
     - FP multiply latency reduced from 5 to **3 cycles** (SSE/AVX/FP); 72 load buffers and 42 store buffers; 64 B/cycle L2 line.
   - **Direct consequence in v6 (`shadercpu_microarch.hpp`)**:
     - Real *pointer-chasing* probe (random Sattolo permutation across 64 B nodes) to defeat prefetchers and measure actual L1d → L2 → L3 → DRAM latency + TLB stride ratio (4 KB vs. 64 B).
     - Physical cores ranked by sustained *single-thread* performance (a proxy for effective boost/GHz), saved in `preferred_core_order[]` in `X99_OPT_PROFILE.bin` so the fastest cores can be assigned to the hottest threads.
     - Reversible **1 ms** timer (`timeBeginPeriod(1)`/`timeEndPeriod(1)`), **7 (profile) vs. 14 (all physical cores)** toggle, and **CPU-Z target** mode (`cpuz_x64.exe`/`cpuz.exe` even when not maximized or focused).
