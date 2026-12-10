#!/usr/bin/env bash
# Hamlib is a server-only package after the split. Verify the client neither
# checks the Hamlib SDK nor stages any server backend.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
real_pkg_config=$(command -v pkg-config)
cat > "$work/pkg-config" <<EOF_PROXY
#!/bin/sh
case "\$*" in *hamlib*) exit 1;; esac
exec '$real_pkg_config' "\$@"
EOF_PROXY
chmod +x "$work/pkg-config"
plan=$(make --no-print-directory -sf debian/rules -n override_dh_auto_install PKG_CONFIG="$work/pkg-config")
[[ $plan != *rrserver-hamlib.so* && $plan != *'/rrhamlib'* ]]
! grep -Eq '^Package: rustyrig-server' debian/control
echo 'PASS: native client packaging is independent of server Hamlib SDK and artifacts'
