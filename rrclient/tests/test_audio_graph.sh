#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
${CC:-cc} ${CFLAGS:-} -std=gnu2x -Wall -Wextra -Werror -I. -Iinc \
   $(pkg-config --cflags librustyrig) \
   rrclient/tests/audio_graph.c \
   $(pkg-config --libs librustyrig) ${LDFLAGS:-} -o "$work/audio-graph"
"$work/audio-graph"
