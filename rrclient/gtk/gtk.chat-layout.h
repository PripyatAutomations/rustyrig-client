// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_CHAT_LAYOUT_H
#define RRCLIENT_GTK_CHAT_LAYOUT_H
#include <gtk/gtk.h>

/* Vertical chat layout with an allocation-reserved composer. Children are
 * still ordinary GtkBox children, so they retain normal GTK ownership. */
GtkWidget *rr_bounded_chat_box_new(void);

#endif
