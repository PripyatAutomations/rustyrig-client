// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_PSKREPORTER_H
#define RRCLIENT_MAP_PSKREPORTER_H
#include <glib.h>
typedef struct {
   char sender[40],receiver[40], sender_grid[12],receiver_grid[12],mode[24];
   guint64 frequency_hz;
   gint64 reported_at;
   double sender_lat,sender_lon,receiver_lat,receiver_lon;
} rr_map_psk_path_t;
typedef struct { GArray *paths; gint64 oldest,newest; } rr_map_psk_t;
rr_map_psk_t *rr_map_psk_parse(const char *xml,gsize len,gint64 now,const char *wanted_call);
void rr_map_psk_free(rr_map_psk_t *p);
#endif
