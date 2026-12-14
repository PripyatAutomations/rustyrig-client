#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# Chat microphone capture must require explicit graph binding.
grep -Fq 'audio_chat_capture_source_connected(16000)' rrclient/audio.c
grep -Fq 'audio_chat_capture_source_connected(48000)' rrclient/audio.c
grep -Fq 'rr_audio_graph_port_connect(graph, chat_input,' rrclient/audio.c
grep -Fq 'RR_AUDIO_CHAT_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' rrclient/audio.c
grep -Fq 'rr_audio_graph_add_node(graph, RR_AUDIO_CHAT_CONTROL_SOURCE, RR_AG_SINK)' rrclient/audio.c
! grep -Fq 'RR_AUDIO_CHAT_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' rrclient/audio.c
! grep -Fq 'rr_audio_graph_add_node(graph, RR_AUDIO_CHAT_TRANSPORT' rrclient/audio.c
grep -Fq 'audio_request_chat_capture_source(graph_snapshot->nodes[selected].id)' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'audio_chat_capture_source_connected(rate);' rrclient/roomvoice.c
grep -Fq 'audio_chat_room_ptt_connected()' rrclient/roomvoice.c
grep -Fq 'g_atomic_int_get(&roomvoice_ptt_requested)' rrclient/roomvoice.c
# Disconnected must be the default on new profiles, never local.src.dsp0.
if grep -Eq 'g_atomic_int_set\(&chat_capture_input, [12]\)' rrclient/audio.c; then
   echo 'FAIL: implicit voice PCM source' >&2; exit 1
fi
echo 'PASS: voice capture requires explicit chat.room AUDIO IN and PTT links'
