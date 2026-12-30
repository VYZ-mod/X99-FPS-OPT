# ShaderCPU — Autoaprimorador Adaptativo (E5 v4 class Broadwell-EP)

O **ShaderCPU** é um módulo de calibração adaptativa construído sobre a versão unificada `X99FPSOPT_UNIFIED_E5V4_10_TO_22_DYNAMIC`. Em vez de aplicar um perfil genérico para toda CPU 2011-3, ele mede o computador real em tempo de execução, testa configurações controladas, aprende quais combinações entregam melhor throughput com menor latência de cauda (p99) e jitter (MAD), e salva o resultado em um arquivo binário próprio: **`X99_OPT_PROFILE.bin`** (formato `SHCP v1` com verificação de integridade CRC32 e fingerprint da máquina).

---

## Como funciona (4 Etapas)

1. **Reconhecimento do hardware (Diagnóstico automático)**
   - Identifica via CPUID/SO: string da CPU, família/modelo (`Family 6 / Model 0x4F` para Broadwell-EP), núcleos físicos ativos (10 a 22), threads lógicas ativas, estado SMT (`ON`, `OFF` ou `MIXED`), nós NUMA e hierarquia de cache (L1d, L2, L3, linha de cache de 64 B).
   - Não depende de lista fixa de SKUs nem presume que todo processador tenha a mesma topologia (aceita LCC, MCC e HCC, incluindo núcleos desabilitados na BIOS).

2. **Treinamento controlado (Calibração)**
   - Executa aquecimento (*warmup*) e múltiplas repetições por configuração para evitar escolhas aleatórias por picos do Windows.
   - **Sweep A — Workers & SMT**: compara quantidades de workers usando apenas núcleos físicos (`N/2`, `N-2`, `N-1`, `N`) versus threads lógicas com SMT (`N + N/2`, `2N`).
   - **Sweep B — Distribuição de tarefas & Work-Stealing**: compara `STATIC_CONTIGUOUS`, `WORK_STEALING_DEQUE` e `CLUSTER_LOCAL_STEAL` (roubo preferencial de vizinhos próximos), com lotes (`steal_batch`) de 1, 2 e 4.
   - **Sweep C — Tiles & Cache**: testa tamanhos de tiles alinhados à hierarquia Broadwell-EP (`8`, `16`, `32 KB` L1d, `64`, `128`, `256 KB` L2, `512`, `1024`, `2560 KB` slice de L3 por núcleo), com slots alinhados em 64 bytes (`alignas(64)`) para evitar *false sharing*.
   - **Métrica composta**: combina throughput (`Mops/s`), latência `p50`/`p95`/`p99` e estabilidade (`MAD`).

3. **Geração do perfil (`X99_OPT_PROFILE.bin`)**
   - Salva o perfil binário validado por **CRC32** contendo: fingerprint da máquina, configuração vencedora, métricas medidas (vencedor vs baseline), histórico de geração (`training_generation`) e política de restauração/segurança.
   - Gera também `X99_OPT_PROFILE_report.txt` com a tabela completa de todas as medições.
   - **Evolução adaptativa**: em novos treinamentos na mesma máquina, a nova configuração só substitui o campeão anterior se superar a margem mínima de ruído (≥ 2%).

4. **Aplicação e Reuso**
   - Nas próximas execuções, o perfil é carregado e validado (CRC32 + fingerprint exato da CPU/BIOS/SMT/NUMA/L3) sem precisar retreinar.
   - Se trocar de CPU, ativar/desativar núcleos ou alterar SMT na BIOS, o carregador recusa o perfil antigo e solicita recalibração.

---

## Distinção técnica obrigatória

O arquivo `X99_OPT_PROFILE.bin` **não** otimiza o Windows sozinho — ele precisa ser lido por um aplicativo que aplique as configurações permitidas:

- **Sistema (Windows)**: prioridades reversíveis, políticas de agendamento por processo, sugestões *ideal-processor* (F1/F2 no `X99FPSOPT.exe`) e lease opcional de prioridade de memória em segundo plano.
- **Motor próprio (ShaderCPU)**: controle total sobre número de workers, filas *work-stealing*, tamanho de tiles e alinhamento em 64 B.
- **Jogos externos**: não há modificação de executáveis nem controle direto das filas internas do jogo — apenas dicas reversíveis permitidas pelo escalonador do Windows.

## Limites de segurança (invariantes verificados no código)

- **Não** escreve em MSRs.
- **Não** modifica/patcheia executáveis de jogos ou do sistema.
- **Não** força frequências, tensões nem desativa núcleos.
- **Não** instala drivers de kernel, serviços ou telemetria.
- Todas as dicas de escalonamento na GUI são restauradas automaticamente com **F2**, ao trocar de janela ou ao fechar o programa.

---

## Uso pela CLI (`ShaderCPU`)

```bash
# Diagnóstico do hardware
ShaderCPU --diagnose

# Treinamento completo (gera X99_OPT_PROFILE.bin e X99_OPT_PROFILE_report.txt)
ShaderCPU --train --profile X99_OPT_PROFILE.bin --report X99_OPT_PROFILE_report.txt

# Treinamento rápido (teste inicial)
ShaderCPU --train --quick --profile X99_OPT_PROFILE.bin

# Inspecionar perfil salvo e validar fingerprint da máquina
ShaderCPU --inspect --profile X99_OPT_PROFILE.bin

# Carregar e aplicar configuração ao motor ShaderCPU (verifica ganho ao vivo)
ShaderCPU --apply --profile X99_OPT_PROFILE.bin

# Confirmar política de restauração
ShaderCPU --restore --profile X99_OPT_PROFILE.bin

# Autoteste interno
ShaderCPU --selftest
```

## Compilação

### Windows 11 (Visual Studio 2022 / MSVC x64 — GUI unificada)
1. Abra `next/project/X99FPSOPT.sln` no Visual Studio 2022.
2. Selecione `Release | x64`.
3. Compile a solução (`Build Solution`).
4. Saída: `next/artifacts/Release/x64/X99FPSOPT.exe` (inclui os botões **CALIBRAR PAIRLAT** e **TREINAR SHADERCPU | GERAR PERFIL**).

### Windows CLI standalone (MSVC Developer Command Prompt)
```bat
cl /std:c++17 /O2 /EHsc /I next\core next\tools\ShaderCPU.cpp /Fe:ShaderCPU.exe
```

### Linux / POSIX (para testes e validação)
```bash
g++ -std=c++17 -O2 -Wall -Wextra -pthread -I next/core next/tools/ShaderCPU.cpp -o ShaderCPU
```
