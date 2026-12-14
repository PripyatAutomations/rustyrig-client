#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Private-call transports must not receive an implicit microphone tap.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
routing=rrclient/gtk/gtk.audio-routing.c
header=inc/rrclient/audio.h
voice=rrclient/dcc.c

grep -Fq '#define RR_AUDIO_MIC_CALL_CAPTURE "mic.calls"' "$header"
grep -Fq 'audio_request_mic_call_capture_source(const char *source)' "$core"
grep -Fq 'audio.mic.calls.source' "$core"
grep -Fq 'g_atomic_int_set(&mic_call_capture_input, source && !strcmp(source, "local.src.dsp0"))' "$core"
grep -Fq 'g_atomic_int_get(&mic_call_capture_input)' "$core"
grep -Fq 'if (audio_enabled) audio_primary_capture_reconcile();' "$core"
grep -Fq 'RR_AUDIO_MIC_CALL_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'rr_audio_graph_add_node(graph, RR_AUDIO_MIC_CALL_CAPTURE, RR_AG_SINK)' "$core"
! grep -Fq 'RR_AUDIO_MIC_CALL_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' "$core"
! grep -Fq 'rr_audio_graph_add_node(graph, RR_AUDIO_MIC_CALL_TRANSPORT' "$core"
grep -Fq 'RRCLIENT_AUDIO_MIC_CALL_SOURCE_BIND, audio_mic_call_capture_source_bind_core' "$core"
grep -Fq 'audio_request_mic_call_capture_source(NULL)' "$routing"
grep -Fq 'audio_request_mic_call_capture_source(graph_snapshot->nodes[selected].id)' "$routing"
grep -Fq 'rrclient_private_call_capture(pcm, frames * sizeof(int16_t))' "$core"
grep -Fq 'void rrclient_private_call_capture(const void *pcm, size_t length)' "$voice"
grep -Fq 'static void rrclient_mic_capture(const char *name,' "$core"
grep -Fq 'static void audio_mic_tx_deliver(const int16_t *pcm, size_t frames) {' "$core"
grep -Fq 'audio_mic_tx_deliver(pcm, frames);' "$core"
grep -Fq 'rr_audio_engine_stream_status(tx_engine, "local.src.dsp0", &live)' "$core"
grep -Fq '!mic_route_mask(live.route)' "$core"
grep -Fq 'if (audio_chat_capture_source_connected(16000))' "$core"
grep -Fq 'audio_pcm_publish_subscribers("local.src.dsp0", samples, len / sizeof(int16_t), &format);' "$core"
if grep -Fq 'rrclient_dcc_capture(' "$core"; then
    echo 'FAIL: legacy direct DCC PCM callback' >&2; exit 1
fi
[ "$(grep -Fc 'rrclient_private_call_capture(' "$core")" -eq 1 ] || {
    echo 'FAIL: unexpected private-call ingress' >&2; exit 1
}
# Every DCC receive source must be graph-visible and disconnected initially.
grep -Fq 'g_snprintf(id, sizeof(id), "dcc.voice.%u",slot)' "$core"
grep -Fq "rr_audio_engine_route(rx_engine, id, 'M')" "$core"
grep -Fq 'audio_local_rx_push_pcm(dcc_sinks[slot].id,pcm->samples' "$core"
grep -Fq 'rr_audio_graph_add_node(graph,id,RR_AG_SOURCE)' "$core"
if grep -Eq 'sink[.]client[.]dcc|fwdsp_audio_playback_start\\(name, pipeline\\)' "$core"; then
    echo 'FAIL: DCC direct hardware playback remains' >&2
    exit 1
fi
echo 'PASS: mic captures once; graph consumers dispatch TX/chat/private-call PCM'
