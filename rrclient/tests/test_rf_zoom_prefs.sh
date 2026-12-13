#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists glib-2.0; then
   echo 'SKIP: GLib development headers unavailable'; exit 0
fi
out=$(mktemp)
trap 'rm -f "$out"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -Iinc $(pkg-config --cflags glib-2.0) \
    rrclient/tests/rf_zoom_prefs.c -o "$out" $(pkg-config --libs glib-2.0) -lm
"$out"
