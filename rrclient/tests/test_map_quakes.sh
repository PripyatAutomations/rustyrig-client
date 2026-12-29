#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=$(mktemp)
trap 'rm -f "$out"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -I"$root/inc" \
  $(pkg-config --cflags glib-2.0 librustyaxe) \
  "$root/rrclient/tests/map_quakes.c" "$root/rrclient/map.quakes.c" \
  -o "$out" $(pkg-config --libs glib-2.0 librustyaxe)
"$out"
