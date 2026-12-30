# ShaderCPU R8 — Technical Report and Preservation Matrix

## Implemented Scope (without removing anything from R7)
- New `next/core/shadercpu_r8_native.hpp` header, retaining exactly the **5 official modules** (no sixth module created):
  - **Actual x86-64 machine-code generation (`emitFmaAffineNativeX64`)**: pure *leaf functions* with no stack allocation, no `CALL`, and no touching *non-volatile* registers (`RBX`, `RBP`, `RDI`, `RSI`, `R12–R15`, `XMM6–XMM15`).
  - **Dual ABI**: `SysV_AMD64` (`RDI/RSI/RDX/RCX`) and `Win64` (`RCX/RDX/R8/R9`) mapped on entry to volatile registers `R8/R9/R10/R11`.
  - **Emitted variants**: `SSE2` (4-wide + scalar tail + `ret`) and `AVX2+FMA` (8-wide `vfmadd213ps` + **`vzeroupper`** `C5 F8 77` before the SSE tail + `ret`).
  - **`W^X` loader (`ExecutableCodeBuffer`)**: `VirtualAlloc(RW)` → `VirtualProtect(RX)` + `FlushInstructionCache` on Windows; `mmap(RW)` → `mprotect(RX)` on Linux. No `RWX`.
  - **Explicit `SHCC v2` binary cache (`NativeArtifactCacheV2`)**: conceptual L0–L4 layers in a single lightweight class; explicit *little-endian* serialization (no raw `sizeof(struct)`); strict limits (`kShccV2MaxEntries = 256`, `kShccV2MaxCodeBytes = 16384`); `HIT / MISS / INVALID` states; deduplication; dual integrity checks (`CRC32` + `FNV1a-64`); asynchronous warmup (`warmupNativeFmaAsync`).

## Honest Feature Classification
| Feature | Status |
| :--- | :--- |
| CPU Architecture Backend (Broadwell-EP, L1/L2/L3, ISA, `i7-6950X` CPUID) | **IMPLEMENTED AND TESTED** |
| Native x86-64 `FmaAffine` emitter (`SSE2` + `AVX2+FMA` + `vzeroupper`) | **IMPLEMENTED AND TESTED** |
| Loader `W^X` (Linux `mmap`/`mprotect`) | **IMPLEMENTED AND TESTED** |
| `W^X` loader (Windows `VirtualAlloc`/`VirtualProtect`/`FlushInstructionCache`) | **IMPLEMENTED BUT NOT TESTED** *(no Windows SDK/MSVC in this Linux sandbox)* |
| `SHCC v2` cache across 2-process restart (`HIT` without recompilation) | **IMPLEMENTED AND TESTED** |
| Cryptographic authentication of artifact origin | **NOT IMPLEMENTED** *(CRC32 + FNV1a-64 detect corruption; they do not replace a digital signature)* |
| Other R7 kernels emitted through the native encoder (currently via AOT C++) | **PARTIALLY IMPLEMENTED** *(`FmaAffine` is the only one with native x86-64 emission in R8.0)* |
| Closed-game integration (e.g., GoW3 PC) with actual FPS gains | **NOT IMPLEMENTED** *(architectural limitation of a closed binary without an SDK/plugin)* |
| GUI, `i18n` (4 languages), `F1/F2`, actual 10/15/30-minute loops, `SHCP v4/v5`, static build | **PRESERVED** |

## PDF Sources (Exact Reconciliation)
- 22 PDF entries across the 4 ZIPs → **20 unique PDFs by SHA-256** (`SCP-KNL (1).pdf` is an internal duplicate; `64-ia-32...vol-2a` is duplicated between `BROADWELLEP.zip` and `nãosei.zip`).
- **16 unique, readable PDFs** via `pdftotext` (`READ`).
- **3 `PARTIAL`**: `gpugems.pdf`, `gpugems2.pdf`, `gpugems3.pdf` (only the `[TRIAL VERSION]` table of contents).
- **1 `BLOCKED`**: `Windows System Internals 7e Part 1 (21.pdf` (`pdftotext` failed).
