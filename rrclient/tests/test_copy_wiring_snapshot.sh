#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copy Wiring must use current graph snapshot, not reconstruct guessed routes.
set -eu
cd "$(dirname "$0")/../.."
ui=rrclient/gtk/gtk.audio-routing.c
grep -Fq 'routing_copy_wiring_clicked(GtkButton *button, gpointer unused)' "$ui"
grep -Fq 'graph_snapshot->links[i]' "$ui"
grep -Fq 'graph_snapshot->typed_wires[i]' "$ui"
grep -Fq 'if (node->resampling)' "$ui"
grep -Fq '# SRC %s: %u -> %u Hz' "$ui"
grep -Fq 'wire->source_socket' "$ui"
grep -Fq 'wire->destination_socket' "$ui"
grep -Fq 'gtk_clipboard_set_text(clipboard, wires->str, -1);' "$ui"
grep -Fq 'gtk_button_new_with_label("Copy Wiring")' "$ui"
grep -Fq 'not a live executor verification' "$ui"
echo 'PASS: Copy Wiring exports graph snapshot and opaque typed socket IDs'
