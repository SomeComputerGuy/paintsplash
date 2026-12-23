#!/bin/bash
set -e
[ $# = 1 ] || { echo "usage: get-tools.sh NEW_FOLDER" >&2; exit 2; }
case $(uname -s) in
  Linux)
    FILE=llvm-mingw-20250709-ucrt-ubuntu-22.04-x86_64.tar.xz
    SHA256=60cafae6474c7411174cff1d4ba21a8e46cadbaeb05a1bace306add301628337 ;;
  *)
    FILE=llvm-mingw-20250709-ucrt-x86_64.zip
    SHA256=82babcd6aae4dc3606e8e0471d816989c384b4bf86a139f184a8b4a1b2c2758d ;;
esac
[ ! -e "$1" ] || { echo "$1 exists" >&2; exit 1; }
mkdir -p "$1"
curl -sSfL --retry 3 -o "$1/$FILE" "https://github.com/mstorsjo/llvm-mingw/releases/download/20250709/$FILE"
echo "$SHA256  $1/$FILE" | sha256sum -c --quiet -
case $FILE in
  *.zip) unzip -q "$1/$FILE" -d "$1"; mv "$1/${FILE%.zip}"/* "$1/"; rmdir "$1/${FILE%.zip}" ;;
  *) tar -C "$1" --strip-components=1 -xf "$1/$FILE" ;;
esac
rm "$1/$FILE"
