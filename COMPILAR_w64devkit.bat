@echo off
setlocal
cd /d "%~dp0"
rem Find the project root: the folder that contains next\tools\X99FPSOPT.cpp
if exist "next\tools\X99FPSOPT.cpp" goto found
set "ROOT="
for /d /r %%P in (*) do if not defined ROOT if exist "%%P\next\tools\X99FPSOPT.cpp" set "ROOT=%%P"
if not defined ROOT goto nosource
cd /d "%ROOT%"
:found
echo Project folder: "%CD%"
for %%F in (X99FPSOPT A1_9_LargePagesCheck A2_0_ForegroundAutoLease A2_1_BackgroundMemoryLease ShaderCPU X99FPSOPT_Hook) do if not exist "next\tools\%%F.cpp" goto nosource
set "GPP="
if exist "C:\w64devkit" for /r "C:\w64devkit" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if exist "%OneDrive%\Videos" for /r "%OneDrive%\Videos" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if exist "%USERPROFILE%\Videos" for /r "%USERPROFILE%\Videos" %%G in (g++.exe) do if exist "%%G" set "GPP=%%~dpG"
if defined GPP set "PATH=%GPP%;%PATH%"
where g++ >nul 2>&1 || (echo g++ not found. Extract w64devkit inside your Videos folder. & goto fim)
set OUT=next\artifacts\Release\x64
set OBJ=next\artifacts\obj\bat
if not exist %OUT% mkdir %OUT%
if not exist %OBJ% mkdir %OBJ%
set F=-std=c++17 -O2 -pthread -DNDEBUG -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DUNICODE -D_UNICODE -Inext\core
set "LOG=%CD%\erros.txt"
> "%LOG%" echo Build log
set "FAILED="
if exist %OUT%\X99FPSOPT_Hook.dll del %OUT%\X99FPSOPT_Hook.dll

rem MinGW-only helper header, written to the output folder. Source code is not changed.
set "COMPAT="
findstr /c:"_PROCESSOR_POWER_INFORMATION" next\tools\X99FPSOPT.cpp >nul && goto build
> %OBJ%\compat.h echo typedef struct _PROCESSOR_POWER_INFORMATION {
>> %OBJ%\compat.h echo unsigned long Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
>> %OBJ%\compat.h echo } PROCESSOR_POWER_INFORMATION;
set "COMPAT=-include %OBJ%\compat.h"

:build
echo Compiling, please wait...
g++ %F% %COMPAT% -DqueryLogicalToPhysicalMapWindows=buildLogicalToPhysicalMapWindows -c next\tools\X99FPSOPT.cpp -o %OBJ%\main.o 2>>"%LOG%" || set FAILED=1
g++ %F% -Dwmain=LargePagesEntry -c next\tools\A1_9_LargePagesCheck.cpp -o %OBJ%\lp.o 2>>"%LOG%" || set FAILED=1
g++ %F% -Dwmain=ForegroundEntry -c next\tools\A2_0_ForegroundAutoLease.cpp -o %OBJ%\fg.o 2>>"%LOG%" || set FAILED=1
g++ %F% -Dwmain=BackgroundEntry -c next\tools\A2_1_BackgroundMemoryLease.cpp -o %OBJ%\bg.o 2>>"%LOG%" || set FAILED=1
g++ %F% -Dmain=ShaderCpuEntry -c next\tools\ShaderCPU.cpp -o %OBJ%\sc.o 2>>"%LOG%" || set FAILED=1
if defined FAILED goto erro
g++ %OBJ%\main.o %OBJ%\lp.o %OBJ%\fg.o %OBJ%\bg.o %OBJ%\sc.o -static -pthread -mwindows -municode -luser32 -lgdi32 -ladvapi32 -lwinmm -lpowrprof -lpsapi -lole32 -luuid -o %OUT%\X99FPSOPT.exe 2>>"%LOG%" || goto erro
echo OK: X99FPSOPT.exe created in %CD%\%OUT%
echo.
echo Building the DLL...
g++ %F% -march=broadwell -mtune=broadwell -O3 -shared -static next\tools\X99FPSOPT_Hook.cpp -lkernel32 -lpsapi -o %OUT%\X99FPSOPT_Hook.dll 2>erros_dll.txt && (echo OK: DLL created) || (echo WARNING: the DLL failed, but the .exe was created. See erros_dll.txt)
start "" "%OUT%"
goto fim
:erro
echo BUILD ERROR. Please send the file erros.txt
start "" notepad "%LOG%"
goto fim
:nosource
echo Source files not found. Extract the whole ZIP and keep this .bat next to the "next" folder.
:fim
pause
