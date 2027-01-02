# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(dispatch_demo LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Select a Win64 toolchain")
endif()
find_package(V3mfSdk 1.0 CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(dispatch_demo SHARED native/dispatch_demo.cpp)
v3mf_configure_plugin(
    TARGET dispatch_demo
    MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"
    CONTENT_PACKS "${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugin"
    CHECK_TARGET check_plugin
    PYTHON_EXECUTABLE "${Python3_EXECUTABLE}"
)

enable_testing()
add_executable(test_dispatch tests/test_dispatch.cpp native/dispatch_demo.cpp)
target_link_libraries(test_dispatch PRIVATE V3MF::SDK)
if(MSVC)
    set_property(TARGET test_dispatch PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_compile_options(test_dispatch PRIVATE /W4 /WX)
else()
    target_compile_options(test_dispatch PRIVATE -Wall -Wextra -Werror)
    if(MINGW)
        target_link_options(test_dispatch PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
file(WRITE "${CMAKE_BINARY_DIR}/fixture/dispatch.user.ini" "[preview]\nunits=27\n")
target_compile_definitions(test_dispatch PRIVATE
    DISPATCH_FIXTURE="${CMAKE_BINARY_DIR}/fixture/"
    DISPATCH_PLUGIN_DIR="$<TARGET_FILE_DIR:dispatch_demo>/"
)
add_test(NAME dispatch_offline COMMAND $<TARGET_FILE:test_dispatch>)
add_test(NAME dispatch_main_only COMMAND $<TARGET_FILE:test_dispatch> --override)
add_test(NAME dispatch_repack_preserve
    COMMAND "${CMAKE_COMMAND}"
        "-DPLUGIN_DIR=$<TARGET_FILE_DIR:dispatch_demo>"
        "-DPACKS_SRC=${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs"
        "-DMANIFEST_SRC=${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"
        "-DMANIFEST_SCRIPT=${V3mfSdk_DIR}/V3mfSdkManifest.cmake"
        "-DSTAGING_DIR=${CMAKE_BINARY_DIR}/repack_check"
        "-DTEST_EXE=$<TARGET_FILE:test_dispatch>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_repack.cmake"
)
