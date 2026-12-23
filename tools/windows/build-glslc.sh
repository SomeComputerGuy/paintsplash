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
AOSP=https://android.googlesource.com/platform/external/shaderc
get shaderc $AOSP/shaderc 8045a61b8c6b79c9fdaa86f36653a824880bab4d
get spirv-tools $AOSP/spirv-tools 12f5c853ee9e06ba6565006d8d36ee261a140d91
get glslang $AOSP/glslang 2222fa5818324771ceb99fd8802e54a50a2fb1a4
get spirv-headers https://github.com/KhronosGroup/SPIRV-Headers "$(sed -nE "s/.*'spirv_headers_revision': *'([0-9a-f]{40})'.*/\1/p" spirv-tools/DEPS)"
cmake -S shaderc -B ../lib -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$SRC/cmake/mingw.cmake" \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "-DCMAKE_CXX_FLAGS=-include cstdint" -DCMAKE_EXE_LINKER_FLAGS=-static \
  -DSHADERC_SPIRV_TOOLS_DIR="$PWD/spirv-tools" -DSHADERC_GLSLANG_DIR="$PWD/glslang" -DSHADERC_SPIRV_HEADERS_DIR="$PWD/spirv-headers" \
  -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSHADERC_ENABLE_WERROR_COMPILE=OFF -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C ../lib glslc_exe
cp ../lib/glslc/glslc.exe ../glslc.exe
