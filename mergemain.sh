#!/usr/bin/env bash

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo "==================================================="
echo " [Merge Main] 將當前分支合併至 main 並同步遠端"
echo "==================================================="
echo ""

# 1. 取得當前 Git 分支名稱
SOURCE_BRANCH="$(git branch --show-current)"

if [ -z "$SOURCE_BRANCH" ]; then
    echo "[Error] 無法取得當前 Git 分支，請確認是否位於 Git 專案目錄下。" >&2
    exit 1
fi

if [ "$SOURCE_BRANCH" = "main" ]; then
    echo "[Notice] 當前已經在 main 分支，無需執行合併作業。"
    exit 0
fi

echo "[1/5] 識別當前開發分支為: [${SOURCE_BRANCH}]"
echo ""

echo "[2/5] 切換至 main 分支 (git checkout main) ..."
if ! git checkout main; then
    echo "[Error] 切換至 main 分支失敗，請檢查工作區是否有未提交的變更。" >&2
    exit 1
fi

echo ""
echo "[3/5] 拉取遠端 main 最新程式碼 (git pull origin main) ..."
git pull origin main

echo ""
echo "[4/5] 將 [${SOURCE_BRANCH}] 合併至 main (git merge ${SOURCE_BRANCH}) ..."
if ! git merge "${SOURCE_BRANCH}"; then
    echo ""
    echo "[Error] 合併時發生衝突 (Merge Conflict)！" >&2
    echo "請手動解完衝突後提交，或執行 git merge --abort 取消合併。" >&2
    exit 1
fi

echo ""
echo "[5/5] 推送最新 main 至 GitHub (git push origin main) ..."
git push origin main

echo ""
echo "[Clean] 自動切回原本的開發分支 [${SOURCE_BRANCH}] ..."
git checkout "${SOURCE_BRANCH}"

echo ""
echo "==================================================="
echo " 合併成功！已將 [${SOURCE_BRANCH}] 順利合併並推送至 main"
echo "==================================================="