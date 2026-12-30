# ShaderCPU R8 — Relatório Técnico e Matriz de Preservação

## Escopo implementado (sem remover nada da R7)
- Novo header `next/core/shadercpu_r8_native.hpp`, mantendo exatamente os **5 módulos oficiais** (sem criar sexto módulo):
  - **Geração real de código de máquina x86-64 (`emitFmaAffineNativeX64`)**: *leaf functions* puras sem alocação de pilha, sem `CALL`, sem tocar registradores *non-volatile* (`RBX`, `RBP`, `RDI`, `RSI`, `R12–R15`, `XMM6–XMM15`).
  - **Dual ABI**: `SysV_AMD64` (`RDI/RSI/RDX/RCX`) e `Win64` (`RCX/RDX/R8/R9`) mapeados na entrada para os registradores voláteis `R8/R9/R10/R11`.
  - **Variantes emitidas**: `SSE2` (4-wide + tail escalar + `ret`) e `AVX2+FMA` (8-wide `vfmadd213ps` + **`vzeroupper`** `C5 F8 77` antes do tail SSE + `ret`).
  - **Loader `W^X` (`ExecutableCodeBuffer`)**: `VirtualAlloc(RW)` → `VirtualProtect(RX)` + `FlushInstructionCache` no Windows; `mmap(RW)` → `mprotect(RX)` no Linux. Zero `RWX`.
  - **Cache binário explícito `SHCC v2` (`NativeArtifactCacheV2`)**: camadas conceituais L0–L4 dentro de uma única classe enxuta; serialização *little-endian* explícita (zero `sizeof(struct)` crua); limites rígidos (`kShccV2MaxEntries = 256`, `kShccV2MaxCodeBytes = 16384`); estados `HIT / MISS / INVALID`; deduplicação; integridade dupla (`CRC32` + `FNV1a-64`); warmup assíncrono (`warmupNativeFmaAsync`).

## Classificação honesta de funcionalidades
| Funcionalidade | Status |
| :--- | :--- |
| CPU Architecture Backend (Broadwell-EP, L1/L2/L3, ISA, `i7-6950X` CPUID) | **IMPLEMENTED AND TESTED** |
| Emissor nativo x86-64 `FmaAffine` (`SSE2` + `AVX2+FMA` + `vzeroupper`) | **IMPLEMENTED AND TESTED** |
| Loader `W^X` (Linux `mmap`/`mprotect`) | **IMPLEMENTED AND TESTED** |
| Loader `W^X` (Windows `VirtualAlloc`/`VirtualProtect`/`FlushInstructionCache`) | **IMPLEMENTED BUT NOT TESTED** *(sem Windows SDK/MSVC neste sandbox Linux)* |
| Cache `SHCC v2` com reinício em 2 processos (`HIT` sem recompilar) | **IMPLEMENTED AND TESTED** |
| Autenticação criptográfica de origem dos artefatos | **NOT IMPLEMENTED** *(CRC32 + FNV1a-64 detectam corrupção, não substituem assinatura digital)* |
| Demais kernels da R7 emitidos via encoder nativo (hoje via AOT C++) | **PARTIALLY IMPLEMENTED** *(apenas `FmaAffine` possui emissão x86-64 nativa na R8.0)* |
| Integração em jogo fechado (ex.: GoW3 PC) com ganho real de FPS | **NOT IMPLEMENTED** *(limite arquitetural de binário fechado sem SDK/plugin)* |
| GUI, `i18n` (4 idiomas), `F1/F2`, loops reais 10/15/30 min, `SHCP v4/v5`, build estático | **PRESERVED** |

## Fontes PDF (reconciliação exata)
- 22 entradas PDF nos 4 ZIPs → **20 PDFs únicos por SHA-256** (`SCP-KNL (1).pdf` duplicata interna; `64-ia-32...vol-2a` repetido entre `BROADWELLEP.zip` e `nãosei.zip`).
- **16 únicos legíveis** via `pdftotext` (`LIDO`).
- **3 `PARCIAL`**: `gpugems.pdf`, `gpugems2.pdf`, `gpugems3.pdf` (somente sumário `[TRIAL VERSION]`).
- **1 `BLOCKED`**: `Windows System Internals 7e Part 1 (21.pdf` (`pdftotext` falhou).
