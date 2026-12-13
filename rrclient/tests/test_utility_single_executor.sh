#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Prevent reintroduction of a parallel 16 kHz utility DSP dispatcher.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/audio.blocks.c
if grep -q 'util_feed_legacy' "$src"; then
    echo "FAIL: legacy utility PCM bypass remains" >&2
    exit 1
fi
grep -Fq 'unsigned rr_audio_utility_feed_format_collect(' "$src"
grep -Fq 'const bool needs_src = u->info.rate_hz != format->sample_rate_hz;' "$src"
grep -Fq 'if (primary) util_process(u, id, processed + begin, part);' "$src"
grep -Fq 'rr_audio_graph_rate_transition_convert(' "$src"
grep -Fq 'recursion_depth++' "$src"
grep -Fq 'recursion_depth--' "$src"
echo "PASS: one utility PCM path for 16k and native rates"
