#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
core=rrclient/audio.c
grep -Fq '#define RX16_HQ_EDGE_KEY "audio.graph.local.resample.rx.hq.connected"' "$core"
grep -Fq 'g_atomic_int_get(&rx16_hq_edge_connected) && hq_engine' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, "local.mix.rx.lq", "local.resample.rx.hq", RR_AG_NORMAL)' "$core"
grep -Fq 'rr_audio_graph_add_link(graph, "local.resample.rx.hq", "local.mix.rx.hq", RR_AG_NORMAL)' "$core"
! grep -Fq 'if (hq_engine && frames) {' "$core"
echo 'PASS: RX16->HQ bridge uses explicit graph connection'
