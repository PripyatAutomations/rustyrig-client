/* SPDX-License-Identifier: GPL-2.0-only
 * Local and Remote graph editors use one toolbar layout. Each caller owns
 * its widgets and callback bindings; only Remote supplies an edit lock.
 * Keep this the sole ordering/placement implementation. */
#ifndef RRCLIENT_GTK_GRAPH_TOOLBAR_SHARED_H
#define RRCLIENT_GTK_GRAPH_TOOLBAR_SHARED_H

#include <gtk/gtk.h>
#include <librustyui/gtk.patchbay.history.h>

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
   return history;
}
#endif
