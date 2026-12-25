/* SPDX-License-Identifier: GPL-2.0-only
 * GTK file-editor internals shared by syntax, completion, actions and window. */
#ifndef RRCLIENT_GTK_FILE_EDITOR_INTERNAL_H
#define RRCLIENT_GTK_FILE_EDITOR_INTERNAL_H
#include <gtk/gtk.h>
#include "gtk.floating-panel.h"
#include <librustyaxe/event-bus.h>
#ifdef RR_HAVE_RUSTYSCRIPT
#include <librustyscript/rrscript.h>
#endif

typedef struct {
   GtkWidget *window;
   RRFloatPanel *panel, *confirmation;
   GtkTextBuffer *buffer;
   GtkWidget *textview;
   gchar *filepath;
   gboolean modified;
   gboolean config_edit;
   gboolean syntax_rrs, syntax_cfg;
   guint syntax_timeout;
   unsigned diagnostic_line;
   GtkWidget *completion_popover, *completion_list;
   GtkWidget *syntax_status, *signature_status, *action_status;
   bool (*remote_save)(const char *, void *);
   void *remote_data;
   GDestroyNotify remote_destroy;
   GDestroyNotify close_notify;
   gpointer close_data;
   GtkWidget *save_as, *save_button;
   bool remote_pending, destroying;
   rr_event_token_t remote_token;
} EditorContext;

#ifdef RR_HAVE_RUSTYSCRIPT
int editor_syntax_registration(const rrscript_binding_t *binding, void *user);
#endif
gboolean editor_syntax_refresh(gpointer data);
void editor_syntax_schedule(EditorContext *ctx);
void editor_syntax_init(EditorContext *ctx);
void editor_completion_show(EditorContext *ctx, gboolean explicit);
gboolean editor_completion_key(GtkWidget *view, GdkEventKey *event, gpointer user_data);
gboolean editor_completion_key_released(GtkWidget *view, GdkEventKey *event, gpointer user_data);
void editor_action_validate(GtkButton *button, gpointer userdata);
void editor_action_indent(GtkButton *button, gpointer userdata);
gboolean editor_action_indent_selection(GtkWidget *view, GdkEventKey *event, gpointer user_data);
#endif
