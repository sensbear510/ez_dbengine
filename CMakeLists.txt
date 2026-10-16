cmake_minimum_required(VERSION 3.10)

# Enforce Out-of-source Build to prevent root directory pollution
if(${CMAKE_SOURCE_DIR} STREQUAL ${CMAKE_BINARY_DIR})
    message(FATAL_ERROR "
    🛑 Manual build in the source root is forbidden!
    Please follow these steps:
    1. Delete CMakeCache.txt and CMakeFiles/ in the root.
    2. Create a build directory: mkdir build
    3. Enter the directory: cd build
    4. Run configuration: cmake ..
    ")
endif()

project(ez_dbengine C CXX)

# --- [1. Core Compilation Parameters] ---
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) 
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
set(CMAKE_C_EXTENSIONS OFF) # Force strict C11 compliance
set(CMAKE_SYSTEM_VERSION "10.0.22621.0")

# Include source directory for internal header visibility
include_directories(source)


# --- [2. Search Core Source Code] ---
set(SOURCES 
    source/ez_engine_core.c 
    source/ez_relation_mgr.c
    source/ez_engine_dba.c 
    source/ez_engine_io.c 
    source/ez_quant.c       # Added Vector Quantization Module
    source/sha256.c 
    source/utility.c    
)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -D_GNU_SOURCE -D_POSIX_C_SOURCE=200809L")

# Suppress specific warnings for GCC
if(CMAKE_COMPILER_IS_GNUCC OR CMAKE_C_COMPILER_ID STREQUAL "GNU")    
    add_compile_options(-Wno-stringop-truncation)    
    add_compile_options(-Wno-unused-result)
# Suppress supported warnings for Clang (including Android NDK or macOS)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
    add_compile_options(
        -Wno-unused-result
        -Wno-uninitialized-const-pointer
        -Wno-unused-function
    )
endif()

# --- [3. Multi-Driver Build Strategy] ---
# Logic: Enable all supported drivers simultaneously for runtime adaptation.
if(WIN32)    
    add_compile_options("/utf-8" "/W4") 
    set(PLATFORM_LIBS Kernel32 User32) 
    # Always include IOCP logic paths
    add_definitions(-D_WIN32_WINNT=0x0A00) 
    message(STATUS "Build Mode: Windows (IOCP/Overlapped Ready  )")
else()
    add_compile_options("-Wall" "-Wextra" "-O2" "-Wno-missing-field-initializers")
    add_definitions(-DEZ_API=) 

    find_package(Threads REQUIRED)
    set(PLATFORM_LIBS m Threads::Threads)
    
    if(ANDROID)
        # Android: Enforce epoll and direct synchronous O_DIRECT paths
        add_definitions(-D__ANDROID__)
        add_definitions(-DHAVE_EPOLL)
        message(STATUS "Build Mode: Android (POSIX + O_DIRECT Ready)")        
    elseif(CMAKE_SYSTEM_NAME MATCHES "Linux")
        # Enable both io_uring and epoll paths (Build All)
        add_definitions(-DHAVE_IO_URING)        
        
        # Link liburing if available, but keep code paths for both drivers
        find_library(URING_LIB uring)
        if(URING_LIB)
            list(APPEND PLATFORM_LIBS ${URING_LIB})
            message(STATUS "Linux Feature: io_uring linked")
        endif()
        message(STATUS "Build Mode: Linux (io_uring Ready)")
        
    elseif(APPLE)
        # Apple: Pure POSIX Direct I/O (pread/pwrite)
        add_definitions(-D__APPLE_USE_RFC_3542)
        message(STATUS "Build Mode: macOS (POSIX Ready)")
        
        # Apple Clang includes arm64 optimizations and hardware crypto extensions by default
        # Remove problematic -march flag to avoid build interruptions
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64")
            message(STATUS "Architecture: Apple Silicon Detected")
        endif()
    endif()
endif()

# --- [4. Target Dynamic Library] ---
add_library(ez_dbengine SHARED ${SOURCES})
target_link_libraries(ez_dbengine PRIVATE ${PLATFORM_LIBS})

# --- [5. Performance Stress Test & Unit Test Master] ---
option(BUILD_TESTS "Build stress test executables" OFF)
if(BUILD_TESTS)
    message(STATUS "🚀 [Test Mode] Constructing ez_stress_master...")
    add_executable(ez_stress_master test/ez_stress_master.c)
    target_include_directories(ez_stress_master PRIVATE source) 
    target_link_libraries(ez_stress_master PRIVATE ez_dbengine)
    
    set_target_properties(ez_stress_master PROPERTIES 
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )

    # [Test Mode] Vector Quantization Unit Test (test_quant)
    message(STATUS "🚀 [Test Mode] Constructing test_quant...")
    add_executable(test_quant test/test_quant.c)
    target_include_directories(test_quant PRIVATE source)
    target_link_libraries(test_quant PRIVATE ez_dbengine ${PLATFORM_LIBS})
    set_target_properties(test_quant PROPERTIES 
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    
    message(STATUS "🚀 [Test Mode] Constructing ez_stress_master_cpp (C++)...")
    add_executable(ez_stress_master_cpp 
        ffi/cpp/ez_stress_master.cpp 
        ffi/cpp/ez_dbengine.cpp
    )
    set_target_properties(ez_stress_master_cpp PROPERTIES 
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON        
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/ffi/cpp/debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/ffi/cpp/release"
    )

    if(MSVC)
        target_compile_options(ez_stress_master_cpp PRIVATE /std:c++17)
    endif()

    target_include_directories(ez_stress_master_cpp PRIVATE source ffi/cpp)
    target_link_libraries(ez_stress_master_cpp PRIVATE ez_dbengine)

endif()

# --- [6. Artifact Management] ---
set_target_properties(ez_dbengine PROPERTIES 
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Automated data deployment for validation
file(INSTALL ${CMAKE_CURRENT_SOURCE_DIR}/test/
     DESTINATION ${CMAKE_BINARY_DIR}/bin
     FILES_MATCHING 
     PATTERN "*.ebf" 
     PATTERN "*.edx" 
     PATTERN "*.csv"
)