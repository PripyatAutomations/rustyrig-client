// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <assert.h>
#include "gtk_test_events.h"
#include <rrclient/gtk/gtk.core.c>
#include <rrclient/gtk/gtk.serverpick.c>

GtkWidget *chat_entry;
GtkWidget *gtk_tabs_panel_restore_add(GtkNotebook *notebook, const char *title, GCallback callback, gpointer data) {
   (void)notebook;
   (void)title;
   (void)callback;
   (void)data;

   return NULL;
}

void gtk_tabs_panel_restore_remove(GtkWidget *tab) {
   (void)tab;
}

static gui_window_t picker;
static char connected_profile[512], edited_profile[512];
GtkWidget *gtk_show_server_editor(const char *profile) {
   snprintf(edited_profile, sizeof(edited_profile), "%s", profile);

   return NULL;
}

const char *server_name;
time_t now;

gui_window_t *gui_find_window(GtkWidget *widget, const char *name) {
   (void)widget;

   return name && !strcmp(name, "serverpick") && picker.gtk_win ? &picker : NULL;
}

gui_window_t *ui_new_window(GtkWidget *window, const char *name) {
   assert(!strcmp(name, "serverpick"));
   picker.gtk_win = window;

   return &picker;
}

bool connect_server(const char *name) {
   snprintf(connected_profile, sizeof(connected_profile), "%s", name);

   return false;
}

const char *get_server_property(const char *name, const char *property) {
   char key[1024];
   snprintf(key, sizeof(key), "server:%s.%s", name, property);

   return cfg_get(key);
}

static GtkWidget *find_tree(GtkWidget *widget) {
   if (GTK_IS_TREE_VIEW(widget)) {
      return widget;
   }

   if (GTK_IS_CONTAINER(widget)) {
      GList *children = gtk_container_get_children(GTK_CONTAINER(widget));

      for (GList *item = children; item; item = item->next) {
         GtkWidget *tree = find_tree(item->data);

         if (tree) {
            g_list_free(children);

            return tree;
         }
      }

      g_list_free(children);
   }

   return NULL;
}

int main(int argc, char **argv) {
   gtk_init(&argc, &argv);
   gtk_test_events_init();
   event_on_message_domain_token("client.ui.owner.action", frontend_gtk_owner_action_event, NULL, "gtk");
   main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *overlay = gtk_overlay_new();
   main_notebook = gtk_notebook_new();
   gtk_container_add(GTK_CONTAINER(overlay), main_notebook);
   gtk_container_add(GTK_CONTAINER(main_window), overlay);
   gtk_window_set_default_size(GTK_WINDOW(main_window), 1000, 800);
   gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), gtk_label_new("First"), NULL);
   gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), gtk_label_new("Second"), NULL);
   gtk_widget_show_all(main_window);
   gtk_notebook_set_current_page(GTK_NOTEBOOK(main_notebook), 1);
   cfg = dict_new();
   dict_add(cfg, "server:libera.server.url", "irc://irc.libera.chat:6667/");
   dict_add(cfg, "server:libera.server.user", "testnick");
   dict_add(cfg, "server:libera.server.proxy", "socks5h://proxy.example:1080");
   dict_add(cfg, "server:irc.example.org.server.url", "ircs://irc.example.org");
   dict_add(cfg, "server:missing-url.server.user", "only-user");
   /* Exercise the real frontend callback: calling the core dispatcher here previously recursed until its stack overflowed. */
   frontend_gtk_show_server_chooser();
   assert(picker_panel);
   GtkWidget *first = rr_floating_panel_widget(picker_panel);
   assert(GTK_IS_WIDGET(first) && !GTK_IS_WINDOW(first));
   frontend_gtk_show_server_chooser();
   assert(rr_floating_panel_widget(picker_panel) == first);
   GtkWidget *tree = find_tree(first);
   assert(tree);
   /* A shrinkwrapped picker must have a genuinely usable multi-row
    * scrolling viewport; don't regress to the one-row-sized list. */
   GtkWidget *list_scroll=gtk_widget_get_ancestor(tree,GTK_TYPE_SCROLLED_WINDOW);
   assert(GTK_IS_SCROLLED_WINDOW(list_scroll));
   assert(gtk_scrolled_window_get_min_content_height(
      GTK_SCROLLED_WINDOW(list_scroll))>=260);
   gboolean natural_height=TRUE;
   g_object_get(list_scroll,"propagate-natural-height",&natural_height,NULL);
   assert(!natural_height);
   GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
   assert(gtk_tree_model_iter_n_children(model, NULL) == 1);
   GtkTreeIter group, iter;
   assert(gtk_tree_model_get_iter_first(model, &group));
   assert(gtk_tree_model_iter_n_children(model, &group) == 2);
   assert(gtk_tree_model_iter_children(model, &iter, &group));
   unsigned count = 0;
   do {
      char *name, *proxy;
      gtk_tree_model_get(model, &iter, 0, &name, -1);
      gtk_tree_model_get(model, &iter, 3, &proxy, -1);
      assert(!strcmp(name, "libera") || !strcmp(name, "irc.example.org"));

      if (!strcmp(name, "libera")) {
         assert(!strcmp(proxy, "socks5h://proxy.example:1080"));
      }
      count++;
      g_free(name);
      g_free(proxy);
   } while (gtk_tree_model_iter_next(model, &iter));
   assert(count == 2);
   assert(gtk_tree_model_iter_children(model, &iter, &group));
   gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &iter);
   gchar *expected;
   gtk_tree_model_get(model, &iter, 0, &expected, -1);
   on_edit_clicked(NULL, tree);
   assert(!strcmp(edited_profile, expected) && !connected_profile[0]);
   char key[640];
   snprintf(key, sizeof(key), "server:%s.server.user", expected);
   dict_add(cfg, key, "updated-user");
   gtk_server_picker_refresh_profile(expected);
   gchar *updated;
   gtk_tree_model_get(model, &iter, 1, &updated, -1);
   assert(!strcmp(updated, "updated-user"));
   g_free(updated);
   do_connect_from_tree(GTK_TREE_VIEW(tree));
   assert(!strcmp(connected_profile, expected));
   g_free(expected);
   assert(picker_panel);
   assert(gtk_server_picker_toggle());
   assert(!picker_panel);
   frontend_gtk_show_server_chooser();
   GdkEventKey escape = {.type = GDK_KEY_PRESS, .keyval = GDK_KEY_Escape};
   assert(on_key(rr_floating_panel_widget(picker_panel), &escape, NULL));
   assert(!picker_panel);
   assert(gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook)) == 1);
   gtk_widget_destroy(main_window);
   main_window = main_notebook = NULL;
   dict_free(cfg);
   event_shutdown();
   puts("PASS: real GTK picker callback, existing-window reuse, URL profiles and selected profile connection");
}
