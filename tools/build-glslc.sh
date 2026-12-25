#!/bin/bash
set -e
mkdir -p "$1/src"
cd "$1/src"
shift
get() {
  [ -d "$1" ] || git init -q "$1"
  git -C "$1" fetch -q --depth 1 "$2" "$3"
  git -C "$1" checkout -q -f "$3"
}
get shaderc https://github.com/google/shaderc a990be083b48bd2357fe0c2db553ca92ac125494
get spirv-tools https://github.com/KhronosGroup/SPIRV-Tools bae21b0eccf2959ae63addd37723403a30eb1070
get glslang https://github.com/KhronosGroup/glslang d1af4663be4afac702c852479b233a93272165b9
get spirv-headers https://github.com/KhronosGroup/SPIRV-Headers "$(sed -nE "s/.*'spirv_headers_revision': *'([0-9a-f]{40})'.*/\1/p" spirv-tools/DEPS)"
cmake -S shaderc -B ../lib -G Ninja -DCMAKE_BUILD_TYPE=Release "$@" \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "-DCMAKE_CXX_FLAGS=-include cstdint" \
  -DSHADERC_SPIRV_TOOLS_DIR="$PWD/spirv-tools" -DSHADERC_GLSLANG_DIR="$PWD/glslang" -DSHADERC_SPIRV_HEADERS_DIR="$PWD/spirv-headers" \
  -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSHADERC_ENABLE_WERROR_COMPILE=OFF -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C ../lib glslc_exe
