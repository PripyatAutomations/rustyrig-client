// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.wms.h>
#include <math.h>
#include <string.h>
gchar *rr_map_wms_getmap_url(const char *endpoint,const char *layer,
                             unsigned width,unsigned height,
                             double west,double south,
                             double east,double north) {
   if(!endpoint || !layer || !g_str_has_prefix(endpoint,"https://") ||
      !*layer || width<1 || height<1 || width>4096 || height>4096 ||
      !isfinite(west) || !isfinite(south) ||
      !isfinite(east) || !isfinite(north) ||
      west< -180. || east>180. || west>=east ||
      south< -90. || north>90. || south>=north ||
      strchr(endpoint,'?') || strchr(endpoint,'#') ||
      strchr(endpoint,'@') || strchr(endpoint,' ') ||
      strchr(layer,'\n') || strchr(layer,'\r'))return NULL;
   /* Escape the layer name, not the trusted fixed endpoint. */
   gchar *escaped=g_uri_escape_string(layer,"_:-.",FALSE);
   if(!escaped)return NULL;
   gchar west_text[G_ASCII_DTOSTR_BUF_SIZE],south_text[G_ASCII_DTOSTR_BUF_SIZE];
   gchar east_text[G_ASCII_DTOSTR_BUF_SIZE],north_text[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(west_text,sizeof(west_text),west);
   g_ascii_dtostr(south_text,sizeof(south_text),south);
   g_ascii_dtostr(east_text,sizeof(east_text),east);
   g_ascii_dtostr(north_text,sizeof(north_text),north);
   gchar *url=g_strdup_printf(
      "%s?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap"
      "&LAYERS=%s&STYLES=&FORMAT=image%%2Fpng"
      "&TRANSPARENT=TRUE&SRS=EPSG%%3A4326"
      "&BBOX=%s%%2C%s%%2C%s%%2C%s&WIDTH=%u&HEIGHT=%u",
      endpoint,escaped,west_text,south_text,east_text,north_text,
      width,height);
   g_free(escaped);
   return url;
}
