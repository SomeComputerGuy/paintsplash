FetchContent_Declare(zlib URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
                     URL_HASH SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(zlib)
file(GLOB zlib_sources ${zlib_SOURCE_DIR}/*.c)
add_library(zlib_static STATIC ${zlib_sources})
target_include_directories(zlib_static PUBLIC ${zlib_SOURCE_DIR})
target_compile_options(zlib_static PRIVATE -w -O2)
add_library(ZLIB::ZLIB ALIAS zlib_static)
set(ZLIB_INCLUDE_DIR ${zlib_SOURCE_DIR} CACHE PATH "" FORCE)
set(ZLIB_LIBRARY zlib_static CACHE STRING "" FORCE)
set(POSIX_REGEX_LIB NONE CACHE STRING "" FORCE)

function(windows_program target)
  set(src ${CMAKE_SOURCE_DIR}/runtime/src/windows)
  target_include_directories(${target} PRIVATE ${src})
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${src}/posix.h>")
  target_compile_definitions(${target} PRIVATE _FILE_OFFSET_BITS=64 _WIN32_WINNT=0x0A00 _POSIX_THREAD_SAFE_FUNCTIONS=200112L WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_options(${target} PRIVATE -static "-Wl,--stack,67108864" "-Wl,--wrap=open" "-Wl,--wrap=fopen" "-Wl,--wrap=rename"
                      "-Wl,--wrap=_ZNSt3__14__fs10filesystem8__renameERKNS1_4pathES4_PNS_10error_codeE"
                      "-Wl,--wrap=_ZNSt3__126__libcpp_condvar_timedwaitEPPvS1_P8timespec"
                      "-Wl,--wrap=_ZNSt3__111this_thread9sleep_forERKNS_6chrono8durationIxNS_5ratioILx1ELx1000000000EEEEE")
  target_link_libraries(${target} PRIVATE ${LLVM_MINGW}/${WINDOWS_ARCH}-w64-mingw32/lib/binmode.o avrt psapi ws2_32 ntdll winpthread)
endfunction()

function(paintsplash_windows target)
  windows_program(${target})
  set(src ${CMAKE_SOURCE_DIR}/runtime/src/windows)
  set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON OUTPUT_NAME PaintSplash)

  set(exports ${CMAKE_BINARY_DIR}/exports)
  file(GENERATE OUTPUT ${exports}.rsp CONTENT "$<JOIN:$<TARGET_OBJECTS:${target}>,\n>\n")
  add_custom_command(TARGET ${target} PRE_LINK COMMAND ${CMAKE_COMMAND} -DNM=${LLVM_MINGW}/bin/llvm-nm -DOBJECTS=${exports}.rsp -DOUT=${exports}.def
                     -P ${CMAKE_SOURCE_DIR}/cmake/windows_exports.cmake VERBATIM)

  set(icon "")
  find_program(MAGICK NAMES magick convert NO_CMAKE_FIND_ROOT_PATH)
  if(MAGICK)
    set(art ${CMAKE_SOURCE_DIR}/android/app/src/main/res/drawable-nodpi)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/paintsplash.ico
      COMMAND ${MAGICK} ${art}/ic_launcher_background.png ${art}/ic_launcher_foreground.png -composite -gravity center -crop 683x683+0+0 +repage
              ( +clone -alpha transparent -fill white -draw "roundrectangle 0,0 682,682 150,150" ) -compose DstIn -composite
              -resize 256x256 -strip -define icon:auto-resize=256,128,64,48,32,24,16 ${CMAKE_BINARY_DIR}/paintsplash.ico
      DEPENDS ${art}/ic_launcher_background.png ${art}/ic_launcher_foreground.png VERBATIM)
    set(icon "1 ICON \"paintsplash.ico\"\n")
  else()
    message(WARNING "no ImageMagick (magick or convert): the program gets no icon")
  endif()
  string(REGEX MATCH "([0-9]+)\\.([0-9]+)\\.([0-9]+)" numbers "${PAINTSPLASH_VERSION}")
  if(NOT numbers)
    set(numbers "0.0.0")
  endif()
  string(REPLACE "." "," numbers "${numbers},0")
  file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/paintsplash.rc @ONLY CONTENT
"${icon}1 24 \"${src}/paintsplash.manifest\"
1 VERSIONINFO
FILEVERSION ${numbers}
PRODUCTVERSION ${numbers}
BEGIN
  BLOCK \"StringFileInfo\"
  BEGIN
    BLOCK \"040904b0\"
    BEGIN
      VALUE \"FileDescription\", \"Paint Splash\"
      VALUE \"ProductName\", \"Paint Splash\"
      VALUE \"ProductVersion\", \"${PAINTSPLASH_VERSION}\"
      VALUE \"OriginalFilename\", \"PaintSplash.exe\"
    END
  END
  BLOCK \"VarFileInfo\"
  BEGIN
    VALUE \"Translation\", 0x409, 1200
  END
END
")
  if(MAGICK)
    set_source_files_properties(${CMAKE_BINARY_DIR}/paintsplash.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_BINARY_DIR}/paintsplash.ico;${src}/paintsplash.manifest")
  endif()
  target_sources(${target} PRIVATE ${CMAKE_BINARY_DIR}/paintsplash.rc)

  target_link_options(${target} PRIVATE ${exports}.def "-Wl,--build-id")
endfunction()

function(paintsplash_windows_test)
  set(recomp runtime/src/recomp)
  add_executable(windows_test EXCLUDE_FROM_ALL runtime/tools/windows_test.cpp ${recomp}/program.cpp ${recomp}/decode.cpp ${recomp}/emit.cpp ${recomp}/locals.cpp
                 ${recomp}/compile.cpp ${recomp}/codegen.cpp ${recomp}/build_code.cpp ${recomp}/loader.cpp runtime/src/platform_windows.cpp runtime/src/crash_info.cpp
                 runtime/src/release.cpp runtime/src/disc/crypto.cpp runtime/src/gameid.cpp runtime/src/sha256.cpp ${CMAKE_BINARY_DIR}/recomp_data.S)
  windows_program(windows_test)
  target_include_directories(windows_test PRIVATE runtime/include runtime/src ${LLVM_INCLUDE_DIRS} ${CMAKE_BINARY_DIR})
  target_compile_definitions(windows_test PRIVATE PAINTSPLASH_DEVICE_RECOMP=1 PAINTSPLASH_RELEASE_MAPS=1 ${RECOMP_TARGET_DEFINE})
  target_compile_options(windows_test PRIVATE -ffp-contract=off)
  target_link_options(windows_test PRIVATE "-Wl,--export-all-symbols")
  target_link_libraries(windows_test PRIVATE ${PAINTSPLASH_LLVM_LIBS} ZLIB::ZLIB)
endfunction()
