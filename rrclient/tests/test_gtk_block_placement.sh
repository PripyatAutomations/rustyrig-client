#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
if [[ ${RR_TEST_XVFB:-} != 1 ]]; then
   exec "$(dirname "$0")/../../tests/with-xvfb.sh" bash "$0" "$@"
fi
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists gtk+-3.0; then
   echo 'SKIP: GTK 3 development headers unavailable'
   exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -I. \
   $(pkg-config --cflags gtk+-3.0) rrclient/tests/gtk_block_placement.c \
   $(pkg-config --libs gtk+-3.0) -lm -o "$work/gtk_block_placement"
"$work/gtk_block_placement"
