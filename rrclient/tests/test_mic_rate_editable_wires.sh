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
echo 'PASS: separate microphone SRC input/output cables, runtime requires both'
