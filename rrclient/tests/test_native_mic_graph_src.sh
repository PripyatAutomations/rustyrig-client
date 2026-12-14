#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Native mic capture must be a single producer with a visible 16k FIR edge.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
grep -Fq 'RR_PIPELINE_CAPTURE_NATIVE_MONO' "$core"
grep -Fq 'capture ? audio_hq_capture_rate() : audio_hq_output_rate()' "$core"
grep -Fq 'const rr_audio_host_pcm_format_t format = {.sample_rate = native_rate, .channels = 1};' "$core"
grep -Fq '"audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "' "$core"
grep -Fq 'native_rate,' "$core"
grep -Fq 'Native capture recipe unavailable; refusing legacy 16k fallback' "$core"
grep -Fq 'if (!primary_capture_running) audio_mic_src16_release();' "$core"

grep -Fq 'rr_pcm_resampler_new(rate, 16000)' "$core"
grep -Fq 'rr_pcm_resampler_process(primary_mic_src16,' "$core"
grep -Fq 'rrclient_mic_capture_native("local.src.dsp0.hq",' "$core"
grep -Fq 'rrclient_roomvoice_capture_rate(pcm, frames * sizeof(int16_t), 48000);' "$core"
[ "$(grep -Fc 'rrclient_roomvoice_capture_rate(' "$core")" -eq 1 ] || {
  echo 'FAIL: duplicate native HQ room voice capture tap' >&2
  exit 1
}
grep -Fq 'rrclient_mic_capture("local.src.dsp0", mono,' "$core"
grep -Fq 'const char *converter = "local.src.dsp0.resample16";' "$core"
grep -Fq 'audio_request_mic_rate_binding(bool connected)' "$core"
grep -Fq 'audio.graph.mic.rate16.connected' "$core"
grep -Fq 'g_atomic_int_get(&primary_mic_rate_connected)' "$core"
grep -Fq 'if (!g_atomic_int_get(&primary_mic_rate_connected)) return;' "$core"
grep -Fq 'if (!no_microphone && native_mic_configured)' "$core"
grep -Fq 'primary_mic_src16 && primary_capture_running ? RR_AG_HEALTHY : RR_AG_STOPPED' "$core"
grep -Fq 'event_on_message_domain_token(RRCLIENT_AUDIO_MIC_RATE_BIND' "$core"

grep -Fq 'rr_audio_graph_set_pcm_rates(graph, "local.src.dsp0.hq", 0, rate);' "$core"
grep -Fq 'no_microphone ? RR_AG_STOPPED : primary_capture_running ? RR_AG_HEALTHY :' "$core"
grep -Fq 'primary_mic_native_rate ? primary_mic_native_rate : audio_hq_capture_rate(), 16000);' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, "local.src.dsp0.hq", converter, RR_AG_NORMAL)' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, converter, "local.src.dsp0", RR_AG_NORMAL)' "$core"
grep -Fq 'if (need_primary && primary_capture_running && primary_mic_native_capture &&' "$core"
grep -Fq 'primary_modem_hq_shared = true;' "$core"
grep -Fq '(primary_mic_native_capture && !primary_modem_hq_shared)' "$core"
grep -Fq 'if (!primary_modem_hq_shared) {' "$core"

grep -Fq 'audio_mic_src16_release();' "$core"
echo 'PASS: native mic source has one prepared graph rate adapter and no duplicate HQ device'
