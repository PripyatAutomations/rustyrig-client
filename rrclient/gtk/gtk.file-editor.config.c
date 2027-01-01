/* SPDX-License-Identifier: GPL-2.0-only
 * Configuration setting validation, editing, sorting and filtering. */
#define __RRCLI 1
#include "gtk.file-editor.config.h"
#include "gtk.profile.h"
#include <rrclient/audio.h>
#include <rrclient/config.layers.h>
#include <rrclient/api.keys.h>
#include <rrclient/connman.h>
#include "gtk.admin.command.h"
#include <librustyaxe/event-bus.h>
#include <librustyaxe/core.h>
#include <librustyaxe/config.h>
#include <gtk/gtk.h>
#include <glib.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>

extern defconfig_t defcfg[];

typedef struct cfg_editor_binding {
   const char *key;
   defconfig_type_t type;
   GtkWidget *widget;
} cfg_editor_binding_t;

static bool cfg_editor_numeric_candidate(GtkEditable *editable, const char *insert, gint position, gint selection_start, gint selection_end,
                                         defconfig_type_t type) {
   const char *current = gtk_entry_get_text(GTK_ENTRY(editable));
   size_t current_len = strlen(current);
   size_t insert_len = strlen(insert);
   size_t prefix_len = (size_t)(selection_start < 0 ? position : selection_start);
   size_t suffix_start = (size_t)(selection_end < 0 ? position : selection_end);

   if (prefix_len > current_len) {
      prefix_len = current_len;
   }

   if (suffix_start > current_len) {
      suffix_start = current_len;
   }

   if (suffix_start < prefix_len) {
      suffix_start = prefix_len;
   }

   char *candidate = calloc(1, prefix_len + insert_len + (current_len - suffix_start) + 1);

   if (!candidate) {
      return false;
   }
   memcpy(candidate, current, prefix_len);
   memcpy(candidate + prefix_len, insert, insert_len);
   memcpy(candidate + prefix_len + insert_len, current + suffix_start, current_len - suffix_start);

   bool valid = true;
   unsigned dots = 0;

   for (size_t i = 0; candidate[i]; i++) {
      if (candidate[i] >= '0' && candidate[i] <= '9') {
         continue;
      }

      if (candidate[i] == '-' && type != DEFCONFIG_UINT && i == 0) {
         continue;
      }

      if (candidate[i] == '.' && type == DEFCONFIG_FLOAT && dots++ == 0) {
         continue;
      }
      valid = false;
      break;
   }

   free(candidate);

   return valid;
}

static void cfg_editor_numeric_insert(GtkEditable *editable, gchar *insert, gint length, gint *position, gpointer user_data) {
   (void)length;
   cfg_editor_binding_t *binding = (cfg_editor_binding_t *)user_data;

   if (!binding || !insert || !position) {
      return;
   }
   gint selection_start = -1, selection_end = -1;
   gtk_editable_get_selection_bounds(editable, &selection_start, &selection_end);

   if (!cfg_editor_numeric_candidate(editable, insert, *position, selection_start, selection_end, binding->type)) {
      g_signal_stop_emission_by_name(editable, "insert-text");
   }
}

static void cfg_editor_changed(GtkWidget *widget, gpointer user_data) {
   cfg_editor_binding_t *binding = (cfg_editor_binding_t *)user_data;

   if (!binding || !binding->key) {
      return;
   }
   if (GTK_IS_RADIO_BUTTON(widget) && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget))) return;
   char value[512] = "";

   switch (binding->type) {
      case DEFCONFIG_BOOL: {
         if (!strcmp(binding->key, "audio.hear-own-transmissions")) {
            snprintf(value, sizeof(value), "%s",
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)) ?
                     "true" : "false");
         } else {
            snprintf(value, sizeof(value), "%s",
                     GTK_IS_RADIO_BUTTON(widget) ?
                     gtk_button_get_label(GTK_BUTTON(widget)) :
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)) ?
                     "true" : "false");
         }
         break;
      }
      case DEFCONFIG_INT:
      case DEFCONFIG_UINT:
      case DEFCONFIG_FLOAT: {
         snprintf(value, sizeof(value), "%s", gtk_entry_get_text(GTK_ENTRY(widget)));
         break;
      }
      default: {
         if (GTK_IS_RADIO_BUTTON(widget) &&
             !strcmp(binding->key,"units.temperature")) {
            snprintf(value,sizeof(value),"%s",
               g_object_get_data(G_OBJECT(widget),"rr-temperature-unit") ?
               (const char *)g_object_get_data(G_OBJECT(widget),"rr-temperature-unit") :
               "fahrenheit");
         } else if (GTK_IS_COMBO_BOX_TEXT(widget)) {
            const char *text = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(widget));
            snprintf(value, sizeof(value), "%s", text ? text : "");
            g_free((gpointer)text);
         } else {
            snprintf(value, sizeof(value), "%s", gtk_entry_get_text(GTK_ENTRY(widget)));
         }
         break;
      }
   }

   if (!cfg_set_value(binding->key, value)) {
      Log(LOG_WARN, "gtk.config", "Rejected value for %s", binding->key);
   } else {
      rrclient_config_mark_dirty();
      if (!strcmp(binding->key, "audio.hear-own-transmissions")) {
         /* The GTK editor changes persisted preferences; the audio
          * executor applies the resulting graph gate in the core domain. */
         const uint8_t opt_out = !strcmp(value, "false") ? 1u : 0u;
         rr_event_message_t notice = {
            .name = RRCLIENT_AUDIO_TALKBACK_PREFERENCE,
            .payload = &opt_out,
            .length = sizeof(opt_out)
         };
         event_emit_message(&notice);
      }
      if (g_str_has_prefix(binding->key, "profiling.gtk.")) {
         rr_gtk_profile_stop();
         rr_gtk_profile_start();
      }
   }
}

static GtkWidget *cfg_editor_widget(const defconfig_t *def, const char *value, cfg_editor_binding_t **binding_out) {
   GtkWidget *widget = NULL;

   if (def->type == DEFCONFIG_BOOL &&
       !strcmp(def->key, "audio.hear-own-transmissions")) {
      widget = gtk_check_button_new_with_label("Hear my own transmissions");
      const bool hear = value &&
         (!strcasecmp(value, "true") || !strcasecmp(value, "yes") ||
          !strcmp(value, "1"));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), hear);
      gtk_widget_set_tooltip_text(widget,
         "On (default): listen to your own transmitted audio. Off: mute "
         "only this rig's local monitor during server-confirmed PTT. "
         "Modems, decoders, recorders, waterfalls and other operators "
         "still receive their explicitly wired audio.");
   } else if (def->type == DEFCONFIG_BOOL && !strcmp(def->key, "media.direct.prefer")) {
      widget = gtk_check_button_new_with_label("Prefer direct RTP audio");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), value && (!strcasecmp(value, "true") || !strcasecmp(value, "yes") || !strcmp(value, "1")));
   } else if (def->type == DEFCONFIG_BOOL) {
      GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      GtkWidget *on = gtk_radio_button_new_with_label(NULL, "true");
      GtkWidget *off = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(on), "false");
      bool enabled = value && (!strcasecmp(value, "true") || !strcasecmp(value, "yes") || !strcmp(value, "1"));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enabled ? on : off), TRUE);
      gtk_box_pack_start(GTK_BOX(box), on, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(box), off, FALSE, FALSE, 0);
      widget = box;
   } else if (def->type == DEFCONFIG_ENUM &&
              !strcmp(def->key,"units.temperature")) {
      GtkWidget *box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
      GtkWidget *c=gtk_radio_button_new_with_label(NULL,"Celsius (°C)");
      GtkWidget *f=gtk_radio_button_new_with_label_from_widget(
         GTK_RADIO_BUTTON(c),"Fahrenheit (°F)");
      g_object_set_data(G_OBJECT(c),"rr-temperature-unit",(gpointer)"celsius");
      g_object_set_data(G_OBJECT(f),"rr-temperature-unit",(gpointer)"fahrenheit");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(value &&
         (!strcasecmp(value,"celsius") || !strcasecmp(value,"c"))?c:f),TRUE);
      gtk_box_pack_start(GTK_BOX(box),c,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(box),f,FALSE,FALSE,0);
      widget=box;
   } else if (def->type == DEFCONFIG_ENUM && def->choices && *def->choices) {
      widget = gtk_combo_box_text_new();
      char *choices = strdup(def->choices), *save = NULL;
      int active = 0, selected = -1;

      for (char *p = strtok_r(choices, "|", &save); p; p = strtok_r(NULL, "|", &save), active++) {
         gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(widget), p);

         if (value && !strcasecmp(p, value)) {
            selected = active;
         }
      }

      free(choices);
      gtk_combo_box_set_active(GTK_COMBO_BOX(widget), selected >= 0 ? selected : 0);
   } else {
      widget = gtk_entry_new();
      gtk_entry_set_text(GTK_ENTRY(widget), value ? value : "");
      gtk_entry_set_visibility(GTK_ENTRY(widget), def->type != DEFCONFIG_PASSWORD);
      g_signal_connect(widget, "changed", G_CALLBACK(cfg_editor_changed), NULL);
   }

   if (!widget) {
      return NULL;
   }
   cfg_editor_binding_t *binding = calloc(1, sizeof(*binding));

   if (!binding) {
      gtk_widget_destroy(widget);

      return NULL;
   }
   binding->key = def->key;
   binding->type = def->type;
   binding->widget = widget;
   g_object_set_data_full(G_OBJECT(widget), "rr-cfg-binding", binding, free);

   if (GTK_IS_CHECK_BUTTON(widget)) {
      g_signal_connect(widget, "toggled", G_CALLBACK(cfg_editor_changed), binding);
   } else if (def->type == DEFCONFIG_BOOL ||
              (def->type == DEFCONFIG_ENUM &&
               !strcmp(def->key,"units.temperature"))) {
      GList *children = gtk_container_get_children(GTK_CONTAINER(widget));

      for (GList *it = children; it; it = it->next) {
         g_signal_connect(it->data, "toggled", G_CALLBACK(cfg_editor_changed), binding);
      }

      g_list_free(children);
   } else if (def->type == DEFCONFIG_ENUM && def->choices && *def->choices) {
      g_signal_connect(widget, "changed", G_CALLBACK(cfg_editor_changed), binding);
   } else {
      if (def->type == DEFCONFIG_INT || def->type == DEFCONFIG_UINT || def->type == DEFCONFIG_FLOAT) {
         g_signal_connect(widget, "insert-text", G_CALLBACK(cfg_editor_numeric_insert), binding);
      }
      g_signal_connect(widget, "changed", G_CALLBACK(cfg_editor_changed), binding);
   }

   if (binding_out) {
      *binding_out = binding;
   }

   return widget;
}

static int cfg_editor_defconfig_compare(const void *left, const void *right) {
   const defconfig_t *a = *(const defconfig_t *const *)left;
   const defconfig_t *b = *(const defconfig_t *const *)right;
   bool a_section = strchr(a->key, ':') != NULL;
   bool b_section = strchr(b->key, ':') != NULL;

   if (a_section != b_section) {
      return a_section ? 1 : -1;
   }

   return strcmp(a->key, b->key);
}

/* Native GtkListBox filtering/sorting keeps editor widgets in their rows. Cached casefolded text avoids repeatedly converting hundreds of keys. */
typedef struct {
   GtkWidget *list;
   char *query;
   char mode;
   guint pending;
} cfg_list_state_t;
/* The Config editor uses GtkListBoxRow, not cell renderers. Style the visible rows after each filter or sort so the stripes stay alternating. */
static void cfg_list_stripe(GtkListBox *list) {
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
   guint index = 0;

   for (GList *l = rows; l; l = l->next) {
      GtkWidget *row = l->data;
      GtkStyleContext *style = gtk_widget_get_style_context(row);
      gtk_style_context_remove_class(style, "rr-zebra-odd");

      if (gtk_widget_get_child_visible(row) && (index++ & 1)) {
         gtk_style_context_add_class(style, "rr-zebra-odd");
      }
   }

   g_list_free(rows);
}

static void cfg_list_apply_stripe(GtkListBox *list) {
   gtk_widget_queue_draw(GTK_WIDGET(list));
   cfg_list_stripe(list);
}

static int cfg_sort_column = 0;
static gboolean cfg_sort_descending = FALSE;
static gboolean cfg_list_filter(GtkListBoxRow *row, gpointer data) {
   cfg_list_state_t *state = data;

   if (!state->query || !*state->query) {
      return TRUE;
   }
   const char *key = g_object_get_data(G_OBJECT(row), "cfg-key-fold");
   const char *help = g_object_get_data(G_OBJECT(row), "cfg-help-fold");

   if (state->mode == '^') {
      return key && g_str_has_prefix(key, state->query);
   }

   return (key && strstr(key, state->query)) || (state->mode != '=' && help && strstr(help, state->query));
}

static gint cfg_list_compare(GtkListBoxRow *left, GtkListBoxRow *right, gpointer unused) {
   (void)unused;
   const defconfig_t *a = g_object_get_data(G_OBJECT(left), "rr-cfg-definition");
   const defconfig_t *b = g_object_get_data(G_OBJECT(right), "rr-cfg-definition");

   if (!a || !b) {
      return 0;
   }
   const char *av = cfg_sort_column == 2 ? (a->help ? a->help : "") : cfg_sort_column == 1 ? cfg_get(a->key) : a->key;
   const char *bv = cfg_sort_column == 2 ? (b->help ? b->help : "") : cfg_sort_column == 1 ? cfg_get(b->key) : b->key;
   gint cmp = g_utf8_collate(av ? av : "", bv ? bv : "");

   if (!cmp) {
      cmp = g_strcmp0(a->key, b->key);
   }

   return cfg_sort_descending ? -cmp : cmp;
}

static void cfg_list_sort_clicked(GtkButton *button, gpointer list) {
   int column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "cfg-sort-column"));

   if (column == cfg_sort_column) {
      cfg_sort_descending = !cfg_sort_descending;
   } else {
      cfg_sort_column = column;
      cfg_sort_descending = FALSE;
   }
   gtk_list_box_invalidate_sort(GTK_LIST_BOX(list));
   cfg_list_apply_stripe(GTK_LIST_BOX(list));
}

static gboolean cfg_list_filter_deferred(gpointer data) {
   cfg_list_state_t *state = data;
   state->pending = 0;
   gtk_list_box_invalidate_filter(GTK_LIST_BOX(state->list));
   cfg_list_apply_stripe(GTK_LIST_BOX(state->list));

   return G_SOURCE_REMOVE;
}

static void cfg_list_state_free(gpointer data) {
   cfg_list_state_t *state = data;

   if (state->pending) {
      g_source_remove(state->pending);
   }
   g_free(state->query);
   g_free(state);
}

static void cfg_editor_filter_changed(GtkEditable *search, gpointer user_data) {
   cfg_list_state_t *state = user_data;
   const char *query = gtk_entry_get_text(GTK_ENTRY(search));
   state->mode = (*query == '=' || *query == '^') ? *query++ : '\0';
   g_free(state->query);
   state->query = g_utf8_casefold(query, -1);

   if (state->pending) {
      g_source_remove(state->pending);
   }
   state->pending = g_timeout_add(100, cfg_list_filter_deferred, state);
}

/* These remain live configuration keys, but their values must be edited as
 * one device/graph selection in Audio Device Setup. Showing them independently
 * in Settings invites contradictory primary/secondary selections and bypasses
 * live device reconciliation. Keep custom-pipeline mode visible separately. */
static gboolean cfg_audio_managed_by_setup(const char *key) {
   static const char *const managed[] = {"audio.capture-device",   "audio.capture-devices", "audio.playback-device",
                                         "audio.playback-devices", "audio.capture-rate",    "audio.playback-rate"};
   for (guint i = 0; i < G_N_ELEMENTS(managed); i++) {
      if (!g_strcmp0(key, managed[i])) {
         return TRUE;
      }
   }
   return FALSE;
}

GtkWidget *rrclient_cfg_editor_panel(GtkWidget **list_out) {
   GtkWidget *container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(header), 3);
   const char *headings[] = {"Setting", "Value", "Description"};
   GtkWidget *list = gtk_list_box_new();
   *list_out = list;
   gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
   GtkCssProvider *stripe = gtk_css_provider_new();
   gtk_css_provider_load_from_data(stripe, "listbox row.rr-zebra-odd { background-color: alpha(currentColor, 0.085); }", -1, NULL);
   gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(list), GTK_STYLE_PROVIDER(stripe), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(stripe);
   gtk_list_box_set_sort_func(GTK_LIST_BOX(list), cfg_list_compare, NULL, NULL);
   cfg_list_state_t *state = g_new0(cfg_list_state_t, 1);
   state->list = list;
   g_object_set_data_full(G_OBJECT(container), "cfg-list-state", state, cfg_list_state_free);
   gtk_list_box_set_filter_func(GTK_LIST_BOX(list), cfg_list_filter, state, NULL);

   for (int col = 0; col < 3; col++) {
      GtkWidget *button = gtk_button_new_with_label(headings[col]);
      g_object_set_data(G_OBJECT(button), "cfg-sort-column", GINT_TO_POINTER(col));

      if (col == 0) {
         gtk_widget_set_size_request(button, 155, -1);
      } else if (col == 1) {
         gtk_widget_set_size_request(button, 175, -1);
      } else {
         gtk_widget_set_hexpand(button, TRUE);
      }
      g_signal_connect(button, "clicked", G_CALLBACK(cfg_list_sort_clicked), list);
      gtk_box_pack_start(GTK_BOX(header), button, col == 2, col == 2, 0);
   }

   gtk_box_pack_start(GTK_BOX(container), header, FALSE, FALSE, 0);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_container_add(GTK_CONTAINER(scroll), list);
   gtk_box_pack_start(GTK_BOX(container), scroll, TRUE, TRUE, 0);

   for (size_t i = 0; defcfg[i].key; i++) {
      const defconfig_t *def = &defcfg[i];

      /* Pipeline definitions are managed exclusively by Edit Pipelines. */
      if (g_str_has_prefix(def->key, "pipeline:") ||
          cfg_audio_managed_by_setup(def->key) ||
          !strcmp(def->key, "audio.mute-talkback")) {
         continue;
      }
      const char *value = cfg_get(def->key);
      cfg_editor_binding_t *binding = NULL;
      GtkWidget *editor = cfg_editor_widget(def, value ? value : def->val, &binding);

      if (!editor) {
         continue;
      }
      GtkWidget *row = gtk_list_box_row_new();
      GtkWidget *cells = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_container_set_border_width(GTK_CONTAINER(cells), 3);
      GtkWidget *label = gtk_label_new(def->key);
      gtk_label_set_xalign(GTK_LABEL(label), 0);
      gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
      gtk_widget_set_size_request(label, 155, -1);
      gtk_widget_set_hexpand(label, FALSE);
      gtk_widget_set_tooltip_text(label, def->help && *def->help ? def->help : def->key);
      gtk_box_pack_start(GTK_BOX(cells), label, FALSE, FALSE, 0);
      gtk_widget_set_size_request(editor, 175, -1);
      gtk_widget_set_hexpand(editor, FALSE);
      gtk_box_pack_start(GTK_BOX(cells), editor, FALSE, FALSE, 0);
      GtkWidget *help = gtk_label_new(def->help ? def->help : "");
      gtk_label_set_xalign(GTK_LABEL(help), 0);
      gtk_label_set_ellipsize(GTK_LABEL(help), PANGO_ELLIPSIZE_END);
      gtk_widget_set_tooltip_text(help, def->help ? def->help : "");
      gtk_widget_set_hexpand(help, TRUE);
      gtk_box_pack_start(GTK_BOX(cells), help, TRUE, TRUE, 0);
      gtk_container_add(GTK_CONTAINER(row), cells);
      g_object_set_data(G_OBJECT(row), "rr-cfg-definition", (gpointer)def);
      g_object_set_data_full(G_OBJECT(row), "cfg-key-fold", g_utf8_casefold(def->key, -1), g_free);
      g_object_set_data_full(G_OBJECT(row), "cfg-help-fold", g_utf8_casefold(def->help ? def->help : "", -1), g_free);
      gtk_container_add(GTK_CONTAINER(list), row);
   }

   cfg_list_apply_stripe(GTK_LIST_BOX(list));

   return container;
}



/* Keep configuration row state private to this compilation unit. */
GtkWidget *rrclient_cfg_editor_widget(const defconfig_t *definition, const char *value) {
   return cfg_editor_widget(definition, value, NULL);
}

void rrclient_cfg_editor_bind_search(GtkWidget *panel, GtkWidget *search) {
   g_return_if_fail(GTK_IS_WIDGET(panel));
   g_return_if_fail(GTK_IS_EDITABLE(search));
   cfg_list_state_t *state = g_object_get_data(G_OBJECT(panel), "cfg-list-state");
   g_return_if_fail(state != NULL);
   g_signal_connect(search, "changed", G_CALLBACK(cfg_editor_filter_changed), state);
}


/* Central provider credentials manager. The store is deliberately separate
 * from client.db, config overrides, and portable JSON exports. */
typedef struct {
   GtkWidget *dialog,*rows,*custom,*status,*server,*owner;
   GHashTable *remote_ids;
   char profile[128],node[37];
   gboolean remote_ready;
} ApiKeysDialog;
static ApiKeysDialog *active_api_keys;
static void api_keys_message(ApiKeysDialog *,const char *);
static gboolean api_keys_remote(ApiKeysDialog *manager) {
   return gtk_combo_box_get_active_id(GTK_COMBO_BOX(manager->server)) &&
      strcmp(gtk_combo_box_get_active_id(GTK_COMBO_BOX(manager->server)),"local");
}
static gboolean api_keys_target(ApiKeysDialog *manager) {
   const char *profile=gtk_combo_box_get_active_id(GTK_COMBO_BOX(manager->server));
   if(!profile || !*profile || !strcmp(profile,"local"))return FALSE;
   const char *node=gtk_entry_get_text(GTK_ENTRY(manager->owner));
   if(*node && !g_uuid_string_is_valid(node)) {
      api_keys_message(manager,"Target mesh node must be a server UUID.");
      return FALSE;
   }
   g_strlcpy(manager->profile,profile,sizeof(manager->profile));
   g_strlcpy(manager->node,node,sizeof(manager->node));
   return TRUE;
}
static gboolean api_keys_remote_send(ApiKeysDialog *manager,const char *action,
                                      const char *id,const char *value) {
   if(!api_keys_target(manager))return FALSE;
   dict *route=dict_new(),*fields=dict_new();
   if(!route || !fields) {
      dict_free(route);dict_free(fields);return FALSE;
   }
   if(*manager->node)dict_add(route,"mesh.owner",manager->node);
   if(id)dict_add(fields,"id",id);
   if(value)dict_add(fields,"value",value);
   char *payload=dict2json(fields);
   gboolean ok=payload && gtk_admin_command_event(manager->status,
       manager->profile,action,payload,NULL,route);
   free(payload);dict_free(fields);dict_free(route);
   return ok;
}
typedef struct {
   ApiKeysDialog *manager;
   gchar *id;
} ApiKeysRow;

static void api_keys_row_free(gpointer data) {
   ApiKeysRow *row=data;
   if(!row)return;
   g_free(row->id);
   g_free(row);
}
static void api_keys_message(ApiKeysDialog *manager,const char *message) {
   gtk_label_set_text(GTK_LABEL(manager->status),message?message:"");
}
static void api_keys_refresh(ApiKeysDialog *manager);
static void api_keys_edit(GtkButton *button,gpointer user) {
   (void)button;
   ApiKeysRow *row=user;
   ApiKeysDialog *manager=row->manager;
   /* The asynchronous server refresh may rebuild the row while the
    * nested key editor runs. Own the provider identifier independently. */
   gchar *provider=g_strdup(row->id);
   GtkWidget *dlg=gtk_dialog_new_with_buttons("Set API key",
         GTK_WINDOW(manager->dialog),
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   gchar *title=g_strdup_printf("Provider: %s",provider);
   GtkWidget *label=gtk_label_new(title);
   g_free(title);
   gtk_label_set_xalign(GTK_LABEL(label),0.);
   gtk_box_pack_start(GTK_BOX(area),label,FALSE,FALSE,5);
   GtkWidget *entry=gtk_entry_new();
   gtk_entry_set_visibility(GTK_ENTRY(entry),FALSE);
   gtk_entry_set_input_purpose(GTK_ENTRY(entry),GTK_INPUT_PURPOSE_PASSWORD);
   gtk_entry_set_max_length(GTK_ENTRY(entry),8192);
   gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
                                   "Enter replacement key (not displayed)");
   gtk_entry_set_activates_default(GTK_ENTRY(entry),TRUE);
   gtk_box_pack_start(GTK_BOX(area),entry,FALSE,FALSE,5);
   gtk_dialog_set_default_response(GTK_DIALOG(dlg),GTK_RESPONSE_ACCEPT);
   gtk_widget_show_all(dlg);
   if(gtk_dialog_run(GTK_DIALOG(dlg))==GTK_RESPONSE_ACCEPT) {
      const char *value=gtk_entry_get_text(GTK_ENTRY(entry));
      if(value && *value) {
         GError *error=NULL;
         if(api_keys_remote(manager)) {
            if(api_keys_remote_send(manager,"server-api-key-set",provider,value))
               api_keys_message(manager,"Key update sent to selected server.");
            else api_keys_message(manager,"Could not send key to selected server.");
         } else if(rrclient_api_key_set(provider,value,&error)) {
            api_keys_message(manager,"API credential saved in private local store.");
         } else api_keys_message(manager,error?error->message:"Unable to save API key.");
         g_clear_error(&error);
      } else {
         api_keys_message(manager,"Empty key ignored; use Remove to clear a key.");
      }
   }
   gtk_entry_set_text(GTK_ENTRY(entry),"");
   gtk_widget_destroy(dlg);
   g_free(provider);
   api_keys_refresh(manager);
}
static void api_keys_remove(GtkButton *button,gpointer user) {
   (void)button;
   ApiKeysRow *row=user;
   GtkWidget *question=gtk_message_dialog_new(GTK_WINDOW(row->manager->dialog),
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION,GTK_BUTTONS_YES_NO,
        "Remove the saved credential for %s?",row->id);
   gchar *provider=g_strdup(row->id);
   ApiKeysDialog *manager=row->manager;
   gint answer=gtk_dialog_run(GTK_DIALOG(question));
   gtk_widget_destroy(question);
   if(answer!=GTK_RESPONSE_YES) {g_free(provider);return;}
   GError *error=NULL;
   if(api_keys_remote(manager)) {
      if(api_keys_remote_send(manager,"server-api-key-remove",provider,NULL))
         api_keys_message(manager,"Removal sent to selected server.");
      else api_keys_message(row->manager,"Unable to request remote removal.");
   } else if(rrclient_api_key_remove(provider,&error))
      api_keys_message(row->manager,"Credential removed.");
   else api_keys_message(row->manager,error?error->message:"Unable to remove key.");
   g_clear_error(&error);
   g_free(provider);
   api_keys_refresh(manager);
}
static void api_keys_append_row(ApiKeysDialog *manager,const char *id,
                                GHashTable *saved) {
   GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,7);
   ApiKeysRow *info=g_new0(ApiKeysRow,1);
   info->manager=manager;
   info->id=g_strdup(id);
   g_object_set_data_full(G_OBJECT(row),"api-keys-row",info,api_keys_row_free);
   GtkWidget *label=gtk_label_new(id);
   gtk_widget_set_halign(label,GTK_ALIGN_START);
   gtk_widget_set_hexpand(label,TRUE);
   gtk_label_set_xalign(GTK_LABEL(label),0.);
   gtk_label_set_ellipsize(GTK_LABEL(label),PANGO_ELLIPSIZE_END);
   gtk_widget_set_tooltip_text(label,id);
   gtk_box_pack_start(GTK_BOX(row),label,TRUE,TRUE,3);
   gboolean present=g_hash_table_contains(saved,id);
   gboolean known=!api_keys_remote(manager) || manager->remote_ready;
   GtkWidget *state=gtk_label_new(!known?"Unknown":present?"Saved":"Not set");
   gtk_widget_set_size_request(state,70,-1);
   gtk_box_pack_start(GTK_BOX(row),state,FALSE,FALSE,2);
   GtkWidget *edit=gtk_button_new_with_label(present?"Replace…":"Set…");
   g_signal_connect(edit,"clicked",G_CALLBACK(api_keys_edit),info);
   gtk_box_pack_start(GTK_BOX(row),edit,FALSE,FALSE,2);
   GtkWidget *remove=gtk_button_new_with_label("Remove");
   gtk_widget_set_sensitive(remove,present && known);
   g_signal_connect(remove,"clicked",G_CALLBACK(api_keys_remove),info);
   gtk_box_pack_start(GTK_BOX(row),remove,FALSE,FALSE,2);
   gtk_box_pack_start(GTK_BOX(manager->rows),row,FALSE,FALSE,2);
}
static void api_keys_refresh(ApiKeysDialog *manager) {
   GList *children=gtk_container_get_children(GTK_CONTAINER(manager->rows));
   for(GList *p=children;p;p=p->next)gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(children);
   gboolean remote=api_keys_remote(manager);
   gchar **ids=remote?g_new0(gchar*,1):rrclient_api_key_list();
   GHashTable *saved=g_hash_table_new(g_str_hash,g_str_equal);
   if(remote) {
      if(manager->remote_ready && manager->remote_ids) {
         GHashTableIter iter;gpointer key;
         g_hash_table_iter_init(&iter,manager->remote_ids);
         while(g_hash_table_iter_next(&iter,&key,NULL))g_hash_table_add(saved,key);
      }
   } else {
      for(guint i=0;ids[i];i++)g_hash_table_add(saved,ids[i]);
   }
   /* These IDs are suggestions, not a claim that every provider already
    * has a working client integration or that it necessarily requires a key. */
   static const char *const builtins[]={
      "nasa.donki","openweathermap","weatherapi","weatherwise",
      "weatherunderground","openrepeater","lightning.provider",
      "qrz.xml.username","qrz.xml.password",
      "giro.username","giro.password",NULL
   };
   GHashTable *added=g_hash_table_new(g_str_hash,g_str_equal);
   for(guint i=0;builtins[i];i++) {
      api_keys_append_row(manager,builtins[i],saved);
      g_hash_table_add(added,(gpointer)builtins[i]);
   }
   for(guint i=0;ids[i];i++)
      if(rrclient_api_key_valid_id(ids[i]) &&
         !g_hash_table_contains(added,ids[i])) {
         api_keys_append_row(manager,ids[i],saved);
         g_hash_table_add(added,ids[i]);
      }
   g_hash_table_destroy(added);
   g_hash_table_destroy(saved);
   g_strfreev(ids);
   gtk_widget_show_all(manager->rows);
}
static void api_keys_custom_add(GtkButton *button,gpointer user) {
   (void)button;
   ApiKeysDialog *manager=user;
   const char *id=gtk_entry_get_text(GTK_ENTRY(manager->custom));
   if(!rrclient_api_key_valid_id(id)) {
      api_keys_message(manager,
         "Use a provider ID up to 80 characters (letters, digits, . _ -).");
      return;
   }
   /* The value is never stored until explicitly entered in the masked editor. */
   ApiKeysRow temporary={.manager=manager,.id=g_strdup(id)};
   api_keys_edit(NULL,&temporary);
   g_free(temporary.id);
   gtk_entry_set_text(GTK_ENTRY(manager->custom),"");
}
static void api_keys_change(GtkComboBox *combo,gpointer user) {
   (void)combo;
   ApiKeysDialog *m=user;
   m->remote_ready=FALSE;
   m->profile[0]=0;
   m->node[0]=0;
   g_hash_table_remove_all(m->remote_ids);
   api_keys_refresh(m);
   api_keys_message(m,api_keys_remote(m)?
      "Select Refresh to read provider-key status from the chosen server.":
      "Editing local client credentials.");
}
static void api_keys_owner_changed(GtkEditable *entry,gpointer user) {
   (void)entry;
   ApiKeysDialog *m=user;
   m->remote_ready=FALSE;
   m->profile[0]=0;
   m->node[0]=0;
   g_hash_table_remove_all(m->remote_ids);
   api_keys_refresh(m);
   api_keys_message(m,"Refresh to load the selected mesh node's key status.");
}
static void api_keys_fetch(GtkButton *button,gpointer user) {
   (void)button;
   ApiKeysDialog *m=user;
   if(!api_keys_remote(m)) {
      api_keys_refresh(m);
      api_keys_message(m,"Local keys refreshed.");
      return;
   }
   m->remote_ready=FALSE;
   g_hash_table_remove_all(m->remote_ids);
   api_keys_refresh(m);
   if(api_keys_remote_send(m,"server-api-keys-list",NULL,NULL))
      api_keys_message(m,"Requesting provider key status from server...");
   else api_keys_message(m,"Unable to request server API keys.");
}
gboolean rrclient_cfg_api_keys_result(const char *table,const char *action,
                                       dict *row,const char *profile) {
   if(g_strcmp0(table,"server-api-keys"))return FALSE;
   ApiKeysDialog *m=active_api_keys;
   if(!m || !GTK_IS_WIDGET(m->dialog) || !*m->profile ||
      g_strcmp0(profile,m->profile))return TRUE;
   const char *owner=row?dict_get(row,"mesh.reply.owner",""):"";
   const char *target=gtk_entry_get_text(GTK_ENTRY(m->owner));
   if(g_ascii_strcasecmp(target,m->node))return TRUE;
   const char *active=gtk_combo_box_get_active_id(GTK_COMBO_BOX(m->server));
   if(!active || strcmp(active,m->profile))return TRUE;
   if(*m->node ? (!*owner || g_ascii_strcasecmp(owner,m->node)) : *owner)
      return TRUE;
   if(!strcmp(action,"begin")) {
      g_hash_table_remove_all(m->remote_ids);
      m->remote_ready=FALSE;
   } else if(!strcmp(action,"key")) {
      const char *id=row?dict_get(row,"id",""):"";
      if(rrclient_api_key_valid_id(id) && row &&
         dict_get_bool(row,"present",FALSE))
         g_hash_table_add(m->remote_ids,g_strdup(id));
   } else if(!strcmp(action,"end")) {
      m->remote_ready=TRUE;
      api_keys_refresh(m);
      api_keys_message(m,"Server key status loaded. Stored values remain hidden.");
   } else if(!strcmp(action,"result")) {
      const char *id=row?dict_get(row,"id",""):"";
      gboolean ok=row && dict_get_bool(row,"ok",FALSE);
      api_keys_message(m,row?dict_get(row,"message",""):"No server response.");
      if(ok && rrclient_api_key_valid_id(id))api_keys_fetch(NULL,m);
   }
   return TRUE;
}
void rrclient_cfg_api_keys_show(GtkWidget *parent) {
   GtkWindow *window=GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL;
   GtkWidget *dlg=gtk_dialog_new_with_buttons("API Keys",
      window,GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Close",GTK_RESPONSE_CLOSE,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg),560,430);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   gtk_container_set_border_width(GTK_CONTAINER(area),10);
   GtkWidget *intro=gtk_label_new(
      "Manage API keys on this client or a selected server. Values are masked; "
      "saving a key does not enable a provider that is not implemented.");
   gtk_label_set_line_wrap(GTK_LABEL(intro),TRUE);
   gtk_label_set_xalign(GTK_LABEL(intro),0.);
   gtk_box_pack_start(GTK_BOX(area),intro,FALSE,FALSE,5);
   ApiKeysDialog manager={.dialog=dlg};
   manager.remote_ids=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   GtkWidget *target=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   gtk_box_pack_start(GTK_BOX(target),gtk_label_new("Store keys on:"),FALSE,FALSE,0);
   manager.server=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(manager.server),"local","This client");
   for(unsigned i=0;;i++) {
      const char *profile=rrclient_connection_iter(i);
      if(!profile)break;
      rrconn_t *conn=rrclient_connection_find(profile);
      if(conn && conn->is_ws && conn->authenticated)
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(manager.server),profile,profile);
   }
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(manager.server),"local");
   gtk_widget_set_hexpand(manager.server,TRUE);
   gtk_box_pack_start(GTK_BOX(target),manager.server,TRUE,TRUE,0);
   GtkWidget *refresh=gtk_button_new_with_label("Refresh");
   g_signal_connect(refresh,"clicked",G_CALLBACK(api_keys_fetch),&manager);
   gtk_box_pack_start(GTK_BOX(target),refresh,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(area),target,FALSE,FALSE,4);
   GtkWidget *mesh=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   gtk_box_pack_start(GTK_BOX(mesh),gtk_label_new("Mesh node UUID (optional):"),FALSE,FALSE,0);
   manager.owner=gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(manager.owner),"Blank = directly connected server");
   gtk_entry_set_max_length(GTK_ENTRY(manager.owner),36);
   gtk_widget_set_hexpand(manager.owner,TRUE);
   gtk_box_pack_start(GTK_BOX(mesh),manager.owner,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(area),mesh,FALSE,FALSE,2);
   g_signal_connect(manager.server,"changed",G_CALLBACK(api_keys_change),&manager);
   g_signal_connect(manager.owner,"changed",G_CALLBACK(api_keys_owner_changed),&manager);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                  GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll,TRUE);
   manager.rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   gtk_container_add(GTK_CONTAINER(scroll),manager.rows);
   gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,5);
   GtkWidget *add=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   manager.custom=gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(manager.custom),
                                  "Custom provider ID");
   gtk_widget_set_hexpand(manager.custom,TRUE);
   gtk_box_pack_start(GTK_BOX(add),manager.custom,TRUE,TRUE,2);
   GtkWidget *add_button=gtk_button_new_with_label("Add key…");
   gtk_box_pack_start(GTK_BOX(add),add_button,FALSE,FALSE,2);
   g_signal_connect(add_button,"clicked",G_CALLBACK(api_keys_custom_add),&manager);
   gtk_box_pack_start(GTK_BOX(area),add,FALSE,FALSE,4);
   manager.status=gtk_label_new("");
   gtk_label_set_xalign(GTK_LABEL(manager.status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(manager.status),TRUE);
   gtk_box_pack_start(GTK_BOX(area),manager.status,FALSE,FALSE,4);
   GtkWidget *notice=gtk_label_new(
      "Local keys live in the client private credential file; server keys are "
      "stored in the selected server\x27s master database. Values are never displayed.");
   gtk_label_set_line_wrap(GTK_LABEL(notice),TRUE);
   gtk_label_set_xalign(GTK_LABEL(notice),0.);
   gtk_box_pack_start(GTK_BOX(area),notice,FALSE,FALSE,4);
   api_keys_refresh(&manager);
   active_api_keys=&manager;
   gtk_widget_show_all(dlg);
   gtk_dialog_run(GTK_DIALOG(dlg));
   active_api_keys=NULL;
   gtk_widget_destroy(dlg);
   g_hash_table_destroy(manager.remote_ids);
}
