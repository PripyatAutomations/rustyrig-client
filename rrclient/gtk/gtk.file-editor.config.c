/* SPDX-License-Identifier: GPL-2.0-only
 * Configuration setting validation, editing, sorting and filtering. */
#define __RRCLI 1
#include "gtk.file-editor.config.h"
#include "gtk.profile.h"
#include <rrclient/audio.h>
#include <rrclient/config.layers.h>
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
         if (!strcmp(binding->key, "audio.mute-talkback")) {
            /* UI says "Hear my own transmissions"; the stored setting
             * retains the inverse historical mute-talkback polarity. */
            snprintf(value, sizeof(value), "%s",
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)) ?
                     "false" : "true");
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
         if (GTK_IS_COMBO_BOX_TEXT(widget)) {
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
      if (!strcmp(binding->key, "audio.mute-talkback")) {
         /* The GTK editor changes persisted preferences; the audio
          * executor applies the resulting graph gate in the core domain. */
         const uint8_t opt_out = !strcmp(value, "true") ? 1u : 0u;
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

   if (def->type == DEFCONFIG_BOOL && !strcmp(def->key, "audio.mute-talkback")) {
      widget = gtk_check_button_new_with_label("Hear my own transmissions");
      const bool opted_out = value &&
         (!strcasecmp(value, "true") || !strcasecmp(value, "yes") ||
          !strcmp(value, "1"));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), !opted_out);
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
   } else if (def->type == DEFCONFIG_BOOL) {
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
      if (g_str_has_prefix(def->key, "pipeline:") || cfg_audio_managed_by_setup(def->key)) {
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
