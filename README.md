X99 FPS OPT (Versão A2.1-HF2-TF1) — Otimização Experimental de Topologia, Posicionamento de Threads e Memória em Segundo Plano para Processadores X99 V4
> ⚠️ AVISO IMPORTANTE E ISENÇÃO DE RESPONSABILIDADE — LEIA ANTES DE USAR
>  * Projeto experimental feito com IA: este mod foi projetado e desenvolvido com auxílio de inteligência artificial e encontra-se em estágio experimental.
>  * Não testado em hardware real: até o momento, apenas testes portáveis em C/C++ e contratos estáticos em Python foram executados em ambiente Linux de desenvolvimento. Não houve compilação nativa no Windows, execução em jogos reais nem validação em processador X99 V4 físico. Não existe nenhuma medição, comprovação ou garantia de ganho de FPS, frametime ou redução de latência real.
>  * Sem responsabilidade por problemas: o autor e quaisquer colaboradores não se responsabilizam por nenhum tipo de problema decorrente do uso deste código-fonte ou dos executáveis gerados, incluindo instabilidades, quedas de desempenho, stuttering, telas azuis (BSOD), falhas em jogos, bloqueios por sistemas anti-cheat, perda de dados ou danos ao sistema.
>  * Faça totalmente por sua conta e risco.
> 
Visão Geral do Projeto
O X99 FPS OPT (A2.1-HF2-TF1) é um conjunto modular de utilitários user-mode para Windows 11 (x64) — acompanhado de ferramentas de diagnóstico e um driver KMDF de topologia estritamente somente leitura — desenvolvido especificamente para a plataforma X99 V4 (arquitetura Broadwell-EP HCC, 16 núcleos físicos / 32 threads lógicas, 40 MB de cache L3/LLC compartilhado em anel, operando em 1 nó NUMA único ou em 2 nós 8+8 no modo Cluster-on-Die / COD).
Em processadores com barramento em anel (ring bus) e múltiplos núcleos, a comunicação frequente entre threads de um jogo que estão distantes no anel (ou em nós NUMA diferentes) aumenta a latência de coerência de cache, enquanto processos ocultos em segundo plano competem por largura de banda de memória e ciclos de CPU.
O X99 FPS OPT busca mitigar esses gargalos sem recorrer a modificações invasivas ou permanentes: todas as ações são baseadas em leases temporárias e reversíveis no espaço de usuário (user-mode).
O que o mod NÃO faz (Restrições de Segurança)
Para evitar hangs de hardware, instabilidades elétricas ou conflitos com o sistema operacional, a versão atual não realiza:
 * Escrita em registradores MSR (WRMSR), CAT (Cache Allocation Technology) ou contadores PMU/Uncore;
 * Alteração de clocks base/turbo, frequência de Uncore, C-states, voltagens ou planos de energia do Windows;
 * Afinidade rígida (hard affinity / SetThreadAffinityMask) que possa prender threads e causar engasgos (starvation);
 * Elevação agressiva de prioridade de CPU em processos de jogos;
 * Criação de serviços residentes, tarefas agendadas ou chaves de inicialização automática no Registro do Windows.
Como Funciona a Última Versão (A2.1-HF2-TF1)
A arquitetura da versão atual mantém cada política em um executável independente para reduzir a superfície de falha e garantir reversão limpa (rollback isolado).
1. Mapeamento de Latência Real (pairlat.exe)
 * Código-fonte: next/tools/pairlat.cpp
 * O que faz: mede a latência real de comunicação par-a-par entre os processadores lógicos (LPs) da sua máquina e gera o arquivo Pairlat.csv (formato v2).
 * Como funciona: executa medições controladas entre pares de threads e calcula estatísticas robustas (mediana e desvio absoluto mediano / MAD), validadas por next/core/rb_pairlat_validate.hpp. Esse mapa físico real orienta o organizador de primeiro plano sobre quais núcleos têm menor custo de comunicação entre si.
2. Organizador de Threads em Primeiro Plano (A2_0_ForegroundAutoLease.exe — com correção TF1)
 * Código-fonte: next/tools/A2_0_ForegroundAutoLease.cpp + módulos next/core/rb_hot_thread_select.hpp, rb_cluster_plan.hpp e rb_placement_gate.hpp.
 * O que faz: identifica automaticamente o jogo ou aplicativo ativo em primeiro plano e orienta o agendador do Windows a posicionar suas threads mais ativas nos núcleos físicos de menor latência segundo o Pairlat.csv.
 * Como funciona passo a passo:
   * Detecção de primeiro plano: monitora eventos de janela (EVENT_SYSTEM_FOREGROUND) e aplica uma heurística que considera elegíveis janelas em tela cheia ou borderless ocupando ≥ 65% da área do monitor.
   * Amostragem de CPU: mede o tempo de CPU das threads do processo (GetThreadTimes) e calcula a atividade relativa de cada thread.
   * Seleção dinâmica sem teto artificial (correção TF1): seleciona todas as threads quentes cujo uso de CPU seja ≥ 12,5% da thread mais ativa, sem abortar nem descartar silenciosamente quando um jogo cria mais de 16 ou 32 threads.
   * Planejamento consistente por cluster: usa o Pairlat.csv e separa os núcleos por cluster de forma consistente em topologias 8+8 (Cluster-on-Die), enviando os mesmos rótulos de cluster ao gate de validação para não misturar métricas intercluster indevidamente.
   * Gate conservador e aplicação suave: o placement gate verifica se a troca traz margem real acima do ruído (MAD). Se aprovado, aplica sugestões reversíveis de processador ideal (SetThreadIdealProcessorEx) para no máximo 16 threads mais ativas em núcleos físicos distintos. Threads excedentes permanecem sob gestão normal do agendador do Windows.
3. Prioridade de Memória em Segundo Plano (A2_1_BackgroundMemoryLease.exe — revisão HF2)
 * Código-fonte: next/tools/A2_1_BackgroundMemoryLease.cpp
 * O que faz: reduz a prioridade de páginas de memória (MEMORY_PRIORITY_LOW) apenas de threads pertencentes a processos ocultos em segundo plano que você liberar explicitamente.
 * Como funciona:
   * Só atua sobre processos especificados na linha de comando via --allow (por nome exato do executável ou, preferencialmente, pelo caminho completo normalizado).
   * Realiza reconciliação a cada 1 segundo para detectar novas threads criadas pelo processo alvo enquanto o foco permanece estável.
   * Proteção de identidade (HF2): valida CreationTime do processo, dono do TID e caminho completo antes de alterar a prioridade, reduzindo o risco de atingir outro processo em casos de reuso de PID/TID.
   * Restaura automaticamente a prioridade original de cada thread se o processo for encerrado, se passar para o primeiro plano ou quando o utilitário for fechado.
4. Contenção de Energia/CPU em Segundo Plano (A1_9_EcoQoSLease.exe)
 * Código-fonte: next/tools/A1_9_EcoQoSLease.cpp
 * O que faz: aplica EcoQoS (power throttling / modo eficiência) somente em processos ocultos em segundo plano, de forma complementar à prioridade de memória.
 * Proteções integradas: ignora e protege automaticamente o processo em primeiro plano, janelas visíveis, navegadores conhecidos, processos essenciais do Windows, launchers principais e processos com sessões de áudio ativas. Salva o estado original e restaura ao encerrar.
5. Utilitários de Diagnóstico e Driver Somente Leitura (Opcionais)
 * A1_9_LargePagesCheck.exe (next/tools/A1_9_LargePagesCheck.cpp): verifica GetLargePageMinimum e SeLockMemoryPrivilege em modo somente leitura, sem alocar memória nem alterar privilégios.
 * A1_9_FirmwareTopologyCheck.ps1 (next/tools/A1_9_FirmwareTopologyCheck.ps1): consulta a topologia exposta ao Windows e exibe um checklist de COD / Snoop / IODC.
 * Driver KMDF (next/driver/ringbus_a1.c) + ringbusctl.exe (next/tools/ringbusctl.cpp): driver não-PnP estritamente somente leitura (expõe apenas IOCTL STATUS). Trava fechado se a topologia não for exatamente 16C/32LP (1 nó ou 2 nós 8+8) e não possui nenhuma rotina de escrita em MSR. (Os arquivos em next/lab/ pertencem apenas a experimentos de laboratório e não fazem parte do build ativo.)
Como Compilar a Partir do Código-Fonte
O repositório contém apenas o código-fonte e os arquivos de projeto; os executáveis .exe não vêm pré-compilados.
Pré-requisitos
 * Windows 11 (x64)
 * Visual Studio 2022 com a carga de trabalho Desktop development with C++ (compilador MSVC x64)
 * Windows 11 SDK (10.0+)
 * Windows Driver Kit (WDK) compatível com o SDK (apenas se desejar compilar o driver KMDF somente leitura)
Opção 1: Via Visual Studio 2022 (Recomendado)
 * Abra o arquivo de solução next/project/RingBusOptA1.sln no Visual Studio 2022.
 * No topo, selecione a configuração Release e a plataforma x64.
 * Compile os projetos da versão atual:
   * A2_0_ForegroundAutoLease
   * A2_1_BackgroundMemoryLease
   * A1_9_EcoQoSLease
   * A1_9_LargePagesCheck (opcional)
   * RingBusCtl (opcional)
 * Compile também next/tools/pairlat.cpp para gerar o pairlat.exe.
Opção 2: Via Linha de Comando (Developer Command Prompt for VS 2022 — x64)
Navegue até a pasta next/ e execute:
cl /EHsc /W4 /O2 /std:c++17 /D_WIN32_WINNT=0x0A00 /Icore tools\pairlat.cpp
cl /EHsc /W4 /O2 /std:c++17 /D_WIN32_WINNT=0x0A00 /Icore tools\A2_0_ForegroundAutoLease.cpp
cl /EHsc /W4 /O2 /std:c++17 /D_WIN32_WINNT=0x0A00 tools\A2_1_BackgroundMemoryLease.cpp
cl /EHsc /W4 /O2 /std:c++17 /D_WIN32_WINNT=0x0A00 tools\A1_9_EcoQoSLease.cpp

(Caso alguma ferramenta exija bibliotecas adicionais do Windows durante a linkagem, consulte as dependências configuradas nos arquivos .vcxproj dentro de next/project/.)
Como Usar os Executáveis (.exe)
> Regra fundamental: todas as ferramentas de otimização rodam em modo simulação (dry-run) por padrão. Nenhuma configuração do Windows é modificada enquanto você não informar a flag --apply.
> 
Passo 1 — Gerar e validar o mapa de latência (Pairlat.csv)
Com o computador ocioso, execute o pairlat.exe duas vezes e confirme que o arquivo Pairlat.csv foi gerado de forma consistente:
pairlat.exe --out Pairlat.csv

Passo 2 — Executar em modo dry-run (somente simulação)
Antes de aplicar qualquer alteração, rode os executáveis sem --apply para inspecionar no terminal o que será selecionado e sugerido:
A2_0_ForegroundAutoLease.exe --pairlat Pairlat.csv
A2_1_BackgroundMemoryLease.exe --allow "C:\Caminho\Exato\updater.exe"
A1_9_EcoQoSLease.exe

Passo 3 — Aplicar as otimizações (--apply) e reverter
Após validar que o dry-run e o Pairlat.csv estão corretos, execute com --apply antes de abrir o jogo:
A2_0_ForegroundAutoLease.exe --pairlat Pairlat.csv --apply
A2_1_BackgroundMemoryLease.exe --allow "C:\Caminho\Exato\updater.exe" --apply
A1_9_EcoQoSLease.exe --apply

 * Como reverter imediatamente: pressione Ctrl+C no terminal ou feche a janela de cada utilitário normalmente. Todos os estados originais capturados antes da aplicação são restaurados automaticamente.
 * As ferramentas não permanecem instaladas no sistema após fechadas.
Testes Portáveis de Código (Para Desenvolvedores)
Os módulos de lógica pura em next/core/ possuem testes unitários portáveis que podem ser executados em Linux ou MSYS2 com GCC/Clang para validar topologia, seleção de threads, validação de CSV, planejador de clusters e gate:
cc -std=c11 -Wall -Wextra -Wpedantic -Werror next/core/rb_topology_model.c next/tests/test_topology_model.c -o test_topology
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Inext/core next/tests/test_cluster_plan.cpp -o test_cluster
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Inext/core next/tests/test_pairlat_validate.cpp -o test_pairlat_validate
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Inext/core next/tests/test_placement_gate.cpp -o test_gate
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Inext/core next/tests/test_hot_thread_select.cpp -o test_hot_select

> Nota: passar nos testes portáveis valida apenas a lógica matemática/algorítmica do código-fonte; não comprova funcionamento no agendador real do Windows nem ganho de desempenho em jogos.
> 
Cuidados e Limitações Importantes
 * Nunca libere processos críticos no --allow: jamais inclua o executável do jogo, sistemas anti-cheat, softwares/drivers de áudio, captura/streaming, launchers em uso ou processos essenciais do Windows no A2_1_BackgroundMemoryLease.exe.
 * Use caminho completo no --allow: prefira "C:\Caminho\Exato\programa.exe" em vez de apenas programa.exe para evitar atingir outro executável com o mesmo nome.
 * Não misture políticas de segundo plano com o jogo: EcoQoS e MEMORY_PRIORITY_LOW foram feitos exclusivamente para processos de fundo, nunca para o jogo em primeiro plano.
 * Exigência estrita de topologia (16C/32T): o projeto foi desenhado especificamente para 16 núcleos / 32 threads (1 nó ou 2 nós 8+8). Em outras topologias, o gate de segurança bloqueia a aplicação.
 * Dicas não são garantia de execução: SetThreadIdealProcessorEx é apenas uma sugestão ao agendador do Windows, não força afinidade rígida e pode não gerar impacto perceptível dependendo da engine do jogo.
 * Detecção heurística de janela: a identificação do jogo em primeiro plano usa heurística de janela fullscreen/borderless (≥ 65% do monitor); outros aplicativos em tela cheia podem ser detectados se ocuparem essa área.
 * Não compile next/lab/ no driver ou em uso real: os códigos da pasta lab/ são experimentos isolados e não devem ser usados em produção.
 * Driver KMDF apenas para ambiente de teste isolado: caso compile o driver somente leitura ringbus_a1.c, não o instale na máquina principal sem antes rodar Code Analysis, Static Driver Verifier e testes em máquina virtual com Driver Verifier.
 * Faça backup antes de testar: crie um ponto de restauração no Windows antes de executar qualquer ferramenta experimental.
Resumo Legal / Isenção Final
Este projeto é experimental, foi criado com inteligência artificial, não foi testado em hardware físico e é distribuído sem garantias de qualquer tipo. O autor não se responsabiliza por quaisquer falhas, danos ou problemas causados pelo seu uso. Utilize por sua inteira conta e risco.
