#!/usr/bin/env bash
# Compile the codec layer independently of the GTK/frontend application.
set -euo pipefail
cd "$(dirname "$0")/../.."
deps=(glib-2.0 flac vorbis vorbisenc vorbisfile ogg)
if ! pkg-config --exists "${deps[@]}"; then
   echo "Missing native codec development dependencies: ${deps[*]}" >&2
   exit 1
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=gnu2x -Wall -Wextra ${RR_WARNING_FLAGS:-} -I. -Iinc \
   $(pkg-config --cflags "${deps[@]}") \
   rrclient/tests/recording_codecs.c rrclient/recordings.codec.c \
   $(pkg-config --libs "${deps[@]}") -lm -o "$tmp/recording-codecs"
"$tmp/recording-codecs" "$tmp"
# Also run the same real encode/decode/seek fixtures against the module ABI,
# not merely its original source object. This protects optional packages
# from exporting an incomplete or ABI-incompatible codec provider.
if [[ -f bin/rrclient-recording-codecs.so ]]; then
   "${CC:-cc}" -std=gnu2x -Wall -Wextra -I. -Iinc \
      $(pkg-config --cflags "${deps[@]}") \
      rrclient/tests/recording_codecs.c \
      -Lbin -Wl,-rpath,"$PWD/bin" -l:rrclient-recording-codecs.so \
      $(pkg-config --libs "${deps[@]}") -lm -o "$tmp/recording-codecs-module"
   "$tmp/recording-codecs-module" "$tmp"
   echo "PASS: loadable recording module exports complete native codec ABI"
fi
