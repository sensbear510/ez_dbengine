cmake_minimum_required(VERSION 3.10)

if(${CMAKE_SOURCE_DIR} STREQUAL ${CMAKE_BINARY_DIR})
    message(FATAL_ERROR "🛑 Manual build in the source root is forbidden!")
endif()

project(ez_dbengine C CXX)

# --- [1. Core Compilation Parameters] ---
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) 
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_SYSTEM_VERSION "10.0.22621.0")

include_directories(source)

# --- [2. Core Source Code] ---
set(SOURCES 
    source/ez_engine_core.c 
    source/ez_relation_mgr.c
    source/ez_engine_dba.c 
    source/ez_engine_io.c 
    source/ez_quant.c
    source/sha256.c 
    source/utility.c    
)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -D_GNU_SOURCE -D_POSIX_C_SOURCE=200809L")

if(CMAKE_COMPILER_IS_GNUCC OR CMAKE_C_COMPILER_ID STREQUAL "GNU")    
    add_compile_options(-Wno-stringop-truncation)    
    add_compile_options(-Wno-unused-result)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wno-unused-result)
endif()

# --- [3. Platform Configurations] ---
if(WIN32)    
    add_compile_options("/utf-8" "/W4") 
    set(PLATFORM_LIBS Kernel32 User32) 
    add_definitions(-D_WIN32_WINNT=0x0A00) 
    message(STATUS "Build Mode: Windows (IOCP/Overlapped Ready)")
else()
    add_compile_options("-Wall" "-Wextra" "-O2" "-Wno-missing-field-initializers")
    add_definitions(-DEZ_API=) 

    find_package(Threads REQUIRED)
    set(PLATFORM_LIBS m Threads::Threads)
    
    if(ANDROID)
        add_definitions(-D__ANDROID__)
        add_definitions(-DHAVE_EPOLL)
        message(STATUS "Build Mode: Android (epoll + O_DIRECT Ready)")        
    elseif(CMAKE_SYSTEM_NAME MATCHES "Linux")
        add_definitions(-DHAVE_IO_URING)
        add_definitions(-DHAVE_EPOLL)
        find_library(URING_LIB uring)
        if(URING_LIB)
            list(APPEND PLATFORM_LIBS ${URING_LIB})
        endif()
        message(STATUS "Build Mode: Linux (io_uring + epoll Ready)")
    elseif(APPLE)
        add_definitions(-D__APPLE_USE_RFC_3542)
        message(STATUS "Build Mode: macOS (kqueue + POSIX AIO Ready)")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64")
            add_compile_options("-march=armv8-a+crc+crypto") 
        endif()
    endif()
endif()

# --- [4. 核心動態庫 Target] ---
add_library(ez_dbengine SHARED ${SOURCES})
target_link_libraries(ez_dbengine PRIVATE ${PLATFORM_LIBS})

# --- [5. Artifact Management] ---
set_target_properties(ez_dbengine PROPERTIES 
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)