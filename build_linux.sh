#!/bin/bash
# ez_engine Linux 物理對齊編譯腳本

# 1. 建立並進入編譯目錄
mkdir -p build_linux
cd build_linux

# 2. 執行 CMake（這裡會觸發您在 CMakeLists.txt 寫好的 URING 偵測邏輯）
# 使用 -DCMAKE_BUILD_TYPE=Release 確保 O3 優化被啟用
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON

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
    cd ../
    exit 1
fi
cd ~/ez_dbengine
