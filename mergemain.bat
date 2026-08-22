@echo off
:: 切換至此批次檔所在的專案根目錄
cd /d "%~dp0"

echo ===================================================
echo  [Merge Main] 將當前分支合併至 main 並同步遠端
echo ===================================================
echo.

:: 1. 取得當前 Git 分支名稱
for /f "tokens=*" %%i in ('git branch --show-current') do set SOURCE_BRANCH=%%i

if "%SOURCE_BRANCH%"=="" (
    echo [Error] 無法取得當前 Git 分支，請確認是否位於 Git 專案目錄下。
    goto :end
)

if "%SOURCE_BRANCH%"=="main" (
    echo [Notice] 當前已經在 main 分支，無需執行合併作業。
    goto :end
)

echo [1/5] 識別當前開發分支為: [%SOURCE_BRANCH%]
echo.

echo [2/5] 切換至 main 分支 (git checkout main) ...
git checkout main
if %ERRORLEVEL% neq 0 (
    echo [Error] 切換至 main 分支失敗，請檢查工作區是否有未提交的變更。
    goto :end
)

echo.
echo [3/5] 拉取遠端 main 最新程式碼 (git pull origin main) ...
git pull origin main

echo.
echo [4/5] 將 [%SOURCE_BRANCH%] 合併至 main (git merge %SOURCE_BRANCH%) ...
git merge %SOURCE_BRANCH%
if %ERRORLEVEL% neq 0 (
    echo.
    echo [Error] 合併時發生衝突 (Merge Conflict)！
    echo 請手動解完衝突後提交，或執行 git merge --abort 取消合併。
    goto :end
)

echo.
echo [5/5] 推送最新 main 至 GitHub (git push origin main) ...
git push origin main

echo.
echo [Clean] 自動切回原本的開發分支 [%SOURCE_BRANCH%] ...
git checkout %SOURCE_BRANCH%

echo.
echo ===================================================
echo  合併成功！已將 [%SOURCE_BRANCH%] 順利合併並推送至 main
echo ===================================================

:end