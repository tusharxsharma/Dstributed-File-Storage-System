cmake_minimum_required(VERSION 3.20)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

project(distributed_file_storage
    VERSION 0.1.0
    DESCRIPTION "A C++20 distributed file storage system"
    LANGUAGES CXX
)

option(DFS_ENABLE_WARNINGS "Enable strict compiler warnings" ON)
option(DFS_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)

add_library(dfs_core
    src/core/chunk_store.cpp
    src/core/file_catalog.cpp
    src/core/file_transfer.cpp
    src/core/manifest_store.cpp
    src/core/placement_policy.cpp
    src/common/checksum.cpp
)
if(UNIX)
    target_sources(dfs_core PRIVATE
        src/core/replicated_chunk_storage.cpp
        src/net/socket_io.cpp
    )
endif()
target_include_directories(dfs_core PUBLIC include)
target_link_libraries(dfs_core PUBLIC OpenSSL::Crypto Threads::Threads)

add_executable(dfsctl src/cli/main.cpp)
target_link_libraries(dfsctl PRIVATE dfs_core)

if(UNIX)
    add_executable(dfsnode src/node/main.cpp)
    target_link_libraries(dfsnode PRIVATE dfs_core)
endif()

if(DFS_ENABLE_WARNINGS)
    if(MSVC)
        target_compile_options(dfs_core PRIVATE /W4 /permissive-)
    else()
        target_compile_options(dfs_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
endif()

if(DFS_ENABLE_SANITIZERS AND NOT MSVC)
    target_compile_options(dfs_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(dfs_core PUBLIC -fsanitize=address,undefined)
endif()

include(CTest)
if(BUILD_TESTING)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    add_executable(dfs_tests
        tests/unit/checksum_test.cpp
        tests/unit/chunk_store_test.cpp
        tests/unit/file_catalog_test.cpp
        tests/unit/file_transfer_test.cpp
        tests/unit/manifest_store_test.cpp
        tests/unit/placement_policy_test.cpp
    )
    target_link_libraries(dfs_tests PRIVATE dfs_core GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(dfs_tests)

    add_test(
        NAME dfsctl_cli_lifecycle
        COMMAND ${CMAKE_COMMAND}
            -DDFSCTL=$<TARGET_FILE:dfsctl>
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-smoke
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/cli_lifecycle.cmake
    )
    if(UNIX)
        find_program(DFS_BASH_PROGRAM bash REQUIRED)
        add_test(
            NAME dfsnode_api_lifecycle
            COMMAND ${DFS_BASH_PROGRAM}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/node_api_lifecycle.sh
                $<TARGET_FILE:dfsnode>
        )
        add_test(
            NAME dfs_distributed_file_lifecycle
            COMMAND ${DFS_BASH_PROGRAM}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/distributed_file_lifecycle.sh
                $<TARGET_FILE:dfsnode>
                $<TARGET_FILE:dfsctl>
        )
        add_test(
            NAME dfsnode_rejects_overflowed_port
            COMMAND ${DFS_BASH_PROGRAM}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/node_invalid_port.sh
                $<TARGET_FILE:dfsnode>
        )
    endif()
endif()
