// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_POTA_H
#define RRCLIENT_MAP_POTA_H
#include <glib.h>
typedef struct {
   char call[40], park[32], name[160], mode[24], source[40], spotter[40];
   double latitude, longitude, frequency_khz;
   gint64 observed_at, expires_at;
} rr_map_pota_spot_t;
typedef struct { GArray *spots; } rr_map_pota_t;
rr_map_pota_t *rr_map_pota_parse(const char *body,gsize length,gint64 now);
void rr_map_pota_free(rr_map_pota_t *snapshot);
#endif
