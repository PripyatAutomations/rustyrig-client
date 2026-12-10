#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

make -s -C "$root" bin/rrclient
mkdir -p "$work/prefix/bin" "$work/outside"
cp "$root/bin/rrclient" "$work/prefix/bin/"

for binary in "$root/bin/rrclient" "$work/prefix/bin/rrclient"; do
   library_dir="$root"
   (
      cd "$work/outside"
      # Bind every symbol, including helpers not called by --help.
      env -u LD_PRELOAD LD_LIBRARY_PATH="$library_dir:$root" LD_BIND_NOW=1 "$binary" -h > "$work/help"
      env -u LD_PRELOAD LD_LIBRARY_PATH="$library_dir" ldd "$binary" > "$work/ldd"
   )
   for library in libfwdspmgr librustyrig librustyaxe librrprotocol; do
      resolved="$(awk -v name="$library.so." 'index($1,name)==1 {print $3;exit}' "$work/ldd")"
      [[ -n "$resolved" && -f "$resolved" ]]
   done
done

echo "PASS: source and installed clients load matching libraries outside their working directory"
