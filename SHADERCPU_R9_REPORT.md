# ShaderCPU R9 — Priority Extensions Report (5 Official Modules)

Immutable base preserved: `ShaderCPU_X99FPSOPT_OFFICIAL_R8.zip` (86 files, 0 removals).
Architecture preserved: exactly the **5 official modules** (no 6th module created).

## Honest Status Matrix (R9)

| Priority | Module | Implementation | Status | Evidence / Limitation |
|---|---|---|---|---|
| 1. Large Pages 2 MB | 1 and 3 | `shadercpu_r9_runtime.hpp` (`queryLargePageSupport`, `LargePageArena`) | **IMPLEMENTED AND TESTED** (Linux 4 KB fallback) / **IMPLEMENTED BUT NOT TESTED** (Windows `MEM_LARGE_PAGES`) | `testLargePagesArena`: `page=4KB`, `tlb_4k=512`, W^X execution (`RW->RX`) validated with a real native kernel. `SeLockMemoryPrivilege`/`MEM_LARGE_PAGES` cannot be used in the Linux VM. **Actual limitation:** an external app cannot convert memory already allocated by a closed-source process into 2 MB pages. |
| 2. Working Set Stability | 4 | `shadercpu_r9_runtime.hpp` (`evaluateWorkingSetPolicy`, `WorkingSetStabilityController`) | **IMPLEMENTED AND TESTED** (logic + `/proc/meminfo`) / **IMPLEMENTED BUT NOT TESTED** (Win32 `PrefetchVirtualMemory` + `SetProcessWorkingSetSizeEx`) | `testWorkingSetStabilityController`: validated `PrefetchAndRaiseFloor`, `HoldFloor`, and `AutoBackoffRestore` under low RAM, plus reversible `RestoreOnF2` (`live_total_MB=7947`, `live_avail_MB=6762`). Fully external and anti-cheat safe. |
| 3. Centralized DLL/API + Anti-Cheat Layer | 5 | `shadercpu_r9_runtime.hpp` (`detectAntiCheatSignature`, `CentralizedApiLayer`) | **IMPLEMENTED AND TESTED** (guard + manifest + `SHCC v2` dispatch) / **NOT IMPLEMENTED** (remote injection via `CreateRemoteThread`/`LoadLibraryW`) | `testAntiCheatGuardAndCentralizedApi`: blocked EAC, BattlEye, Vanguard, Ricochet, FACEIT, and EAAC (`EXTERNAL_SAFE_ONLY`, `ac_blocks=1`); rejected a corrupted CRC and invalid `backend_key_hash` (`invalids=2`); ran a native `SHCC v2` kernel with `hits=1`, `misses=1`, and `0` files written to the game folder; clean rollback on F2. Win32 remote injection into closed processes is neither implemented nor tested here. |
| 4. PGO / LTO | 2 | `next/project/build_pgo_lto_gcc.sh`, `next/project/build_pgo_lto_msvc.bat` | **IMPLEMENTED AND TESTED** (actual GCC 2-pass PGO+LTO) / **DOCUMENTED/TEMPLATE** (MSVC `/LTCG:PGI` + `/LTCG:PGO`) | Actual run in the Linux VM (`-O3 -flto=auto`): baseline `11.638 ms` -> PGO+LTO `11.527 ms` (`sink=208.1714`, zero `-Wmissing-profile` or `coverage-mismatch` warnings). **Actual limitation:** requires source code/linking; does not apply to a closed-source commercial `.exe`. |

## Regression & Persistence

- **C++ tests (`g++ -std=c++17 -O2 -Wall -Wextra -pthread`)**: `17/17 PASS` (16 from R8 + `test_shadercpu_r9_features`).
- **Persistence across 2 processes (`SHCC v2`)**:
  - Process 1 (`--phase=write`): `MISS->COMPILED 109 bytes in 2.41us`
  - Process 2 (`--phase=read`): `WARM CACHE HIT (no recompile) 109 bytes loaded in 59.35us, verified OK`
- **Python contract**: `PASS: test_v77_wiring_contract.py (all 3 mandatory fixes verified)`.

## Preserved Permanent Restrictions

- Does not disable cores or SMT, limit threads, impose restrictive affinity, change BIOS/MSRs/drivers, or use telemetry or networking.
- CRC32 and FNV1a-64 detect accidental corruption; they do **not** replace cryptographic origin signatures.
- Synthetic results do **not** prove FPS or `1% low` improvements in closed-source games such as God of War 3 PC without a controlled A/B test on Windows with Broadwell-EP.
