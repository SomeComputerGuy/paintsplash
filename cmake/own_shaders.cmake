file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/shaders)
set(SPV_INCS)
foreach(sh bc_decode.comp present.vert present.frag present_fast.frag present_hdr.frag ${PAGE_SHADERS})
  set(out ${CMAKE_BINARY_DIR}/shaders/${sh}.inc)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLC} --target-env=vulkan1.1 --target-spv=spv1.3 -mfmt=num -o ${out} ${CMAKE_SOURCE_DIR}/runtime/shaders/${sh}
    DEPENDS runtime/shaders/${sh} VERBATIM)
  list(APPEND SPV_INCS ${out})
endforeach()
