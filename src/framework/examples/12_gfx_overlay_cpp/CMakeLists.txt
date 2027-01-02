# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(gfx_overlay_demo LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Select a Win64 toolchain")
endif()
find_package(V3mfSdk 1.0 CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(gfx_overlay_demo SHARED native/gfx_overlay_demo.cpp)
v3mf_configure_plugin(
    TARGET gfx_overlay_demo
    MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"
    CONTENT_PACKS "${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugin"
    CHECK_TARGET check_plugin
    PYTHON_EXECUTABLE "${Python3_EXECUTABLE}"
)

enable_testing()
add_executable(test_gfx_overlay tests/test_gfx_overlay.cpp native/gfx_overlay_demo.cpp)
target_link_libraries(test_gfx_overlay PRIVATE V3MF::SDK)
if(MSVC)
    set_property(TARGET test_gfx_overlay PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_compile_options(test_gfx_overlay PRIVATE /W4 /WX)
else()
    target_compile_options(test_gfx_overlay PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
    if(MINGW)
        target_link_options(test_gfx_overlay PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
add_test(NAME gfx_overlay_offline COMMAND $<TARGET_FILE:test_gfx_overlay>)
