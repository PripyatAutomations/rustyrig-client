// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.wms.h>
#include <assert.h>
#include <string.h>
int main(void) {
   const char *endpoint="https://nowcoast.noaa.gov/geoserver/observations/weather_radar/ows";
   gchar *url=rr_map_wms_getmap_url(endpoint,"radar:reflectivity",
                            1024,512,-180,-90,180,90);
   assert(url && g_str_has_prefix(url,endpoint));
   assert(strstr(url,"VERSION=1.1.1"));
   assert(strstr(url,"LAYERS=radar:reflectivity"));
   assert(strstr(url,"SRS=EPSG%3A4326"));
   assert(strstr(url,"BBOX=-180%2C-90%2C180%2C90"));
   assert(strstr(url,"WIDTH=1024&HEIGHT=512"));
   g_free(url);
   assert(!rr_map_wms_getmap_url("http://example.com","1",1024,512,-180,-90,180,90));
   assert(!rr_map_wms_getmap_url("https://example.com","1",0,512,-180,-90,180,90));
   assert(!rr_map_wms_getmap_url("https://example.com","1",512,512,30,-90,20,90));
   assert(!rr_map_wms_getmap_url("https://example.com","1",512,512,-180,-91,180,90));
   assert(!rr_map_wms_getmap_url("https://example.com?foo=bar","1",512,512,-180,-90,180,90));
   return 0;
}
