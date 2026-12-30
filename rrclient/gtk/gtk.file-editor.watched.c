/* SPDX-License-Identifier: GPL-2.0-only
 * Database-backed watched callsign editor, independent of file editing. */
#define __RRCLI 1
#include "gtk.file-editor.watched.h"
#include "gtk.map.h"
#include <rrclient/database.h>
#include <librustyaxe/core.h>
#include <gtk/gtk.h>
#include <glib.h>
#include <string.h>

/* Client-local callsign watch list; SQLite owns the persisted rules. No decoder or QSO-log matching occurs until contact logging is added. */
enum { WATCH_ID, WATCH_CALL, WATCH_MODE, WATCH_BAND, WATCH_AUTO, WATCH_WORKED, WATCH_TYPE, WATCH_CQ, WATCH_COMMENT, WATCH_COLUMNS };
static void watched_global_cq_changed(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   rrclient_database_setting_set("watch.cq-only", gtk_toggle_button_get_active(button) ? "true" : "false");
}
static void watched_calls_row(const rrclient_watched_call_t *entry, void *user) {
   GtkListStore *store = user;
   GtkTreeIter row;
   gtk_list_store_append(store, &row);
   gtk_list_store_set(store, &row, WATCH_ID, entry->id, WATCH_CALL, entry->callsign, WATCH_MODE, entry->mode, WATCH_BAND, entry->band, WATCH_AUTO,
                      entry->auto_mark_worked, WATCH_WORKED, entry->worked, WATCH_TYPE, entry->match_type, WATCH_CQ, entry->cq_only, WATCH_COMMENT,
                      entry->comment, -1);
}

static void watched_calls_reload(GtkWidget *tree) {
   GtkTreeModelFilter *filter = GTK_TREE_MODEL_FILTER(gtk_tree_view_get_model(GTK_TREE_VIEW(tree)));
   GtkListStore *store = GTK_LIST_STORE(gtk_tree_model_filter_get_model(filter));
   gtk_list_store_clear(store);
   rrclient_database_watched_calls_foreach(watched_calls_row, store);
}

static void watched_calls_error(GtkWidget *parent, const char *message) {
   Log(LOG_WARN,"gtk.watchlist","Watchlist operation failed: %s",
       message ? message : "No details available");
   GtkWidget *dlg = gtk_message_dialog_new(GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                           GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", message);
   gtk_dialog_run(GTK_DIALOG(dlg));
   gtk_widget_destroy(dlg);
}

static gboolean watched_calls_selected(GtkWidget *tree, GtkTreeIter *row) {
   GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));

   return gtk_tree_selection_get_selected(selection, NULL, row);
}

static GtkWidget *watched_calls_option(const char *const *items, const char *chosen) {
   GtkWidget *combo = gtk_combo_box_text_new_with_entry();

   for (unsigned i = 0; items[i]; i++) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), items[i]);
   }

   gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);

   if (chosen && *chosen) {
      gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(combo))), chosen);
   }

   return combo;
}

static void watched_calls_edit(GtkWidget *button, gpointer user) {
   GtkWidget *tree = user;
   gboolean editing = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "watch-edit")) != 0;
   GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
   GtkTreeIter selected;

   if (editing && !watched_calls_selected(tree, &selected)) {
      return;
   }
   gint id = 0;
   gchar *old_call = NULL, *old_mode = NULL, *old_band = NULL, *old_type = NULL, *old_comment = NULL;
   gboolean old_auto = FALSE, old_worked = FALSE, old_cq = FALSE;

   if (editing) {
      gtk_tree_model_get(model, &selected, WATCH_ID, &id, WATCH_CALL, &old_call, WATCH_MODE, &old_mode, WATCH_BAND, &old_band, WATCH_AUTO, &old_auto,
                         WATCH_WORKED, &old_worked, WATCH_TYPE, &old_type, WATCH_CQ, &old_cq, WATCH_COMMENT, &old_comment, -1);
   }
   GtkWidget *parent = gtk_widget_get_toplevel(tree);
   GtkWidget *dialog =
      gtk_dialog_new_with_buttons(editing ? "Edit Watched Call" : "Watch Callsign", GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL,
                                  GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *grid = gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
   gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);
   GtkWidget *call = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(call), 256);
   gtk_entry_set_placeholder_text(GTK_ENTRY(call), "K1ABC, VP9*, ^VP9.*$ or Bermuda");

   if (old_call) {
      gtk_entry_set_text(GTK_ENTRY(call), old_call);
   }
   static const char *const modes[] = {"Any", "FT8", "FT4", "PSK31", "Olivia", "RTTY", "CW", "SSB", "USB", "LSB", "AM", "FM", "JS8", NULL};
   static const char *const bands[] = {"Any", "2200m", "630m", "160m", "80m", "60m",   "40m",  "30m",  "20m",  "17m",
                                       "15m", "12m",   "10m",  "6m",   "2m",  "1.25m", "70cm", "33cm", "23cm", NULL};
   GtkWidget *mode = watched_calls_option(modes, old_mode);
   GtkWidget *band = watched_calls_option(bands, old_band);
   GtkWidget *auto_mark = gtk_check_button_new_with_label("Mark worked when a matching QSO is logged (future)");
   GtkWidget *worked = gtk_check_button_new_with_label("Already worked");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_mark), old_auto);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(worked), old_worked);
   GtkWidget *fields[] = {call, mode, band};
   const char *titles[] = {"Callsign", "Mode", "Band"};

   for (unsigned i = 0; i < 3; i++) {
      GtkWidget *label = gtk_label_new(titles[i]);
      gtk_widget_set_halign(label, GTK_ALIGN_END);
      gtk_grid_attach(GTK_GRID(grid), label, 0, i, 1, 1);
      gtk_widget_set_hexpand(fields[i], TRUE);
      gtk_grid_attach(GTK_GRID(grid), fields[i], 1, i, 1, 1);
   }

   char **previous = g_strsplit(old_type ? old_type : "Exact", "|", 2);
   const char *initial_category = previous[0];
   const char *initial_method = previous[1] ? previous[1] : "Exact";
   if (!previous[1] && (!g_strcmp0(initial_category, "Exact") ||
                          !g_strcmp0(initial_category, "Wildcard") ||
                          !g_strcmp0(initial_category, "Regex"))) {
      initial_method = initial_category;
      initial_category = "Callsign";
   }
   GtkWidget *type = gtk_combo_box_text_new();
   const char *types[] = {"Callsign", "Country", "Continent", "CQ zone", "ITU zone", "Grid"};
   for (unsigned i = 0; i < G_N_ELEMENTS(types); i++)
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(type), types[i], types[i]);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(type), initial_category);
   if (gtk_combo_box_get_active(GTK_COMBO_BOX(type)) < 0)
      gtk_combo_box_set_active(GTK_COMBO_BOX(type), 0);
   GtkWidget *methods = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
   GtkWidget *exact = gtk_radio_button_new_with_label(NULL, "Exact");
   GtkWidget *wildcard = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(exact), "Wildcard");
   GtkWidget *regex = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(exact), "Regex");
   gtk_box_pack_start(GTK_BOX(methods), exact, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(methods), wildcard, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(methods), regex, FALSE, FALSE, 0);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(!g_strcmp0(initial_method, "Regex") ? regex :
                                                   !g_strcmp0(initial_method, "Wildcard") ? wildcard : exact), TRUE);
   g_strfreev(previous);
   GtkWidget *cq = gtk_check_button_new_with_label("CQ only");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cq), old_cq);
   gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Match field"), 0, 3, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), type, 1, 3, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Pattern"), 0, 4, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), methods, 1, 4, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), cq, 1, 5, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), auto_mark, 1, 6, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), worked, 1, 7, 1, 1);
   GtkWidget *comment = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(comment), 1024);
   gtk_entry_set_text(GTK_ENTRY(comment), old_comment ? old_comment : "");
   gtk_entry_set_placeholder_text(GTK_ENTRY(comment), "Optional notes");
   gtk_widget_set_hexpand(comment, TRUE);
   gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Comment"), 0, 8, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), comment, 1, 8, 1, 1);
   gtk_widget_show_all(dialog);
   while (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
      gchar *raw = g_strdup(gtk_entry_get_text(GTK_ENTRY(call)));
      g_strstrip(raw);
      const char *category = gtk_combo_box_get_active_id(GTK_COMBO_BOX(type));
      const char *method = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(regex)) ? "Regex" :
                           gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(wildcard)) ? "Wildcard" : "Exact";
      gchar *kind = !g_strcmp0(category, "Callsign") ? g_strdup(method) :
                    g_strdup_printf("%s|%s", category ? category : "", method);
      gchar *normalized = g_strdup(raw);
      g_free(raw);
      const gchar *m = gtk_entry_get_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(mode))));
      const gchar *b = gtk_entry_get_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(band))));
      gboolean valid = *normalized && *m && *b && category;
      if (valid && !strcmp(method, "Regex")) {
         GError *syntax_error=NULL;
         GRegex *regex=g_regex_new(normalized,G_REGEX_CASELESS,0,&syntax_error);
         valid=regex!=NULL;
         if(!valid) {
            gchar *explanation=g_strdup_printf(
               "Watchlist regular expression rejected: %s. Edit the pattern and try again.",
               syntax_error ? syntax_error->message : "parser failed without details");
            watched_calls_error(GTK_WIDGET(dialog),explanation);
            g_free(explanation);
         }
         g_clear_error(&syntax_error);
         if(regex) g_regex_unref(regex);
      } else if (valid && !strcmp(method, "Exact") && !g_strcmp0(category, "Callsign")) {
         gboolean digit = FALSE;
         for (const char *p = normalized; *p; p++) {
            digit |= g_ascii_isdigit(*p);
            if (!g_ascii_isalnum(*p) && *p != '/') {
               valid = FALSE;
            }
         }
         valid = valid && digit && strlen(normalized) <= 24;
      }
      if (!valid) {
         if(g_strcmp0(method,"Regex"))
            watched_calls_error(GTK_WIDGET(dialog),
               "Invalid watch: enter a match, mode and band. Exact calls require a digit, and only letters, digits or '/'.");
      } else if (rrclient_database_watched_call_save_comment(id, normalized, m, b, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(auto_mark)),
                                                             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(worked)), kind,
                                                             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(cq)), gtk_entry_get_text(GTK_ENTRY(comment)))) {
         g_free(normalized);
         watched_calls_reload(tree);
         rr_gtk_map_watch_refresh_request();
         break;
      } else {
         watched_calls_error(GTK_WIDGET(dialog),
            "Watch not saved: match/mode/band may already exist, or the local database may be unavailable or read-only. Check the log.");
      }
      g_free(normalized);
      g_free(kind);
   }
   gtk_widget_destroy(dialog);
   g_free(old_call);
   g_free(old_mode);
   g_free(old_band);
   g_free(old_type);
   g_free(old_comment);
}

static void watched_calls_remove(GtkButton *button, gpointer user) {
   (void)button;
   GtkWidget *tree = user;
   GtkTreeIter row;

   if (!watched_calls_selected(tree, &row)) {
      return;
   }
   GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
   gint id = 0;
   gchar *call = NULL;
   gtk_tree_model_get(model, &row, WATCH_ID, &id, WATCH_CALL, &call, -1);
   GtkWidget *parent = gtk_widget_get_toplevel(tree);
   GtkWidget *dlg = gtk_message_dialog_new(GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                           GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Remove watch for %s?", call ? call : "");
   gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Remove", GTK_RESPONSE_ACCEPT, NULL);

   if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
      if (rrclient_database_watched_call_delete(id)) {
         watched_calls_reload(tree);
         rr_gtk_map_watch_refresh_request();
      } else {
         watched_calls_error(parent,
            "Could not remove the watched call from the local database. Check database availability and permissions.");
      }
   }
   gtk_widget_destroy(dlg);
   g_free(call);
}

static void watched_calls_selection_changed(GtkTreeSelection *selection, gpointer user) {
   GtkWidget **buttons = user;
   gboolean chosen = gtk_tree_selection_count_selected_rows(selection) > 0;
   gtk_widget_set_sensitive(buttons[0], chosen);
   gtk_widget_set_sensitive(buttons[1], chosen);
}

static void watched_calls_row_activated(GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *column, gpointer button) {
   (void)view;
   (void)path;
   (void)column;
   watched_calls_edit(GTK_WIDGET(button), g_object_get_data(G_OBJECT(button), "watch-tree"));
}

static gboolean watched_filter_visible(GtkTreeModel *model, GtkTreeIter *row, gpointer data) {
   const char *needle = data ? g_object_get_data(G_OBJECT(data), "watch-filter-text") : NULL;
   if (!needle || !*needle) {
      return TRUE;
   }
   const int columns[] = {WATCH_CALL, WATCH_MODE, WATCH_BAND, WATCH_TYPE, WATCH_COMMENT};
   for (unsigned i = 0; i < G_N_ELEMENTS(columns); i++) {
      char *value = NULL;
      gtk_tree_model_get(model, row, columns[i], &value, -1);
      char *fold = g_utf8_casefold(value ? value : "", -1);
      bool match = fold && strstr(fold, needle);
      g_free(fold);
      g_free(value);
      if (match) {
         return TRUE;
      }
   }
   return FALSE;
}
static void watched_filter_changed(GtkEditable *entry, gpointer data) {
   GtkTreeModelFilter *filter = data;
   g_object_set_data_full(G_OBJECT(filter), "watch-filter-text", g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(entry)), -1), g_free);
   gtk_tree_model_filter_refilter(filter);
}
GtkWidget *rrclient_watched_calls_panel(void) {
   GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(panel), 10);
   GtkWidget *note = gtk_label_new("Watch callsigns on specific modes/bands or Any. Automatic worked status will be enabled when QSO logging is implemented.");
   gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
   gtk_widget_set_halign(note, GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(panel), note, FALSE, FALSE, 0);
   GtkListStore *store = gtk_list_store_new(WATCH_COLUMNS, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_BOOLEAN,
                                            G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_STRING);
   GtkTreeModel *filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(store), NULL);
   gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(filter), watched_filter_visible, filter, NULL);
   GtkWidget *tree = gtk_tree_view_new_with_model(filter);
   GtkWidget *search = gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Filter calls, mode, band, type or comment");
   gtk_box_pack_start(GTK_BOX(panel), search, FALSE, FALSE, 0);
   g_signal_connect_object(search, "changed", G_CALLBACK(watched_filter_changed), filter, 0);
   g_object_unref(filter);
   g_object_unref(store);
   const char *headers[] = {"Match", "Mode", "Band", "Type", "CQ only", "Auto", "Worked", "Comment"};
   const int columns[] = {WATCH_CALL, WATCH_MODE, WATCH_BAND, WATCH_TYPE, WATCH_CQ, WATCH_AUTO, WATCH_WORKED, WATCH_COMMENT};

   for (unsigned i = 0; i < G_N_ELEMENTS(columns); i++) {
      bool toggle = columns[i] == WATCH_CQ || columns[i] == WATCH_AUTO || columns[i] == WATCH_WORKED;
      GtkCellRenderer *renderer = toggle ? gtk_cell_renderer_toggle_new() : gtk_cell_renderer_text_new();
      GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(headers[i], renderer, toggle ? "active" : "text", columns[i], NULL);
      if (toggle) {
         gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
         gtk_tree_view_column_set_fixed_width(col, columns[i] == WATCH_CQ ? 72 : 64);
         gtk_tree_view_column_set_expand(col, FALSE);
         gtk_tree_view_column_set_alignment(col, 0.5);
         g_object_set(renderer, "xalign", 0.5f, "activatable", FALSE, NULL);
      } else {
         gtk_tree_view_column_set_resizable(col, TRUE);
         if (columns[i] == WATCH_COMMENT) {
            gtk_tree_view_column_set_expand(col, TRUE);
            gtk_tree_view_column_set_min_width(col, 120);
            g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
         }
      }
      gtk_tree_view_append_column(GTK_TREE_VIEW(tree), col);
   }

   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_container_add(GTK_CONTAINER(scroll), tree);
   gtk_box_pack_start(GTK_BOX(panel), scroll, TRUE, TRUE, 0);
   GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   gtk_box_pack_start(GTK_BOX(panel), toolbar, FALSE, FALSE, 0);
   GtkWidget *add = gtk_button_new_with_label("Add");
   GtkWidget *edit = gtk_button_new_with_label("Edit");
   GtkWidget *remove = gtk_button_new_with_label("Remove");
   gtk_box_pack_start(GTK_BOX(toolbar), add, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), edit, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar), remove, FALSE, FALSE, 0);
   GtkWidget *global_cq = gtk_check_button_new_with_label("Global CQ only");
   char *saved_cq = rrclient_database_setting_get("watch.cq-only");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(global_cq), !g_strcmp0(saved_cq, "true"));
   g_free(saved_cq);
   g_signal_connect(global_cq, "toggled", G_CALLBACK(watched_global_cq_changed), NULL);
   gtk_box_pack_end(GTK_BOX(toolbar), global_cq, FALSE, FALSE, 0);

   g_object_set_data(G_OBJECT(edit), "watch-edit", GINT_TO_POINTER(1));
   g_object_set_data(G_OBJECT(edit), "watch-tree", tree);
   g_signal_connect(add, "clicked", G_CALLBACK(watched_calls_edit), tree);
   g_signal_connect(edit, "clicked", G_CALLBACK(watched_calls_edit), tree);
   g_signal_connect(remove, "clicked", G_CALLBACK(watched_calls_remove), tree);
   g_signal_connect(tree, "row-activated", G_CALLBACK(watched_calls_row_activated), edit);
   GtkWidget **buttons = g_new(GtkWidget *, 2);
   buttons[0] = edit;
   buttons[1] = remove;
   g_object_set_data_full(G_OBJECT(panel), "watch-buttons", buttons, g_free);
   GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
   g_signal_connect(selection, "changed", G_CALLBACK(watched_calls_selection_changed), buttons);
   watched_calls_selection_changed(selection, buttons);
   watched_calls_reload(tree);

   return panel;
}

