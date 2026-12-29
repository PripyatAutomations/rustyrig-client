// SPDX-License-Identifier: GPL-2.0-only
/* PSK Reporter retrieval XML, described at https://pskreporter.info/pskdev.html
 * Bounded to recent, located reception reports for an explicitly selected
 * callsign. Grid coordinates are AREA centers, not point GPS positions.
 */
#include <rrclient/map.pskreporter.h>
#include <rrclient/map.store.h>
#include <string.h>
typedef struct { rr_map_psk_t *out; gint64 now; const char *wanted; gboolean root; } Parse;
static const char *attr(const gchar **names,const gchar **values,const char *key) {
   for(guint i=0;names && names[i];i++)
      if(!strcmp(names[i],key))return values[i];
   return NULL;
}
static gboolean grid_position(const char *grid,double *lat,double *lon) {
   rr_map_bounds_t box={0};
   if(!grid || !rr_map_grid_bounds(grid,&box))return FALSE;
   *lat=(box.lat_min+box.lat_max)*.5;
   *lon=(box.lon_min+box.lon_max)*.5;
   return TRUE;
}
static void begin(GMarkupParseContext *context,const gchar *name,
                  const gchar **keys,const gchar **values,
                  gpointer user,GError **error) {
   (void)context;(void)error;
   Parse *p=user;
   if(!strcmp(name,"receptionReports")) {p->root=TRUE;return;}
   if(strcmp(name,"receptionReport") || !p->root ||
      p->out->paths->len>=400)return;
   const char *sender=attr(keys,values,"senderCallsign");
   const char *receiver=attr(keys,values,"receiverCallsign");
   const char *sl=attr(keys,values,"senderLocator");
   const char *rl=attr(keys,values,"receiverLocator");
   const char *stamp=attr(keys,values,"flowStartSeconds");
   if(!sender || !receiver || !sl || !rl || !stamp ||
      strlen(sender)>39 || strlen(receiver)>39 ||
      strlen(sl)>11 || strlen(rl)>11 ||
      (g_ascii_strcasecmp(sender,p->wanted) &&
       g_ascii_strcasecmp(receiver,p->wanted)))return;
   char *end=NULL;
   gint64 at=g_ascii_strtoll(stamp,&end,10);
   if(end==stamp || *end || at>p->now+300 || p->now-at>3600 || at<=0)
      return;
   rr_map_psk_path_t path={0};
   if(!grid_position(sl,&path.sender_lat,&path.sender_lon) ||
      !grid_position(rl,&path.receiver_lat,&path.receiver_lon))return;
   g_strlcpy(path.sender,sender,sizeof(path.sender));
   g_strlcpy(path.receiver,receiver,sizeof(path.receiver));
   g_strlcpy(path.sender_grid,sl,sizeof(path.sender_grid));
   g_strlcpy(path.receiver_grid,rl,sizeof(path.receiver_grid));
   const char *mode=attr(keys,values,"mode");
   g_strlcpy(path.mode,mode?mode:"",sizeof(path.mode));
   const char *freq=attr(keys,values,"frequency");
   if(freq && *freq) {
      guint64 hz=g_ascii_strtoull(freq,&end,10);
      if(end!=freq && !*end && hz>1000 && hz<10000000000ULL)
         path.frequency_hz=hz;
   }
   path.reported_at=at;
   if(!p->out->oldest || at<p->out->oldest)p->out->oldest=at;
   if(at>p->out->newest)p->out->newest=at;
   g_array_append_val(p->out->paths,path);
}
rr_map_psk_t *rr_map_psk_parse(const char *body,gsize len,gint64 now,
                              const char *wanted) {
   if(!body || len<20 || len>1024*1024 || !wanted || !*wanted ||
      strlen(wanted)>39 || memchr(body,0,len) ||
      !g_utf8_validate(body,len,NULL))return NULL;
   rr_map_psk_t *out=g_new0(rr_map_psk_t,1);
   out->paths=g_array_new(FALSE,FALSE,sizeof(rr_map_psk_path_t));
   Parse p={.out=out,.now=now,.wanted=wanted};
   const GMarkupParser parser={.start_element=begin};
   GMarkupParseContext *ctx=g_markup_parse_context_new(&parser,0,&p,NULL);
   gboolean ok=g_markup_parse_context_parse(ctx,body,len,NULL) &&
               g_markup_parse_context_end_parse(ctx,NULL) && p.root;
   g_markup_parse_context_free(ctx);
   if(!ok){rr_map_psk_free(out);return NULL;}
   return out;
}
void rr_map_psk_free(rr_map_psk_t *p) {
   if(!p)return;
   if(p->paths)g_array_unref(p->paths);
   g_free(p);
}
