/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared Local/Remote block finder. The hosts enumerate stable instance IDs
 * and own navigation; this dialog only filters and selects immutable rows. */
#ifndef RR_GTK_FIND_BLOCK_H
#define RR_GTK_FIND_BLOCK_H
#include <gtk/gtk.h>
#include <string.h>
#include <rrclient/database.h>
#include "gtk.mdi-dialog.h"
#include "gtk.canvas-marks.h"

enum { RR_FIND_NAME, RR_FIND_ID, RR_FIND_PAGE, RR_FIND_ANNOTATION, RR_FIND_COLUMNS };
typedef struct {
   GtkDialog *dialog;
   GtkTreeModelFilter *filter;
   GtkTreeView *tree;
   GtkWidget *entry, *only_page, *annotations;
   guint page;
   char *needle;
} rr_gtk_find_block_t;

static inline GtkListStore *rr_gtk_find_block_store(void) {
   return gtk_list_store_new(RR_FIND_COLUMNS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_UINT, G_TYPE_BOOLEAN);
}
static inline void rr_gtk_find_block_add(GtkListStore *store, const char *id,
                                        const char *name, guint page) {
   if (!id || !*id) {
      return;
   }
   GtkTreeIter row;
   GtkTreeModel *model = GTK_TREE_MODEL(store);
   gboolean next = gtk_tree_model_get_iter_first(model, &row);
   while (next) {
      gchar *existing = NULL;
      guint existing_page = 0;
      gtk_tree_model_get(model, &row, RR_FIND_ID, &existing,
                         RR_FIND_PAGE, &existing_page, -1);
      gboolean same = existing_page == page && !g_strcmp0(existing, id);
      g_free(existing);
      if (same) {
         return;
      }
      next = gtk_tree_model_iter_next(model, &row);
   }
   gchar *caption = g_strdup(name && *name ? name : id);
   for (char *p = caption; *p; p++) {
      if (*p == '\n' || *p == '\r') {
         *p = ' ';
      }
   }
   gtk_list_store_append(store, &row);
   gtk_list_store_set(store, &row, RR_FIND_NAME, caption, RR_FIND_ID, id,
                      RR_FIND_PAGE, page, RR_FIND_ANNOTATION, g_str_has_prefix(id, "annotation:"), -1);
   g_free(caption);
}
/* Enumerate saved page layers without replacing the live selection. */
static inline void rr_gtk_find_annotations(GtkListStore *store, const RRMarks *marks, guint page) {
   for (guint i = 0; marks && i < marks->items->len; i++) {
      const RRMark *m = g_ptr_array_index(marks->items, i);
      const char *kind = m->kind == RR_MARK_GROUP ? "Section" : m->kind == RR_MARK_LABEL ? "Label" :
         m->kind == RR_MARK_BOX ? "Rectangle" : m->kind == RR_MARK_LINE ? "Divider" : "Drawing";
      char *id = g_strdup_printf("annotation:%s", m->uuid);
      char *name = g_strdup_printf("%s: %s", kind, m->text ? m->text : "");
      rr_gtk_find_block_add(store, id, name, page);
      g_free(name);
      g_free(id);
   }
}
static inline gboolean rr_gtk_find_annotation_focus(RRMarks *marks, const char *id,
   double *x, double *y, double *w, double *h) {
   if (!marks || !g_str_has_prefix(id, "annotation:")) {
      return FALSE;
   }
   for (guint i = 0; i < marks->items->len; i++) {
      RRMark *m = g_ptr_array_index(marks->items, i);
      if (strcmp(m->uuid, id + 11) || m->xy->len < 2) {
         continue;
      }
      double *p = (double *)m->xy->data;
      *x = p[0]; *y = p[1];
      double right = *x, bottom = *y;
      for (guint j = 2; j + 1 < m->xy->len; j += 2) {
         *x = MIN(*x, p[j]); *y = MIN(*y, p[j+1]);
         right = MAX(right, p[j]); bottom = MAX(bottom, p[j+1]);
      }
      *w = MAX(24., right - *x); *h = MAX(24., bottom - *y);
      if (m->kind == RR_MARK_LABEL) {
         int tw, th;
         rr_mark_label_measure(m, &tw, &th);
         *w = tw + 24.; *h = th + 20.;
      }
      for (guint j = 0; j < marks->items->len; j++) {
         ((RRMark *)g_ptr_array_index(marks->items, j))->selected = j == i;
      }
      rr_marks_release(marks);
      return TRUE;
   }
   return FALSE;
}
static gboolean rr_gtk_find_block_visible(GtkTreeModel *model, GtkTreeIter *iter,
                                          gpointer data) {
   rr_gtk_find_block_t *find = data;
   gchar *name = NULL, *id = NULL;
   guint page = 0;
   gboolean annotation = FALSE;
   gtk_tree_model_get(model, iter, RR_FIND_NAME, &name, RR_FIND_ID, &id,
                      RR_FIND_PAGE, &page, RR_FIND_ANNOTATION, &annotation, -1);
   gboolean match = (!annotation || gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(find->annotations))) &&
      (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(find->only_page)) || page == find->page);
   if (match && find->needle && *find->needle) {
      gchar *n = g_utf8_casefold(name, -1);
      gchar *i = g_utf8_casefold(id, -1);
      match = strstr(n, find->needle) || strstr(i, find->needle);
      g_free(n);
      g_free(i);
   }
   g_free(name);
   g_free(id);
   return match;
}
static void rr_gtk_find_block_selection(GtkTreeSelection *selection, gpointer data) {
   rr_gtk_find_block_t *find = data;
   gtk_dialog_set_response_sensitive(find->dialog, GTK_RESPONSE_ACCEPT,
                                     gtk_tree_selection_get_selected(selection, NULL, NULL));
}
static void rr_gtk_find_block_refilter(GtkWidget *widget, gpointer data) {
   rr_gtk_find_block_t *find = data;
   if (widget == find->only_page) {
      rrclient_database_setting_set("ui.routing.find-only-this-page",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)) ? "true" : "false");
   }
   g_free(find->needle);
   find->needle = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(find->entry)), -1);
   gtk_tree_model_filter_refilter(find->filter);
   GtkTreeSelection *selection = gtk_tree_view_get_selection(find->tree);
   GtkTreeIter first;
   if (!gtk_tree_selection_get_selected(selection, NULL, NULL) &&
       gtk_tree_model_get_iter_first(GTK_TREE_MODEL(find->filter), &first)) {
      gtk_tree_selection_select_iter(selection, &first);
   }
   rr_gtk_find_block_selection(selection, find);
}
static void rr_gtk_find_block_activate(GtkTreeView *tree, GtkTreePath *path,
                                       GtkTreeViewColumn *column, gpointer data) {
   (void)column;
   rr_gtk_find_block_t *find = data;
   gtk_tree_selection_select_path(gtk_tree_view_get_selection(tree), path);
   gtk_dialog_response(find->dialog, GTK_RESPONSE_ACCEPT);
}
static void rr_gtk_find_block_enter(GtkEntry *entry, gpointer data) {
   (void)entry;
   rr_gtk_find_block_t *find = data;
   if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(find->tree), NULL, NULL)) {
      gtk_dialog_response(find->dialog, GTK_RESPONSE_ACCEPT);
   }
}
/* F3 repeats the last filter and advances to the next stable instance ID.
 * Search state belongs to each canvas, so Remote host tabs stay isolated. */
static inline char *rr_gtk_find_block_next(GtkWidget *owner,
                                           GtkListStore *store,
                                           guint current_page,
                                           guint *selected_page) {
   if (!GTK_IS_WIDGET(owner)) return NULL;
   const char *last_id=g_object_get_data(G_OBJECT(owner),"rr-find-last-id");
   const char *needle=g_object_get_data(G_OBJECT(owner),"rr-find-last-query");
   if (!last_id || !*last_id) return NULL;
   guint last_page=GPOINTER_TO_UINT(
      g_object_get_data(G_OBJECT(owner),"rr-find-last-page"));
   gboolean annotations=GPOINTER_TO_INT(
      g_object_get_data(G_OBJECT(owner),"rr-find-last-annotations"));
   char *only=rrclient_database_setting_get("ui.routing.find-only-this-page");
   gboolean only_page=g_strcmp0(only,"false")!=0;
   g_free(only);
   gchar *folded=needle?g_utf8_casefold(needle,-1):NULL;
   gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store),
                                         RR_FIND_NAME,GTK_SORT_ASCENDING);
   GtkTreeModel *model=GTK_TREE_MODEL(store);
   GtkTreeIter it;
   /* Pass one: first matching entry after the prior selection.
    * Pass two: wrap around if the prior selection was last/deleted. */
   for (int pass=0;pass<2;pass++) {
      gboolean after=pass==1;
      gboolean valid=gtk_tree_model_get_iter_first(model,&it);
      while (valid) {
         char *name=NULL,*id=NULL;
         guint page=0;
         gboolean annotation=FALSE;
         gtk_tree_model_get(model,&it,RR_FIND_NAME,&name,RR_FIND_ID,&id,
                            RR_FIND_PAGE,&page,RR_FIND_ANNOTATION,&annotation,-1);
         gboolean match=(!annotation || annotations) &&
            (!only_page || page==current_page);
         if (match && folded && *folded) {
            gchar *n=g_utf8_casefold(name?name:"",-1);
            gchar *i=g_utf8_casefold(id?id:"",-1);
            match=strstr(n,folded)!=NULL || strstr(i,folded)!=NULL;
            g_free(n); g_free(i);
         }
         if (!after && !g_strcmp0(last_id,id) && page==last_page) {
            after=TRUE;
            match=FALSE; /* Do not immediately return the prior row. */
         }
         if (after && match && id) {
            *selected_page=page;
            g_object_set_data_full(G_OBJECT(owner),"rr-find-last-id",
                                   g_strdup(id),g_free);
            g_object_set_data(G_OBJECT(owner),"rr-find-last-page",
                              GUINT_TO_POINTER(page));
            g_free(name);
            g_free(folded);
            return id; /* GtkTreeModel owns neither returned string. */
         }
         g_free(name); g_free(id);
         valid=gtk_tree_model_iter_next(model,&it);
      }
   }
   g_free(folded);
   return NULL;
}
static inline char *rr_gtk_find_block_dialog(GtkWidget *owner, const char *title,
                                             GtkListStore *store, guint page,
                                             guint *selected_page) {
   GtkWidget *top = gtk_widget_get_toplevel(owner);
   GtkWidget *dialog = gtk_dialog_new_with_buttons(title,
      GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Find", GTK_RESPONSE_ACCEPT, NULL);
   rr_gtk_find_block_t find = {.dialog = GTK_DIALOG(dialog), .page = page};
   GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
   gtk_container_set_border_width(GTK_CONTAINER(box), 10);
   find.entry = gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(find.entry), "Filter by block name or ID");
   const char *prior_query=g_object_get_data(G_OBJECT(owner),"rr-find-last-query");
   if (prior_query) gtk_entry_set_text(GTK_ENTRY(find.entry),prior_query);
   find.only_page = gtk_check_button_new_with_label("Only this page");
   char *saved = rrclient_database_setting_get("ui.routing.find-only-this-page");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(find.only_page), g_strcmp0(saved, "false") != 0);
   g_free(saved);
   gtk_box_pack_start(GTK_BOX(box), find.entry, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(box), find.only_page, FALSE, FALSE, 0);
   find.annotations = gtk_check_button_new_with_label("Annotations");
   gtk_box_pack_start(GTK_BOX(box), find.annotations, FALSE, FALSE, 0);
   gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store), RR_FIND_NAME, GTK_SORT_ASCENDING);
   find.filter = GTK_TREE_MODEL_FILTER(gtk_tree_model_filter_new(GTK_TREE_MODEL(store), NULL));
   gtk_tree_model_filter_set_visible_func(find.filter, rr_gtk_find_block_visible, &find, NULL);
   find.tree = GTK_TREE_VIEW(gtk_tree_view_new_with_model(GTK_TREE_MODEL(find.filter)));
   const char *labels[] = {"Block", "Instance ID", "Page"};
   for (gint i = 0; i < 3; i++) {
      GtkCellRenderer *cell = gtk_cell_renderer_text_new();
      GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes(labels[i], cell, "text", i, NULL);
      gtk_tree_view_column_set_resizable(column, TRUE);
      gtk_tree_view_append_column(find.tree, column);
   }
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_widget_set_size_request(scroll, 500, 270);
   gtk_container_add(GTK_CONTAINER(scroll), GTK_WIDGET(find.tree));
   gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(find.dialog)), box);
   g_signal_connect(find.entry, "changed", G_CALLBACK(rr_gtk_find_block_refilter), &find);
   g_signal_connect(find.entry, "activate", G_CALLBACK(rr_gtk_find_block_enter), &find);
   g_signal_connect(find.only_page, "toggled", G_CALLBACK(rr_gtk_find_block_refilter), &find);
   g_signal_connect(find.annotations, "toggled", G_CALLBACK(rr_gtk_find_block_refilter), &find);
   g_signal_connect(find.tree, "row-activated", G_CALLBACK(rr_gtk_find_block_activate), &find);
   GtkTreeSelection *selection = gtk_tree_view_get_selection(find.tree);
   g_signal_connect(selection, "changed", G_CALLBACK(rr_gtk_find_block_selection), &find);
   rr_gtk_find_block_refilter(find.entry, &find);
   gtk_widget_show_all(gtk_dialog_get_content_area(find.dialog));
   gtk_widget_grab_focus(find.entry);
   char *id = NULL;
   GtkTreeModel *model = NULL;
   GtkTreeIter row;
   if (rr_gtk_mdi_dialog_run(find.dialog, owner) == GTK_RESPONSE_ACCEPT &&
       gtk_tree_selection_get_selected(selection, &model, &row)) {
      gtk_tree_model_get(model, &row, RR_FIND_ID, &id, RR_FIND_PAGE, selected_page, -1);
      g_object_set_data_full(G_OBJECT(owner),"rr-find-last-id",g_strdup(id),g_free);
      g_object_set_data_full(G_OBJECT(owner),"rr-find-last-query",
                             g_strdup(gtk_entry_get_text(GTK_ENTRY(find.entry))),g_free);
      g_object_set_data(G_OBJECT(owner),"rr-find-last-page",
                        GUINT_TO_POINTER(*selected_page));
      g_object_set_data(G_OBJECT(owner),"rr-find-last-annotations",
         GINT_TO_POINTER(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(find.annotations))));
   }
   gtk_widget_destroy(dialog);
   g_object_unref(find.filter);
   g_free(find.needle);
   return id;
}
#endif
