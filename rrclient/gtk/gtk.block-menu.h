// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_BLOCK_MENU_H
#define RRCLIENT_GTK_BLOCK_MENU_H
#include <gtk/gtk.h>
/* Sort the *existing* menu widgets in place, retaining handlers and action
 * data. Both toolbar Add and canvas Add use the same sorted menu builder. */
static gint rr_gtk_block_menu_compare(gconstpointer left, gconstpointer right) {
   GtkWidget *a = (GtkWidget *)left, *b = (GtkWidget *)right;
   gboolean sa = GTK_IS_SEPARATOR_MENU_ITEM(a), sb = GTK_IS_SEPARATOR_MENU_ITEM(b);
   if (sa != sb) return sa ? 1 : -1;
   const char *la = GTK_IS_MENU_ITEM(a) ? gtk_menu_item_get_label(GTK_MENU_ITEM(a)) : NULL;
   const char *lb = GTK_IS_MENU_ITEM(b) ? gtk_menu_item_get_label(GTK_MENU_ITEM(b)) : NULL;
   return g_ascii_strcasecmp(la ? la : "", lb ? lb : "");
}
static void rr_gtk_block_menu_sort(GtkWidget *menu) {
   if (!GTK_IS_MENU(menu)) return;
   GList *children = gtk_container_get_children(GTK_CONTAINER(menu));
   for (GList *p=children; p; p=p->next) {
      if (!GTK_IS_MENU_ITEM(p->data)) continue;
      GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(p->data));
      if (sub) rr_gtk_block_menu_sort(sub);
   }
   children = g_list_sort(children, rr_gtk_block_menu_compare);
   gint index = 0;
   for (GList *p=children; p; p=p->next)
      gtk_menu_reorder_child(GTK_MENU(menu), GTK_WIDGET(p->data), index++);
   g_list_free(children);
}
#endif
