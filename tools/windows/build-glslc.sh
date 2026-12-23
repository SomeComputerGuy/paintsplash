#!/bin/bash
set -e
SRC=$(readlink -f "$(dirname "$0")/../..")
: "${LLVM_MINGW:?folder made by tools/windows/get-tools.sh}"
export LLVM_MINGW
export WINDOWS_ARCH=${WINDOWS_ARCH:-x86_64}
OUT=${GLSLC_BUILD_DIR:-$SRC/build/glslc-windows}
mkdir -p "$OUT/src"
cd "$OUT/src"
get() {
  [ -d "$1" ] || git init -q "$1"
  git -C "$1" fetch -q --depth 1 "$2" "$3"
  git -C "$1" checkout -q -f "$3"
}
get shaderc https://github.com/google/shaderc 1701a27b31c911a9895c4052dba101a991dde64e
get spirv-tools https://github.com/KhronosGroup/SPIRV-Tools eb0a36633d2acf4de82588504f951ad0f2cecacb
get glslang https://github.com/KhronosGroup/glslang 89db4e1caa273a057ea46deba709c6e50001b314
get spirv-headers https://github.com/KhronosGroup/SPIRV-Headers "$(sed -nE "s/.*'spirv_headers_revision': *'([0-9a-f]{40})'.*/\1/p" spirv-tools/DEPS)"
cmake -S shaderc -B ../lib -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$SRC/cmake/mingw.cmake" \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "-DCMAKE_CXX_FLAGS=-include cstdint" -DCMAKE_EXE_LINKER_FLAGS=-static \
  -DSHADERC_SPIRV_TOOLS_DIR="$PWD/spirv-tools" -DSHADERC_GLSLANG_DIR="$PWD/glslang" -DSHADERC_SPIRV_HEADERS_DIR="$PWD/spirv-headers" \
  -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSHADERC_ENABLE_WERROR_COMPILE=OFF -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C ../lib glslc_exe
cp ../lib/glslc/glslc.exe ../glslc.exe
