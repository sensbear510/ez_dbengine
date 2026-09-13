cmake_minimum_required(VERSION 3.10)
project(ez_dbengine_ffi_cpp CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")
include_directories(
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ROOT_DIR}/source"
)

if(WIN32)
    add_compile_options("/utf-8" "/W4" "/std:c++17")
    link_directories(
        "${ROOT_DIR}/build_win/lib/$<CONFIG>"
        "${ROOT_DIR}/build_win/bin/$<CONFIG>"
    )
endif()

add_executable(ez_stress_master_cpp 
    ez_stress_master.cpp 
    ez_dbengine.cpp
)
target_link_libraries(ez_stress_master_cpp PRIVATE ez_dbengine)

set_target_properties(ez_stress_master_cpp PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/release"
)