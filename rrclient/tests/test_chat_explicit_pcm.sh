#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
# Architectural smoke guard, not a substitute for PCM integration tests.
core=rrclient/audio.c
grep -Fq 'RR_AUDIO_CHAT_PCM_SOCKET, RR_SIGNAL_PCM, FALSE' "$core"
grep -Fq 'RR_AUDIO_CHAT_PTT_SOCKET, RR_SIGNAL_BOOL, FALSE' "$core"
grep -Fq 'audio_chat_room_ptt_connected()' rrclient/roomvoice.c
! grep -Fq 'RR_AUDIO_CHAT_PCM_OUTPUT_SOCKET, RR_SIGNAL_PCM, TRUE' "$core"
echo 'PASS: room voice exposes explicit PCM and PTT inputs'
