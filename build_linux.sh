#!/bin/bash
# ez_engine Linux 物理對齊編譯腳本

# 1. 建立並進入編譯目錄
mkdir -p build_linux
cd build_linux

# 2. 執行 CMake（這裡會觸發您在 CMakeLists.txt 寫好的 URING 偵測邏輯）
# 使用 -DCMAKE_BUILD_TYPE=Release 確保 O3 優化被啟用
cmake .. -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON

# 3. 並行編譯，利用所有 CPU 核心產生噴射感
make -j$(nproc)

# 4. 提示結果
if [ $? -eq 0 ]; then
    echo "-----------------------------------------------"
    echo "🚀 ez_engine build successful!"
    echo "📍 Library location: $(pwd)/libez_engine.so"
    echo "-----------------------------------------------"
else
    echo "❌ Build failed. Please check the logs."
    exit 1
fi

# 確保腳本執行時若遇錯誤可視情況處理，或直接逐行執行
set -e
# 定義要派發的 FFI 目錄陣列
ffi_dirs=(
    "../ffi/cpp"
    "../ffi/cs"
    "../ffi/node.js"
    "../ffi/php"
    "../ffi/python"
    "../ffi/rust"
    "../ffi/webassembly"
)

# 迴圈派發檔案至各個 FFI 目錄
for dir in "${ffi_dirs[@]}"; do
    # 確保目標資料夾存在 (對應 mkdir)
    mkdir -p "$dir"

    # 複製編譯產物與表頭檔 (對應 if exist 與 copy /y)
    [ -f "./build_linux/lib/libez_engine.so" ]       && cp -f "./build_linux/lib/libez_engine.so" "$dir/"    
done

# 額外派發給 dbu 目錄
if [ -f "./build_linux/lib/ez_dbenlibez_engine.so" ]; then    
    mkdir -p "../dbu/cli"
    cp -f "./build_linux/lib/ez_dbenlibez_engine.so" "dbu/gui/windows/"
    cp -f "./build_linux/lib/ez_dbenlibez_engine.so" "dbu/cli/"
fi

echo "-----------------------------------------------"
echo " Build artifacts distribution completed successfully!"