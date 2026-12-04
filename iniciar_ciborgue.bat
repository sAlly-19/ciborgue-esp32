@echo off
setlocal
title Robo Ciborgue ESP32-S3 - Bancada Virtual 296x240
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

echo Iniciando Bancada Virtual e Simulador Estardyn 2.01" (296x240)...
%PYTHON_CMD% "%~dp0ciborgue.py"
set "APP_EXIT_CODE=%ERRORLEVEL%"
pause
exit /b %APP_EXIT_CODE%
