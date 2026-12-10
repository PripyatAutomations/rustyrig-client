#!/usr/bin/env bash
if [[ ${RR_TEST_XVFB:-} != 1 ]]; then
   exec "$(dirname "$0")/../../tests/with-xvfb.sh" bash "$0" "$@"
fi
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists gtk+-3.0; then echo 'SKIP: GTK files requires GTK3'; exit 0; fi
server_root=${RRPK_SERVER_SOURCE:-"$PWD/../rustyrig-rrserver"}
test -f "$server_root/rrserver/files.c" || { echo "Missing server source: $server_root" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu11 -I. -Iinc -I"$server_root" -I"$server_root/inc" -Ibuild/${PROFILE:-radio} $(pkg-config --cflags gtk+-3.0) \
   rrclient/tests/gtk_files.c rrclient/files.c "$server_root/rrserver/files.c" \
   -L. -Wl,-rpath,"$PWD" -lrrprotocol -lrustyaxe -lrustyrig $(pkg-config --libs gtk+-3.0) -o "$work/files"
"$work/files"
