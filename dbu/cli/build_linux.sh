#!/bin/bash
set -e

BUILD_DIR="build_linux"

echo "[1/3] Setting up build directory for CLI (Linux/macOS)..."
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

echo "[2/3] Running CMake configuration with Ninja..."
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release ..

echo "[3/3] Compiling EZ-Shell CLI..."
ninja

echo "-----------------------------------------------"
echo "Linux/macOS CLI Build Completed Successfully!"

cd ..

# 若 CMakeLists.txt 未指定集中輸出路徑，保留搬移邏輯
mv -f "$BUILD_DIR/ez_shell" . 2>/dev/null || true
mv -f "$BUILD_DIR/ez_test_agent" . 2>/dev/null || true

echo "✨ Moved binaries to $(pwd)"