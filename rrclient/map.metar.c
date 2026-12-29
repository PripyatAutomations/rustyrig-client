// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.metar.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
static gboolean number(dict *d,const char *key,double low,double high,double *out) {
   val_type_t t=dict_get_type(d,key);
   if(t!=VAL_DOUBLE && t!=VAL_FLOAT && t!=VAL_INT && t!=VAL_UINT &&
      t!=VAL_LONG && t!=VAL_ULONG && t!=VAL_LLONG && t!=VAL_ULLONG)
      return FALSE;
   double v=dict_get_double(d,key,NAN);
   if(!isfinite(v) || v<low || v>high)return FALSE;
   *out=v;
   return TRUE;
}
rr_map_metar_snapshot_t *rr_map_metar_parse(const char *json,gsize bytes) {
   if(!json || !bytes || bytes>2u*1024u*1024u || memchr(json,0,bytes))return NULL;
   /* Reject successful-looking error objects and HTML responses. The AWC
    * observation API contract is a root array of station objects. */
   const char *p=json;
   while(*p && g_ascii_isspace(*p))p++;
   if(*p!='[')return NULL;
   dict *d=json2dict(json);
   if(!d)return NULL;
   rr_map_metar_snapshot_t *s=g_new0(rr_map_metar_snapshot_t,1);
   s->stations=g_array_new(FALSE,FALSE,sizeof(rr_map_metar_station_t));
   for(unsigned i=0;i<400;i++) {
      char key[64];
      rr_map_metar_station_t station={0};
      g_snprintf(key,sizeof(key),"[%u].icaoId",i);
      const char *icao=dict_get(d,key,NULL);
      if(!icao) {
         /* AWC returns a root JSON array; an absent first element indicates
          * a response schema mismatch, not an empty successful dataset. */
         if(!i && dict_get_type(d,"[0].lat")!=VAL_END)goto fail;
         break;
      }
      if(strlen(icao)<3 || strlen(icao)>8)goto fail;
      for(const char *p=icao;*p;p++)
         if(!g_ascii_isalnum(*p))goto fail;
      g_strlcpy(station.icao,icao,sizeof(station.icao));
      g_snprintf(key,sizeof(key),"[%u].lat",i);
      if(!number(d,key,-90,90,&station.latitude))goto fail;
      g_snprintf(key,sizeof(key),"[%u].lon",i);
      if(!number(d,key,-180,180,&station.longitude))goto fail;
      g_snprintf(key,sizeof(key),"[%u].temp",i);
      station.has_temperature=number(d,key,-100,70,&station.temperature_c);
      g_snprintf(key,sizeof(key),"[%u].wspd",i);
      station.has_wind=number(d,key,0,300,&station.wind_knots);
      g_snprintf(key,sizeof(key),"[%u].wdir",i);
      if(station.has_wind && !number(d,key,0,360,&station.wind_degrees))
         station.wind_degrees=NAN;
      g_array_append_val(s->stations,station);
   }
   dict_free(d);
   return s;
fail:
   dict_free(d);rr_map_metar_free(s);return NULL;
}
void rr_map_metar_free(rr_map_metar_snapshot_t *s) {
   if(!s)return;
   if(s->stations)g_array_unref(s->stations);
   g_free(s);
}
