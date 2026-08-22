cmake_minimum_required(VERSION 3.15)
project(ez_db_cli_shell C)

set(CMAKE_C_STANDARD 11)

if(WIN32)
    add_definitions(-D_CRT_SECURE_NO_WARNINGS)
    add_compile_options(/utf-8)
else()
    add_definitions(-D_GNU_SOURCE)
endif()

include_directories(
    .
    ../../source
)

# 1. 互動式 Shell 執行檔 (ez_shell.exe)
add_executable(ez_shell dbu_shell.c)

# 2. 自動化測試代理執行檔 (ez_test_agent.exe)
# 同時編譯測試代理與 shell 核心，並定義 TEST_AGENT 遮蔽 shell 的 main
add_executable(ez_test_agent ez_test_agent.c dbu_shell.c)
target_compile_definitions(ez_test_agent PRIVATE TEST_AGENT)

if(UNIX)
    target_link_libraries(ez_shell PRIVATE dl)
    target_link_libraries(ez_test_agent PRIVATE dl)
endif()