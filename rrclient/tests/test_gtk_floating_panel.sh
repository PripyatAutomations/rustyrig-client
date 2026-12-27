#!/usr/bin/env bash
if [[ ${RR_TEST_XVFB:-} != 1 ]]; then
   exec "$(dirname "$0")/../../tests/with-xvfb.sh" bash "$0" "$@"
fi
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists gtk+-3.0 || ! command -v xvfb-run >/dev/null; then
   echo 'SKIP: GTK floating panels require GTK3 and Xvfb'; exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -DUSE_GTK=1 -Wno-deprecated-declarations -I. -Iinc -Ibuild/${PROFILE:-radio} -ffunction-sections -fdata-sections \
   $(pkg-config --cflags gtk+-3.0) rrclient/tests/gtk_floating_panel.c rrclient/tests/gtk_panel_state_stubs.c rrclient/gtk/gtk.scale-container.c \
   -Wl,--gc-sections $(pkg-config --libs gtk+-3.0) -lm -lrustyaxe -o "$work/floating-panel"
# Guard the compact titlebar layout: the Close X must be right of the
# overflow menu, have the same close callback, and be shielded from drag.
chrome=rrclient/gtk/gtk.floating-panel.c
grep -Fq 'p->close_button = rr_icon_button("close");' "$chrome"
grep -Fq 'g_signal_connect(p->close_button, "clicked", G_CALLBACK(panel_close), p);' "$chrome"
grep -Fq 'gtk_box_pack_end(GTK_BOX(header), p->close_button, FALSE, FALSE, 0);' "$chrome"
grep -Fq 'GtkWidget *controls[] = {p->roll, p->menu_button, p->close_button};' "$chrome"
G_DEBUG=fatal-warnings xvfb-run -a "$work/floating-panel"
