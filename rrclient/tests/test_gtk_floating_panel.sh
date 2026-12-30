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
# Visibility is a persistent popover instead of GtkMenuShell activation.
# The active-tab hide is applied only when its edit session closes.
grep -Fq 'gtk_menu_button_set_popover(GTK_MENU_BUTTON(visibility),visibility_popover);' "$chrome"
grep -Fq 'G_CALLBACK(panel_visibility_popover_closed),p);' "$chrome"
grep -Fq 'gtk_check_button_new_with_label(' "$chrome"
grep -Fq 'panel_visibility_sync(gtk_widget_get_ancestor(GTK_WIDGET(item),GTK_TYPE_POPOVER),p);' "$chrome"
# The main Panels -> panel -> Visible in this view checkbox also
# bypasses GtkMenuShell's default automatic dismissal.
window_chrome=rrclient/gtk/gtk.window.c
grep -Fq 'G_CALLBACK(main_panel_keep_visibility_release),NULL);' "$window_chrome"
grep -Fq 'G_CALLBACK(main_panel_keep_visibility_keyboard),NULL);' "$window_chrome"
G_DEBUG=fatal-warnings xvfb-run -a "$work/floating-panel"
