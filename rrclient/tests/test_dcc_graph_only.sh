#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# DCC/legacy voice capture must never receive an implicit microphone tap.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
routing=rrclient/gtk/gtk.audio-routing.c
header=inc/rrclient/audio.h

grep -Fq '#define RR_AUDIO_DCC_CAPTURE "dcc.capture"' "$header"
grep -Fq 'audio_request_dcc_capture_source(const char *source)' "$core"
grep -Fq 'audio.dcc.capture.source' "$core"
grep -Fq 'g_atomic_int_set(&dcc_capture_input, source && !strcmp(source, "local.src.dsp0"))' "$core"
grep -Fq 'g_atomic_int_get(&dcc_capture_input)' "$core"
grep -Fq 'RR_AUDIO_DCC_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'RR_AUDIO_DCC_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' "$core"
grep -Fq 'RR_AUDIO_DCC_TRANSPORT_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'RR_AUDIO_DCC_SOURCE_BIND' "$core" && {
  echo "FAIL: wrong event spelling" >&2
  exit 1
} || :
grep -Fq 'RRCLIENT_AUDIO_DCC_SOURCE_BIND, audio_dcc_capture_source_bind_core' "$core"
grep -Fq 'audio_request_dcc_capture_source(NULL)' "$routing"
grep -Fq 'audio_request_dcc_capture_source(graph_snapshot->nodes[selected].id)' "$routing"
[ "$(grep -c 'rrclient_dcc_capture(' "$core")" -eq 1 ] || {
  echo "FAIL: direct DCC PCM ingress bypass" >&2
  exit 1
}
echo 'PASS: DCC PCM has a visible, disconnected-by-default graph input'
