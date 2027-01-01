// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.iono-model.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
/* Bounded, headless GeoJSON contour reader. Uses RustyAxe's flattened
 * JSON keys for LineString/MultiLineString and polygon boundaries. */
#define MAX_FEATURES 2048u
#define MAX_LINES 8192u
#define MAX_POINTS 131072u
static gboolean num(dict *d,const char *key,double lo,double hi,double *out) {
   val_type_t t=dict_get_type(d,key);
   if(t!=VAL_INT && t!=VAL_UINT && t!=VAL_LONG && t!=VAL_ULONG &&
      t!=VAL_LLONG && t!=VAL_ULLONG && t!=VAL_FLOAT &&
      t!=VAL_DOUBLE && t!=VAL_FLOATP && t!=VAL_DOUBLEP)return FALSE;
   double n=dict_get_double(d,key,NAN);
   if(!isfinite(n) || n<lo || n>hi)return FALSE;
   *out=n;return TRUE;
}
static gboolean add_line(dict *d,rr_map_iono_model *m,
                         const char *prefix,double mhz) {
   guint start=m->points->len;
   for(guint i=0;i<MAX_POINTS;i++) {
      char key[192];
      double lon,lat;
      g_snprintf(key,sizeof(key),"%s[%u][0]",prefix,i);
      if(dict_get_type(d,key)==VAL_END)break;
      if(!num(d,key,-180.,180.,&lon))return FALSE;
      g_snprintf(key,sizeof(key),"%s[%u][1]",prefix,i);
      if(!num(d,key,-90.,90.,&lat))return FALSE;
      if(m->points->len>=MAX_POINTS)return FALSE;
      rr_map_iono_position p={lon,lat};
      g_array_append_val(m->points,p);
   }
   guint count=m->points->len-start;
   if(count<2) {
      g_array_set_size(m->points,start);
      return TRUE;
   }
   if(m->contours->len>=MAX_LINES)return FALSE;
   rr_map_iono_contour c={start,count,mhz};
   g_array_append_val(m->contours,c);
   return TRUE;
}
rr_map_iono_model *rr_map_iono_model_parse(const char *json,gsize len) {
   if(!json || len<20 || len>8u*1024u*1024u || memchr(json,0,len) ||
      !g_utf8_validate(json,len,NULL))return NULL;
   char *str=g_strndup(json,len);
   dict *d=json2dict(str);
   g_free(str);
   if(!d)return NULL;
   if(g_strcmp0(dict_get(d,"type",NULL),"FeatureCollection")) {
      dict_free(d);return NULL;
   }
   rr_map_iono_model *m=g_new0(rr_map_iono_model,1);
   m->points=g_array_new(FALSE,FALSE,sizeof(rr_map_iono_position));
   m->contours=g_array_new(FALSE,FALSE,sizeof(rr_map_iono_contour));
   for(guint i=0;i<MAX_FEATURES;i++) {
      char key[192],prefix[128];
      g_snprintf(prefix,sizeof(prefix),"features[%u]",i);
      g_snprintf(key,sizeof(key),"%s.type",prefix);
      if(dict_get_type(d,key)==VAL_END)break;
      if(g_strcmp0(dict_get(d,key,NULL),"Feature"))goto fail;
      g_snprintf(key,sizeof(key),"%s.properties.level-value",prefix);
      double mhz;
      if(!num(d,key,0.,100.,&mhz))continue;
      g_snprintf(key,sizeof(key),"%s.geometry.type",prefix);
      const char *geometry=dict_get(d,key,NULL);
      if(!geometry)continue;
      g_snprintf(key,sizeof(key),"%s.geometry.coordinates",prefix);
      if(!strcmp(geometry,"LineString")) {
         if(!add_line(d,m,key,mhz))goto fail;
      } else if(!strcmp(geometry,"MultiLineString") ||
                !strcmp(geometry,"Polygon")) {
         for(guint line=0;line<MAX_LINES;line++) {
            char sub[192],first[192];
            g_snprintf(sub,sizeof(sub),"%s[%u]",key,line);
            g_snprintf(first,sizeof(first),"%s[0][0]",sub);
            if(dict_get_type(d,first)==VAL_END)break;
            if(!add_line(d,m,sub,mhz))goto fail;
         }
      } else if(!strcmp(geometry,"MultiPolygon")) {
         /* Nested polygon/ring arrays. */
         for(guint polygon=0;polygon<MAX_LINES;polygon++) {
            char pp[192],probe[192];
            g_snprintf(pp,sizeof(pp),"%s[%u]",key,polygon);
            g_snprintf(probe,sizeof(probe),"%s[0][0][0]",pp);
            if(dict_get_type(d,probe)==VAL_END)break;
            for(guint line=0;line<MAX_LINES;line++) {
               char sub[192],first[192];
               g_snprintf(sub,sizeof(sub),"%s[%u]",pp,line);
               g_snprintf(first,sizeof(first),"%s[0][0]",sub);
               if(dict_get_type(d,first)==VAL_END)break;
               if(!add_line(d,m,sub,mhz))goto fail;
            }
         }
      }
   }
   dict_free(d);
   if(!m->contours->len) {rr_map_iono_model_free(m);return NULL;}
   return m;
fail:
   dict_free(d);
   rr_map_iono_model_free(m);
   return NULL;
}
void rr_map_iono_model_free(rr_map_iono_model *m) {
   if(!m)return;
   if(m->points)g_array_unref(m->points);
   if(m->contours)g_array_unref(m->contours);
   g_free(m);
}
