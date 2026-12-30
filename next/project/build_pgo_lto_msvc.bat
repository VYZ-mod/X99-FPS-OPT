@echo off
REM ShaderCPU R9 — MSVC PGO + LTCG (LTO) build script for Broadwell-EP (x64).
REM Optimizes ShaderCPU.exe and open-source/centralized proxy DLLs built from source.
REM NOTE: PGO/LTCG requires source/link stage and cannot optimize a closed commercial .exe.
setlocal

set PROJECT_DIR=%~dp0
set SLN=%PROJECT_DIR%X99FPSOPT.sln

echo === [1/3] Instrumented build (/GL /LTCG:PGI) ===
msbuild "%SLN%" /p:Configuration=Release /p:Platform=x64 /p:WholeProgramOptimization=true ^
    /p:AdditionalOptions="/GL" /p:LinkAdditionalOptions="/LTCG:PGI"
if errorlevel 1 exit /b 1

echo === [2/3] Run X99FPSOPT training workload (10-30 min or benchmark harness) ===
echo Launch X99FPSOPT.exe, complete your training run to generate .pgc profile data, then press Enter.
pause

echo === [3/3] Optimized PGO+LTCG build (/LTCG:PGO) ===
msbuild "%SLN%" /p:Configuration=Release /p:Platform=x64 /p:WholeProgramOptimization=true ^
    /p:AdditionalOptions="/GL" /p:LinkAdditionalOptions="/LTCG:PGO"
if errorlevel 1 exit /b 1

echo PGO + LTCG build finished.
endlocal
