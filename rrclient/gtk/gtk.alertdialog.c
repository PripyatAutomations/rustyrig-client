//
// rrclient/gtk/gtk.alertdialog.c: Show an alert/error/warning dialog
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/gtk/gtk.core.h>
#include "gtk.connecting.h"
#include <glib.h>

extern dict *cfg;
extern time_t now;

/* global registry */
static AlertDialogStyle alert_dialog_styles[MSG_LAST];

/* registration function */
void alert_dialog_register(AlertType kind, GtkMessageType gtk_type, const char *title) {
   if (kind < 0 || kind >= MSG_LAST) {
      return;
   }
   alert_dialog_styles[kind].kind = kind;
   alert_dialog_styles[kind].gtk_type = gtk_type;
   alert_dialog_styles[kind].title = title;
}

void alert_dialogs_init(void) {
   alert_dialog_register(MSG_ERROR, GTK_MESSAGE_ERROR, "Error");
   alert_dialog_register(MSG_WARNING, GTK_MESSAGE_WARNING, "Warning");
   alert_dialog_register(MSG_INFO, GTK_MESSAGE_INFO, "Information");
   alert_dialog_register(MSG_QUESTION, GTK_MESSAGE_QUESTION, "Question");
}

/* Delay the missing-server-configuration alert until the transient
 * Connecting panel has closed. No fixed time delay or nested modal loop. */
typedef struct {
   GWeakRef parent;
   AlertType kind;
   char *message;
} DeferredServerAlert;

static gboolean deferred_server_alert(gpointer data) {
   DeferredServerAlert *pending = data;
   if (gtk_connecting_active())
      return G_SOURCE_CONTINUE;
   GtkWindow *parent = g_weak_ref_get(&pending->parent);
   /* The main window may have been destroyed during application exit. */
   if (parent) {
      alert_dialog(parent, pending->kind, pending->message);
      g_object_unref(parent);
   }
   return G_SOURCE_REMOVE;
}
static void deferred_server_alert_free(gpointer data) {
   DeferredServerAlert *pending = data;
   g_weak_ref_clear(&pending->parent);
   g_free(pending->message);
   g_free(pending);
}

/* ---- Dialog helper ---- */
void alert_dialog(GtkWindow *parent, AlertType kind, const char *msg) {
   if (parent && msg && gtk_connecting_active()) {
      char *lower = g_ascii_strdown(msg, -1);
      gboolean missing_server_config = strstr(lower, "no server configuration") != NULL ||
                                        strstr(lower, "server configuration missing") != NULL;
      g_free(lower);
      if (missing_server_config) {
         DeferredServerAlert *pending = g_new0(DeferredServerAlert, 1);
         g_weak_ref_init(&pending->parent, G_OBJECT(parent));
         pending->kind = kind;
         pending->message = g_strdup(msg);
         g_timeout_add_full(G_PRIORITY_DEFAULT, 100, deferred_server_alert,
                            pending, deferred_server_alert_free);
         return;
      }
   }
   if (kind < 0 || kind >= MSG_LAST) {
      kind = MSG_INFO;
   }
   AlertDialogStyle *def = &alert_dialog_styles[kind];
   if (def->gtk_type == GTK_MESSAGE_ERROR || def->gtk_type == GTK_MESSAGE_WARNING)
      Log(LOG_WARN, "gtk.alertdialog", "%s: %s", def->title ? def->title : "Alert", msg ? msg : "(no details)");

   GtkWidget *dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, def->gtk_type, GTK_BUTTONS_OK, "%s", msg);

   gtk_window_set_title(GTK_WINDOW(dialog), def->title);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}
