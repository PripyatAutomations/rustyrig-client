// SPDX-License-Identifier: GPL-2.0-only
#include <gtk/gtk.h>
#include <string.h>
#include <librustyaxe/core.h>
#include <rrclient/gtk.status-log.h>
#include <rrclient/gtk/gtk.admin.command.h>
#include <rrclient/gtk/gtk.admin.security.h>

enum { TRUST_COL_KIND, TRUST_COL_DOMAIN, TRUST_COL_SITE, TRUST_COL_SUBJECT, TRUST_COL_KEY_ID, TRUST_COL_SIGNING, TRUST_COL_TLS_PIN, TRUST_COL_STATE, TRUST_COL_PEER_STATE, TRUST_COL_COLUMNS };
static GtkListStore *trust_rows;
static GtkWidget *trust_tree, *trust_status, *trust_local, *trust_remove, *trust_revoke, *trust_disconnect, *trust_restore;
static char trust_profile[128], local_domain[254];
static gboolean loading;

static void trust_selection_changed(GtkTreeSelection *selection, gpointer unused) {
   (void)unused;
   GtkTreeIter iter;
   GtkTreeModel *model = NULL;
   gboolean remove = FALSE, revoke = FALSE, disconnect = FALSE, restore = FALSE;
   if (!loading && gtk_tree_selection_get_selected(selection, &model, &iter)) {
      char *kind = NULL, *domain = NULL, *subject = NULL, *state = NULL, *key = NULL, *peer = NULL;
      gtk_tree_model_get(model, &iter, TRUST_COL_KIND, &kind, TRUST_COL_DOMAIN, &domain, TRUST_COL_SUBJECT, &subject,
                         TRUST_COL_STATE, &state, TRUST_COL_SIGNING, &key, TRUST_COL_PEER_STATE, &peer, -1);
      gboolean server = !g_strcmp0(kind, "Server") && !g_strcmp0(domain, local_domain) &&
                        subject && g_uuid_string_is_valid(subject);
      gboolean active = g_strcmp0(state, "Revoked") && g_strcmp0(state, "Local");
      gboolean known = server && active && key && *key;
      remove = known && peer && *peer && g_strcmp0(peer, "Removed") && g_strcmp0(peer, "Not linked");
      disconnect = known && (!g_strcmp0(peer, "Linked") || !g_strcmp0(peer, "Configured"));
      restore = known && !g_strcmp0(peer, "Removed");
      revoke = active && ((server && key && *key) || !g_strcmp0(kind, "User"));
      g_free(kind); g_free(domain); g_free(subject); g_free(state); g_free(key); g_free(peer);
   }
   gtk_widget_set_sensitive(trust_remove, remove);
   gtk_widget_set_sensitive(trust_revoke, revoke);
   gtk_widget_set_sensitive(trust_disconnect, disconnect);
   gtk_widget_set_sensitive(trust_restore, restore);
}

static void trust_update_buttons(void) {
   trust_selection_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(trust_tree)), NULL);
}

void gtk_admin_security_refresh(void) {
   if (!trust_rows) {
      return;
   }
   const char *profile = gtk_admin_selected_profile();
   g_strlcpy(trust_profile, profile ? profile : "", sizeof(trust_profile));
   loading = TRUE;
   gtk_list_store_clear(trust_rows);
   trust_update_buttons();
   gtk_label_set_text(GTK_LABEL(trust_status), "Loading public key inventory...");
   if (!gtk_admin_command_event(trust_status, trust_profile, "identity-list", "", NULL, NULL)) {
      loading = FALSE;
   }
}

static void trust_refresh_click(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   gtk_admin_security_refresh();
}

static void trust_action(GtkButton *button, gpointer unused) {
   (void)unused;
   if (loading || g_strcmp0(gtk_admin_selected_profile(), trust_profile)) {
      return;
   }
   GtkTreeIter iter;
   GtkTreeModel *model = NULL;
   if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(trust_tree)), &model, &iter)) {
      return;
   }
   gboolean remove = GTK_WIDGET(button) == trust_remove;
   gboolean disconnect = GTK_WIDGET(button) == trust_disconnect;
   gboolean restore = GTK_WIDGET(button) == trust_restore;
   char *kind = NULL, *subject = NULL, *key = NULL, *id = NULL;
   gtk_tree_model_get(model, &iter, TRUST_COL_KIND, &kind, TRUST_COL_SUBJECT, &subject, TRUST_COL_SIGNING, &key, TRUST_COL_KEY_ID, &id, -1);
   gboolean user = !g_strcmp0(kind, "User");
   gchar *profile = g_strdup(trust_profile);
   GtkWidget *dialog = gtk_message_dialog_new(NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL,
      "%s %s?", remove ? "Remove peering for" : disconnect ? "Disconnect" :
      restore ? "Restore peering for" : "Revoke trust for", subject);
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
      remove ? "Close the live link and persistently prevent reconnects. Remove saved dial configuration while retaining identity trust." :
      disconnect ? "Close this link until explicitly reopened or the server restarts. Identity trust and saved configuration remain unchanged." :
      restore ? "Permit direct peering again. Deleted dial addresses must be configured again; revoked keys are not restored." :
      user ? "Disable this enrolled public key. Other keys and password login remain unchanged." :
             "Deny this exact signing key on the selected server. This does not revoke the peer's key across the mesh.");
   gint response = gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
   if (response == GTK_RESPONSE_OK && !g_strcmp0(profile, trust_profile) &&
       !g_strcmp0(profile, gtk_admin_selected_profile()) && !loading) {
      const char *command = remove ? "peer-remove" : disconnect ? "peer-disconnect" :
         restore ? "peer-restore" : user ? "identity-user-revoke" : "identity-revoke-local";
      const char *tail = user ? id : key;
      loading = gtk_admin_command_event(trust_status, profile, command, tail, subject, NULL);
      trust_update_buttons();
   }
   g_free(profile); g_free(kind); g_free(subject); g_free(key); g_free(id);
}

static void trust_append(const char *kind, const char *domain, const char *site, const char *subject,
                         const char *id, const char *key, const char *pin, const char *state, const char *peer) {
   GtkTreeIter iter;
   gtk_list_store_append(trust_rows, &iter);
   gtk_list_store_set(trust_rows, &iter, TRUST_COL_KIND, kind, TRUST_COL_DOMAIN, domain, TRUST_COL_SITE, site, TRUST_COL_SUBJECT, subject,
      TRUST_COL_KEY_ID, id, TRUST_COL_SIGNING, key, TRUST_COL_TLS_PIN, pin, TRUST_COL_STATE, state, TRUST_COL_PEER_STATE, peer, -1);
}

bool gtk_admin_security_result(const char *name, const char *action, dict *row, const char *profile) {
   if (!trust_rows || strcmp(name, "identities") || g_strcmp0(profile, trust_profile)) {
      return false;
   }
   if (!strcmp(action, "begin")) {
      loading = TRUE;
      gtk_list_store_clear(trust_rows);
      const char *uuid = dict_get(row, "uuid", "");
      const char *domain = dict_get(row, "domain", "");
      g_strlcpy(local_domain, domain, sizeof(local_domain));
      gchar *label = g_strdup_printf("Local server: %s.%s  |  UUID: %s", dict_get(row, "site", ""), domain, uuid);
      gtk_label_set_text(GTK_LABEL(trust_local), label);
      g_free(label);
      trust_append("Server", domain, dict_get(row, "site", ""), uuid, "", dict_get(row, "catalog_key", ""),
         dict_get(row, "tls_spki", ""), "Local", "");
   } else if (!strcmp(action, "row")) {
      trust_append(dict_get(row, "kind", "Server"), dict_get(row, "domain", ""), dict_get(row, "site", ""),
         dict_get(row, "uuid", ""), dict_get(row, "key_id", ""), dict_get(row, "catalog_key", ""),
         dict_get(row, "tls_spki", ""), dict_get(row, "state", "Enrolled"), dict_get(row, "peer_state", ""));
   } else if (!strcmp(action, "end")) {
      loading = FALSE;
      gtk_label_set_text(GTK_LABEL(trust_status), "Public key inventory loaded.");
   } else if (!strcmp(action, "updated")) {
      gtk_label_set_text(GTK_LABEL(trust_status), dict_get(row, "message", "Trust updated."));
      gtk_admin_security_refresh();
   } else if (!strcmp(action, "error")) {
      loading = FALSE;
      const char *message = dict_get(row, "message", "Security operation denied");
      gtk_label_set_text(GTK_LABEL(trust_status), message);
      GtkWidget *dialog = gtk_message_dialog_new(NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                                GTK_BUTTONS_CLOSE, "%s", message);
      g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_widget_destroy), dialog);
      gtk_widget_show(dialog);
   }
   trust_update_buttons();
   return true;
}

GtkWidget *gtk_admin_security_page(void) {
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(page), 10);
   trust_local = gtk_label_new("Select a connected server and Refresh");
   gtk_label_set_xalign(GTK_LABEL(trust_local), 0);
   gtk_box_pack_start(GTK_BOX(page), trust_local, FALSE, FALSE, 0);
   GtkWidget *info = gtk_label_new("Public keys only. Remove Peering retains trust; Revoke Trust denies the selected key on this server. "
                                  "Private key rotation remains a local maintenance operation.");
   gtk_label_set_xalign(GTK_LABEL(info), 0);
   gtk_label_set_line_wrap(GTK_LABEL(info), TRUE);
   gtk_box_pack_start(GTK_BOX(page), info, FALSE, FALSE, 0);
   GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   GtkWidget *refresh = gtk_button_new_with_label("Refresh Trust");
   trust_remove = gtk_button_new_with_label("Remove Peering");
   trust_revoke = gtk_button_new_with_label("Revoke Trust");
   trust_disconnect = gtk_button_new_with_label("Disconnect Peer");
   trust_restore = gtk_button_new_with_label("Restore Peering");
   gtk_widget_set_sensitive(trust_disconnect, FALSE);
   gtk_widget_set_sensitive(trust_restore, FALSE);
   gtk_widget_set_sensitive(trust_remove, FALSE);
   gtk_widget_set_sensitive(trust_revoke, FALSE);
   trust_status = gtk_label_new("");
   rr_gtk_status_watch(trust_status, "gtk.admin.security", LOG_INFO);
   gtk_box_pack_start(GTK_BOX(toolbar), refresh, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), trust_disconnect, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), trust_remove, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), trust_restore, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), trust_revoke, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), trust_status, TRUE, TRUE, 0);
   GtkWidget *action_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(action_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(action_scroll), TRUE);
   gtk_container_add(GTK_CONTAINER(action_scroll), toolbar);
   gtk_box_pack_start(GTK_BOX(page), action_scroll, FALSE, FALSE, 0);
   GType types[TRUST_COL_COLUMNS];
   for (unsigned col = 0; col < TRUST_COL_COLUMNS; ++col) {
      types[col] = G_TYPE_STRING;
   }
   trust_rows = gtk_list_store_newv(TRUST_COL_COLUMNS, types);
   trust_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(trust_rows));
   const char *headers[] = {"Kind", "Domain", "Site", "User / Node UUID", "Key ID", "Ed25519 Public Key", "TLS SPKI Pin", "Trust", "Peering"};
   for (int col = 0; col < TRUST_COL_COLUMNS; ++col) {
      GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
      GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes(headers[col], renderer, "text", col, NULL);
      gtk_tree_view_column_set_resizable(column, TRUE);
      gtk_tree_view_column_set_sort_column_id(column, col);
      gtk_tree_view_append_column(GTK_TREE_VIEW(trust_tree), column);
   }
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_container_add(GTK_CONTAINER(scroll), trust_tree);
   gtk_box_pack_start(GTK_BOX(page), scroll, TRUE, TRUE, 0);
   g_signal_connect(refresh, "clicked", G_CALLBACK(trust_refresh_click), NULL);
   g_signal_connect(trust_remove, "clicked", G_CALLBACK(trust_action), NULL);
   g_signal_connect(trust_disconnect, "clicked", G_CALLBACK(trust_action), NULL);
   g_signal_connect(trust_restore, "clicked", G_CALLBACK(trust_action), NULL);
   g_signal_connect(trust_revoke, "clicked", G_CALLBACK(trust_action), NULL);
   g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(trust_tree)), "changed", G_CALLBACK(trust_selection_changed), NULL);
   return page;
}
