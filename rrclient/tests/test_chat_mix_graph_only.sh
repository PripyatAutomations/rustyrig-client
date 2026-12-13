#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
routing=rrclient/gtk/gtk.audio-routing.c
# A room speaker may only enter the dedicated chat mixer. The mixer output
# must default disconnected and be independently patchable to HQ.
grep -Fq 'g_str_has_prefix(id, "roomvoice.") ? chat_engine :' "$core"
grep -Fq 'chat_engine = rr_audio_engine_new_rate(48000, audio_chat_mix_output, NULL)' "$core"
grep -Fq 'chat_mix_route = saved_chat_route &&' "$core"
grep -Fq 'saved_chat_route[0] : '\''M'\''' "$core"
grep -Fq 'rr_audio_engine_push_pcm(hq_engine, "chat.mix", pcm, frames)' "$core"
grep -Fq 'rr_audio_graph_add_channel_link(graph, speaker_id,' "$core"
grep -Fq 'rr_audio_graph_add_channel_link(graph, "chat.mix", "hq.mix",' "$core"
grep -Fq 'if (g_str_has_prefix(source->id, "roomvoice."))' "$routing"
grep -Fq 'if (!strcmp(source->id, "chat.mix"))' "$routing"
grep -Fq 'graph_set_channel(link->src, channel, FALSE)' "$routing"
# Chat is a native mixer, not a bespoke PCM mixing algorithm or implicit
# RX injection. Voice PTT is a real typed control input, separately from
# server-authorized TALKING; old mute connections remain readable.
grep -Fq 'rr_audio_graph_add_node(graph, "chat.mix", RR_AG_MIXER)' "$core"
grep -Fq 'rr_audio_graph_add_node(graph, RR_AUDIO_CHAT_CONTROL_SOURCE, RR_AG_PROCESSOR)' "$core"
grep -Fq 'RR_AUDIO_CHAT_PTT_SOCKET, RR_SIGNAL_BOOL, FALSE' "$core"
grep -Fq 'RR_AUDIO_CHAT_TALKING_SOCKET, RR_SIGNAL_BOOL, TRUE' "$core"
grep -Fq 'rr_audio_graph_port_connect(graph, RR_AUDIO_CHAT_PTT_SOURCE,' "$core"
grep -Fq 'audio_chat_controller_matches(controller)' "$core"
grep -Fq 'if (id && g_str_has_prefix(id, "roomvoice.")) {' "$core"
grep -Fq 'if (g_atomic_int_get(&chat_mix_output_connected) && hq_engine)' "$core"
grep -Fq 'audio_chat_room_ptt_connected()' rrclient/cmd.chat.c
grep -Fq 'capturing = capturing && g_atomic_int_get(&roomvoice_ptt_requested)' rrclient/roomvoice.c
grep -Fq 'if (!rrclient_roomvoice_talking() || g_atomic_int_get(&roomvoice_local_muted)) return;' rrclient/roomvoice.c
grep -Fq 'routing_chat_ptt_target' "$routing"

echo 'PASS: roomvoice PCM is graph-routed through dedicated chat.mix'
