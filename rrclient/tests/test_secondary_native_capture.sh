#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Secondary microphones use one physical/native capture and one visible,
# disconnectable rate-domain crossing. Regression for duplicate HQ readers.
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
ui=rrclient/gtk/gtk.audio-routing.c
header=inc/rrclient/audio.h

grep -Fq 'static void audio_extra_capture_native_pcm(' "$core"
grep -Fq 'rr_pcm_resampler_new(audio_hq_capture_rate(), 16000)' "$core"
grep -Fq 'ep->modem_hq_shared = ep->started && ep->native_capture && wanted;' "$core"
grep -Fq 'audio_extra_capture_native_pcm, ep)' "$core"
grep -Fq 'RR_PIPELINE_CAPTURE_NATIVE_MONO' "$core"
grep -Fq 'g_atomic_int_get(&ep->rate16_connected)' "$core"
grep -Fq 'audio_request_device_rate_binding(const char *source, bool connected)' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, hq, converter, RR_AG_NORMAL)' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, converter, ep->id, RR_AG_NORMAL)' "$core"
grep -Fq 'routing_secondary_rate_edge' "$ui"
grep -Fq 'audio_request_device_rate_binding(secondary_root, false)' "$ui"
grep -Fq 'audio_request_device_rate_binding(routing_device_rate_target, true)' "$ui"
grep -Fq 'RRCLIENT_AUDIO_DEVICE_RATE_BIND' "$header"
# Secondary native HQ is always delivered by the same selected capture;
# no second independent endpoint or drain may survive the migration.
! grep -Fq 'ep->native_hq' "$core"
! grep -Fq 'audio_native_extra_hq_feed' "$core"
! grep -Fq 'fwdsp_audio_capture_start_rate(name, recipe, rate, audio_extra_modem_hq_pcm, ep)' "$core"
echo 'PASS: secondary mic has one capture owner and editable 16k SRC'
