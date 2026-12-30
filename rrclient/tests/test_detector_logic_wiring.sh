#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Source guard only: actual GTK drag and saved-wire behavior needs user test.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.audio-routing.c
control=rrclient/gtk/gtk.control-graph.c
grep -Fq 'routing_trunk_port_signal(graph_drag_source, graph_drag_channel,' "$src"
grep -Fq 'FALSE, NULL) == RR_SIGNAL_BOOL)' "$src"
grep -Fq "info.kind == 'Y' || info.kind == 'V'" "$src"
grep -Fq 'rr_logic_canvas_connect_source(source, gx, gy)' "$src"
grep -Fq 'routing_detector_boolean_hit(x, y, out, px, py)' "$src"
grep -Fq 'ports[p].signal!=RR_GTK_GRAPH_SIGNAL_BOOLEAN' "$src"
grep -Fq 'return routing_onair_source_on_page(out);' "$src"
# Input-first gestures use the same shared typed output hit callback.
grep -Fq 'routing_detector_boolean_hit(x,y,out,NULL,NULL)' "$src"
grep -Fq 'rr_logic_canvas_set_external_output_hit(routing_logic_external_output_hit)' "$src"
# Saved logical wiring uses the exact visible Boolean detector port center.
grep -Fq "if (info.kind == 'Y' || info.kind == 'V')" "$src"
grep -Fq 'ports[p].signal!=RR_GTK_GRAPH_SIGNAL_BOOLEAN)continue;' "$src"
grep -Fq '*x=routing_node_x(n)+ports[p].x;' "$src"
grep -Fq '*y=routing_node_y(n)+ports[p].y;' "$src"
# No generic utility block fallback in reverse-drag source selection.
sed -n '/^static gboolean routing_logic_output_at(/,/^static gboolean routing_logic_bind_external(/p' "$src" |
   grep -Fq 'routing_detector_boolean_hit'
if sed -n '/^static gboolean routing_logic_output_at(/,/^static gboolean routing_logic_bind_external(/p' "$src" |
   grep -Fq 'g_str_has_prefix(node->id, "proc.utility.")'; then
   echo "FAIL: reverse drag accepts untyped utility outputs" >&2
   exit 1
fi
grep -Fq 'external_output_hit(x, y, out)' "$control"
echo 'PASS: DETECT to gate uses typed Boolean descriptors in both drag directions'
