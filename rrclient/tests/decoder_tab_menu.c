// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <string.h>
#include "../gtk/gtk.modem-terminal.h"

static rr_local_modem_request_t last;
static unsigned requests, clears;

void rr_local_modem_request(const rr_local_modem_request_t *req) {
   last = *req;
   requests++;
}

static void clear_page(GtkWidget *page) {
   assert(GTK_IS_WIDGET(page));
   clears++;
}

static void check_menu(GtkButton *button, GtkWidget *page, unsigned slot,
                       uint64_t generation, unsigned choice) {
   rr_gtk_decoder_close_menu(button, page, slot, generation, clear_page);
   GList *menus = gtk_menu_get_for_attach_widget(GTK_WIDGET(button));
   assert(menus && GTK_IS_MENU(menus->data));
   GtkWidget *menu = g_object_ref(menus->data);
   GList *items = gtk_container_get_children(GTK_CONTAINER(menu));
   const char *names[] = {"Disable Source Block", "Delete Source Block", "Clear Decodes", "Cancel"};
   assert(g_list_length(items) == G_N_ELEMENTS(names));
   gboolean local = slot <= RR_LOCAL_MODEM_MAX && generation != 0;
   for (unsigned i = 0; i < G_N_ELEMENTS(names); i++) {
      GtkWidget *item = g_list_nth_data(items, i);
      assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(item)), names[i]));
      assert(gtk_widget_get_sensitive(item) == (i >= 2 || local));
   }
   unsigned before = requests, cleared = clears;
   GtkWidget *selected = g_list_nth_data(items, choice);
   if (gtk_widget_get_sensitive(selected)) {
      gtk_menu_item_activate(GTK_MENU_ITEM(selected));
   }
   assert(requests == before + (local && choice < 2));
   assert(clears == cleared + (choice == 2));
   if (local && choice < 2) {
      assert(last.slot == slot && last.expected_generation == generation);
      assert(last.action == (choice == 0 ? RR_LOCAL_MODEM_DISABLE : RR_LOCAL_MODEM_DELETE));
   }
   assert(gtk_widget_get_parent(page));
   g_list_free(items);
   gtk_widget_destroy(menu);
   g_object_unref(menu);
}

int main(int argc, char **argv) {
   gtk_init(&argc, &argv);
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *button = gtk_button_new_with_label("X");
   gtk_container_add(GTK_CONTAINER(window), box);
   gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(box), page, TRUE, TRUE, 0);
   gtk_widget_show_all(window);
   while (gtk_events_pending()) {
      gtk_main_iteration();
   }
   for (unsigned choice = 0; choice < 4; choice++) {
      check_menu(GTK_BUTTON(button), page, 3, 42, choice);
      check_menu(GTK_BUTTON(button), page, RR_LOCAL_MODEM_MAX + 1, 0, choice);
      check_menu(GTK_BUTTON(button), page, 3, 0, choice);
   }
   gtk_widget_destroy(window);
   g_print("PASS: decoder menu, clear/cancel, source actions and remote authority guard\n");
   return 0;
}
