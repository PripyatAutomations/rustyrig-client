#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists gtk+-3.0 librustyui; then
   echo 'SKIP: annotation regression requires GTK3 and RustyUI'
   exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu2x -I. $(pkg-config --cflags gtk+-3.0 librustyui) \
   rrclient/tests/canvas_marks.c rrclient/gtk/gtk.canvas-marks.c \
   $(pkg-config --libs gtk+-3.0 librustyui) -lm -o "$work/canvas_marks"
"$work/canvas_marks"
