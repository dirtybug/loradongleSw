@echo off
setlocal
call "%~dp0pre-build.bat" POST-BUILD
if errorlevel 1 exit /b 1

if not exist "%~2" (
    echo [POST-BUILD] Missing Keil linker output: "%~2" 1>&2
    exit /b 1
)
if /i "%~1"=="SIL" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\tests\sil-vscode.ps1" -Image "%~2"
    exit /b
)
exit /b 0
