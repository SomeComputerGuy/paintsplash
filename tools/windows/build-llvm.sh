#!/bin/bash
set -e
SRC=$(readlink -f "$(dirname "$0")/../..")
: "${LLVM_MINGW:?folder made by tools/windows/get-tools.sh}"
export LLVM_MINGW
export WINDOWS_ARCH=${WINDOWS_ARCH:-x86_64}
case $WINDOWS_ARCH in aarch64) TARGET=AArch64 ;; *) TARGET=X86 ;; esac
LLVM_BUILD_DIR=${LLVM_BUILD_DIR:-$SRC/build/llvm-windows}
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
OPTIONS="-DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD=$TARGET -DLLVM_BUILD_TOOLS=OFF -DLLVM_INCLUDE_TOOLS=OFF
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF
  -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_INCLUDE_UTILS=OFF"
case $(uname -s) in Linux) ;; *) LLVM_TABLEGEN=own ;; esac
if [ -z "$LLVM_TABLEGEN" ]; then
  cmake -S src/llvm -B host -G Ninja $OPTIONS
  ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C host llvm-tblgen
  LLVM_TABLEGEN=$PWD/host/bin/llvm-tblgen
fi
cmake -S src/llvm -B lib -G Ninja $OPTIONS -DCMAKE_TOOLCHAIN_FILE="$SRC/cmake/mingw.cmake" $([ "$LLVM_TABLEGEN" = own ] || echo "-DLLVM_TABLEGEN=$LLVM_TABLEGEN") \
  -DLLVM_HOST_TRIPLE=$WINDOWS_ARCH-w64-windows-gnu -DLLVM_DEFAULT_TARGET_TRIPLE=$WINDOWS_ARCH-w64-windows-gnu \
  -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=OFF -DCMAKE_INSTALL_PREFIX="$PWD/install"
ninja ${BUILDQ_JOBS:+-j$BUILDQ_JOBS} -C lib install
cp src/llvm/LICENSE.TXT install/LICENSE.TXT
