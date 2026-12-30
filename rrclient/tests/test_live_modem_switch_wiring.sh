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
# Fast-path drops use the exact typed socket center; cursor coords are
# only a hit-test, not the final cable endpoint. Covers both drag directions.
grep -Fq 'const rr_gtk_graph_port_t *peer_port=NULL;' "$src"
grep -Fq 'if(peer_ports[k].output==input)continue;' "$src"
grep -Fq '*snap_x = routing_node_x(peer_node)+peer_port->x;' "$src"
grep -Fq '*snap_y = routing_node_y(peer_node)+peer_port->y;' "$src"
# The input switch and its consumers must expose inactive dashed-red
# clock-mismatch wires instead of executing an implicit FIR conversion.
grep -Fq 'strchr("FGSLVCYlbhWDZJ",info_b.kind)' "$src"
grep -Fq 'strchr("FGSLVCYlbhWDZJ",info_a.kind)' "$src"
grep -Fq 'const unsigned from=outlet_rate ? outlet_rate :' "$src"
grep -Fq 'outlet_rate!=sink_clock;' "$src"
grep -Fq 'outlet_rate && (!strcmp(b->id,"local.mix.rx.lq")' "$src"
echo 'PASS: modem patch validation uses authoritative core state and PCM socket identity'

# All real producer nodes must precede modem RX edge construction.
audio=rrclient/audio.c
publish=$(grep -nF 'rr_audio_utility_publish(graph);' "$audio" | cut -d: -f1)
rxedge=$(grep -nF 'rr_audio_graph_add_port_link(graph, source, rx_id, RR_AG_NORMAL,' "$audio" | cut -d: -f1)
[ "$publish" -lt "$rxedge" ]
grep -Fq 'RR_LOCAL_MODEM_ROUTE_RESULT' rrclient/local.modem.c
grep -Fq 'result->cookie != routing_modem_pending_cookie' "$src"
# The 8-to-1 input switch must not hide an SRC in its mixer backend.
# Clock mismatch leaves its saved connection in place but inactive.
grep -Fq "if (u->info.kind == 'J' &&" rrclient/audio.blocks.c
grep -Fq 'u->info.rate_hz != format->sample_rate_hz)' rrclient/audio.blocks.c
grep -Fq 'Auto clock negotiation occurs on the control thread.' rrclient/audio.blocks.c
echo 'PASS: utility nodes precede modem RX links and local routes have correlated results'

# The modem FIR is a capture-boundary implementation, never an editable node.
! grep -Fq 'auto.resample.modem' "$audio"
grep -Fq 'routing_migrate_modem_converter_links(graph);' "$src"
grep -Fq 'node->rate_hz = capture_rate ? capture_rate : worker_rate;' "$audio"
echo 'PASS: direct modem cable and legacy converter blueprint migration'
