# Performance Report (Measured vs. Estimated)

## 1. Actual Measurement Environment (Linux Sandbox)
- Compilador: `g++ -std=c++17 -O2 -mavx2 -mfma -pthread`
- Kernel tested: `simdKernelDispatch` (`AVX2+FMA`) and `simdKernelScalar`
- Vector size: `N = 262,144` floats (1 MB per vector × 3 vectors = 3 MB total)
- Warmup: 10 repetitions; measurement: average of 200 consecutive repetitions

## 2. Results Actually Measured

| Implementation | AVX2+FMA path (µs/rep) | Scalar path (µs/rep) | GCC warnings |
| --- | ---: | ---: | ---: |
| Original (`v7.7`) | 107.52 µs | 177.88 µs | 2 (`-Waggressive-loop-optimizations`) |
| Oficial (refatorada) | **100.96 µs** | **131.49 µs** | **0** |
| Measured change | **-6.1%** (faster) | **-26.1%** (faster) | **-100%** |

> Rounding note: the measured `sink` was `146154331.81` (original) vs. `146155640.27` (official), a relative difference of ~0.0009% resulting from parallel FP32 summation in `simdKernelScalar`. This has no functional impact on the synthetic benchmark contract.

## 3. What Was NOT Measured Here (Estimates / Actual Pending Work)
- **In-game FPS on Windows 11**: not measured in this Linux environment. No percentage FPS gain in games is claimed without actual A/B measurement using PresentMon/CapFrameX on the target hardware.
- **MSVC 2022 compilation (`Release | x64`)**: still needs to be run on Windows 11 (this Linux environment does not have MSVC/Windows SDK).
- **Reduction in *false sharing* on multi-socket / 14–22-core systems**: increasing benefits are expected with higher core counts and *ring interconnect* contention (per BPG pp. 43–44), but this must be measured directly on the target 14–22-core machine.

## 4. CRC32 Benchmark (SHCP v3/v4/v5 Loading and Validation)
- Buffer: `65,536` bytes, average of `2,000` repetitions (`g++ -std=c++17 -O2`)

| Implementation | IEEE 802.3 hash | Average time (µs) | Measured improvement |
| --- | --- | ---: | ---: |
| Original (bitwise 8 bits/byte) | `0x33EDB42F` | 726.62 µs | — |
| Official R2 (1 KB LUT `alignas(64)` in L1D) | `0x33EDB42F` | **175.55 µs** | **4.14× faster (-75.8%)** |
