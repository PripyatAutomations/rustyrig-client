#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/audio.blocks.c
! grep -q 'util_feed_legacy' "$src"
grep -Fq 'unsigned rr_audio_utility_feed_format_collect(' "$src"
grep -Fq 'rr_audio_graph_rate_transition_convert(' "$src"
grep -Fq 'g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth + 1))' "$src"
grep -Fq 'g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth))' "$src"
# Generator rate replacement must use the same TX/PCM barrier as DSP
# hot-reload, and must not recreate the utility or its authored wires.
grep -Fq 'static bool util_generator_rate_set(' "$src"
grep -Fq 'util_generator_rate_set(slot,r->value)' "$src"
grep -Fq 'rrpb_lease *old_lease=pb_gen_lease[slot-1]' "$src"
grep -Fq 'pb_gen_instance[slot-1]=new_instance' "$src"
grep -Fq 'audio_pcm_source_epoch_begin();' "$src"
grep -Fq 'if (!pb_suspend(NULL))' "$src"
echo 'PASS: one native-rate utility executor with thread-local recursion'
