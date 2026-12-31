#!/bin/bash
# Builds gamescope's Vulkan layer, unchanged, for the Flatpak: HDR in the Steam Deck's Game Mode goes through it.
# Only the layer: gamescope itself is the one of the system.
set -e
if [ $# != 2 ]; then echo "usage: gamescope-layer.sh FILES LICENSES" >&2; exit 2; fi
SRC=$(readlink -f "$(dirname "$0")/../..")
FILES=$(readlink -f "$1")
LICENSES=$(readlink -f "$2")
CPU=$(uname -m)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cd "$WORK"
get() {
  curl -sSfL --retry 3 -o "$1.tar.gz" "$2"
  echo "$3  $1.tar.gz" | sha256sum -c --quiet -
  mkdir "$1"
  tar -xzf "$1.tar.gz" --strip-components=1 -C "$1"
}
get gamescope https://github.com/ValveSoftware/gamescope/archive/refs/tags/3.17.4.tar.gz aee568badb4f0b4f93e0bc1cda2a9d56a68874b1ac4834290d424899c01d7312
# the commits that this gamescope names
get vkroots https://github.com/Joshua-Ashton/vkroots/archive/20733b938267dcac60f6ac105dbb757f9cc8df9c.tar.gz 863ee36f80faa84d28e1f73b588f6f52d391d210267938a57f7a8fa14b9fd1ce
get glm https://github.com/g-truc/glm/archive/0af55ccecd98d4e5a8d1fad7de25ba429d60e863.tar.gz e7f187d83523f505eb38dd25d297ea6c0d4ed856d733e808f18253f5a8fa88a0
# the same headers as the program
HEADERS=$(grep -A1 'FetchContent_Declare(vulkan_headers' "$SRC/cmake/desktop.cmake")
get headers "$(grep -oE 'https://[^ ]+' <<< "$HEADERS")" "$(sed -nE 's/.*SHA256=([0-9a-f]{64}).*/\1/p' <<< "$HEADERS")"
CXX=$(command -v g++-12 || command -v g++)
mkdir out
# vkroots names <format> for its log lines, which GCC 12 does not have: {fmt} is the same
if ! "$CXX" -std=c++20 -fsyntax-only -x c++ - <<< '#include <format>' 2> /dev/null; then
  printf '#define FMT_HEADER_ONLY\n#include "%s/runtime/third_party/fmt/include/fmt/format.h"\nnamespace std { using fmt::format; using fmt::format_string; }\n' "$SRC" > out/format
fi
for p in gamescope-swapchain gamescope-limiter; do
  wayland-scanner private-code gamescope/protocol/$p.xml out/$p-protocol.c
  wayland-scanner client-header gamescope/protocol/$p.xml out/$p-client-protocol.h
  "${CXX/g++/gcc}" -O2 -fPIC -c -o out/$p.o out/$p-protocol.c
done
"$CXX" -std=c++20 -O2 -DNDEBUG -DDISABLE_ZENITY -Wno-volatile -fPIC -shared -s -Wl,--no-undefined -ffile-prefix-map="$WORK"=. -Iheaders/include -Ivkroots -Iglm -Iout \
  -o out/layer.so gamescope/layer/VkLayer_FROG_gamescope_wsi.cpp out/*.o -lwayland-client -lX11-xcb -lxcb -lX11
NAME=VkLayer_FROG_gamescope_wsi
install -D -m 755 out/layer.so "$FILES/lib/lib${NAME}_$CPU.so"
mkdir -p "$FILES/share/vulkan/implicit_layer.d"
sed "s|@family@|$CPU|g; s|@lib_dir@|/app/lib|" gamescope/layer/$NAME.json.in > "$FILES/share/vulkan/implicit_layer.d/$NAME.$CPU.json"
{
  printf '\n\n==== The Vulkan layer of gamescope 3.17.4 (https://github.com/ValveSoftware/gamescope), unchanged, only in the Flatpak ====\n\n'
  cat gamescope/LICENSE
  for p in gamescope-swapchain gamescope-limiter; do
    printf '\n\n==== The protocol %s, in that layer ====\n\n' $p
    sed -n '/<copyright>/,/<\/copyright>/{/copyright>/d;s/^ *//;p}' gamescope/protocol/$p.xml
  done
  printf '\n\n==== vkroots, in that layer ====\n\n'
  cat vkroots/LICENSES/MIT.txt
  printf '\n\n==== GLM, in that layer ====\n\n'
  cat glm/copying.txt
  printf '\n\n==== Simple DirectMedia Layer, its message box in that layer ====\n\n'
  sed -n '/^\/\/ Simple DirectMedia Layer/,/^$/s|^// \{0,1\}||p' gamescope/src/messagey.h
} >> "$LICENSES"
