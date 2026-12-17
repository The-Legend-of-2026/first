@echo off
REM ============================================================
REM  Launch colorrec (camera + picker) without SmartScreen.
REM
REM  Why this file exists:
REM  Microsoft Defender SmartScreen is a *shell* check. It runs when
REM  Explorer launches an unsigned exe directly by double-click, and
REM  blocks it as "unrecognized app". Launching through cmd.exe (which
REM  is Microsoft-signed) and then starting the exe from here skips it.
REM
REM  Double-click this file instead of build\colorrec.exe.
REM ============================================================
setlocal
cd /d "%~dp0"

if not exist build\colorrec.exe (
    echo [ERROR] build\colorrec.exe not found. Please run build.bat first.
    pause
    exit /b 1
)

build\colorrec.exe
if errorlevel 2 (
    echo.
    echo [HINT] the program exited with code %errorlevel%.
    pause
)
endlocal
