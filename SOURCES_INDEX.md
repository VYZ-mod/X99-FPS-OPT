# X99 FPS OPT — Source index

The active source tree is organized under [`next/`](next/README.md). The repository root retains its standalone guides, build helper, and reports.

## Project folders

- [`next/core/`](next/core/) — shared C++ headers for hardware/topology detection, scheduling, training, profiles, runtime policy, and optimization modules.
- [`next/tools/`](next/tools/) — Windows GUI (`X99FPSOPT.cpp`), CLI (`ShaderCPU.cpp`), hook DLL, and supporting utilities.
- [`next/project/`](next/project/) — Visual Studio solution/project and cross-compile/PGO scripts.
- [`next/tests/`](next/tests/) — C++ tests, Python contract tests, sample data, and validation logs.
- [`next/docs/`](next/docs/) — engineering documentation scoped to the `next/` source tree.
- `next/artifacts/` — generated build outputs; build scripts create this folder when needed.

## Key entry points

- [`next/tools/X99FPSOPT.cpp`](next/tools/X99FPSOPT.cpp) — Win32 GUI and main application flow.
- [`next/tools/ShaderCPU.cpp`](next/tools/ShaderCPU.cpp) — command-line training and diagnostics entry point.
- [`next/tools/A2_0_ForegroundAutoLease.cpp`](next/tools/A2_0_ForegroundAutoLease.cpp) — foreground thread-placement planner and reversible lease.
- [`next/tools/A2_1_BackgroundMemoryLease.cpp`](next/tools/A2_1_BackgroundMemoryLease.cpp) — opt-in background memory-priority lease.
- [`next/project/X99FPSOPT.sln`](next/project/X99FPSOPT.sln) — Visual Studio solution.
- [`next/project/X99FPSOPT_Combined.vcxproj`](next/project/X99FPSOPT_Combined.vcxproj) — x64 Windows application project.
- [`next/docs/ENGINEERING_STAGE_A2_1_BACKGROUND_MEMORY_PRIORITY.md`](next/docs/ENGINEERING_STAGE_A2_1_BACKGROUND_MEMORY_PRIORITY.md) — background memory-priority design and safety notes.

## Root documentation

The root-level `docs/` directory, when present, is separate from `next/docs/`; their contents are not interchangeable.
