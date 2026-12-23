#!/bin/bash
set -e
cd "$(dirname "$0")/../.."
case "$(uname -m)" in
  x86_64) TARGET=X86 ;;
  aarch64|arm64) TARGET=AArch64 ;;
  *) echo "unsupported processor: $(uname -m)" >&2; exit 1 ;;
esac
LLVM_BUILD_DIR=${LLVM_BUILD_DIR:-$PWD/build/llvm-linux}
mkdir -p "$LLVM_BUILD_DIR"
cd "$LLVM_BUILD_DIR"
if [ ! -e src ]; then
  if [ -n "$LLVM_SRC" ]; then ln -s "$(readlink -f "$LLVM_SRC")" src
  else git clone --depth 1 --branch llvmorg-20.1.8 https://github.com/llvm/llvm-project.git src
  fi
fi
rev=$(git -C src rev-parse HEAD)
if [ "$rev" != "87f0227cb60147a26a1eeb4fb06e3b505e9c7261" ]; then
  echo "LLVM source is $rev, expected 87f0227cb60147a26a1eeb4fb06e3b505e9c7261 (llvmorg-20.1.8)" >&2
  exit 1
fi
cmake -S src/llvm -B lib -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
  -DLLVM_TARGETS_TO_BUILD=$TARGET -DLLVM_BUILD_TOOLS=OFF -DLLVM_INCLUDE_TOOLS=OFF -DLLVM_INCLUDE_UTILS=OFF \
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
  -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
  -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=OFF -DCMAKE_INSTALL_PREFIX="$PWD/install"
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C lib install
cp src/llvm/LICENSE.TXT install/LICENSE.TXT
