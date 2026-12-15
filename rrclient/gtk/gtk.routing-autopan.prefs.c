/* SPDX-License-Identifier: GPL-2.0-only
 * Persistent navigation preferences; no canvas or GTK object ownership. */
#include "gtk.routing-autopan.prefs.h"
#include <rrclient/database.h>
#include <glib.h>
#include <math.h>
#include <string.h>
#define RR_PAN_PREFIX "ui.patchbay.panning."

routing_autopan_t routing_autopan={
   .enabled=TRUE,.hover=FALSE,.marquee=TRUE,
   .edge_px=64,.hover_delay_ms=500,
   .speed_px_s=480.,.resistance=2.2
};
void routing_autopan_save(const char *name,double value) {
   char key[96],text[40];
   g_snprintf(key,sizeof(key),RR_PAN_PREFIX "%s",name);
   g_ascii_dtostr(text,sizeof(text),value);
   rrclient_database_setting_set(key,text);
}
void routing_autopan_load(guint *obstacle_mode, double *push_threshold) {
   static const char *const keys[]={
      "enabled","hover","marquee","edge","speed","resistance","hover-delay"
   };
   double vals[]={1.,0.,1.,64.,480.,2.2,500.};
   for(guint i=0;i<G_N_ELEMENTS(keys);i++) {
      char key[96];g_snprintf(key,sizeof(key),RR_PAN_PREFIX "%s",keys[i]);
      gchar *stored=rrclient_database_setting_get(key);
      if(stored) {
         char *end=NULL;
         double v=g_ascii_strtod(stored,&end);
         if(end!=stored && !*end && isfinite(v))vals[i]=v;
      }
      g_free(stored);
   }
   routing_autopan.enabled=vals[0]!=0.;
   routing_autopan.hover=vals[1]!=0.;
   routing_autopan.marquee=vals[2]!=0.;
   routing_autopan.edge_px=(guint)CLAMP(vals[3],24.,180.);
   routing_autopan.speed_px_s=CLAMP(vals[4],80.,1200.);
   routing_autopan.resistance=CLAMP(vals[5],1.,5.);
   routing_autopan.hover_delay_ms=(guint)CLAMP(vals[6],0.,2000.);
   gchar *obstacle=rrclient_database_setting_get("ui.patchbay.panning.obstacle-mode");
   *obstacle_mode=!obstacle || !strcmp(obstacle,"hybrid")?2:
      !strcmp(obstacle,"glide")?0:1;
   g_free(obstacle);
   char *pressure=rrclient_database_setting_get(
      "ui.patchbay.panning.push-threshold");
   if(pressure) {
      char *end=NULL;
      double amount=g_ascii_strtod(pressure,&end);
      if(end!=pressure && !*end && isfinite(amount))
         *push_threshold=CLAMP(amount,8.,96.);
   }
   g_free(pressure);
}
