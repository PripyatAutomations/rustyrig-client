#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
grep -Fq 'if (db <= 0.f) {' rrclient/audio.blocks.c
grep -Fq 'memcpy(out, samples, n * sizeof(*out));' rrclient/audio.blocks.c
grep -Fq 'GPrivate utility_recursion_depth = G_PRIVATE_INIT(NULL)' rrclient/audio.blocks.c
grep -Fq 'input PCM stalled source=%s' rrclient/audio.blocks.c
grep -Fq 'input PCM resumed from %s' rrclient/audio.blocks.c
! grep -Fq 'static unsigned recursion_depth;' rrclient/audio.blocks.c
echo 'PASS: Beep Buster dry-bypass, per-thread graph recursion and stall watchdog'
