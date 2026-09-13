@echo off
setlocal
cd /d "%~dp0"

if not exist build mkdir build

cmake -B build
if %ERRORLEVEL% NEQ 0 (
    echo ❌ Test CMake configuration failed!
    exit /b 1
)

echo 🚀 Building C Test Harness (Debug)...
cmake --build build --config Debug --clean-first

echo 🚀 Building C Test Harness (Release)...
cmake --build build --config Release --clean-first

if %ERRORLEVEL% EQU 0 (
    echo -----------------------------------------------
    echo ✨ C Test build successful!
    echo 📍 Executables located in: test\debug\ and test\release\
    echo -----------------------------------------------
) else (
    echo ❌ C Test build failed!
    exit /b 1
)