# Relatório de Desempenho (Medido vs. Estimado)

## 1. Ambiente de medição real (sandbox Linux)
- Compilador: `g++ -std=c++17 -O2 -mavx2 -mfma -pthread`
- Kernel testado: `simdKernelDispatch` (`AVX2+FMA`) e `simdKernelScalar`
- Tamanho de vetor: `N = 262.144` floats (1 MB por vetor × 3 vetores = 3 MB total)
- Aquecimento: 10 repetições; medição: média de 200 repetições consecutivas

## 2. Resultados efetivamente medidos

| Implementação | Caminho AVX2+FMA (µs/rep) | Caminho Escalar (µs/rep) | Warnings GCC |
| --- | ---: | ---: | ---: |
| Original (`v7.7`) | 107.52 µs | 177.88 µs | 2 (`-Waggressive-loop-optimizations`) |
| Oficial (refatorada) | **100.96 µs** | **131.49 µs** | **0** |
| Variação medida | **-6.1%** (mais rápido) | **-26.1%** (mais rápido) | **-100%** |

> Nota sobre arredondamento: `sink` medido foi `146154331.81` (original) vs. `146155640.27` (oficial), diferença relativa de ~0.0009% decorrente do somatório FP32 paralelo em `simdKernelScalar`. Não há impacto funcional no contrato do benchmark sintético.

## 3. O que NÃO foi medido aqui (estimativas / pendências reais)
- **FPS in-game em Windows 11**: não foi medido neste ambiente Linux. Não se declara nenhum percentual de ganho de FPS em jogos sem medição A/B real com PresentMon/CapFrameX no hardware alvo.
- **Compilação MSVC 2022 (`Release | x64`)**: pendente de execução no Windows 11 (o ambiente Linux não possui MSVC/Windows SDK).
- **Redução de *false sharing* em multi-socket / 14–22 núcleos**: espera-se benefício crescente com maior contagem de núcleos e contenção no *ring interconnect* (conforme BPG pp. 43–44), mas deve ser quantificada diretamente na máquina alvo de 14–22 cores.

## 4. Benchmark CRC32 (carregamento e validação SHCP v3/v4/v5)
- Buffer: `65.536` bytes, média de `2.000` repetições (`g++ -std=c++17 -O2`)

| Implementação | Hash IEEE 802.3 | Tempo médio (µs) | Ganho medido |
| --- | --- | ---: | ---: |
| Original (bitwise 8 bits/byte) | `0x33EDB42F` | 726.62 µs | — |
| Oficial R2 (LUT 1 KB `alignas(64)` em L1D) | `0x33EDB42F` | **175.55 µs** | **4.14× mais rápido (-75.8%)** |
