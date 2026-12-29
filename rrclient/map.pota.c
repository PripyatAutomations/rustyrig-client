// SPDX-License-Identifier: GPL-2.0-only
/* POTA live spots: https://api.pota.app/spot/activator
 * Coordinates are park reference positions, NOT GPS fixes of operators.
 */
#include <rrclient/map.pota.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <string.h>

static gboolean rr_pota_double(dict *d,const char *key,double lo,double hi,double *out) {
   const int type=dict_get_type(d,key);
   if(type!=VAL_DOUBLE && type!=VAL_FLOAT && type!=VAL_INT &&
      type!=VAL_UINT && type!=VAL_LONG && type!=VAL_ULONG &&
      type!=VAL_LLONG && type!=VAL_ULLONG)return FALSE;
   double value=dict_get_double(d,key,NAN);
   if(!isfinite(value) || value<lo || value>hi)return FALSE;
   *out=value;return TRUE;
}
static gint64 rr_pota_time(const char *iso) {
   if(!iso || !*iso)return 0;
   GTimeZone *utc=g_time_zone_new_utc();
   GDateTime *stamp=g_date_time_new_from_iso8601(iso,utc);
   g_time_zone_unref(utc);
   if(!stamp)return 0;
   gint64 timestamp=g_date_time_to_unix(stamp);
   g_date_time_unref(stamp);
   return timestamp;
}
void rr_map_pota_free(rr_map_pota_t *snapshot) {
   if(!snapshot)return;
   if(snapshot->spots)g_array_unref(snapshot->spots);
   g_free(snapshot);
}
rr_map_pota_t *rr_map_pota_parse(const char *body,gsize length,gint64 now) {
   if(!body || length<2 || length>2*1024*1024 ||
      memchr(body,0,length) || !g_utf8_validate(body,length,NULL))return NULL;
   const char *cursor=body;
   while(g_ascii_isspace(*cursor))cursor++;
   if(*cursor!='[')return NULL;
   dict *d=json2dict(body);
   if(!d)return NULL;
   rr_map_pota_t *snapshot=g_new0(rr_map_pota_t,1);
   snapshot->spots=g_array_new(FALSE,FALSE,sizeof(rr_map_pota_spot_t));
   for(guint i=0;i<1500;i++) {
      char key[120];
      g_snprintf(key,sizeof(key),"[%u].activator",i);
      const char *call=dict_get(d,key,NULL);
      if(!call) {
         if(!i && dict_get_type(d,"[0].reference")!=VAL_END)
            goto invalid_schema;
         break;
      }
      if(!*call || strlen(call)>=40)continue;
      rr_map_pota_spot_t spot={0};
      g_snprintf(key,sizeof(key),"[%u].latitude",i);
      if(!rr_pota_double(d,key,-90.,90.,&spot.latitude))continue;
      g_snprintf(key,sizeof(key),"[%u].longitude",i);
      if(!rr_pota_double(d,key,-180.,180.,&spot.longitude))continue;
      g_snprintf(key,sizeof(key),"[%u].spotTime",i);
      const char *when=dict_get(d,key,"");
      spot.observed_at=rr_pota_time(when);
      if(spot.observed_at<=0 || spot.observed_at>now+300 ||
         now-spot.observed_at>3600)continue;
      g_snprintf(key,sizeof(key),"[%u].expire",i);
      double expiry=0.;
      /* POTA's 'expire' is the remaining lifetime at download time,
       * NOT an age measured from spotTime. The supplied `now` is the
       * download timestamp, also used when loading the cached response. */
      if(!rr_pota_double(d,key,0.,86400.,&expiry) || expiry<=0.)continue;
      spot.expires_at=now+(gint64)expiry;
      g_snprintf(key,sizeof(key),"[%u].invalid",i);
      const char *invalid=dict_get(d,key,NULL);
      if(invalid && *invalid && g_ascii_strcasecmp(invalid,"null"))
         continue;
      g_snprintf(key,sizeof(key),"[%u].comments",i);
      const char *comments=dict_get(d,key,"");
      if(comments && (g_strrstr(comments,"QRT") || g_strrstr(comments,"qrt")))
         continue;
      g_snprintf(key,sizeof(key),"[%u].frequency",i);
      const char *freq=dict_get(d,key,"");
      if(freq && *freq) {
         gchar *end=NULL;
         double value=g_ascii_strtod(freq,&end);
         if(end!=freq && !*end && isfinite(value) &&
            value>0. && value<2000000.)spot.frequency_khz=value;
      }
      g_snprintf(key,sizeof(key),"[%u].reference",i);
      const char *park=dict_get(d,key,"");
      if(!park || !*park || strlen(park)>=sizeof(spot.park))continue;
      g_strlcpy(spot.call,call,sizeof(spot.call));
      g_strlcpy(spot.park,park,sizeof(spot.park));
      g_snprintf(key,sizeof(key),"[%u].name",i);
      g_strlcpy(spot.name,dict_get(d,key,"Park"),sizeof(spot.name));
      g_snprintf(key,sizeof(key),"[%u].mode",i);
      g_strlcpy(spot.mode,dict_get(d,key,""),sizeof(spot.mode));
      g_snprintf(key,sizeof(key),"[%u].source",i);
      g_strlcpy(spot.source,dict_get(d,key,"POTA"),sizeof(spot.source));
      g_snprintf(key,sizeof(key),"[%u].spotter",i);
      g_strlcpy(spot.spotter,dict_get(d,key,""),sizeof(spot.spotter));
      g_array_append_val(snapshot->spots,spot);
   }
   dict_free(d);
   return snapshot;
invalid_schema:
   dict_free(d);
   rr_map_pota_free(snapshot);
   return NULL;
}
