#!/bin/bash
# ez_dbengine Linux build script with physical alignment (High-speed Ninja build)
set -e

# 1. Create and navigate to the build directory
mkdir -p build_linux
cd build_linux

# 2. Run CMake targeting the Ninja generator
# Using Ninja avoids SMB/NFS cross-host clock skew warnings
cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=OFF

# 3. Parallel compilation
ninja -j$(nproc)

# 4. Check build status
if [ $? -eq 0 ]; then
    echo "-----------------------------------------------------"
    echo "🚀 ez_engine build successful!"
    echo "📍 Library location: $(pwd)/lib/libez_dbengine.so"
    echo "-----------------------------------------------------"
else
    echo "❌ Build failed. Please check the logs."
    exit 1
fi

# Return to project root directory for artifact distribution
cd ..

SO_FILE="./build_linux/lib/libez_dbengine.so"

if [ -f "$SO_FILE" ]; then
    echo "📦 Distributing libez_dbengine.so to Linux targets..."

    # Define Linux target distribution directories (FFI, DBU CLI, DBU GUI run_linux)
    target_dirs=(
        # FFI directories for various languages
        "ffi/flutter/run_linux"
        "ffi/cpp/run_linux"
        "ffi/cs/run_linux"
        "ffi/node.js"
        "ffi/php"
        "ffi/python"
        "ffi/rust/run_linux"        

        # DBU CLI directories
        "dbu/cli"
        "dbu/cli/build"

        # DBU GUI Linux directories
        "dbu/gui/linux"
        "dbu/gui/run_linux"        

        # DBU WEB directory
        "dbu/web"

        # TEST directory
        "test"
    )

    CSV_FILE="./daily_2026-03-19.csv"

    # Batch create directories and copy files
    for dir in "${target_dirs[@]}"; do
        mkdir -p "$dir"
        cp -f "$SO_FILE" "$dir/"
        echo "  -> Copied to: $dir/"
        [ -f "$CSV_FILE" ] && cp -f "$CSV_FILE" "$dir/"
        echo "  -> Copied .so and CSV to: $dir/"        
    done

    # System-level shared directory (/usr/local/lib) installation
    if [ -w "/usr/local/lib" ]; then
        # Add --remove-destination to avoid 'same file' errors when destination is a symlink
        cp -f --remove-destination "$SO_FILE" "/usr/local/lib/"
        ldconfig 2>/dev/null || true
        echo "  -> Installed to: /usr/local/lib/"
    else
        echo "🔐 Installing to /usr/local/lib requires sudo privileges..."
        if sudo cp -f --remove-destination "$SO_FILE" "/usr/local/lib/"; then
            sudo ldconfig
            echo "  -> Installed to: /usr/local/lib/ (via sudo)"
        else
            echo "  ⚠️ Failed to install to /usr/local/lib"
        fi
    fi

    echo "-----------------------------------------------------"
    echo "🎉 Linux build artifacts distribution completed successfully!"
    echo "-----------------------------------------------------"
else
    echo "❌ Error: $SO_FILE not found for distribution."
    exit 1
fi