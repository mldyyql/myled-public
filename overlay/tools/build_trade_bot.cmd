@echo off
setlocal
cd /d "%~dp0"

rem MSVC build for trade_bot.exe (some antivirus tools flag a MinGW build).
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo vswhere.exe not found. Install Visual Studio with the C++ toolchain.
    exit /b 1
)
set "VSDEVCMD="
set "VSDEVCMDFILE=%TEMP%\trade_bot_vsdevcmd.txt"
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find "Common7\Tools\VsDevCmd.bat" > "%VSDEVCMDFILE%"
if exist "%VSDEVCMDFILE%" set /p VSDEVCMD=<"%VSDEVCMDFILE%"
if defined VSDEVCMD if not exist "%VSDEVCMD%" set "VSDEVCMD="
if exist "%VSDEVCMDFILE%" del "%VSDEVCMDFILE%" >nul 2>nul
if not defined VSDEVCMD (
    echo VsDevCmd.bat not found. Install the Visual Studio C++ toolchain.
    exit /b 1
)
call "%VSDEVCMD%" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
cl /nologo /O2 /TC /D_CRT_SECURE_NO_WARNINGS trade_bot.c /Fe:trade_bot.exe /link ws2_32.lib
if errorlevel 1 exit /b 1
echo Built trade_bot.exe with MSVC.
