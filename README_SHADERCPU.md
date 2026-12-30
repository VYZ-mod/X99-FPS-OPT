# ShaderCPU — Adaptive Optimizer (E5 v4 class Broadwell-EP)

**ShaderCPU** is an adaptive calibration module built on the unified `X99FPSOPT_UNIFIED_E5V4_10_TO_22_DYNAMIC` version. Instead of applying a generic profile to every 2011-3 CPU, it measures the actual computer at runtime, tests controlled configurations, learns which combinations deliver better throughput with lower tail latency (p99) and jitter (MAD), and saves the result in its own binary file: **`X99_OPT_PROFILE.bin`** (`SHCP v1` format with CRC32 integrity checking and a machine fingerprint).

---

## How It Works (4 Steps)

1. **Hardware identification (automatic diagnostics)**
   - Identifies the CPU string, family/model (`Family 6 / Model 0x4F` for Broadwell-EP), active physical cores (10 to 22), active logical threads, SMT state (`ON`, `OFF`, or `MIXED`), NUMA nodes, and cache hierarchy (L1d, L2, L3, 64 B cache line) through CPUID/OS.
   - It does not rely on a fixed SKU list or assume that every processor has the same topology (it supports LCC, MCC, and HCC, including BIOS-disabled cores).

2. **Controlled training (calibration)**
   - Runs warmup and multiple repetitions per configuration to avoid random choices caused by Windows spikes.
   - **Sweep A — Workers & SMT**: compares worker counts using only physical cores (`N/2`, `N-2`, `N-1`, `N`) versus logical threads with SMT (`N + N/2`, `2N`).
   - **Sweep B — Task distribution & work stealing**: compares `STATIC_CONTIGUOUS`, `WORK_STEALING_DEQUE`, and `CLUSTER_LOCAL_STEAL` (preferentially stealing from nearby neighbors), with batch sizes (`steal_batch`) of 1, 2, and 4.
   - **Sweep C — Tiles & cache**: tests tile sizes aligned with the Broadwell-EP hierarchy (`8`, `16`, `32 KB` L1d, `64`, `128`, `256 KB` L2, `512`, `1024`, `2560 KB` L3 slice per core), with slots aligned to 64 bytes (`alignas(64)`) to avoid *false sharing*.
   - **Composite metric**: combines throughput (`Mops/s`), `p50`/`p95`/`p99` latency, and stability (`MAD`).

3. **Profile generation (`X99_OPT_PROFILE.bin`)**
   - Saves the **CRC32**-validated binary profile containing the machine fingerprint, winning configuration, measured metrics (winner vs. baseline), generation history (`training_generation`), and restoration/safety policy.
   - Also generates `X99_OPT_PROFILE_report.txt` with the complete table of all measurements.
   - **Adaptive evolution**: in subsequent training runs on the same machine, the new configuration replaces the previous champion only if it exceeds the minimum noise margin (≥ 2%).

4. **Application and reuse**
   - On subsequent runs, the profile is loaded and validated (CRC32 + exact CPU/BIOS/SMT/NUMA/L3 fingerprint) without retraining.
   - If the CPU is replaced, cores are enabled/disabled, or SMT is changed in the BIOS, the loader rejects the old profile and requests recalibration.

---

## Required Technical Distinction

The `X99_OPT_PROFILE.bin` file does **not** optimize Windows by itself—it must be read by an application that applies the permitted settings:

- **System (Windows)**: reversible priorities, per-process scheduling policies, *ideal-processor* hints (F1/F2 in `X99FPSOPT.exe`), and an optional background memory-priority lease.
- **Own engine (ShaderCPU)**: full control over worker count, *work-stealing* queues, tile size, and 64 B alignment.
- **External games**: game executables are not modified, and internal game queues are not controlled directly—only reversible hints allowed by the Windows scheduler are used.

## Safety Limits (Invariants Verified in Code)

- Does **not** write to MSRs.
- Does **not** modify or patch game or system executables.
- Does **not** force frequencies or voltages, or disable cores.
- Does **not** install kernel drivers or services, or use telemetry.
- All GUI scheduling hints are restored automatically with **F2**, when the active window changes, or when the program closes.

---

## CLI Usage (`ShaderCPU`)

```bash
# Hardware diagnostics
ShaderCPU --diagnose

# Full training (generates X99_OPT_PROFILE.bin and X99_OPT_PROFILE_report.txt)
ShaderCPU --train --profile X99_OPT_PROFILE.bin --report X99_OPT_PROFILE_report.txt

# Quick training (initial test)
ShaderCPU --train --quick --profile X99_OPT_PROFILE.bin

# Inspect the saved profile and validate the machine fingerprint
ShaderCPU --inspect --profile X99_OPT_PROFILE.bin

# Load and apply the configuration to the ShaderCPU engine (checks for a live improvement)
ShaderCPU --apply --profile X99_OPT_PROFILE.bin

# Confirm the restoration policy
ShaderCPU --restore --profile X99_OPT_PROFILE.bin

# Internal self-test
ShaderCPU --selftest
```

## Build

### Windows 11 (Visual Studio 2022 / MSVC x64 — unified GUI)
1. Open `next/project/X99FPSOPT.sln` in Visual Studio 2022.
2. Select `Release | x64`.
3. Build the solution (`Build Solution`).
4. Output: `next/artifacts/Release/x64/X99FPSOPT.exe` (includes the **CALIBRAR PAIRLAT** and **TREINAR SHADERCPU | GERAR PERFIL** buttons).

### Standalone Windows CLI (MSVC Developer Command Prompt)
```bat
cl /std:c++17 /O2 /EHsc /I next\core next\tools\ShaderCPU.cpp /Fe:ShaderCPU.exe
```

### Linux / POSIX (for testing and validation)
```bash
g++ -std=c++17 -O2 -Wall -Wextra -pthread -I next/core next/tools/ShaderCPU.cpp -o ShaderCPU
```
