@echo off
:: 1. 切換至專案目錄 (使用你確認的環境變數)
cd /d "%USERPROFILE%\work\ezdbengine\"

:: 2. 執行配置：強制將所有雜物產出在 build 資料夾
:: -S . 代表原始碼在當前目錄，-B build 代表建置目錄在 build
cmake -S . -B build

:: 3. (選填) 如果你希望登入就順便編譯出 DLL，可以解開下一行的註解
:: cmake --build build --config Debug

echo [EZ_DBENGINE] 專案配置已完成，中間產物已隔離至 build 目錄。
:: cd /d "%USERPROFILE%\"