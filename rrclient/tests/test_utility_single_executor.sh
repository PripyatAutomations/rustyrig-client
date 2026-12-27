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
# Until utility kinds have real module-backed constructors, the old
# executor must not be silently selected on normal builds.
grep -Fq 'RR_PATCHBAY_ALLOW_LEGACY_UTILITIES' "$src"
grep -Fq 'external module required; saved configuration retained' "$src"
echo 'PASS: one native-rate utility executor with thread-local recursion'
