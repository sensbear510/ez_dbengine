cmake_minimum_required(VERSION 3.10)
project(ez_dbengine C)

# 1. 核心編譯參數設定
set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) # 確保 Linux/macOS 的動態庫編譯正確
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

# 🎯 物理校正：新增包含目錄，這樣 test 裡的程式碼才能找到 ez_engine.h
include_directories(source)

# 2. 搜尋核心源碼 (移動到 source 子目錄)
set(SOURCES 
    source/ez_engine_core.c 
    source/ez_engine_dba.c 
    source/ez_engine_io.c 
    source/sha256.c 
    source/utility.c
    source/regex_caster.c  # 🚀 別忘了把剛寫好的 Regex Caster 補進去
)

# 3. 🎯 平台分支邏輯
if(WIN32)
    # Windows 平台：優先選用 MSVC 特有選項
    add_compile_options("/utf-8" "/W4") 
    set(PLATFORM_LIBS Kernel32 User32) 
    message(STATUS "Build Mode: Windows (MSVC - IoRing/IOCP enabled)")
else()
    # Linux / macOS / Android 平台
    add_compile_options("-Wall" "-Wextra" "-O2")
    add_definitions(-DEZ_API=) 
    set(PLATFORM_LIBS pthread m) 
    
    if(CMAKE_SYSTEM_NAME MATCHES "Linux")
        find_library(URING_LIB uring)
        if(URING_LIB)
            list(APPEND PLATFORM_LIBS ${URING_LIB})
            add_definitions(-DHAVE_IO_URING)
        endif()
        message(STATUS "Build Mode: Linux (io_uring detected)")
    elseif(APPLE)
        message(STATUS "Build Mode: macOS (Clang detected)")
    endif()
endif()

# 4. 建立動態函式庫 (DLL/SO/dylib)
# 這是 Flutter FFI 要掛載的核心，包含了 Handle 驗證與 Regex 邏輯
add_library(ez_dbengine SHARED ${SOURCES})
target_link_libraries(ez_dbengine PRIVATE ${PLATFORM_LIBS})

# 5. 建立整合測試執行檔 (從 test 目錄讀取)
# 物理通則：測試程式不直接包含源碼，而是連結 ez_dbengine 動態庫
add_executable(test_clipper_integration test/test_clipper_integration.c)
target_link_libraries(test_clipper_integration PRIVATE ez_dbengine)

add_executable(test_clipper test/test_clipper_full.c)
target_link_libraries(test_clipper PRIVATE ez_dbengine)

# 6. 設定輸出路徑 (Flutter 專屬正直佈局)
set_target_properties(ez_dbengine PROPERTIES 
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# 🚀 物理拷貝：自動將測試數據 (.ebf / .edx) 複製到執行檔目錄
# 防止 dbuse 因為路徑問題找不到檔案而導致 Handle 生成失敗
file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/test/ DESTINATION ${CMAKE_BINARY_DIR}/bin)