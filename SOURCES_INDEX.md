# X99 FPS OPT — Unified GUI source index

## Main application
- `next/tools/X99FPSOPT.cpp` — Win32 GUI, CPUID/SKU identification, Pairlat calibration button, global F1/F2, automatic restoration.
- `next/project/X99FPSOPT.sln` — Visual Studio solution.
- `next/project/X99FPSOPT_Combined.vcxproj` — single x64 Windows GUI executable target.

## Integrated modules
- `next/tools/pairlat.cpp` — variable-core Pairlat measurement, CSV v4 output, comparison and self-test.
- `next/tools/A2_0_ForegroundAutoLease.cpp` — measured foreground thread-placement planner, conservative gate, one-shot GUI bridge and standalone lease entry.
- `next/tools/A1_9_LargePagesCheck.cpp` — read-only large-page diagnostic.
- `next/tools/A2_1_BackgroundMemoryLease.cpp` — explicit-allowlist background memory-priority lease.

## Shared core
- `next/core/rb_x99_v4.hpp` — X99 2011-3 E5-26xx/E5-46xx v4 family identity filter (live core counts are read from Windows).
- `next/core/rb_pairlat_validate.hpp` — Pairlat CSV v4 parser for variable physical-core and logical-thread counts.
- `next/core/rb_cluster_plan.hpp` — variable-core placement planner (10–22 active cores; all supported active counts are read at runtime).
- `next/core/rb_placement_gate.hpp` — variable-dimension conservative placement gate.
- `next/core/rb_hot_thread_select.hpp` — workload-driven hot-thread selection.

## Tests
- `next/tests/` — portable C++ and Python contract tests, including 10–22-core matrix cases, SMT ON/OFF/mixed topology cases.
