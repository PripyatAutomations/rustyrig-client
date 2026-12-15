/* SPDX-License-Identifier: GPL-2.0-only
 * Patchbay edge-navigation preferences and live state. */
#ifndef RRCLIENT_GTK_ROUTING_AUTOPAN_PREFS_H
#define RRCLIENT_GTK_ROUTING_AUTOPAN_PREFS_H
#include <glib.h>
typedef struct {
   gboolean enabled,hover,marquee;
   guint edge_px,hover_delay_ms;
   double speed_px_s,resistance;
   double pointer_x,pointer_y,velocity_x,velocity_y;
   guint modifiers;
   gint64 entered_us,last_frame_us;
   guint source;
   gboolean inside;
} routing_autopan_t;
extern routing_autopan_t routing_autopan;
void routing_autopan_load(guint *obstacle_mode, double *push_threshold);
void routing_autopan_save(const char *name,double value);
#endif
