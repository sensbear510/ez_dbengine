cmake_minimum_required(VERSION 3.10)
project(ez_dbengine LANGUAGES C) # 專案名稱同步 [cite: 2026-03-20]

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 2. 針對 MSVC 的多配置目錄進行攤平與重新導向 [cite: 2026-03-24]
# 這會將 Debug 版放在 Root/Debug，Release 版放在 Root/Release

# 1. 全域旗標 (MSVC UTF-8 處理)
if(MSVC)
    add_compile_options("/utf-8")    
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /utf-8")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /utf-8")

    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /nologo")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ")
    
endif()

# 2. 定義核心 Library (名稱統一為 ez_engine_core)
add_library(ez_dbengine SHARED 
    ez_engine_core.c 
    ez_engine_io.c 
    ez_engine_dba.c
    utility.c      # 置入 Hash 實作
)

set_target_properties(ez_dbengine PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/debug"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/debug"
    ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/debug"
    
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/release"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/release"
    ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/release"
)

target_include_directories(ez_dbengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# --- [3. 連結系統庫物理對齊] --- [cite: 5, 2026-03-25]
if(WIN32)
    # Windows 需要核心 API [cite: 5, 2026-03-25]
    target_link_libraries(ez_dbengine PRIVATE kernel32 user32)
elseif(UNIX AND NOT APPLE)
    # Linux 需要連結實體執行緒庫與 io_uring [cite: 5, 2026-03-25]
    target_link_libraries(ez_dbengine PRIVATE 
        pthread   # 支援 EZ_ATOMIC 與多執行緒環境 [cite: 5, 2026-03-25]
        uring     # 支援 ez_engine_io.c 中的 _ez_uring_read [cite: 5, 2026-03-25]
        m         # 數學庫 (選配，若有用到計算) [cite: 5, 2026-03-25]
    )
elseif(APPLE)
    # macOS/iOS 使用 aio 與 kqueue [cite: 5, 2026-03-25]
    target_link_libraries(ez_dbengine PRIVATE "-framework CoreFoundation")
endif()

# 4. 測試程式 A：通用測試
#add_executable(test_ez_core test_ez_core.c)
#target_link_libraries(test_ez_core PRIVATE ez_engine_core)

# 5. 測試程式 B：噴射 I/O 與 Hash 測試
#add_executable(test_io test_io.c)
#target_link_libraries(test_io PRIVATE ez_engine_core) # 名稱完全對接 [cite: 2026-03-24]

# 6. Linux 特殊噴射組件連結 [cite: 2026-02-26]
#if(UNIX AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
#    target_link_libraries(test_io PRIVATE uring pthread)
#endif()