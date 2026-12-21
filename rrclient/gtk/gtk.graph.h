/* SPDX-License-Identifier: GPL-2.0-only */
/* Source compatibility for RustyRig callers. The public graph node/port
 * types, painters, hit testing and layout now belong to librustyui. */
#ifndef RRCLIENT_GTK_GRAPH_H
#define RRCLIENT_GTK_GRAPH_H
#include <librustyui/gtk.patchbay.render.h>
#include <cairo.h>
#include <string.h>
/* Reusable backend-health badge for graph canvases. Bright backgrounds are
 * deliberate; state text is independent of zoom and unrelated to cable colors.
 * Draw after block faceplates inside the graph's scaled coordinate space. */
static inline void rrclient_gtk_graph_backend_state(cairo_t *cr, double x, double y,
                                                    const char *state) {
   if (!cr || !state || !*state) return;
   const char *caption = state;
   double r = .24, g = .52, b = .95;
   if (!strcmp(state, "connected")) {
      caption = "CONNECTED";
      r = .12;
      g = .76;
      b = .33;
   }
   else if (!strcmp(state, "connecting")) {
      caption = "CONNECTING";
      r = .25;
      g = .65;
      b = .98;
   }
   else if (!strcmp(state, "reconnecting")) {
      caption = "RECONNECTING";
      r = 1.;
      g = .64;
      b = .12;
   }
   else if (!strcmp(state, "tx-inhibited")) {
      caption = "TX INHIBITED";
      r = 1.;
      g = .31;
      b = .26;
   }
   else {
      caption = "DISCONNECTED";
      r = .95;
      g = .26;
      b = .27;
   }
   cairo_save(cr);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
   cairo_set_font_size(cr, 10.);
   cairo_text_extents_t ext = {0};
   cairo_text_extents(cr, caption, &ext);
   double w = ext.width + 18.;
   cairo_set_source_rgba(cr, r, g, b, .97);
   cairo_new_path(cr);
   cairo_rectangle(cr, x + 8., y + 27., w, 19.);
   cairo_fill(cr);
   cairo_set_source_rgb(cr, .04, .07, .09);
   cairo_move_to(cr, x + 17. - ext.x_bearing, y + 40. - ext.y_bearing / 4.);
   cairo_show_text(cr, caption);
   cairo_restore(cr);
}
#endif
