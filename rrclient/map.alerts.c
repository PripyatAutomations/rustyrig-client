// SPDX-License-Identifier: GPL-2.0-only
/* NWS GeoJSON alert snapshots, parsed using librustyaxe's native GeoJSON API. */
#include <rrclient/map.alerts.h>
#include <librustyaxe/json.h>
#include <stdlib.h>
#include <string.h>

static void feature_free(gpointer ptr) {
   rr_map_alert_feature_t *f=ptr;
   if(!f)return;
   g_free(f->event);g_free(f->headline);g_free(f);
}
void rr_map_alerts_free(rr_map_alerts_t *s) {
   if(!s)return;
   if(s->points)g_array_unref(s->points);
   if(s->rings)g_array_unref(s->rings);
   if(s->features)g_ptr_array_unref(s->features);
   g_free(s);
}
static gboolean add_ring(void *context,size_t feature,size_t polygon,
   size_t ring,const axe_geojson_position_t *points,size_t count) {
   rr_map_alerts_t *s=context;
   if(feature>G_MAXUINT || polygon>G_MAXUINT || ring>G_MAXUINT ||
      count>G_MAXUINT || s->points->len>G_MAXUINT-count)return FALSE;
   rr_map_alert_ring_t entry={(guint)feature,(guint)polygon,(guint)ring,
                             s->points->len,(guint)count};
   g_array_append_val(s->rings,entry);
   g_array_append_vals(s->points,points,count);
   return TRUE;
}
static gint64 parse_time(const char *input) {
   if(!input || !*input)return 0;
   GDateTime *date=g_date_time_new_from_iso8601(input,NULL);
   if(!date)return 0;
   gint64 seconds=g_date_time_to_unix(date);
   g_date_time_unref(date);
   return seconds>0?seconds:0;
}
static guint severity_of(const char *severity) {
   if(!severity)return 1;
   if(!g_ascii_strcasecmp(severity,"Extreme"))return 4;
   if(!g_ascii_strcasecmp(severity,"Severe"))return 3;
   if(!g_ascii_strcasecmp(severity,"Moderate"))return 2;
   return 1;
}
rr_map_alerts_t *rr_map_alerts_parse(const char *body,gsize length) {
   if(!body || length==0 || length>8u*1024u*1024u ||
      memchr(body,0,length))return NULL;
   rr_map_alerts_t *s=g_new0(rr_map_alerts_t,1);
   s->points=g_array_new(FALSE,FALSE,sizeof(axe_geojson_position_t));
   s->rings=g_array_new(FALSE,FALSE,sizeof(rr_map_alert_ring_t));
   s->features=g_ptr_array_new_with_free_func(feature_free);
   if(!axe_geojson_visit_polygons(body,length,add_ring,s)) {
      rr_map_alerts_free(s);return NULL;
   }
   /* Parsing metadata separately allows the generic GeoJSON API to remain
    * independent of National Weather Service alert properties. */
   dict *d=json2dict(body);
   if(!d) {rr_map_alerts_free(s);return NULL;}
   for(guint n=0;n<2048;n++) {
      char key[128];
      g_snprintf(key,sizeof(key),"features[%u].type",n);
      if(dict_get_type(d,key)==VAL_END)break;
      rr_map_alert_feature_t *f=g_new0(rr_map_alert_feature_t,1);
      g_snprintf(key,sizeof(key),"features[%u].properties.event",n);
      f->event=g_strdup(dict_get(d,key,"Weather alert"));
      g_snprintf(key,sizeof(key),"features[%u].properties.headline",n);
      f->headline=g_strdup(dict_get(d,key,""));
      g_snprintf(key,sizeof(key),"features[%u].properties.severity",n);
      f->severity=severity_of(dict_get(d,key,NULL));
      g_snprintf(key,sizeof(key),"features[%u].properties.expires",n);
      f->expires=parse_time(dict_get(d,key,NULL));
      g_ptr_array_add(s->features,f);
   }
   dict_free(d);
   return s;
}
guint rr_map_alerts_active_count(const rr_map_alerts_t *s,time_t now) {
   if(!s)return 0;
   guint count=0;
   for(guint i=0;i<s->rings->len;i++) {
      rr_map_alert_ring_t ring=g_array_index(s->rings,rr_map_alert_ring_t,i);
      if(ring.ring || ring.feature>=s->features->len)continue;
      const rr_map_alert_feature_t *f=g_ptr_array_index(s->features,ring.feature);
      if(f->expires && f->expires<=(gint64)now)continue;
      count++;
   }
   return count;
}
