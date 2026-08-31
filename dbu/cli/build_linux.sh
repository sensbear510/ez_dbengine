#!/bin/bash
set -e

echo "[1/3] Setting up build directory for CLI (Linux/macOS)..."
# 若偵測到殘留的跨平台 CMakeCache 則先行清除
if [ -f "build/CMakeCache.txt" ]; then
    rm -rf build
fi
mkdir -p build
cd build

echo "[2/3] Running CMake configuration..."
cmake -DCMAKE_BUILD_TYPE=Release ..

echo "[3/3] Compiling EZ-Shell CLI..."
make -j$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)

echo "-----------------------------------------------"
echo "Linux/macOS CLI Build Completed Successfully!"

cd ..

mv -f build/ez_shell . 2>/dev/null || true
mv -f build/ez_test_agent . 2>/dev/null || true

echo "✨ Moved binaries to $(pwd)"