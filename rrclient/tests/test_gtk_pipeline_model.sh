#!/usr/bin/env bash
# Regression coverage for the graph metadata contract used by the GTK editor.
set -euo pipefail
cd "$(dirname "$0")/../.."
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

: "${CC:=cc}"
if ! pkg-config --exists librustyaxe; then
   echo "ERROR: librustyaxe development files are required for GTK pipeline JSON tests" >&2
   exit 1
fi
"$CC" -std=gnu23 -Wall -Wextra \
   $(pkg-config --cflags librustyaxe) rrclient/tests/gtk_pipeline_json.c \
   $(pkg-config --libs librustyaxe) -o "$work/pipeline-json"
"$work/pipeline-json"

# The graph inspector is a real child process; the test must never load
# libgstreamer itself.
pkg-config --exists librustyrig || {
   echo "ERROR: librustyrig development files required for pipeline inspection" >&2
   exit 1
}
"$CC" -std=gnu23 -Wall -Wextra \
   $(pkg-config --cflags librustyrig librustyaxe glib-2.0) \
   rrclient/tests/gtk_pipeline_model.c \
   $(pkg-config --libs librustyrig librustyaxe glib-2.0) -o "$work/pipeline-model"
"$work/pipeline-model"
