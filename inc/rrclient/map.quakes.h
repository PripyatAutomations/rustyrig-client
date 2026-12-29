// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_QUAKES_H
#define RRCLIENT_MAP_QUAKES_H
#include <glib.h>
typedef struct {
   char place[128];
   double latitude,longitude,magnitude,depth_km;
   gint64 origin_utc;
} rr_map_quake_t;
typedef struct {
   GArray *events; /* rr_map_quake_t */
} rr_map_quakes_t;
/* Bounded USGS all_day GeoJSON Point FeatureCollection; no new JSON library. */
rr_map_quakes_t *rr_map_quakes_parse(const char *data,gsize size);
void rr_map_quakes_free(rr_map_quakes_t *result);
#endif
