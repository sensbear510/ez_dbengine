@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

if not exist build_win mkdir build_win

:: Configure Windows project (core only)
cmake -B build_win

echo 🚀 Building Core Library (Windows)...
cmake --build build_win --config Debug --target ez_dbengine --clean-first
cmake --build build_win --config Release --target ez_dbengine --clean-first

if %ERRORLEVEL% NEQ 0 (
    echo ❌ Windows Build failed. Please check the logs.
    exit /b 1
)

echo -----------------------------------------------
echo 🚀 ez_dbengine Windows build successful!
echo -----------------------------------------------
echo.

:: Android NDK build
if exist "build_android_arm64" (
    cd /d "build_android_arm64"
    cmake --build . --target ez_dbengine --clean-first

    if %ERRORLEVEL% NEQ 0 (
        echo ❌ Android Build failed. Please check the logs.
        exit /b 1
    )
    echo -----------------------------------------------
    echo 🚀 ez_dbengine Android build successful!
    echo -----------------------------------------------
    cd /d "%~dp0"
)

:: =================================================================
:: 🧹 Step 1: Recursively delete all .ebf and .edx test files under ffi directory
:: =================================================================
echo 🧹 Deleting old .ebf and .edx test files under .\ffi\ ...
if exist ffi (
    del /s /q /f "ffi\*.ebf" "ffi\*.edx" >nul 2>&1
)

:: =================================================================
:: 📦 Step 2: Copy DLL/LIB/SO and CSV to all FFI and test subdirectories (force overwrite /Y)
:: =================================================================
echo 📦 Copying build artifacts and test data to FFI and test directories...

:: Distribute to test directory
if not exist "test\debug" mkdir "test\debug"
if not exist "test\release" mkdir "test\release"
if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "test\debug\" >nul
if exist "build_win\lib\Debug\ez_dbengine.lib" copy /y "build_win\lib\Debug\ez_dbengine.lib" "test\debug\" >nul
if exist "build_win\bin\Release\ez_dbengine.dll" copy /y "build_win\bin\Release\ez_dbengine.dll" "test\release\" >nul
if exist "build_win\lib\Release\ez_dbengine.lib" copy /y "build_win\lib\Release\ez_dbengine.lib" "test\release\" >nul
if exist "daily_2026-03-19.csv" copy /y "daily_2026-03-19.csv" "test\debug\" >nul
if exist "daily_2026-03-19.csv" copy /y "daily_2026-03-19.csv" "test\release\" >nul

:: Distribute to each FFI directory (quote-wrapped paths, safely stripped with %%~D for concatenation)
for %%D in (
    "ffi\cpp\run_win"
    "ffi\cs\run_win"
    "ffi\node.js\"
    "ffi\php"
    "ffi\python"
    "ffi\rust\run_win"
    "ffi\flutter\run_win"
    "ffi\flutter\test\ez_stress_app\build\windows\x64\runner"
    "dbu\gui\run_win"
    "dbu\cli"
    "dbu\web"
    "test"    
) do (
    if not exist "%%~D" mkdir "%%~D"

    if exist "build_win\bin\Release\ez_dbengine.dll" copy /y "build_win\bin\Release\ez_dbengine.dll" "%%~D\" >nul
    if exist "build_win\lib\Release\ez_dbengine.lib" copy /y "build_win\lib\Release\ez_dbengine.lib" "%%~D\" >nul    
    if exist "daily_2026-03-19.csv"                 copy /y "daily_2026-03-19.csv"                 "%%~D\" >nul
)

:: Distribute Android resources
if exist "build_android_arm64\lib\libez_dbengine.so" (
    if not exist "dbu\gui\android" mkdir "dbu\gui\android"
    if not exist "dbu\gui\run_android" mkdir "dbu\gui\run_android"
    if not exist "dbu\gui\android\app\src\main\jniLibs\arm64-v8a" mkdir "dbu\gui\android\app\src\main\jniLibs\arm64-v8a"
    if not exist "ffi\flutter\run_android" mkdir "ffi\flutter\run_android"

    copy /y "build_android_arm64\lib\libez_dbengine.so" "dbu\gui\run_android\" >nul
    copy /y "build_android_arm64\lib\libez_dbengine.so" "dbu\gui\android\app\src\main\jniLibs\arm64-v8a\" >nul
    copy /y "build_android_arm64\lib\libez_dbengine.so" "ffi\flutter\run_android\" >nul
)

echo -----------------------------------------------
echo ✨ Core build and artifact deployment completed!
echo -----------------------------------------------