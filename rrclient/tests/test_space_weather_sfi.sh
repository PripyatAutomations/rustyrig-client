#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -I"$root/inc" \
  $(pkg-config --cflags gio-2.0) \
  "$root/rrclient/tests/space_weather_sfi.c" "$root/rrclient/space.weather.c" \
  -o "$tmp/test-space-weather" $(pkg-config --libs gio-2.0) -lm
XDG_CACHE_HOME="$tmp/cache" "$tmp/test-space-weather"
