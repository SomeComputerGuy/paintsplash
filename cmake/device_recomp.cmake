find_package(LLVM REQUIRED CONFIG PATHS ${PAINTSPLASH_LLVM_DIR}/lib/cmake/llvm NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
if(NOT LLVM_PACKAGE_VERSION STREQUAL "20.1.8")
  message(FATAL_ERROR "on-device recompiler needs LLVM 20.1.8 (tools/android/build-llvm.sh), found ${LLVM_PACKAGE_VERSION}")
endif()
message(STATUS "on-device recompiler: LLVM ${LLVM_PACKAGE_VERSION} from ${PAINTSPLASH_LLVM_DIR}")
include(cmake/recomp_inputs.cmake)
set(OPS_CLANG ${CMAKE_C_COMPILER})
if(APPLE)
  paintsplash_macos_recomp()
elseif(NOT ANDROID)
  if(WIN32)
    set(RECOMP_SYSTEM "w64-windows-gnu")
  else()
    set(RECOMP_SYSTEM "linux-gnu")
  endif()
  string(REPLACE "linux-android30" "${RECOMP_SYSTEM}" RECOMP_OPS_FLAGS "${RECOMP_OPS_FLAGS}")
  string(REPLACE "linux-android30" "${RECOMP_SYSTEM}" RECOMP_VERSION_EXTRA "${RECOMP_VERSION_EXTRA}")
endif()
set(PAINTSPLASH_LLVM_COMPONENTS core bitreader passes ${RECOMP_LLVM_TARGET} target mc
    orcjit jitlink orcshared orctargetprocess executionengine)
llvm_map_components_to_libnames(PAINTSPLASH_LLVM_LIBS ${PAINTSPLASH_LLVM_COMPONENTS})
target_sources(paintsplash PRIVATE runtime/src/recomp/emit.cpp runtime/src/recomp/locals.cpp runtime/src/recomp/compile.cpp
                            runtime/src/recomp/codegen.cpp runtime/src/recomp/build_code.cpp ${CMAKE_BINARY_DIR}/recomp_data.S)
set_source_files_properties(runtime/src/recomp/emit.cpp runtime/src/recomp/locals.cpp runtime/src/recomp/compile.cpp
                            runtime/src/recomp/codegen.cpp PROPERTIES
                            INCLUDE_DIRECTORIES "${LLVM_INCLUDE_DIRS}")
target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_RELEASE_MAPS=1 ${RECOMP_TARGET_DEFINE})
target_link_libraries(paintsplash PRIVATE ${PAINTSPLASH_LLVM_LIBS})
list(APPEND LIC_PARTS "LLVM (the on-device recompiler) and libc++|Apache-2.0 with LLVM Exceptions|${PAINTSPLASH_LLVM_DIR}/LICENSE.TXT")
set(OPS_BC ${CMAKE_BINARY_DIR}/ops.bc)
add_custom_command(OUTPUT ${OPS_BC}
  # relative paths: the bitcode records the source file name as given (embedded in the APK)
  COMMAND ${OPS_CLANG} ${RECOMP_OPS_FLAGS} -emit-llvm
          -c runtime/src/recomp/ops.c -Iruntime/include -o ${OPS_BC}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  DEPENDS runtime/src/recomp/ops.c runtime/include/ppc.h runtime/include/ppc_nan.h VERBATIM)
set(recomp_data_s
"    .section ${RODATA_SECTION}
    .balign 16
    .global ${SYMBOL_PREFIX}paintsplash_ops_bc, ${SYMBOL_PREFIX}paintsplash_ops_bc_end, ${SYMBOL_PREFIX}paintsplash_release_cs_eur, ${SYMBOL_PREFIX}paintsplash_release_cs_eur_end
${SYMBOL_PREFIX}paintsplash_release_cs_eur: .incbin \"${CMAKE_SOURCE_DIR}/tools/recomp/release_cs_eur.txt\"
${SYMBOL_PREFIX}paintsplash_release_cs_eur_end:
${SYMBOL_PREFIX}paintsplash_ops_bc: .incbin \"${OPS_BC}\"
${SYMBOL_PREFIX}paintsplash_ops_bc_end:
")
file(WRITE ${CMAKE_BINARY_DIR}/recomp_data.S "${recomp_data_s}")
set_source_files_properties(${CMAKE_BINARY_DIR}/recomp_data.S PROPERTIES OBJECT_DEPENDS
  "${OPS_BC};${CMAKE_SOURCE_DIR}/tools/recomp/release_cs_eur.txt")

target_sources(paintsplash PRIVATE runtime/src/recomp/loader.cpp)
# the code cache's version: the recompiler's sources, the instruction semantics (ops.c, the
# Cpu layout in ppc.h) and LLVM; the hook lists are hashed at runtime (loader.cpp)
set(RECOMP_VERSION_DEPENDS ${RECOMP_VERSION_FILES})
list(TRANSFORM RECOMP_VERSION_DEPENDS PREPEND ${CMAKE_SOURCE_DIR}/)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/recomp_version.h
  COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_BINARY_DIR}/recomp_version.h -DSRC=${CMAKE_SOURCE_DIR} "-DEXTRA=${RECOMP_VERSION_EXTRA}"
          -P ${CMAKE_SOURCE_DIR}/cmake/recomp_version.cmake
  DEPENDS ${RECOMP_VERSION_DEPENDS} ${CMAKE_SOURCE_DIR}/cmake/recomp_version.cmake ${CMAKE_SOURCE_DIR}/cmake/recomp_inputs.cmake VERBATIM)
set_source_files_properties(runtime/src/recomp/loader.cpp PROPERTIES
  INCLUDE_DIRECTORIES "${LLVM_INCLUDE_DIRS};${CMAKE_BINARY_DIR}" OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/recomp_version.h)
target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_DEVICE_RECOMP=1)
