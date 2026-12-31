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
# Output lane SOURCE aliases must never acquire the generic gain overlay.
grep -Fq 'if (routing_switch_outlet(n->id, NULL, NULL))' "$src"
# The label tape has a separate double-click hitbox and uses the normal
# block-label editor; the selector only owns its row below the tape.
grep -Fq 'routing_multiway_label_press(event, gx, gy)' "$src"
grep -Fq 'routing_context_block_label(GTK_MENU_ITEM(item), NULL)' "$src"
grep -Fq 'y < ny + 58. || y > ny + 81.' "$src"
# Untouched SPARE ports remain rate-typed and routable without active frames.
grep -Fq 'if (routing_switch_outlet_rate(n->id))' "$src"
grep -Fq 'switch_info.kind == '\''Z'\''' rrclient/audio.c
grep -Fq 'return switch_info.rate_hz;' rrclient/audio.c
# The current compact switch design packs wired outlets plus exactly
# one lowest-free SPARE. Render, hit testing, and dynamic face height must
# use the SAME row calculation; do not assert the retired fixed-row layout.
grep -Fq 'gboolean used[RR_AUDIO_SWITCH_OUTPUT_MAX + 1]' "$src"
grep -Fq 'if (!used[i]) { first_free = i; break; }' "$src"
grep -Fq 'if (!used[output] && output != first_free)' "$src"
grep -Fq 'if (used[i] || i == first_free) ++visible_row;' "$src"
grep -Fq 'if (row) *row = visible_row;' "$src"
grep -Fq 'if (spare) *spare = !used[output];' "$src"
grep -Fq 'routing_switch_outlet_row(slot, output, &row, &spare)' "$src"
grep -Fq 'last_row = MAX(last_row, row);' "$src"
grep -Fq 'return 218. + 30. * last_row;' "$src"
grep -Fq '.y = 146. + 30. * row' "$src"

# The PCM switch may save a cable from an inactive SDR at a supported
# native rate, without inventing an implicit downstream converter.
grep -Fq 'info.kind == '\''Z'\'' && other->type == RR_AG_SOURCE' "$src"
grep -Fq 'g_str_has_prefix(other->id, "local.sdr.")' "$src"
grep -Fq 'mixer || af_view || recorder || info.kind == '\''Z'\''' "$src"
# Label, selector and sockets must occupy distinct rows.
grep -Fq 'nodes[i].label_tape = NULL;' "$src"
grep -Fq 'pango_layout_set_text(layout, user_label, -1);' "$src"
grep -Fq 'routing_node_y(node) + 88.' "$src"
grep -Fq '.y = 146.' "$src"
grep -Fq '.y = 190.' "$src"
grep -Fq 'utility.kind == '\''Z'\'' || utility.kind == '\''J'\''' "$src"
# No utility switch is allowed to enable trunk-wide port painting.
if grep -A 10 "if (info.kind == 'Z') {" "$src" | grep -Eq '(face|nodes\[i\])\.trunk_rows[[:space:]]*='; then
    echo 'FAIL: Output Switch uses trunk faceplate bands' >&2
    exit 1
fi
# The switch's input anchors must lie on its left edge.
grep -Fq '.output = FALSE, .x = 0., .y = 146.' "$src"
grep -Fq '.output = FALSE, .x = 0., .y = 190.' "$src"
# Core C binding must include the two multiway classes.
grep -Fq "u->info.kind != 'Z' && u->info.kind != 'J') ||" rrclient/audio.blocks.c
grep -Fq 'round(CLAMP(control->effect_value,0.,10.) * choices / 10.)' "$src"
grep -Fq 'value = CLAMP(value, 0., (double)choices) * 10. / choices;' "$src"
grep -Fq 'modems[other].slot < slot' rrclient/audio.c
# Explicit block deletion must discard saved visual cable intent; ordinary worker
# disappearance must retain the dormant intent for reconnect/recovery.
grep -Fq 'routing_intent_drop_node(&graph_snapshot->nodes[i]);' "$src"
grep -Fq 'routing_delete_wire_filter(merged);' "$src"
grep -Fq 'routing_delete_wire_acknowledge(incoming);' "$src"
grep -Fq 'routing_deleted_wire_matches(deleted, g, link)' "$src"
grep -Fq 'routing_wire_endpoint(&g->nodes[link->src]' "$src"
grep -Fq 'routing_wire_endpoint(&g->nodes[link->dst]' "$src"
# Switch outlets are stable graph identities, not renumbered visual rows.
grep -Fq 'socket_id = output' "$src"
grep -Fq 'if (routing_switch_outlet(id, &s, &o)' "$src"

echo 'PASS: switch input geometry, CV selection and engine-relative modem labels'
echo 'PASS: switch layout and deleted/dormant wire intent invariants'
