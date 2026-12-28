// SPDX-License-Identifier: GPL-2.0-only
#include "../gtk/gtk.waterfall.geometry.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
   rr_waterfall_geometry v = rr_waterfall_geometry_make(800, 400, false, 24, 100);
   assert(v.width == 800 && v.height == 400 && v.plot_height == 376);
   assert(rr_waterfall_frequency_x(&v, 200, 100) == 200);
   assert(rr_waterfall_history_y(&v, 200, 100) == 100);
   assert(rr_waterfall_plot_contains(&v, 799, 375));
   assert(!rr_waterfall_plot_contains(&v, 799, 376));
   rr_waterfall_geometry h = rr_waterfall_geometry_make(800, 400, true, 24, 100);
   assert(h.width == 400 && h.height == 800 && h.plot_height == 700);
   assert(rr_waterfall_frequency_x(&h, 799, 399) == 0);
   assert(rr_waterfall_frequency_x(&h, 799, 0) == 399);
   assert(rr_waterfall_history_y(&h, 799, 0) == 0);
   assert(rr_waterfall_history_y(&h, 100, 0) == 699);
   assert(rr_waterfall_plot_contains(&h, 100, 399));
   assert(!rr_waterfall_plot_contains(&h, 99, 399));
   assert(!rr_waterfall_plot_contains(&h, 800, 0));
   assert(rr_waterfall_plot_contains(&h, 799.8, 399.8));
   assert(rr_waterfall_frequency_x(&h, 799.8, 399.8) == 0);
   assert(!rr_waterfall_plot_contains(&h, 99.8, 399.8));
   h = rr_waterfall_geometry_make(80, 120, true, 24, 300);
   assert(h.plot_height == 40);
   puts("PASS: shared AF/RF waterfall orientation and hit testing");
   return 0;
}
