file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/shaders)
set(SPV_INCS)
file(GLOB SHADER_PARTS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/shaders/*.glsl ${CMAKE_SOURCE_DIR}/runtime/third_party/fsr1/*.h ${CMAKE_SOURCE_DIR}/runtime/third_party/smaa/SMAA.hlsl)
foreach(sh bc_decode.comp cover.vert colours.frag smaa_edge.vert smaa_edge.frag smaa_weight.vert smaa_weight.frag smaa_blend.vert smaa_blend.frag fsr_easu.frag fsr_rcas.frag present.vert present.frag present_fast.frag present_hdr.frag ${PAGE_SHADERS})
  set(out ${CMAKE_BINARY_DIR}/shaders/${sh}.inc)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLC} --target-env=vulkan1.1 --target-spv=spv1.3 -mfmt=num -o ${out} ${CMAKE_SOURCE_DIR}/runtime/shaders/${sh}
    DEPENDS runtime/shaders/${sh} ${SHADER_PARTS} VERBATIM)
  list(APPEND SPV_INCS ${out})
endforeach()
