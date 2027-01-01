// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.providers.h>
#include <string.h>

/* Initial policy catalog. Only local geometry and already integrated GTK
 * adapters are marked implemented; remaining providers require real fetch,
 * normalization, rendering, failure states and licensing review before enable. */
static const rr_map_provider_desc_t providers[] = {
   {RR_MAP_LAYER_ALERTS,     "weather.alerts",  "NOAA weather alerts",   "NOAA/NWS",             RR_MAP_PROVIDER_HTTP_JSON,   120, 120, false, true},
   {RR_MAP_LAYER_NEXRAD,     "weather.nexrad",  "NEXRAD radar",          "NOAA nowCOAST",        RR_MAP_PROVIDER_HTTP_RASTER, 300, 300, false, true},
   {RR_MAP_LAYER_APRS,       "ham.aprs",        "APRS-IS stations",      "APRS-IS",              RR_MAP_PROVIDER_STREAM,      0,   0, false, false},
   {RR_MAP_LAYER_MAIDENHEAD, "ham.maidenhead",  "Maidenhead grid",       "Calculated locally",   RR_MAP_PROVIDER_LOCAL,       0,   0, false, true},
   {RR_MAP_LAYER_REPEATERS,  "ham.repeaters",   "Repeaters",             "Open Repeater",        RR_MAP_PROVIDER_HTTP_JSON, 86400,3600,true, false},
   {RR_MAP_LAYER_AURORA,     "space.aurora",    "Auroral oval",          "NOAA/SWPC",            RR_MAP_PROVIDER_HTTP_JSON,   900, 300, false, true},
   {RR_MAP_LAYER_GLOTEC,     "space.glotec",    "GloTEC ionosphere",     "NOAA/SWPC",            RR_MAP_PROVIDER_HTTP_JSON,   600, 600, false, false},
   {RR_MAP_LAYER_GREYLINE,   "space.greyline",  "Greyline terminator",   "Calculated locally",   RR_MAP_PROVIDER_LOCAL,        60,  60, false, true},
   {RR_MAP_LAYER_GOES,       "weather.goes",    "GOES satellite",        "NOAA nowCOAST",        RR_MAP_PROVIDER_HTTP_RASTER, 600, 300, false, true},
   {RR_MAP_LAYER_WIND_TEMP,  "weather.wind",    "Wind and temperature",  "Open-Meteo",           RR_MAP_PROVIDER_HTTP_JSON,  3600,1800,false, false},
   {RR_MAP_LAYER_METAR,      "weather.metar",   "METAR observations",    "Aviation Weather Ctr", RR_MAP_PROVIDER_HTTP_JSON,  1800, 300, false, true},
   {RR_MAP_LAYER_DRAP,       "space.drap",      "HF absorption (D-RAP)","NOAA/SWPC",            RR_MAP_PROVIDER_HTTP_RASTER, 300, 300, false, true},
   {RR_MAP_LAYER_SOLAR,      "space.solar",     "Solar indices",         "NOAA/SWPC",            RR_MAP_PROVIDER_STATUS,      300, 300, false, true},
   {RR_MAP_LAYER_DX_RBN,     "ham.dxrbn",       "DX spots / RBN",        "DX cluster / RBN",     RR_MAP_PROVIDER_STREAM,        0,   0, false, false},
   {RR_MAP_LAYER_POTA_SOTA,  "ham.potasota",    "POTA activators",       "Parks on the Air",     RR_MAP_PROVIDER_HTTP_JSON,   300, 300, false, true},
   {RR_MAP_LAYER_GLOBAL_IR,  "weather.global_ir","Global infrared mosaic", "NOAA nowCOAST",      RR_MAP_PROVIDER_HTTP_RASTER,3600,1800,false, true},
   {RR_MAP_LAYER_LOCAL_WSPR, "ham.wspr_local",  "Locally heard WSPR",    "Local modem decodes",  RR_MAP_PROVIDER_LOCAL,       0,   0, false, true},
   {RR_MAP_LAYER_LOCAL_FT,   "ham.ft_local",    "Locally heard FT8/FT4", "Local modem decodes",  RR_MAP_PROVIDER_LOCAL,       0,   0, false, true},
   {RR_MAP_LAYER_USGS_QUAKES,"geo.usgs_quakes", "USGS earthquakes",     "USGS",                 RR_MAP_PROVIDER_HTTP_JSON, 900,300,false,true},
   {RR_MAP_LAYER_PSKREPORTER,"ham.pskreporter","PSK Reporter paths",  "PSK Reporter",         RR_MAP_PROVIDER_HTTP_JSON,300,300,false,true},
   {RR_MAP_LAYER_EONET_OTHER, "nasa.eonet.other", "NASA other events",  "NASA EONET",            RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_EONET_FIRES, "nasa.eonet.wildfires","NASA wildfires",  "NASA EONET",            RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_EONET_VOLCANOES,"nasa.eonet.volcanoes","NASA volcanoes","NASA EONET",         RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_EONET_STORMS,"nasa.eonet.storms","NASA severe storms","NASA EONET",           RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_EONET_FLOODS,"nasa.eonet.floods","NASA floods",        "NASA EONET",            RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_EONET_LANDSLIDES,"nasa.eonet.landslides","NASA landslides","NASA EONET",       RR_MAP_PROVIDER_HTTP_JSON,3600,900,false,true},
   {RR_MAP_LAYER_IONO_MUF_MARKERS,"space.iono.muf3000.markers","Ionosonde MUF3000 observations","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true},
   {RR_MAP_LAYER_IONO_FOF2_MARKERS,"space.iono.fof2.markers","Ionosonde foF2 observations","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true},
   {RR_MAP_LAYER_IONO_MUF_COVERAGE,"space.iono.muf3000.coverage","Interpolated MUF3000 coverage","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true},
   {RR_MAP_LAYER_IONO_FOF2_COVERAGE,"space.iono.fof2.coverage","Interpolated foF2 coverage","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true},
   {RR_MAP_LAYER_IONO_MUF_MODEL,"space.iono.muf3000.model","KC2G modeled MUF contours","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true},
   {RR_MAP_LAYER_IONO_FOF2_MODEL,"space.iono.fof2.model","KC2G modeled foF2 contours","KC2G / GIRO",RR_MAP_PROVIDER_HTTP_JSON,900,300,false,true}
};
_Static_assert(sizeof(providers)/sizeof(providers[0]) == RR_MAP_LAYER_PROVIDER_COUNT,
               "provider registry and IDs out of sync");

size_t rr_map_provider_count(void) {
   return sizeof(providers)/sizeof(providers[0]);
}
const rr_map_provider_desc_t *rr_map_provider_get(rr_map_provider_id_t id) {
   if ((unsigned)id >= rr_map_provider_count()) return NULL;
   return &providers[id];
}
const rr_map_provider_desc_t *rr_map_provider_find(const char *key) {
   if (!key) return NULL;
   for (size_t i = 0; i < rr_map_provider_count(); i++)
      if (!strcmp(key, providers[i].key)) return &providers[i];
   return NULL;
}
uint32_t rr_map_provider_refresh_seconds(rr_map_provider_id_t id,
                                         uint32_t requested_seconds) {
   const rr_map_provider_desc_t *p = rr_map_provider_get(id);
   if (!p) return 0;
   if (p->kind == RR_MAP_PROVIDER_STREAM) return 0;
   if (p->kind == RR_MAP_PROVIDER_LOCAL && !p->refresh_seconds) return 0;
   if (!requested_seconds) return p->refresh_seconds;
   return requested_seconds < p->minimum_seconds ? p->minimum_seconds : requested_seconds;
}
