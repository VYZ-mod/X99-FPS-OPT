# `SHCP v4` Binary Format (`shadercpu_v75_profiles.hpp`)

## Header
- `magic[4]`: `"SHCP"`
- `version`: `4` (`uint32_t`)
- `payload_size`: exact payload size after the header (`uint32_t`)
- `crc32`: **CRC32 IEEE 802.3** for detecting accidental corruption. **It is not cryptographic authentication.**

## Main Sections
- `training_generation`, `training_budget_sec`, `created_unix_utc`, `passes_conservative_gate`
- `hardware` (`HardwareFingerprint`) + `isa` (`IsaCapabilities`: `CPUID` + `OSXSAVE`/`XGETBV`, `avx512f`)
- `lab_meta` (`detected_llc_mb`, `dram_buffer_mb`, `dram_exceeds_llc`, `shared_llc_contention_test`)
- `lab` (`CacheAndMemoryLabReport`) + `exec_units` (`ExecutionUnitReport`)
- `windows_env` (`WindowsEnvironmentInfo`) + `win_experiments[12]`
- `kernels[11]` (`KernelProfileV4`: class, target ISA, winning strategy + non-duplicate alternative, `train_stats`, `holdout_stats`, `delta_vs_baseline_pct`, `avg_overhead_us`, `validated_independent`, `verdict`)
- `per_game[16]` (`PerGameProfileV4`, `promoted` flag is enabled only with evidence)
- `restore_policy` (`RestorePolicyV4`: `allow_bg_opt_in_throttle = 0` by default + `bg_allowlist[8]`, `migrated_from_v3`)

## Safe Migration from `SHCP v3 → SHCP v4`
The `loadBinaryProfileV4OrMigrate()` function **never** directly casts `v3` bytes to `v4`. When it reads an `SHCP v3` file:
1. Validates the complete `SHCP v3` through `loadBinaryProfileV3()`.
2. Explicitly copies each field into `BinaryProfileV4`.
3. Sets `migrated_from_v3 = 1`, `passes_conservative_gate = 0`, `allow_bg_opt_in_throttle = 0`, and all 11 kernels to `Hold` / `validated_independent = 0` until new V7.5 training.
4. Honestly recalculates `lab_meta.dram_exceeds_llc` based on the v7.4 32 MB buffer versus `2 × L3`.
