@echo off
:: 切換至專案目錄 (使用你確認的環境變數)
cd /d "%USERPROFILE%\work\ez_dbengine\"

:: 檢查目錄是否存在，不存在才建立，確保零警告
if not exist build_win mkdir build_win

:: 執行 CMake 專案生成配置（若未配置過或快取遺失，此步驟會自動產生 CMakeCache.txt 與 VS 專案檔）
cmake -B build_win -DBUILD_TESTS=ON

:: 執行配置：強制將所有雜物產出在 build_win 資料夾
cmake --build build_win --config Debug --clean-first

:: 檢查上一行指令（通常是 cmake --build 或 make）的執行結果
if %ERRORLEVEL% EQU 0 (
    echo -----------------------------------------------
    echo 🚀 ez_engine build debug mode successful!
    :: %CD% 是 Windows 中對應 $(pwd) 的環境變數
    echo 📍 Library location: %CD%\ez_engine.dll
    echo -----------------------------------------------
) else (
    echo ❌ Build failed. Please check the logs.
    :: 離開並傳回錯誤碼 1
    cd /d "%USERPROFILE%\work\ez_dbengine\"
    exit /b 1
)

echo.

:: Build release version 
cmake --build build_win --config Release --clean-first
:: 檢查上一行指令（通常是 cmake --build 或 make）的執行結果
if %ERRORLEVEL% EQU 0 (
    echo -----------------------------------------------
    echo 🚀 ez_engine build release mode successful!
    :: %CD% 是 Windows 中對應 $(pwd) 的環境變數
    echo 📍 Library location: %CD%\ez_engine.dll
    echo -----------------------------------------------
) else (
    echo ❌ Build failed. Please check the logs.
    :: 離開並傳回錯誤碼 1
    cd /d "%USERPROFILE%\work\ez_dbengine\"
    exit /b 1
)

echo.

:: 切換至 android 須要配合 NDK 位置 請注意
cd /d "%USERPROFILE%\work\ez_dbengine\build_android_arm64"
cmake --build . --clean-first

:: 檢查上一行指令（通常是 cmake --build 或 make）的執行結果
if %ERRORLEVEL% EQU 0 (
    echo -----------------------------------------------
    echo 🚀 ez_engine build android mode successful!
    :: %CD% 是 Windows 中對應 $(pwd) 的環境變數
    echo 📍 Library location: %CD%\ez_engine.so
    echo -----------------------------------------------
) else (
    echo ❌ Build failed. Please check the logs.
    :: 離開並傳回錯誤碼 1
    cd /d "%USERPROFILE%\work\ez_dbengine\"
    exit /b 1
)

echo.

:: 切換回專案根目錄
cd /d "%USERPROFILE%\work\ez_dbengine\"

:: =================================================================
:: 🧹 步驟 1: 遞迴刪除 ffi 目錄下所有的 .ebf 與 .edx 測試檔案
:: =================================================================
echo 🧹 Deleting old .ebf and .edx test files under .\ffi\ ...
if exist ffi (
    del /s /q /f "ffi\*.ebf" "ffi\*.edx" >nul 2>&1
)

:: =================================================================
:: 📦 步驟 2: 複製 DLL/LIB/SO 及 CSV 至所有 FFI 子目錄 (強制覆蓋 /Y)
:: =================================================================
echo 📦 Copying build artifacts and test data to FFI directories...

for %%D in (ffi\cpp ffi\cs ffi\node.js ffi\php ffi\python ffi\rust ffi\webassembly) do (
    if not exist "%%D" mkdir "%%D"
    if not exist "%%D\debug" mkdir "%%D\debug"
    if not exist "%%D\release" mkdir "%%D\release"
    :: 🟢 派發 Debug 資源
    if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "%%D\debug\" >nul
    if exist "build_win\lib\Debug\ez_dbengine.lib" copy /y "build_win\lib\Debug\ez_dbengine.lib" "%%D\debug\" >nul
    if exist "build_linux\lib\libez_dbengine.so"     copy /y "build_linux\lib\libez_dbengine.so"     "%%D\debug\" >nul
    if exist "daily_2026-03-19.csv"                 copy /y "daily_2026-03-19.csv"                 "%%D\debug\" >nul

    :: 🔴 派發 Release 資源
    if exist "build_win\bin\Release\ez_dbengine.dll" copy /y "build_win\bin\Release\ez_dbengine.dll" "%%D\release\" >nul
    if exist "build_win\lib\Release\ez_dbengine.lib" copy /y "build_win\lib\Release\ez_dbengine.lib" "%%D\release\" >nul
    if exist "build_linux\lib\libez_dbengine.so"     copy /y "build_linux\lib\libez_dbengine.so"     "%%D\release\" >nul
    if exist "daily_2026-03-19.csv"                 copy /y "daily_2026-03-19.csv"                 "%%D\release\" >nul
    :: 🟠 派發 Source 資源
    if exist "source\ez_engine.h"                 copy /y "source\ez_engine.h"                 "%%D\" >nul
    if exist "source\ez_relation_mgr.h"           copy /y "source\ez_relation_mgr.h"                 "%%D\" >nul
)
:: 🟤 派發 DBU 資源
if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "dbu\gui\windows" >nul
if exist "build_win\bin\Debug\ez_dbengine.dll" copy /y "build_win\bin\Debug\ez_dbengine.dll" "dbu\cli\" >nul
echo -----------------------------------------------
echo ✨ All files copied and overwrite completed!
echo -----------------------------------------------