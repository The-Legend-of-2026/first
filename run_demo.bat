@echo off
REM ============================================================
REM  Demo runner: runs colorrec on every PNG in tests\samples
REM  and keeps the window open at the end.
REM  Double-click this file. Good for the demo recording (D9).
REM ============================================================
setlocal
cd /d "%~dp0"

if not exist build\colorrec.exe (
    echo [ERROR] build\colorrec.exe not found. Please run build.bat first.
    pause
    exit /b 1
)

if not exist tests\samples\*.png (
    echo [ERROR] no sample images found in tests\samples
    pause
    exit /b 1
)

echo ================================================================
echo   colorrec demo  -  run on every sample image
echo ================================================================

for %%f in (tests\samples\*.png) do (
    echo.
    build\colorrec.exe --image "%%f"
)

echo.
echo ================================================================
echo   demo finished
echo ================================================================
pause
endlocal
