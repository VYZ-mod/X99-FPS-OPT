# Relatório de Estudo — Microarquitetura Broadwell-EP

Este estudo foi extraído diretamente da documentação técnica incluída em `BROADWELLEP.zip` — principalmente *Best Practice Guide: Haswell/Broadwell* (95 pp., 31/01/2017), *E5 v4 Product Family Technical Datasheet* (58 pp.) e *E5-2600 v4 Specification Update* (36 pp.).

## O que a microarquitetura favorece na escrita de código

| Característica | Referência no PDF | Efeito prático em C/C++ |
| --- | --- | --- |
| 2 pipelines FMA de 256 bits (Portas 0 e 1), 4 ALUs, até 8 µops/ciclo | BPG p. 5, p. 28 | Acumuladores independentes (unroll-by-2) escondem latência de FMA e saturam ambas as portas |
| L1D 32 KB (64 B/ciclo load, 32 B/ciclo store, 4 ciclos) e L2 256 KB (64 B/ciclo → L1, 11 ciclos) | BPG p. 6 | Laços com acesso *unit-stride* (`stride = 1`) e *blocking/tiling* para caber em L1/L2 |
| Linhas de cache de 64 bytes com protocolo de coerência | BPG p. 16, pp. 43–44 | Alinhamento e isolamento `alignas(64)` de contadores/atômicos escritos por threads distintas |
| Instruções BMI1/BMI2 (operações bit a bit em 3 operandos) | BPG p. 8 | Manipulação compacta de máscaras de afinidade e índices sem ramificações desnecessárias |
| Auto-vetorização e semântica sem aliasing | BPG pp. 37–38, p. 42 | Uso de `__restrict`/`__restrict__`, bloco básico único, tipos homogêneos no laço interno |
| Controle de *denormals* (`FTZ`/`DAZ`) | BPG p. 30 | Escopo RAII ativando `FTZ`/`DAZ` em kernels FP evita *microcode assists* lentos |
| `vzeroupper` em transições AVX2 → SSE/escalar | BPG pp. 30–31 | Evita penalidade de transição de estado de registradores YMM/XMM |

## O que a microarquitetura desfavorece

| Padrão prejudicial | Referência no PDF | Causa microarquitetural |
| --- | --- | --- |
| *False sharing* em variáveis atômicas próximas | BPG pp. 43–44 | Escrita invalida toda a linha de 64 B nos caches locais dos demais núcleos no *ring interconnect* |
| Acesso não contíguo em laço interno (ex.: matriz `c[k][j]` invertida) | BPG p. 38 | Perda de localidade espacial e falha de vetorização (no exemplo do guia, reordenar laços gerou >10× ganho) |
| Dependência falsa assumida pelo compilador | BPG p. 42 | Sem qualificador `restrict`, o compilador mantém execução escalar conservadora |
| Transições AVX↔SSE sem `vzeroupper` | BPG p. 31 | Penalidade de hardware ao salvar/restaurar metades superiores de YMM |
| Subnormais (*denormals*) em laços quentes FP | BPG p. 30 | Disparo de exceção/microcódigo fora do caminho rápido |
| Divisão/módulo inteiro em caminho quente de despacho | BPG p. 5, p. 37 | Latência muito maior que comparação/subtração sem ramificação |
| Escalonamento cego de threads além do ponto de saturação | BPG p. 43 | Contenção no *ring* e memória reduz ganho; exige política adaptativa e *budget* por workload |

## Compatibilidade fora da família de referência

O guia destaca (p. 10) que recursos AVX2/FMA só aceleram código *compute-bound* — em código *memory-bound* o gargalo é largura de banda. Todas as otimizações adicionadas no ShaderCPU Oficial preservam detecção em tempo de execução (`CPUID` + `OSXSAVE`/`XGETBV`) e *fallback* seguro (`SSE2` e `ReferenceScalar`).
