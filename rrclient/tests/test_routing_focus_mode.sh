#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
window=rrclient/gtk/gtk.window.c
client=rrclient/gtk/gtk.audio-routing.c
server=rrclient/gtk/gtk.server-routing.c
grep -Fq 'void rr_gtk_routing_focus_attach(' "$window"
grep -Fq 'void rr_gtk_routing_focus_append_menu(' "$window"
grep -Fq 'GtkWidget *rr_gtk_routing_focus_zoom_button(' "$window"
grep -Fq 'rr_gtk_routing_focus_zoom_button(routing_page)' "$client"
grep -Fq 'rr_gtk_routing_focus_zoom_button(page)' "$server"
grep -Fq 'gtk_notebook_set_show_tabs(GTK_NOTEBOOK(owner),FALSE)' "$window"
grep -Fq 'gtk_notebook_set_show_tabs(GTK_NOTEBOOK(old.subtabs),old.tabs_visible)' "$window"
grep -Fq 'if (event->y<=24.) gtk_widget_show(rr_focus.toolbar)' "$window"
grep -Fq 'else if (event->y>=72.) gtk_widget_hide(rr_focus.toolbar)' "$window"
grep -Fq 'event->keyval==GDK_KEY_Escape' "$window"
grep -Fq 'rr_gtk_routing_focus_append_menu(menu,routing_focus_page)' "$client"
grep -Fq 'rr_gtk_routing_focus_append_menu(menu,routing_page_widget)' "$server"
grep -Fq 'rr_gtk_routing_focus_attach(server_focus_page,server_toolbar,server_canvas)' "$client"
grep -Fq 'gtk_gesture_long_press_new(audio_canvas)' "$server"
echo 'PASS: Routing/SrvRouting fullscreen focus chrome and edge reveal'
