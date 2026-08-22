@echo off
setlocal

:: 透過內建的 powershell 直接取得安全日期格式 (例如: 260808)
for /f "delims=" %%i in ('powershell -NoProfile -Command "Get-Date -Format yyMMdd"') do set "DATE_STR=%%i"

:: 設定目標目錄與備份存放路徑
set "TARGET_DIR=C:\Users\user\work\ez_dbengine"
set "BACKUP_DIR=W:\ez_dbengine_bak\"

:: 取得目錄的名稱 (ez_dbengine)
for %%I in ("%TARGET_DIR%") do set "DIR_NAME=%%~nxI"

:: 確保備份資料夾存在
if not exist "%BACKUP_DIR%" mkdir "%BACKUP_DIR%"

:: 執行 7-Zip 壓縮
"C:\Program Files\7-Zip\7z.exe" a "%BACKUP_DIR%%DIR_NAME%_%DATE_STR%.7z" "%TARGET_DIR%\*"

endlocal