# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(dispatch_demo LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Select a Win64 toolchain")
endif()
find_package(V3mfSdk CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
    add_compile_options(/utf-8)
elseif(MINGW)
    add_link_options(-static -static-libgcc -static-libstdc++)
endif()

add_library(dispatch_demo SHARED native/dispatch_demo.cpp)
target_link_libraries(dispatch_demo PRIVATE V3MF::SDK)
set_target_properties(dispatch_demo PROPERTIES PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/plugin>")
add_custom_target(check_plugin ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs"
            "$<TARGET_FILE_DIR:dispatch_demo>/content_packs"
    COMMAND "${CMAKE_COMMAND}" "-DDLL=$<TARGET_FILE:dispatch_demo>"
            "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"
            -P "${V3mfSdk_DIR}/V3mfSdkManifest.cmake"
    COMMAND "${Python3_EXECUTABLE}" -B -X utf8 "${V3mfSdk_DIR}/../tools/v3mf_build.py"
            --check-plugin "$<TARGET_FILE_DIR:dispatch_demo>"
    DEPENDS dispatch_demo VERBATIM)

enable_testing()
add_executable(test_dispatch tests/test_dispatch.cpp native/dispatch_demo.cpp)
target_link_libraries(test_dispatch PRIVATE V3MF::SDK)
add_test(NAME dispatch_offline COMMAND test_dispatch)
file(WRITE "${CMAKE_BINARY_DIR}/fixture/dispatch.user.ini" "[preview]\nunits=27\n")
target_compile_definitions(test_dispatch PRIVATE DISPATCH_FIXTURE="${CMAKE_BINARY_DIR}/fixture/")
add_test(NAME dispatch_main_only COMMAND test_dispatch --override)
