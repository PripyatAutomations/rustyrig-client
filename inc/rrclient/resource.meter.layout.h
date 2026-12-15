// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_RESOURCE_METER_LAYOUT_H
#define RRCLIENT_RESOURCE_METER_LAYOUT_H

/* Width is a GTK logical-pixel allocation, not a framebuffer pixel count.
 * Do not multiply by GDK scale factor: GTK already scales size requests. */
typedef struct {
   unsigned density; /* 2: abbreviated names, 3: full names (never swatches only) */
   unsigned columns;
} rr_meter_legend_plan_t;

static inline rr_meter_legend_plan_t rr_meter_legend_plan(unsigned width) {
   const unsigned density = width < 485 ? 2u : 3u;
   /* Bare toggle labels need less width without checkbox indicators.
    * Keep readable abbreviated names even in the narrowest sidebar. */
   const unsigned cell = density == 2 ? 62u : 128u;
   const unsigned max_columns = 10u;
   const unsigned available = width > 14u ? width - 14u : 1u;
   unsigned columns = available / cell;
   if (columns < 1u) columns = 1u;
   if (columns > max_columns) columns = max_columns;
   return (rr_meter_legend_plan_t){density, columns};
}
#endif
