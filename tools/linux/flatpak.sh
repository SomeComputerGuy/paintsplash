#!/bin/bash
# Makes the Flatpak from the .tar.gz that package.sh has put into OUT: the same program in both.
set -e
if [ $# != 2 ]; then echo "usage: flatpak.sh OUT VERSION" >&2; exit 2; fi
SRC=$(readlink -f "$(dirname "$0")/../..")
OUT=$(readlink -f "$1")
VERSION=$2
ID=io.github.somecomputerguy.paintsplash
RUNTIME=26.08
CPU=$(uname -m)
NAME=paintsplash-linux-$CPU-$VERSION
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
umask 022
tar -C "$WORK" -xzf "$OUT/$NAME.tar.gz"
PROGRAM=$WORK/$NAME
APP=$WORK/app
SHARE=$APP/files/share
DATE=$(stat -c %Y "$PROGRAM/paintsplash")
# what "flatpak build-init" writes; that one wants the whole Sdk installed
mkdir -p "$APP/files" "$APP/var"
printf '[Application]\nname=%s\nruntime=%s\nsdk=%s\n' $ID "org.freedesktop.Platform/$CPU/$RUNTIME" "org.freedesktop.Sdk/$CPU/$RUNTIME" > "$APP/metadata"
install -D -m 755 -t "$APP/files/bin" "$PROGRAM/paintsplash" "$PROGRAM"/lib*.so.*
install -D -m 644 -t "$SHARE/licenses/$ID" "$PROGRAM/licenses.txt" "$PROGRAM/ffmpeg-source.txt"
"$SRC/tools/linux/gamescope-layer.sh" "$APP/files" "$SHARE/licenses/$ID/licenses.txt"
install -D -m 644 -t "$SHARE/applications" "$PROGRAM/$ID.desktop"
for size in 64 128 256 512; do
  mkdir -p "$SHARE/icons/hicolor/${size}x$size/apps"
  convert "$PROGRAM/$ID.png" -resize ${size}x$size -strip "$SHARE/icons/hicolor/${size}x$size/apps/$ID.png"
done
mkdir -p "$SHARE/metainfo"
sed "s/@VERSION@/${VERSION#v}/; s/@DATE@/$(date -u -d "@$DATE" +%F)/" "$SRC/tools/linux/$ID.metainfo.xml" > "$SHARE/metainfo/$ID.metainfo.xml"
appstreamcli validate --no-net "$SHARE/metainfo/$ID.metainfo.xml"
appstreamcli compose --prefix=/ --origin=$ID --components=$ID --result-root="$APP/files" --data-dir="$SHARE/app-info/xmls" --icons-dir="$SHARE/app-info/icons/flatpak" "$APP/files"
# all devices: controllers need /dev/input and /dev/hidraw*, and Flatpak before 1.16 has no smaller permission for them
# gamescope-0: gamescope's Vulkan layer reaches the gamescope of the Steam Deck's Game Mode through it
# Game Mode has no file chooser of the system, so the app shows its own and needs the rights itself:
#   home, /run/media, /media and /mnt, read only: the player's game, backups and packs, on the internal disk, on cards and drives and on network drives
#   Documents/PaintSplash: the one place outside its own folder it writes to, for backups
#   the Flatpak of Cemu, read only: its saves, which the right for home leaves out
flatpak build-finish "$APP" --command=paintsplash --share=ipc --share=network --socket=wayland --socket=fallback-x11 --socket=pulseaudio --device=all --filesystem=xdg-run/gamescope-0:ro --filesystem=home:ro --filesystem=/run/media:ro --filesystem=/media:ro --filesystem=/mnt:ro --filesystem=xdg-documents/PaintSplash:create --filesystem=~/.var/app/info.cemu.Cemu/data/Cemu:ro
flatpak build-export --arch="$CPU" --disable-sandbox --timestamp="$(date -u -d "@$DATE" +%FT%TZ)" "$WORK/repo" "$APP" stable
flatpak build-bundle --arch="$CPU" --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo "$WORK/repo" "$OUT/$NAME.flatpak" $ID stable
