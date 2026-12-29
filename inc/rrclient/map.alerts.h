// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_ALERTS_H
#define RRCLIENT_MAP_ALERTS_H
#include <glib.h>
#include <librustyaxe/geojson.h>
#include <time.h>
/* Immutable snapshot once parsing completes. Arrays own their contents. */
typedef struct {
   guint feature, polygon, ring, first, count;
} rr_map_alert_ring_t;
typedef struct {
   char *event, *headline;
   guint severity; /* 1 minor, 2 moderate, 3 severe, 4 extreme */
   gint64 expires;
} rr_map_alert_feature_t;
typedef struct {
   GArray *points;   /* axe_geojson_position_t */
   GArray *rings;    /* rr_map_alert_ring_t */
   GPtrArray *features; /* rr_map_alert_feature_t* */
} rr_map_alerts_t;
rr_map_alerts_t *rr_map_alerts_parse(const char *body,gsize length);
void rr_map_alerts_free(rr_map_alerts_t *snapshot);
guint rr_map_alerts_active_count(const rr_map_alerts_t *snapshot,time_t now);
#endif
