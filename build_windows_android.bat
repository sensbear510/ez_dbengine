@echo off
setlocal
cd /d "%USERPROFILE%\work\ez_dbengine\"

if not exist build_win mkdir build_win

:: 配置 Windows 專案 (純核心，無 TEST 參數干擾)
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

:: Android NDK 建置
if exist "%USERPROFILE%\work\ez_dbengine\build_android_arm64" (
    cd /d "%USERPROFILE%\work\ez_dbengine\build_android_arm64"
    cmake --build . --target ez_dbengine --clean-first

    if %ERRORLEVEL% NEQ 0 (
        echo ❌ Android Build failed. Please check the logs.
        exit /b 1
    )
    echo -----------------------------------------------
    echo 🚀 ez_dbengine Android build successful!
    echo -----------------------------------------------
)

cd /d "%USERPROFILE%\work\ez_dbengine\"

:: =================================================================
:: 🧹 步驟 1: 遞迴刪除 ffi 目錄下所有的 .ebf 與 .edx 測試檔案
:: =================================================================
echo 🧹 Deleting old .ebf and .edx test files under .\ffi\ ...
if exist ffi (
    del /s /q /f "ffi\*.ebf" "ffi\*.edx" >nul 2>&1
)

:: =================================================================
:: 📦 步驟 2: 複製 DLL/LIB/SO 及 CSV 至所有 FFI 與 test 子目錄 (強制覆蓋 /Y)
:: =================================================================
echo 📦 Copying build artifacts and test data to FFI and test directories...

:: 派發至 test 目錄
if not exist "test\debug" mkdir "test\debug"
if not exist "test\release" mkdir "test\release"
if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "test\debug\" >nul
if exist "build_win\lib\Debug\ez_dbengine.lib" copy /y "build_win\lib\Debug\ez_dbengine.lib" "test\debug\" >nul
if exist "build_win\bin\Release\ez_dbengine.dll" copy /y "build_win\bin\Release\ez_dbengine.dll" "test\release\" >nul
if exist "build_win\lib\Release\ez_dbengine.lib" copy /y "build_win\lib\Release\ez_dbengine.lib" "test\release\" >nul
if exist "daily_2026-03-19.csv" copy /y "daily_2026-03-19.csv" "test\debug\" >nul
if exist "daily_2026-03-19.csv" copy /y "daily_2026-03-19.csv" "test\release\" >nul

:: 派發至各 FFI 目錄
for %%D in (ffi\cpp ffi\cs ffi\node.js ffi\php ffi\python ffi\rust ffi\webassembly) do (
    if not exist "%%D" mkdir "%%D"
    if not exist "%%D\debug" mkdir "%%D\debug"
    if not exist "%%D\release" mkdir "%%D\release"
    if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "%%D\debug\" >nul
    if exist "build_win\lib\Debug\ez_dbengine.lib" copy /y "build_win\lib\Debug\ez_dbengine.lib" "%%D\debug\" >nul
    if exist "build_linux\lib\libez_dbengine.so"     copy /y "build_linux\lib\libez_dbengine.so"     "%%D\debug\" >nul
    if exist "daily_2026-03-19.csv"                 copy /y "daily_2026-03-19.csv"                 "%%D\debug\" >nul

    if exist "build_win\bin\Release\ez_dbengine.dll" copy /y "build_win\bin\Release\ez_dbengine.dll" "%%D\release\" >nul
    if exist "build_win\lib\Release\ez_dbengine.lib" copy /y "build_win\lib\Release\ez_dbengine.lib" "%%D\release\" >nul
    if exist "build_linux\lib\libez_dbengine.so"     copy /y "build_linux\lib\libez_dbengine.so"     "%%D\release\" >nul
    if exist "daily_2026-03-19.csv"                 copy /y "daily_2026-03-19.csv"                 "%%D\release\" >nul

    if exist "source\ez_engine.h"                 copy /y "source\ez_engine.h"                 "%%D\" >nul
    if exist "source\ez_relation_mgr.h"           copy /y "source\ez_relation_mgr.h"           "%%D\" >nul
)

:: 派發 DBU 資源
if exist "build_win\bin\Debug\ez_dbengine.dll" (
    if not exist "dbu\gui\windows" mkdir "dbu\gui\windows"
    if not exist "dbu\cli" mkdir "dbu\cli"
    copy /y "build_win\bin\Debug\ez_dbengine.dll" "dbu\gui\windows\" >nul
    copy /y "build_win\bin\Debug\ez_dbengine.dll" "dbu\cli\" >nul
)

echo -----------------------------------------------
echo ✨ Core build and artifact deployment completed!
echo -----------------------------------------------