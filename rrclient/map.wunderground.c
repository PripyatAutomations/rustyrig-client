// SPDX-License-Identifier: GPL-2.0-only
/* The Weather Company / Weather Underground PWS Current Conditions API.
 * https://www.wunderground.com/pws-api/observations/current-conditions */
#include <rrclient/map.wunderground.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <string.h>
gboolean rr_map_wu_station_valid(const char *id) {
   if(!id || !*id || strlen(id)>45)return FALSE;
   for(const unsigned char *p=(const unsigned char *)id;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='-' && *p!='_')return FALSE;
   return TRUE;
}
static gboolean number(dict *d,const char *name,double min,double max,double *value) {
   val_type_t t=dict_get_type(d,name);
   if(t!=VAL_DOUBLE && t!=VAL_FLOAT && t!=VAL_INT && t!=VAL_UINT &&
      t!=VAL_LONG && t!=VAL_ULONG && t!=VAL_LLONG && t!=VAL_ULLONG)
      return FALSE;
   double n=dict_get_double(d,name,NAN);
   if(!isfinite(n) || n<min || n>max)return FALSE;
   *value=n;return TRUE;
}
gboolean rr_map_wu_parse(const char *json,gsize length,gint64 now,
                         const char *station_id,rr_map_wu_observation_t *out) {
   if(!out || !rr_map_wu_station_valid(station_id) ||
      !json || length<20 || length>512*1024 ||
      memchr(json,0,length) || !g_utf8_validate(json,length,NULL))return FALSE;
   dict *d=json2dict(json);
   if(!d)return FALSE;
   rr_map_wu_observation_t p={0};
   const char *reported=dict_get(d,"observations[0].stationID",NULL);
   double epoch=0.,lat=0.,lon=0.,qc=0.;
   gboolean valid=reported && !g_ascii_strcasecmp(reported,station_id) &&
      number(d,"observations[0].epoch",1.,4102444800.,&epoch) &&
      number(d,"observations[0].lat",-90.,90.,&lat) &&
      number(d,"observations[0].lon",-180.,180.,&lon);
   if(valid) {
      /* The provider says a record expires after 60 minutes. Enforce it
       * here rather than equating response arrival with observation age. */
      p.observed_at=(gint64)epoch;
      valid=p.observed_at<=now+300 && now-p.observed_at<=3600;
   }
   if(valid && number(d,"observations[0].qcStatus",-1.,1.,&qc) && qc==0.)
      valid=FALSE; /* provider explicitly flagged the report */
   if(valid) {
      p.lat=lat;p.lon=lon;
      g_strlcpy(p.station,reported,sizeof(p.station));
      g_strlcpy(p.neighborhood,dict_get(d,"observations[0].neighborhood",""),
                sizeof(p.neighborhood));
      p.has_temperature=number(d,"observations[0].metric.temp",-100.,65.,
                                &p.temperature_c);
      p.has_humidity=number(d,"observations[0].humidity",0.,100.,
                             &p.humidity);
      p.has_wind=number(d,"observations[0].metric.windSpeed",0.,500.,
                        &p.wind_kmh);
      (void)number(d,"observations[0].winddir",0.,360.,&p.wind_direction);
      /* At least one real measurement is required to plot the station. */
      valid=p.has_temperature || p.has_humidity || p.has_wind;
   }
   dict_free(d);
   if(valid)*out=p;
   return valid;
}
