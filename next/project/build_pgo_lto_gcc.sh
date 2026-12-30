#!/usr/bin/env bash
# ShaderCPU R9 — Real 2-pass PGO + LTO build & benchmark script (GCC / Clang).
# Optimizes ShaderCPU itself and any open-source/centralized DLLs built from source.
# NOTE: PGO/LTO cannot be applied to a closed-source commercial game .exe.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
SRC="${1:-$ROOT_DIR/tests/test_shadercpu_r9_features.cpp}"
OUT_DIR="${OUT_DIR:-/tmp/shadercpu_r9_pgo}"
CXX="${CXX:-g++}"
ARCH_FLAGS="${ARCH_FLAGS:- -march=native}"

rm -rf "$OUT_DIR/prof"
mkdir -p "$OUT_DIR/prof"

echo "=== [1/4] Baseline (-O3, no PGO/LTO) ==="
"$CXX" -std=c++17 -O3 $ARCH_FLAGS -I"$ROOT_DIR/core" -pthread "$SRC" -o "$OUT_DIR/bin_baseline"
"$OUT_DIR/bin_baseline" --pgo-bench

echo "=== [2/4] PGO Generate + LTO (-O3) ==="
"$CXX" -std=c++17 -O3 -flto=auto $ARCH_FLAGS -fprofile-generate="$OUT_DIR/prof" \
    -I"$ROOT_DIR/core" -pthread "$SRC" -o "$OUT_DIR/bin_pgo"

echo "=== [3/4] Running training workload to collect profile ==="
"$OUT_DIR/bin_pgo" --pgo-train

echo "=== [4/4] PGO Use + LTO (-O3, matching optimization level & binary path) ==="
"$CXX" -std=c++17 -O3 -flto=auto $ARCH_FLAGS -fprofile-use="$OUT_DIR/prof" -fprofile-correction \
    -I"$ROOT_DIR/core" -pthread "$SRC" -o "$OUT_DIR/bin_pgo"
"$OUT_DIR/bin_pgo" --pgo-bench

echo "Done. Binaries in $OUT_DIR"
