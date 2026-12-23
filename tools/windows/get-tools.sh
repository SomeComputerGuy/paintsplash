#!/bin/bash
set -e
[ $# = 1 ] || { echo "usage: get-tools.sh NEW_FOLDER" >&2; exit 2; }
HOST=${PROCESSOR_ARCHITECTURE:-$(uname -m)}
case $(uname -s)-$HOST in
  Linux-aarch64)
    FILE=llvm-mingw-20250709-ucrt-ubuntu-22.04-aarch64.tar.xz
    SHA256=7db379b2af59a2a45f002a32893c9461222939f4ddbb8bcef7d2b4a986761287 ;;
  Linux-*)
    FILE=llvm-mingw-20250709-ucrt-ubuntu-22.04-x86_64.tar.xz
    SHA256=60cafae6474c7411174cff1d4ba21a8e46cadbaeb05a1bace306add301628337 ;;
  *-ARM64)
    FILE=llvm-mingw-20250709-ucrt-aarch64.zip
    SHA256=167e9afb1288f6d8c68d0d38f5236d34d3c773768b6d885a39a344c733e46977 ;;
  *)
    FILE=llvm-mingw-20250709-ucrt-x86_64.zip
    SHA256=82babcd6aae4dc3606e8e0471d816989c384b4bf86a139f184a8b4a1b2c2758d ;;
esac
[ ! -e "$1" ] || { echo "$1 exists" >&2; exit 1; }
mkdir -p "$1"
curl -sSfL --retry 3 -o "$1/$FILE" "https://github.com/mstorsjo/llvm-mingw/releases/download/20250709/$FILE"
echo "$SHA256  $1/$FILE" | sha256sum -c -
case $FILE in
  *.zip) unzip -q "$1/$FILE" -d "$1"; mv "$1/${FILE%.zip}"/* "$1/"; rmdir "$1/${FILE%.zip}" ;;
  *) tar -C "$1" --strip-components=1 -xf "$1/$FILE" ;;
esac
rm "$1/$FILE"
