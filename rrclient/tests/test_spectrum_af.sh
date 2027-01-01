#!/usr/bin/env bash
# Standalone AF receiver FFT and independent-lane presentation regression.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
${CC:-cc} ${CPPFLAGS:-} ${CFLAGS:-} -std=gnu11 -Iinc \
    $(pkg-config --cflags glib-2.0 gthread-2.0) \
    rrclient/tests/spectrum_af.c rrclient/spectrum.af.c \
    $(pkg-config --libs glib-2.0 gthread-2.0) -lm ${LDFLAGS:-} -o "$work/spectrum-af"
"$work/spectrum-af"
