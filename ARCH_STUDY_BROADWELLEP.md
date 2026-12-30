# Estudo Técnico da Arquitetura X99 2011-3 E5 v4 (Broadwell-EP)

Síntese dos pontos extraídos dos PDFs fornecidos em `BROADWELLEP.zip` que fundamentaram o projeto **ShaderCPU**:

1. **Fontes estudadas**
   - `E5_2680V4.pdf.pdf` — *X99 2011-3 E5 v4 Family Technical Datasheet* (58 páginas)
   - `Best-Practice-Guide_Haswell.pdf` — *Best Practice Guide Haswell/Broadwell* (95 páginas)
   - `e5-2016-brief.pdf` — *X99 2011-3 E5-2600 v4 Product Brief* (6 páginas)
   - `737973_best_practices_for_real-time_optimizations_rev1.1.pdf` — *Best Practices for Real-Time Optimizations* (13 páginas)
   - `X99 2011-3 E5-2600 v4 SU 333811-008.pdf`, `334165-022US_2011-3 E7-8800 4800v4.pdf`, `64-ia-32-architectures-software-developer-vol-2a-manual.pdf` (referência complementar de errata e ISA).

2. **Características-chave da microarquitetura Broadwell-EP (14 nm)**
   - **Família/Modelo CPUID**: Family `0x06`, Model `0x4F`.
   - **Topologias ativas**: até **22 núcleos / 44 threads** por socket nas variantes LCC, MCC e HCC. O ShaderCPU lê a topologia real via SO e aceita qualquer configuração de **10 a 22 núcleos físicos ativos**.
   - **Hierarquia de cache por núcleo**:
     - **L1d / L1i**: 32 KB dados + 32 KB instruções (linha de cache de **64 bytes**).
     - **L2 (MLC)**: 256 KB dedicado por núcleo.
     - **L3 (LLC)**: **2,5 MB por núcleo** (até 55 MB em 22C), compartilhado via **Ring Bus bidirecional** e caixas de coerência **Cbo**.
   - **Memória e Interconnect**: DDR4 até 2400 MT/s (quad-channel), QPI até 9,6 GT/s, suporte a AVX2 e modos de coerência / Cluster-on-Die (CoD exposto como 2 nós NUMA no SO).

3. **Como cada achado virou decisão de engenharia no ShaderCPU**
   - **Alinhamento em 64 bytes (`alignas(64)`)**: cada slot de fila/contador de worker em `shadercpu_engine.hpp` é isolado em sua própria linha de cache para eliminar *false sharing* e tráfego desnecessário no Ring Bus/Cbo.
   - **Sweep de tiles baseado no cache real**: testa `8`, `16`, `32 KB` (cabe em L1d), `64`, `128`, `256 KB` (cabe em L2) e `512`, `1024`, `2560 KB` (cabe no slice de L3 de 2,5 MB por núcleo).
   - **SMT vs núcleos físicos**: como os dois threads lógicos de um mesmo núcleo físico compartilham unidades de execução, L1 e L2, o treinamento compara diretamente `workers <= N_fisicos` contra `workers > N_fisicos`.
   - **Localidade e roubo de trabalho (`ClusterLocalSteal`)**: quando um worker esgota sua fila, ele tenta roubar tarefas primeiro de índices vizinhos (proxy de localidade), reduzindo contenda entre regiões distantes do chip.
   - **Foco em jitter/latência de cauda**: seguindo o guia de otimizações de tempo real, o perfil otimiza não apenas throughput médio, mas também **p99** e **MAD** (desvio absoluto mediano), evitando configurações rápidas porém instáveis.
   - **Conservadorismo e reversibilidade**: não manipula MSRs (ex.: CAT/RDT) diretamente em user-mode sem driver nem altera frequências; usa apenas políticas seguras do Windows e o controle interno do motor ShaderCPU.

4. **Refinamentos adicionais (nãosei.zip — Software Optimization Manual V2 & HPC Broadwell-EP)**
   - **Tabela 1-7 (Broadwell Microarchitecture)**:
     - L1 DTLB 4 KB (64 entradas, 4-way, **fixo** por thread), L1 DTLB 2 MB/4 MB (32 entradas), L1 ITLB 4 KB (128 entradas, **compartilhado dinamicamente** entre threads SMT) e STLB L2 unificado (1536 entradas).
     - Latência de multiplicação FP reduzida de 5 para **3 ciclos** (SSE/AVX/FP); 72 load buffers e 42 store buffers; linha L2 de 64 B/ciclo.
   - **Consequência direta na v6 (`shadercpu_microarch.hpp`)**:
     - Sonda real de *pointer chasing* (permutação aleatória Sattolo em nós de 64 B) para derrotar prefetchers e medir latência verdadeira L1d → L2 → L3 → DRAM + razão de stride TLB (4 KB vs 64 B).
     - Ranking de núcleos físicos por desempenho *single-thread* sustentado (proxy de boost/GHz efetivo), salvo em `preferred_core_order[]` no `X99_OPT_PROFILE.bin` para entregar os núcleos mais rápidos às threads mais quentes.
     - Timer reversível de **1 ms** (`timeBeginPeriod(1)`/`timeEndPeriod(1)`), toggle **7 (perfil) vs 14 (todos os núcleos físicos)** e modo **Alvo CPU-Z** (`cpuz_x64.exe`/`cpuz.exe` mesmo sem maximizar/sem foco).
