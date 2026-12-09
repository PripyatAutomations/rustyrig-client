#!/usr/bin/env bash
if [[ ${RR_TEST_XVFB:-} != 1 ]]; then
   exec "$(dirname "$0")/../../tests/with-xvfb.sh" bash "$0" "$@"
fi
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! pkg-config --exists gtk+-3.0; then
   echo 'SKIP: GTK local browser requires GTK3'
   exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cat > "$work/test.c" <<'EOF'
#include <assert.h>
#include "rrclient/gtk/gtk.local-browser.c"

static void provide(GPtrArray *files, gpointer unused) {
   (void)unused;
   g_ptr_array_add(files, g_strdup("a-small.rrs"));
   g_ptr_array_add(files, g_strdup("b-large.rrs"));
   g_ptr_array_add(files, g_strdup("c-medium.rrs"));
}

static gint64 bytes(const char *name, gpointer unused) {
   (void)unused;
   if (name[0] == 'a') {
      return 2048;
   }
   return name[0] == 'b' ? 10240 : 4096;
}

static void check_row(GtkTreeModel *model, int index, const char *expected) {
   GtkTreeIter iter;
   char *name = NULL;
   assert(gtk_tree_model_iter_nth_child(model, &iter, NULL, index));
   gtk_tree_model_get(model, &iter, COL_PATH, &name, -1);
   assert(!g_strcmp0(name, expected));
   g_free(name);
}

int main(int argc, char **argv) {
   gtk_init(&argc, &argv);
   g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
   GtkWidget *widget = rr_local_browser_new(".", ".rrs", NULL, 0, NULL, NULL);
   g_object_ref_sink(widget);
   rr_local_browser_set_provider(widget, provide, NULL);
   rr_local_browser_set_size_provider(widget, bytes, NULL);
   local_browser_t *b = browser_data(widget);
   GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(b->view));
   assert(GTK_IS_TREE_SORTABLE(model));
   check_row(model, 0, "a-small.rrs");
   GtkTreeViewColumn *size = gtk_tree_view_get_column(GTK_TREE_VIEW(b->view), 2);
   gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(model), COL_SIZE_BYTES, GTK_SORT_ASCENDING);
   check_row(model, 0, "a-small.rrs");
   check_row(model, 1, "c-medium.rrs");
   check_row(model, 2, "b-large.rrs");
   gtk_tree_view_column_clicked(size);
   check_row(model, 0, "b-large.rrs");
   GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(b->view));
   GtkTreeIter iter;
   assert(gtk_tree_model_get_iter_first(model, &iter));
   gtk_tree_selection_select_iter(selection, &iter);
   rr_local_browser_refresh(widget);
   char *selected = rr_local_browser_selected(widget);
   assert(!g_strcmp0(selected, "b-large.rrs"));
   g_free(selected);
   gtk_entry_set_text(GTK_ENTRY(b->search), "medium");
   gtk_tree_model_filter_refilter(b->filter);
   assert(gtk_tree_model_iter_n_children(model, NULL) == 1);
   check_row(model, 0, "c-medium.rrs");
   gtk_entry_set_text(GTK_ENTRY(b->search), "");
   gtk_tree_model_filter_refilter(b->filter);
   assert(gtk_tree_model_iter_n_children(model, NULL) == 3);
   check_row(model, 0, "b-large.rrs");
   gtk_widget_destroy(widget);
   g_object_unref(widget);
   return 0;
}
EOF
${CC:-cc} -std=gnu11 -I. -Iinc -Ibuild/${PROFILE:-radio} $(pkg-config --cflags gtk+-3.0 librustyaxe) \
   "$work/test.c" $(pkg-config --libs gtk+-3.0 librustyaxe) -o "$work/test"
"$work/test"
echo 'PASS: GTK local browser numeric sorting, filtering and selection restoration'
