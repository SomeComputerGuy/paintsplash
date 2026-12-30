include(ExternalProject)
set(FFMPEG_DIR ${CMAKE_BINARY_DIR}/ffmpeg)
if(WIN32)
  set(FFMPEG_LIBS ${FFMPEG_DIR}/lib/libavcodec.dll.a ${FFMPEG_DIR}/lib/libavutil.dll.a)
  set(FFMPEG_CROSS --enable-cross-compile --target-os=mingw32 --arch=${WINDOWS_ARCH} --cross-prefix=${WINDOWS_ARCH}-w64-mingw32- --cc=${WINDOWS_ARCH}-w64-mingw32-clang)
  if(CMAKE_HOST_WIN32)
    list(APPEND FFMPEG_CROSS --host-cc=${WINDOWS_ARCH}-w64-mingw32-clang --ln_s=cp)
  else()
    set(FFMPEG_PATH ${CMAKE_COMMAND} -E env "PATH=${LLVM_MINGW}/bin:$ENV{PATH}")
  endif()
  set(FFMPEG_CROSS_SHOWN "--enable-cross-compile --target-os=mingw32 --arch=${WINDOWS_ARCH} --cross-prefix=${WINDOWS_ARCH}-w64-mingw32- ")
elseif(APPLE)
  set(FFMPEG_LIBS ${FFMPEG_DIR}/lib/libavcodec.dylib ${FFMPEG_DIR}/lib/libavutil.dylib)
  if(MACOS_ARCH STREQUAL "x86_64")
    set(extra_flags "-arch x86_64 -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    set(FFMPEG_CROSS --cc=clang --install-name-dir=@rpath --arch=x86_64 --target-os=darwin)
    if(NOT CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "x86_64")
      list(APPEND FFMPEG_CROSS --enable-cross-compile)
    endif()
    list(APPEND FFMPEG_CROSS "--extra-cflags=${extra_flags}" "--extra-ldflags=${extra_flags}")
    find_program(FFMPEG_NASM NAMES nasm yasm)
    if(NOT FFMPEG_NASM)
      list(APPEND FFMPEG_CROSS --disable-x86asm)
    endif()
    list(JOIN FFMPEG_CROSS " " FFMPEG_CROSS_SHOWN)
    set(FFMPEG_CROSS_SHOWN "${FFMPEG_CROSS_SHOWN} ")
  else()
    set(system --extra-cflags=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET} --extra-ldflags=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET})
    set(FFMPEG_CROSS --cc=clang --install-name-dir=@rpath ${system})
    list(JOIN system " " system)
    set(FFMPEG_CROSS_SHOWN "--install-name-dir=@rpath ${system} ")
  endif()
else()
  set(FFMPEG_LIBS ${FFMPEG_DIR}/lib/libavcodec.so ${FFMPEG_DIR}/lib/libavutil.so)
  set(FFMPEG_CROSS --cc=${CMAKE_C_COMPILER})
endif()
if(CMAKE_HOST_WIN32)
  set(FFMPEG_CONFIGURE BUILD_IN_SOURCE ON CONFIGURE_COMMAND sh ./configure)
else()
  set(FFMPEG_CONFIGURE CONFIGURE_COMMAND ${FFMPEG_PATH} <SOURCE_DIR>/configure)
endif()
set(FFMPEG_URL https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz)
set(FFMPEG_SHA256 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433)
set(FFMPEG_OPTIONS --enable-shared --disable-static --disable-autodetect --disable-programs --disable-doc --disable-debug --disable-avdevice
                   --disable-avfilter --disable-avformat --disable-swscale --disable-swresample --disable-everything --enable-decoder=h264,webp,aac)
ExternalProject_Add(ffmpeg_build
  URL ${FFMPEG_URL}
  URL_HASH SHA256=${FFMPEG_SHA256}
  ${FFMPEG_CONFIGURE} --prefix=/ ${FFMPEG_CROSS} ${FFMPEG_OPTIONS}
  BUILD_COMMAND ${FFMPEG_PATH} make -j8
  INSTALL_COMMAND ${FFMPEG_PATH} make install DESTDIR=${FFMPEG_DIR}
  BUILD_BYPRODUCTS ${FFMPEG_LIBS})
list(JOIN FFMPEG_OPTIONS " " ffmpeg_options)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/ffmpeg-source.txt @ONLY CONTENT
"libavcodec and libavutil next to the program are parts of FFmpeg, unchanged, under the LGPL 2.1 or later (text: licenses.txt).

Source:  ${FFMPEG_URL}
SHA-256: ${FFMPEG_SHA256}
Built with clang from that source:
  ./configure ${FFMPEG_CROSS_SHOWN}${ffmpeg_options}
  make install

They are separate files so that you can put your own build of the same version in their place.
")
add_dependencies(paintsplash ffmpeg_build)
target_include_directories(paintsplash PRIVATE ${FFMPEG_DIR}/include)
target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_FFMPEG=1)
target_link_libraries(paintsplash PRIVATE ${FFMPEG_LIBS})
if(WIN32)
  add_custom_command(TARGET paintsplash POST_BUILD COMMAND sh -c "cp '${FFMPEG_DIR}'/bin/av*.dll '$<TARGET_FILE_DIR:paintsplash>'" VERBATIM)
elseif(NOT APPLE)
  target_link_options(paintsplash PRIVATE -Wl,--disable-new-dtags)
  set_target_properties(paintsplash PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "\$ORIGIN")
  add_custom_command(TARGET paintsplash POST_BUILD COMMAND sh -c "cp -L '${FFMPEG_DIR}'/lib/lib*.so.[0-9][0-9] '$<TARGET_FILE_DIR:paintsplash>'" VERBATIM)
endif()
