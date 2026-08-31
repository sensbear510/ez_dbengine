#!/bin/bash
# ez_engine Linux 物理對齊編譯腳本 (Ninja 高速建置版)
set -e
# 1. 建立並進入編譯目錄
mkdir -p build_linux
cd build_linux

# 2. 執行 CMake 並指定 Ninja 建置器
# 使用 Ninja 可避免 SMB/NFS 跨主機時鐘偏斜 (Clock skew) 警告
cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=OFF

# 3. 並行編譯
ninja -j$(nproc)

# 4. 檢查編譯結果
if [ $? -eq 0 ]; then
    echo "-----------------------------------------------"
    echo "🚀 ez_engine build successful!"
    echo "📍 Library location: $(pwd)/lib/libez_engine.so"
    echo "-----------------------------------------------"
else
    echo "❌ Build failed. Please check the logs."
    exit 1
fi

# 返回專案根目錄進行產物派發
cd ..

# 確保腳本執行時若遇錯誤直接中斷
set -e

# 定義要派發的 FFI 目錄陣列
ffi_dirs=(
    "ffi/cpp"
    "ffi/cs"
    "ffi/node.js"
    "ffi/php"
    "ffi/python"
    "ffi/rust"
    "ffi/webassembly"
    "dbu/cli/build"
    "dbu/gui/linux/"
    "/usr/local/lib"
)

# 迴圈派發檔案至各個 FFI 目錄
for dir in "${ffi_dirs[@]}"; do
    mkdir -p "$dir"
    [ -f "./build_linux/lib/libez_engine.so" ] && cp -f "./build_linux/lib/libez_engine.so" "$dir/"    
done

# 額外派發給 dbu 目錄
if [ -f "./build_linux/lib/libez_engine.so" ]; then    
    mkdir -p "dbu/cli"
    mkdir -p "dbu/gui/windows"
    cp -f "./build_linux/lib/libez_engine.so" "dbu/gui/windows/"
    cp -f "./build_linux/lib/libez_engine.so" "dbu/cli/"
fi

echo "-----------------------------------------------"
echo " Build artifacts distribution completed successfully!"