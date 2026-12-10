// SPDX-License-Identifier: GPL-2.0-only
/* UI chrome is not part of isolated GTK roster layout tests. */
#include <rrclient/gtk/gtk.floating-panel.h>
__attribute__((weak)) void rr_floating_panel_set_title(RRFloatPanel *panel, const char *title) {
   (void)panel;
   (void)title;
}
__attribute__((weak)) void rr_floating_panel_hide(RRFloatPanel *panel) {
   (void)panel;
}

__attribute__((weak)) const char *gtk_chat_current_server(void) {
   return NULL;
}
__attribute__((weak)) const char *gtk_chat_current_room(void) {
   return NULL;
}

/* Reproduce the GTK snapshot boundary with the fixture's linked roster.
 * Copy the complete records; the real renderer still performs filtering. */
#include <rrclient/gtk/gtk.core.h>
#include <rrclient/userlist.h>
extern struct rr_user *global_userlist;
__attribute__((weak)) const struct rr_user *gtk_roster_members(const char *profile, size_t *count) {
   (void)profile;
   static GArray *snapshot;
   if (!snapshot) {
      snapshot = g_array_new(FALSE, FALSE, sizeof(struct rr_user));
   }
   g_array_set_size(snapshot, 0);
   for (struct rr_user *u = global_userlist; u; u = u->next) {
      g_array_append_val(snapshot, *u);
   }
   *count = snapshot->len;
   return (const struct rr_user *)snapshot->data;
}
