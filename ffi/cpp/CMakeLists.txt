cmake_minimum_required(VERSION 3.10)
project(ez_dbengine_ffi_cpp CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")

include_directories(
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ROOT_DIR}/source"
)

# 依平台指定輸出執行目錄
if(WIN32)
    set(PLATFORM_RUN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/run_win")
    add_compile_options("/utf-8" "/W4" "/std:c++17")
    link_directories(
        "${PLATFORM_RUN_DIR}"
        "${ROOT_DIR}/build_win/lib"
        "${ROOT_DIR}/build_win/bin"
    )
else()
    set(PLATFORM_RUN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/run_linux")
    add_compile_options(-Wall -Wextra -O3)
    link_directories(
        "${PLATFORM_RUN_DIR}"
        "${ROOT_DIR}/build_linux/lib"
    )
endif()

# 1. 壓測程式
add_executable(ez_stress_master
    ez_stress_master.cpp 
    ez_dbengine.cpp
)
target_link_libraries(ez_stress_master PRIVATE ez_dbengine)
if(UNIX AND NOT APPLE)
    target_link_libraries(ez_stress_master PRIVATE pthread)
endif()

set_target_properties(ez_stress_master PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PLATFORM_RUN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PLATFORM_RUN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PLATFORM_RUN_DIR}"
)

# 2. 多表關聯示範程式
add_executable(relation_demo
    relation_demo.cpp
    ez_dbengine.cpp
)
target_link_libraries(relation_demo PRIVATE ez_dbengine)
if(UNIX AND NOT APPLE)
    target_link_libraries(relation_demo PRIVATE pthread)
endif()

set_target_properties(relation_demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PLATFORM_RUN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PLATFORM_RUN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PLATFORM_RUN_DIR}"
)