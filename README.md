X99 FPS OPT (Versão A2.1-HF2-TF1) — Otimização Experimental de Topologia, Posicionamento de Threads e Memória em Segundo Plano para Processadores X99 V4
> ⚠️ AVISO IMPORTANTE E ISENÇÃO DE RESPONSABILIDADE — LEIA ANTES DE USAR
>  * Projeto experimental feito com IA: este mod foi projetado e desenvolvido com auxílio de inteligência artificial e encontra-se em estágio experimental.
>  * Não testado em hardware real: até o momento, apenas testes portáveis em C/C++ e contratos estáticos em Python foram executados em ambiente Linux de desenvolvimento. Não houve compilação nativa no Windows, execução em jogos reais nem validação em processador X99 V4 físico. Não existe nenhuma medição, comprovação ou garantia de ganho de FPS, frametime ou redução de latência real.
>  * Sem responsabilidade por problemas: o autor e quaisquer colaboradores não se responsabilizam por nenhum tipo de problema decorrente do uso deste código-fonte ou dos executáveis gerados, incluindo instabilidades, quedas de desempenho, stuttering, telas azuis (BSOD), falhas em jogos, bloqueios por sistemas anti-cheat, perda de dados ou danos ao sistema.
>  * Faça totalmente por sua conta e risco.
> 
Visão Geral do Projeto
O > 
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
Este projeto é experimental, foi criado com inteligência artificial, não foi testado em hardware físico e é distribuído sem garantias de qualquer tipo. O autor não se responsabiliza por quaisquer falhas, danos ou problemas causados pelo seu uso. Utilize por sua inteira conta e risco. # ShaderCPU — X99 FPS OPT (Oficial R3)

> **Guia completo para quem chegou agora:** escrito em português simples para quem só quer melhorar a fluidez e o FPS nos jogos, **mas explicando 100% do que acontece por dentro do programa**, desde o código-fonte até o momento em que você aperta `F1` dentro da partida.

---

## 1. O que é este programa (em palavras simples)

Pense no seu processador de **10 a 22 núcleos** como uma cozinha grande cheia de cozinheiros. Quando um jogo abre, o Windows decide sozinho onde colocar cada tarefa do jogo. Às vezes ele coloca duas tarefas pesadas dividindo o mesmo fogão (dois *threads* no mesmo núcleo físico com SMT) ou fica mandando uma tarefa importante mudar de lugar o tempo todo — isso gera pequenos engasgos (*stutter*), piora o **1% low** e pode segurar o FPS.

O **ShaderCPU — X99 FPS OPT** é um aplicativo único para Windows 64 bits (`X99FPSOPT.exe`) que:

1. **Conhece o seu processador por dentro** (lê quantos núcleos, threads, SMT e cache L3 estão ativos agora).
2. **Testa a sua máquina de verdade** por 10, 15 ou 30 minutos e salva um mapa feito sob medida para o seu PC.
3. **Sugere ao Windows onde colocar as tarefas mais pesadas do jogo** quando você aperta **`F1`**, **sem prender nenhum núcleo** e **sem mexer nos arquivos do jogo**.
4. **Desfaz tudo sozinho** no instante em que você aperta **`F2`**, dá **Alt+Tab** (sai da tela do jogo) ou fecha o programa.

### O que ele **NÃO** faz (segurança acima de tudo)
- Não promete "ganhar +50 FPS" — o resultado real depende do jogo, da placa de vídeo e da memória do seu PC.
- Não faz *overclock*, não muda tensão (voltagem), não mexe na BIOS e não escreve em registradores internos do processador (MSR).
- Não desliga núcleos físicos nem desativa o SMT (*Hyper-Threading*).
- Não trava a afinidade global do jogo (todos os núcleos e threads continuam **livres**).
- Não modifica arquivos `.exe` do jogo, não injeta DLLs e não instala nenhum driver escondido no Windows.
- Não usa prioridade perigosa `REALTIME_PRIORITY_CLASS` (que pode travar o mouse/teclado).
- Não usa internet e **não envia nenhum dado** (100% offline, zero telemetria).
- **Sem Pairlat:** esta versão oficial não depende da antiga calibração Pairlat; usa o novo sistema unificado de perfil binário (`SHCP v4` + `SHCP v5`).

---

## 2. Requisitos e compatibilidade

- **Sistema operacional:** Windows 10 ou Windows 11 (64 bits).
- **Processador:** família **E5-26xx v4 / E5-46xx v4** (classe **Broadwell-EP**) com **10 a 22 núcleos físicos ativos**.
  - O programa **recusa** processadores fora dessa faixa para não aplicar nada inadequado.
  - Ele lê a configuração **real** ativa no Windows (não presume que o número de threads seja sempre exatamente `2 × núcleos`).
- **Idiomas automáticos:** assim que abre, o programa pergunta ao Windows qual é o idioma da sua tela e traduz tudo sozinho para:
  - **Português do Brasil (`PT-BR`)**
  - **Inglês (`EN-US`)** — usado automaticamente se o Windows estiver em outro idioma não listado
  - **Espanhol (`ES-ES`)**
  - **Chinês simplificado (`ZH-CN`)**

---

## 3. Como transformar o código em `X99FPSOPT.exe` (Compilação passo a passo)

Como você baixou o código-fonte em `.zip`, precisa compilar o programa **uma única vez** no seu computador. É gratuito e leva poucos minutos.

### Parte A — Instalar o Visual Studio 2022 Community (só na primeira vez)
1. Acesse o site oficial da Microsoft e baixe o **Visual Studio 2022 Community** (gratuito).
2. Abra o instalador. Quando aparecer a tela de módulos, marque a caixa:
   - **Desenvolvimento para desktop com C++** (*Desktop development with C++*).
3. No painel da direita, confirme que estão marcados:
   - **MSVC v143 - Ferramentas de build C++ x64/x86**
   - **Windows 10 SDK** ou **Windows 11 SDK**
4. Clique em **Instalar** e espere finalizar.

### Parte B — Abrir e compilar o projeto
1. Clique com o botão direito no `.zip` do projeto e escolha **Extrair tudo...** para uma pasta curta e sem acentos, por exemplo:
   ```text
   C:\ShaderCPU\

