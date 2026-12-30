# Formato Binário `SHCP v4` (`shadercpu_v75_profiles.hpp`)

## Cabeçalho
- `magic[4]`: `"SHCP"`
- `version`: `4` (`uint32_t`)
- `payload_size`: tamanho exato do payload após o cabeçalho (`uint32_t`)
- `crc32`: **CRC32 IEEE 802.3** para detecção de corrupção acidental. **Não é autenticação criptográfica.**

## Seções Principais
- `training_generation`, `training_budget_sec`, `created_unix_utc`, `passes_conservative_gate`
- `hardware` (`HardwareFingerprint`) + `isa` (`IsaCapabilities`: `CPUID` + `OSXSAVE`/`XGETBV`, `avx512f`)
- `lab_meta` (`detected_llc_mb`, `dram_buffer_mb`, `dram_exceeds_llc`, `shared_llc_contention_test`)
- `lab` (`CacheAndMemoryLabReport`) + `exec_units` (`ExecutionUnitReport`)
- `windows_env` (`WindowsEnvironmentInfo`) + `win_experiments[12]`
- `kernels[11]` (`KernelProfileV4`: classe, target ISA, estratégia vencedora + alternativa não-duplicada, `train_stats`, `holdout_stats`, `delta_vs_baseline_pct`, `avg_overhead_us`, `validated_independent`, `verdict`)
- `per_game[16]` (`PerGameProfileV4`, flag `promoted` só ativa com evidência)
- `restore_policy` (`RestorePolicyV4`: `allow_bg_opt_in_throttle = 0` por padrão + `bg_allowlist[8]`, `migrated_from_v3`)

## Migração Segura `SHCP v3 → SHCP v4`
A função `loadBinaryProfileV4OrMigrate()` **nunca** faz cast direto de bytes `v3` para `v4`. Quando lê um arquivo `SHCP v3`:
1. Valida o `SHCP v3` completo via `loadBinaryProfileV3()`.
2. Copia explicitamente campo a campo para `BinaryProfileV4`.
3. Marca `migrated_from_v3 = 1`, `passes_conservative_gate = 0`, `allow_bg_opt_in_throttle = 0`, e todos os 11 kernels como `Hold` / `validated_independent = 0` até novo treino na V7.5.
4. Recalcula `lab_meta.dram_exceeds_llc` honestamente com base no buffer de 32 MB da v7.4 vs. `2 × L3`.
