#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.audio-routing.c
python3 - "$src" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
marquee=s.split('static void routing_marquee_update(void) {',1)[1].split('static void routing_draw_logic_selection',1)[0]
assert 'routing_select_marquee_blocks();' in marquee
assert 'graph_snapshot->node_count' not in marquee
select=s.split('static void routing_select_marquee_blocks(void) {',1)[1].split('static void group_move_block',1)[0]
assert 'group_collect()' in select
assert 'routing_marquee_contains(b->x, b->y, b->w, b->h)' in select
face=s.split('static void routing_multiway_face_draw(cairo_t *cr) {',1)[1].split('static void routing_multiway_menu_choice',1)[0]
assert 'cairo_show_text(cr, "v");\n      cairo_new_path(cr);' in face
assert 'routing_multiway_face_draw(cr);\n   cairo_new_path(cr);' in s
assert 'cairo_new_path(cr);\n   routing_marquee_draw(cr);' in s
print('PASS: isolated dropdown paths and shared marquee inventory')
PY
