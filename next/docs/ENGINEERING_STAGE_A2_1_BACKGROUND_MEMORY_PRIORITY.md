# A2.1 — Background Memory Priority Lease (Unified)

## Purpose
A reversible user-mode lease that can lower memory priority for explicitly allowlisted background processes. It does not reserve RAM, act as a RAM cleaner, change CPU affinity, or promise higher FPS in games.

## Safety behavior
- Dry-run (simulation) is the default; applying requires `--apply` and explicit `--allow` entries.
- Only explicitly allowed process names or paths are considered.
- Foreground processes are excluded.
- Thread/process identity is rechecked before applying changes.
- Original memory-priority state is retained and restored when the lease ends or the target ceases to qualify.
- No kernel driver, MSR access, network access, or telemetry is used.

## Limitations
Windows memory-priority hints influence trimming/working-set behavior; they do not create additional physical memory and do not directly control CPU Ring Bus latency. Validate with real application frame-time measurements before deciding whether to keep the feature enabled.
