#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
if [[ ${RR_TEST_XVFB:-} != 1 ]]; then
   exec "$(dirname "$0")/../../tests/with-xvfb.sh" bash "$0" "$@"
fi
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu2x -ffunction-sections -fdata-sections -I. -Iinc \
   $(pkg-config --cflags gtk+-3.0 librustyaxe) \
   rrclient/tests/decoder_tab_menu.c rrclient/gtk/gtk.modem-terminal.c \
   -Wl,--gc-sections $(pkg-config --libs gtk+-3.0 librustyaxe) \
   -o "$work/decoder-tab-menu"
"$work/decoder-tab-menu"
