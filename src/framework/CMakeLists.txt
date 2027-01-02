cmake_minimum_required(VERSION 3.20)
project(V3ModFramework VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
    message(FATAL_ERROR "V3ModFramework 仅支持 Windows x64 构建目标。")
endif()

option(V3MF_BUILD_EXAMPLES "编译 examples/ 目录下的示例插件" ON)
option(V3MF_BUILD_TESTS "编译并注册 tests/ 目录下的原生测试" ON)
option(V3MF_WERROR "将警告视为错误" OFF)

set(V3MF_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook/include
)

# 收集 MinHook 源码
set(V3MF_MINHOOK_SOURCES)
foreach(_mh_file
    third_party/minhook/src/buffer.c
    third_party/minhook/src/hook.c
    third_party/minhook/src/trampoline.c
    third_party/minhook/src/hde/hde64.c
)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_mh_file}")
        list(APPEND V3MF_MINHOOK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_mh_file}")
    endif()
endforeach()

# 收集宿主源码
file(GLOB V3MF_HOST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")

function(v3mf_apply_common_flags target_name)
    target_include_directories(${target_name} PRIVATE ${V3MF_INCLUDE_DIRS})
    target_compile_definitions(${target_name} PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /utf-8)
        if(V3MF_WERROR)
            target_compile_options(${target_name} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE -fms-extensions -Wall -Wextra)
        if(V3MF_WERROR)
            target_compile_options(${target_name} PRIVATE -Werror)
        endif()
    endif()
endfunction()

if(V3MF_HOST_SOURCES)
    # 1) 共存与远程注入宿主: v3mod_framework.dll (不含 version.dll 导出)
    add_library(v3mod_framework SHARED ${V3MF_HOST_SOURCES} ${V3MF_MINHOOK_SOURCES})
    target_compile_definitions(v3mod_framework PRIVATE V3MF_BUILD_VERSION_PROXY=0 V3MF_BUILDING_HOST=1)
    set_target_properties(v3mod_framework PROPERTIES PREFIX "" OUTPUT_NAME "v3mod_framework")
    v3mf_apply_common_flags(v3mod_framework)
    target_link_libraries(v3mod_framework PRIVATE kernel32 user32 advapi32 shell32 ntdll psapi ole32)

    # 2) 独立直启代理宿主: version.dll (完整包含 17 个 version.dll 导出)
    add_library(v3mf_version_proxy SHARED ${V3MF_HOST_SOURCES} ${V3MF_MINHOOK_SOURCES})
    target_compile_definitions(v3mf_version_proxy PRIVATE V3MF_BUILD_VERSION_PROXY=1 V3MF_BUILDING_HOST=1)
    set_target_properties(v3mf_version_proxy PROPERTIES PREFIX "" OUTPUT_NAME "version")
    v3mf_apply_common_flags(v3mf_version_proxy)
    target_link_libraries(v3mf_version_proxy PRIVATE kernel32 user32 advapi32 shell32 ntdll psapi ole32)
endif()

if(V3MF_BUILD_EXAMPLES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples")
    add_library(v3mf_overlay SHARED plugins/v3mf-overlay/panels.c plugins/v3mf-overlay/render.c)
    set_target_properties(v3mf_overlay PROPERTIES PREFIX "" OUTPUT_NAME "v3mf-overlay")
    v3mf_apply_common_flags(v3mf_overlay)
    target_link_libraries(v3mf_overlay PRIVATE kernel32 user32 gdi32)
    add_library(v3mf_inspector SHARED plugins/v3mf-inspector/inspector.c)
    set_target_properties(v3mf_inspector PROPERTIES PREFIX "" OUTPUT_NAME "v3mf-inspector")
    v3mf_apply_common_flags(v3mf_inspector)
    target_link_libraries(v3mf_inspector PRIVATE kernel32 user32)
    set(_errors_dir plugins/v3mf-script-errors)
    add_library(v3mf_script_errors SHARED
        ${_errors_dir}/script_errors.c ${_errors_dir}/error_parser.c ${_errors_dir}/log_reader.c
        ${_errors_dir}/mod_resolver.c ${_errors_dir}/report.c ${_errors_dir}/panel.c
        ${_errors_dir}/source.c ${_errors_dir}/diagnosis.c ${_errors_dir}/baseline.c
        ${_errors_dir}/service.c ${_errors_dir}/editor.c ${_errors_dir}/symbols.c)
    set_target_properties(v3mf_script_errors PROPERTIES PREFIX "" OUTPUT_NAME "v3mf-script-errors")
    v3mf_apply_common_flags(v3mf_script_errors)
    target_link_libraries(v3mf_script_errors PRIVATE kernel32 user32 bcrypt advapi32)
    if(MINGW)
        target_link_options(v3mf_overlay PRIVATE -static-libgcc)
        target_link_options(v3mf_inspector PRIVATE -static-libgcc)
        target_link_options(v3mf_script_errors PRIVATE -static-libgcc)
    endif()
    file(GLOB V3MF_EXAMPLE_DIRS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/examples/*")
    foreach(_ex_dir ${V3MF_EXAMPLE_DIRS})
        if(IS_DIRECTORY "${_ex_dir}")
            file(GLOB _ex_srcs CONFIGURE_DEPENDS
                "${_ex_dir}/*.c"
                "${_ex_dir}/*.cpp"
                "${_ex_dir}/native/*.c"
                "${_ex_dir}/native/*.cpp"
            )
            if(_ex_srcs)
                get_filename_component(_ex_name "${_ex_dir}" NAME)
                add_library("example_${_ex_name}" SHARED ${_ex_srcs})
                set_target_properties("example_${_ex_name}" PROPERTIES PREFIX "" OUTPUT_NAME "${_ex_name}")
                if(_ex_name STREQUAL "13_panel_c")
                    set_target_properties(example_13_panel_c PROPERTIES OUTPUT_NAME "panel_demo")
                elseif(_ex_name STREQUAL "14_errors_c")
                    set_target_properties(example_14_errors_c PROPERTIES OUTPUT_NAME "error_stats")
                endif()
                v3mf_apply_common_flags("example_${_ex_name}")
                if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                    target_link_options("example_${_ex_name}" PRIVATE -static-libgcc -static-libstdc++)
                endif()
                target_link_libraries("example_${_ex_name}" PRIVATE kernel32 user32)
            endif()
        endif()
    endforeach()
endif()

if(V3MF_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    enable_testing()
    file(GLOB V3MF_TEST_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c")
    foreach(_test_src ${V3MF_TEST_SRCS})
        get_filename_component(_test_name "${_test_src}" NAME_WE)
        add_executable("${_test_name}" "${_test_src}")
        v3mf_apply_common_flags("${_test_name}")
        target_link_libraries("${_test_name}" PRIVATE kernel32 user32 advapi32 shell32)
        if(_test_name STREQUAL "test_panel")
            target_link_libraries(test_panel PRIVATE gdi32)
        elseif(_test_name MATCHES "^test_script_errors")
            target_link_libraries("${_test_name}" PRIVATE bcrypt)
        endif()
        add_test(NAME "${_test_name}" COMMAND "${_test_name}")
    endforeach()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        foreach(_py_test
            test_manager_py.py
            test_error_log.py
            test_bundled_plugins.py
            test_settings_visibility.py
            test_sdk_matrix.py
        )
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/${_py_test}")
                get_filename_component(_py_name "${_py_test}" NAME_WE)
                add_test(
                    NAME "${_py_name}"
                    COMMAND "${Python3_EXECUTABLE}" -B -X utf8 "${CMAKE_CURRENT_SOURCE_DIR}/tests/${_py_test}"
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                )
            endif()
        endforeach()
    endif()
endif()
