set(RECOMP_VERSION_FILES runtime/src/gameid.cpp runtime/src/gameid.h runtime/src/guest_map.h runtime/src/recomp/codegen.cpp
    runtime/src/recomp/codegen.h runtime/src/recomp/decode.cpp runtime/src/recomp/decode.h runtime/src/recomp/emit.cpp
    runtime/src/recomp/emit.h runtime/src/recomp/locals.cpp runtime/src/recomp/locals.h runtime/src/recomp/ops.c
    runtime/src/recomp/program.cpp runtime/src/recomp/program.h runtime/src/rpx_inflate.h runtime/src/release.cpp
    runtime/src/release.h runtime/include/ppc.h runtime/include/ppc_nan.h runtime/include/recomp_table.h)
set(RECOMP_OPS_FLAGS --target=aarch64-linux-android30 -O2 -ffp-contract=off -fno-strict-aliasing -fwrapv)
if(PAINTSPLASH_PPC_NAN_PROPAGATION)
  list(APPEND RECOMP_OPS_FLAGS -DPPC_NAN_PROPAGATION=1)
endif()
list(JOIN RECOMP_OPS_FLAGS " " ops_flags)
set(RECOMP_VERSION_EXTRA "LLVM ${LLVM_PACKAGE_VERSION} clang ${CMAKE_C_COMPILER_VERSION} ops ${ops_flags}")
