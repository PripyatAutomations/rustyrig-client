/* SPDX-License-Identifier: GPL-2.0-only
 * Local and Remote graph editors use one toolbar layout. Each caller owns
 * its widgets and callback bindings; only Remote supplies an edit lock.
 * Keep this the sole ordering/placement implementation. */
#ifndef RRCLIENT_GTK_GRAPH_TOOLBAR_SHARED_H
#define RRCLIENT_GTK_GRAPH_TOOLBAR_SHARED_H

#include <gtk/gtk.h>
#include <librustyui/gtk.patchbay.history.h>
#include <librustyui/gtk.patchbay.page.h>
#include "gtk.mdi-dialog.h"

static gint rr_gtk_graph_shared_dialog_runner(GtkDialog *dialog,
                                               GtkWidget *owner,
                                               gpointer unused) {
   (void)unused;
   return rr_gtk_mdi_dialog_run(dialog, owner);
}

typedef struct {
   GtkWidget *files, *splices, *auto_layout, *settings;
   GtkWidget *apply, *lock; /* NULL for the permanent Local editor. */
   GtkWidget *history, *add, *find, *refresh;
   GtkWidget *view, *pages, *page_menu;
   GCallback undo_clicked, redo_clicked;
   gpointer history_data;
} rr_gtk_graph_toolbar_items_t;

/* This also creates per-editor Undo/Redo controls in their canonical
 * position. No widget is ever reused or reparented between graph tabs. */
static inline rrui_gtk_patch_history_controls_t rr_gtk_graph_toolbar_compose(
   GtkWidget *toolbar, const rr_gtk_graph_toolbar_items_t *items) {
   /* Shared page/trunk property panels are constructed in librustyui;
    * route them to whichever Local/Remote editor is currently active. */
   rrui_gtk_patch_dialog_runner_set(rr_gtk_graph_shared_dialog_runner, NULL);
   GtkFlowBox *flow=GTK_FLOW_BOX(toolbar);
   GtkWidget *before[]={items->files,items->splices,items->auto_layout,
                        items->settings};
   for(guint i=0;i<G_N_ELEMENTS(before);i++)
      if(before[i]) gtk_flow_box_insert(flow,before[i],-1);

   rrui_gtk_patch_history_controls_t history=rrui_gtk_patch_history_controls(
      flow,items->undo_clicked,items->redo_clicked,items->history_data);

   /* Keep Apply immediately left of the Remote lock, at the right end.
    * Local leaves both optional slots empty. */
   GtkWidget *after[]={items->history,items->add,items->find,items->refresh,
                       items->view,items->pages,items->page_menu,
                       items->apply,items->lock};
   for(guint i=0;i<G_N_ELEMENTS(after);i++)
      if(after[i]) gtk_flow_box_insert(flow,after[i],-1);
   /* GtkFlowBox wraps when narrow, but its allocated row width must not
    * turn small actions into full-width buttons. The child wrapper needs
    * START alignment too: setting it on the contained button alone does
    * not constrain a stretched flow-box cell. */
   GList *children = gtk_container_get_children(GTK_CONTAINER(flow));
   for (GList *it = children; it; it = it->next) {
      GtkWidget *child = GTK_WIDGET(it->data);
      gtk_widget_set_hexpand(child, FALSE);
      gtk_widget_set_halign(child, GTK_ALIGN_START);
      if (GTK_IS_BIN(child)) {
         GtkWidget *content = gtk_bin_get_child(GTK_BIN(child));
         if (content) {
            gtk_widget_set_hexpand(content, FALSE);
            gtk_widget_set_halign(content, GTK_ALIGN_START);
         }
      }
   }
   g_list_free(children);
   return history;
}
#endif
