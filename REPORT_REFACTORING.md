# Refactoring, Micro-Optimization, and Brand-Reference Removal Report

## 1. New Portable-Primitives Header (`next/core/shadercpu_arch_style.hpp`)
Centralizes C++17 macros and utilities compatible with MSVC 2022, GCC, and Clang (no external dependencies):
- `SCPU_RESTRICT` (`__restrict` / `__restrict__`) to eliminate conservative aliasing assumptions in hot loops.
- `SCPU_LIKELY` / `SCPU_UNLIKELY` to help with branch prediction and *basic block* layout.
- `SCPU_PREFETCH_T0` / `SCPU_PREFETCH_NTA` (guarded by `#if defined(__x86_64__) || defined(_M_X64)`).
- `SCPU_ZEROUPPER()` (calls `_mm256_zeroupper()` when compiled with `__AVX2__`).
- `CacheLinePadded<T>` (`alignas(64)`) to isolate against *false sharing*.
- `ScopedFlushDenormals` (RAII sets the `FTZ` and `DAZ` bits in `MXCSR` and restores them in the destructor).
- `wrapIndex(sum, count)` to avoid integer modulo `%` in cluster queue loops.

## 2. Refactoring Existing Source Code
- **`next/core/shadercpu_v75_pool.hpp`**:
  - `ClusterCursor`: separated `next` (frequent atomic writes) and `end` (read-only during dispatch) onto distinct 64-byte cache lines.
  - `remaining_`: isolated with `alignas(64)` to avoid *cache-line bouncing* with `mtx_`/`generation_`.
  - `ClusterLocal` loop: replaced `(home + off) % nc` with `shadercpu::arch::wrapIndex(home + off, nc)`.
  - `workerDone_`: relaxed redundant `memory_order_release` to `memory_order_relaxed` (publication occurs in `remaining_.fetch_sub(1, acq_rel)`).
- **`next/core/shadercpu_v75_kernels.hpp`**:
  - Added `SCPU_RESTRICT` to `simdKernelScalar` and `simdKernelDispatch`.
  - Implemented two independent accumulators (`acc0`/`acc1`) in the `AVX2+FMA` (step 16) and `SSE2` (step 8) paths, using both FMA pipelines (BPG p. 5).
  - Added `ScopedFlushDenormals` and `SCPU_ZEROUPPER()` at the end of the `AVX2+FMA` block.
  - Eliminated 2 `-Waggressive-loop-optimizations` warnings present in the original version with `g++ -O2 -mavx2 -mfma`.
- **`next/core/shadercpu_v76_dispatch.hpp`**:
  - Included `shadercpu_arch_style.hpp` and qualified `cpuTiledTransform` with `SCPU_RESTRICT`.

## 3. Removal of Commercial References
- **Graphical interface (`X99FPSOPT.cpp`)**: 0 visible commercial references to CPU brands.
- **Translation tables (`shadercpu_i18n.hpp`)**: 0 mentions across all 4 languages (`pt-BR`, `en-US`, `es-ES`, `zh-CN`), verified by an assertion in `test_official_arch_i18n.cpp`.
- **Project documentation (`README_*.md`, `Compile.txt`, comments in `ShaderCPU.cpp` and `A2_0_ForegroundAutoLease.cpp`)**: promotional references replaced with neutral technical terminology (`E5 v4 class`, `Broadwell-EP`).
- **Preserved exception**: `detectCpu()` continues to read and display the actual *brand string* verbatim via `CPUID` (`0x80000002..0x80000004`), and `rb_x99_v4.hpp` retains technical SKU recognition without hardware misrepresentation.

## 4. R2 Update — Startup, Loading, GUI, and Full Build
- **`next/core/shadercpu_profile.hpp`**: replaced `crc32()` with a 1 KB lookup table aligned to 64 B (`alignas(64)`) and resident in L1D, preserving a 100% bit-identical output (`0x33EDB42F`).
- **`next/tools/X99FPSOPT.cpp`**:
  - Single cached `shadercpu::HardwareFingerprint g_liveHw` in `wWinMain()` (avoids a second `CPUID`/topology pass when updating the profile banner).
  - Persistent cache of GDI objects (`HBRUSH`/`HPEN`) created in `WM_CREATE` and released in `WM_DESTROY` (zero GDI kernel allocations/frees per `WM_PAINT`/`WM_DRAWITEM`).
  - `ProgressState` aligned with `alignas(64)`.
- **`next/tools/A2_0_ForegroundAutoLease.cpp`**: isolated `g_pollCtrl` with `alignas(64)`.
- **`next/project/X99FPSOPT_Combined.vcxproj`**: added `shadercpu_arch_style.hpp` and `shadercpu_i18n.hpp` and an explicit `Release|x64` block (`MaxSpeed`, `AnySuitable`, `IntrinsicFunctions`, `Speed`, `FunctionLevelLinking`, `StringPooling`, `WholeProgramOptimization`, `EnableCOMDATFolding`, `OptimizeReferences`, `UseLinkTimeCodeGeneration`), retaining safe SSE2 compatibility.

## 5. R3 Update — Project-Wide Audit and Cache-Line Isolation (29 C/C++ Files)
- **`next/core/shadercpu_v7_lab.hpp`**: isolated the `ready`/`go` atomic pairs (2 locations) and `phase`/`arrived` with `alignas(64)`. Intentionally left `SharedSameLine` unpadded because it is used to measure *false sharing* against `PaddedSeparateLines`.
- **`next/core/shadercpu_v7_game_kernels.hpp`**: isolated `next` and `checksum` onto separate 64-byte lines in `kernelJobSystem()`.
- **`next/core/shadercpu_engine.hpp`**: separated `cursor` (frequent atomic writes) and `end` (reads) in `WorkerSlot` onto distinct 64-byte cache lines.
- **`next/tools/A2_1_BackgroundMemoryLease.cpp`**: isolated `g_pending` with `alignas(64)`, moving it off the cache line shared with `g_foreground`.
