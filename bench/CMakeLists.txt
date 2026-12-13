# Standalone CMake project for the martin_bench benchmark only.
#
# The canonical build entry is the repository root:
#   cmake -B build -DWITH_BENCHMARKS=ON && cmake --build build --target mbench
# This file exists so Visual Studio users get a single-project solution; keep
# the flags below in sync with the root benchmark configuration.
#
# Open in Visual Studio:
#   cmake -S bench -B bench/vsbuild -G "Visual Studio 17 2022" -A x64
#   start bench/vsbuild/mbench.sln
#
# Command-line build:
#   cmake --build bench/vsbuild --config Release --target mbench
cmake_minimum_required(VERSION 3.16)
project(mbench LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(mbench martin_bench.cpp)

# Optional single-map build: cmake -DMB_ONE_MAP=emhash9 ...
# Keeps only that map's template instantiations (also accepts its numeric
# registry index).  Useful for fast iteration and one-map-per-binary A/B runs.
set(MB_ONE_MAP "" CACHE STRING "Compile only this map id/index (empty = all)")
if(MB_ONE_MAP)
    target_compile_definitions(mbench PRIVATE MB_ONE_MAP=${MB_ONE_MAP})
endif()

target_include_directories(mbench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty
    ${CMAKE_CURRENT_SOURCE_DIR})

# Same configuration as the root benchmark targets: boost/absl providers enabled,
# 16-byte PSL groups.
target_compile_definitions(mbench PRIVATE HAVE_BOOST=1 ABSL_HMAP=1 EMH_PSL=16)

if(MSVC)
    # /utf-8 is required: util.h contains UTF-8 comments that MSVC would otherwise
    # decode as the local code page and mis-parse.
    target_compile_options(mbench PRIVATE
        /WX- /MP /O2 /Ob2 /Ot /Oi /Oy /Gy /GF /GS- /GL /arch:AVX2 /utf-8 /DNDEBUG)
    target_link_options(mbench PRIVATE /LTCG)
else()
    if(APPLE)
        set(_emh_native "")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
        set(_emh_native "-mcpu=native")
    else()
        set(_emh_native "-march=native")
    endif()
    target_compile_options(mbench PRIVATE -O2 ${_emh_native} -DNDEBUG)
endif()

find_package(Threads REQUIRED)
target_link_libraries(mbench PRIVATE Threads::Threads)
