#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# private-call/legacy voice capture must never receive an implicit microphone tap.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
routing=rrclient/gtk/gtk.audio-routing.c
header=inc/rrclient/audio.h

grep -Fq '#define RR_AUDIO_MIC_CALL_CAPTURE "mic.calls"' "$header"
grep -Fq 'audio_request_mic_call_capture_source(const char *source)' "$core"
grep -Fq 'audio.mic.calls.source' "$core"
grep -Fq 'g_atomic_int_set(&mic_call_capture_input, source && !strcmp(source, "local.src.dsp0"))' "$core"
grep -Fq 'g_atomic_int_get(&mic_call_capture_input)' "$core"
grep -Fq 'RR_AUDIO_MIC_CALL_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'RR_AUDIO_MIC_CALL_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' "$core"
grep -Fq 'RR_AUDIO_MIC_CALL_TRANSPORT_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'RR_AUDIO_MIC_CALL_SOURCE_BIND_BAD' "$core" && {
  echo "FAIL: wrong event spelling" >&2
  exit 1
} || :
grep -Fq 'RRCLIENT_AUDIO_MIC_CALL_SOURCE_BIND, audio_mic.calls_capture_source_bind_core' "$core"
grep -Fq 'audio_request_mic_call_capture_source(NULL)' "$routing"
grep -Fq 'audio_request_mic_call_capture_source(graph_snapshot->nodes[selected].id)' "$routing"
[ "$(grep -c 'rrclient_mic_capture(' "$core")" -eq 1 ] || {
  echo "FAIL: direct private-call PCM ingress bypass" >&2
  exit 1
}
echo 'PASS: private-call PCM has a visible, disconnected-by-default graph input'
