ffi/cpp/
├── build_windows.bat           # 專屬 Windows 一鍵建置腳本 (產出至 run_win)
├── build_linux.sh              # 專屬 Linux 一鍵建置腳本 (產出至 run_linux)
├── run_win/                    # Windows 執行環境 (ez_dbengine.dll + 測試執行檔)
├── run_linux/                  # Linux 執行環境 (libez_dbengine.so + 測試執行檔)
├── CMakeLists.txt              # CMake 建置定義 (對齊 run_* 目錄)
├── ez_dbengine.hpp             # C++ RAII 標頭檔
├── ez_dbengine.cpp             # C++ RAII 封裝實作
├── ez_stress_master.cpp        # 壓測主程式
└── relation_demo.cpp           # 關聯視圖示範程式
