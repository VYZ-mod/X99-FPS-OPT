# ShaderCPU R7 — “Custom-Tailored Mod for X99 V4” Architecture

## Definition
**ShaderCPU** is a system for compiling, specializing, and persistently caching workloads for Broadwell-EP processors (`6/0x4F`), directly inspired by the GPU Shader Cache in graphics drivers (PTX → cubin/SASS, PSO cache, *coalescing*, divergence reduction, and precomputation), without removing any existing R6 component.

## The 5 Implemented Modules (`next/core/`)

1. **`shadercpu_arch_backend.hpp` — CPU Architecture Backend**
   - Static and dynamic profile for Broadwell-EP (`L1D 32 KB / 8-way / 4 cycles`, `L2 256 KB / 11 cycles`, `L3 35 MB`, `64 B` cache line, `2` 256-bit FMA pipelines, `3` store-address ports, DSB/LSD).
   - Never limits physical cores, disables SMT, or imposes restrictive affinity.
   - Calculates L1D/L2/L3 *tiling* sizes and recommends compilation flags (`-march=broadwell -mavx2 -mfma -mbmi2 -flto` / `/arch:AVX2 /GL /LTCG /MT`).
   - Generates a deterministic `backend_key_hash` for automatic cache invalidation.

2. **`shadercpu_workload_compiler.hpp` — Workload Optimization Compiler**
   - Declarative IR (`WorkloadIR`) with 6 actual classes: `FmaAffine`, `BranchlessClampSelect`, `TiledReduceSum`, `PrefixScanInclusive`, `ConstantFoldedLutMap`, `SoaTransformVec4`.
   - Ahead-of-time (AOT) compilation generating `CompiledVariant` with safe fallback (`AVX2+FMA → SSE2 → ReferenceScalar`).
   - Applied passes: *constant folding*, *branchless* predication (analogous to eliminating *warp divergence* on a GPU), L1/L2 *tiling*, `64 B` alignment, unrolling for DSB/LSD, and precomputation of a `64 B`-aligned LUT.

3. **`shadercpu_optimization_cache.hpp` — Optimization Cache (`SHCC v1`)**
   - Persistent binary cache keyed by `canonical_ir_hash + backend_key_hash + compiler_version + code_version`.
   - Automatic deduplication of identical variants (`dedup_hits`).
   - Integrity checking through IEEE 802.3 `crc32()`.
   - Automatic invalidation if the CPU, ISA, cache hierarchy, compiler, or code version changes.
   - Safe fallback when the cached ISA is not supported by the current CPU.
   - Optional memoization of repeated results (`ResultMemoKey`).

4. **`shadercpu_execution_pipeline.hpp` — Execution Pipeline**
   - Reuses a `64 B`-aligned `PersistentWorkerPool` (no thread creation/destruction per frame).
   - Work granularity aligned to 16 `float` (`64 B`) to avoid *false sharing*.
   - Automatic fallback to serial execution for small arrays.
   - No core limiting, no SMT disabling, and no restrictive affinity.

5. **`shadercpu_gaming_integration.hpp` — Gaming Integration**
   - Clear and honest separation:
     - **Closed-source executable:** only lightweight, fully reversible external policies (no telemetry, no core limiting, and no `mass_ideal_processor_hints` by default, to avoid degrading `1% low`).
     - **Native integration / SDK:** `precompileStandardSuite()` for shader-cache-style precompilation before execution.

## Fundamental Principle (No Illusions)
The cache does **not** automatically speed up a closed-source game executable just by existing. It saves recompilation and enables reuse of code specialized for Broadwell-EP; to produce actual additional FPS inside a game, the compiled kernels must replace real operations in that game, emulator, or its libraries.

## Sources Studied
- NVIDIA: `CUDA_C_Programming_Guide.pdf`, `EG_04_ProgrammingLanguages.pdf`, `gpugems.pdf`, `gpugems2.pdf`, `gpugems3.pdf`.
- Arquitetura 2011-3: `Best-Practice-Guide_Haswell.pdf`, `356477-Software-Optimization-Manual_V2.pdf`, `E5_2680V4.pdf.pdf`, `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `334165-022US_2011-3 E7-8800 4800v4.pdf`, `737973_best_practices_for_real-time_optimizations_rev1.1.pdf`, `cpumemory.pdf`, `vtune-profiler_cookbook_2023.0-766316-766317.pdf`, `SCP-KNL.pdf`, `e5-2016-brief.pdf`.
- Operating system: `Windows System Internals 7e Part 1`, `windows-11-security-ebook.pdf2.pdf`.
