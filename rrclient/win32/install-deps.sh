#!/usr/bin/env bash
# Run from MSYS2 UCRT64; do not launch pacman from PowerShell.
set -euo pipefail
[[ "${MSYSTEM:-}" == UCRT64 ]] || {
  echo "Open the MSYS2 UCRT64 shell first." >&2
  exit 1
}
prefix=mingw-w64-ucrt-x86_64
pacman_flags=(--needed)
if [[ ${CI:-} == true ]]; then pacman_flags+=(--noconfirm); fi
pacman -S "${pacman_flags[@]}" -- \
  base-devel git make jq python pkgconf \
  "${prefix}-toolchain" "${prefix}-pkgconf" \
  "${prefix}-gtk3" "${prefix}-gstreamer" \
  "${prefix}-gst-plugins-base" "${prefix}-gst-plugins-good" \
  "${prefix}-gst-plugins-bad" "${prefix}-gst-libav" \
  "${prefix}-sqlite3" "${prefix}-curl" "${prefix}-ca-certificates" "${prefix}-libarchive" \
  "${prefix}-openssl" "${prefix}-mbedtls" "${prefix}-libmd" "${prefix}-wslay" "${prefix}-argon2" \
  "${prefix}-libogg" "${prefix}-libvorbis" \
  "${prefix}-opus" "${prefix}-flac" \
  "${prefix}-libsndfile" "${prefix}-libsamplerate"
echo "UCRT64 build dependencies installed. This does not mean RustyRig builds on Windows yet."
