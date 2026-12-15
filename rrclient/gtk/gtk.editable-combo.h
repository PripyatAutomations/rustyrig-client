// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_GTK_EDITABLE_COMBO_H
#define RR_GTK_EDITABLE_COMBO_H

#include <gtk/gtk.h>

/* Editable selectors are used by both Routing and SrvRouting. Network
 * replies and deferred refreshes may run before creation or after teardown.
 * Never cast a missing/stale selector or a non-entry child to a GTK type. */
static inline GtkWidget *rr_gtk_editable_combo_entry(GtkWidget *combo) {
   if (!GTK_IS_COMBO_BOX(combo) || !GTK_IS_BIN(combo))
      return NULL;
   GtkWidget *entry = gtk_bin_get_child(GTK_BIN(combo));
   return GTK_IS_ENTRY(entry) ? entry : NULL;
}

static inline const char *rr_gtk_editable_combo_text(GtkWidget *combo) {
   GtkWidget *entry = rr_gtk_editable_combo_entry(combo);
   return entry ? gtk_entry_get_text(GTK_ENTRY(entry)) : "";
}

static inline const char *rr_gtk_editable_combo_id(GtkWidget *combo) {
   return GTK_IS_COMBO_BOX(combo) ?
      gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo)) : NULL;
}

#endif
