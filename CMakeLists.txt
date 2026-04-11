cmake_minimum_required(VERSION 3.10)

# 強制要求 Out-of-source Build，防止根目錄被汙染
if(${CMAKE_SOURCE_DIR} STREQUAL ${CMAKE_BINARY_DIR})
    message(FATAL_ERROR "
    🛑 禁止在原始碼根目錄直接執行 CMake！
    請執行以下步驟清理並重新配置：
    1. 刪除根目錄下的 CMakeCache.txt 與 CMakeFiles/ 資料夾。
    2. 建立一個 build 資料夾：mkdir build
    3. 進入 build 資料夾：cd build
    4. 執行編譯命令：cmake ..
    ")
endif()

project(ez_dbengine C)

# 1. 核心編譯參數設定
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) # 確保 Linux/macOS 的動態庫編譯正確
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
set(CMAKE_C_EXTENSIONS OFF) # 🌟 關閉編譯器擴展，強制使用正直的 C11 標準

# 🎯 物理校正：新增包含目錄，這樣 test 裡的程式碼才能找到 ez_engine.h
include_directories(source)

# 2. 搜尋核心源碼 (移動到 source 子目錄)
set(SOURCES 
    source/ez_engine_core.c 
    source/ez_engine_dba.c 
    source/ez_engine_io.c 
    source/sha256.c 
    source/utility.c    
)

# 3. 🎯 平台分支邏輯
if(WIN32)
    # Windows 平台：優先選用 MSVC 特有選項
    add_compile_options("/utf-8" "/W4") 
    set(PLATFORM_LIBS Kernel32 User32) 
    message(STATUS "Build Mode: Windows (MSVC - IoRing/IOCP enabled)")
else()
    # Linux / macOS / Android 平台 (POSIX 共用區)
    add_compile_options("-Wall" "-Wextra" "-O2")
    add_definitions(-DEZ_API=) 
    
    # 🌟 核心修正：所有非 Windows 平台都必須鏈結 pthread 以支援執行緒
    set(PLATFORM_LIBS pthread m) 
    
    if(CMAKE_SYSTEM_NAME MATCHES "Linux")
        find_library(URING_LIB uring)
        if(URING_LIB)
            list(APPEND PLATFORM_LIBS ${URING_LIB})
            add_definitions(-DHAVE_IO_URING)
        endif()
        message(STATUS "Build Mode: Linux (io_uring detected)")
        
    elseif(APPLE)
        # 🍎 macOS 專屬：對準 kqueue 與 APE 物理特性
        add_definitions(-D__APPLE_USE_RFC_3542) # 支援進階網路/IO 語義
        message(STATUS "Build Mode: macOS (Clang/kqueue enabled)")
        
        # 🌟 如果是 M4 版本，可以加入硬體加速優化 (預留)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64")
            add_compile_options("-march=armv8-a+crc+crypto") 
            message(STATUS "Architecture: Apple Silicon (M-Series) Alignment")
        endif()
    endif()
endif()

# 4. 建立動態函式庫 (DLL/SO/dylib)
# 這是 Flutter FFI 要掛載的核心，包含了 Handle 驗證與 Regex 邏輯
add_library(ez_dbengine SHARED ${SOURCES})
target_link_libraries(ez_dbengine PRIVATE ${PLATFORM_LIBS})

# [5] 建立整合測試執行檔 (條件式編譯)
# 定義開關：預設為 OFF，避免測試程式尚未對齊時造成編譯中斷 
option(BUILD_TESTS "Build testing executables" OFF)

if(BUILD_TESTS)
    message(STATUS "🚀 [Test Mode] Building testing executables...")
    add_executable(ez_stress_master test/ez_stress_master.c)
    target_include_directories(ez_stress_master PRIVATE source) 
    target_link_libraries(ez_stress_master PRIVATE ez_dbengine)
    
    # 🎯 物理校正 1：強制將執行檔也丟進 build/bin，防止汙染 Rootㄇㄩ
    set_target_properties(ez_stress_master PROPERTIES 
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
endif()

# 6. 設定輸出路徑 (統一管理)
set_target_properties(ez_dbengine PROPERTIES 
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# 🚀 物理校正 2：精準數據拷貝 (排除原始碼)
# 使用 file(INSTALL) 並明確限制副檔名
file(INSTALL ${CMAKE_CURRENT_SOURCE_DIR}/test/
     DESTINATION ${CMAKE_BINARY_DIR}/bin
     FILES_MATCHING 
     PATTERN "*.ebf" 
     PATTERN "*.edx" 
     PATTERN "*.csv"
)