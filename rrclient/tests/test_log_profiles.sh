#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/../.."
python3 rrclient/tests/logger_normal_profile.py
if ! pkg-config --exists librustyaxe glib-2.0; then
   echo 'SKIP: logger API test requires librustyaxe and GLib SDKs'
   exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu2x -Wall -Wextra -Werror -Iinc \
   $(pkg-config --cflags librustyaxe glib-2.0) rrclient/tests/log_profiles.c \
   $(pkg-config --libs librustyaxe glib-2.0) -o "$work/log_profiles"
"$work/log_profiles"
