@echo off
REM ============================================================
REM  Build colorrec with MinGW-w64 g++.
REM  No third-party dependencies: everything comes from Windows SDK.
REM  -static links libgcc/libstdc++/libwinpthread INTO the exe, so the exe
REM  runs on any Windows 10+ machine without MinGW installed.
REM  Usage: double-click this file, or run build.bat in a terminal.
REM ============================================================
setlocal

where g++ >nul 2>nul
if errorlevel 1 (
    echo [ERROR] g++ not found in PATH.
    echo         Install MinGW-w64 first: https://www.mingw-w64.org/downloads/
    exit /b 1
)

if not exist build mkdir build

echo [1/2] compiling...
g++ -std=c++17 -O2 -DNDEBUG src\main.cpp src\analyze.cpp src\camera.cpp src\palette.cpp src\wic_io.cpp src\picker.cpp src\body.cpp -o build\colorrec.exe -lole32 -lmf -lmfplat -lmfreadwrite -lmfuuid -lwindowscodecs -luuid -lshell32 -lgdi32 -luser32 -static
if errorlevel 1 (
    echo [ERROR] compile failed, see the messages above.
    exit /b 1
)

echo [2/2] self test...
build\colorrec.exe --help >nul 2>nul
if errorlevel 1 (
    echo [WARN] self test returned a non-zero code.
    echo        Compilation itself succeeded. This is usually a security policy
    echo        blocking newly built exe files - try running it manually:
    echo            build\colorrec.exe --help
)

echo.
echo Done:  build\colorrec.exe
echo Try:   build\colorrec.exe --image your_photo.jpg
echo Docs:  README.md
endlocal
