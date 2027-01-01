// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_PROVIDERS_H
#define RRCLIENT_MAP_PROVIDERS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Headless map-provider catalog. Source availability is deliberately distinct
 * from visibility: an unimplemented adapter must never appear operational. */
typedef enum {
   RR_MAP_PROVIDER_LOCAL,
   RR_MAP_PROVIDER_HTTP_JSON,
   RR_MAP_PROVIDER_HTTP_RASTER,
   RR_MAP_PROVIDER_STREAM,
   RR_MAP_PROVIDER_STATUS
} rr_map_provider_kind_t;

typedef enum {
   RR_MAP_LAYER_ALERTS,
   RR_MAP_LAYER_NEXRAD,
   RR_MAP_LAYER_APRS,
   RR_MAP_LAYER_MAIDENHEAD,
   RR_MAP_LAYER_REPEATERS,
   RR_MAP_LAYER_AURORA,
   RR_MAP_LAYER_GLOTEC,
   RR_MAP_LAYER_GREYLINE,
   RR_MAP_LAYER_GOES,
   RR_MAP_LAYER_WIND_TEMP,
   RR_MAP_LAYER_METAR,
   RR_MAP_LAYER_DRAP,
   RR_MAP_LAYER_SOLAR,
   RR_MAP_LAYER_DX_RBN,
   RR_MAP_LAYER_POTA_SOTA,
   RR_MAP_LAYER_GLOBAL_IR,
   RR_MAP_LAYER_LOCAL_WSPR,
   RR_MAP_LAYER_LOCAL_FT,
   RR_MAP_LAYER_USGS_QUAKES,
   /* Append only: provider enum IDs are stable for existing consumers. */
   RR_MAP_LAYER_PSKREPORTER,
   RR_MAP_LAYER_EONET_OTHER,
   RR_MAP_LAYER_EONET_FIRES,
   RR_MAP_LAYER_EONET_VOLCANOES,
   RR_MAP_LAYER_EONET_STORMS,
   RR_MAP_LAYER_EONET_FLOODS,
   RR_MAP_LAYER_EONET_LANDSLIDES,
   RR_MAP_LAYER_IONO_MUF_MARKERS,
   RR_MAP_LAYER_IONO_FOF2_MARKERS,
   RR_MAP_LAYER_IONO_MUF_COVERAGE,
   RR_MAP_LAYER_IONO_FOF2_COVERAGE,
   RR_MAP_LAYER_IONO_MUF_MODEL,
   RR_MAP_LAYER_IONO_FOF2_MODEL,
   RR_MAP_LAYER_PROVIDER_COUNT
} rr_map_provider_id_t;

typedef struct {
   rr_map_provider_id_t id;
   const char *key;                 /* stable persisted identity */
   const char *name;
   const char *attribution;
   rr_map_provider_kind_t kind;
   uint32_t refresh_seconds;       /* 0 means event-driven/local */
   uint32_t minimum_seconds;       /* never poll faster than this */
   bool requires_credentials;
   bool adapter_implemented;       /* not a health/online indicator */
} rr_map_provider_desc_t;

const rr_map_provider_desc_t *rr_map_provider_get(rr_map_provider_id_t id);
const rr_map_provider_desc_t *rr_map_provider_find(const char *key);
size_t rr_map_provider_count(void);

/* Safely enforce source limits even on corrupted persisted preferences. */
uint32_t rr_map_provider_refresh_seconds(rr_map_provider_id_t id,
                                         uint32_t requested_seconds);
#endif
