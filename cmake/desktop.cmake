if(APPLE)
  set(OLDEST_CLANG 17)
else()
  set(OLDEST_CLANG 18)
endif()
if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS OLDEST_CLANG)
  message(FATAL_ERROR "clang ${OLDEST_CLANG} or newer is needed: older ones break functions that return a value with preserve_most (threads.cpp, ppc_entry)")
endif()
include(cmake/vulkan_parts.cmake NO_POLICY_SCOPE)
FetchContent_Declare(vulkan_headers URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz
                     URL_HASH SHA256=e5c30210ffe513138552c12f5e3cc98224c9982df6ed93a4b7c76e7a8524ac1e SOURCE_SUBDIR none)
FetchContent_MakeAvailable(glslang vma volk vulkan_headers)
option(PAINTSPLASH_SYSTEM_SDL "use the system's SDL3 instead of building it" OFF)
if(PAINTSPLASH_SYSTEM_SDL)
  find_package(SDL3 3.4 REQUIRED CONFIG)
else()
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  foreach(o SDL_TEST_LIBRARY SDL_TESTS SDL_EXAMPLES SDL_INSTALL SDL_CAMERA)
    set(${o} OFF CACHE BOOL "" FORCE)
  endforeach()
  FetchContent_Declare(SDL3 URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
                       URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
  FetchContent_MakeAvailable(SDL3)
  set(SDL_LICENSE "SDL|Zlib|${SDL3_SOURCE_DIR}/LICENSE.txt")
endif()
if(WIN32)
  enable_language(RC)
  include(cmake/windows.cmake NO_POLICY_SCOPE)
else()
  find_package(ZLIB REQUIRED)
endif()
include(cmake/archives.cmake NO_POLICY_SCOPE)
target_link_libraries(cemu_latte PUBLIC ZLIB::ZLIB)
find_program(GLSLC glslc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(PAGE_SHADERS page.vert page.frag)
include(cmake/own_shaders.cmake)

file(GLOB VK_SOURCES CONFIGURE_DEPENDS runtime/src/vk/*.cpp)
list(FILTER VK_SOURCES EXCLUDE REGEX "/vk_vsync\\.cpp$")
file(GLOB DESKTOP_SOURCES CONFIGURE_DEPENDS runtime/src/desktop/*.cpp)
list(APPEND DESKTOP_SOURCES runtime/src/android/input_android.cpp runtime/src/android/game_check.cpp runtime/src/android/game_archive.cpp runtime/src/android/menu_bg.cpp
     runtime/src/android/ui_icons.cpp runtime/src/android/unpack.cpp runtime/src/android/level_map.cpp runtime/src/android/level_ground.cpp
     runtime/src/android/level_walk.cpp runtime/src/android/level_scene.cpp)
set_source_files_properties(${GX2_SOURCES} ${VK_SOURCES} ${DESKTOP_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")
add_executable(paintsplash ${RUNTIME_SOURCES} runtime/src/audio_out_sdl.cpp runtime/src/audio_queue.cpp ${GX2_SOURCES} ${VK_SOURCES}
                           ${DESKTOP_SOURCES} ${volk_SOURCE_DIR}/volk.c ${SPV_INCS}
                           runtime/src/recomp/program.cpp runtime/src/recomp/decode.cpp)
add_dependencies(paintsplash paintsplash_build_info)
target_include_directories(paintsplash PRIVATE runtime/include runtime/src runtime/src/gx2 ${vma_SOURCE_DIR}/include ${glslang_SOURCE_DIR}
                           ${volk_SOURCE_DIR} ${vulkan_headers_SOURCE_DIR}/include ${CMAKE_BINARY_DIR}/shaders)
target_include_directories(paintsplash PRIVATE ${libarchive_SOURCE_DIR}/libarchive)
target_compile_definitions(paintsplash PRIVATE VK_NO_PROTOTYPES VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1 VMA_VULKAN_VERSION=1001000)
target_compile_options(paintsplash PRIVATE -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-private-field -Wno-nullability-completeness
                       -Wno-mismatched-tags -ffp-contract=off)
if(WIN32)
  paintsplash_windows(paintsplash)
elseif(APPLE)
  include(cmake/macos.cmake)
  paintsplash_macos(paintsplash)
else()
  target_link_options(paintsplash PRIVATE "-Wl,--dynamic-list=${CMAKE_SOURCE_DIR}/cmake/desktop_exports.txt" "-Wl,--exclude-libs,ALL" "-Wl,-z,noexecstack")
  set_target_properties(paintsplash PROPERTIES LINK_DEPENDS ${CMAKE_SOURCE_DIR}/cmake/desktop_exports.txt)
endif()
option(PAINTSPLASH_UPDATES "a published release: it can look for newer ones and install them" OFF)
set_source_files_properties(runtime/src/desktop/update_install.cpp PROPERTIES COMPILE_OPTIONS "")
add_executable(shader_test EXCLUDE_FROM_ALL runtime/tools/shader_test.cpp)
target_include_directories(shader_test PRIVATE runtime/src)
target_link_libraries(shader_test PRIVATE glslang glslang-default-resource-limits SPIRV)
add_executable(update_test EXCLUDE_FROM_ALL runtime/tools/update_test.cpp runtime/src/desktop/update_install.cpp runtime/src/folders.cpp runtime/src/crash_info.cpp
               $<IF:$<BOOL:${WIN32}>,runtime/src/platform_windows.cpp,runtime/src/platform.cpp>)
target_include_directories(update_test PRIVATE runtime/include runtime/src ${libarchive_SOURCE_DIR}/libarchive)
target_link_libraries(update_test PRIVATE zstd_dec archive_static ZLIB::ZLIB ${CMAKE_DL_LIBS})
if(WIN32)
  windows_program(update_test)
  file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/update_test.rc CONTENT "1 24 \"${CMAKE_SOURCE_DIR}/runtime/src/windows/paintsplash.manifest\"\n" @ONLY)
  target_sources(update_test PRIVATE ${CMAKE_BINARY_DIR}/update_test.rc)
endif()
if(PAINTSPLASH_UPDATES)
  set_source_files_properties(runtime/src/desktop/updater.cpp PROPERTIES COMPILE_DEFINITIONS PAINTSPLASH_UPDATES)
endif()
target_link_libraries(paintsplash PRIVATE cemu_latte glslang glslang-default-resource-limits SPIRV SDL3::SDL3 archive_static ZLIB::ZLIB ${CMAKE_DL_LIBS})
if(APPLE)
  if(MACOS_ARCH STREQUAL "x86_64")
    set(PAINTSPLASH_RECOMP_TARGET x86_64)
  else()
    set(PAINTSPLASH_RECOMP_TARGET aarch64)
  endif()
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  set(PAINTSPLASH_RECOMP_TARGET x86_64)
else()
  set(PAINTSPLASH_RECOMP_TARGET aarch64)
endif()
if(WIN32)
  set(ZLIB_LICENSE "zlib|Zlib|${zlib_SOURCE_DIR}/LICENSE" "mingw-w64 runtime (with winpthreads)|MIT and others|${LLVM_MINGW}/${WINDOWS_ARCH}-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt")
endif()
set(LIC_PARTS
  "This project|MPL-2.0|${CMAKE_SOURCE_DIR}/LICENSE"
  "Cemu (GPU address library, shader decompiler, PPC assembler and graphic pack patches, in runtime/third_party/cemu)|MPL-2.0 (same license text as this project)|"
  "fast_float (number parsing in Cemu's expression parser)|MIT or Apache-2.0 (notice in runtime/third_party/cemu/Common/unix/fast_float.h)|"
  "FFmpeg (libavcodec and libavutil, the two library files next to the program, source: https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz)|LGPL-2.1-or-later|${CMAKE_SOURCE_DIR}/licenses/LICENSE-LGPL-2.1.txt"
  ${SDL_LICENSE}
  "{fmt}|MIT|${CMAKE_SOURCE_DIR}/runtime/third_party/fmt/LICENSE"
  "Zstandard (zstd: .wua archives, save states)|BSD-3-Clause|${CMAKE_SOURCE_DIR}/runtime/third_party/zstd/LICENSE"
  "LZMA SDK 9.20 decoder (runtime/third_party/lzma920)|Public domain|${CMAKE_SOURCE_DIR}/runtime/third_party/lzma920/LICENSE.txt"
  "glslang|BSD-3-Clause and others|${glslang_SOURCE_DIR}/LICENSE.txt"
  "Vulkan Memory Allocator|MIT|${vma_SOURCE_DIR}/LICENSE.txt"
  "volk|MIT|${volk_SOURCE_DIR}/LICENSE.md"
  "SMAA (edge smoothing)|MIT|${CMAKE_SOURCE_DIR}/runtime/third_party/smaa/LICENSE.txt"
  "AMD FidelityFX Super Resolution 1|MIT|${CMAKE_SOURCE_DIR}/runtime/third_party/fsr1/LICENSE.txt"
  ${MOLTENVK_LICENSE}
  "stb_truetype|MIT or Public domain (notice in stb_truetype.h)|"
  "libarchive (backups, mod pack archives)|BSD-2-Clause|${libarchive_SOURCE_DIR}/COPYING"
  ${ZLIB_LICENSE}
  "liblzma from XZ Utils (7z mod pack archives)|0BSD|${xz_SOURCE_DIR}/COPYING.0BSD"
  "Color Splash Improve Performance graphic pack (built in)|CC0-1.0|${CMAKE_SOURCE_DIR}/licenses/LICENSE-CC0.txt")
if(WIN32)
  set(PAINTSPLASH_LLVM_DIR ${CMAKE_SOURCE_DIR}/build/llvm-windows/install CACHE PATH "LLVM (tools/windows/build-llvm.sh)")
elseif(APPLE)
  if(MACOS_ARCH STREQUAL "x86_64")
    set(PAINTSPLASH_LLVM_DIR ${CMAKE_SOURCE_DIR}/build/llvm-macos-x86_64/install CACHE PATH "LLVM (tools/linux/build-llvm.sh)")
  else()
    set(PAINTSPLASH_LLVM_DIR ${CMAKE_SOURCE_DIR}/build/llvm-macos/install CACHE PATH "LLVM (tools/linux/build-llvm.sh)")
  endif()
else()
  set(PAINTSPLASH_LLVM_DIR ${CMAKE_SOURCE_DIR}/build/llvm-linux/install CACHE PATH "LLVM (tools/linux/build-llvm.sh)")
endif()
include(cmake/device_recomp.cmake)
include(cmake/ffmpeg.cmake)
if(WIN32)
  paintsplash_windows_test()
endif()
include(cmake/ui_assets.cmake)
include(cmake/licenses.cmake)
