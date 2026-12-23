#!/bin/bash
set -e
SRC=$(readlink -f "$(dirname "$0")/../..")
: "${LLVM_MINGW:?folder made by tools/windows/get-tools.sh}"
export LLVM_MINGW
export WINDOWS_ARCH=${WINDOWS_ARCH:-x86_64}
OUT=${GLSLC_BUILD_DIR:-$SRC/build/glslc-windows}
sh "$SRC/tools/build-glslc.sh" "$OUT" -DCMAKE_TOOLCHAIN_FILE="$SRC/cmake/mingw.cmake" -DCMAKE_EXE_LINKER_FLAGS=-static
cp "$OUT/lib/glslc/glslc.exe" "$OUT/glslc.exe"
