# ShaderCPU X99 FPS OPT — V7.5 REAL

Evolução arquitetural da V7.4 para um sistema de especialização e otimização adaptativa de CPU (E5 v4 class Broadwell-EP, 10–22 núcleos físicos ativos, Windows 11), sem Pairlat, sem MSR/BIOS/clock edits, sem `REALTIME` e 100% reversível no F2.

## Como Compilar no Windows (Visual Studio 2022)
1. Abra `next/project/X99FPSOPT.sln`.
2. Selecione **`Release | x64`** (`PlatformToolset v143`, `C++17`).
3. Compile (**Build Solution**). Todos os novos headers `shadercpu_v75_*.hpp` já estão registrados em `X99FPSOPT_Combined.vcxproj`.

## Principais Documentos
- `docs/ARCH_V75_SHADERCPU.md` — Mapeamento dos princípios HLSL/FX para CPU x86_64.
- `docs/AUDIT_AND_FIXES_V75.md` — Bugs reais corrigidos da V7.4 e limitações honestas.
- `docs/BIN_FORMAT_SHCP_V4.md` — Formato `SHCP v4` e migração segura de `SHCP v3`.

## Testes Automatizados (Linux/GCC)
Todos os 4 testes C++ (`test_shadercpu_v75.cpp`, `test_win_runtime.cpp`, `test_f1_policy.cpp`, `test_shadercpu_v7.cpp`) passaram com `-std=c++17 -O2 -Wall -Wextra -pthread` e **0 avisos**.
