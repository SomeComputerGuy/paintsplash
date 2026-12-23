if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
  message(FATAL_ERROR "the macOS program is for Apple silicon only")
endif()
FetchContent_Declare(moltenvk URL https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar
                     URL_HASH SHA256=f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e SOURCE_SUBDIR none)
FetchContent_MakeAvailable(moltenvk)
set(MOLTENVK_LICENSE
  "MoltenVK (libMoltenVK.dylib in the app, with SPIRV-Cross, SPIRV-Tools and volk)|Apache-2.0|${moltenvk_SOURCE_DIR}/LICENSE"
  "cereal (part of MoltenVK)|BSD-3-Clause|${CMAKE_SOURCE_DIR}/licenses/LICENSE-cereal.txt")

function(paintsplash_macos target)
  target_sources(${target} PRIVATE runtime/src/android/selftest.cpp)
  set_source_files_properties(runtime/src/android/selftest.cpp PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")
  target_compile_definitions(${target} PRIVATE VK_USE_PLATFORM_METAL_EXT PAINTSPLASH_TARGET_MACOS="${CMAKE_OSX_DEPLOYMENT_TARGET}")
  target_link_options(${target} PRIVATE "-Wl,-exported_symbols_list,${CMAKE_SOURCE_DIR}/cmake/macos_exports.txt")
  set_target_properties(${target} PROPERTIES LINK_DEPENDS ${CMAKE_SOURCE_DIR}/cmake/macos_exports.txt
                        BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@executable_path/../Frameworks")
  add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${moltenvk_SOURCE_DIR}/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib
                     ${CMAKE_BINARY_DIR}/libMoltenVK.dylib VERBATIM)
endfunction()

function(paintsplash_macos_recomp)
  find_program(PAINTSPLASH_OPS_CLANG clang PATHS /opt/homebrew/opt/llvm@20/bin NO_DEFAULT_PATH REQUIRED)
  execute_process(COMMAND ${PAINTSPLASH_OPS_CLANG} --version OUTPUT_VARIABLE version COMMAND_ERROR_IS_FATAL ANY)
  if(version MATCHES "clang version ([0-9.]+)")
    set(clang ${CMAKE_MATCH_1})
  endif()
  if(NOT clang OR clang VERSION_GREATER LLVM_PACKAGE_VERSION)
    message(FATAL_ERROR "the instruction code needs clang ${LLVM_PACKAGE_VERSION} or older: ${PAINTSPLASH_OPS_CLANG}")
  endif()
  execute_process(COMMAND xcrun --sdk macosx --show-sdk-path OUTPUT_VARIABLE sdk OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(system arm64-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET})
  string(REPLACE "aarch64-linux-android30" "${system} -mcpu=generic" extra "${RECOMP_VERSION_EXTRA}")
  string(REPLACE "clang ${CMAKE_C_COMPILER_VERSION}" "clang ${clang}" extra "${extra}")
  list(TRANSFORM RECOMP_OPS_FLAGS REPLACE "aarch64-linux-android30" "${system}")
  set(OPS_CLANG ${PAINTSPLASH_OPS_CLANG} PARENT_SCOPE)
  set(RECOMP_OPS_FLAGS ${RECOMP_OPS_FLAGS} -mcpu=generic -isysroot ${sdk} PARENT_SCOPE)
  set(RECOMP_VERSION_EXTRA "${extra}" PARENT_SCOPE)
endfunction()
