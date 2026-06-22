@echo off
:: 切換至專案目錄 (使用你確認的環境變數)
cd /d "%USERPROFILE%\work\ez_dbengine\"

:: 檢查目錄是否存在，不存在才建立，確保零警告
if not exist build_win mkdir build_win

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

cd /d "%USERPROFILE%\work\ez_dbengine\"