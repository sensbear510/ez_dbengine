@echo off
setlocal enabledelayedexpansion

:: Retrieve input argument; defaults to Release if not provided

set "CONFIG_TYPE="
if "%~1"=="" (
    set "CONFIG_TYPE=Release"
) else if /i "%~1"=="release" (
    set "CONFIG_TYPE=Release"
) else if /i "%~1"=="debug" (
    set "CONFIG_TYPE=Debug"
) else (
    echo [ERROR] Invalid configuration: "%~1"
    echo Usage: %~nx0 [release^|debug]
    exit /b 1
)

echo ==============================================================================
echo [ez_engine] Building Windows Tests (%CONFIG_TYPE% x64)
echo ==============================================================================

:: 1. Ensure building within build_win directory
if not exist "build_win" mkdir build_win
cd build_win

:: Check for cache platform mismatch; clear cache if existing cache is not configured for x64
if exist "CMakeCache.txt" (
    findstr /C:"CMAKE_GENERATOR_PLATFORM:INTERNAL=x64" CMakeCache.txt >nul 2>&1
    if !ERRORLEVEL! NEQ 0 (
        echo [*] Detected architecture mismatch in CMakeCache.txt, cleaning cache ...
        del /f /q CMakeCache.txt 2>nul
        if exist "CMakeFiles" rd /s /q CMakeFiles
    )
)

:: 2. Configure CMake
echo [*] Configuring CMake ...
cmake .. -G "Visual Studio 17 2022" -A x64
if !ERRORLEVEL! NEQ 0 (
    echo [ERROR] CMake configuration failed!
    cd ..
    exit /b !ERRORLEVEL!
)

:: 3. Build core library
echo [*] Building ez_dbengine (%CONFIG_TYPE%) ...
cmake --build . --config %CONFIG_TYPE% --target ez_dbengine
if !ERRORLEVEL! NEQ 0 (
    echo [ERROR] Core library compilation failed!
    cd ..
    exit /b !ERRORLEVEL!
)

:: 4. Build test targets
echo [*] Building test targets (%CONFIG_TYPE%) ...
cmake --build . --config %CONFIG_TYPE% --target ez_stress_master test_quant
if !ERRORLEVEL! NEQ 0 (
    echo [ERROR] Test compilation failed!
    cd ..
    exit /b !ERRORLEVEL!
)

cd ..

:: Set corresponding output path for display
set "OUT_DIR=release"
if /i "%CONFIG_TYPE%"=="Debug" set "OUT_DIR=debug"

echo ==============================================================================
echo [SUCCESS] Build finished!
echo Binaries located in:
echo   - test\%OUT_DIR%\ez_stress_master.exe
echo   - test\%OUT_DIR%\test_quant.exe
echo ==============================================================================

endlocal