#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Source-level contract: rrclient must preserve its caller's core-dump policy.
set -eu
cd "$(dirname "$0")/../.."
if grep -Eq 'setrlimit[[:space:]]*\([[:space:]]*RLIMIT_CORE|USE_COREDUMPS_CLIENT' rrclient/main.c; then
    echo 'FAIL: rrclient must not override RLIMIT_CORE at startup' >&2
    exit 1
fi
if grep -Eq '"cat\.pty\.(enable|path)"' rrclient/defconfig.c; then
    echo 'FAIL: obsolete cat.pty settings advertised in default config' >&2
    exit 1
fi
if grep -Eq '^[[:space:]]*cat\.pty\.(enable|path)[[:space:]]*=' config/rrclient.cfg; then
    echo 'FAIL: obsolete cat.pty settings in sample config' >&2
    exit 1
fi
grep -q 'rr_sercom_attach("ttyCAT", "rig.cat"' rrclient/sercom.c
grep -q 'serial:%s.path' rrclient/sercom.c
echo 'PASS: inherited core dump limits and active serial PTY settings'
