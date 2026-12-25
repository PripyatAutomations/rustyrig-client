#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# Only graph-bound AF Waterfall sink blocks may push FFT input.
if grep -Eq 'rr_af_spectrum_push[[:space:]]*\(' rrclient/audio.c; then
    echo "FAIL: implicit legacy AF spectrum tap in PCM producer" >&2
    exit 1
fi
grep -Fq 'rr_af_spectrum_push_rate(id, pcm, frames, rate, 1)' rrclient/audio.blocks.c
grep -Fq 'rr_af_spectrum_push_rate(id, mono, n, rate, 1)' rrclient/audio.blocks.c
grep -Fq 'strcmp(u->info.source_a, source)' rrclient/audio.blocks.c
grep -Fq 'rr_gtk_spectrum_bind_af_input(p->view, block)' rrclient/gtk/gtk.chat.c
echo 'PASS: AF Waterfalls are graph-owned PCM sinks without legacy FFT taps'
