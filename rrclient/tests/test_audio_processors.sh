#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -Iinc \
   rrclient/tests/audio_processors.c \
   $(pkg-config --cflags --libs librustyrig) -lm -o "$tmp/audio_processors"
"$tmp/audio_processors"
