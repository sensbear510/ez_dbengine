#!/bin/bash
set -e

echo "[1/3] Setting up build directory for CLI (Linux/macOS)..."
mkdir -p build
cd build

echo "[2/3] Running CMake configuration..."
cmake -DCMAKE_BUILD_TYPE=Release ..

echo "[3/3] Compiling EZ-Shell CLI..."
make -j$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)

echo "-----------------------------------------------"
echo "Linux/macOS CLI Build Completed Successfully!"
cd ..