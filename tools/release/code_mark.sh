#!/bin/sh
set -e
code=$(find "$1" -name recomp_version.h -exec sed -n 's/^#define PAINTSPLASH_RECOMP_VERSION "\([0-9a-f]\{64\}\)"$/\1/p' {} + | sort -u)
[ "${#code}" -eq 64 ] || { echo "not exactly one code mark in $1: $code" >&2; exit 1; }
echo "<!-- $2 code $code -->"
