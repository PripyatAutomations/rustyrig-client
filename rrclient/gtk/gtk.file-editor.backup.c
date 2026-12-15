/* SPDX-License-Identifier: GPL-2.0-only
 * Client backup and portable-settings dialogs, separate from file editing. */
#define __RRCLI 1
#include "gtk.file-editor.backup.h"
#include <rrclient/backup.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/config.layers.h>
#include <rrclient/database.h>
#include <librustyaxe/core.h>
#include <librustyaxe/json.h>
#include <librustyaxe/event-bus.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

extern GtkWidget *main_window;

/* Backup requests are handled on the core event domain, never on GTK's thread. Neither the password nor decrypted database crosses back to GTK. */
void gtk_backup_feedback(const rr_event_message_t *message, void *user) {
   (void)user;

   if (!message || !message->payload || message->length != sizeof(rrclient_backup_result_t)) {
      return;
   }
   const rrclient_backup_result_t *result = message->payload;
   GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, result->ok ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                              "%s", result->message);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}

static void gtk_backup_alert(const char *message) {
   GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", message);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}

/* Compact directory/file picker for .rrbk files, sized to fit small screens.
 * Directory entry supports arbitrary paths; file entry supports pasted paths. */
typedef struct {
   GtkWidget *dialog, *folder, *filename, *list;
} backup_pick_t;
static void backup_pick_scan(backup_pick_t *p) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(p->list));
   for (GList *it = rows; it; it = it->next) {
      gtk_widget_destroy(GTK_WIDGET(it->data));
   }
   g_list_free(rows);
   const char *folder = gtk_entry_get_text(GTK_ENTRY(p->folder));
   GDir *dir = g_dir_open(folder, 0, NULL);
   if (!dir) {
      return;
   }
   const char *name;
   while ((name = g_dir_read_name(dir))) {
      if (!strcmp(name, ".") || !strcmp(name, "..")) {
         continue;
      }
      char *path = g_build_filename(folder, name, NULL);
      bool is_dir = g_file_test(path, G_FILE_TEST_IS_DIR);
      if (is_dir || (g_str_has_suffix(name, ".rrbk") && g_file_test(path, G_FILE_TEST_IS_REGULAR))) {
         GtkWidget *row = gtk_list_box_row_new();
         char *label = g_strdup_printf("%s %s", is_dir ? "[DIR]" : "     ", name);
         GtkWidget *text = gtk_label_new(label);
         gtk_label_set_xalign(GTK_LABEL(text), 0);
         gtk_widget_set_margin_start(text, 6);
         gtk_container_add(GTK_CONTAINER(row), text);
         g_object_set_data_full(G_OBJECT(row), "file-path", g_strdup(path), g_free);
         g_object_set_data(G_OBJECT(row), "is-dir", GINT_TO_POINTER(is_dir));
         gtk_container_add(GTK_CONTAINER(p->list), row);
         g_free(label);
      }
      g_free(path);
   }
   g_dir_close(dir);
   gtk_widget_show_all(p->list);
}
static void backup_pick_go(GtkWidget *entry, gpointer data) {
   (void)entry;
   backup_pick_scan(data);
}
static void backup_pick_up(GtkButton *button, gpointer data) {
   (void)button;
   backup_pick_t *p = data;
   char *parent = g_path_get_dirname(gtk_entry_get_text(GTK_ENTRY(p->folder)));
   gtk_entry_set_text(GTK_ENTRY(p->folder), parent);
   gtk_entry_set_text(GTK_ENTRY(p->filename), "");
   backup_pick_scan(p);
   g_free(parent);
}
static void backup_pick_select(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
   (void)list;
   backup_pick_t *p = data;
   if (row && !GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "is-dir"))) {
      gtk_entry_set_text(GTK_ENTRY(p->filename), g_object_get_data(G_OBJECT(row), "file-path"));
   }
}
static void backup_pick_activate(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
   (void)list;
   backup_pick_t *p = data;
   const char *path = g_object_get_data(G_OBJECT(row), "file-path");
   if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "is-dir"))) {
      gtk_entry_set_text(GTK_ENTRY(p->folder), path);
      gtk_entry_set_text(GTK_ENTRY(p->filename), "");
      backup_pick_scan(p);
   } else {
      gtk_entry_set_text(GTK_ENTRY(p->filename), path);
      gtk_dialog_response(GTK_DIALOG(p->dialog), GTK_RESPONSE_ACCEPT);
   }
}
static char *backup_choose_import_file(void) {
   backup_pick_t p = {0};
   p.dialog = gtk_dialog_new_with_buttons("Select Encrypted RustyRig Backup", GTK_WINDOW(main_window), GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL,
                                          "_Open", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(p.dialog));
   gtk_container_set_border_width(GTK_CONTAINER(box), 8);
   GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
   gtk_box_pack_start(GTK_BOX(row), gtk_label_new("Folder:"), FALSE, FALSE, 0);
   p.folder = gtk_entry_new();
   const char *downloads = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
   gtk_entry_set_text(GTK_ENTRY(p.folder), downloads ? downloads : g_get_home_dir());
   gtk_box_pack_start(GTK_BOX(row), p.folder, TRUE, TRUE, 0);
   GtkWidget *go = gtk_button_new_with_label("Go");
   gtk_box_pack_start(GTK_BOX(row), go, FALSE, FALSE, 0);
   GtkWidget *up = gtk_button_new_with_label("Up");
   gtk_box_pack_start(GTK_BOX(row), up, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 4);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll, TRUE);
   p.list = gtk_list_box_new();
   gtk_container_add(GTK_CONTAINER(scroll), p.list);
   gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 3);
   p.filename = gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(p.filename), "Select or paste an absolute .rrbk path");
   gtk_box_pack_start(GTK_BOX(box), p.filename, FALSE, FALSE, 3);
   g_signal_connect(p.folder, "activate", G_CALLBACK(backup_pick_go), &p);
   g_signal_connect(go, "clicked", G_CALLBACK(backup_pick_go), &p);
   g_signal_connect(up, "clicked", G_CALLBACK(backup_pick_up), &p);
   g_signal_connect(p.list, "row-selected", G_CALLBACK(backup_pick_select), &p);
   g_signal_connect(p.list, "row-activated", G_CALLBACK(backup_pick_activate), &p);
   GdkDisplay *display = gtk_widget_get_display(p.dialog);
   GdkMonitor *monitor = display ? gdk_display_get_primary_monitor(display) : NULL;
   GdkRectangle rect = {0, 0, 640, 480};
   if (monitor) {
      gdk_monitor_get_workarea(monitor, &rect);
   }
   gtk_window_set_default_size(GTK_WINDOW(p.dialog), MIN(520, MAX(290, rect.width - 50)), MIN(410, MAX(220, rect.height - 90)));
   backup_pick_scan(&p);
   gtk_widget_show_all(p.dialog);
   char *path = NULL;
   while (gtk_dialog_run(GTK_DIALOG(p.dialog)) == GTK_RESPONSE_ACCEPT) {
      const char *name = gtk_entry_get_text(GTK_ENTRY(p.filename));
      if (g_path_is_absolute(name) && g_str_has_suffix(name, ".rrbk") && g_file_test(name, G_FILE_TEST_IS_REGULAR)) {
         path = g_strdup(name);
         break;
      }
      gtk_backup_alert("Select an existing .rrbk file or enter its full path.");
   }
   gtk_widget_destroy(p.dialog);
   return path;
}

/* Schema-versioned portable JSON only: no SQLite pages, private keys,
 * passwords, session state or raw config dump. Imports merge selected sections. */
typedef struct {
   char action;
   char value[1024], state[128];
   char sections;
} PortableDirectoryMutation;
void gtk_portable_json_action(GtkButton *button, gpointer unused) {
   (void)unused;
   gboolean importing = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "portable-import")) != 0;
   GtkWidget *dialog =
      gtk_dialog_new_with_buttons(importing ? "Import Settings JSON" : "Export Settings JSON", GTK_WINDOW(main_window),
                                  GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel", GTK_RESPONSE_CANCEL, "_Continue", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *items[4];
   const char *names[] = {"SDR Favorites", "Favorites folders and assignments", "Audio device selection and sample rates", "Theme preference"};
   for (guint i = 0; i < G_N_ELEMENTS(items); i++) {
      items[i] = gtk_check_button_new_with_label(names[i]);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(items[i]), i < 2);
      gtk_box_pack_start(GTK_BOX(box), items[i], FALSE, FALSE, 4);
   }
   GtkWidget *notice = gtk_label_new("Portable settings JSON: merges selected categories without replacing client.db. "
                                     "No private keys, passwords, or radio login credentials are exported. "
                                     "Audio devices and theme may require a restart after import.");
   gtk_label_set_line_wrap(GTK_LABEL(notice), TRUE);
   gtk_box_pack_start(GTK_BOX(box), notice, FALSE, FALSE, 8);
   gtk_widget_show_all(dialog);
   gboolean accepted = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
   unsigned sections = 0;
   if (accepted) {
      if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[0]))) {
         sections |= RR_SETTINGS_FAVORITES;
      }
      if ((sections & RR_SETTINGS_FAVORITES) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[1]))) {
         sections |= RR_SETTINGS_FAVORITE_GROUPS;
      }
      if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[2]))) {
         sections |= RR_SETTINGS_AUDIO_DEVICES;
      }
      if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[3]))) {
         sections |= RR_SETTINGS_THEME;
      }
   }
   gtk_widget_destroy(dialog);
   if (!accepted) {
      return;
   }
   if (!sections) {
      gtk_backup_alert("Select at least one category.");
      return;
   }
   GtkWidget *chooser = gtk_file_chooser_dialog_new(importing ? "Import RustyRig JSON Settings" : "Export RustyRig JSON Settings", GTK_WINDOW(main_window),
                                                    importing ? GTK_FILE_CHOOSER_ACTION_OPEN : GTK_FILE_CHOOSER_ACTION_SAVE, "_Cancel", GTK_RESPONSE_CANCEL,
                                                    importing ? "_Import" : "_Export", GTK_RESPONSE_ACCEPT, NULL);
   if (!importing) {
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser), "rustyrig-settings.json");
      gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(chooser), TRUE);
   }
   if (gtk_dialog_run(GTK_DIALOG(chooser)) == GTK_RESPONSE_ACCEPT) {
      char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));
      if (path && strlen(path) < sizeof(((PortableDirectoryMutation *)0)->value)) {
         PortableDirectoryMutation req = {0};
         req.action = importing ? 'J' : 'E';
         req.sections = (char)sections;
         g_strlcpy(req.value, path, sizeof(req.value));
         rr_event_message_t message = {.name = "client.receiver.directory.mutate", .payload = &req, .length = sizeof(req)};
         event_emit_message(&message);
      } else {
         gtk_backup_alert("JSON settings filename is too long.");
      }
      g_free(path);
   }
   gtk_widget_destroy(chooser);
}
void gtk_portable_json_feedback(const char *event, const char *payload, rrconn_t *conn, void *unused) {
   (void)event;
   (void)conn;
   (void)unused;
   if (payload) {
      gtk_backup_alert(payload);
   }
}
void gtk_backup_action(GtkButton *unused, gpointer user_data) {
   (void)unused;
   bool importing = GPOINTER_TO_INT(user_data) != 0;
   /* Import is a file operation first: choose a real OS file before asking for secrets or replacing any database state. */
   char *import_path = NULL;

   if (importing) {
      import_path = backup_choose_import_file();

      if (!import_path) {
         return;
      }
   }
   GtkWidget *dialog = gtk_dialog_new_with_buttons(importing ? "Import Encrypted Backup" : "Backup RustyRig", GTK_WINDOW(main_window), GTK_DIALOG_MODAL,
                                                   "_Cancel", GTK_RESPONSE_CANCEL, importing ? "_Import" : "_Continue", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *choice = gtk_combo_box_text_new();

   if (!importing) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), "Database (SQL) only");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), "Database (SQL) + all private identities");
      gtk_combo_box_set_active(GTK_COMBO_BOX(choice), 1);
      gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Backup contents:"), FALSE, FALSE, 5);
      gtk_box_pack_start(GTK_BOX(box), choice, FALSE, FALSE, 5);
   } else {
      GtkWidget *warning =
         gtk_label_new("Import replaces the client database. Existing private key files will never be overwritten. Restart RustyRig after importing.");
      gtk_label_set_line_wrap(GTK_LABEL(warning), TRUE);
      gtk_box_pack_start(GTK_BOX(box), warning, FALSE, FALSE, 5);
   }
   GtkWidget *password = gtk_entry_new();
   gtk_entry_set_visibility(GTK_ENTRY(password), FALSE);
   gtk_entry_set_input_purpose(GTK_ENTRY(password), GTK_INPUT_PURPOSE_PASSWORD);
   gtk_entry_set_placeholder_text(GTK_ENTRY(password), "Backup password (required)");
   gtk_box_pack_start(GTK_BOX(box), password, FALSE, FALSE, 5);
   GtkWidget *confirm = NULL;

   if (!importing) {
      confirm = gtk_entry_new();
      gtk_entry_set_visibility(GTK_ENTRY(confirm), FALSE);
      gtk_entry_set_input_purpose(GTK_ENTRY(confirm), GTK_INPUT_PURPOSE_PASSWORD);
      gtk_entry_set_placeholder_text(GTK_ENTRY(confirm), "Confirm backup password");
      gtk_box_pack_start(GTK_BOX(box), confirm, FALSE, FALSE, 5);
   }
   gtk_widget_show_all(dialog);
   int response = gtk_dialog_run(GTK_DIALOG(dialog));
   rrclient_backup_request_t request = {0};
   bool ready = false;

   if (response == GTK_RESPONSE_ACCEPT) {
      const char *value = gtk_entry_get_text(GTK_ENTRY(password));
      const char *again = confirm ? gtk_entry_get_text(GTK_ENTRY(confirm)) : value;

      if (!value[0] || strcmp(value, again) || strlen(value) >= sizeof(request.password)) {
         gtk_backup_alert("Enter a matching nonempty password.");
      } else {
         g_strlcpy(request.password, value, sizeof(request.password));
         request.action = importing ? RR_BACKUP_IMPORT : (gtk_combo_box_get_active(GTK_COMBO_BOX(choice)) == 0 ? RR_BACKUP_SQL : RR_BACKUP_ALL);
         ready = true;
      }
   }
   gtk_entry_set_text(GTK_ENTRY(password), "");

   if (confirm) {
      gtk_entry_set_text(GTK_ENTRY(confirm), "");
   }
   gtk_widget_destroy(dialog);

   if (!ready) {
      g_free(import_path);

      return;
   }

   if (importing && strlen(import_path) < sizeof(request.path)) {
      g_strlcpy(request.path, import_path, sizeof(request.path));
      GtkWidget *verify = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
                                                 "Replace the current RustyRig client database with this backup? "
                                                 "Existing private keys are not overwritten. Restart afterwards.");
      bool approved = gtk_dialog_run(GTK_DIALOG(verify)) == GTK_RESPONSE_YES;
      gtk_widget_destroy(verify);

      if (approved) {
         rr_event_message_t message = {.name = RRCLIENT_BACKUP_REQUEST, .payload = &request, .length = sizeof(request)};
         event_emit_message(&message);
      }
      goto backup_finished;
   }

   if (importing) {
      gtk_backup_alert("Backup filename is too long.");
      goto backup_finished;
   }
   GtkFileChooserAction action = importing ? GTK_FILE_CHOOSER_ACTION_OPEN : GTK_FILE_CHOOSER_ACTION_SAVE;
   GtkWidget *chooser = gtk_file_chooser_dialog_new(importing ? "Select Encrypted RustyRig Backup" : "Save Encrypted RustyRig Backup", GTK_WINDOW(main_window),
                                                    action, "_Cancel", GTK_RESPONSE_CANCEL, importing ? "_Open" : "_Save", GTK_RESPONSE_ACCEPT, NULL);

   if (!importing) {
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser), "rustyrig-backup.rrbk");
      /* Existing files are refused by the core; no accidental overwrite. */
   }

   if (gtk_dialog_run(GTK_DIALOG(chooser)) == GTK_RESPONSE_ACCEPT) {
      char *filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));

      if (filename && strlen(filename) < sizeof(request.path)) {
         g_strlcpy(request.path, filename, sizeof(request.path));
         bool approved = true;

         if (importing) {
            GtkWidget *verify = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
                                                       "Replace the current RustyRig client database with this backup? "
                                                       "Connected sessions may need to be closed; restart immediately afterwards.");
            approved = gtk_dialog_run(GTK_DIALOG(verify)) == GTK_RESPONSE_YES;
            gtk_widget_destroy(verify);
         }

         if (approved) {
            rr_event_message_t message = {.name = RRCLIENT_BACKUP_REQUEST, .payload = &request, .length = sizeof(request)};
            event_emit_message(&message);
         }
      } else {
         gtk_backup_alert("Backup filename is too long.");
      }
      g_free(filename);
   }
   gtk_widget_destroy(chooser);
backup_finished:;
   g_free(import_path);
   volatile char *wipe = request.password;

   for (size_t i = 0; i < sizeof(request.password); i++) {
      wipe[i] = 0;
   }
}

