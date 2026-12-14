#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
grep -Fq 'rx_mix_route=%c' rrclient/local.bridge.c
! grep -Fq 'primary_speaker=%s' rrclient/local.bridge.c
grep -Fq 'input_rms=%.0f output_rms=%.0f rx_mix_route=%c' rrclient/audio.blocks.c
grep -Fq 'if (!audio_local_rx_push_pcm(id, pcm, n)' rrclient/audio.blocks.c
echo 'PASS: source ingress and auto-notch output are separately observable'
