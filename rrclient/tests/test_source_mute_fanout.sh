#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
# Shared source mute gates must remain before graph dispatch.
grep -Fq 'audio_source_graph_muted(route->identity)' rrclient/audio.c
grep -Fq 'if (audio_source_graph_muted(id)) return true;' rrclient/audio.c
grep -Fq 'audio_source_graph_muted(source)' rrclient/audio.blocks.c
grep -Fq 'g_hash_table_contains(audio_graph_muted_sources, source)' rrclient/audio.c
echo 'PASS: source mute is checked before PCM graph delivery'
