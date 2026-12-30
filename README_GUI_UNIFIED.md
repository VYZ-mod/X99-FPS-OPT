# X99 FPS OPT — Unified GUI

The current Unified GUI identifies E5 v4 class Broadwell-EP SKUs with 10–22 active physical cores, displays the CPU and live topology, performs an integrated Pairlat calibration, then uses the measured matrix and the existing foreground planner to apply reversible game-thread hints.

- **Calibrate**: integrated quick Pairlat measurement, writes `X99FPSOPT_Pairlat.csv` beside the EXE.
- **F1**: sample hot game threads, plan with measured pair-cost matrix, pass conservative gate, apply temporary ideal-processor hints.
- **F2**: restore original ideal-processor hints.
- **Focus change / close**: restore automatically.

The identity filter accepts E5-26xx/46xx v4 class regardless of LCC, MCC or HCC die class; active topology must contain 10–22 physical cores. The running CPU identity comes from CPUID brand/model; active physical cores and logical threads are enumerated from Windows rather than inferred from the SKU. BIOS-disabled cores, SMT OFF, SMT ON, and mixed visible SMT topology are represented in Pairlat CSV v4. The GUI reports CPUID brand, family/model, active core/thread counts, SMT state, L3 cache, nominal frequency from the brand string, and current/max frequency when Windows exposes it. 10–15-core models are included when they are E5-26xx/46xx v4 class; 8-core and lower active configurations are rejected.

Pairlat is an empirical communication-cost proxy, not a physical Ring-ID reader. F1 changes Windows ideal-processor hints only; it cannot change the physical ring routing or guarantee better FPS. No network, telemetry, kernel driver, service, or MSR writes are included.

Portable logic tests passed in this environment. The Windows executable still requires a Visual Studio 2022/MSVC x64 build and real-game validation; this environment has no Windows SDK/MSVC toolchain.
