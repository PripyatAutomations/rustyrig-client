#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# Health/readiness must not remove a declared physical PCM socket.
grep -Fq 'g_str_has_prefix(node->id, "local.src.")' rrclient/audio.c
grep -Fq 'rr_audio_graph_set_health(graph, "local.src.dsp0.hq",' rrclient/audio.c
grep -Fq '(primary_capture_running && primary_mic_native_capture) || primary_modem_hq_running' rrclient/audio.c
grep -Fq 'gboolean af_view = info.kind == RR_UTILITY_AF_VIEW;' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'rr_af_spectrum_push_rate(id, pcm, frames, format->sample_rate_hz, format->channels)' rrclient/audio.blocks.c
echo "PASS: offline physical HQ source remains PCM-capable for AF connections"
