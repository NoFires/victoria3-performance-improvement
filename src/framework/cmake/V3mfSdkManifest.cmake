# SPDX-License-Identifier: MIT
# Write only to the build output. Never bless a replacement in an installation.
get_filename_component(_dir "${DLL}" DIRECTORY)
get_filename_component(_name "${DLL}" NAME)
file(READ "${MANIFEST}" _json)
string(JSON _declared GET "${_json}" dll)
if(NOT _declared STREQUAL _name)
    message(FATAL_ERROR "plugin.json dll and target name disagree")
endif()
file(SHA256 "${DLL}" _digest)
string(JSON _json SET "${_json}" dll_sha256 "\"${_digest}\"")
file(WRITE "${_dir}/plugin.json" "${_json}\n")
