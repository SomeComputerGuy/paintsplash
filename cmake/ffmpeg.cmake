include(ExternalProject)
set(FFMPEG_DIR ${CMAKE_BINARY_DIR}/ffmpeg)
set(FFMPEG_LIBS ${FFMPEG_DIR}/lib/libavcodec.so ${FFMPEG_DIR}/lib/libavutil.so)
ExternalProject_Add(ffmpeg_build
  URL https://ffmpeg.org/releases/ffmpeg-9.0.3.tar.xz
  URL_HASH SHA256=ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da
  CONFIGURE_COMMAND <SOURCE_DIR>/configure --prefix=${FFMPEG_DIR} --cc=${CMAKE_C_COMPILER} --enable-shared --disable-static --disable-autodetect
                    --disable-programs --disable-doc --disable-debug --disable-avdevice --disable-avfilter --disable-avformat
                    --disable-swscale --disable-swresample --disable-everything --enable-decoder=h264,webp
  BUILD_COMMAND make -j8
  INSTALL_COMMAND make install
  BUILD_BYPRODUCTS ${FFMPEG_LIBS})
add_dependencies(paintsplash ffmpeg_build)
target_include_directories(paintsplash PRIVATE ${FFMPEG_DIR}/include)
target_compile_definitions(paintsplash PRIVATE PAINTSPLASH_FFMPEG=1)
target_link_libraries(paintsplash PRIVATE ${FFMPEG_LIBS})
target_link_options(paintsplash PRIVATE -Wl,--disable-new-dtags "-Wl,-rpath,\$ORIGIN")
set_target_properties(paintsplash PROPERTIES SKIP_BUILD_RPATH ON)
add_custom_command(TARGET paintsplash POST_BUILD COMMAND sh -c "cp -L '${FFMPEG_DIR}'/lib/lib*.so.[0-9][0-9] '$<TARGET_FILE_DIR:paintsplash>'" VERBATIM)
