#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -I. -Iinc -Ibuild/${PROFILE:-radio} -ffunction-sections -fdata-sections \
   rrclient/tests/status_line.c rrclient/tests/headless_renderer.c rrclient/rooms.c rrclient/tests/client_stubs.c -Wl,--export-dynamic -Wl,--gc-sections -L. -Wl,-rpath,"$PWD" \
   -lrustyaxe $(pkg-config --cflags --libs glib-2.0) -lrrprotocol -lrustyui-curses -o "$work/status_line"
"$work/status_line"
