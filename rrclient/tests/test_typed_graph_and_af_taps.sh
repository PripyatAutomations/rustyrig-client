#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The GTK view can reorder live/offline nodes, but the typed graph remains
# authoritative for pin signal types, wire identity and endpoints.
set -eu
cd "$(dirname "$0")/../.."
ui=rrclient/gtk/gtk.audio-routing.c
core=rrclient/audio.c
utility=rrclient/audio.blocks.c
grep -Fq 'merged->typed_ports[merged->typed_port_count++] = port;' "$ui"
grep -Fq 'merged->typed_wires[merged->typed_wire_count++] = wire;' "$ui"
grep -Fq 'port.node = incoming_to_display[port.node];' "$ui"
grep -Fq 'wire.src = incoming_to_display[wire.src];' "$ui"
grep -Fq 'wire.dst = incoming_to_display[wire.dst];' "$ui"
grep -Fq 'routing_requires_typed_ports(n->id)' "$ui"
grep -Fq 'routing_no_ports_sentinel' "$ui"
grep -Fq 'RR_AUDIO_CHAT_PTT_OUTPUT_SOCKET, RR_SIGNAL_BOOL, TRUE' "$core"
grep -Fq 'RR_AUDIO_CHAT_PTT_SOCKET, RR_SIGNAL_BOOL, FALSE' "$core"
# The mandatory 16k -> HQ route is protected but rx.mix remains
# an independently available fanout point for a passive AF viewer.
grep -Fq 'audio_pcm_publish_bus("rx.mix", pcm, frames, 16000);' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, "rx.mix", "rx16.resample", RR_AG_NORMAL);' "$core"
grep -Fq 'af_bus_tap = af_view' "$ui"
grep -Fq '!strcmp(other->id, "rx.mix")' "$ui"
grep -Fq 'rr_af_spectrum_push_rate(id, pcm, frames, format->sample_rate_hz, format->channels);' "$utility"
! grep -Fq 'routing_link_disconnectable(const rr_ag_view_link_t *link) { return TRUE;' "$ui"
echo 'PASS: typed pins/wires preserved, control-only PTT and pre-SRC AF fanout'
