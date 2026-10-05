@echo off
setlocal enabledelayedexpansion

echo ====================================================
echo [*] Setting up Node.js FFI Environment (Windows)
echo ====================================================

set NODE_DIR=%~dp0
set ROOT_DIR=%NODE_DIR%..\..\

:: 1. 確保 ez_dbengine.dll 就位
if not exist "%RUN_WIN%\ez_dbengine.dll" (
    if exist "%ROOT_DIR%build_win\bin\Release\ez_dbengine.dll" (
        copy /Y "%ROOT_DIR%build_win\bin\Release\ez_dbengine.dll" "%NODE_DIR%\"
    ) else if exist "%ROOT_DIR%build_win\bin\ez_dbengine.dll" (
        copy /Y "%ROOT_DIR%build_win\bin\ez_dbengine.dll" "%NODE_DIR%\"
    ) else (
        echo ❌ [Error] ez_dbengine.dll not found!
        echo 👉 Please run build_windows.bat at project root first.
        exit /b 1
    )
)
echo ✅ [OK] Dynamic library verified.

:: 3. 檢查並安裝依賴（僅在 node_modules 不存在時執行）
if not exist "%NODE_DIR%\node_modules" (
    echo [*] node_modules not found, installing npm dependencies...
    cd /d "%NODE_DIR%"
    call npm install
    if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
) else (
    echo [OK] Dependencies already installed, skipping npm install.
)

echo ====================================================
echo 🎉 Node.js Environment Ready!
echo 👉 Run with: cd "%NODE_DIR%" \^&\^& node ez_stress_master.js
echo ====================================================
cd /d "%NODE_DIR%"
node ez_stress_master.js