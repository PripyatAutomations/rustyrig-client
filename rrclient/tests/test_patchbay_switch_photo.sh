#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Keep multiway PCM controls separate from full-width trunk terminal rows,
# and export screenshots with an opaque theme-composited background.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.audio-routing.c
grep -Fq 'CAIRO_FORMAT_RGB24,w,h' "$src"
grep -Fq 'gtk_style_context_get(style, gtk_style_context_get_state(style),' "$src"
grep -Fq 'routing_page_background_draw(cr);' "$src"
grep -Fq 'routing_multiway_face_draw(cr);' "$src"
grep -Fq 'routing_switch_outlet_row(slot, output, NULL, NULL)' "$src"
# No utility switch is allowed to enable trunk-wide port painting.
if grep -A 10 "if (info.kind == 'Z') {" "$src" | grep -Eq '(face|nodes\[i\])\.trunk_rows[[:space:]]*='; then
    echo 'FAIL: Output Switch uses trunk faceplate bands' >&2
    exit 1
fi
echo 'PASS: opaque screenshot export and separate PCM switch faceplate'
