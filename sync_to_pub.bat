@echo off
setlocal enabledelayedexpansion

REM ==============================================================================
REM  ez_dbengine -> ez_dbengine_pub Build Artifacts Synchronization Script
REM  Matches destination directory structure and copies updated files from source.
REM  Protects .git repository and publish-specific configuration files.
REM ==============================================================================

set "SRC_DIR=C:\Users\user\work\ez_dbengine"
set "DST_DIR=C:\Users\user\work\ez_dbengine_pub"

echo ============================================================
echo [INFO] Verifying workspace paths...
echo ============================================================

if not exist "%SRC_DIR%" (
    echo [ERROR] Source directory does not exist: %SRC_DIR%
    pause
    exit /b 1
)

if not exist "%DST_DIR%" (
    echo [ERROR] Destination directory does not exist: %DST_DIR%
    pause
    exit /b 1
)

echo [INFO] Source:      %SRC_DIR%
echo [INFO] Destination: %DST_DIR%
echo ------------------------------------------------------------
echo [INFO] Synchronizing matching output files...
echo ------------------------------------------------------------

set "COPY_COUNT=0"
set "SKIP_COUNT=0"

REM Traverse all files in destination directory recursively
for /R "%DST_DIR%" %%F in (*) do (
    set "DST_FILE=%%F"
    set "REL_PATH=!DST_FILE:%DST_DIR%\=!"

    REM Exclude .git directory and log output files
    echo !REL_PATH! | findstr /I /B ".git\" >nul
    if errorlevel 1 (
        if /I not "!REL_PATH!"=="output.log" (
            set "SRC_FILE=%SRC_DIR%\!REL_PATH!"

            if exist "!SRC_FILE!" (
                echo [SYNC] !REL_PATH!
                copy /Y "!SRC_FILE!" "!DST_FILE!" >nul
                set /a COPY_COUNT+=1
            ) else (
                set /a SKIP_COUNT+=1
            )
        )
    )
)

echo ------------------------------------------------------------
echo [INFO] Synchronization completed successfully.
echo [INFO] Files updated: %COPY_COUNT%
echo [INFO] Files untouched (no source counterpart): %SKIP_COUNT%
echo ============================================================

pause
endlocal