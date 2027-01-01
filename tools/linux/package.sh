#!/bin/bash
set -e
if [ $# != 3 ]; then echo "usage: package.sh BUILD OUT VERSION" >&2; exit 2; fi
SRC=$(readlink -f "$(dirname "$0")/../..")
BUILD=$(readlink -f "$1")
VERSION=$3
ID=io.github.somecomputerguy.paintsplash
ART=$SRC/android/app/src/main/res/drawable-nodpi
CPU=$(uname -m)
case "$CPU" in
  x86_64) RUNTIME_SHA256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
  aarch64) RUNTIME_SHA256=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
  *) echo "unsupported processor: $CPU" >&2; exit 1 ;;
esac
RUNTIME_URL=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-$CPU
mkdir -p "$2"
OUT=$(readlink -f "$2")
NAME=paintsplash-linux-$CPU-$VERSION
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
APP=$WORK/$NAME
umask 022
mkdir "$APP"
for lib in "$BUILD"/libavcodec.so.[0-9][0-9] "$BUILD"/libavutil.so.[0-9][0-9]; do install -m 755 "$lib" "$APP/"; done
readelf -d "$BUILD/paintsplash" | grep -qF '[$ORIGIN]' || { echo "the program does not look for its libraries beside itself" >&2; exit 1; }
strip --strip-all -o "$APP/paintsplash" "$BUILD/paintsplash"
strip --strip-unneeded "$APP"/lib*.so.*
install -m 644 "$BUILD/licenses.txt" "$BUILD/ffmpeg-source.txt" "$SRC/tools/linux/$ID.desktop" "$SRC/recomplauncher.json" "$APP/"
convert "$ART/ic_launcher_background.png" "$ART/ic_launcher_foreground.png" -composite -gravity center -crop 683x683+0+0 +repage \
  \( +clone -alpha transparent -fill white -draw "roundrectangle 0,0 682,682 150,150" \) -compose DstIn -composite \
  -resize 512x512 -strip "$APP/$ID.png"
desktop-file-validate "$APP/$ID.desktop"
python3 "$SRC/tools/release/guard.py" --abi "linux-$CPU" "$APP"
DATE=${SOURCE_DATE_EPOCH:-$(git -C "$SRC" log -1 --format=%ct 2>/dev/null || date +%s)}
tar -C "$WORK" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$DATE" -cf - "$NAME" | gzip -9n > "$OUT/$NAME.tar.gz"
install -m 644 "$SRC/tools/linux/appimage-runtime.txt" "$APP/"
mkdir -p "$APP/usr/share/metainfo"
sed "s/@VERSION@/${VERSION#v}/; s/@DATE@/$(date -u -d "@$DATE" +%F)/" "$SRC/tools/linux/$ID.metainfo.xml" > "$APP/usr/share/metainfo/$ID.metainfo.xml"
ln -s paintsplash "$APP/AppRun"
ln -s "$ID.png" "$APP/.DirIcon"
if [ -n "$APPIMAGE_RUNTIME" ]; then cp "$APPIMAGE_RUNTIME" "$WORK/runtime"; else curl -sSfL --retry 3 -o "$WORK/runtime" "$RUNTIME_URL"; fi
echo "$RUNTIME_SHA256  $WORK/runtime" | sha256sum -c --quiet -
env -u SOURCE_DATE_EPOCH mksquashfs "$APP" "$WORK/squashfs" -root-owned -noappend -no-progress -quiet -comp zstd -Xcompression-level 19 -mkfs-time "$DATE" -all-time "$DATE"
cat "$WORK/runtime" "$WORK/squashfs" > "$OUT/$NAME.AppImage"
chmod 755 "$OUT/$NAME.AppImage"
