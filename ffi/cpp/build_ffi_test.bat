@echo off
setlocal
cd /d "%~dp0"

if not exist build mkdir build

cmake -B build
if %ERRORLEVEL% NEQ 0 (
    echo ❌ C++ FFI CMake configuration failed!
    exit /b 1
)

echo 🚀 Building C++ FFI Stress Test (Debug)...
cmake --build build --config Debug --clean-first

echo 🚀 Building C++ FFI Stress Test (Release)...
cmake --build build --config Release --clean-first

if %ERRORLEVEL% EQU 0 (
    echo -----------------------------------------------
    echo ✨ C++ FFI Test build successful!
    echo 📍 Executable located in: ffi\cpp\debug\ and ffi\cpp\release\
    echo -----------------------------------------------
) else (
    echo ❌ C++ FFI Test build failed!
    exit /b 1
)