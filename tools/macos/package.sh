#!/bin/bash
set -e
if [ $# != 3 ]; then echo "usage: package.sh BUILD OUT VERSION" >&2; exit 2; fi
SRC=$(cd "$(dirname "$0")/../.." && pwd -P)
BUILD=$(cd "$1" && pwd -P)
VERSION=$3
ART=$SRC/android/app/src/main/res/drawable-nodpi
mkdir -p "$2"
OUT=$(cd "$2" && pwd -P)
ARCH=$(sed -n 's/^CMAKE_OSX_ARCHITECTURES:[A-Z]*=//p' "$BUILD/CMakeCache.txt")
if [ -z "$ARCH" ]; then ARCH=$(uname -m); fi
[ "$ARCH" = aarch64 ] && ARCH=arm64
case "$ARCH" in
  arm64|x86_64) ;;
  *) echo "unsupported macOS architecture: $ARCH" >&2; exit 1 ;;
esac
NAME=paintsplash-macos-$ARCH-$VERSION
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
APP="$WORK/app/PaintSplash.app"
IN="$APP/Contents"
umask 022
mkdir -p "$IN/MacOS" "$IN/Frameworks" "$IN/Resources" "$WORK/paintsplash.iconset"
cp "$BUILD/paintsplash" "$IN/MacOS/"
for lib in avcodec avutil; do cp "$BUILD"/ffmpeg/lib/lib$lib.[0-9][0-9].dylib "$IN/Frameworks/"; done
lipo "$BUILD/libMoltenVK.dylib" -thin "$ARCH" -output "$IN/Frameworks/libMoltenVK.dylib"
strip -S -x "$IN/MacOS/paintsplash" "$IN"/Frameworks/libav*.dylib
cp "$BUILD/licenses.txt" "$BUILD/ffmpeg-source.txt" "$IN/Resources/"
swift "$SRC/tools/macos/icon.swift" "$ART" "$WORK/paintsplash.iconset"
iconutil -c icns -o "$IN/Resources/paintsplash.icns" "$WORK/paintsplash.iconset"
NUMBER=${VERSION#v}
SYSTEM=$(sed -n 's/^CMAKE_OSX_DEPLOYMENT_TARGET:[A-Z]*=//p' "$BUILD/CMakeCache.txt")
sed -e "s/@VERSION@/${NUMBER%%-*}/" -e "s/@SYSTEM@/$SYSTEM/" "$SRC/tools/macos/Info.plist" > "$IN/Info.plist"
plutil -lint "$IN/Info.plist"
chmod -R u+w,go-w "$APP"
for lib in "$IN"/Frameworks/*.dylib; do codesign --force --sign - --timestamp=none "$lib"; done
codesign --force --sign - --timestamp=none "$APP"
codesign --verify --deep --strict "$APP"
python3 "$SRC/tools/release/guard.py" --abi "macos-$ARCH" "$WORK/app"
if otool -L "$IN/MacOS/paintsplash" "$IN"/Frameworks/*.dylib | grep '^	' | grep -vE '^	(@rpath/|/usr/lib/|/System/Library/)'; then echo "a library from the build machine is needed" >&2; exit 1; fi
rm -f "$OUT/$NAME.zip"
ditto -c -k --norsrc --noextattr --keepParent "$APP" "$OUT/$NAME.zip"
python3 "$SRC/tools/release/guard.py" --abi "macos-$ARCH" "$OUT/$NAME.zip"
