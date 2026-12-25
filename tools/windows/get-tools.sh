#!/bin/bash
set -e
[ $# = 1 ] || { echo "usage: get-tools.sh NEW_FOLDER" >&2; exit 2; }
HOST=${PROCESSOR_ARCHITECTURE:-$(uname -m)}
case $(uname -s)-$HOST in
  Linux-aarch64)
    FILE=llvm-mingw-20261215-ucrt-ubuntu-22.04-aarch64.tar.xz
    SHA256=8285046ceb5fb848bcdb8db2bdaef075725453b128ab339f8d4498140dd62eb5 ;;
  Linux-*)
    FILE=llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz
    SHA256=7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be ;;
  *-ARM64)
    FILE=llvm-mingw-20261215-ucrt-aarch64.zip
    SHA256=229e7ee3a76c1a8a1814691508bbd1671976262f7b63b9c260aeac3bad047bc6 ;;
  *)
    FILE=llvm-mingw-20261215-ucrt-x86_64.zip
    SHA256=3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797 ;;
esac
[ ! -e "$1" ] || { echo "$1 exists" >&2; exit 1; }
mkdir -p "$1"
curl -sSfL --retry 3 -o "$1/$FILE" "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/$FILE"
echo "$SHA256  $1/$FILE" | sha256sum -c -
case $FILE in
  *.zip) unzip -q "$1/$FILE" -d "$1"; mv "$1/${FILE%.zip}"/* "$1/"; rmdir "$1/${FILE%.zip}" ;;
  *) tar -C "$1" --strip-components=1 -xf "$1/$FILE" ;;
esac
rm "$1/$FILE"
