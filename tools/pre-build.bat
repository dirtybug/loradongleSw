@echo off
setlocal
set "LORA_PHASE=%~1"
if not defined LORA_PHASE set "LORA_PHASE=PRE-BUILD"

set "LORA_PROGRAM_FILES=%ProgramW6432%"
if not defined LORA_PROGRAM_FILES set "LORA_PROGRAM_FILES=%ProgramFiles%"
set "LORA_KICAD_PYTHON=%LORA_PROGRAM_FILES%\KiCad\10.0\bin\python.exe"
set "LORA_PY="
set "LORA_PY_ARGS="

if exist "%LORA_KICAD_PYTHON%" (
    set "LORA_PY=%LORA_KICAD_PYTHON%"
) else (
    where.exe py.exe >nul 2>nul
    if not errorlevel 1 (
        set "LORA_PY=py.exe"
        set "LORA_PY_ARGS=-3"
    ) else (
        where.exe python.exe >nul 2>nul
        if not errorlevel 1 (
            set "LORA_PY=python.exe"
        )
    )
)

if not defined LORA_PY (
    echo Python 3 was not found. Install Python or add it to PATH. 1>&2
    exit /b 1
)

if /i not "%LORA_PHASE%"=="POST-BUILD" (
    set "LORA_ASTYLE="
    if exist "%~dp0astyle\astyle.exe" (
        set "LORA_ASTYLE=%~dp0astyle\astyle.exe"
    ) else if exist "%LORA_PROGRAM_FILES%\AStyle\bin\astyle.exe" (
        set "LORA_ASTYLE=%LORA_PROGRAM_FILES%\AStyle\bin\astyle.exe"
    ) else if exist "C:\AStyle\bin\astyle.exe" (
        set "LORA_ASTYLE=C:\AStyle\bin\astyle.exe"
    ) else (
        for /f "delims=" %%A in ('where.exe astyle.exe 2^>nul') do if not defined LORA_ASTYLE set "LORA_ASTYLE=%%A"
    )
    if defined LORA_ASTYLE (
        echo [%LORA_PHASE%] Formatting App sources with AStyle
        "%LORA_ASTYLE%" --options="%~dp0astyle.cfg" --recursive "%~dp0..\App\*.c" "%~dp0..\App\*.h"
        if errorlevel 1 exit /b 1
    ) else (
        echo [%LORA_PHASE%] AStyle not found; using built-in LoRa C11 auto-fixer
    )
)

echo [%LORA_PHASE%] Checking LoRa project layout
"%LORA_PY%" %LORA_PY_ARGS% "%~dp0find_unused.py" "%~dp0.." --app-only --strict
if errorlevel 1 exit /b 1

echo [%LORA_PHASE%] Checking LoRa C11 coding standard
if /i "%LORA_PHASE%"=="POST-BUILD" (
    "%LORA_PY%" %LORA_PY_ARGS% "%~dp0check_style.py" "%~dp0.."
) else (
    "%LORA_PY%" %LORA_PY_ARGS% "%~dp0check_style.py" --fix "%~dp0.."
)
if errorlevel 1 exit /b 1

exit /b 0
