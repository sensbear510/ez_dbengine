#!/usr/bin/env bash
set -e

echo "===================================================="
echo "[*] Setting up Node.js FFI Environment (Linux)"
echo "===================================================="

NODE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$NODE_DIR/../.."
RUN_LINUX="$NODE_DIR/run_linux"

mkdir -p "$RUN_LINUX"

# 1. 確保 libez_dbengine.so 就位
SO_TARGET="$RUN_LINUX/libez_dbengine.so"
if [ ! -f "$SO_TARGET" ]; then
    SO_SOURCE="$ROOT_DIR/build_linux/lib/libez_dbengine.so"
    if [ -f "$SO_SOURCE" ]; then
        echo "[*] Copying libez_dbengine.so from $SO_SOURCE..."
        cp -f "$SO_SOURCE" "$RUN_LINUX/"
    else
        echo "❌ [Error] libez_dbengine.so not found!"
        echo "👉 Please run './build_linux.sh' at project root first."
        exit 1
    fi
fi
echo "✅ [OK] Dynamic library verified: $SO_TARGET"

# 同步一份至當前目錄方便直接在根層執行
cp -f "$SO_TARGET" "$NODE_DIR/" 2>/dev/null || true

# 2. 複製測試資料
if [ -f "$ROOT_DIR/daily_2026-03-19.csv" ]; then
    cp -f "$ROOT_DIR/daily_2026-03-19.csv" "$NODE_DIR/"
    cp -f "$ROOT_DIR/daily_2026-03-19.csv" "$RUN_LINUX/"
fi

# 3. 安裝固定依賴
echo "[*] Installing npm dependencies..."
cd "$NODE_DIR"
npm install

echo "===================================================="
echo "🎉 Node.js Environment Ready!"
echo "👉 Run with: cd $NODE_DIR && node ez_stress_master.js"
echo "===================================================="