# ShaderCPU R9 — Priority Extensions Report (5 Official Modules)

Base imutável preservada: `ShaderCPU_X99FPSOPT_OFFICIAL_R8.zip` (86 arquivos, 0 remoções).
Arquitetura preservada: exatamente os **5 módulos oficiais** (nenhum 6º módulo criado).

## Matriz Honesta de Status (R9)

| Prioridade | Módulo | Implementação | Status | Evidência / Limitação |
|---|---|---|---|---|
| 1. Large Pages 2 MB | 1 e 3 | `shadercpu_r9_runtime.hpp` (`queryLargePageSupport`, `LargePageArena`) | **IMPLEMENTED AND TESTED** (Linux fallback 4 KB) / **IMPLEMENTED BUT NOT TESTED** (Windows `MEM_LARGE_PAGES`) | `testLargePagesArena`: `page=4KB`, `tlb_4k=512`, execução W^X (`RW->RX`) validada com kernel nativo real. `SeLockMemoryPrivilege`/`MEM_LARGE_PAGES` não executável na VM Linux. **Limite real:** app externo não converte memória já alocada por processo fechado em páginas de 2 MB. |
| 2. Working Set Stability | 4 | `shadercpu_r9_runtime.hpp` (`evaluateWorkingSetPolicy`, `WorkingSetStabilityController`) | **IMPLEMENTED AND TESTED** (lógica + `/proc/meminfo`) / **IMPLEMENTED BUT NOT TESTED** (Win32 `PrefetchVirtualMemory` + `SetProcessWorkingSetSizeEx`) | `testWorkingSetStabilityController`: validou `PrefetchAndRaiseFloor`, `HoldFloor`, `AutoBackoffRestore` sob pouca RAM, e `RestoreOnF2` reversível (`live_total_MB=7947`, `live_avail_MB=6762`). 100% externo e seguro com anti-cheat. |
| 3. Camada Centralizada DLL/API + Anti-Cheat | 5 | `shadercpu_r9_runtime.hpp` (`detectAntiCheatSignature`, `CentralizedApiLayer`) | **IMPLEMENTED AND TESTED** (guard + manifesto + dispatch `SHCC v2`) / **NOT IMPLEMENTED** (injeção remota `CreateRemoteThread`/`LoadLibraryW`) | `testAntiCheatGuardAndCentralizedApi`: bloqueou EAC, BattlEye, Vanguard, Ricochet, FACEIT e EAAC (`EXTERNAL_SAFE_ONLY`, `ac_blocks=1`); rejeitou CRC corrompido e `backend_key_hash` inválido (`invalids=2`); executou kernel `SHCC v2` nativo com `hits=1`, `misses=1`, `0` arquivos gravados na pasta do jogo; rollback limpo no F2. Injeção remota Win32 em processos fechados não é implementada nem testada aqui. |
| 4. PGO / LTO | 2 | `next/project/build_pgo_lto_gcc.sh`, `next/project/build_pgo_lto_msvc.bat` | **IMPLEMENTED AND TESTED** (GCC 2-pass PGO+LTO real) / **DOCUMENTED/TEMPLATE** (MSVC `/LTCG:PGI` + `/LTCG:PGO`) | Execução real na VM Linux (`-O3 -flto=auto`): baseline `11.638 ms` -> PGO+LTO `11.527 ms` (`sink=208.1714`, zero avisos `-Wmissing-profile` ou `coverage-mismatch`). **Limite real:** exige código-fonte/linkagem; não se aplica a `.exe` comercial fechado. |

## Regressão & Persistência

- **Testes C++ (`g++ -std=c++17 -O2 -Wall -Wextra -pthread`)**: `17/17 PASS` (16 da R8 + `test_shadercpu_r9_features`).
- **Persistência em 2 processos (`SHCC v2`)**:
  - Processo 1 (`--phase=write`): `MISS->COMPILED 109 bytes in 2.41us`
  - Processo 2 (`--phase=read`): `WARM CACHE HIT (no recompile) 109 bytes loaded in 59.35us, verified OK`
- **Contrato Python**: `PASS: test_v77_wiring_contract.py (all 3 mandatory fixes verified)`.

## Restrições Permanentes Preservadas

- Não desativa núcleos, não desativa SMT, não limita threads, não impõe afinidade restritiva, não altera BIOS/MSRs/drivers, zero telemetria, zero rede.
- CRC32 e FNV1a-64 detectam corrupção acidental; **não** substituem assinatura criptográfica de origem.
- Resultados sintéticos **não** comprovam ganho de FPS ou `1% low` em jogos fechados como God of War 3 PC sem A/B controlado no Windows com Broadwell-EP.
