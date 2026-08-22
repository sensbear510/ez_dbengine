@echo off

:: 切換至此批次檔所在的專案根目錄
cd /d "%~dp0"

:: 帶指定分支名稱（當要切換其他分支時）：
::  startwork.bat main
:: 不帶參數（自動套用預設的 feat/ffi-dbu-dev）：
::  startwork.bat
:: 設定分支名稱：有傳參數就用 %1，沒傳就使用預設分支

set BRANCH=%1
if "%BRANCH%"=="" set BRANCH=feat/ffi-dbu-dev

echo ===================================================
echo  [Start Work] 開工同步作業：[%BRANCH%]
echo ===================================================
echo.

echo [1/3] 切換至分支 %BRANCH% ...
git checkout %BRANCH%
if %ERRORLEVEL% neq 0 (
    echo [Error] 切換分支失敗，請確認分支名稱。
    goto :end
)

echo.
echo [2/3] 拉取遠端最新程式碼 (git pull origin %BRANCH%) ...
git pull origin %BRANCH%

echo.
echo [3/3] 檢查工作區狀態 (git status) ...
git status

echo.
echo ===================================================
echo  準備完成，祝今天開發順利！
echo ===================================================

:end