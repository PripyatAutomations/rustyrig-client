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

/* Snapshot the currently visible graph canvas, not the GTK toolbars or
 * surrounding window chrome. This is deliberately read-only. */
static void rr_gtk_graph_photo_clicked(GtkButton *button, gpointer unused) {
   (void)unused;
   GtkWidget *canvas=g_object_get_data(G_OBJECT(button),"rr-graph-photo-canvas");
   if (!canvas || !gtk_widget_get_mapped(canvas)) return;
   GdkWindow *window=gtk_widget_get_window(canvas);
   if (!window) return;
   int w=gtk_widget_get_allocated_width(canvas);
   int h=gtk_widget_get_allocated_height(canvas);
   if (w<=0 || h<=0) return;
   /* Drawing areas normally own their GdkWindow; if they do not, translate
    * to the parent window's coordinates rather than capturing the toolbar. */
   int x=0,y=0;
   if (!gtk_widget_get_has_window(canvas)) {
      GtkAllocation alloc;
      gtk_widget_get_allocation(canvas,&alloc);
      x=alloc.x; y=alloc.y;
   }
   /* A graph's allocation can be much bigger than its scrolled viewport.
    * Intersect with the GDK window's actually visible region so the camera
    * never requests invisible pixels or produces a black/empty capture. */
   cairo_region_t *visible=gdk_window_get_visible_region(window);
   cairo_rectangle_int_t bounds={x,y,w,h};
   cairo_region_intersect_rectangle(visible,&bounds);
   cairo_region_get_extents(visible,&bounds);
   cairo_region_destroy(visible);
   if (bounds.width<=0 || bounds.height<=0) return;
   GdkPixbuf *pixbuf=gdk_pixbuf_get_from_window(window,bounds.x,bounds.y,
                                                bounds.width,bounds.height);
   if (!pixbuf) return;
   GtkWidget *top=gtk_widget_get_toplevel(canvas);
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Patchbay Photo",parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,
      "_Copy to Clipboard",GTK_RESPONSE_APPLY,
      "_Save as PNG…",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *label=gtk_label_new("Capture the current visible patchbay as a PNG image.");
   gtk_container_set_border_width(GTK_CONTAINER(body),12);
   gtk_container_add(GTK_CONTAINER(body),label);
   gtk_widget_show_all(body);
   gint response=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),canvas);
   gtk_widget_destroy(dialog);
   if (response==GTK_RESPONSE_APPLY) {
      GtkClipboard *clipboard=gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
      if (clipboard) {
         gtk_clipboard_set_image(clipboard,pixbuf);
         gtk_clipboard_store(clipboard);
      }
   } else if (response==GTK_RESPONSE_ACCEPT) {
      GtkWidget *chooser=gtk_file_chooser_dialog_new("Save Patchbay PNG",parent,
         GTK_FILE_CHOOSER_ACTION_SAVE,
         "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
      gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(chooser),TRUE);
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser),"patchbay.png");
      if (rr_gtk_mdi_dialog_run(GTK_DIALOG(chooser),canvas)==GTK_RESPONSE_ACCEPT) {
         char *filename=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));
         if (filename) {
            GError *error=NULL;
            if (!gdk_pixbuf_save(pixbuf,filename,"png",&error,NULL)) {
               GtkWidget *message=gtk_message_dialog_new(parent,GTK_DIALOG_MODAL,
                  GTK_MESSAGE_ERROR,GTK_BUTTONS_CLOSE,"Could not save PNG: %s",
                  error?error->message:"unknown error");
               rr_gtk_mdi_dialog_run(GTK_DIALOG(message),canvas);
               gtk_widget_destroy(message);
               g_clear_error(&error);
            }
            g_free(filename);
         }
      }
      gtk_widget_destroy(chooser);
   }
   g_object_unref(pixbuf);
}
static inline GtkWidget *rr_gtk_graph_photo_button_new(void) {
   GtkWidget *button=gtk_button_new_from_icon_name("camera-photo-symbolic",
                                                  GTK_ICON_SIZE_BUTTON);
   gtk_widget_set_tooltip_text(button,"Patchbay Photo: Copy to Clipboard or Save as PNG");
   g_signal_connect(button,"clicked",G_CALLBACK(rr_gtk_graph_photo_clicked),NULL);
   return button;
}

typedef struct {
   GtkWidget *files, *splices, *auto_layout, *settings;
   GtkWidget *apply, *lock; /* NULL for the permanent Local editor. */
   GtkWidget *history, *add, *find, *photo, *refresh;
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
   /* Compact controls without shrinking their click targets. GtkFlowBox's
    * default inter-child gaps were wasting a surprising amount of width. */
   gtk_flow_box_set_column_spacing(flow, 2);
   gtk_flow_box_set_row_spacing(flow, 2);
   gtk_flow_box_set_selection_mode(flow, GTK_SELECTION_NONE);
   if (items->find && GTK_IS_BUTTON(items->find)) {
      gtk_button_set_label(GTK_BUTTON(items->find), NULL);
      gtk_button_set_image(GTK_BUTTON(items->find),
         gtk_image_new_from_icon_name("system-search-symbolic",
                                      GTK_ICON_SIZE_BUTTON));
      gtk_button_set_always_show_image(GTK_BUTTON(items->find), TRUE);
      gtk_widget_set_tooltip_text(items->find,
         "Find Block (Ctrl+F); repeat search with F3");
   }
   GtkWidget *before[]={items->files,items->splices,items->auto_layout,
                        items->settings};
   for(guint i=0;i<G_N_ELEMENTS(before);i++)
      if(before[i]) gtk_flow_box_insert(flow,before[i],-1);

   rrui_gtk_patch_history_controls_t history=rrui_gtk_patch_history_controls(
      flow,items->undo_clicked,items->redo_clicked,items->history_data);

   /* Keep Apply immediately left of the Remote lock, at the right end.
    * Local leaves both optional slots empty. */
   GtkWidget *after[]={items->history,items->add,items->find,items->photo,items->refresh,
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
