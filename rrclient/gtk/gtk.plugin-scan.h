// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_PLUGIN_SCAN_H
#define RRCLIENT_GTK_PLUGIN_SCAN_H
/* Shared graph settings control. A scan updates only the discovered
 * native module inventory; it never loads, unloads or restarts DSP. */
#include <gtk/gtk.h>
#include <librustyrig/block.plugin.discovery.h>
#include <rrclient/audio.blocks.h>
static void rr_gtk_plugin_scan_label(GtkWidget *label) {
   if(!GTK_IS_LABEL(label))return;
   guint count=rr_block_plugin_catalog_count();
   char *summary=g_strdup_printf("%u native module version%s found",
                                 count,count==1?"":"s");
   gtk_label_set_text(GTK_LABEL(label),summary);
   g_free(summary);
}
static void rr_gtk_plugin_scan_clicked(GtkButton *button,gpointer user) {
   (void)button;
   rr_block_plugin_catalog_rescan();
   rr_gtk_plugin_scan_label(GTK_WIDGET(user));
}
static void rr_gtk_plugin_reload_clicked(GtkButton *button, gpointer user) {
   (void)button;
   bool queued=rr_audio_utility_plugins_reload();
   GtkWidget *label=GTK_WIDGET(user);
   if(GTK_IS_LABEL(label))
      gtk_label_set_text(GTK_LABEL(label),
         queued ? "Native module reload requested; compatible blocks swap "
                  "after a safe callback drain."
                : "Native patchbay reload unavailable on this client build.");
}
static GtkWidget *rr_gtk_plugin_scan_controls(gboolean remote_graph) {
   GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   GtkWidget *button=gtk_button_new_with_label(
      remote_graph?"Rescan Plugins (This Client)":"Rescan Plugins");
   gtk_widget_set_tooltip_text(button,
      "Discover installed versioned native routing modules again. "
      "Updates the catalog only; running blocks are not reloaded.");
   GtkWidget *status=gtk_label_new(NULL);
   gtk_label_set_xalign(GTK_LABEL(status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(status),TRUE);
   char *directory=rr_block_plugin_default_directory();
   gtk_widget_set_tooltip_text(status,directory);
   g_free(directory);
   rr_gtk_plugin_scan_label(status);
   g_signal_connect(button,"clicked",G_CALLBACK(rr_gtk_plugin_scan_clicked),status);
   gtk_box_pack_start(GTK_BOX(box),button,FALSE,FALSE,0);
   GtkWidget *reload=gtk_button_new_with_label("Reload Native Modules (This Client)");
   gtk_widget_set_tooltip_text(reload,
      "Reload compatible patchbay processors without restarting the client. "
      "The core suspends affected module callbacks and preserves graph wiring. "
      "Remote servers must reload their own modules.");
   g_signal_connect(reload,"clicked",G_CALLBACK(rr_gtk_plugin_reload_clicked),status);
   gtk_box_pack_start(GTK_BOX(box),reload,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(box),status,FALSE,FALSE,0);
   return box;
}
#endif
