// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_WMS_H
#define RRCLIENT_MAP_WMS_H
#include <glib.h>
/* Compose an OGC WMS 1.1.1 GetMap URL for an equirectangular map raster.
 * The caller must select a layer advertised by GetCapabilities. SRS 4326
 * uses longitude,latitude ordering in WMS 1.1.1 (unlike WMS 1.3.0).
 * The returned string is newly allocated and must be freed with g_free. */
gchar *rr_map_wms_getmap_url(const char *https_endpoint,
                             const char *layer,
                             unsigned width, unsigned height,
                             double west, double south,
                             double east, double north);
#endif
