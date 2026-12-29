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
#include <rrclient/database.h>

static gint rr_gtk_graph_shared_dialog_runner(GtkDialog *dialog,
                                               GtkWidget *owner,
                                               gpointer unused) {
   (void)unused;
   return rr_gtk_mdi_dialog_run(dialog, owner);
}

/* The export renderer repaints the entire graph into an image surface.
 * Capturing GdkWindow pixels would only capture the scrolled viewport. */
typedef GdkPixbuf *(*rr_gtk_graph_photo_render_fn)(GtkWidget *canvas);
typedef struct { rr_gtk_graph_photo_render_fn draw; const char *title, *description, *filename; } rr_gtk_graph_photo_data_t;
static void rr_gtk_graph_photo_clicked(GtkButton *button, gpointer unused) {
   (void)unused;
   GtkWidget *canvas=g_object_get_data(G_OBJECT(button),"rr-graph-photo-canvas");
   rr_gtk_graph_photo_data_t *photo=g_object_get_data(G_OBJECT(button),"rr-graph-photo-renderer");
   if (!GTK_IS_WIDGET(canvas) || !photo || !photo->draw) return;
   GdkPixbuf *pixbuf=photo->draw(canvas);
   if (!pixbuf) return;
   GtkWidget *top=gtk_widget_get_toplevel(canvas);
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(photo->title ? photo->title : "Patchbay Photo",parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,
      "_Copy to Clipboard",GTK_RESPONSE_APPLY,
      "_Save as PNG…",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *label=gtk_label_new(photo->description ? photo->description : "Capture the entire current graph page, including off-screen blocks and wires.");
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
      GtkWidget *chooser=gtk_file_chooser_dialog_new(photo->title ? photo->title : "Save Patchbay PNG",parent,
         GTK_FILE_CHOOSER_ACTION_SAVE,
         "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
      gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(chooser),TRUE);
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser),photo->filename ? photo->filename : "patchbay.png");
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
static inline GtkWidget *rr_gtk_graph_photo_button_new_named(rr_gtk_graph_photo_render_fn draw,
      const char *title, const char *description, const char *filename) {
   GtkWidget *button=gtk_button_new_from_icon_name("camera-photo-symbolic",
                                                  GTK_ICON_SIZE_BUTTON);
   gtk_widget_set_tooltip_text(button,"Patchbay Photo: Copy to Clipboard or Save as PNG");
   rr_gtk_graph_photo_data_t *data=g_new0(rr_gtk_graph_photo_data_t,1);
   data->draw=draw;
   data->title=title;
   data->description=description;
   data->filename=filename;
   g_object_set_data_full(G_OBJECT(button),"rr-graph-photo-renderer",data,g_free);
   g_signal_connect(button,"clicked",G_CALLBACK(rr_gtk_graph_photo_clicked),NULL);
   return button;
}

static inline GtkWidget *rr_gtk_graph_photo_button_new(rr_gtk_graph_photo_render_fn draw) {
   return rr_gtk_graph_photo_button_new_named(draw, NULL, NULL, NULL);
}

/* Canvas context settings use the same saved keys and settings popover
 * as the gear. Modes are radio commands, not a separate preference model. */
static void rr_gtk_graph_context_movement(GtkCheckMenuItem *item,gpointer data) {
   if(!gtk_check_menu_item_get_active(item)) return;
   const char *mode=data;
   rrclient_database_setting_set("ui.patchbay.panning.obstacle-mode",mode);
}
static gboolean rr_gtk_graph_context_show_settings_idle(gpointer data) {
   GtkWidget *gear=data;
   if(GTK_IS_MENU_BUTTON(gear) && gtk_widget_get_mapped(gear))
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gear),TRUE);
   return G_SOURCE_REMOVE;
}
static void rr_gtk_graph_context_open_settings(GtkMenuItem *item,gpointer data) {
   (void)item;
   GtkWidget *gear=data;
   /* Defer until GtkMenu releases its grab; otherwise the gear popover can
    * open underneath the context menu and immediately dismiss itself. */
   if(GTK_IS_MENU_BUTTON(gear))
      g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
         rr_gtk_graph_context_show_settings_idle,
         g_object_ref(gear),g_object_unref);
}
static inline void rr_gtk_graph_canvas_settings_append(GtkWidget *menu,GtkWidget *gear) {
   if(!GTK_IS_MENU_SHELL(menu) || !GTK_IS_MENU_BUTTON(gear))return;
   GtkWidget *settings=gtk_menu_item_new_with_label("Settings");
   GtkWidget *root=gtk_menu_new();
   GtkWidget *blocks=gtk_menu_item_new_with_label("Blocks");
   GtkWidget *block_menu=gtk_menu_new();
   GtkWidget *movement=gtk_menu_item_new_with_label("Movement Mode");
   GtkWidget *modes=gtk_menu_new();
   const char *ids[]={"glide","shove","hybrid"};
   const char *labels[]={"Glide around blocks","Shove adjacent blocks","Hybrid (glide, then shove)"};
   char *selected=rrclient_database_setting_get("ui.patchbay.panning.obstacle-mode");
   GSList *group=NULL;
   for(guint i=0;i<G_N_ELEMENTS(ids);i++) {
      GtkWidget *choice=gtk_radio_menu_item_new_with_label(group,labels[i]);
      group=gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(choice));
      gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(choice),
         !g_strcmp0(selected,ids[i]) || (!selected && i==2));
      g_signal_connect(choice,"toggled",G_CALLBACK(rr_gtk_graph_context_movement),
                       (gpointer)ids[i]);
      gtk_menu_shell_append(GTK_MENU_SHELL(modes),choice);
   }
   g_free(selected);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(movement),modes);
   gtk_menu_shell_append(GTK_MENU_SHELL(block_menu),movement);
   GtkWidget *block_details=gtk_menu_item_new_with_label("Movement, docking, shadows…");
   g_signal_connect(block_details,"activate",
                    G_CALLBACK(rr_gtk_graph_context_open_settings),gear);
   gtk_menu_shell_append(GTK_MENU_SHELL(block_menu),block_details);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(blocks),block_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(root),blocks);
   const char *sections[]={"Wire Settings…","Grid and View…","Colors and Appearance…","All Settings…"};
   for(guint i=0;i<G_N_ELEMENTS(sections);i++) {
      if(i==3)gtk_menu_shell_append(GTK_MENU_SHELL(root),gtk_separator_menu_item_new());
      GtkWidget *entry=gtk_menu_item_new_with_label(sections[i]);
      g_signal_connect(entry,"activate",G_CALLBACK(rr_gtk_graph_context_open_settings),gear);
      gtk_menu_shell_append(GTK_MENU_SHELL(root),entry);
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(settings),root);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),settings);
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
