// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_WUNDERGROUND_H
#define RRCLIENT_MAP_WUNDERGROUND_H
#include <glib.h>
typedef struct {
   char station[48],neighborhood[128];
   double lat,lon,temperature_c,wind_kmh,wind_direction,humidity;
   gboolean has_temperature,has_wind,has_humidity;
   gint64 observed_at;
} rr_map_wu_observation_t;
/* Returns FALSE for invalid, expired, or non-QC-passing station records. */
gboolean rr_map_wu_parse(const char *json,gsize length,gint64 now,
                         const char *station_id,rr_map_wu_observation_t *out);
gboolean rr_map_wu_station_valid(const char *id);
#endif
