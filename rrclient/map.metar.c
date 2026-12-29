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
/* Only derive a pictogram from fields present in the decoded METAR.
 * wxString lists present weather (TS, RA, SN, FG, etc). With no significant
 * weather, cloud cover supplies the neutral/cloud/clear condition.
 * An absent code and absent cover must remain UNKNOWN, never "sunny". */
static rr_map_metar_weather_t metar_weather(const char *wx,const char *cover) {
   if(wx && *wx) {
      if(strstr(wx,"TS"))return RR_MAP_METAR_WEATHER_THUNDER;
      if(strstr(wx,"SN") || strstr(wx,"SG") || strstr(wx,"PL") ||
         strstr(wx,"IC"))return RR_MAP_METAR_WEATHER_SNOW;
      if(strstr(wx,"RA") || strstr(wx,"DZ") || strstr(wx,"GR") ||
         strstr(wx,"GS"))return RR_MAP_METAR_WEATHER_RAIN;
      if(strstr(wx,"FG") || strstr(wx,"BR") || strstr(wx,"HZ") ||
         strstr(wx,"FU") || strstr(wx,"DU"))return RR_MAP_METAR_WEATHER_FOG;
   }
   if(cover && *cover) {
      if(!strcmp(cover,"OVC") || !strcmp(cover,"BKN") ||
         !strcmp(cover,"VV"))return RR_MAP_METAR_WEATHER_CLOUDY;
      if(!strcmp(cover,"SCT") || !strcmp(cover,"FEW"))
         return RR_MAP_METAR_WEATHER_PARTLY_CLOUDY;
      if(!strcmp(cover,"CLR") || !strcmp(cover,"SKC") ||
         !strcmp(cover,"NSC") || !strcmp(cover,"NCD"))
         return RR_MAP_METAR_WEATHER_CLEAR;
   }
   return RR_MAP_METAR_WEATHER_UNKNOWN;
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
      double timestamp=0.;
      g_snprintf(key,sizeof(key),"[%u].obsTime",i);
      if(number(d,key,946684800.,4102444800.,&timestamp))
         station.observed_at=(gint64)timestamp;
      g_snprintf(key,sizeof(key),"[%u].wxString",i);
      const char *wx=dict_get(d,key,NULL);
      g_snprintf(key,sizeof(key),"[%u].cover",i);
      const char *cover=dict_get(d,key,NULL);
      /* Cloud-layer coverage is nested in many AWC responses. */
      if(!cover || !*cover) {
         g_snprintf(key,sizeof(key),"[%u].clouds[0].cover",i);
         cover=dict_get(d,key,NULL);
      }
      if(wx && strlen(wx)<sizeof(station.weather_code))
         g_strlcpy(station.weather_code,wx,sizeof(station.weather_code));
      if(cover && strlen(cover)<sizeof(station.cloud_cover))
         g_strlcpy(station.cloud_cover,cover,sizeof(station.cloud_cover));
      station.weather=metar_weather(station.weather_code,station.cloud_cover);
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
