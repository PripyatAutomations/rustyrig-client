#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Live modem drops must validate current worker state rather than depending
# on the GTK snapshot arriving before the operator draws the wire.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.audio-routing.c
grep -Fq 'static const char *routing_modem_active_engine(unsigned slot)' "$src"
grep -Fq 'rr_local_modem_get(slot, &current)' "$src"
grep -Fq 'if (!current.engine[0])' "$src"
grep -Fq 'routing_modem_source_compatible(routing_modem_active_engine(target_slot),origin_node->id)' "$src"
grep -Fq 'routing_modem_source_compatible(routing_modem_active_engine(modem_slot),n->id)' "$src"
grep -Fq '!routing_modem_source_compatible(routing_modem_active_engine(slot), actual)' "$src"
grep -Fq 'routing_offline_pin_target(x, y, origin' "$src"
grep -Fq 'graph_drag_modem_source_pin = (unsigned)src_pin;' "$src"
grep -Fq 'if (!has_pcm_input && *count < ROUTING_PLUGIN_PORTS_PER_NODE)' "$src"
echo 'PASS: modem patch validation uses authoritative core state and PCM socket identity'
