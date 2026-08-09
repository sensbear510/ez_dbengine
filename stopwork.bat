@echo off
:: ------------------------------------------------------------------------------------------
:: 直接帶入 Commit 訊息參數：
::  stopwork.bat "feat(cli): complete status bar alignment"
:: 不帶參數直接執行（會自動停下來問你輸入訊息）：
::  stopwork.bat 
::  執行後會顯示：請輸入 Commit 訊息 ( Commit Message ): ，輸入完按 Enter 即可自動完成剩下的流程。
:: ------------------------------------------------------------------------------------------
:: 切換至此批次檔所在的專案根目錄
::   表示 本 bat 所在的目錄 就是 project root 的意思
:: ------------------------------------------------------------------------------------------
cd /d "%~dp0"

echo ===================================================
echo  [Stop Work] 收工自動 Commit ^& Push 作業
echo ===================================================
echo.

:: 取得當前 Git 分支名稱
for /f "tokens=*" %%i in ('git branch --show-current') do set CURRENT_BRANCH=%%i

if "%CURRENT_BRANCH%"=="" (
    echo [Error] 無法取得當前 Git 分支，請確認是否位於 Git 專案目錄下。
    goto :end
)

:: 處理 Commit 訊息：有帶參數就用 %1，沒帶就提示使用者輸入
set COMMIT_MSG=%~1
if "%COMMIT_MSG%"=="" (
    set /p COMMIT_MSG="請輸入 Commit 訊息 ( Commit Message ): "
)

if "%COMMIT_MSG%"=="" (
    echo [Error] 未輸入 Commit 訊息，已取消收工作業。
    goto :end
)

echo.
echo [1/3] 加入所有變更檔案 (git add .) ...
git add .

echo.
echo [2/3] 提交本地變更 (git commit) ...
git commit -m "%COMMIT_MSG%"
if %ERRORLEVEL% neq 0 (
    echo [Notice] 沒有需要 Commit 的變更或提交失敗。
)

echo.
echo [3/3] 推送至 GitHub (git push origin %CURRENT_BRANCH%) ...
git push origin %CURRENT_BRANCH%

echo.
echo ===================================================
echo  收工成功！進度已同步至 GitHub [%CURRENT_BRANCH%]
echo ===================================================

:end