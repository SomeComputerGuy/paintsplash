#!/bin/bash
set -e
cd "$(dirname "$0")/../.."
NDK_VERSION=$(sed -n 's/^paintsplashNdkVersion=//p' android/gradle.properties)
NDK=${ANDROID_NDK:-$HOME/Android/Sdk/ndk/${NDK_VERSION:-30.0.16248370}}
NDK_REVISION=$(sed -n 's/^Pkg\.Revision[[:space:]]*=[[:space:]]*//p' "$NDK/source.properties" 2>/dev/null || true)
if [ "$NDK_REVISION" != "${NDK_VERSION:-30.0.16248370}" ]; then
  echo "NDK must be exactly ${NDK_VERSION:-30.0.16248370} ($NDK/source.properties reports '$NDK_REVISION')" >&2
  exit 1
fi
ABI=${ANDROID_ABI:-arm64-v8a}
case "$ABI" in
  arm64-v8a) TRIPLE=aarch64-linux-android TARGET=AArch64 BUILD_DIR=build/llvm ;;
  x86_64) TRIPLE=x86_64-linux-android TARGET=X86 BUILD_DIR=build/llvm-x86_64 ;;
  *) echo "ANDROID_ABI must be arm64-v8a or x86_64, not $ABI" >&2; exit 1 ;;
esac
LLVM_BUILD_DIR=${LLVM_BUILD_DIR:-$PWD/$BUILD_DIR}
LLVM_SRC=${LLVM_SRC:-}
LLVM_TABLEGEN_BIN=${LLVM_TABLEGEN:-}
JOPT=""
if [ -n "${BUILDQ_JOBS:-}" ]; then JOPT="-j$BUILDQ_JOBS"; fi
if [ -n "$LLVM_TABLEGEN_BIN" ]; then
  case "$LLVM_TABLEGEN_BIN" in
    /*) ;;
    *) LLVM_TABLEGEN_BIN=$PWD/$LLVM_TABLEGEN_BIN ;;
  esac
fi
if [ -n "$LLVM_TABLEGEN_BIN" ] && [ ! -x "$LLVM_TABLEGEN_BIN" ]; then
  echo "LLVM_TABLEGEN $LLVM_TABLEGEN_BIN is not executable" >&2
  exit 1
fi
if [ -n "$LLVM_SRC" ]; then
  case "$LLVM_SRC" in
    /*) ;;
    *) LLVM_SRC=$PWD/$LLVM_SRC ;;
  esac
fi
mkdir -p "$LLVM_BUILD_DIR"
cd "$LLVM_BUILD_DIR"
if [ ! -d src ]; then rm -f src; fi
if [ ! -d src ]; then
  if [ -n "$LLVM_SRC" ]; then
    ln -s "$LLVM_SRC" src
  else
    git clone --depth 1 --branch llvmorg-20.1.8 https://github.com/llvm/llvm-project.git src
  fi
fi
if [ -n "$LLVM_SRC" ] && [ "$(readlink -f src)" != "$(readlink -f "$LLVM_SRC")" ]; then
  echo "src already exists and does not point at LLVM_SRC $LLVM_SRC; remove $PWD/src or unset LLVM_SRC" >&2
  exit 1
fi
if [ ! -e src/.git ] || ! rev=$(git -C src rev-parse HEAD 2>/dev/null); then
  echo "LLVM source $PWD/src is not a git checkout; clone llvmorg-20.1.8 or point LLVM_SRC at such a checkout" >&2
  exit 1
fi
if [ "$rev" != "87f0227cb60147a26a1eeb4fb06e3b505e9c7261" ]; then
  echo "LLVM source is $rev, expected 87f0227cb60147a26a1eeb4fb06e3b505e9c7261 (llvmorg-20.1.8)" >&2
  exit 1
fi
if [ -n "$(git -C src status --porcelain)" ]; then
  echo "LLVM source has local modifications" >&2
  exit 1
fi
if [ -z "$LLVM_TABLEGEN_BIN" ]; then
  cmake -S src/llvm -B host -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD=$TARGET \
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF
  ninja $JOPT -C host llvm-tblgen llvm-config
  LLVM_TABLEGEN_BIN=$PWD/host/bin/llvm-tblgen
fi
# Android libraries (static), no tools
cmake -S src/llvm -B android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=$ABI -DANDROID_PLATFORM=android-30 \
  -DLLVM_HOST_TRIPLE=$TRIPLE -DLLVM_TARGETS_TO_BUILD=$TARGET -DLLVM_TABLEGEN=$LLVM_TABLEGEN_BIN \
  -DLLVM_BUILD_TOOLS=OFF -DLLVM_INCLUDE_TOOLS=OFF -DLLVM_INCLUDE_UTILS=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
  -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF \
  -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=OFF \
  -DCMAKE_INSTALL_PREFIX=$PWD/install
ninja $JOPT -C android install
cp src/llvm/LICENSE.TXT install/LICENSE.TXT  # shown in the app (Apache-2.0 with LLVM exception)
du -sh install
(cd install && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 -r sha256sum) > manifest.txt
