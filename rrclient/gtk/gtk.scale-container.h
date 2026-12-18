// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#ifndef RRCLIENT_GTK_SCALE_CONTAINER_H
#define RRCLIENT_GTK_SCALE_CONTAINER_H
#include <gtk/gtk.h>
/* GTK3 offscreen GdkWindow + Cairo transform: scale one complete native subtree; map pointer coordinates back to its unscaled GTK geometry. Independent toplevel popovers remain owned by GTK. */
GtkWidget *rr_scale_container_new(GtkWidget *content);
void rr_scale_container_set_zoom(GtkWidget *wrapper, double scale);
#endif
