# Study Report — Broadwell-EP Microarchitecture

This study was extracted directly from the technical documentation included in `BROADWELLEP.zip`—primarily *Best Practice Guide: Haswell/Broadwell* (95 pp., 01/31/2017), *E5 v4 Product Family Technical Datasheet* (58 pp.), and *E5-2600 v4 Specification Update* (36 pp.).

## Code Patterns Favored by the Microarchitecture

| Characteristic | PDF reference | Practical effect in C/C++ |
| --- | --- | --- |
| 2 256-bit FMA pipelines (Ports 0 and 1), 4 ALUs, up to 8 µops/cycle | BPG p. 5, p. 28 | Independent accumulators (unroll-by-2) hide FMA latency and saturate both ports |
| L1D 32 KB (64 B/cycle load, 32 B/cycle store, 4 cycles) and L2 256 KB (64 B/cycle → L1, 11 cycles) | BPG p. 6 | Loops with *unit-stride* access (`stride = 1`) and *blocking/tiling* to fit in L1/L2 |
| 64-byte cache lines with coherence protocol | BPG p. 16, pp. 43–44 | `alignas(64)` alignment and isolation of counters/atomics written by distinct threads |
| BMI1/BMI2 instructions (3-operand bitwise operations) | BPG p. 8 | Compact manipulation of affinity masks and indices without unnecessary branches |
| Auto-vectorization and no-aliasing semantics | BPG pp. 37–38, p. 42 | Use of `__restrict`/`__restrict__`, a single basic block, and homogeneous types in the inner loop |
| *Denormal* control (`FTZ`/`DAZ`) | BPG p. 30 | RAII scope enabling `FTZ`/`DAZ` in FP kernels avoids slow *microcode assists* |
| `vzeroupper` in AVX2 → SSE/scalar transitions | BPG pp. 30–31 | Avoids the YMM/XMM register-state transition penalty |

## Code Patterns Disfavored by the Microarchitecture

| Harmful pattern | PDF reference | Microarchitectural cause |
| --- | --- | --- |
| *False sharing* in nearby atomic variables | BPG pp. 43–44 | A write invalidates the entire 64 B line in the other cores' local caches on the *ring interconnect* |
| Non-contiguous access in an inner loop (e.g., inverted `c[k][j]` matrix) | BPG p. 38 | Loss of spatial locality and failed vectorization (in the guide's example, reordering loops produced >10× improvement) |
| False dependency assumed by the compiler | BPG p. 42 | Without the `restrict` qualifier, the compiler retains conservative scalar execution |
| AVX↔SSE transitions without `vzeroupper` | BPG p. 31 | Hardware penalty when saving/restoring upper YMM halves |
| Subnormals (*denormals*) in hot FP loops | BPG p. 30 | Triggers an exception/microcode outside the fast path |
| Integer division/modulo in a hot dispatch path | BPG p. 5, p. 37 | Much higher latency than branchless comparison/subtraction |
| Blind thread scaling beyond the saturation point | BPG p. 43 | *Ring* and memory contention reduce gains; requires an adaptive policy and workload *budget* |

## Compatibility Beyond the Reference Family

The guide notes (p. 10) that AVX2/FMA features accelerate only *compute-bound* code—in *memory-bound* code, bandwidth is the bottleneck. All optimizations added to Official ShaderCPU preserve runtime detection (`CPUID` + `OSXSAVE`/`XGETBV`) and safe fallback (`SSE2` and `ReferenceScalar`).
