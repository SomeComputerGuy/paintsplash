include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
# GLSL -> SPIR-V for the decompiled shaders
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_CTEST OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glslang URL https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz
                     URL_HASH SHA256=68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e)
# Vulkan Memory Allocator (header only; its CMake project isn't needed)
FetchContent_Declare(vma URL https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.3.0.tar.gz
                     URL_HASH SHA256=c4f6bbe6b5a45c2eb610ca9d231158e313086d5b1a40c9922cb42b597419b14e SOURCE_SUBDIR none)
# volk: Vulkan entry points loaded at run time, from the system's libvulkan or (libadrenotools)
# one that loads a GPU driver the user installed; tag matching the NDK's Vulkan headers
FetchContent_Declare(volk URL https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.335.0.tar.gz
                     URL_HASH SHA256=ca2beb1ab9bf272895bc0152ef29b437d178d837bae4a76d0022b7bbafb3c483 SOURCE_SUBDIR none)
