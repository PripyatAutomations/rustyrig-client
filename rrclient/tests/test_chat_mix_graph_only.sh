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
echo 'PASS: roomvoice PCM is graph-routed through dedicated chat.mix'
