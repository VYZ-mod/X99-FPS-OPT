# Relatório de Integridade e Preservação Funcional

## 1. Preservação de controles e funcionalidades (`X99FPSOPT.cpp`)
Todos os controles e rotinas da versão oficial foram mantidos e continuam conectados às mesmas funções:
- `g_budgetCombo` (`10 min` / `15 min` / `30 min`)
- `g_train` → `startShaderCpuTraining()`
- `g_saveBin` → `saveCurrentBin()`
- `g_toggle` → `activate()` / `restore()` (`F1` / `F2`)
- `g_progBar` + `g_progMeta` (animação double-buffered com `kAnimTimer`)
- `g_beepCheck` (Beep F1/F2 + Overlay OSD)
- `g_timer1msCheck` (Timer 1ms reversível)
- `g_autoCheck` (AUTO detectar jogo)
- `g_allCoresCheck` (Usar todos os núcleos físicos)
- `g_cpuzCheck` (Alvo CPU-Z sem maximizar)
- Integração contínua `ForegroundApplyWithProfile()`, `ForegroundRestoreOnce()` e `ForegroundTickContinuousLearning()` preservada integralmente.

## 2. Resultados da suíte de testes executada

| Teste | Comando / Escopo | Resultado |
| --- | --- | --- |
| `test_official_arch_i18n.cpp` | Alinhamento 64 B, `wrapIndex`, `ScopedFlushDenormals`, mapeamento `LANGID` (4 idiomas + fallback), completude de strings e ausência de vazamento de marca | **PASS** |
| `test_shadercpu_v77.cpp` | Die/SMT, classificação adaptativa, aprendizado multi-objetivo, store por jogo, polling adaptativo, F1 + SHCP v5 | **PASS** |
| `test_shadercpu_v76.cpp` | `DispatchPlanV5` (428 B), bytecode declarativo, classificador, primitivas CPU | **PASS** |
| `test_shadercpu_v75.cpp` | ISA dispatch, pool persistente, estatísticas/gate, SHCP v4 + migração, F1 reconnect, observer | **PASS** |
| `test_win_runtime.cpp` | Contratos de runtime Windows | **PASS** |
| `test_f1_policy.cpp` | Políticas F1 e isolamento L1/L2/L3/RAM | **PASS** |
| `test_v77_wiring_contract.py` | Auditoria estática dos 3 pontos obrigatórios em `A2_0_ForegroundAutoLease.cpp` e `X99FPSOPT.cpp` | **PASS** |
| `ShaderCPU_official --selftest` | Fluxo completo CLI, geração `SHCP v4` + `SHCP v5` (`CRC32: 0x6E07E40D`) | **PASS** |

## 3. Regras de segurança mantidas
- Zero escrita em MSR, zero alteração de BIOS/clock/voltagem, zero driver kernel, zero `REALTIME_PRIORITY_CLASS`, zero telemetria, zero internet, zero Pairlat, 100% reversível em F2/Alt+Tab/fechamento.

## 4. Suíte completa C++ (R3 — 14/14 PASS)
- `test_cluster_plan`, `test_f1_policy`, `test_hot_thread_select`, `test_official_arch_i18n`, `test_placement_gate`, `test_shadercpu_engine`, `test_shadercpu_microarch`, `test_shadercpu_profile`, `test_shadercpu_v7`, `test_shadercpu_v75`, `test_shadercpu_v76`, `test_shadercpu_v77`, `test_win_runtime`, `test_x99_v4_sku`: **14 PASS, 0 FAIL**.
- `test_v77_wiring_contract.py`: **PASS**.
- `ShaderCPU_r3 --selftest`: **PASS** (`CRC32: 0x56BF8534`).
