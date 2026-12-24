#!/usr/bin/env bash
# Run with the normal RustyRig development headers and native codec dependencies installed.
set -euo pipefail
cd "$(dirname "$0")/../.."
deps=(glib-2.0 flac vorbis vorbisenc vorbisfile ogg)
if ! pkg-config --exists "${deps[@]}"; then
   echo "Missing native recording test dependencies: ${deps[*]}" >&2
   exit 1
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Link only recording functions; the playback and library waveform decoder
# workers are not used here. The fixture supplies a no-op text event emitter.
"${CC:-cc}" -std=gnu2x -Wall -Wextra -ffunction-sections -fdata-sections ${RR_WARNING_FLAGS:-} -I. -Iinc ${CPPFLAGS:-} \
   $(pkg-config --cflags "${deps[@]}") \
   rrclient/tests/recording_channels.c rrclient/recordings.c rrclient/recordings.codec.c \
   $(pkg-config --libs "${deps[@]}") -Wl,--gc-sections -lm -o "$tmp/recording-channels"
HOME="$tmp" "$tmp/recording-channels"
