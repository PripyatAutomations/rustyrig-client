// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.quakes.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <string.h>
static gboolean value(dict *d,const char *key,double min,double max,double *out) {
   switch(dict_get_type(d,key)) {
   case VAL_DOUBLE:case VAL_FLOAT:case VAL_INT:case VAL_UINT:
   case VAL_LONG:case VAL_ULONG:case VAL_LLONG:case VAL_ULLONG:break;
   default:return FALSE;
   }
   double number=dict_get_double(d,key,NAN);
   if(!isfinite(number)||number<min||number>max)return FALSE;
   *out=number;
   return TRUE;
}
void rr_map_quakes_free(rr_map_quakes_t *result) {
   if(!result)return;
   if(result->events)g_array_unref(result->events);
   g_free(result);
}
rr_map_quakes_t *rr_map_quakes_parse(const char *data,gsize size) {
   if(!data||!size||size>4u*1024u*1024u||memchr(data,0,size))return NULL;
   const char *p=data;
   while(g_ascii_isspace(*p))p++;
   if(*p!='{')return NULL;
   dict *d=json2dict(data);
   if(!d)return NULL;
   const char *type=dict_get(d,"type",NULL);
   if(!type || strcmp(type,"FeatureCollection")) {dict_free(d);return NULL;}
   rr_map_quakes_t *result=g_new0(rr_map_quakes_t,1);
   result->events=g_array_new(FALSE,FALSE,sizeof(rr_map_quake_t));
   for(guint i=0;i<800;i++) {
      char key[128];
      g_snprintf(key,sizeof(key),"features[%u].type",i);
      const char *feature=dict_get(d,key,NULL);
      if(!feature)break;
      if(strcmp(feature,"Feature"))goto invalid;
      g_snprintf(key,sizeof(key),"features[%u].geometry.type",i);
      const char *geom=dict_get(d,key,NULL);
      if(!geom || strcmp(geom,"Point"))continue;
      rr_map_quake_t q={0};
      g_snprintf(key,sizeof(key),"features[%u].geometry.coordinates[0]",i);
      if(!value(d,key,-180,180,&q.longitude))continue;
      g_snprintf(key,sizeof(key),"features[%u].geometry.coordinates[1]",i);
      if(!value(d,key,-90,90,&q.latitude))continue;
      g_snprintf(key,sizeof(key),"features[%u].properties.mag",i);
      if(!value(d,key,-2,10,&q.magnitude))continue;
      g_snprintf(key,sizeof(key),"features[%u].geometry.coordinates[2]",i);
      if(!value(d,key,-30,800,&q.depth_km))q.depth_km=NAN;
      g_snprintf(key,sizeof(key),"features[%u].properties.time",i);
      double ms=0;
      if(!value(d,key,0,4102444800000.,&ms))continue;
      q.origin_utc=(gint64)(ms/1000.);
      g_snprintf(key,sizeof(key),"features[%u].properties.place",i);
      const char *place=dict_get(d,key,"Unknown location");
      g_strlcpy(q.place,place,sizeof(q.place));
      g_array_append_val(result->events,q);
   }
   dict_free(d);
   return result;
invalid:
   dict_free(d);
   rr_map_quakes_free(result);
   return NULL;
}
