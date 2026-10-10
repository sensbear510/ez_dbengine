#!/bin/bash
set -e

echo "[*] Setting up Node.js FFI Environment (Project Linux Store)"

# 1. 取得專案根目錄的絕對路徑 (從 ffi/node.js 往上兩層)
PROJECT_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
LINUX_STORE="$PROJECT_ROOT/.linux_node_modules"

mkdir -p "$LINUX_STORE"

# 2. 若專屬目錄下還沒有 Linux 版的 koffi，進行安裝
if [ ! -d "$LINUX_STORE/node_modules/koffi" ]; then
    echo "[*] Installing Linux-native Koffi into $LINUX_STORE..."
    cp package.json "$LINUX_STORE/"
    (cd "$LINUX_STORE" && npm install)
fi

# 3. 確保當前目錄下使用的是指到專案 .linux_node_modules 的軟連結
#    如果原本是不小心裝的實體 node_modules (例如 Windows 版)，直接替換掉
if [ -L "node_modules" ]; then
    ln -sfn "$LINUX_STORE/node_modules" node_modules
elif [ -d "node_modules" ]; then
    echo "[!] Existing physical node_modules found. Replacing with symlink to project .linux_node_modules..."
    rm -rf node_modules package-lock.json
    ln -s "$LINUX_STORE/node_modules" node_modules
else
    ln -s "$LINUX_STORE/node_modules" node_modules
fi

# 4. 嚴格查核 libez_dbengine.so 是否存在於當前目錄 (由 root build_linux.sh 統一派發，禁止本地 copy)
SO_FILE="./libez_dbengine.so"
if [ ! -f "$SO_FILE" ]; then
    echo "❌ Error: '$SO_FILE' not found in current directory!"
    echo "💡 Please run './build_linux.sh' from the project root first to compile and distribute the latest library."
    exit 1
fi
echo "[OK] Dynamic library verified: $SO_FILE"

# 5. 設定 NODE_PATH 確保 runtime 能順利載入
export NODE_PATH="$LINUX_STORE/node_modules"

# 6. 執行測試
echo "🚀 Executing ez_stress_master (Node.js Native via Koffi)..."
node ez_stress_master.js