/* SPDX-License-Identifier: GPL-2.0-only
 * MIDI management on the selected SrvRouting host. All device discovery and
 * alias writes go through authenticated owner-server administration.
 * Catalog rows are a read-only initial hint; server-midi is the live source.
 * No device is opened and no control graph edge is created by this dialog.
 */
#include <librustyrig/midi.h>

typedef struct {
   char id[RR_MIDI_DEVICE_ID_MAX];
   char label[RR_MIDI_DEVICE_NAME_MAX + RR_MIDI_DEVICE_ID_MAX + 12];
} srvmidi_device_t;

typedef struct {
   char alias[32];
   char device[RR_MIDI_DEVICE_ID_MAX];
} srvmidi_binding_t;

static GPtrArray *srvmidi_devices, *srvmidi_bindings;
static GtkComboBoxText *srvmidi_device_picker, *srvmidi_binding_picker;
static GtkWidget *srvmidi_alias_entry, *srvmidi_message;
static char srvmidi_dialog_profile[128], srvmidi_dialog_owner[64];

static void srvmidi_storage(void) {
   if (!srvmidi_devices) {
      srvmidi_devices = g_ptr_array_new_with_free_func(g_free);
   }
   if (!srvmidi_bindings) {
      srvmidi_bindings = g_ptr_array_new_with_free_func(g_free);
   }
}

static gboolean srvmidi_send(const char *operation, const char *argument) {
   if (!*audio_profile || g_strcmp0(audio_profile, selected())) {
      return FALSE;
   }
   return routing_admin_command_event(audio_status, audio_profile,
                                      operation, argument ? argument : "",
                                      NULL, NULL);
}

static void srvmidi_refresh(void) {
   if (!srvmidi_send("midi-list", "")) {
      audio_status_set("Unable to request the selected server's MIDI devices.");
   } else if (srvmidi_message) {
      gtk_label_set_text(GTK_LABEL(srvmidi_message),
         "Refreshing MIDI inputs on the selected server…");
   }
}

static void srvmidi_add_device(const char *id, const char *name) {
   if (!id || !*id || strlen(id) >= RR_MIDI_DEVICE_ID_MAX ||
       !name || strlen(name) >= RR_MIDI_DEVICE_NAME_MAX) {
      return;
   }
   srvmidi_storage();
   for (guint i = 0; i < srvmidi_devices->len; i++) {
      const srvmidi_device_t *other = g_ptr_array_index(srvmidi_devices, i);
      if (!strcmp(other->id, id)) {
         return;
      }
   }
   if (srvmidi_devices->len >= 256) {
      return;
   }
   srvmidi_device_t *record = g_new0(srvmidi_device_t, 1);
   g_strlcpy(record->id, id, sizeof(record->id));
   g_snprintf(record->label, sizeof(record->label),
              "%s — %s", name, id);
   g_ptr_array_add(srvmidi_devices, record);
   if (srvmidi_device_picker) {
      gtk_combo_box_text_append(srvmidi_device_picker, record->id,
                                record->label);
      if (gtk_combo_box_get_active(GTK_COMBO_BOX(srvmidi_device_picker)) < 0) {
         gtk_combo_box_set_active(GTK_COMBO_BOX(srvmidi_device_picker), 0);
      }
   }
}

static void srvmidi_catalog_visit(const char *profile, const char *owner,
                                  const char *device, const char *name,
                                  const char *backend, void *unused) {
   (void)backend;
   (void)unused;
   const char *wanted = routing_mesh_owner();
   if (strcmp(profile, audio_profile) ||
       !wanted || !*wanted || strcmp(owner, wanted)) {
      return;
   }
   srvmidi_add_device(device, name);
}

static void srvmidi_binding_changed(GtkComboBox *picker, gpointer unused) {
   (void)unused;
   const char *alias = gtk_combo_box_get_active_id(picker);
   if (!alias || !srvmidi_alias_entry) {
      return;
   }
   for (guint i = 0; srvmidi_bindings && i < srvmidi_bindings->len; i++) {
      const srvmidi_binding_t *binding =
         g_ptr_array_index(srvmidi_bindings, i);
      if (!strcmp(alias, binding->alias)) {
         gtk_entry_set_text(GTK_ENTRY(srvmidi_alias_entry), binding->alias);
         if (srvmidi_device_picker &&
             !gtk_combo_box_set_active_id(
                 GTK_COMBO_BOX(srvmidi_device_picker), binding->device)) {
            /* Do not silently remap an unplugged input to another device. */
            gtk_combo_box_set_active(GTK_COMBO_BOX(srvmidi_device_picker), -1);
         }
         return;
      }
   }
}

static gboolean srvmidi_result(const char *action, dict *row,
                               const char *profile) {
   if (!profile || strcmp(profile, audio_profile) ||
       strcmp(selected(), audio_profile)) {
      return TRUE;
   }
   const char *owner = routing_mesh_owner();
   if (*srvmidi_dialog_owner &&
       (!owner || strcmp(owner, srvmidi_dialog_owner))) {
      return TRUE;
   }
   if (!strcmp(action, "begin")) {
      srvmidi_storage();
      g_ptr_array_set_size(srvmidi_devices, 0);
      g_ptr_array_set_size(srvmidi_bindings, 0);
      if (srvmidi_device_picker) {
         gtk_combo_box_text_remove_all(srvmidi_device_picker);
      }
      if (srvmidi_binding_picker) {
         gtk_combo_box_text_remove_all(srvmidi_binding_picker);
      }
      if (srvmidi_message) {
         const gboolean available = dict_get_bool(row, "available", FALSE);
         gtk_label_set_text(GTK_LABEL(srvmidi_message), available ?
            "Choose a connected server MIDI input and give it a stable name." :
            dict_get(row, "message",
               "Optional MIDI backend not installed on this server."));
      }
   } else if (!strcmp(action, "device")) {
      srvmidi_add_device(dict_get(row, "id", ""),
                         dict_get(row, "name", ""));
   } else if (!strcmp(action, "binding")) {
      const char *alias = dict_get(row, "alias", "");
      const char *device = dict_get(row, "device", "");
      if (*alias && strlen(alias) < 32 &&
          *device && strlen(device) < RR_MIDI_DEVICE_ID_MAX) {
         srvmidi_binding_t *binding = g_new0(srvmidi_binding_t, 1);
         g_strlcpy(binding->alias, alias, sizeof(binding->alias));
         g_strlcpy(binding->device, device, sizeof(binding->device));
         srvmidi_storage();
         g_ptr_array_add(srvmidi_bindings, binding);
         if (srvmidi_binding_picker) {
            gtk_combo_box_text_append(srvmidi_binding_picker,
                                      binding->alias, binding->alias);
         }
      }
   } else if (!strcmp(action, "end")) {
      if (srvmidi_message) {
         char message[192];
         g_snprintf(message, sizeof(message),
            "%u connected MIDI input%s on this server. "
            "Aliases are persisted; MIDI graph execution is not enabled yet.",
            srvmidi_devices ? srvmidi_devices->len : 0u,
            srvmidi_devices && srvmidi_devices->len == 1 ? "" : "s");
         gtk_label_set_text(GTK_LABEL(srvmidi_message), message);
      }
   } else if (!strcmp(action, "changed")) {
      srvmidi_refresh();
      audio_status_set("Server MIDI device mapping saved. MIDI graph pins "
                       "will become available when the adapter is enabled.");
   } else if (!strcmp(action, "error")) {
      const char *message = dict_get(row, "message",
                                     "Server rejected MIDI configuration.");
      if (srvmidi_message) {
         gtk_label_set_text(GTK_LABEL(srvmidi_message), message);
      }
      audio_status_set(message);
   }
   return TRUE;
}

static gboolean srvmidi_name_valid(const char *name) {
   if (!name || !g_ascii_isalpha(*name) || strlen(name) > 24) {
      return FALSE;
   }
   for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_') {
         return FALSE;
      }
   }
   return TRUE;
}

static void srvmidi_dialog(GtkMenuItem *item, gpointer unused) {
   (void)item;
   (void)unused;
   if (!*audio_profile || strcmp(audio_profile, selected())) {
      return;
   }
   srvmidi_storage();
   g_strlcpy(srvmidi_dialog_profile, audio_profile,
             sizeof(srvmidi_dialog_profile));
   g_strlcpy(srvmidi_dialog_owner, routing_mesh_owner(),
             sizeof(srvmidi_dialog_owner));

   GtkWidget *dialog = gtk_dialog_new_with_buttons(
      "Server MIDI Controller", NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel", GTK_RESPONSE_CANCEL,
      "_Refresh", GTK_RESPONSE_APPLY,
      "_Remove mapping", GTK_RESPONSE_REJECT,
      "_Save mapping", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *grid = gtk_grid_new();
   gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
   gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
                      grid, TRUE, TRUE, 0);
   srvmidi_binding_picker = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
   srvmidi_device_picker = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
   srvmidi_alias_entry = gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(srvmidi_alias_entry),
                                  "desk or keys");
   const char *captions[] = {
      "Existing mapping", "Server MIDI input", "Controller name"
   };
   GtkWidget *fields[] = {
      GTK_WIDGET(srvmidi_binding_picker),
      GTK_WIDGET(srvmidi_device_picker), srvmidi_alias_entry
   };
   for (unsigned i = 0; i < G_N_ELEMENTS(fields); i++) {
      GtkWidget *label = gtk_label_new(captions[i]);
      gtk_widget_set_halign(label, GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid), label, 0, (gint)i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), fields[i], 1, (gint)i, 1, 1);
   }
   g_signal_connect(srvmidi_binding_picker, "changed",
                    G_CALLBACK(srvmidi_binding_changed), NULL);
   srvmidi_message = gtk_label_new(
      "The device belongs to this server, not the PC running rrclient.");
   gtk_label_set_line_wrap(GTK_LABEL(srvmidi_message), TRUE);
   gtk_grid_attach(GTK_GRID(grid), srvmidi_message, 0, 3, 2, 1);
   GtkWidget *note = gtk_label_new(
      "Hardware discovery and controller mappings are managed here. "
      "No device is opened, no control wire is created, and PTT cannot "
      "be authorized by adding a mapping.");
   gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
   gtk_grid_attach(GTK_GRID(grid), note, 0, 4, 2, 1);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));

   /* Catalog is the first view, live admin inventory overrides stale rows. */
   g_ptr_array_set_size(srvmidi_devices, 0);
   gtk_resources_foreach_midi_device(srvmidi_catalog_visit, NULL);
   srvmidi_refresh();
   for (;;) {
      const gint response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),
                                                  audio_canvas);
      if (response == GTK_RESPONSE_APPLY) {
         srvmidi_refresh();
         continue;
      }
      const char *alias = gtk_entry_get_text(GTK_ENTRY(srvmidi_alias_entry));
      if (response == GTK_RESPONSE_ACCEPT) {
         const char *device = gtk_combo_box_get_active_id(
            GTK_COMBO_BOX(srvmidi_device_picker));
         if (!srvmidi_name_valid(alias) || !device) {
            gtk_label_set_text(GTK_LABEL(srvmidi_message),
               "Choose a connected MIDI input and enter a valid "
               "1–24 character name, starting with a letter.");
            continue;
         }
         dict *argument = dict_new();
         dict_add(argument, "alias", alias);
         dict_add(argument, "device", device);
         char *json = dict2json(argument);
         if (!srvmidi_send("midi-bind", json)) {
            gtk_label_set_text(GTK_LABEL(srvmidi_message),
               "Unable to submit MIDI mapping to the selected server.");
            free(json);
            dict_free(argument);
            continue;
         }
         free(json);
         dict_free(argument);
      } else if (response == GTK_RESPONSE_REJECT) {
         if (!srvmidi_name_valid(alias)) {
            gtk_label_set_text(GTK_LABEL(srvmidi_message),
               "Select an existing mapping or enter its controller name.");
            continue;
         }
         if (!srvmidi_send("midi-remove", alias)) {
            gtk_label_set_text(GTK_LABEL(srvmidi_message),
               "Unable to submit MIDI mapping removal.");
            continue;
         }
      }
      break;
   }
   srvmidi_binding_picker = srvmidi_device_picker = NULL;
   srvmidi_alias_entry = srvmidi_message = NULL;
   srvmidi_dialog_owner[0] = srvmidi_dialog_profile[0] = 0;
   gtk_widget_destroy(dialog);
}
