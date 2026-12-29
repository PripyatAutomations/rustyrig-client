// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_METAR_H
#define RRCLIENT_MAP_METAR_H
#include <glib.h>
typedef enum {
   RR_MAP_METAR_WEATHER_UNKNOWN,
   RR_MAP_METAR_WEATHER_CLEAR,
   RR_MAP_METAR_WEATHER_PARTLY_CLOUDY,
   RR_MAP_METAR_WEATHER_CLOUDY,
   RR_MAP_METAR_WEATHER_RAIN,
   RR_MAP_METAR_WEATHER_SNOW,
   RR_MAP_METAR_WEATHER_THUNDER,
   RR_MAP_METAR_WEATHER_FOG
} rr_map_metar_weather_t;
typedef struct {
   char icao[9];
   double latitude, longitude;
   double temperature_c;
   double wind_knots;
   double wind_degrees;
   gboolean has_temperature, has_wind;
   rr_map_metar_weather_t weather;
   char weather_code[24], cloud_cover[12];
   gint64 observed_at;
} rr_map_metar_station_t;
typedef struct {
   GArray *stations; /* rr_map_metar_station_t; caller owns via free */
} rr_map_metar_snapshot_t;
/* Validated Aviation Weather Center JSON arrays, at most 400 stations. */
rr_map_metar_snapshot_t *rr_map_metar_parse(const char *json,gsize bytes);
void rr_map_metar_free(rr_map_metar_snapshot_t *snapshot);
#endif
