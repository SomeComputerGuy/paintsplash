include(ExternalProject)
set(FFMPEG_DIR ${CMAKE_BINARY_DIR}/ffmpeg)
set(FFMPEG_LIBS ${FFMPEG_DIR}/lib/libavcodec.so ${FFMPEG_DIR}/lib/libavutil.so)
set(FFMPEG_URL https://ffmpeg.org/releases/ffmpeg-9.0.3.tar.xz)
set(FFMPEG_SHA256 ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da)
set(FFMPEG_OPTIONS --enable-shared --disable-static --disable-autodetect --disable-programs --disable-doc --disable-debug --disable-avdevice
                   --disable-avfilter --disable-avformat --disable-swscale --disable-swresample --disable-everything --enable-decoder=h264,webp)
ExternalProject_Add(ffmpeg_build
  URL ${FFMPEG_URL}
  URL_HASH SHA256=${FFMPEG_SHA256}
  CONFIGURE_COMMAND <SOURCE_DIR>/configure --prefix=/ --cc=${CMAKE_C_COMPILER} ${FFMPEG_OPTIONS}
  BUILD_COMMAND make -j8
  INSTALL_COMMAND make install DESTDIR=${FFMPEG_DIR}
  BUILD_BYPRODUCTS ${FFMPEG_LIBS})
list(JOIN FFMPEG_OPTIONS " " ffmpeg_options)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/ffmpeg-source.txt @ONLY CONTENT
"libavcodec and libavutil next to the program are parts of FFmpeg, unchanged, under the LGPL 2.1 or later (text: licenses.txt).

Source:  ${FFMPEG_URL}
SHA-256: ${FFMPEG_SHA256}
Built with clang from that source:
  ./configure ${ffmpeg_options}
  make install

They are separate files so that you can put your own build of the same version in their place.
")
add_dependencies(paintsplash ffmpeg_build)
target_include_directories(paintsplash PRIVATE ${FFMPEG_DIR}/include)
target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_FFMPEG=1)
target_link_libraries(paintsplash PRIVATE ${FFMPEG_LIBS})
target_link_options(paintsplash PRIVATE -Wl,--disable-new-dtags)
set_target_properties(paintsplash PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "\$ORIGIN")
add_custom_command(TARGET paintsplash POST_BUILD COMMAND sh -c "cp -L '${FFMPEG_DIR}'/lib/lib*.so.[0-9][0-9] '$<TARGET_FILE_DIR:paintsplash>'" VERBATIM)
