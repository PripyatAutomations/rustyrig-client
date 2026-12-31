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
# Compact chrome has only the overflow button. Rolling up must remain
# accessible there; the legacy header roll button is never packed.
chrome=rrclient/gtk/gtk.floating-panel.c
grep -Fq 'gtk_box_pack_end(GTK_BOX(header), menu_button, FALSE, FALSE, 0);' "$chrome"
grep -Fq 'gtk_widget_set_no_show_all(p->roll, TRUE);' "$chrome"
# Theme changes update panel chrome without per-panel CSS providers.
grep -Fq 'rr-floating-panel-titlebar' "$chrome"
grep -Fq 'background-color:shade(@theme_bg_color,0.94)' "$chrome"
grep -Fq 'g_once_init_enter(&title_css_installed)' "$chrome"
window_chrome=rrclient/gtk/gtk.window.c
grep -Fq 'background-color:@theme_bg_color;' "$window_chrome"
grep -Fq 'color:@theme_fg_color;' "$window_chrome"
grep -Fq 'gtk_button_set_label(GTK_BUTTON(roll_action),' "$chrome"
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
