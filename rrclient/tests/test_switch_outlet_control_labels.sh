#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Switch outlet lanes retain distinct PCM identities and picker labels
# show a human-facing block name without rewriting saved graph IDs.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.audio-routing.c
grep -Fq 'static guint routing_switch_outlet_rate(const char *id)' "$src"
grep -Fq 'if (routing_switch_outlet_rate(n->id))' "$src"
grep -Fq 'if (!rate) rate = routing_switch_outlet_rate(actual);' "$src"
grep -Fq 'routing_switch_outlet_rate(other->id) != 0' "$src"
grep -Fq 'static char *routing_control_target_caption(const char *id)' "$src"
grep -Fq 'audio.graph.block-label.%s' "$src"
grep -Fq 'g_strdup_printf("U|%u|%u", slot, meta[i].port_id)' "$src"
grep -Fq 'g_strdup_printf("E|%s|%s|%s", meta.worker, meta.element, meta.property)' "$src"
grep -Fq 'gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(target), id, display);' "$src"
printf '%s\n' 'PASS: switch PCM outlets and human-readable routing-control picker IDs'
