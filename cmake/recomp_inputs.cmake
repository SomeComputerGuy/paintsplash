set(RECOMP_VERSION_FILES runtime/src/game_functions.h runtime/src/gameid.cpp runtime/src/gameid.h runtime/src/guest_map.h runtime/src/recomp/codegen.cpp
    runtime/src/recomp/codegen.h runtime/src/recomp/decode.cpp runtime/src/recomp/decode.h runtime/src/recomp/emit.cpp
    runtime/src/recomp/emit.h runtime/src/recomp/fences.h runtime/src/recomp/locals.cpp runtime/src/recomp/locals.h runtime/src/recomp/ops.c
    runtime/src/recomp/program.cpp runtime/src/recomp/program.h runtime/src/rpx_inflate.h runtime/src/release.cpp
    runtime/src/release.h runtime/include/ppc.h runtime/include/ppc_nan.h runtime/include/recomp_table.h
    runtime/src/recomp/target.h tools/recomp/release_cs_eur.txt)
set(RECOMP_CODEGEN_FILES runtime/src/recomp/codegen.cpp runtime/src/recomp/codegen.h runtime/src/recomp/locals.cpp
    runtime/src/recomp/locals.h runtime/src/recomp/target.h runtime/include/ppc.h runtime/include/ppc_nan.h)
if(PAINTSPLASH_RECOMP_TARGET STREQUAL "x86_64")
  set(RECOMP_LLVM_TARGET x86codegen x86desc x86info)
  set(RECOMP_TARGET_DEFINE PAINTSPLASH_TARGET_X86_64=1)
  set(RECOMP_OPS_FLAGS --target=x86_64-linux-android30 -march=x86-64-v2)
else()
  set(RECOMP_LLVM_TARGET aarch64codegen aarch64desc aarch64info)
  set(RECOMP_TARGET_DEFINE)
  set(RECOMP_OPS_FLAGS --target=aarch64-linux-android30)
endif()
list(APPEND RECOMP_OPS_FLAGS -O2 -ffp-contract=off -fno-strict-aliasing -fwrapv)
list(JOIN RECOMP_OPS_FLAGS " " ops_flags)
set(RECOMP_VERSION_EXTRA "LLVM ${LLVM_PACKAGE_VERSION} clang ${CMAKE_C_COMPILER_VERSION} ops ${ops_flags}")
