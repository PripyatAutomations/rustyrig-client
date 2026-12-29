#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=$(mktemp)
trap 'rm -f "$out"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -I"$repo_dir/inc" \
  "$repo_dir/rrclient/map.providers.c" "$repo_dir/rrclient/tests/map_providers.c" -o "$out"
"$out"
