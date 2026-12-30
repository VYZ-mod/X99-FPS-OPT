# X99 FPS OPT — Unified GUI

The GUI is a single x64 Windows executable. It identifies E5 v4 class Broadwell-EP SKUs with 10–22 active physical cores, displays the CPU and live topology, measures Pairlat on demand, then uses the measured matrix to plan reversible foreground-game thread hints.

## Controls
- **CALIBRAR PAIRLAT | MEDIR LATÊNCIA**: runs the integrated quick Pairlat measurement and writes `X99FPSOPT_Pairlat.csv` beside the EXE.
- **F1**: applies the conservative measured placement to the foreground game, only if the gate passes.
- **F2**: restores the previous ideal-processor hints.
- **Focus change / close**: automatically restores the lease.

The hotkeys are global while the GUI is running. Because Windows global hotkeys consume the key event, F1/F2 may not also reach the game.

## Supported SKU policy
The identity filter accepts any E5 v4 class SKU, including LCC, MCC and HCC. The runtime requirement is 10–22 active physical cores; 8-core and lower active configurations are rejected. The number of active cores is not inferred from the SKU factory count. CPUID identifies the real CPU name/model; Windows topology enumeration reads the active physical cores and logical threads at runtime, including BIOS-disabled cores and SMT ON/OFF/mixed. The GUI displays the brand string, family/model, active cores/threads, SMT state, L3 cache, base frequency from CPUID and current/max MHz when Windows exposes them. Pairlat CSV v4 stores each active core and its active LPs; `lp1=-1` represents SMT OFF for that core. The same live topology rules apply regardless of die class; 10–15-core LCC/MCC models are included.

## Important
Pairlat v4 is an empirical proxy for communication cost, not a direct physical Ring-ID reader. F1 changes only Windows ideal-processor hints; it cannot rewire or directly reduce the physical Ring Bus latency. No FPS gain is claimed until tested on the target game and hardware.
