// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_IONO_MODEL_H
#define RRCLIENT_MAP_IONO_MODEL_H
#include <glib.h>
/* KC2G's GeoJSON is a model NOWCAST, not measurements. Contour properties
 * have a numeric "level-value" in MHz. Caller owns parsed path data. */
typedef struct { double lon,lat; } rr_map_iono_position;
typedef struct { guint start,count; double mhz; } rr_map_iono_contour;
typedef struct {
   GArray *points;   /* rr_map_iono_position */
   GArray *contours; /* rr_map_iono_contour */
} rr_map_iono_model;
rr_map_iono_model *rr_map_iono_model_parse(const char *json,gsize len);
void rr_map_iono_model_free(rr_map_iono_model *model);
#endif
