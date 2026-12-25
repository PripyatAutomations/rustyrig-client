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
echo 'PASS: Beep Buster bypass and thread-local graph recursion guards'
