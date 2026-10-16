#!/bin/bash
set -e

echo "🚀 Compiling C test runners only (linking against existing libez_dbengine.so)..."

# Locate compiled .so (build_linux/lib takes precedence; fallback to system directory if needed)
LIB_DIR="build_linux/lib"

if [ ! -f "${LIB_DIR}/libez_dbengine.so" ]; then
    echo "❌ libez_dbengine.so not found in ${LIB_DIR}! Please build core library first."
    exit 1
fi

# 1. Compile ez_stress_master, outputting binary directly into test/
gcc -O2 test/ez_stress_master.c -I source \
    -L ${LIB_DIR} -lez_dbengine -lpthread -lm \
    -Wl,-rpath,'$ORIGIN/../build_linux/lib' \
    -o test/ez_stress_master

# 2. Compile test_quant, outputting binary directly into test/
gcc -O2 test/test_quant.c -I source \
    -L ${LIB_DIR} -lez_dbengine -lpthread -lm \
    -Wl,-rpath,'$ORIGIN/../build_linux/lib' \
    -o test/test_quant

echo "✅ Test binaries built directly in test/ without touching core!"