#!/bin/bash
# ez_dbengine macOS ARM64 build script using osxcross cross-toolchain
# Note: Builds in Linux local /tmp to bypass VMware/SMB shared folder file-lock issues.
set -e

# 1. Ensure osxcross toolchain is in PATH
if ! command -v arm64-apple-darwin22.4-clang &> /dev/null; then
    if [ -d "$HOME/osxcross/target/bin" ]; then
        export PATH="$HOME/osxcross/target/bin:$PATH"
    fi
fi

# 2. Check compiler availability
if ! command -v arm64-apple-darwin22.4-clang &> /dev/null; then
    echo "❌ Error: osxcross ARM64 compiler not found in PATH."
    echo "Please ensure osxcross is installed and PATH is configured properly."
    exit 1
fi

# Resolve absolute path of the project root
PROJ_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TMP_BUILD_DIR="/tmp/ez_dbengine_build_macos_arm64"

echo "====================================================="
echo "🍎 Starting macOS ARM64 Build via osxcross"
echo "📂 Project Source : $PROJ_ROOT"
echo "⚡ Build Cache Dir: $TMP_BUILD_DIR (Local Linux ext4)"
echo "====================================================="

# 3. Create clean build directory in /tmp (native Linux fs, no lock contention)
rm -rf "$TMP_BUILD_DIR"
mkdir -p "$TMP_BUILD_DIR"
cd "$TMP_BUILD_DIR"

# 4. Configure CMake (Point to project root, disable tests, compile core engine only)
echo "🚀 Configuring CMake for macOS ARM64 (Apple Silicon)..."
cmake "$PROJ_ROOT" \
    -DCMAKE_SYSTEM_NAME=Darwin \
    -DCMAKE_SYSTEM_PROCESSOR=arm64 \
    -DCMAKE_C_COMPILER=arm64-apple-darwin22.4-clang \
    -DCMAKE_CXX_COMPILER=arm64-apple-darwin22.4-clang++ \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTS=OFF

# 5. Parallel compilation for the core library target
echo "🔨 Compiling libez_dbengine.dylib from source/..."
cmake --build . --target ez_dbengine --config Release -j$(nproc)

# 6. Verify built artifact
DYLIB_BUILT="$TMP_BUILD_DIR/lib/libez_dbengine.dylib"
if [ ! -f "$DYLIB_BUILT" ]; then
    echo "❌ Build failed: $DYLIB_BUILT not found. Please inspect the build logs."
    exit 1
fi

echo "-----------------------------------------------------"
echo "🚀 ez_dbengine macOS ARM64 build successful!"
echo "📍 Compiled Library: $DYLIB_BUILT"
echo "-----------------------------------------------------"

# Return to project root directory for distribution
cd "$PROJ_ROOT"

echo "📦 Distributing libez_dbengine.dylib to macOS targets..."

# Define macOS artifact distribution directories
target_dirs=(
    # Primary binary distribution directory
    "bin/macos/arm64"

    # Multi-language FFI target directories
    "ffi/flutter/run_macos"
    "ffi/flutter/macos"
    "ffi/cpp/run_macos"
    "ffi/cs/run_macos"
    "ffi/node.js"
    "ffi/php"
    "ffi/python"
    "ffi/rust/run_macos"

    # DBU CLI
    "dbu/cli"
    "dbu/cli/build"

    # DBU GUI macOS
    "dbu/gui/macos"
    "dbu/gui/run_macos"

    # DBU Web
    "dbu/web"

    # Test directory
    "test"
)

CSV_FILE="$PROJ_ROOT/daily_2026-03-19.csv"

# Batch create directories and copy artifacts
for dir in "${target_dirs[@]}"; do
    mkdir -p "$PROJ_ROOT/$dir"
    cp -f "$DYLIB_BUILT" "$PROJ_ROOT/$dir/"
    if [ -f "$CSV_FILE" ]; then
        cp -f "$CSV_FILE" "$PROJ_ROOT/$dir/"
    fi
    echo "  -> Copied to: $dir/"
done

# Validate Mach-O binary architecture
echo "🔍 Validating Mach-O binary architecture:"
file "$PROJ_ROOT/bin/macos/arm64/libez_dbengine.dylib"

echo "-------------------------------------------------------------------"
echo "🎉 macOS ARM64 build & distribution completed successfully!"
echo "-------------------------------------------------------------------"