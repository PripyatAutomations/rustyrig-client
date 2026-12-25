#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
# Private calls consume graph PCM, never a direct microphone callback.
core=rrclient/audio.c
grep -Fq 'RR_AUDIO_MIC_CALL_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'rrclient_private_call_capture(pcm, frames * sizeof(int16_t))' "$core"
grep -Fq 'void rrclient_private_call_capture(const void *pcm, size_t length)' rrclient/dcc.c
! grep -Fq 'rrclient_dcc_capture(' "$core"
! grep -Fq 'RR_AUDIO_MIC_CALL_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' "$core"
echo 'PASS: private call transport uses explicit PCM input'
