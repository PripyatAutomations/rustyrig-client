#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror rrclient/tests/waterfall_geometry.c -o "$tmp"
"$tmp"
