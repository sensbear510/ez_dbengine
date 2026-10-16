#!/usr/bin/env bash
set -e

# 切換至腳本所在目錄
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# 取得指定分支名稱，若未傳入參數則使用預設分支
BRANCH="${1:-feat/ffi-dbu-dev}"

echo "==================================================="
echo " [Start Work] 開工同步作業：[${BRANCH}]"
echo "==================================================="
echo ""

echo "[1/3] 切換至分支 ${BRANCH} ..."
if ! git checkout "${BRANCH}"; then
    echo "[Error] 切換分支失敗，請確認分支名稱。" >&2
    exit 1
fi

echo ""
echo "[2/3] 拉取遠端最新程式碼 (git pull origin ${BRANCH}) ..."
git pull origin "${BRANCH}"

echo ""
echo "[3/3] 檢查工作區狀態 (git status) ..."
git status

echo ""
echo "==================================================="
echo " 準備完成，祝今天開發順利！"
echo "==================================================="