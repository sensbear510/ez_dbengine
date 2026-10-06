#!/usr/bin/env bash
set -e

echo "===================================================="
echo "[*] Building C++ FFI Targets for Linux"
echo "===================================================="

CPP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$CPP_DIR/../.."
RUN_LINUX="$CPP_DIR/run_linux"

mkdir -p "$RUN_LINUX"

# 1. 檢查並獲取 libez_dbengine.so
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

# 2. 複製測試資料
if [ -f "$ROOT_DIR/daily_2026-03-19.csv" ]; then
    cp -f "$ROOT_DIR/daily_2026-03-19.csv" "$RUN_LINUX/"
elif [ -f "$CPP_DIR/daily_2026-03-19.csv" ]; then
    cp -f "$CPP_DIR/daily_2026-03-19.csv" "$RUN_LINUX/"
fi

# 3. 呼叫 CMake 建置測試二進位檔
echo "[*] Compiling C++ binaries..."
mkdir -p "$CPP_DIR/build"
cd "$CPP_DIR/build"
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release

echo "===================================================="
echo "🎉 Linux C++ Build Complete!"
echo "📍 Output directory: $RUN_LINUX"
echo "👉 Run with: cd $RUN_LINUX && ./ez_stress_master"
echo "===================================================="