// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_GTK_WATERFALL_GEOMETRY_H
#define RR_GTK_WATERFALL_GEOMETRY_H
#include <stdbool.h>

/* Logical x is frequency, logical y is history age. The horizontal
 * presentation mirrors both axes across the anti-diagonal. Dimensions
 * and hit tests use GTK logical units, not device pixels. */
typedef struct {
   int width, height, plot_height;
   bool horizontal;
} rr_waterfall_geometry;

static inline rr_waterfall_geometry rr_waterfall_geometry_make(
      int physical_width, int physical_height, bool horizontal,
      int vertical_axis, int horizontal_axis) {
   rr_waterfall_geometry g = {
      .width = horizontal ? physical_height : physical_width,
      .height = horizontal ? physical_width : physical_height,
      .horizontal = horizontal
   };
   int axis = horizontal ? horizontal_axis : vertical_axis;
   if (horizontal && axis > g.height / 2) axis = g.height / 2;
   g.plot_height = g.height - axis;
   if (g.plot_height < 1) g.plot_height = 1;
   return g;
}
static inline double rr_waterfall_frequency_x(const rr_waterfall_geometry *g,
                                               double x, double y) {
   return g->horizontal ? g->width - 1. - y : x;
}
static inline double rr_waterfall_history_y(const rr_waterfall_geometry *g,
                                             double x, double y) {
   return g->horizontal ? g->height - 1. - x : y;
}
static inline bool rr_waterfall_plot_contains(const rr_waterfall_geometry *g,
                                               double x, double y) {
   const double frequency = rr_waterfall_frequency_x(g, x, y);
   const double age = rr_waterfall_history_y(g, x, y);
   return frequency >= 0 && frequency < g->width &&
          age >= 0 && age < g->plot_height;
}
#endif
