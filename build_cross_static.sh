#!/usr/bin/env bash
set -euo pipefail

# Cross-compile standalone X99FPSOPT.exe with NO external runtime DLLs
# (statically links libc++/libunwind on llvm-mingw, or libstdc++/libgcc/winpthread on mingw-w64).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NEXT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_DIR="$NEXT_DIR/artifacts/Release/x64"
OBJ_DIR="$NEXT_DIR/artifacts/obj/cross_static"

mkdir -p "$OUT_DIR" "$OBJ_DIR"

if [[ -n "${CXX:-}" ]]; then
  COMPILER="$CXX"
elif command -v x86_64-w64-mingw32-clang++ >/dev/null 2>&1; then
  COMPILER="x86_64-w64-mingw32-clang++"
elif command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
  COMPILER="x86_64-w64-mingw32-g++"
else
  echo "Erro: nenhum cross-compiler encontrado (instale llvm-mingw ou mingw-w64)." >&2
  exit 1
fi

PGO_MODE="${PGO_MODE:-off}" # off | generate | use
PORTABLE_SIMD="${PORTABLE_SIMD:-0}" # 1 = desativa intrínsecos AVX/SSE para toolchains cross com headers stub
SIMD_FLAGS=()
if [[ "$PORTABLE_SIMD" == "1" ]]; then
  SIMD_FLAGS+=(-DSHADERCPU_PORTABLE_SCALAR=1)
fi
PGO_DIR="${PGO_DIR:-$NEXT_DIR/artifacts/pgo}"
OPT_LEVEL="-O2"
PGO_CFLAGS=()
PGO_LFLAGS=()
if [[ "$PGO_MODE" == "generate" ]]; then
  mkdir -p "$PGO_DIR"
  OPT_LEVEL="-O3"
  PGO_CFLAGS=(-flto=auto "-fprofile-generate=$PGO_DIR")
  PGO_LFLAGS=(-flto=auto "-fprofile-generate=$PGO_DIR")
elif [[ "$PGO_MODE" == "use" ]]; then
  OPT_LEVEL="-O3"
  PGO_CFLAGS=(-flto=auto "-fprofile-use=$PGO_DIR" -fprofile-correction)
  PGO_LFLAGS=(-flto=auto "-fprofile-use=$PGO_DIR" -fprofile-correction)
fi

COMMON_FLAGS=(
  -std=c++17 "$OPT_LEVEL" -DNDEBUG
  -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
  -DUNICODE -D_UNICODE
  -I"$NEXT_DIR/core"
  "${SIMD_FLAGS[@]}"
  "${PGO_CFLAGS[@]}"
)

echo "Compilando com: $COMPILER (static, sem DLLs de runtime)"

"$COMPILER" "${COMMON_FLAGS[@]}" -c "$NEXT_DIR/tools/X99FPSOPT.cpp" \
  -o "$OBJ_DIR/X99FPSOPT.o"
"$COMPILER" "${COMMON_FLAGS[@]}" -Dwmain=LargePagesEntry -c "$NEXT_DIR/tools/A1_9_LargePagesCheck.cpp" \
  -o "$OBJ_DIR/A1_9_LargePagesCheck.o"
"$COMPILER" "${COMMON_FLAGS[@]}" -Dwmain=ForegroundEntry -c "$NEXT_DIR/tools/A2_0_ForegroundAutoLease.cpp" \
  -o "$OBJ_DIR/A2_0_ForegroundAutoLease.o"
"$COMPILER" "${COMMON_FLAGS[@]}" -Dwmain=BackgroundEntry -c "$NEXT_DIR/tools/A2_1_BackgroundMemoryLease.cpp" \
  -o "$OBJ_DIR/A2_1_BackgroundMemoryLease.o"
"$COMPILER" "${COMMON_FLAGS[@]}" -Dmain=ShaderCpuEntry -c "$NEXT_DIR/tools/ShaderCPU.cpp" \
  -o "$OBJ_DIR/ShaderCPU.o"

LINK_FLAGS=(-static -mwindows -municode "${PGO_LFLAGS[@]}")
if [[ "$COMPILER" == *g++* ]]; then
  LINK_FLAGS+=(-static-libgcc -static-libstdc++)
fi

"$COMPILER" \
  "$OBJ_DIR/X99FPSOPT.o" \
  "$OBJ_DIR/A1_9_LargePagesCheck.o" \
  "$OBJ_DIR/A2_0_ForegroundAutoLease.o" \
  "$OBJ_DIR/A2_1_BackgroundMemoryLease.o" \
  "$OBJ_DIR/ShaderCPU.o" \
  "${LINK_FLAGS[@]}" \
  -luser32 -lgdi32 -ladvapi32 -lwinmm -lpowrprof -lpsapi -lole32 -luuid \
  -o "$OUT_DIR/X99FPSOPT.exe"

echo "OK: $OUT_DIR/X99FPSOPT.exe"

echo "Compilando X99FPSOPT_Hook.dll (camada centralizada, sem copiar na pasta do jogo)"
"$COMPILER" "${COMMON_FLAGS[@]}" -shared "${LINK_FLAGS[@]/-mwindows/}" \
  "$NEXT_DIR/tools/X99FPSOPT_Hook.cpp" \
  -lkernel32 -lpsapi \
  -o "$OUT_DIR/X99FPSOPT_Hook.dll"
echo "OK: $OUT_DIR/X99FPSOPT_Hook.dll"
