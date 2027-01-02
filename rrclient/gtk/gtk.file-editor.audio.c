/* SPDX-License-Identifier: GPL-2.0-only
 * Local host audio devices and Pulse profile setup, independent of file editing. */
#define __RRCLI 1
#include "gtk.file-editor.audio.h"
#include "gtk.audio-device-groups.h"
#include "gtk.floating-panel.h"
#include <rrclient/gtk.status-log.h>
#include <rrclient/audio.h>
#include <rrclient/audio.graph-devices.h>
#include <rrclient/database.h>
#include <rrclient/config.layers.h>
#include <librustyrig/audio.route.model.h>
#include <librustyaxe/audio.host.h>
#include <librustyaxe/core.h>
#include <librustyaxe/config.h>
#include <librustyaxe/json.h>
#include <librustyaxe/event-bus.h>
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

extern GtkWidget *main_window;
extern GtkWidget *main_notebook;

/* Native PulseAudio/PipeWire-Pulse device discovery; the lists contain
 * stable PA names, never card indexes which change when devices hotplug. */
typedef struct {
   GtkWidget *capture, *playback, *capture_rate, *capture_channels, *playback_rate, *status;
   rr_event_token_t result_token;
   guint inventory_timer;
   uint64_t inventory_revision;
   gboolean rendering, pending;
} client_audio_setup_t;
typedef struct {
   char *name, *active;
   GPtrArray *profiles; /* pa profile name|description labels, stable names */
} client_audio_card_t;
static void client_audio_card_free(gpointer value) {
   client_audio_card_t *card = value;
   if (!card) {
      return;
   }
   g_free(card->name);
   g_free(card->active);
   if (card->profiles) {
      g_ptr_array_unref(card->profiles);
   }
   g_free(card);
}
typedef struct {
   char *name, *label;
} client_audio_profile_t;
static void client_audio_profile_free(gpointer value) {
   client_audio_profile_t *profile = value;
   if (!profile) {
      return;
   }
   g_free(profile->name);
   g_free(profile->label);
   g_free(profile);
}
typedef struct {
   GtkWidget *capture, *playback;
   GHashTable *cards; /* stable physical card name -> profile metadata */
   const char *saved_capture, *saved_playback;
   gboolean has_input, has_output;
   unsigned pulse_inputs, pulse_outputs, alsa_inputs, alsa_outputs, wasapi_inputs, wasapi_outputs;
} client_audio_scan_t;
static void client_audio_setup_free(gpointer data) {
   client_audio_setup_t *ui = data;
   if (ui && ui->inventory_timer) {
      g_source_remove(ui->inventory_timer);
      ui->inventory_timer = 0;
   }
   if (ui && ui->result_token) {
      event_off_token(ui->result_token);
   }
   g_free(ui);
}
static void client_audio_applied(const rr_event_message_t *message, void *userdata) {
   client_audio_setup_t *ui = userdata;
   if (!ui || !ui->status || !message || !message->payload || message->length != sizeof(rr_audio_devices_result_t)) {
      return;
   }
   const rr_audio_devices_result_t *result = message->payload;
   if (result->applied) {
      ui->pending = FALSE;
      if (rrclient_config_save()) {
         char status[256];
         g_snprintf(status, sizeof(status), "%s. Saved to client.db.", result->status);
         gtk_label_set_text(GTK_LABEL(ui->status), status);
      } else {
         gtk_label_set_text(GTK_LABEL(ui->status), "Audio devices applied, but saving to client.db failed. Use Save Config to retry.");
      }
   } else {
      gtk_label_set_text(GTK_LABEL(ui->status), result->status);
   }
}
static const char *client_audio_rate_value(GtkWidget *combo) {
   const char *rate = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
   return rate ? rate : "auto";
}
static GtkWidget *client_audio_row_check(GtkWidget *row) {
   return g_object_get_data(G_OBJECT(row), "pa-check");
}
static gboolean client_audio_same_device(const char *a, const char *b);
static gboolean client_audio_name_present(GtkWidget *list, const char *name) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   gboolean found = FALSE;
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      if (client_audio_same_device(g_object_get_data(G_OBJECT(check), "pa-name"), name)) {
         found = TRUE;
         break;
      }
   }
   g_list_free(rows);
   return found;
}
/* Existing ALSA picker selections were alsa:<name>; retain those in the UI
 * while new choices use an explicit native endpoint URI regardless of
 * the legacy GStreamer pipeline-mode preference. */
static gboolean client_audio_same_device(const char *a, const char *b) {
   if (!a || !b) return FALSE;
   if (!strcmp(a, b)) return TRUE;
   if (g_str_has_prefix(a, "alsa://") && g_str_has_prefix(b, "alsa:"))
      return !strcmp(a + 7, b + 5);
   if (g_str_has_prefix(b, "alsa://") && g_str_has_prefix(a, "alsa:"))
      return !strcmp(b + 7, a + 5);
   return FALSE;
}
static gboolean client_audio_saved_has(const char *saved, const char *name) {
   if (!saved || !*saved || !name) {
      return FALSE;
   }
   gchar **names = g_strsplit(saved, ";", -1);
   gboolean found = FALSE;
   for (unsigned i = 0; names[i]; i++) {
      if (client_audio_same_device(names[i], name)) {
         found = TRUE;
         break;
      }
   }
   g_strfreev(names);
   return found;
}
static void client_audio_choice_changed(GtkToggleButton *button, gpointer userdata) {
   GtkWidget *list = userdata;
   const char *selected = g_object_get_data(G_OBJECT(button), "pa-name");
   /* Checking System Managed is an explicit fallback choice, but
    * clicking it again must not create a temporary empty selection. */
   if (!g_strcmp0(selected, "none") &&
       !gtk_toggle_button_get_active(button)) {
      gboolean explicit_selected = FALSE;
      GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
      for (GList *it = rows; it; it = it->next) {
         GtkWidget *other = client_audio_row_check(GTK_WIDGET(it->data));
         if (other != GTK_WIDGET(button) &&
             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(other))) {
            explicit_selected = TRUE;
            break;
         }
      }
      g_list_free(rows);
      if (!explicit_selected) {
         g_signal_handlers_block_by_func(button,
                                          G_CALLBACK(client_audio_choice_changed),
                                          list);
         gtk_toggle_button_set_active(button, TRUE);
         g_signal_handlers_unblock_by_func(button,
                                            G_CALLBACK(client_audio_choice_changed),
                                            list);
         return;
      }
   }
   client_audio_setup_t *ui = g_object_get_data(G_OBJECT(list), "rr-audio-setup");
   if (ui && !ui->rendering) {
      ui->pending = TRUE;
      gtk_label_set_text(GTK_LABEL(ui->status),
         "Audio selections pending — click Apply selections to activate and save. "
         "Save Config alone does not apply devices.");
   }
   GList *mode_rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = mode_rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      if (check == GTK_WIDGET(button)) {
         GtkWidget *combo = g_object_get_data(G_OBJECT(it->data), "pa-mode");
         if (combo) {
            gtk_widget_set_sensitive(combo, gtk_toggle_button_get_active(button));
         }
         break;
      }
   }
   g_list_free(mode_rows);
   if (!gtk_toggle_button_get_active(button)) {
      /* System Managed is the fallback, never a user-disable toggle.
       * Unchecking the last explicit device also restores that mode. */
      gboolean any = FALSE;
      GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
      GtkWidget *system = NULL;
      for (GList *it = rows; it; it = it->next) {
         GtkWidget *other = client_audio_row_check(GTK_WIDGET(it->data));
         const char *name = g_object_get_data(G_OBJECT(other), "pa-name");
         if (!g_strcmp0(name, "none")) {
            system = other;
         } else if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(other))) {
            any = TRUE;
         }
      }
      g_list_free(rows);
      if (!any && system) {
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(system), TRUE);
      }
      return;
   }
   gboolean none = !g_strcmp0(selected, "none");
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *other = client_audio_row_check(GTK_WIDGET(it->data));
      const char *name = g_object_get_data(G_OBJECT(other), "pa-name");
      if (other == GTK_WIDGET(button)) {
         continue;
      }
      if (none || !g_strcmp0(name, "none")) {
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(other), FALSE);
      }
   }
   g_list_free(rows);
}
static const char *client_audio_row_group(GtkListBoxRow *row) {
   return g_object_get_data(G_OBJECT(row), "rr-backend");
}
static gint client_audio_row_order(gconstpointer a, gconstpointer b) {
   const guint x = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(a), "rr-inventory-order"));
   const guint y = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "rr-inventory-order"));
   return x < y ? -1 : x > y ? 1 : 0;
}
static gint client_audio_group_sort(GtkListBoxRow *a, GtkListBoxRow *b, gpointer unused) {
   (void)unused;
   int group = rr_audio_group_compare(client_audio_row_group(a), client_audio_row_group(b));
   return group ? group : client_audio_row_order(a, b);
}
static void client_audio_group_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer unused) {
   (void)unused;
   const char *group = client_audio_row_group(row);
   if (before && !g_strcmp0(group, client_audio_row_group(before))) {
      gtk_list_box_row_set_header(row, NULL);
      return;
   }
   GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
   if (before) {
      gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 3);
   }
   GtkWidget *label = gtk_label_new(rr_audio_group_label(group));
   gtk_label_set_xalign(GTK_LABEL(label), 0.);
   gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
   gtk_widget_set_margin_start(label, 6);
   gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 2);
   gtk_widget_show_all(box);
   gtk_list_box_row_set_header(row, box);
}
static void client_audio_add(GtkWidget *list, const char *name, const char *description,
                             const char *backend, const char *saved, gboolean selected) {
   if (!name || !*name || client_audio_name_present(list, name)) {
      return;
   }
   GtkWidget *check = gtk_check_button_new_with_label(description && *description ? description : name);
   GtkWidget *label = gtk_bin_get_child(GTK_BIN(check));
   if (GTK_IS_LABEL(label)) {
      gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
      gtk_label_set_max_width_chars(GTK_LABEL(label), 36);
      gtk_label_set_width_chars(GTK_LABEL(label), 1);
   }
   gtk_widget_set_tooltip_text(check, name);
   g_object_set_data_full(G_OBJECT(check), "pa-name", g_strdup(name), g_free);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), client_audio_saved_has(saved, name) || (!saved && selected));
   GtkWidget *row = gtk_list_box_row_new();
   GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   gtk_widget_set_hexpand(check, TRUE);
   gtk_box_pack_start(GTK_BOX(inner), check, TRUE, TRUE, 0);
   gtk_container_add(GTK_CONTAINER(row), inner);
   g_object_set_data(G_OBJECT(row), "pa-check", check);
   g_object_set_data(G_OBJECT(row), "pa-box", inner);
   g_object_set_data_full(G_OBJECT(row), "rr-backend", g_strdup(backend), g_free);
   guint order = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(list), "rr-next-inventory-order")) + 1u;
   g_object_set_data(G_OBJECT(list), "rr-next-inventory-order", GUINT_TO_POINTER(order));
   g_object_set_data(G_OBJECT(row), "rr-inventory-order", GUINT_TO_POINTER(order));
   gtk_list_box_insert(GTK_LIST_BOX(list), row, -1);
   g_signal_connect(check, "toggled", G_CALLBACK(client_audio_choice_changed), list);
   gtk_widget_show_all(row);
}
static void client_audio_set_checked(GtkWidget *list, const char *name) {
   if (!name) {
      return;
   }
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      if (client_audio_same_device(g_object_get_data(G_OBJECT(check), "pa-name"), name)) {
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), TRUE);
         break;
      }
   }
   g_list_free(rows);
}
static void client_audio_clear(GtkWidget *list) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      gtk_widget_destroy(GTK_WIDGET(it->data));
   }
   g_list_free(rows);
   g_object_set_data(G_OBJECT(list), "rr-next-inventory-order", NULL);
}
static void client_audio_append_choice(GString *selection, const char *name) {
   if (selection->len) {
      g_string_append_c(selection, ';');
   }
   g_string_append(selection, name);
}
static char *client_audio_graph_inventory(gboolean capture);
static gchar *client_audio_collect(GtkWidget *list) {
   GString *selection = g_string_new("");
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   /* Backend grouping is purely visual. Existing checked devices retain
    * their saved DSP order; new ones follow the original inventory order. */
   rows = g_list_sort(rows, client_audio_row_order);
   client_audio_setup_t *ui = g_object_get_data(G_OBJECT(list), "rr-audio-setup");
   char *saved = client_audio_graph_inventory(ui && list == ui->capture);
   gchar **prior = g_strsplit(saved, ";", -1);
   GHashTable *emitted = g_hash_table_new(g_str_hash, g_str_equal);
   for (unsigned i = 0; prior[i]; i++) {
      for (GList *it = rows; it; it = it->next) {
         GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
         const char *name = g_object_get_data(G_OBJECT(check), "pa-name");
         if (name && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)) &&
             client_audio_same_device(prior[i], name) && !g_hash_table_contains(emitted, name)) {
            client_audio_append_choice(selection, name);
            g_hash_table_add(emitted, (gpointer)name);
            break;
         }
      }
   }
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      const char *name = g_object_get_data(G_OBJECT(check), "pa-name");
      if (name && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)) &&
          !g_hash_table_contains(emitted, name)) {
         client_audio_append_choice(selection, name);
         g_hash_table_add(emitted, (gpointer)name);
      }
   }
   g_hash_table_unref(emitted);
   g_strfreev(prior);
   g_free(saved);
   g_list_free(rows);
   return g_string_free(selection, FALSE);
}
static void client_audio_profile_info(const rr_audio_host_profile_t *info, void *userdata) {
   client_audio_scan_t *scan = userdata;
   if (!info || !info->card[0] || !info->name[0]) {
      return;
   }
   client_audio_card_t *card = g_hash_table_lookup(scan->cards, info->card);
   if (!card) {
      card = g_new0(client_audio_card_t, 1);
      card->name = g_strdup(info->card);
      card->active = g_strdup("");
      card->profiles = g_ptr_array_new_with_free_func(client_audio_profile_free);
      g_hash_table_insert(scan->cards, g_strdup(info->card), card);
   }
   if (info->active) {
      g_free(card->active);
      card->active = g_strdup(info->name);
   }
   if (!strcmp(info->name, "off")) {
      return;
   }
   client_audio_profile_t *choice = g_new0(client_audio_profile_t, 1);
   choice->name = g_strdup(info->name);
   choice->label = g_strdup(info->description[0] ? info->description : info->name);
   g_ptr_array_add(card->profiles, choice);
}
static void client_audio_set_card(GtkWidget *list, const char *device, const char *card_name) {
   if (!card_name || !*card_name) {
      return;
   }
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      if (!g_strcmp0(g_object_get_data(G_OBJECT(check), "pa-name"), device)) {
         g_object_set_data_full(G_OBJECT(it->data), "pa-card-name", g_strdup(card_name), g_free);
         break;
      }
   }
   g_list_free(rows);
}
static void client_audio_mode_changed(GtkComboBox *combo, gpointer userdata) {
   client_audio_setup_t *ui = userdata;
   if (ui && !ui->rendering) {
      ui->pending = TRUE;
      gtk_label_set_text(GTK_LABEL(ui->status),
         "Audio card profile pending — click Apply selections to activate and save.");
   }
   const char *card = g_object_get_data(G_OBJECT(combo), "pa-card-name");
   const char *profile = gtk_combo_box_get_active_id(combo);
   if (!ui || !card || !profile) {
      return;
   }
   GtkWidget *lists[] = {ui->capture, ui->playback};
   for (guint i = 0; i < G_N_ELEMENTS(lists); i++) {
      GList *rows = gtk_container_get_children(GTK_CONTAINER(lists[i]));
      for (GList *it = rows; it; it = it->next) {
         GtkWidget *peer = g_object_get_data(G_OBJECT(it->data), "pa-mode");
         if (!peer || peer == GTK_WIDGET(combo) || g_strcmp0(card, g_object_get_data(G_OBJECT(peer), "pa-card-name"))) {
            continue;
         }
         if (g_strcmp0(profile, gtk_combo_box_get_active_id(GTK_COMBO_BOX(peer)))) {
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(peer), profile);
         }
      }
      g_list_free(rows);
   }
}
static void client_audio_install_modes(GtkWidget *list, client_audio_scan_t *scan, client_audio_setup_t *ui) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *row = GTK_WIDGET(it->data);
      GtkWidget *check = client_audio_row_check(row);
      const char *card_name = g_object_get_data(G_OBJECT(row), "pa-card-name");
      client_audio_card_t *card = card_name ? g_hash_table_lookup(scan->cards, card_name) : NULL;
      if (!card || !card->name || !card->profiles->len) {
         continue;
      }
      GtkWidget *combo = gtk_combo_box_text_new();
      for (guint i = 0; i < card->profiles->len; i++) {
         const client_audio_profile_t *profile = g_ptr_array_index(card->profiles, i);
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), profile->name, profile->label);
      }
      char *key = rr_audio_route_card_profile_key(card->name);
      const char *saved = key ? cfg_get(key) : NULL;
      if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), saved && *saved ? saved : card->active)) {
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), card->active);
      }
      g_object_set_data_full(G_OBJECT(combo), "pa-card-name", g_strdup(card->name), g_free);
      g_object_set_data(G_OBJECT(row), "pa-mode", combo);
      gtk_widget_set_tooltip_text(combo, "Pulse card profile; changing one direction may reconfigure "
                                         "the inputs and outputs on the same physical card");
      gtk_widget_set_sensitive(combo, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)));
      GtkWidget *box = g_object_get_data(G_OBJECT(row), "pa-box");
      gtk_box_pack_end(GTK_BOX(box), combo, FALSE, FALSE, 0);
      g_signal_connect(combo, "changed", G_CALLBACK(client_audio_mode_changed), ui);
      gtk_widget_show(combo);
      g_free(key);
   }
   g_list_free(rows);
}
static void client_audio_device_info(const rr_audio_host_device_t *device, void *userdata) {
   client_audio_scan_t *scan = userdata;
   if (!device || !device->name[0] || !device->direction[0]) {
      return;
   }
   bool capture = !strcmp(device->direction, "capture");
   bool playback = !strcmp(device->direction, "playback");
   if (!capture && !playback) {
      return;
   }
   if (!strcmp(device->backend, "pulse")) {
      if (capture) {
         scan->pulse_inputs++;
      } else {
         scan->pulse_outputs++;
      }
   } else if (!strcmp(device->backend, "alsa")) {
      if (capture) {
         scan->alsa_inputs++;
      } else {
         scan->alsa_outputs++;
      }
   } else if (!strcmp(device->backend, "wasapi")) {
      if (capture) scan->wasapi_inputs++;
      else scan->wasapi_outputs++;
   }
   /* Existing Pulse names remain unchanged in saved profiles. ALSA devices
    * carry a prefix to prevent clashing with Pulse device names. */
   char *id = !strcmp(device->backend, "alsa") ? g_strdup_printf("alsa://%s", device->name) :
              !strcmp(device->backend, "wasapi") ? g_strdup_printf("wasapi:%s", device->name) : g_strdup(device->name);
   GtkWidget *list = capture ? scan->capture : scan->playback;
   const char *saved = capture ? scan->saved_capture : scan->saved_playback;
   const char *selected = NULL;
   char *label = rr_audio_device_short_label(device->description, device->name);
   /* Retain full descriptive text and device identity on hover. */
   client_audio_add(list, id, label, device->backend, saved, client_audio_same_device(id, selected));
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *check = client_audio_row_check(GTK_WIDGET(it->data));
      if (client_audio_same_device(g_object_get_data(G_OBJECT(check), "pa-name"), id)) {
         gchar *details = g_strdup_printf("%s\n%s", device->description, id);
         gtk_widget_set_tooltip_text(check, details);
         g_free(details);
         break;
      }
   }
   g_list_free(rows);
   if (device->card[0] && !strcmp(device->backend, "pulse")) {
      client_audio_set_card(list, id, device->card);
   }
   scan->has_input |= capture;
   scan->has_output |= playback;
   g_free(label);
   g_free(id);
}
static void client_audio_keep_missing(GtkWidget *list, const char *saved) {
   if (!saved || !*saved) {
      return;
   }
   gchar **names = g_strsplit(saved, ";", -1);
   for (unsigned i = 0; names[i]; i++) {
      if (!*names[i] || client_audio_name_present(list, names[i])) {
         continue;
      }
      gchar *label = g_strdup_printf("%s (unavailable)", names[i]);
      client_audio_add(list, names[i], label, "unavailable", saved, FALSE);
      g_free(label);
   }
   g_strfreev(names);
}
/* Config edits the same persistent graph device inventory used by
 * routing; the old singular/plural config keys are no longer written. */
static char *client_audio_graph_inventory(gboolean capture) {
   char *document = rrclient_database_setting_get(RR_AUDIO_GRAPH_DEVICES_KEY);
   char *selection = rr_audio_graph_devices_list(document, capture);
   g_free(document);
   return selection;
}
static void client_audio_setup_render(client_audio_setup_t *ui) {
   ui->rendering = TRUE;
   gchar *prior_capture = client_audio_collect(ui->capture);
   gchar *prior_playback = client_audio_collect(ui->playback);
   char *stored_cap = client_audio_graph_inventory(TRUE);
   char *stored_play = client_audio_graph_inventory(FALSE);
   const char *saved_cap = *prior_capture && (ui->pending ||
      strcmp(prior_capture, "none")) ? prior_capture : stored_cap;
   const char *saved_play = *prior_playback && (ui->pending ||
      strcmp(prior_playback, "none")) ? prior_playback : stored_play;
   client_audio_clear(ui->capture);
   client_audio_clear(ui->playback);
   client_audio_add(ui->capture, "none",
      "System Managed (default microphone)",
      "none", saved_cap, FALSE);
   client_audio_add(ui->capture, "src.pink", "Pink noise (src.pink)", "synthetic", saved_cap, FALSE);
   client_audio_add(ui->capture, "src.tone", "600 Hz tone (src.tone)", "synthetic", saved_cap, FALSE);
   client_audio_add(ui->capture, "src.tone660", "660 Hz tone (src.tone660)", "synthetic", saved_cap, FALSE);
   client_audio_add(ui->playback, "none",
      "System Managed (default speaker via PulseAudio/PipeWire)", "none", saved_play, FALSE);
   const bool pulse = rr_audio_host_available("pulse");
   const bool alsa = rr_audio_host_available("alsa");
   const bool wasapi = rr_audio_host_available("wasapi");
   if (wasapi) {
      client_audio_add(ui->capture, "wasapi:default", "Windows default microphone", "wasapi", saved_cap,
                       FALSE);
      client_audio_add(ui->playback, "wasapi:default", "Windows default speaker", "wasapi", saved_play,
                       FALSE);
   }
   client_audio_scan_t scan = {.capture = ui->capture, .playback = ui->playback,
                               .saved_capture = saved_cap, .saved_playback = saved_play};
   scan.cards = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, client_audio_card_free);
   rr_audio_host_inventory_profiles(client_audio_profile_info, &scan);
   rr_audio_host_inventory_foreach(client_audio_device_info, &scan);
   client_audio_keep_missing(ui->capture, saved_cap);
   client_audio_keep_missing(ui->playback, saved_play);
   client_audio_install_modes(ui->capture, &scan, ui);
   client_audio_install_modes(ui->playback, &scan, ui);
   g_hash_table_unref(scan.cards);
   if (!saved_cap || !*saved_cap)
      client_audio_set_checked(ui->capture, "none");
   if (!saved_play || !*saved_play) {
      /* Empty playback selection means Pulse/PipeWire default, not
       * disabled output and not a legacy singular device. */
      client_audio_set_checked(ui->playback, "none");
   }
   const bool coreaudio = rr_audio_host_available("coreaudio");
   if (!pulse && !alsa && !wasapi && !coreaudio && !scan.has_input && !scan.has_output) {
      gtk_label_set_text(GTK_LABEL(ui->status),
         "This client has no audio backend loaded. Check the installed PulseAudio/PipeWire-Pulse, ALSA, Core Audio, or WASAPI module.");
   } else {
      const char *hint = scan.has_input && scan.has_output ?
         "Select devices and click Apply selections." :
         wasapi ?
         "Some devices were not listed. Check Windows Sound settings or try the Windows default device." :
         !scan.has_input && !scan.has_output ?
         "No input or output endpoints listed. Check the sound device and audio service, then refresh." :
         !scan.has_input ?
         "No input endpoints listed. Check the microphone and card input profile, then refresh." :
         "No output endpoints listed. Check the speakers and card output profile, then refresh.";
      char status[512];
      g_snprintf(status, sizeof(status),
                 "Local audio discovery (inputs/outputs): Pulse %u/%u, ALSA %u/%u, WASAPI %u/%u. %s%s",
                 scan.pulse_inputs, scan.pulse_outputs, scan.alsa_inputs, scan.alsa_outputs,
                 scan.wasapi_inputs, scan.wasapi_outputs, hint,
                 pulse && !scan.pulse_inputs && !scan.pulse_outputs ?
                    " Pulse listed no devices; check the audio service with pactl info." : "");
      gtk_label_set_text(GTK_LABEL(ui->status), status);
   }
   g_free(prior_capture);
   g_free(prior_playback);
   g_free(stored_cap);
   g_free(stored_play);
   ui->rendering = FALSE;
   if (ui->pending)
      gtk_label_set_text(GTK_LABEL(ui->status),
         "Audio selections pending — click Apply selections to activate and save.");
}
/* The UI only paints cached results. RustyAxe owns the blocking probes,
 * coalescing and worker lifetime, so device refresh never stalls GTK. */
static gboolean client_audio_inventory_tick(gpointer userdata) {
   client_audio_setup_t *ui = userdata;
   (void)rr_audio_host_inventory_poll();
   if (rr_audio_host_inventory_revision() == ui->inventory_revision) {
      return G_SOURCE_CONTINUE;
   }
   ui->inventory_timer = 0;
   client_audio_setup_render(ui);
   return G_SOURCE_REMOVE;
}
static void client_audio_setup_refresh(GtkButton *button, gpointer userdata) {
   (void)button;
   client_audio_setup_t *ui = userdata;
   if (!ui) {
      return;
   }
   client_audio_setup_render(ui);
   ui->inventory_revision = rr_audio_host_inventory_revision();
   if (!rr_audio_host_inventory_request()) {
      gtk_label_set_text(GTK_LABEL(ui->status), "Audio discovery could not start; inspect audio.device logs.");
      return;
   }
   if (!ui->inventory_timer) {
      ui->inventory_timer = g_timeout_add(100, client_audio_inventory_tick, ui);
   }
   gtk_label_set_text(GTK_LABEL(ui->status), "Scanning this computer for audio input and output devices…");
}
static void client_audio_store_modes(GtkWidget *list) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   for (GList *it = rows; it; it = it->next) {
      GtkWidget *row = GTK_WIDGET(it->data);
      GtkWidget *check = client_audio_row_check(row);
      GtkWidget *combo = g_object_get_data(G_OBJECT(row), "pa-mode");
      if (!combo || !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check))) {
         continue;
      }
      const char *card = g_object_get_data(G_OBJECT(combo), "pa-card-name");
      const char *profile = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
      if (!card || !profile) {
         continue;
      }
      char *key = rr_audio_route_card_profile_key(card);
      if (key) {
         cfg_set_value(key, profile);
         if (rr_audio_host_available("pulse")) {
            rr_audio_host_set_profile("pulse", card, profile);
         }
         g_free(key);
      }
   }
   g_list_free(rows);
}
static void client_audio_setup_apply(GtkButton *button, gpointer userdata) {
   client_audio_setup_t *ui = userdata;
   gchar *captures = client_audio_collect(ui->capture);
   gchar *playbacks = client_audio_collect(ui->playback);
   /* Checked system-default rows are the absence of explicit endpoints. */
   if (!strcmp(captures, "none"))
      captures[0] = 0;
   if (!strcmp(playbacks, "none"))
      playbacks[0] = 0;
   char *document = rr_audio_graph_devices_document(captures, playbacks);
   if (!document || !rrclient_database_setting_set(
          RR_AUDIO_GRAPH_DEVICES_KEY, document)) {
      gtk_label_set_text(GTK_LABEL(ui->status),
                         "Could not save the graph audio-device inventory.");
      g_free(document);
      g_free(captures);
      g_free(playbacks);
      return;
   }
   g_free(document);
   /* Selecting host devices must not silently replace an explicitly
    * configured GStreamer/fwdsp pipeline. Explicit native URIs work
    * independently of the global legacy pipeline preference. */
   cfg_set_value("audio.capture-rate", client_audio_rate_value(ui->capture_rate));
   cfg_set_value("audio.capture-channels",
                 gtk_combo_box_get_active_id(GTK_COMBO_BOX(ui->capture_channels)));
   cfg_set_value("audio.playback-rate", client_audio_rate_value(ui->playback_rate));
   client_audio_store_modes(ui->capture);
   client_audio_store_modes(ui->playback);
   rrclient_config_mark_dirty();
   (void)button;
   Log(LOG_INFO, "gtk.audio-devices",
       "Applying host choices: capture=%s playback=%s; capture-list=%s playback-list=%s",
       *captures ? "selected device blocks" : "Pulse/PipeWire default",
       *playbacks ? "selected device blocks" : "Pulse/PipeWire default",
       captures, playbacks);
   gtk_label_set_text(GTK_LABEL(ui->status), "Applying selected audio endpoints…");
   audio_request_devices_apply();
   g_free(captures);
   g_free(playbacks);
}
static void client_audio_open_pavucontrol(GtkButton *button, gpointer userdata) {
   (void)button;
   client_audio_setup_t *ui = userdata;
   gchar *argv[] = {"pavucontrol", NULL};
   GError *error = NULL;
   if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                      NULL, NULL, NULL, &error)) {
      gtk_label_set_text(GTK_LABEL(ui->status),
         error ? error->message : "Could not launch pavucontrol");
      g_clear_error(&error);
   }
}
GtkWidget *rrclient_audio_setup_panel(void) {
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(page), 12);
   GtkWidget *intro = gtk_label_new(
       "System Managed uses the PulseAudio/PipeWire default input or output; "
       "select specific devices below to override it. "
       "Click Apply selections to save and update Local Routing.");
   gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
   gtk_label_set_xalign(GTK_LABEL(intro), 0);
   gtk_box_pack_start(GTK_BOX(page), intro, FALSE, FALSE, 0);
   client_audio_setup_t *ui = g_new0(client_audio_setup_t, 1);
   g_object_set_data_full(G_OBJECT(page), "rr-audio-setup", ui, client_audio_setup_free);
   GtkWidget *columns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
   gtk_box_pack_start(GTK_BOX(page), columns, TRUE, TRUE, 0);
   GtkWidget *lists[] = {gtk_list_box_new(), gtk_list_box_new()};
   ui->capture = lists[0];
   ui->playback = lists[1];
   g_object_set_data(G_OBJECT(ui->capture), "rr-audio-setup", ui);
   g_object_set_data(G_OBJECT(ui->playback), "rr-audio-setup", ui);
   for (int i = 0; i < 2; i++) {
      GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
      gtk_box_pack_start(GTK_BOX(columns), column, TRUE, TRUE, 0);
      gtk_box_pack_start(GTK_BOX(column), gtk_label_new(i ? "Speakers / outputs" : "Microphones / inputs"), FALSE, FALSE, 0);
      GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
      gtk_widget_set_size_request(scroll, 160, 170);
      gtk_widget_set_vexpand(scroll, TRUE);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
      gtk_list_box_set_sort_func(GTK_LIST_BOX(lists[i]), client_audio_group_sort, NULL, NULL);
      gtk_list_box_set_header_func(GTK_LIST_BOX(lists[i]), client_audio_group_header, NULL, NULL);
      gtk_container_add(GTK_CONTAINER(scroll), lists[i]);
      gtk_box_pack_start(GTK_BOX(column), scroll, TRUE, TRUE, 0);
   }
   GtkWidget *rates_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rates_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(rates_scroll), 1);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(rates_scroll), FALSE);
   GtkWidget *rates = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   gtk_container_add(GTK_CONTAINER(rates_scroll), rates);
   gtk_box_pack_start(GTK_BOX(page), rates_scroll, FALSE, FALSE, 0);
   ui->capture_rate = gtk_combo_box_text_new();
   ui->playback_rate = gtk_combo_box_text_new();
   GtkWidget *rate_widgets[] = {ui->capture_rate, ui->playback_rate};
   const char *rate_keys[] = {"audio.capture-rate", "audio.playback-rate"};
   for (int i = 0; i < 2; i++) {
      gtk_box_pack_start(GTK_BOX(rates), gtk_label_new(i ? "Speaker rate" : "Microphone rate"), FALSE, FALSE, 0);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate_widgets[i]), "auto", "Auto (48 kHz)");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate_widgets[i]), "44100", "44.1 kHz");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate_widgets[i]), "48000", "48 kHz");
      const char *rate = cfg_get(rate_keys[i]);
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(rate_widgets[i]), rate && !strcmp(rate, "44100") ? "44100" : rate && !strcmp(rate, "48000") ? "48000" : "auto");
      gtk_box_pack_start(GTK_BOX(rates), rate_widgets[i], FALSE, FALSE, 0);
   }
   gtk_box_pack_start(GTK_BOX(rates), gtk_label_new("Microphone channels"), FALSE, FALSE, 0);
   ui->capture_channels = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui->capture_channels), "1", "Mono · one source");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui->capture_channels), "2", "Stereo · independent L/R");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(ui->capture_channels),
                               cfg_get_int("audio.capture-channels", 1) == 2 ? "2" : "1");
   gtk_widget_set_tooltip_text(ui->capture_channels,
      "Native microphone capture width. Stereo preserves both hardware "
      "channels as independent L/R pins through the 16 kHz resampler; "
      "mixing only occurs through explicitly selected graph paths.");
   gtk_box_pack_start(GTK_BOX(rates), ui->capture_channels, FALSE, FALSE, 0);
   ui->status = gtk_label_new("");
   rr_gtk_status_watch(ui->status,"gtk.audio-devices",LOG_INFO);
   ui->result_token = event_on_message_domain_token(RRCLIENT_AUDIO_DEVICES_RESULT, client_audio_applied, ui, "gtk");
   gtk_label_set_xalign(GTK_LABEL(ui->status), 0);
   gtk_label_set_line_wrap(GTK_LABEL(ui->status), TRUE);
   gtk_box_pack_start(GTK_BOX(page), ui->status, FALSE, FALSE, 0);
   GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   GtkWidget *refresh = gtk_button_new_with_label("Refresh devices");
   GtkWidget *apply = gtk_button_new_with_label("Apply selections");
   GtkWidget *pulse_control = gtk_button_new_with_label("PulseAudio mixer…");
   gchar *pavucontrol_path = g_find_program_in_path("pavucontrol");
   gtk_widget_set_sensitive(pulse_control, pavucontrol_path != NULL);
   gtk_widget_set_tooltip_text(pulse_control, pavucontrol_path ?
      "Open pavucontrol. Playback and Recording tabs can move RustyRig's "
      "dsp0 streams; Output/Input Devices choose server defaults. These "
      "actions do not modify RustyRig graph wiring." :
      "Install pavucontrol to manage PulseAudio/PipeWire default streams.");
   g_free(pavucontrol_path);
   gtk_box_pack_start(GTK_BOX(buttons), refresh, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(buttons), apply, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(buttons), pulse_control, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(page), buttons, FALSE, FALSE, 0);
   g_signal_connect(refresh, "clicked", G_CALLBACK(client_audio_setup_refresh), ui);
   g_signal_connect(apply, "clicked", G_CALLBACK(client_audio_setup_apply), ui);
   g_signal_connect(pulse_control, "clicked",
                    G_CALLBACK(client_audio_open_pavucontrol), ui);
   client_audio_setup_refresh(NULL, ui);
   return page;
}

/* The Routing device picker belongs inside RustyRig, just like Scripts
 * and the Server Picker. Keep the Config tab's own Audio Devices page
 * separate; each instance owns its device-list event subscription. */
static RRFloatPanel *client_audio_picker;
void gtk_client_audio_setup_open(void) {
   if (client_audio_picker) {
      rr_floating_panel_present(client_audio_picker);
      return;
   }
   GtkWidget *root = main_window ? gtk_bin_get_child(GTK_BIN(main_window)) : NULL;
   if (!GTK_IS_OVERLAY(root) || !GTK_IS_NOTEBOOK(main_notebook)) {
      return;
   }
   client_audio_picker = rr_floating_panel_new(GTK_OVERLAY(root), GTK_NOTEBOOK(main_notebook), "host-audio-devices", "Sound Devices (Pulse / ALSA / WASAPI)");
   if (!client_audio_picker) {
      return;
   }
   rr_floating_panel_set_floating_only(client_audio_picker);
   rr_floating_panel_set_initial_centered(client_audio_picker, TRUE);
   rr_floating_panel_set_resizable(client_audio_picker, TRUE);
   rr_floating_panel_set_closable(client_audio_picker, TRUE);
   rr_floating_panel_set_dimensions(client_audio_picker, 720, 440);
   GtkWidget *page = rrclient_audio_setup_panel();
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(client_audio_picker)), page, TRUE, TRUE, 0);
   gtk_widget_show_all(page);
   rr_floating_panel_present(client_audio_picker);
}

