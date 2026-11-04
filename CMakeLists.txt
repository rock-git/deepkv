cmake_minimum_required(VERSION 3.20)

project(deepkv VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Hooks for a later CI job. Off by default so a plain configure stays quiet.
option(DEEPKV_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(DEEPKV_ENABLE_CLANG_TIDY "Run clang-tidy on deepkv targets" OFF)
# Default OFF: file-backend CI does not need SPDK, hugepages, or VFIO.
option(DEEPKV_WITH_SPDK "Build the SPDK NVMe BlockDevice and IoQueue" OFF)
set(DEEPKV_SPDK_PKG_CONFIG_PATH "" CACHE PATH "Directory containing spdk_nvme.pc")

set(DEEPKV_SOURCES
    src/crc32.cpp
    src/file_block_device.cpp
    src/record.cpp
    src/superblock.cpp
    src/segment.cpp
    src/file_io_queue.cpp
    src/log_engine.cpp
    src/engine.cpp
    src/spdk_nvme.cpp
)

# Usage requirements shared by the static and shared libraries.
function(deepkv_configure target)
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    )
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_link_libraries(${target} PUBLIC Threads::Threads)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    if(DEEPKV_ENABLE_SANITIZERS)
        target_compile_options(${target} PUBLIC
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
    if(DEEPKV_ENABLE_CLANG_TIDY)
        set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "${DEEPKV_CLANG_TIDY}")
    endif()
    if(DEEPKV_WITH_SPDK)
        target_compile_definitions(${target} PUBLIC DEEPKV_WITH_SPDK=1)
        target_link_libraries(${target} PUBLIC PkgConfig::SPDK_NVME)
        target_include_directories(${target} SYSTEM PRIVATE ${SPDK_NVME_INCLUDE_DIRS})
    endif()
endfunction()

if(DEEPKV_ENABLE_CLANG_TIDY)
    find_program(DEEPKV_CLANG_TIDY clang-tidy REQUIRED)
endif()

find_package(Threads REQUIRED)

if(DEEPKV_WITH_SPDK)
    if(DEEPKV_SPDK_PKG_CONFIG_PATH)
        set(ENV{PKG_CONFIG_PATH} "${DEEPKV_SPDK_PKG_CONFIG_PATH}:$ENV{PKG_CONFIG_PATH}")
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SPDK_NVME REQUIRED IMPORTED_TARGET spdk_nvme)
endif()

add_library(deepkv STATIC ${DEEPKV_SOURCES})
deepkv_configure(deepkv)
set_target_properties(deepkv PROPERTIES
    OUTPUT_NAME deepkv
    POSITION_INDEPENDENT_CODE ON
)

add_library(deepkv_shared SHARED ${DEEPKV_SOURCES})
deepkv_configure(deepkv_shared)
set_target_properties(deepkv_shared PROPERTIES
    OUTPUT_NAME deepkv
    SOVERSION ${PROJECT_VERSION_MAJOR}
    VERSION ${PROJECT_VERSION}
)

add_library(deepkv::deepkv ALIAS deepkv)
add_library(deepkv::shared ALIAS deepkv_shared)

add_executable(deepkv_bench bench/deepkv_bench.cpp)
target_link_libraries(deepkv_bench PRIVATE deepkv)
target_compile_options(deepkv_bench PRIVATE -Wall -Wextra -Wpedantic -Werror)
if(DEEPKV_ENABLE_CLANG_TIDY)
    set_target_properties(deepkv_bench PROPERTIES CXX_CLANG_TIDY "${DEEPKV_CLANG_TIDY}")
endif()

include(CTest)
if(BUILD_TESTING)
    include(FetchContent)
    # DOWNLOAD_EXTRACT_TIMESTAMP exists only in CMake 3.24+. Guard it so 3.20
    # still configures; newer CMake would otherwise warn on every extract.
    set(_deepkv_gtest_args URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
        list(APPEND _deepkv_gtest_args DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()
    FetchContent_Declare(googletest ${_deepkv_gtest_args})
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    add_executable(deepkv_tests
        tests/deepkv_test.cpp
        tests/reactor_test.cpp
        tests/gc_test.cpp
        tests/phase5_test.cpp
        tests/spdk_test.cpp
    )
    target_link_libraries(deepkv_tests PRIVATE deepkv GTest::gtest_main)
    target_compile_options(deepkv_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    if(DEEPKV_ENABLE_CLANG_TIDY)
        set_target_properties(deepkv_tests PROPERTIES CXX_CLANG_TIDY "${DEEPKV_CLANG_TIDY}")
    endif()

    include(GoogleTest)
    gtest_discover_tests(deepkv_tests PROPERTIES TIMEOUT 60)
    add_test(NAME deepkv_bench_smoke COMMAND deepkv_bench --records 100 --ops 100 --value-bytes 32)
    set_tests_properties(deepkv_bench_smoke PROPERTIES TIMEOUT 60)
endif()
