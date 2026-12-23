#!/bin/bash
set -e
SRC=$(readlink -f "$(dirname "$0")/../..")
OUT=$SRC/build/glslc-linux
sh "$SRC/tools/build-glslc.sh" "$OUT" -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}"
cp "$OUT/lib/glslc/glslc" "$OUT/glslc"
