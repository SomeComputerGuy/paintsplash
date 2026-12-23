cmake_minimum_required(VERSION 3.20)
if(APPLE)
  project(paintsplash_recomp C CXX OBJCXX)
else()
  project(paintsplash_recomp C CXX ASM)
endif()
if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "The recompiled game requires Clang (musttail support); select clang/clang++")
endif()

# no paths of the build machine in the binaries (__FILE__ in checks, debug info, the ops.c bitcode):
# file names are relative to the repository
add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=" "-ffile-prefix-map=${CMAKE_BINARY_DIR}/=build/")
# Linux and Android on arm64: plain char is unsigned in that ABI, but signed on x86-64 and Apple
# arm64, where the runtime was written and tested (original project 2a54901)
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
  add_compile_options(-fsigned-char)
elseif(ANDROID_ABI STREQUAL "x86_64" OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_compile_options(-fno-strict-float-cast-overflow)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# The game code: either recompiled on the PC (tools/recomp/recomp.py -> build/gen, linked in), or,
# for an APK without game code, recompiled on the device and loaded at startup (runtime/src/recomp)
option(PAINTSPLASH_DEVICE_RECOMP "Android: no build/gen; the app recompiles the game from the user's .wua archive" OFF)
option(PAINTSPLASH_DESKTOP "Linux: the program (else only the tool recomp_llvm)" OFF)
option(PAINTSPLASH_PUBLIC_RELEASE "A published release: developer exports (shader template) off" OFF)
set(GEN_DIR ${CMAKE_SOURCE_DIR}/build/gen CACHE PATH "recompiler output")
option(PAINTSPLASH_PPC_TRACE "game code checks the function-entry trace switch" ON)
if(NOT PAINTSPLASH_DEVICE_RECOMP AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN_DIR}/code_*.c)
  if(NOT GEN_SOURCES)
    message(FATAL_ERROR "no generated code in ${GEN_DIR}; run tools/recomp/recomp.py first")
  endif()

  # testing the LLVM recompiler (runtime/src/recomp, runtime/tools/recomp_llvm.cpp): its object files
  # replace the C functions; the function table and import stubs still come from GEN_DIR
  set(GEN_OBJECTS "" CACHE PATH "directory of code_*.o from recomp_llvm (instead of GEN_DIR/code_*.c)")
  if(GEN_OBJECTS)
    file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN_OBJECTS}/code_*.o)
    set_source_files_properties(${GEN_SOURCES} PROPERTIES EXTERNAL_OBJECT TRUE)
  endif()
  add_library(gamecode STATIC ${GEN_SOURCES} ${GEN_DIR}/table.c ${GEN_DIR}/imports.c)
  target_include_directories(gamecode PUBLIC runtime/include ${GEN_DIR})
  # exact FP semantics: no contraction into FMA, no fast-math
  target_compile_options(gamecode PRIVATE -O3 -ffp-contract=off -fno-strict-aliasing -fwrapv -w)
  if(NOT PAINTSPLASH_PPC_TRACE)
    target_compile_definitions(gamecode PRIVATE PPC_NO_TRACE=1)
  endif()
  if(APPLE)
    target_compile_options(gamecode PRIVATE -mcpu=apple-m1)
  endif()
endif()

set(PAINTSPLASH_PGO_GENERATE "" CACHE PATH "write PGO profiles to this folder")
set(PAINTSPLASH_PGO_USE "" CACHE FILEPATH "optimize with this merged .profdata")
set(PAINTSPLASH_PGO_CS_GENERATE "" CACHE PATH "with PAINTSPLASH_PGO_USE: write context-sensitive PGO profiles to this folder")
option(PAINTSPLASH_PGO_GAMECODE "apply PGO to the game code too" OFF)
if(PAINTSPLASH_PGO_CS_GENERATE AND PAINTSPLASH_PGO_USE)
  set(PGO_FLAGS -fprofile-use=${PAINTSPLASH_PGO_USE} -fcs-profile-generate=${PAINTSPLASH_PGO_CS_GENERATE}
                -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
  set(PGO_LINK -fcs-profile-generate=${PAINTSPLASH_PGO_CS_GENERATE})
  add_compile_definitions(PAINTSPLASH_PGO_GENERATE_BUILD=1)
elseif(PAINTSPLASH_PGO_GENERATE)
  set(PGO_FLAGS -fprofile-generate=${PAINTSPLASH_PGO_GENERATE})
  set(PGO_LINK ${PGO_FLAGS})
  add_compile_definitions(PAINTSPLASH_PGO_GENERATE_BUILD=1)
elseif(PAINTSPLASH_PGO_USE)
  set(PGO_FLAGS -fprofile-use=${PAINTSPLASH_PGO_USE} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
  set(PGO_LINK -fprofile-use=${PAINTSPLASH_PGO_USE})
endif()
if(PGO_FLAGS)
  add_compile_options(${PGO_FLAGS})
  add_link_options(${PGO_LINK})
  if(PAINTSPLASH_PGO_GAMECODE AND TARGET gamecode)
    target_compile_options(gamecode PRIVATE ${PGO_FLAGS})
  endif()
endif()

# ---- vendored Cemu GPU pieces (MPL-2.0): address library + shader decompiler (MSL for Metal, GLSL for Vulkan)
set(CEMU_DIR ${CMAKE_SOURCE_DIR}/runtime/third_party/cemu)
file(GLOB_RECURSE CEMU_SOURCES CONFIGURE_DEPENDS ${CEMU_DIR}/*.cpp)
if(NOT APPLE)
  list(FILTER CEMU_SOURCES EXCLUDE REGEX "LatteDecompilerEmitMSL")
endif()
add_library(cemu_latte STATIC ${CEMU_SOURCES})
target_include_directories(cemu_latte PUBLIC ${CEMU_DIR} ${CEMU_DIR}/Cafe ${CMAKE_SOURCE_DIR}/runtime/third_party/fmt/include)
target_compile_options(cemu_latte PRIVATE "SHELL:-include ${CEMU_DIR}/cemu_shim.h")
if(APPLE)
  target_include_directories(cemu_latte PUBLIC ${CMAKE_SOURCE_DIR}/runtime/third_party/metal-cpp)
  target_compile_definitions(cemu_latte PUBLIC ENABLE_METAL=1)
else()
  target_compile_definitions(cemu_latte PUBLIC ENABLE_VULKAN=1)
endif()
target_compile_options(cemu_latte PRIVATE -w -O2)

# ---- vendored zstd 1.5.7 (BSD): Cemu .wua archives (runtime/src/disc/wua.cpp) and save states
# (savestate.cpp); without its multithreaded compressor
set(ZSTD_DIR ${CMAKE_SOURCE_DIR}/runtime/third_party/zstd/lib)
file(GLOB ZSTD_SOURCES CONFIGURE_DEPENDS ${ZSTD_DIR}/common/*.c ${ZSTD_DIR}/decompress/*.c ${ZSTD_DIR}/compress/*.c)
add_library(zstd_dec STATIC ${ZSTD_SOURCES})
target_include_directories(zstd_dec PUBLIC ${ZSTD_DIR})
target_compile_definitions(zstd_dec PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0)
target_compile_options(zstd_dec PRIVATE -w -O2)

set(LZMA920_DIR ${CMAKE_SOURCE_DIR}/runtime/third_party/lzma920)
add_library(lzma920_dec STATIC ${LZMA920_DIR}/LzmaDec.c ${LZMA920_DIR}/Lzma2Dec.c)
target_include_directories(lzma920_dec PUBLIC ${LZMA920_DIR})
target_compile_options(lzma920_dec PRIVATE -w -O2)

set(PAINTSPLASH_VERSION "" CACHE STRING "release version shown in reports and logs (default: from git describe)")
set(PAINTSPLASH_COMMIT "" CACHE STRING "commit reported by the build (default: from git, -dirty with local changes)")
set(PAINTSPLASH_BUILD_INFO ${CMAKE_BINARY_DIR}/generated/build_info.cpp)
add_custom_target(paintsplash_build_info
  COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${PAINTSPLASH_BUILD_INFO} "-DVERSION=${PAINTSPLASH_VERSION}" "-DCOMMIT=${PAINTSPLASH_COMMIT}"
          -P ${CMAKE_SOURCE_DIR}/cmake/BuildInfo.cmake
  BYPRODUCTS ${PAINTSPLASH_BUILD_INFO}
  COMMENT "Build info (version, commit)" VERBATIM)

# ---- runtime sources shared by both platforms
# GX2 and HLE sources are compiled into the final binary (not a static library) so their strong
# definitions replace the generated weak import stubs.
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS runtime/src/*.cpp runtime/src/*.c runtime/src/hle/*.cpp runtime/src/disc/*.cpp)
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "audio_(out_(coreaudio|aaudio|sdl)|queue)\\.cpp$")
# the macOS controls window's mapping (macOS key codes); Android maps input in runtime/src/android
if(NOT APPLE)
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/input_map\\.cpp$")
endif()
list(APPEND RUNTIME_SOURCES ${PAINTSPLASH_BUILD_INFO})
file(GLOB GX2_SOURCES CONFIGURE_DEPENDS runtime/src/gx2/*.cpp)
set(SHARED_GFX_SOURCES runtime/src/gfx/shader_headstart.cpp)

if(APPLE)
  # ---- macOS: the game executable, native GX2 on Metal
  file(GLOB GFX_SOURCES CONFIGURE_DEPENDS runtime/src/gfx/*.mm)
  set_source_files_properties(${GX2_SOURCES} ${GFX_SOURCES} ${SHARED_GFX_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")
  set_source_files_properties(${GFX_SOURCES} PROPERTIES COMPILE_FLAGS "-fobjc-arc")

  add_executable(paintsplash ${RUNTIME_SOURCES} runtime/src/audio_out_coreaudio.cpp ${GX2_SOURCES} ${GFX_SOURCES} ${SHARED_GFX_SOURCES})
  add_dependencies(paintsplash paintsplash_build_info)
  target_include_directories(paintsplash PRIVATE runtime/include runtime/src runtime/src/gx2)
  target_compile_options(paintsplash PRIVATE -Wall -Wno-unused-function -Wno-unused-variable -ffp-contract=off)
  find_package(ZLIB REQUIRED)
  target_link_libraries(paintsplash PRIVATE gamecode cemu_latte ZLIB::ZLIB
    "-framework Metal" "-framework QuartzCore" "-framework AppKit" "-framework Foundation" "-framework ImageIO" "-framework UniformTypeIdentifiers" "-framework GameController" "-framework Carbon" "-framework AudioToolbox" "-framework CoreAudio" compression)

  add_executable(shadertest runtime/tools/shadertest.cpp runtime/src/gx2/gx2_shader_regs.cpp)
  target_include_directories(shadertest PRIVATE runtime/include runtime/src runtime/src/gx2)
  target_link_libraries(shadertest PRIVATE cemu_latte)
  target_compile_options(shadertest PRIVATE "SHELL:-include ${CEMU_DIR}/cemu_shim.h")

  # controls mapping unit tests (runtime/src/input_map.cpp)
  add_executable(input_map_test runtime/tools/input_map_test.cpp runtime/src/input_map.cpp)
  target_include_directories(input_map_test PRIVATE runtime/src)

elseif(ANDROID)
  include(cmake/vulkan_parts.cmake NO_POLICY_SCOPE)
  FetchContent_Declare(adrenotools GIT_REPOSITORY https://github.com/bylaws/libadrenotools.git
                       GIT_TAG 8fae8ce254dfc1344527e05301e43f37dea2df80 GIT_SUBMODULES_RECURSE TRUE
                       PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch_adrenotools.cmake)
  if(NOT CMAKE_ANDROID_ARCH_ABI)
    set(CMAKE_ANDROID_ARCH_ABI ${ANDROID_ABI})  # libadrenotools checks it
  endif()
  FetchContent_MakeAvailable(glslang vma volk)
  if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    FetchContent_MakeAvailable(adrenotools)
    set(ADRENOTOOLS adrenotools)
  endif()
  # liblzma for 7z archives (LZMA/LZMA2) in the mod pack import: library only
  FetchContent_Declare(xz URL https://github.com/tukaani-project/xz/archive/refs/tags/v5.8.1.tar.gz
                       URL_HASH SHA256=bdbc23fbf9098843357e71e49685724fda2c320c29cb1b25fd90505f14bb0b3d)
  foreach(opt XZ_NLS XZ_DOC XZ_TOOL_XZ XZ_TOOL_XZDEC XZ_TOOL_LZMADEC XZ_TOOL_LZMAINFO XZ_TOOL_SCRIPTS XZ_DOXYGEN)
    set(${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(xz)
  # libarchive's find_package(LibLZMA) takes these as found (no library file exists at configure time;
  # its try-compile checks then fail quietly: LZMA_API_STATIC is a Windows matter, the MT encoder unused)
  set(LIBLZMA_INCLUDE_DIR ${xz_SOURCE_DIR}/src/liblzma/api CACHE PATH "" FORCE)
  set(LIBLZMA_LIBRARY liblzma CACHE STRING "" FORCE)
  foreach(v LIBLZMA_HAS_AUTO_DECODER LIBLZMA_HAS_EASY_ENCODER LIBLZMA_HAS_LZMA_PRESET)
    set(${v} 1 CACHE INTERNAL "")
  endforeach()
  # mod pack import (runtime/src/android/archive.cpp): zip, RAR 4/5 and 7z archives, read only, no crypto
  FetchContent_Declare(libarchive URL https://github.com/libarchive/libarchive/archive/refs/tags/v3.7.7.tar.gz
                       URL_HASH SHA256=fa62384995e8aa4f5a901c184fb5c91e56a29e24c05b6881a7f8fd5bbea694d2)
  foreach(opt ENABLE_MBEDTLS ENABLE_NETTLE ENABLE_OPENSSL ENABLE_LIBB2 ENABLE_LZ4 ENABLE_LZO ENABLE_ZSTD ENABLE_BZip2
              ENABLE_LIBXML2 ENABLE_EXPAT ENABLE_PCREPOSIX ENABLE_PCRE2POSIX ENABLE_LIBGCC ENABLE_CNG ENABLE_TAR ENABLE_CPIO ENABLE_CAT
              ENABLE_UNZIP ENABLE_XATTR ENABLE_ACL ENABLE_ICONV ENABLE_TEST ENABLE_INSTALL ENABLE_COVERAGE ENABLE_WERROR)
    set(${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(ENABLE_ZLIB ON CACHE BOOL "" FORCE)
  set(ENABLE_LZMA ON CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)  # libarchive 3.7 declares an older minimum, which CMake 4 refuses
  FetchContent_MakeAvailable(libarchive)
  unset(CMAKE_POLICY_VERSION_MINIMUM)

  file(GLOB VK_SOURCES CONFIGURE_DEPENDS runtime/src/vk/*.cpp)
  file(GLOB ANDROID_SOURCES CONFIGURE_DEPENDS runtime/src/android/*.cpp)
  set_source_files_properties(${GX2_SOURCES} ${VK_SOURCES} ${ANDROID_SOURCES} ${SHARED_GFX_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")

  # the runtime's own shaders (runtime/shaders), compiled to SPIR-V here with the NDK's glslc: the
  # sources include the words as numbers ("<name>.inc"), so no shader is compiled at start
  file(GLOB GLSLC_DIRS LIST_DIRECTORIES true "${ANDROID_NDK}/shader-tools/*")
  find_program(GLSLC glslc HINTS ${GLSLC_DIRS} NO_CMAKE_FIND_ROOT_PATH REQUIRED)
  include(cmake/own_shaders.cmake)

  add_library(paintsplash SHARED ${RUNTIME_SOURCES} runtime/src/audio_out_aaudio.cpp runtime/src/audio_queue.cpp ${GX2_SOURCES} ${VK_SOURCES} ${ANDROID_SOURCES}
                          ${SHARED_GFX_SOURCES} ${volk_SOURCE_DIR}/volk.c ${SPV_INCS}
                          runtime/src/recomp/program.cpp runtime/src/recomp/decode.cpp)
  add_dependencies(paintsplash paintsplash_build_info)
  target_include_directories(paintsplash PRIVATE runtime/include runtime/src runtime/src/gx2 ${vma_SOURCE_DIR}/include ${glslang_SOURCE_DIR}
                                          ${volk_SOURCE_DIR} ${CMAKE_BINARY_DIR}/shaders)
  # no Vulkan prototypes: every vk* call goes through volk's function pointers
  target_compile_definitions(paintsplash PRIVATE VK_NO_PROTOTYPES VK_USE_PLATFORM_ANDROID_KHR VMA_STATIC_VULKAN_FUNCTIONS=0
                                      VMA_DYNAMIC_VULKAN_FUNCTIONS=1 VMA_VULKAN_VERSION=1001000)  # Vulkan 1.1 entry points only
  if(PAINTSPLASH_PUBLIC_RELEASE)
    target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_PUBLIC_RELEASE=1)
  endif()
  target_compile_options(paintsplash PRIVATE -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-private-field
                                      -Wno-nullability-completeness -Wno-mismatched-tags -ffp-contract=off)
  # 16 KiB page devices (Android 15+); -Bsymbolic: calls between the recompiled functions bind
  # directly instead of through the PLT (their names stay exported for backtraces)
  target_link_options(paintsplash PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,-Bsymbolic")
  target_link_libraries(paintsplash PRIVATE cemu_latte glslang glslang-default-resource-limits SPIRV
                                     ${ADRENOTOOLS} archive_static android jnigraphics nativewindow log aaudio mediandk z dl)
  target_include_directories(paintsplash PRIVATE ${libarchive_SOURCE_DIR}/libarchive)
  if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    add_dependencies(paintsplash main_hook hook_impl)
    foreach(t main_hook hook_impl)
      target_link_options(${t} PRIVATE "-Wl,-z,max-page-size=16384")
    endforeach()
  endif()
  if(NOT PAINTSPLASH_DEVICE_RECOMP)
    target_link_libraries(paintsplash PRIVATE gamecode)
  endif()

  add_custom_command(TARGET paintsplash POST_BUILD COMMAND bash ${CMAKE_SOURCE_DIR}/tools/android/audit_page_size.sh $<TARGET_FILE:paintsplash> VERBATIM)
  if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    add_custom_command(TARGET paintsplash POST_BUILD COMMAND bash ${CMAKE_SOURCE_DIR}/tools/android/audit_page_size.sh $<TARGET_FILE:main_hook> $<TARGET_FILE:hook_impl> VERBATIM)
  endif()

  # ---- the licenses of everything in the APK, shown in the app (About and licenses)
  if(ADRENOTOOLS)
    set(ADRENOTOOLS_LICENSE "libadrenotools|BSD-2-Clause|${adrenotools_SOURCE_DIR}/LICENSE")
    set(LINKERNSBYPASS_LICENSE "linkernsbypass (part of libadrenotools)|BSD-2-Clause|${adrenotools_SOURCE_DIR}/lib/linkernsbypass/LICENSE")
  endif()
  set(LIC_PARTS
    "This project|MPL-2.0|${CMAKE_SOURCE_DIR}/LICENSE"
    "Cemu (GPU address library, shader decompiler, PPC assembler and graphic pack patches, in runtime/third_party/cemu)|MPL-2.0 (same license text as this project)|"
    "fast_float (number parsing in Cemu's expression parser)|MIT or Apache-2.0 (notice in runtime/third_party/cemu/Common/unix/fast_float.h)|"
    "{fmt}|MIT|${CMAKE_SOURCE_DIR}/runtime/third_party/fmt/LICENSE"
    "Zstandard (zstd: .wua archives, save states)|BSD-3-Clause|${CMAKE_SOURCE_DIR}/runtime/third_party/zstd/LICENSE"
    "LZMA SDK 9.20 decoder (runtime/third_party/lzma920)|Public domain|${CMAKE_SOURCE_DIR}/runtime/third_party/lzma920/LICENSE.txt"
    "glslang|BSD-3-Clause and others|${glslang_SOURCE_DIR}/LICENSE.txt"
    "Vulkan Memory Allocator|MIT|${vma_SOURCE_DIR}/LICENSE.txt"
    "volk|MIT|${volk_SOURCE_DIR}/LICENSE.md"
    ${ADRENOTOOLS_LICENSE}
    "libarchive (mod pack archives: zip, RAR, 7z)|BSD-2-Clause|${libarchive_SOURCE_DIR}/COPYING"
    "liblzma from XZ Utils (7z mod pack archives)|0BSD|${xz_SOURCE_DIR}/COPYING.0BSD"
    ${LINKERNSBYPASS_LICENSE}
    "Color Splash Improve Performance graphic pack (bundled in the app, Mods)|CC0-1.0|${CMAKE_SOURCE_DIR}/licenses/LICENSE-CC0.txt")
  if(PAINTSPLASH_BUNDLED_TURNIP)
    list(APPEND LIC_PARTS "Mesa Turnip (the bundled GPU driver)|MIT|${CMAKE_SOURCE_DIR}/runtime/third_party/mesa-turnip/LICENSE")
  endif()
  if(CMAKE_ANDROID_ARCH_ABI STREQUAL "x86_64")
    set(PAINTSPLASH_RECOMP_TARGET x86_64)
    set(LLVM_BUILD llvm-x86_64)
  else()
    set(PAINTSPLASH_RECOMP_TARGET aarch64)
    set(LLVM_BUILD llvm)
  endif()
  set(PAINTSPLASH_LLVM_DIR ${CMAKE_SOURCE_DIR}/build/${LLVM_BUILD}/install CACHE PATH "LLVM built for Android (tools/android/build-llvm.sh)")
  if(PAINTSPLASH_DEVICE_RECOMP AND EXISTS ${PAINTSPLASH_LLVM_DIR}/lib/cmake/llvm/LLVMConfig.cmake)
    include(cmake/device_recomp.cmake)
  elseif(PAINTSPLASH_DEVICE_RECOMP)
    message(FATAL_ERROR "PAINTSPLASH_DEVICE_RECOMP needs LLVM in ${PAINTSPLASH_LLVM_DIR} (tools/android/build-llvm.sh)")
  endif()

  set(lic "Paint Splash: an unofficial fan project, not affiliated with or endorsed by Nintendo.\n")
  if(PAINTSPLASH_DEVICE_RECOMP)
    string(APPEND lic "This app contains no code or data from the game; it works with your own copy, from which it extracts the files and builds the game code on this device.\n")
  endif()
  string(APPEND lic "Source code: https://github.com/SomeComputerGuy/paintsplash (based on https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp and https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid)\n\nThis app contains:\n")
  foreach(part ${LIC_PARTS})
    string(REPLACE "|" ";" f "${part}")
    list(GET f 0 what)
    list(GET f 1 license)
    string(APPEND lic "- ${what}: ${license}\n")
  endforeach()
  foreach(part ${LIC_PARTS})
    string(REPLACE "|" ";" f "${part}")
    list(GET f 0 what)
    list(LENGTH f n)
    if(n GREATER 2)
      list(GET f 2 file)
      if(file)
        if(NOT EXISTS ${file})
          message(FATAL_ERROR "license file missing: ${file}")
        endif()
        file(READ ${file} text)
        string(APPEND lic "\n\n==== ${what} ====\n\n${text}")
      endif()
    endif()
  endforeach()
  file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/licenses.txt CONTENT "${lic}" @ONLY)
  file(WRITE ${CMAKE_BINARY_DIR}/licenses.S
"    .section .rodata
    .global paintsplash_licenses, paintsplash_licenses_end
paintsplash_licenses: .incbin \"${CMAKE_BINARY_DIR}/licenses.txt\"
paintsplash_licenses_end:
")
  set_source_files_properties(${CMAKE_BINARY_DIR}/licenses.S PROPERTIES OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/licenses.txt)
  target_sources(paintsplash PRIVATE ${CMAKE_BINARY_DIR}/licenses.S)

elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PAINTSPLASH_DESKTOP)
  include(cmake/desktop.cmake NO_POLICY_SCOPE)

elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(LLVM REQUIRED CONFIG)
  if(NOT LLVM_PACKAGE_VERSION STREQUAL "20.1.8")
    message(FATAL_ERROR "recomp_llvm needs LLVM 20.1.8, found ${LLVM_PACKAGE_VERSION}")
  endif()
  set(PAINTSPLASH_RECOMP_TARGET aarch64 CACHE STRING "CPU recomp_llvm compiles for: aarch64 or x86_64")
  include(cmake/recomp_inputs.cmake)
  llvm_map_components_to_libnames(PAINTSPLASH_LLVM_LIBS core bitreader passes ${RECOMP_LLVM_TARGET} target mc)
  file(WRITE ${CMAKE_BINARY_DIR}/recomp_maps.S
"    .section .rodata
    .global paintsplash_release_cs_eur, paintsplash_release_cs_eur_end
paintsplash_release_cs_eur: .incbin \"${CMAKE_SOURCE_DIR}/tools/recomp/release_cs_eur.txt\"
paintsplash_release_cs_eur_end:
")
  set_source_files_properties(${CMAKE_BINARY_DIR}/recomp_maps.S PROPERTIES OBJECT_DEPENDS
      "${CMAKE_SOURCE_DIR}/tools/recomp/release_cs_eur.txt")
  add_executable(recomp_llvm runtime/tools/recomp_llvm.cpp runtime/src/recomp/program.cpp runtime/src/recomp/decode.cpp
                              runtime/src/recomp/emit.cpp runtime/src/recomp/locals.cpp runtime/src/recomp/compile.cpp
                              runtime/src/recomp/codegen.cpp runtime/src/release.cpp runtime/src/disc/crypto.cpp runtime/src/gameid.cpp runtime/src/sha256.cpp ${CMAKE_BINARY_DIR}/recomp_maps.S)
  target_compile_definitions(recomp_llvm PRIVATE PAINTSPLASH_RELEASE_MAPS=1 ${RECOMP_TARGET_DEFINE})
  target_include_directories(recomp_llvm PRIVATE runtime/include runtime/src ${LLVM_INCLUDE_DIRS})
  find_package(ZLIB REQUIRED)
  target_link_libraries(recomp_llvm PRIVATE ${PAINTSPLASH_LLVM_LIBS} ZLIB::ZLIB)

else()
  message(FATAL_ERROR "supported targets: macOS (Metal), Android and Linux (Vulkan); see README.md")
endif()
if(TARGET paintsplash)
  target_link_libraries(paintsplash PRIVATE zstd_dec lzma920_dec)
endif()
