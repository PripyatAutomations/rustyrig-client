#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# One native microphone clock, independently patchable HQ->SRC->16k chain.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
header=inc/rrclient/audio.h
grep -Fq 'rr_pcm_resampler_new(rate, 16000)' "$core"
grep -Fq 'rr_pcm_resampler_process(primary_mic_src16,' "$core"
grep -Fq 'rr_pcm_resampler_reset(primary_mic_src16)' "$core"
grep -Fq 'rrclient_mic_capture_native("local.dsp0.mic.hq",' "$core"
grep -Fq 'rrclient_mic_capture("local.dsp0.mic.lq", mono,' "$core"
grep -Fq 'const char *converter = "local.dsp0.mic.resample.lq";' "$core"
grep -Fq 'audio_request_mic_rate_edge(bool input_edge, bool connected)' "$core"
grep -Fq 'void audio_request_mic_rate_edge(bool input_edge, bool connected);' "$header"
grep -Fq '"audio.graph.mic.rate16.input"' "$core"
grep -Fq '"audio.graph.mic.rate16.output"' "$core"
grep -Fq 'if (!audio_mic_rate_graph_connected()) return;' "$core"
grep -Fq 'if (g_atomic_int_get(&primary_mic_rate_input_connected))' "$core"
grep -Fq 'if (g_atomic_int_get(&primary_mic_rate_output_connected))' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, "local.dsp0.mic.hq", converter, RR_AG_NORMAL);' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, converter, "local.dsp0.mic.lq", RR_AG_NORMAL);' "$core"
grep -Fq 'RR_PIPELINE_CAPTURE_NATIVE_MONO' "$core"
grep -Fq 'Native capture recipe unavailable; refusing legacy 16k fallback' "$core"
grep -Fq 'if (!primary_capture_running) audio_mic_src16_release();' "$core"
grep -Fq 'if (need_primary && primary_capture_running && primary_mic_native_capture &&' "$core"
grep -Fq 'if (!primary_modem_hq_shared) {' "$core"
! grep -Fq 'primary_mic_rate_connected' "$core"
echo 'PASS: native mic SRC only runs with two saved live edges'
