// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_RESOURCE_METER_LAYOUT_H
#define RRCLIENT_RESOURCE_METER_LAYOUT_H

/* Width is a GTK logical-pixel allocation, not a framebuffer pixel count.
 * Do not multiply by GDK scale factor: GTK already scales size requests. */
typedef struct {
   unsigned density; /* 1: swatches only, 2: abbreviated, 3: full names */
   unsigned columns;
} rr_meter_legend_plan_t;

static inline rr_meter_legend_plan_t rr_meter_legend_plan(unsigned width) {
   const unsigned density = width < 245 ? 1u : width < 485 ? 2u : 3u;
   const unsigned cell = density == 1 ? 36u : density == 2 ? 80u : 128u;
   const unsigned max_columns = density == 1 ? 5u : 10u;
   const unsigned available = width > 14u ? width - 14u : 1u;
   unsigned columns = available / cell;
   if (columns < 1u) columns = 1u;
   if (columns > max_columns) columns = max_columns;
   return (rr_meter_legend_plan_t){density, columns};
}
#endif
