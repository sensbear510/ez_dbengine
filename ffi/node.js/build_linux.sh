#!/usr/bin/env bash
set -e

echo "===================================================="
echo "[*] Setting up Node.js FFI Environment (Linux)"
echo "===================================================="

NODE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$NODE_DIR/../.."

# 1. 確保 libez_dbengine.so 就位在當前目錄
SO_TARGET="$NODE_DIR/libez_dbengine.so"
SO_SOURCE="$ROOT_DIR/build_linux/lib/libez_dbengine.so"

if [ -f "$SO_SOURCE" ]; then
    echo "[*] Updating libez_dbengine.so from build output..."
    cp -f "$SO_SOURCE" "$SO_TARGET"
elif [ ! -f "$SO_TARGET" ]; then
    echo "❌ [Error] libez_dbengine.so not found!"
    echo "👉 Please run './build_linux.sh' at project root first."
    exit 1
fi
echo "✅ [OK] Dynamic library verified: $SO_TARGET"

# 2. 複製測試資料至當前目錄
if [ -f "$ROOT_DIR/daily_2026-03-19.csv" ]; then
    cp -f "$ROOT_DIR/daily_2026-03-19.csv" "$NODE_DIR/"
fi

# 3. 確保 Linux 專屬的 node_modules 獨立存在（完全不碰專案目錄下的 node_modules）
LINUX_STORE="$HOME/.linux_node_modules"
if [ ! -d "$LINUX_STORE/node_modules/koffi" ]; then
    echo "[*] Installing Linux native koffi into $LINUX_STORE..."
    mkdir -p "$LINUX_STORE"
    (cd "$LINUX_STORE" && npm install koffi --silent)
fi

echo "===================================================="
echo "🚀 Executing ez_stress_master (Linux Native)..."
echo "===================================================="

cd "$NODE_DIR"

# 透過 NODE_PATH 指向 Linux 原生庫，雙邊檔案完全不打架、互不重命名
export NODE_PATH="$LINUX_STORE/node_modules"
node ez_stress_master.js