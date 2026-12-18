#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The primary microphone SRC has two independent user-owned PCM edges.
set -eu
cd "$(dirname "$0")/../.."
ui=rrclient/gtk/gtk.audio-routing.c
core=rrclient/audio.c
header=inc/rrclient/audio.h
grep -Fq 'void audio_request_mic_rate_edge(bool input_edge, bool connected);' "$header"
grep -Fq 'audio_request_mic_rate_edge(routing_mic_rate_input_edge, true);' "$ui"
grep -Fq 'audio_request_mic_rate_edge(!strcmp(src, "local.dsp0.mic.hq"), false);' "$ui"
grep -Fq '"local.dsp0.mic.hq"' "$ui"
grep -Fq '"local.dsp0.mic.resample.lq"' "$ui"
grep -Fq '"local.dsp0.mic.lq"' "$ui"
grep -Fq 'audio_mic_rate_graph_connected()' "$core"
grep -Fq 'audio.graph.mic.rate16.input' "$core"
grep -Fq 'audio.graph.mic.rate16.output' "$core"
grep -Fq 'if (g_atomic_int_get(&primary_mic_rate_input_connected))' "$core"
grep -Fq 'if (g_atomic_int_get(&primary_mic_rate_output_connected))' "$core"
! grep -Fq 'primary_mic_rate_connected' "$core"
! grep -Fq 'audio_request_mic_rate_binding(' "$ui"
grep -Fq 'void audio_request_device_rate_edge(const char *source, bool input_edge, bool connected);' "$header"
grep -Fq 'audio_extra_rate16_wired(ep)' "$core"
grep -Fq 'rate16_input_connected' "$core"
grep -Fq 'rate16_output_connected' "$core"
grep -Fq 'routing_device_rate_input_edge = input_edge;' "$ui"
grep -Fq 'audio_request_device_rate_edge(secondary_root, secondary_input_edge, false);' "$ui"
! grep -Fq 'rate16_connected' "$core"
grep -Fq 'RRCLIENT_AUDIO_TX_TRANSPORT_BIND' "$header"
grep -Fq 'audio_request_tx_transport_binding(true);' "$ui"
grep -Fq 'audio_request_tx_transport_binding(false);' "$ui"
grep -Fq 'packet->transport_generation == g_atomic_int_get(&tx_transport_generation)' "$core"
grep -Fq 'audio.graph.tx.transport.connected' "$core"
echo 'PASS: independent mic SRC edges on every capture and gated TX transport'
