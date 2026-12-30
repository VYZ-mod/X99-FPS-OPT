# ShaderCPU X99 FPS OPT — V7.5 REAL

Architectural evolution from V7.4 to an adaptive CPU specialization and optimization system (E5 v4 class Broadwell-EP, 10–22 active physical cores, Windows 11), with no Pairlat, no MSR/BIOS/clock edits, no `REALTIME`, and fully reversible with F2.

## How to Build on Windows (Visual Studio 2022)
1. Abra `next/project/X99FPSOPT.sln`.
2. Select **`Release | x64`** (`PlatformToolset v143`, `C++17`).
3. Build (**Build Solution**). All new `shadercpu_v75_*.hpp` headers are already registered in `X99FPSOPT_Combined.vcxproj`.

## Key Documents
- `docs/ARCH_V75_SHADERCPU.md` — Mapping HLSL/FX principles to x86_64 CPUs.
- `docs/AUDIT_AND_FIXES_V75.md` — Actual V7.4 bugs fixed and documented limitations.
- `docs/BIN_FORMAT_SHCP_V4.md` — `SHCP v4` format and safe migration from `SHCP v3`.

## Automated Tests (Linux/GCC)
All 4 C++ tests (`test_shadercpu_v75.cpp`, `test_win_runtime.cpp`, `test_f1_policy.cpp`, `test_shadercpu_v7.cpp`) passed with `-std=c++17 -O2 -Wall -Wextra -pthread` and **0 warnings**.
