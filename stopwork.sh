#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo "==================================================="
echo " [Stop Work] 收工自動 Commit & Push 作業"
echo "==================================================="
echo ""

# 取得當前 Git 分支名稱
CURRENT_BRANCH="$(git branch --show-current)"

if [ -z "$CURRENT_BRANCH" ]; then
    echo "[Error] 無法取得當前 Git 分支，請確認是否位於 Git 專案目錄下。" >&2
    exit 1
fi

TEMP_COMMIT_FILE="/tmp/ez_commit_msg.txt"

# 寫入預設註解/提示
echo "[Auto Commit] Auto saved on $(date '+%Y-%m-%d %H:%M:%S')" > "$TEMP_COMMIT_FILE"

# 優先使用系統編輯器 (nano / vim / $EDITOR)
EDITOR_CMD="${EDITOR:-nano}"
echo "[Info] 正在開啟編輯器 (${EDITOR_CMD})... 請編輯 Commit 訊息後儲存並關閉。"
$EDITOR_CMD "$TEMP_COMMIT_FILE"

echo ""
echo "[1/3] 加入所有變更檔案 (git add .) ..."
git add .

echo ""
echo "[2/3] 提交本地變更 (git commit) ..."
if ! git commit -F "$TEMP_COMMIT_FILE"; then
    echo ""
    echo "[Warning] Commit 失敗！請檢查是否有檔案衝突或無任何變更。" >&2
    rm -f "$TEMP_COMMIT_FILE"
    exit 1
fi

rm -f "$TEMP_COMMIT_FILE"

echo ""
echo "[3/3] 推送至 GitHub (git push origin ${CURRENT_BRANCH}) ..."
git push origin "$CURRENT_BRANCH"

echo ""
echo "==================================================="
echo " 收工成功！進度已同步至 GitHub [${CURRENT_BRANCH}]"
echo "==================================================="