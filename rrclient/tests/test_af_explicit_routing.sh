#!/bin/sh
# AF Waterfall is a graph sink. The first viewer must not inherit an
# invisible microphone feed; PCM is delivered only by its saved AUDIO IN edge.
set -eu
cd "$(dirname "$0")/../.."
file=rrclient/audio.blocks.c
# No implicit or default source assignment in the AF viewer creation branch.
if sed -n '/if (r->action == '\''A'\'')/,/} else if (!u->info.active/p' "$file" |
    grep -Eq 'g_strlcpy\(u->info.source_a, "local.src.dsp0"'; then
    echo 'FAIL: AF viewer auto-attaches microphone' >&2
    exit 1
fi
grep -Fq 'u->info.kind != RR_UTILITY_AF_VIEW ||' "$file"
grep -Fq 'strcmp(u->info.source_a, source)' "$file"
grep -Fq 'rr_af_spectrum_push_rate(id, pcm, frames, format->sample_rate_hz, format->channels)' "$file"
# The graph AF request must not silently use the audible legacy feed.
grep -Fq 'A graph-owned AF window is an actual sink, not a fallback' rrclient/audio.c
echo 'PASS: AF viewer requires an explicit persisted AUDIO IN connection'
