#!/bin/bash
set -e
test $# -gt 0 || exit 1
fail=0
for f in "$@"; do
  min=
  while read -r align; do
    a=$((align))
    if [ -z "$min" ] || [ "$a" -lt "$min" ]; then
      min=$a
    fi
  done < <(readelf -lW "$f" | awk '$1 == "LOAD" {print $NF}')
  if [ -z "$min" ] || [ "$min" -lt 16384 ]; then
    echo "$f: LOAD alignment ${min:-none} below 16384" >&2
    fail=1
  fi
done
exit $fail
