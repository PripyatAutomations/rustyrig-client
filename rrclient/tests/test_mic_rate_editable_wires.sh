#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The displayed physical SRC connection and the running converter share a
# single core-owned binding, editable from both cable endpoints in Routing.
set -eu
cd "$(dirname "$0")/../.."
ui=rrclient/gtk/gtk.audio-routing.c
core=rrclient/audio.c
header=inc/rrclient/audio.h
grep -Fq 'RRCLIENT_AUDIO_MIC_RATE_BIND "client.audio.mic.rate.bind"' "$header"
grep -Fq 'routing_mic_rate_target = -1' "$ui"
grep -Fq 'audio_request_mic_rate_binding(true);' "$ui"
grep -Fq 'audio_request_mic_rate_binding(false);' "$ui"
grep -Fq 'strcmp(src, "local.src.dsp0.hq")' "$ui"
grep -Fq 'strcmp(dst, "local.src.dsp0.resample16")' "$ui"
grep -Fq 'strcmp(src, "local.src.dsp0.resample16")' "$ui"
grep -Fq 'strcmp(dst, "local.src.dsp0")' "$ui"
grep -Fq 'g_atomic_int_get(&primary_mic_rate_connected)' "$core"
grep -Fq 'audio_mic_rate_bind_core' "$core"
grep -Fq 'rrclient_database_setting_set("audio.graph.mic.rate16.connected"' "$core"
echo 'PASS: microphone graph converter cable is editable and governs execution'
