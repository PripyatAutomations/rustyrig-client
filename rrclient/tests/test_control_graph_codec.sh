#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
bin="$(mktemp)"
trap 'rm -f "$bin"' EXIT HUP INT TERM
${CC:-cc} -std=gnu2x -Wall -Wextra ${RR_WARNING_FLAGS:-} -I. -Iinc \
  $(pkg-config --cflags librustyrig) \
  rrclient/tests/control_graph_codec.c \
  $(pkg-config --libs librustyrig) $(pkg-config --cflags --libs librustyscript) -o "$bin"
"$bin"
