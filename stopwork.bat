@echo off
cd /d "%~dp0"

echo ===================================================
echo  [Stop Work] 收工自動 Commit ^& Push 作業
echo ===================================================
echo.

:: 取得當前 Git 分支名稱
for /f "tokens=*" %%i in ('git branch --show-current') do set "CURRENT_BRANCH=%%i"

if "%CURRENT_BRANCH%"=="" (
    echo [Error] 無法取得當前 Git 分支，請確認是否位於 Git 專案目錄下。
    goto :end
)

set "TEMP_COMMIT_FILE=%TEMP%\ez_commit_msg.txt"

:: 先寫入預設註解/預留提示
echo [Auto Commit] Auto saved on %date% %time% > "%TEMP_COMMIT_FILE%"

echo [Info] 正在開啟記事本... 請編輯 Commit 訊息後，按下 Ctrl+S 儲存並關閉記事本。
start /wait notepad "%TEMP_COMMIT_FILE%"

echo.
echo [1/3] 加入所有變更檔案 (git add .) ...
git add .

echo.
echo [2/3] 提交本地變更 (git commit) ...
git commit -F "%TEMP_COMMIT_FILE%"

if %ERRORLEVEL% neq 0 (
    echo.
    echo [Warning] Commit 失敗！請檢查是否有檔案被鎖定或無變更。
    if exist "%TEMP_COMMIT_FILE%" del /f /q "%TEMP_COMMIT_FILE%"
    goto :end
)

if exist "%TEMP_COMMIT_FILE%" del /f /q "%TEMP_COMMIT_FILE%"

echo.
echo [3/3] 推送至 GitHub (git push origin %CURRENT_BRANCH%) ...
git push origin %CURRENT_BRANCH%

echo.
echo ===================================================
echo  收工成功！進度已同步至 GitHub [%CURRENT_BRANCH%]
echo ===================================================

:end