#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# A SOURCE MUTE gate belongs ahead of every consumer, not solely the RX mixer.
grep -Fq 'if (audio_source_graph_muted("local.src.dsp0")) return;' rrclient/audio.c
grep -Fq 'if (audio_source_graph_muted("local.src.dsp0.hq")) return;' rrclient/audio.c
grep -Fq 'if (route && audio_source_graph_muted(route->identity)) return;' rrclient/audio.c
grep -Fq 'if (audio_source_graph_muted(id)) return true;' rrclient/audio.c
grep -Fq 'audio_source_graph_muted(source)' rrclient/audio.blocks.c
grep -Fq 'audio_source_graph_muted(source)' rrclient/local.modem.c
grep -Fq 'g_hash_table_contains(audio_graph_muted_sources, source)' rrclient/audio.c
echo 'PASS: muted SOURCE PCM is blocked before decoder/utility/stream fanout'
