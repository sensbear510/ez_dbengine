@echo off
setlocal

:: Retrieve a safe date format directly via built-in PowerShell (e.g., 260808)
for /f "delims=" %%i in ('powershell -NoProfile -Command "Get-Date -Format yyMMdd"') do set "DATE_STR=%%i"

:: Set target directory and backup destination path
set "TARGET_DIR=C:\Users\user\work\ez_dbengine"
set "BACKUP_DIR=W:\ez_dbengine_bak\"

:: Get the directory name (ez_dbengine)
for %%I in ("%TARGET_DIR%") do set "DIR_NAME=%%~nxI"

:: Ensure the backup directory exists
if not exist "%BACKUP_DIR%" mkdir "%BACKUP_DIR%"

:: Execute 7-Zip compression
"C:\Program Files\7-Zip\7z.exe" a "%BACKUP_DIR%%DIR_NAME%_%DATE_STR%.7z" "%TARGET_DIR%\*"

endlocal