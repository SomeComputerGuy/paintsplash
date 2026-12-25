#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
MESA_COMMIT="${MESA_COMMIT:-8b3940659b8a4c17dc5e585d3d072896f29053f0}"
GLSLANG_COMMIT="${GLSLANG_COMMIT:-275822a6261ee689aadb1da5f09a0ec2f058685c}"
API="${API:-30}"
WORK="${TURNIP_WORK:-${WORK:-$HOME/.cache/paintsplash-turnip/work}}"
OUT_DIR="${TURNIP_OUT:-${OUT_DIR:-$HOME/.cache/paintsplash-turnip/out}}"
JOBS="${BUILDQ_JOBS:-2}"
REPO="$(pwd)"
TURNIP_DIR="$REPO/tools/android/turnip"
NDK_VERSION=30.0.16248370
NDK_DIR="${ANDROID_NDK_HOME:-${ANDROID_NDK:-$HOME/Android/Sdk/ndk/$NDK_VERSION}}"
if ! grep -qx "Pkg.Revision = $NDK_VERSION" "$NDK_DIR/source.properties" 2>/dev/null; then
  echo "build-turnip.sh needs NDK $NDK_VERSION (the pinned driver in android/app/gpu_driver/pin.json is built with it), not $NDK_DIR" >&2
  exit 1
fi
NDK_BIN="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin"
if command -v cmake >/dev/null 2>&1; then
  CMAKE_BIN="$(command -v cmake)"
else
  CMAKE_BIN="$(ls -d "$HOME"/Android/Sdk/cmake/*/bin/cmake 2>/dev/null | sort -V | tail -1)"
fi
mkdir -p "$WORK" "$OUT_DIR"
WORK="$(realpath "$WORK")"
OUT_DIR="$(realpath "$OUT_DIR")"
export PATH="$WORK/venv/bin:$WORK/bin:$NDK_BIN:$PATH"
PY_TOOLS="meson==1.12.1 ninja==1.13.2 mako==1.4.3 markupsafe==3.0.4 pyyaml==6.0.5 packaging==26.4 ply==3.11"
if command -v uv >/dev/null 2>&1; then
  [ -x "$WORK/venv/bin/python" ] || uv venv --clear "$WORK/venv" --python python3
  uv pip install -p "$WORK/venv/bin/python" $PY_TOOLS
else
  [ -x "$WORK/venv/bin/python" ] || python3 -m venv "$WORK/venv"
  "$WORK/venv/bin/pip" install $PY_TOOLS
fi
if [ ! -x "$WORK/bin/glslangValidator" ]; then
  if [ ! -d "$WORK/glslang/.git" ]; then
    git init -q "$WORK/glslang"
    git -C "$WORK/glslang" remote add origin https://github.com/KhronosGroup/glslang.git
  fi
  if [ "$(git -C "$WORK/glslang" rev-parse HEAD 2>/dev/null || true)" != "$GLSLANG_COMMIT" ]; then
    git -C "$WORK/glslang" fetch -q --depth 1 origin "$GLSLANG_COMMIT"
    git -C "$WORK/glslang" checkout -q --detach FETCH_HEAD
  fi
  "$CMAKE_BIN" -S "$WORK/glslang" -B "$WORK/glslang/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=ON \
    -DCMAKE_MAKE_PROGRAM="$WORK/venv/bin/ninja" -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
  "$CMAKE_BIN" --build "$WORK/glslang/build" -j "$JOBS" --target glslang-standalone
  mkdir -p "$WORK/bin"
  if [ -f "$WORK/glslang/build/StandAlone/glslangValidator" ]; then
    cp "$WORK/glslang/build/StandAlone/glslangValidator" "$WORK/bin/glslangValidator"
  else
    cp "$WORK/glslang/build/StandAlone/glslang" "$WORK/bin/glslangValidator"
  fi
fi
glslangValidator --version | head -2
if [ ! -d "$WORK/mesa/.git" ]; then
  git init -q "$WORK/mesa"
  git -C "$WORK/mesa" remote add origin https://gitlab.freedesktop.org/mesa/mesa.git
fi
if [ "$(git -C "$WORK/mesa" rev-parse HEAD 2>/dev/null || true)" != "$MESA_COMMIT" ]; then
  git -C "$WORK/mesa" fetch -q --depth 1 origin "$MESA_COMMIT"
  git -C "$WORK/mesa" checkout -q -f --detach FETCH_HEAD
fi
git -C "$WORK/mesa" rev-parse HEAD
git -C "$WORK/mesa" reset -q --hard
git -C "$WORK/mesa" clean -fdq src
cd "$WORK/mesa"
for PATCH in "$TURNIP_DIR"/patches/*.patch; do
  [ -f "$PATCH" ] || continue
  echo "patch: $(basename "$PATCH")"
  git apply --whitespace=nowarn "$PATCH"
done
export CC=clang CXX=clang++ AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip OBJDUMP=llvm-objdump
export LDFLAGS="-fuse-ld=lld -Wl,-z,max-page-size=16384 -Wl,--pack-dyn-relocs=android"
export CFLAGS="-D__ANDROID__ -Wno-error -Wno-error=gnu-empty-initializer -Wno-deprecated-declarations -Wno-incompatible-pointer-types-discards-qualifiers -Wno-incompatible-pointer-types"
export CXXFLAGS="$CFLAGS"
sed -e "s|@NDK_BIN@|$NDK_BIN|g" -e "s|@API@|$API|g" "$TURNIP_DIR/android-aarch64.cross" > android-aarch64.txt
cp "$TURNIP_DIR/native-x86_64.txt" native.txt
rm -rf build-android-aarch64 "$WORK/install"
meson setup build-android-aarch64 \
  --cross-file android-aarch64.txt \
  --native-file native.txt \
  --prefix "$WORK/install" \
  --libdir lib \
  -Dbuildtype=release \
  -Dstrip=false \
  -Dplatforms=android \
  -Dvideo-codecs= \
  -Dplatform-sdk-version="$API" \
  -Dandroid-stub=true \
  -Dgallium-drivers= \
  -Dvulkan-drivers=freedreno \
  -Dvulkan-beta=true \
  -Dfreedreno-kmds=kgsl \
  -Degl=disabled \
  -Dandroid-libbacktrace=disabled \
  -Dandroid-strict=false
ninja -C build-android-aarch64 -j "$JOBS" install
SO="$WORK/install/lib/libvulkan_freedreno.so"
test -f "$SO"
if [ ! -x "$WORK/bin/patchelf" ]; then
  curl -fsSL -o "$WORK/patchelf.tar.gz" https://github.com/NixOS/patchelf/releases/download/0.18.0/patchelf-0.18.0-x86_64.tar.gz
  echo "ce84f2447fb7a8679e58bc54a20dc2b01b37b5802e12c57eece772a6f14bf3f0  $WORK/patchelf.tar.gz" | sha256sum -c -
  mkdir -p "$WORK/bin"
  tar xzf "$WORK/patchelf.tar.gz" -C "$WORK/bin" --strip-components=2 ./bin/patchelf
fi
cp "$SO" "$WORK/libvulkan_freedreno.so"
"$WORK/bin/patchelf" --set-rpath '$ORIGIN/../../android_stub' "$WORK/libvulkan_freedreno.so"
cp "$WORK/libvulkan_freedreno.so" "$WORK/libvulkan_freedreno_stripped.so"
llvm-strip "$WORK/libvulkan_freedreno_stripped.so"
cp "$WORK/libvulkan_freedreno_stripped.so" "$OUT_DIR/libvulkan_freedreno.stripped.so"
python3 - "$OUT_DIR/libvulkan_freedreno.stripped.so" <<'PYEOF'
import struct, sys
d = open(sys.argv[1], "rb").read()
assert d[:4] == b"\x7fELF" and d[4] == 2 and d[5] == 1 and d[6] == 1 and d[16] == 3 and d[17] == 0 and d[19] == 0 and struct.unpack_from("<H", d, 18)[0] == 183
off, size, num = struct.unpack_from("<Q", d, 32)[0], struct.unpack_from("<H", d, 54)[0], struct.unpack_from("<H", d, 56)[0]
aligns = [struct.unpack_from("<Q", d, off + i * size + 48)[0] for i in range(num) if struct.unpack_from("<I", d, off + i * size)[0] == 1]
assert aligns and min(aligns) >= 16384, aligns
print("ELF64 AArch64, PT_LOAD align:", [hex(a) for a in aligns])
PYEOF
cp "$REPO/runtime/third_party/mesa-turnip/LICENSE" "$OUT_DIR/LICENSE"
SHORT="$(git rev-parse --short=10 HEAD)"
MESA_VERSION="$(cat VERSION)"
python3 - "$OUT_DIR" "$SHORT" "$MESA_VERSION" "$API" <<'PYEOF'
import json, sys, zipfile, pathlib
out = pathlib.Path(sys.argv[1]); short = sys.argv[2]; version = sys.argv[3]; api = int(sys.argv[4])
meta = {
  "schemaVersion": 1,
  "name": "Turnip for Paint Splash",
  "description": "Mesa Turnip built from source by Paint Splash (freedreno/kgsl, android-stub)",
  "author": "Mesa, Paint Splash",
  "packageVersion": "ps5",
  "vendor": "Mesa",
  "driverVersion": f"{version}-{short}-psplash5",
  "minApi": api,
  "libraryName": "libvulkan_freedreno.so",
}
(out / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
with zipfile.ZipFile(out / "turnip_paintsplash.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for src, name in (("meta.json", "meta.json"), ("libvulkan_freedreno.stripped.so", "libvulkan_freedreno.so"), ("LICENSE", "LICENSE")):
        info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        z.writestr(info, (out / src).read_bytes(), compresslevel=9)
print(json.dumps(meta, indent=2))
PYEOF
ls -l "$OUT_DIR"
sha256sum "$SO" "$OUT_DIR/libvulkan_freedreno.stripped.so" "$OUT_DIR/turnip_paintsplash.zip"
