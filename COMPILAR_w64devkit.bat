@echo off
setlocal
cd /d "%~dp0"
set "SRC="
for /r %%P in (X99FPSOPT.cpp) do if exist "%%P" set "SRC=%%~dpP"
if not defined SRC (echo Source code not found. Extract the ZIP and leave this .bat in the same folder. & goto fim)
cd /d "%SRC%...."
set "GPP="
if exist "C:\w64devkit" for /r "C:\w64devkit" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if exist "%OneDrive%\Videos" for /r "%OneDrive%\Videos" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if exist "%USERPROFILE%\Videos" for /r "%USERPROFILE%\Videos" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if defined GPP set "PATH=%GPP%;%PATH%"
where g++ >nul 2>&1 || (echo g++ not found. Extract w64devkit into the Videos folder. & goto fim)
set OUT=next\artifacts\Release\x64
set OBJ=next\artifacts\obj\bat
if not exist %OUT% mkdir %OUT%
if not exist %OBJ% mkdir %OBJ%
set F=-std=c++17 -O2 -pthread -DNDEBUG -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DUNICODE -D_UNICODE -Inext\core
set "LOG=%CD%\erros.txt"
type nul > "%LOG%"
set "FALHOU="
if exist %OUT%\X99FPSOPT_Hook.dll del %OUT%\X99FPSOPT_Hook.dll

rem MinGW-only help, created in the output folder. The source code is not modified.
set "COMPAT="
findstr /c:"_PROCESSOR_POWER_INFORMATION" next\tools\X99FPSOPT.cpp >nul && goto compilar

> %OBJ%\compat.h echo typedef struct _PROCESSOR_POWER_INFORMATION {

> %OBJ%\compat.h echo unsigned long Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
%OBJ%\compat.h echo } PROCESSOR_POWER_INFORMATION;
set "COMPAT=-include %OBJ%\compat.h"





:compilar
echo Compiling, please wait...
g++ %F% %COMPAT% -DqueryLogicalToPhysicalMapWindows=buildLogicalToPhysicalMapWindows -c next\tools\X99FPSOPT.cpp -o %OBJ%\main.o 2>>"%LOG%" || set FALHOU=1
g++ %F% -Dwmain=LargePagesEntry -c next\tools\A1_9_LargePagesCheck.cpp -o %OBJ%\lp.o 2>>"%LOG%" || set FALHOU=1
g++ %F% -Dwmain=ForegroundEntry -c next\tools\A2_0_ForegroundAutoLease.cpp -o %OBJ%\fg.o 2>>"%LOG%" || set FALHOU=1
g++ %F% -Dwmain=BackgroundEntry -c next\tools\A2_1_BackgroundMemoryLease.cpp -o %OBJ%\bg.o 2>>"%LOG%" || set FALHOU=1
g++ %F% -Dmain=ShaderCpuEntry -c next\tools\ShaderCPU.cpp -o %OBJ%\sc.o 2>>"%LOG%" || set FALHOU=1
if defined FALHOU goto erro
g++ %OBJ%\main.o %OBJ%\lp.o %OBJ%\fg.o %OBJ%\bg.o %OBJ%\sc.o -static -pthread -mwindows -municode -luser32 -lgdi32 -ladvapi32 -lwinmm -lpowrprof -lpsapi -lole32 -luuid -o %OUT%\X99FPSOPT.exe 2>>"%LOG%" || goto erro
echo OK: X99FPSOPT.exe successfully created in %CD%%OUT%
echo.
echo Building DLL...
g++ %F% -march=broadwell -mtune=broadwell -O3 -shared -static next\tools\X99FPSOPT_Hook.cpp -lkernel32 -lpsapi -o %OUT%\X99FPSOPT_Hook.dll 2>erros_dll.txt && (echo OK: DLL successfully created) || (echo WARNING: DLL build failed, but the .exe was created. See erros_dll.txt)
start "" "%OUT%"
goto fim
:erro
echo COMPILATION ERROR. Please send me the erros.txt file.
start "" notepad "%LOG%"
:fim
pause