#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
# Dry bypass uses the shared DSP executor.
grep -Fq 'util_notch_bypass_pcm(u);' rrclient/audio.blocks.c
grep -Fq 'GPrivate utility_recursion_depth = G_PRIVATE_INIT(NULL)' rrclient/audio.blocks.c
grep -Fq 'input PCM stalled source=%s' rrclient/audio.blocks.c
grep -Fq 'input PCM resumed from %s' rrclient/audio.blocks.c
! grep -Fq 'static unsigned recursion_depth;' rrclient/audio.blocks.c
# The direct pass-through must work at the negotiated native clock,
# including both HQ rates; never run a 48k or 44.1k bypass through 16k.
grep -Fq 'format->sample_rate_hz == u->info.rate_hz &&' rrclient/audio.blocks.c
grep -Fq 'format->channels == 1 &&' rrclient/audio.blocks.c
grep -Fq '!audio_local_rx_push_pcm(id, samples, frames)' rrclient/audio.blocks.c
grep -Fq 'pb_utility_module(u->info.kind) && needs_src' rrclient/audio.blocks.c
grep -Fq 'if (primary && u->info.kind == '\''F'\'' &&' rrclient/audio.blocks.c
# AUTO must remain rate-aware rather than silently assuming an HQ clock.
grep -Fq 'format->sample_rate_hz==44100' rrclient/audio.blocks.c
grep -Fq 'format->sample_rate_hz==48000' rrclient/audio.blocks.c
echo 'PASS: Beep Buster bypass and thread-local graph recursion guards'
