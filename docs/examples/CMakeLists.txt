cmake_minimum_required(VERSION 3.16)
project(emhash_examples LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Examples. Resolution order: in-tree target (repository root build), an
# installed package, then the relative include tree for an uninstalled
# standalone checkout.
if(NOT TARGET emhash::emhash)
    find_package(emhash QUIET CONFIG)
    if(TARGET emhash::emhash)
        # Installed package provides the interface target.
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../include/emhash/hash_table7.hpp")
        add_library(emhash_examples_local INTERFACE)
        target_include_directories(emhash_examples_local INTERFACE
            "${CMAKE_CURRENT_SOURCE_DIR}/../../include")
        add_library(emhash::emhash ALIAS emhash_examples_local)
    else()
        message(FATAL_ERROR
            "emhash was not found and ../../include is unavailable; "
            "install emhash or set CMAKE_PREFIX_PATH to its package config")
    endif()
endif()

# Examples
add_executable(basic_map basic_map.cpp)
add_executable(basic_set basic_set.cpp)
add_executable(custom_hash custom_hash.cpp)
add_executable(custom_allocator custom_allocator.cpp)

foreach(example basic_map basic_set custom_hash custom_allocator)
    target_link_libraries(${example} PRIVATE emhash::emhash)
endforeach()

# Quick benchmark (moved to bench/)
# add_executable(quick_bench ../bench/quick_bench.cpp)
