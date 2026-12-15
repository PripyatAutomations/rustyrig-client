/* SPDX-License-Identifier: GPL-2.0-only
 * Client GTK theme selection and live palette edits. */
#define __RRCLI 1
#include "gtk.file-editor.theme.h"
#include "gtk.map.h"
#include "gtk.window.h"
#include "gtk.audio-routing.h"
#include <rrclient/database.h>
#include <rrclient/config.layers.h>
#include <rrclient/gtk/gtk.core.h>
#include <librustyaxe/core.h>
#include <librustyaxe/config.h>
#include <librustyaxe/json.h>
#include <gtk/gtk.h>
#include <glib.h>
#include <stdlib.h>
#include <string.h>

extern dict *cfg;
extern defconfig_t defcfg[];

/* Theme controls edit the active configuration, not a second shadow copy. */
typedef struct theme_field {
   const defconfig_t *definition;
   GtkWidget *value;
} theme_field_t;

static void theme_field_free(gpointer data) {
   g_free(data);
}

static void theme_field_changed(GtkEditable *editable, gpointer data) {
   theme_field_t *field = data;

   if (g_object_get_data(G_OBJECT(editable), "theme-refresh")) {
      return;
   }
   const char *value = gtk_entry_get_text(GTK_ENTRY(editable));

   if (!cfg_set_value(field->definition->key, value)) {
      return;
   }
   if (g_str_has_prefix(field->definition->key, "theme.map.")) {
      rr_gtk_map_theme_refresh();
   }
   if (g_str_has_prefix(field->definition->key, "theme.font.")) {
      gtk_css_apply_cfg();
   }
   if (g_str_has_prefix(field->definition->key, "theme.patchbay.") || g_str_has_prefix(field->definition->key, "theme.rackbay.")) {
      gtk_audio_routing_theme_refresh();
   }
   const char *selected = cfg_get("theme");

   if (selected && *selected && strcmp(selected, "Stock")) {
      char *key = g_strdup_printf("theme:%s.%s", selected, field->definition->key + strlen("theme."));
      dict_add(cfg, key, value);
      rrclient_database_theme_set(selected, field->definition->key + strlen("theme."), value);
      g_free(key);
   }
}

static void theme_field_reset(GtkButton *button, gpointer data) {
   (void)button;
   theme_field_t *field = data;
   gtk_entry_set_text(GTK_ENTRY(field->value),
                      g_str_has_prefix(field->definition->key, "theme.map.") ? "" : (field->definition->val ? field->definition->val : ""));
}

static void theme_field_pick(GtkButton *button, gpointer data) {
   theme_field_t *field = data;
   GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(button));
   GtkWindow *parent = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL;
   if (g_str_has_suffix(field->definition->key, ".label.font") || g_str_has_prefix(field->definition->key, "theme.font.")) {
      GtkWidget *dialog = gtk_font_chooser_dialog_new("Choose label font", parent);
      const char *current = gtk_entry_get_text(GTK_ENTRY(field->value));
      if (current && *current) {
         gtk_font_chooser_set_font(GTK_FONT_CHOOSER(dialog), current);
      }
      if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
         char *font = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(dialog));
         if (font) {
            gtk_entry_set_text(GTK_ENTRY(field->value), font);
            g_free(font);
         }
      }
      gtk_widget_destroy(dialog);
      return;
   }
   GtkWidget *dialog = gtk_color_chooser_dialog_new("Theme color", parent);

   gboolean map_color = g_str_has_prefix(field->definition->key, "theme.map.") || g_str_has_suffix(field->definition->key, ".label.tape") ||
                        g_str_has_suffix(field->definition->key, ".label.ink");
   if (map_color) {
      GdkRGBA current;
      if (gdk_rgba_parse(&current, gtk_entry_get_text(GTK_ENTRY(field->value)))) {
         gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(dialog), &current);
      }
   }
   /* Map controls use normal CSS hex; IRC fields retain their control prefix. */
   if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
      GdkRGBA chosen;
      gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(dialog), &chosen);
      char encoded[12];
      snprintf(encoded, sizeof(encoded), map_color ? "#%02X%02X%02X" : "\\004%02X%02X%02X", (unsigned)(chosen.red * 255.0 + .5),
               (unsigned)(chosen.green * 255.0 + .5), (unsigned)(chosen.blue * 255.0 + .5));
      gtk_entry_set_text(GTK_ENTRY(field->value), encoded);
   }
   gtk_widget_destroy(dialog);
}

static void theme_selected(GtkComboBox *combo, gpointer data) {
   GtkWidget *list = GTK_WIDGET(data);
   const char *name = gtk_combo_box_get_active_id(combo);

   if (!name || !cfg_set_value("theme", name)) {
      return;
   }
   rrclient_theme_apply();
   gtk_css_apply_cfg();
   rr_gtk_map_theme_refresh();
   gtk_audio_routing_theme_refresh();
   rrclient_config_mark_dirty();
   GList *rows = gtk_container_get_children(GTK_CONTAINER(list));

   for (GList *row = rows; row; row = row->next) {
      theme_field_t *field = g_object_get_data(G_OBJECT(row->data), "theme-field");

      if (!field) {
         continue;
      }
      const char *val = cfg_get(field->definition->key);
      g_object_set_data(G_OBJECT(field->value), "theme-refresh", GINT_TO_POINTER(1));
      gtk_entry_set_text(GTK_ENTRY(field->value), val ? val : "");
      g_object_set_data(G_OBJECT(field->value), "theme-refresh", NULL);
   }

   g_list_free(rows);
}

/* Save the visible active colors under an editable named theme. A changed name creates a new named theme rather than silently deleting the previous one. */
static void theme_save_clicked(GtkButton *button, gpointer user_data) {
   GtkWidget *chooser = GTK_WIDGET(user_data);
   const char *current = gtk_combo_box_get_active_id(GTK_COMBO_BOX(chooser));
   GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(button));
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Save Theme", GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                   "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *entry = gtk_entry_new();
   gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
   gtk_entry_set_text(GTK_ENTRY(entry), current ? current : "Stock");
   gtk_widget_set_margin_start(entry, 12);
   gtk_widget_set_margin_end(entry, 12);
   gtk_widget_set_margin_top(entry, 12);
   gtk_widget_set_margin_bottom(entry, 12);
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
   gtk_widget_show(entry);

   if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
      const char *entered = gtk_entry_get_text(GTK_ENTRY(entry));
      char *name = g_strdup(entered);
      g_strstrip(name);

      if (!*name || !strcmp(name, "Stock") || strchr(name, '.') || strchr(name, ':') || strchr(name, '[') || strchr(name, ']') || strchr(name, '\n') ||
          strchr(name, '\r')) {
         GtkWidget *error = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                                   "Enter a theme name other than Stock, without dots, colons, brackets or line breaks.");
         gtk_dialog_run(GTK_DIALOG(error));
         gtk_widget_destroy(error);
      } else {
         gboolean ok = TRUE;

         for (const defconfig_t *def = defcfg; def->key; ++def) {
            if (!g_str_has_prefix(def->key, "theme.")) {
               continue;
            }
            const char *value = cfg_get(def->key);
            char *key = g_strdup_printf("theme:%s.%s", name, def->key + 6);

            if (dict_add(cfg, key, value ? value : "") != 0 || !rrclient_database_theme_set(name, def->key + 6, value ? value : "")) {
               ok = FALSE;
            }
            g_free(key);
         }

         if (ok) {
            cfg_set_value("theme", name);
            rrclient_config_mark_dirty();
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(chooser), name, name);
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(chooser), name);
         } else {
            GtkWidget *error = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                                      "Unable to save theme to the database.");
            gtk_dialog_run(GTK_DIALOG(error));
            gtk_widget_destroy(error);
         }
      }
      g_free(name);
   }
   gtk_widget_destroy(dialog);
}

/* Only offer themes with a real GTK3 stylesheet. The package may provide
 * themes under its relocatable GTK_DATA_PREFIX, while desktop installs use
 * XDG_DATA_DIRS or ~/.themes. */
static void cfg_gtk_theme_scan_dir(GtkComboBoxText *combo, GHashTable *seen, const char *base) {
   if (!base || !*base) return;
   GDir *dir = g_dir_open(base, 0, NULL);
   if (!dir) return;
   const char *entry;
   while ((entry = g_dir_read_name(dir))) {
      if (!*entry || entry[0] == '.') continue;
      char *css = g_build_filename(base, entry, "gtk-3.0", "gtk.css", NULL);
      if (g_file_test(css, G_FILE_TEST_IS_REGULAR) && g_hash_table_add(seen, g_strdup(entry)))
         gtk_combo_box_text_append(combo, entry, entry);
      g_free(css);
   }
   g_dir_close(dir);
}
static void cfg_gtk_theme_scan_prefix(GtkComboBoxText *combo, GHashTable *seen, const char *prefix) {
   if (!prefix || !*prefix) return;
   char *dir = g_build_filename(prefix, "share", "themes", NULL);
   cfg_gtk_theme_scan_dir(combo, seen, dir);
   g_free(dir);
}
static GtkWidget *cfg_gtk_theme_combo(const char *key) {
   GtkWidget *combo = gtk_combo_box_text_new();
   GtkComboBoxText *choices = GTK_COMBO_BOX_TEXT(combo);
   gtk_combo_box_text_append(choices, "", "Use GTK theme default (no override)");
   GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   /* Adwaita is compiled into many GTK3 runtimes. */
   g_hash_table_add(seen, g_strdup("Adwaita"));
   gtk_combo_box_text_append(choices, "Adwaita", "Adwaita (built-in)");
   cfg_gtk_theme_scan_prefix(choices, seen, g_getenv("GTK_DATA_PREFIX"));
   char *user = g_build_filename(g_get_user_data_dir(), "themes", NULL);
   cfg_gtk_theme_scan_dir(choices, seen, user);
   g_free(user);
   char *legacy = g_build_filename(g_get_home_dir(), ".themes", NULL);
   cfg_gtk_theme_scan_dir(choices, seen, legacy);
   g_free(legacy);
   const gchar *const *dirs = g_get_system_data_dirs();
   for (guint i = 0; dirs && dirs[i]; i++) {
      char *dir = g_build_filename(dirs[i], "themes", NULL);
      cfg_gtk_theme_scan_dir(choices, seen, dir);
      g_free(dir);
   }
   const char *current = cfg_get(key);
   if (current && *current && !g_hash_table_contains(seen, current)) {
      gchar *label = g_strdup_printf("%s (not installed)", current);
      gtk_combo_box_text_append(choices, current, label);
      g_free(label);
   }
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), current && *current ? current : "");
   g_hash_table_destroy(seen);
   g_object_set_data_full(G_OBJECT(combo), "rr-theme-key", g_strdup(key), g_free);
   return combo;
}
static void cfg_gtk_theme_changed(GtkComboBox *combo, gpointer unused) {
   (void)unused;
   const char *key = g_object_get_data(G_OBJECT(combo), "rr-theme-key");
   const char *value = gtk_combo_box_get_active_id(combo);
   if (!key || !value || !cfg_set_value(key, value)) return;
   rrclient_config_mark_dirty();
   rr_gtk_appearance_apply();
}
static void cfg_gtk_appearance_changed(GtkComboBox *combo, gpointer unused) {
   (void)unused;
   const char *value = gtk_combo_box_get_active_id(combo);
   if (!value || !cfg_set_value("ui.gtk.appearance", value)) return;
   rrclient_config_mark_dirty();
   rr_gtk_appearance_apply();
}
static void cfg_gtk_theme_row(GtkWidget *parent, const char *label, GtkWidget *combo) {
   GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   GtkWidget *title = gtk_label_new(label);
   gtk_label_set_xalign(GTK_LABEL(title), 0);
   gtk_widget_set_size_request(title, 145, -1);
   gtk_box_pack_start(GTK_BOX(row), title, FALSE, FALSE, 0);
   gtk_widget_set_hexpand(combo, TRUE);
   gtk_box_pack_start(GTK_BOX(row), combo, TRUE, TRUE, 0);
   gtk_box_pack_start(GTK_BOX(parent), row, FALSE, FALSE, 0);
}

GtkWidget *rrclient_gtk_theme_panel(void) {
   GtkWidget *container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(container), 8);
   GtkWidget *description = gtk_label_new("Live theme settings (stored in the active configuration). Save Config to persist changes.");
   gtk_label_set_xalign(GTK_LABEL(description), 0);
   gtk_box_pack_start(GTK_BOX(container), description, FALSE, FALSE, 0);
   GtkWidget *appearance = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(appearance), "system", "System (follow OS / GTK)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(appearance), "light", "Light");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(appearance), "dark", "Dark");
   const char *appearance_mode = cfg_get("ui.gtk.appearance");
   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(appearance), appearance_mode ? appearance_mode : "system"))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(appearance), "system");
   cfg_gtk_theme_row(container, "Appearance", appearance);
   g_signal_connect(appearance, "changed", G_CALLBACK(cfg_gtk_appearance_changed), NULL);
   GtkWidget *light_theme = cfg_gtk_theme_combo("ui.gtk.theme");
   cfg_gtk_theme_row(container, "Light GTK theme", light_theme);
   g_signal_connect(light_theme, "changed", G_CALLBACK(cfg_gtk_theme_changed), NULL);
   GtkWidget *dark_theme = cfg_gtk_theme_combo("ui.gtk.theme.dark");
   cfg_gtk_theme_row(container, "Dark GTK theme", dark_theme);
   g_signal_connect(dark_theme, "changed", G_CALLBACK(cfg_gtk_theme_changed), NULL);
   GtkWidget *theme_help = gtk_label_new(
      "Only installed GTK3 themes are listed. Clear either override to let GTK choose its own theme.");
   gtk_label_set_xalign(GTK_LABEL(theme_help), 0);
   gtk_label_set_line_wrap(GTK_LABEL(theme_help), TRUE);
   gtk_box_pack_start(GTK_BOX(container), theme_help, FALSE, FALSE, 0);

   GtkWidget *chooser_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   gtk_box_pack_start(GTK_BOX(container), chooser_row, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(chooser_row), gtk_label_new("Theme:"), FALSE, FALSE, 0);
   GtkWidget *chooser = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(chooser), "Stock", "Stock");
   const char *key;
   char *value;
   int index = 0;
   GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   while ((index = dict_enumerate(cfg, index, &key, &value)) >= 0) {
      if (!g_str_has_prefix(key, "theme:")) {
         continue;
      }
      const char *start = key + strlen("theme:");
      const char *dot = strchr(start, '.');

      if (!dot || dot == start) {
         continue;
      }
      char *name = g_strndup(start, dot - start);

      if (g_hash_table_add(seen, name)) {
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(chooser), name, name);
      }
   }
   g_hash_table_destroy(seen);
   const char *selected = cfg_get("theme");

   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(chooser), selected ? selected : "Stock")) {
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(chooser), "Stock");
   }
   gtk_box_pack_start(GTK_BOX(chooser_row), chooser, FALSE, FALSE, 0);
   GtkWidget *save_theme = gtk_button_new_with_label("Save Theme…");
   g_signal_connect(save_theme, "clicked", G_CALLBACK(theme_save_clicked), chooser);
   gtk_box_pack_start(GTK_BOX(chooser_row), save_theme, FALSE, FALSE, 0);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_box_pack_start(GTK_BOX(container), scroll, TRUE, TRUE, 0);
   GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_add(GTK_CONTAINER(scroll), list);
   g_signal_connect(chooser, "changed", G_CALLBACK(theme_selected), list);

   for (const defconfig_t *def = defcfg; def->key; ++def) {
      if (!g_str_has_prefix(def->key, "theme.")) {
         continue;
      }
      theme_field_t *field = g_new0(theme_field_t, 1);
      field->definition = def;
      GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
      if (!strcmp(def->key, "theme.font.ui")) {
         GtkWidget *heading = gtk_label_new("Typography — Interface & Console");
         gtk_label_set_xalign(GTK_LABEL(heading), 0);
         gtk_widget_set_margin_top(heading, 12);
         gtk_box_pack_start(GTK_BOX(list), heading, FALSE, FALSE, 0);
      }
      if (!strcmp(def->key, "theme.patchbay.label.font") || !strcmp(def->key, "theme.rackbay.label.font")) {
         GtkWidget *heading = gtk_label_new(!strcmp(def->key, "theme.patchbay.label.font") ? "PatchBay — Label Maker" : "RackBay — Label Maker");
         gtk_label_set_xalign(GTK_LABEL(heading), 0);
         gtk_widget_set_margin_top(heading, 12);
         gtk_box_pack_start(GTK_BOX(list), heading, FALSE, FALSE, 0);
      }
      if (!strcmp(def->key, "theme.map.light.water") || !strcmp(def->key, "theme.map.dark.water")) {
         gboolean is_dark = strstr(def->key, ".dark.") != NULL;
         GtkWidget *heading = gtk_label_new(is_dark ? "Map Colors — Dark" : "Map Colors — Light");
         gtk_label_set_xalign(GTK_LABEL(heading), 0);
         gtk_widget_set_margin_top(heading, 12);
         gtk_box_pack_start(GTK_BOX(list), heading, FALSE, FALSE, 0);
      }
      gtk_box_pack_start(GTK_BOX(list), row, FALSE, FALSE, 0);
      gboolean is_map = g_str_has_prefix(def->key, "theme.map.");
      const char *caption = def->key;
      char *map_caption = NULL;
      if (is_map) {
         const char *colon = strstr(def->help, ": ");
         map_caption = g_strdup(colon ? colon + 2 : def->key);
         char *suffix = strstr(map_caption, " (#RRGGBB");
         if (suffix) {
            *suffix = 0;
         }
         caption = map_caption;
      }
      GtkWidget *label = gtk_label_new(caption);
      g_free(map_caption);
      gtk_widget_set_size_request(label, 200, -1);
      gtk_label_set_xalign(GTK_LABEL(label), 0);
      gtk_widget_set_tooltip_text(label, def->help);
      gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
      field->value = gtk_entry_new();
      gtk_entry_set_text(GTK_ENTRY(field->value), cfg_get(def->key) ? cfg_get(def->key) : "");
      gtk_widget_set_hexpand(field->value, TRUE);
      gtk_box_pack_start(GTK_BOX(row), field->value, TRUE, TRUE, 0);
      g_object_set_data_full(G_OBJECT(row), "theme-field", field, theme_field_free);
      GtkWidget *pick = gtk_button_new_with_label(
         (g_str_has_suffix(def->key, ".label.font") || g_str_has_prefix(def->key, "theme.font."))                                              ? "Font…"
         : g_str_has_prefix(def->key, "theme.map.") || g_str_has_suffix(def->key, ".label.tape") || g_str_has_suffix(def->key, ".label.ink") ? "Choose…"
                                                                                                                                             : "Palette…");
      g_signal_connect(pick, "clicked", G_CALLBACK(theme_field_pick), field);
      gtk_box_pack_start(GTK_BOX(row), pick, FALSE, FALSE, 0);
      GtkWidget *reset = gtk_button_new_with_label(g_str_has_prefix(def->key, "theme.map.") ? "Auto" : "Reset");
      g_signal_connect(reset, "clicked", G_CALLBACK(theme_field_reset), field);
      gtk_box_pack_start(GTK_BOX(row), reset, FALSE, FALSE, 0);
      g_signal_connect(field->value, "changed", G_CALLBACK(theme_field_changed), field);
   }

   return container;
}

