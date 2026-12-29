// SPDX-License-Identifier: GPL-2.0-only
/* Common headless space-weather feed cache. Keep the input contract suitable
 * for future rrserver distribution; neither networking nor parsing uses GTK. */
#include <rrclient/space.weather.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { RR_SW_KP, RR_SW_XRAY, RR_SW_SFI, RR_SW_COUNT };
typedef struct {
   const char *name, *url;
   gsize max_bytes;
   guint minimum_minutes;
   gint64 last_attempt, fetched, observed;
   double value;
   gboolean valid, fetching;
} WeatherFeed;
static WeatherFeed feeds[RR_SW_COUNT]={
   {"kp","https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json",
       256*1024,15,0,0,0,0,FALSE,FALSE},
   {"xray","https://services.swpc.noaa.gov/json/goes/primary/xrays-6-hour.json",
       2*1024*1024,5,0,0,0,0,FALSE,FALSE},
   {"sfi","https://services.swpc.noaa.gov/products/summary/10cm-flux.json",
       64*1024,15,0,0,0,0,FALSE,FALSE}
};
static gboolean cache_loaded;

static gchar *weather_path(const WeatherFeed *feed,const char *extension) {
   gchar *name=g_strdup_printf("noaa-%s.%s",feed->name,extension);
   gchar *path=g_build_filename(g_get_user_cache_dir(),"rustyrig",
                                "space-weather",name,NULL);
   g_free(name);
   return path;
}
static const char *object_key(const char *start,const char *end,const char *key) {
   gchar *quoted=g_strdup_printf("\"%s\"",key);
   const char *p=g_strstr_len(start,end-start,quoted);
   g_free(quoted);
   if(!p)return NULL;
   p=strchr(p,':');
   if(!p || p>=end)return NULL;
   p++;
   while(p<end && g_ascii_isspace(*p))p++;
   return p<end?p:NULL;
}
static gboolean object_number(const char *start,const char *end,
                              const char *key,double *number) {
   const char *p=object_key(start,end,key);
   if(!p)return FALSE;
   gboolean quoted=*p=='"';
   if(quoted)p++;
   char *finish=NULL;
   errno=0;
   double value=g_ascii_strtod(p,&finish);
   if(errno || finish==p || finish>end || !isfinite(value))return FALSE;
   if(quoted && (finish>=end || *finish!='"'))return FALSE;
   *number=value;
   return TRUE;
}
static gboolean object_string(const char *start,const char *end,
                              const char *key,char *out,gsize capacity) {
   const char *p=object_key(start,end,key);
   if(!p || *p!='"')return FALSE;
   p++;
   const char *stop=memchr(p,'"',end-p);
   if(!stop || (gsize)(stop-p)>=capacity)return FALSE;
   memcpy(out,p,stop-p);
   out[stop-p]=0;
   return TRUE;
}
static gint64 utc_timestamp(const char *iso) {
   char normalized[80];
   gsize n=strlen(iso);
   if(n<19 || n>70)return 0;
   g_strlcpy(normalized,iso,sizeof(normalized));
   if(normalized[10]==' ')normalized[10]='T';
   if(!strchr(normalized+19,'Z') && !strchr(normalized+19,'+') &&
      !strchr(normalized+19,'-'))
      g_strlcat(normalized,"Z",sizeof(normalized));
   GTimeZone *utc=g_time_zone_new_utc();
   GDateTime *date=g_date_time_new_from_iso8601(normalized,utc);
   g_time_zone_unref(utc);
   if(!date)return 0;
   gint64 seconds=g_date_time_to_unix(date);
   g_date_time_unref(date);
   return seconds>0?seconds:0;
}
static gboolean parse_feed(const WeatherFeed *feed,const char *data,
                           gsize len,double *value,gint64 *observed) {
   if(!data || len<20 || len>feed->max_bytes)return FALSE;
   while(g_ascii_isspace(*data))data++;
   if(*data!='[')return FALSE;
   gboolean found=FALSE;
   gint64 newest=0;
   double result=0.;
   const char *p=data;
   const char *limit=data+strlen(data);
   /* Both current SWPC products are arrays of flat JSON objects. Reject
    * other formats instead of silently misparsing header arrays. */
   while((p=memchr(p,'{',limit-p))!=NULL) {
      const char *end=memchr(p,'}',limit-p);
      if(!end)break;
      char stamp[80]={0};
      double sample=0.;
      gboolean candidate=object_string(p,end,"time_tag",stamp,sizeof(stamp));
      if(feed==&feeds[RR_SW_KP]) {
         candidate=candidate &&
            (object_number(p,end,"Kp",&sample) ||
             object_number(p,end,"kp",&sample)) &&
             sample>=0. && sample<=9.;
      } else if(feed==&feeds[RR_SW_XRAY]) {
         char energy[32]={0};
         candidate=candidate &&
            object_string(p,end,"energy",energy,sizeof(energy)) &&
            !strcmp(energy,"0.1-0.8nm") &&
            object_number(p,end,"flux",&sample) &&
            sample>=1.e-10 && sample<1.e-2;
      } else {
         candidate=candidate && object_number(p,end,"flux",&sample) &&
                   sample>=40. && sample<=500.;
      }
      gint64 when=candidate?utc_timestamp(stamp):0;
      if(when>0 && when>=newest && when<=(gint64)time(NULL)+3600) {
         newest=when;result=sample;found=TRUE;
      }
      p=end+1;
   }
   if(!found)return FALSE;
   *value=result;
   *observed=newest;
   return TRUE;
}
static void load_cache(void) {
   if(cache_loaded)return;
   cache_loaded=TRUE;
   for(unsigned i=0;i<RR_SW_COUNT;i++) {
      WeatherFeed *feed=&feeds[i];
      gchar *path=weather_path(feed,"json");
      gchar *body=NULL;
      gsize len=0;
      double value=0.;
      gint64 observed=0;
      if(g_file_get_contents(path,&body,&len,NULL) &&
         parse_feed(feed,body,len,&value,&observed)) {
         GStatBuf st;
         feed->valid=TRUE;feed->value=value;feed->observed=observed;
         if(g_stat(path,&st)==0)feed->fetched=st.st_mtime;
      }
      g_free(path);g_free(body);
      path=weather_path(feed,"attempt");
      body=NULL;
      if(g_file_get_contents(path,&body,NULL,NULL)) {
         char *end=NULL;
         errno=0;
         gint64 attempted=g_ascii_strtoll(body,&end,10);
         if(!errno && end!=body && (*end=='\n' || !*end) &&
            attempted>0 && attempted<=(gint64)time(NULL))
            feed->last_attempt=attempted;
      }
      g_free(path);g_free(body);
   }
}
static void fetched(GObject *source,GAsyncResult *result,gpointer user) {
   WeatherFeed *feed=user;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source),
                                  result,&body,&errors,&error);
   feed->fetching=FALSE;
   double value=0.;
   gint64 observed=0;
   if(ok && g_subprocess_get_successful(G_SUBPROCESS(source)) && body &&
      parse_feed(feed,body,strlen(body),&value,&observed)) {
      gchar *path=weather_path(feed,"json");
      GError *save_error=NULL;
      if(g_file_set_contents_full(path,body,-1,
             G_FILE_SET_CONTENTS_CONSISTENT,0600,&save_error)) {
         feed->valid=TRUE;
         feed->value=value;
         feed->observed=observed;
         feed->fetched=(gint64)time(NULL);
      } else {
         g_debug("space-weather: cannot cache %s: %s",feed->name,
                  save_error?save_error->message:"unknown");
      }
      g_clear_error(&save_error);
      g_free(path);
   } else {
      g_debug("space-weather: %s unavailable: %s",feed->name,
               error?error->message:"invalid or missing data");
   }
   g_clear_error(&error);
   g_free(body);g_free(errors);
}
static void maybe_refresh(WeatherFeed *feed,guint minimum_minutes) {
   if(feed->fetching)return;
   const gint64 now=(gint64)time(NULL);
   guint chosen=MAX(minimum_minutes,feed->minimum_minutes);
   gint64 interval=(gint64)chosen*60;
   if((feed->last_attempt && now-feed->last_attempt<interval) ||
      (feed->fetched && now-feed->fetched<interval))return;
   if(!g_find_program_in_path("curl"))return;
   gchar *limit=g_strdup_printf("%" G_GSIZE_FORMAT,feed->max_bytes);
   const gchar *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--max-time","20","--max-filesize",limit,feed->url,NULL};
   GError *error=NULL;
   GSubprocess *process=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   g_free(limit);
   if(!process) {
      g_debug("space-weather: could not start %s: %s",feed->name,
             error?error->message:"unknown");
      g_clear_error(&error);
      return;
   }
   gchar *path=weather_path(feed,"attempt"),*dir=g_path_get_dirname(path);
   gchar *timestamp=g_strdup_printf("%" G_GINT64_FORMAT "\n",now);
   gboolean saved=g_mkdir_with_parents(dir,0700)==0 &&
       g_file_set_contents_full(path,timestamp,-1,
             G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
   g_free(path);g_free(dir);g_free(timestamp);
   if(!saved) {
      g_subprocess_force_exit(process);
      g_object_unref(process);
      return; /* Fail closed: do not bypass persisted upstream throttling. */
   }
   feed->last_attempt=now;
   feed->fetching=TRUE;
   g_subprocess_communicate_utf8_async(process,NULL,NULL,fetched,feed);
   g_object_unref(process);
}
void rr_space_weather_refresh(guint kp_min_minutes,guint xray_min_minutes) {
   load_cache();
   maybe_refresh(&feeds[RR_SW_KP],kp_min_minutes);
   maybe_refresh(&feeds[RR_SW_XRAY],xray_min_minutes);
   maybe_refresh(&feeds[RR_SW_SFI],15);
}
void rr_space_weather_snapshot(rr_space_weather_snapshot_t *out) {
   if(!out)return;
   load_cache();
   memset(out,0,sizeof(*out));
   const WeatherFeed *kp=&feeds[RR_SW_KP],*xray=&feeds[RR_SW_XRAY];
   out->kp_valid=kp->valid;
   out->kp=kp->value;
   out->kp_observed=kp->observed;
   out->kp_fetched=kp->fetched;
   out->xray_valid=xray->valid;
   out->xray_flux_w_m2=xray->value;
   out->xray_observed=xray->observed;
   out->xray_fetched=xray->fetched;
   const WeatherFeed *sfi=&feeds[RR_SW_SFI];
   out->sfi_valid=sfi->valid;
   out->sfi_sfu=sfi->value;
   out->sfi_observed=sfi->observed;
   out->sfi_fetched=sfi->fetched;
   if(xray->valid) {
      double n=xray->value;
      char cls=n>=1.e-4?'X':n>=1.e-5?'M':
               n>=1.e-6?'C':n>=1.e-7?'B':'A';
      double base=cls=='X'?1.e-4:cls=='M'?1.e-5:
                  cls=='C'?1.e-6:cls=='B'?1.e-7:1.e-8;
      g_snprintf(out->xray_class,sizeof(out->xray_class),
                 "%c%.1f",cls,n/base);
   }
}
