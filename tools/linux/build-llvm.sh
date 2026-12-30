#!/bin/bash
set -e
cd "$(dirname "$0")/../.."
ARCH=${LLVM_ARCH:-$(uname -m)}
case "$ARCH" in
  x86_64) TARGET=X86 ;;
  aarch64|arm64) TARGET=AArch64; ARCH=arm64 ;;
  *) echo "unsupported processor: $ARCH" >&2; exit 1 ;;
esac
LLVM_BUILD_DIR=${LLVM_BUILD_DIR:-$PWD/build/llvm-linux}
mkdir -p "$LLVM_BUILD_DIR"
cd "$LLVM_BUILD_DIR"
if [ ! -e src ]; then
  if [ -n "$LLVM_SRC" ]; then ln -s "$(readlink -f "$LLVM_SRC")" src
  else git clone --depth 1 --branch llvmorg-23.1.8 https://github.com/llvm/llvm-project.git src
  fi
fi
rev=$(git -C src rev-parse HEAD)
if [ "$rev" != "8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3" ]; then
  echo "LLVM source is $rev, expected 8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3 (llvmorg-23.1.8)" >&2
  exit 1
fi
EXTRA_ARGS=()
HOST_ARCH=$(uname -m)
[ "$HOST_ARCH" = aarch64 ] && HOST_ARCH=arm64
if [ "$(uname -s)" = Darwin ] && [ "$ARCH" != "$HOST_ARCH" ]; then
  cmake -S src/llvm -B host-tblgen -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
    -DLLVM_TARGETS_TO_BUILD= -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF
  ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C host-tblgen llvm-tblgen
  EXTRA_ARGS=(
    -DCMAKE_CROSSCOMPILING=ON
    -DLLVM_TABLEGEN="$PWD/host-tblgen/bin/llvm-tblgen"
    -DCMAKE_OSX_ARCHITECTURES="$ARCH"
    -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.3}"
    -DLLVM_HOST_TRIPLE="${ARCH}-apple-darwin"
    -DLLVM_DEFAULT_TARGET_TRIPLE="${ARCH}-apple-darwin"
  )
fi
cmake -S src/llvm -B lib -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
  -DLLVM_TARGETS_TO_BUILD=$TARGET -DLLVM_BUILD_TOOLS=OFF -DLLVM_INCLUDE_TOOLS=OFF -DLLVM_INCLUDE_UTILS=OFF \
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
  -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
  -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=OFF "${EXTRA_ARGS[@]}" -DCMAKE_INSTALL_PREFIX="$PWD/install"
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C lib install
cp src/llvm/LICENSE.TXT install/LICENSE.TXT
