#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
out="$(mktemp)"
trap 'rm -f "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Iinc \
    rrclient/tests/resource_meter_layout.c -o "$out"
"$out"
