# PSP-1000 (32 MB) build. Release flags are set to -Os from the command line (CMake appends -O3 after the toolchain).
# No --gc-sections: it drops the .sceStub/.rodata.sceNid sections psp-fixup-imports needs.
include("${CMAKE_CURRENT_LIST_DIR}/PspToolchain.cmake")
