// Data only. Use the OS system root, independent of the build PC's drive
// or Windows folder name. No delayed lookup in a version query or DllMain.
// The installer checks this exact system library before touching game files.
.section .idata$2,"w"
.rva version_lookup
.long 0,0
.rva version_path,version_addresses
.section .idata$4,"w"
version_lookup:
.section .idata$5,"w"
version_addresses:

.macro system_version_export name
.section .idata$4,"w"
.rva version_name_\name
.long 0
.section .idata$5,"w"
.global v3_system_\name
v3_system_\name:
.rva version_name_\name
.long 0
.section .idata$6,"w"
.balign 2
version_name_\name:
.short 0
.asciz "\name"
.endm

#define V3_API(name) system_version_export name
#include "chain_exports.inc"
#undef V3_API
.section .idata$4,"w"
.quad 0
.section .idata$5,"w"
.quad 0
.section .idata$7,"w"
version_path:
.asciz "\\\\?\\GLOBALROOT\\SystemRoot\\System32\\version.dll"
