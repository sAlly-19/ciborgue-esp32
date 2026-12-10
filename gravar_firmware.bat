@echo off
setlocal
title Gravar Firmware Ciborgue no ESP32-S3
cd /d "%~dp0"

set "PYTHON_CMD="
if exist "%~dp0.venv\Scripts\python.exe" (
    set "PYTHON_CMD="%~dp0.venv\Scripts\python.exe""
) else (
    where py >nul 2>&1
    if not errorlevel 1 (
        py -3 --version >nul 2>&1
        if not errorlevel 1 set "PYTHON_CMD=py -3"
    )
)
if not defined PYTHON_CMD set "PYTHON_CMD=python"

echo Liberando a porta serial (fechando simulador se estiver aberto)...
powershell -NoProfile -Command "Get-CimInstance Win32_Process | Where-Object { $_.Name -like 'python*.exe' -and $_.CommandLine -like '*ciborgue.py*' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }"
timeout /t 1 /nobreak >nul

echo Compilando e gravando firmware C++ no ESP32-S3...
%PYTHON_CMD% -m platformio run --target upload
set "UPLOAD_EXIT_CODE=%ERRORLEVEL%"
if not "%UPLOAD_EXIT_CODE%"=="0" echo A gravacao falhou. Codigo: %UPLOAD_EXIT_CODE%.

echo.
echo Iniciando novamente a Bancada Virtual 296x240...
start "" %PYTHON_CMD% "%~dp0ciborgue.py"
pause
exit /b %UPLOAD_EXIT_CODE%
