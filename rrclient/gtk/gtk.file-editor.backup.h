/* SPDX-License-Identifier: GPL-2.0-only
 * Backup/restore and portable settings controls for GTK config UI. */
#ifndef RRCLIENT_GTK_FILE_EDITOR_BACKUP_H
#define RRCLIENT_GTK_FILE_EDITOR_BACKUP_H
#include <gtk/gtk.h>
#include <librustyaxe/event-bus.h>
#include <librrprotocol/rrprotocol.h>
void gtk_backup_feedback(const rr_event_message_t *message, void *user);
void gtk_backup_action(GtkButton *button, gpointer data);
void gtk_portable_json_action(GtkButton *button, gpointer data);
void gtk_portable_json_feedback(const char *event, const char *payload, rrconn_t *conn, void *data);
#endif
