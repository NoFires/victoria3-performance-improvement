# SPDX-License-Identifier: MIT
# Verify that repacking plugin.json and content_packs into a plugin directory
# preserves a pre-existing user-owned dispatch.user.ini override file.
file(REMOVE_RECURSE "${STAGING_DIR}")
file(MAKE_DIRECTORY "${STAGING_DIR}")
file(COPY_FILE "${PLUGIN_DIR}/dispatch_demo.dll" "${STAGING_DIR}/dispatch_demo.dll")

set(_override_file "${STAGING_DIR}/dispatch.user.ini")
set(_expected_override "; user-maintained override\n[preview]\nunits=39\n")
file(WRITE "${_override_file}" "${_expected_override}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PACKS_SRC}" "${STAGING_DIR}/content_packs"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "copy_directory failed: ${_rc}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}"
            "-DDLL=${STAGING_DIR}/dispatch_demo.dll"
            "-DMANIFEST=${MANIFEST_SRC}"
            -P "${MANIFEST_SCRIPT}"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "V3mfSdkManifest.cmake failed: ${_rc}")
endif()

if(NOT EXISTS "${_override_file}")
    message(FATAL_ERROR "dispatch.user.ini was deleted during repack")
endif()
file(READ "${_override_file}" _actual_override)
if(NOT _actual_override STREQUAL _expected_override)
    message(FATAL_ERROR "dispatch.user.ini was modified during repack")
endif()

file(READ "${STAGING_DIR}/plugin.json" _manifest_json)
string(JSON _sha GET "${_manifest_json}" dll_sha256)
string(LENGTH "${_sha}" _sha_len)
if(NOT _sha_len EQUAL 64)
    message(FATAL_ERROR "plugin.json dll_sha256 missing after repack")
endif()

execute_process(
    COMMAND "${TEST_EXE}" --override-dir "${STAGING_DIR}/" 39
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "test_dispatch --override-dir failed: ${_rc}")
endif()
