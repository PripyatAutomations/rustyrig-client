/* SPDX-License-Identifier: GPL-2.0-only
 * Persistent local callsign history: GTK frontend only, no client.db writes. */
#include "gtk.spots-history.h"
#include <time.h>
#include <string.h>

typedef struct {
   rr_map_store_t *store;
   GtkWidget *call, *notes, *summary, *qsos;
} SpotsHistory;

static gchar *history_call(SpotsHistory *h) {
   const gchar *raw = gtk_entry_get_text(GTK_ENTRY(h->call));
   gchar *call = g_ascii_strup(raw, -1);
   g_strstrip(call);
   if (!*call || strlen(call) > 32) { g_free(call); return NULL; }
   for (const unsigned char *p = (const unsigned char *)call; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '/') {
         g_free(call);
         return NULL;
      }
   }
   return call;
}
static gchar *history_timestamp(gint64 seconds) {
   if (seconds <= 0) return g_strdup("Never");
   GDateTime *dt = g_date_time_new_from_unix_utc(seconds);
   if (!dt) return g_strdup("Unknown");
   gchar *result = g_date_time_format(dt, "%Y-%m-%d %H:%M UTC");
   g_date_time_unref(dt);
   return result;
}
static void history_refresh(SpotsHistory *h) {
   gchar *call = history_call(h);
   GtkTextBuffer *notes = gtk_text_view_get_buffer(GTK_TEXT_VIEW(h->notes));
   GtkTextBuffer *qsos = gtk_text_view_get_buffer(GTK_TEXT_VIEW(h->qsos));
   gtk_text_buffer_set_text(notes, "", -1);
   gtk_text_buffer_set_text(qsos, "", -1);
   if (!call || !h->store || !h->store->spots) {
      gtk_label_set_text(GTK_LABEL(h->summary), "Enter a valid callsign.");
      g_free(call);
      return;
   }
   gchar *saved = rr_map_callsign_note_get(h->store, call);
   if (saved) gtk_text_buffer_set_text(notes, saved, -1);
   g_free(saved);
   sqlite3 *db = h->store->spots;
   sqlite3_stmt *q = NULL;
   gint64 last = 0, last_cq = 0;
   int seen = 0;
   if (sqlite3_prepare_v2(db,
        "SELECT last_seen,last_cq,seen_count "
        "FROM callsign_seen WHERE callsign=?1 COLLATE NOCASE", -1, &q, NULL) == SQLITE_OK) {
      sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
      if (sqlite3_step(q) == SQLITE_ROW) {
         last = sqlite3_column_int64(q, 0);
         last_cq = sqlite3_column_int64(q, 1);
         seen = sqlite3_column_int(q, 2);
      }
   }
   sqlite3_finalize(q);
   gint64 last_qso = 0;
   if (sqlite3_prepare_v2(db, "SELECT max(started_at) FROM qso_history "
                               "WHERE callsign=?1 COLLATE NOCASE", -1, &q, NULL) == SQLITE_OK) {
      sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
      if (sqlite3_step(q) == SQLITE_ROW) last_qso = sqlite3_column_int64(q, 0);
   }
   sqlite3_finalize(q);
   gchar *last_s = history_timestamp(last), *cq_s = history_timestamp(last_cq);
   gchar *qso_s = history_timestamp(last_qso);
   gchar *summary = g_strdup_printf("%s   Seen: %d   Last heard: %s   Last CQ: %s   Last QSO: %s",
                                    call, seen, last_s, cq_s, qso_s);
   gtk_label_set_text(GTK_LABEL(h->summary), summary);
   g_free(summary); g_free(last_s); g_free(cq_s); g_free(qso_s);
   GString *lines = g_string_new(NULL);
   if (sqlite3_prepare_v2(db,
       "SELECT started_at,band,mode,frequency_hz,notes "
       "FROM qso_history WHERE callsign=?1 COLLATE NOCASE "
       "ORDER BY started_at DESC,id DESC LIMIT 200",
       -1, &q, NULL) == SQLITE_OK) {
      sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
      while (sqlite3_step(q) == SQLITE_ROW) {
         gchar *date = history_timestamp(sqlite3_column_int64(q, 0));
         const char *band = (const char *)sqlite3_column_text(q, 1);
         const char *mode = (const char *)sqlite3_column_text(q, 2);
         const char *memo = (const char *)sqlite3_column_text(q, 4);
         g_string_append_printf(lines, "%s   %s   %s   %.6f MHz\n%s\n\n",
                                date, band ? band : "", mode ? mode : "",
                                sqlite3_column_int64(q, 3) / 1000000.0,
                                memo ? memo : "");
         g_free(date);
      }
   }
   sqlite3_finalize(q);
   if (!lines->len) g_string_append(lines, "No manually recorded QSOs yet.");
   gtk_text_buffer_set_text(qsos, lines->str, -1);
   g_string_free(lines, TRUE);
   g_free(call);
}
static void history_lookup(GtkButton *button, gpointer user) {
   (void)button;
   history_refresh(user);
}
static void history_save(GtkButton *button, gpointer user) {
   (void)button;
   SpotsHistory *h = user;
   gchar *call = history_call(h);
   if (!call) { history_refresh(h); return; }
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(h->notes));
   GtkTextIter begin, end;
   gtk_text_buffer_get_bounds(buffer, &begin, &end);
   gchar *text = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
   if (!rr_map_callsign_note_set(h->store, call, text))
      gtk_label_set_text(GTK_LABEL(h->summary), "Could not save note (limit 64 KiB).");
   else
      history_refresh(h);
   g_free(text);
   g_free(call);
}
static void history_add_qso(GtkButton *button, gpointer user) {
   (void)button;
   SpotsHistory *h = user;
   gchar *call = history_call(h);
   if (!call) { history_refresh(h); return; }
   GtkWidget *top = gtk_widget_get_toplevel(h->call);
   GtkWidget *dlg = gtk_dialog_new_with_buttons("Record QSO",
      GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Record", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *grid = gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
   const char *labels[] = {"Band", "Mode", "Frequency (MHz)", "QSO notes"};
   GtkWidget *inputs[4];
   for (unsigned i = 0; i < 4; i++) {
      GtkWidget *label = gtk_label_new(labels[i]);
      gtk_label_set_xalign(GTK_LABEL(label), 0);
      inputs[i] = gtk_entry_new();
      gtk_grid_attach(GTK_GRID(grid), label, 0, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), inputs[i], 1, i, 1, 1);
   }
   gtk_entry_set_placeholder_text(GTK_ENTRY(inputs[0]), "20m");
   gtk_entry_set_placeholder_text(GTK_ENTRY(inputs[1]), "FT8");
   gtk_entry_set_placeholder_text(GTK_ENTRY(inputs[2]), "14.074");
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid);
   gtk_widget_show_all(dlg);
   if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
      const char *freq_str = gtk_entry_get_text(GTK_ENTRY(inputs[2]));
      gchar *end = NULL;
      double mhz = g_ascii_strtod(freq_str, &end);
      if ((!*freq_str || (end && *end == 0)) &&
          mhz >= 0 && mhz <= 100000 &&
          rr_map_qso_add(h->store, call, (gint64)time(NULL),
             gtk_entry_get_text(GTK_ENTRY(inputs[0])),
             gtk_entry_get_text(GTK_ENTRY(inputs[1])),
             (uint64_t)(mhz * 1000000.0),
             gtk_entry_get_text(GTK_ENTRY(inputs[3]))))
         history_refresh(h);
      else
         gtk_label_set_text(GTK_LABEL(h->summary), "QSO was not saved; check frequency and fields.");
   }
   gtk_widget_destroy(dlg);
   g_free(call);
}
void rr_gtk_spots_history_show(GtkWindow *parent, rr_map_store_t *store) {
   if (!store || !store->spots) return;
   GtkWidget *dlg = gtk_dialog_new_with_buttons("Local callsign history", parent,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Close", GTK_RESPONSE_CLOSE, NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg), 560, 520);
   GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(body), 12);
   GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   SpotsHistory h = {.store = store};
   h.call = gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(h.call), "Enter callsign");
   gtk_widget_set_hexpand(h.call, TRUE);
   gtk_box_pack_start(GTK_BOX(toolbar), h.call, TRUE, TRUE, 0);
   GtkWidget *lookup = gtk_button_new_with_label("Look up");
   g_signal_connect(lookup, "clicked", G_CALLBACK(history_lookup), &h);
   gtk_box_pack_start(GTK_BOX(toolbar), lookup, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(body), toolbar, FALSE, FALSE, 0);
   h.summary = gtk_label_new("Enter a callsign to view local history.");
   gtk_label_set_xalign(GTK_LABEL(h.summary), 0);
   gtk_label_set_line_wrap(GTK_LABEL(h.summary), TRUE);
   gtk_box_pack_start(GTK_BOX(body), h.summary, FALSE, FALSE, 0);
   GtkWidget *heading = gtk_label_new("Callsign notes (never automatically deleted)");
   gtk_label_set_xalign(GTK_LABEL(heading), 0);
   gtk_box_pack_start(GTK_BOX(body), heading, FALSE, FALSE, 0);
   GtkWidget *note_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_widget_set_size_request(note_scroll, -1, 130);
   h.notes = gtk_text_view_new();
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(h.notes), GTK_WRAP_WORD_CHAR);
   gtk_container_add(GTK_CONTAINER(note_scroll), h.notes);
   gtk_box_pack_start(GTK_BOX(body), note_scroll, FALSE, TRUE, 0);
   GtkWidget *save = gtk_button_new_with_label("Save notes");
   g_signal_connect(save, "clicked", G_CALLBACK(history_save), &h);
   gtk_box_pack_start(GTK_BOX(body), save, FALSE, FALSE, 0);
   GtkWidget *qso_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   GtkWidget *qso_label = gtk_label_new("QSO history (latest 200)");
   gtk_box_pack_start(GTK_BOX(qso_bar), qso_label, TRUE, TRUE, 0);
   GtkWidget *add = gtk_button_new_with_label("Record QSO");
   g_signal_connect(add, "clicked", G_CALLBACK(history_add_qso), &h);
   gtk_box_pack_end(GTK_BOX(qso_bar), add, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(body), qso_bar, FALSE, FALSE, 0);
   GtkWidget *qso_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_widget_set_vexpand(qso_scroll, TRUE);
   h.qsos = gtk_text_view_new();
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(h.qsos), GTK_WRAP_WORD_CHAR);
   gtk_text_view_set_editable(GTK_TEXT_VIEW(h.qsos), FALSE);
   gtk_container_add(GTK_CONTAINER(qso_scroll), h.qsos);
   gtk_box_pack_start(GTK_BOX(body), qso_scroll, TRUE, TRUE, 0);
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), body);
   g_signal_connect(h.call, "activate", G_CALLBACK(history_lookup), &h);
   gtk_widget_show_all(dlg);
   gtk_dialog_run(GTK_DIALOG(dlg));
   gtk_widget_destroy(dlg);
}
