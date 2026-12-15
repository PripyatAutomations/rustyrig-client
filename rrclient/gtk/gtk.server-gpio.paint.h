/* SPDX-License-Identifier: GPL-2.0-only
 * Remote GPIO presentation, separated from server routing graph layout. */
#ifndef RRCLIENT_GTK_SERVER_GPIO_PAINT_H
#define RRCLIENT_GTK_SERVER_GPIO_PAINT_H
#include <glib.h>
#include <cairo.h>
#include <librustyui/gtk.patchbay.render.h>
void srvgpio_model_paint(cairo_t *cr, const rr_gtk_graph_node_t *nodes, guint graph_count, guint base);
#endif
