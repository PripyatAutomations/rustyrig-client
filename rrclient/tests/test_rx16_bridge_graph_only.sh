#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
grep -Fq '#define RX16_HQ_EDGE_KEY "audio.graph.rx16.resample.connected"' "$core"
grep -Fq 'g_atomic_int_get(&rx16_hq_edge_connected) && hq_engine' "$core"
grep -Fq 'rr_audio_engine_route(hq_engine, HQ_BUS_LEGACY_ID, bridge_connected' "$core"
grep -Fq 'rr_audio_engine_reset_stream(hq_engine, HQ_BUS_LEGACY_ID)' "$core"
grep -Fq 'audio_set_rx_stream_route(const char *id, char output)' "$core"
grep -Fq 'if (g_atomic_int_get(&rx16_hq_edge_connected)) {' "$core"
! grep -Fq 'if (hq_engine && frames) {' "$core"
echo 'PASS: RX16->HQ bridge is controlled by its published graph edge'
