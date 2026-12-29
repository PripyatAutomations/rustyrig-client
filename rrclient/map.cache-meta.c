// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.cache-meta.h>
#include <stdio.h>
#include <string.h>
static gchar *age_string(gint64 timestamp,gint64 now) {
   if(timestamp<=0)return g_strdup("unknown");
   if(timestamp>now+300)return g_strdup("future clock");
   gint64 age=MAX((gint64)0,now-timestamp);
   if(age<120)return g_strdup_printf("%lld sec",(long long)age);
   if(age<7200)return g_strdup_printf("%lld min",(long long)(age/60));
   if(age<172800)return g_strdup_printf("%lld h",(long long)(age/3600));
   return g_strdup_printf("%lld d",(long long)(age/86400));
}
char *rr_map_cache_meta_format(const rr_map_cache_meta_t *m,gint64 now) {
   if(!m)return g_strdup("No cache metadata");
   gchar *retrieval=age_string(m->retrieved_at,now);
   gchar *oldest=age_string(m->oldest_observed_at,now);
   gchar *newest=age_string(m->newest_observed_at,now);
   /* Fetch freshness and measurement freshness are separate properties.
    * A recent empty earthquake/weather response is not stale merely because
    * it contains no recent observations. Conversely, an old cache must not
    * become "fresh" because its embedded observation clock is in the future. */
   const gboolean stale=m->stale_after_seconds>0 &&
      (m->retrieved_at<=0 ||
       now-m->retrieved_at>m->stale_after_seconds);
   const gchar *state=m->fetching?"updating":!m->has_data?
      (m->error && *m->error?"error":"awaiting data"):
      stale?"stale cache":"cached";
   GString *line=g_string_new(m->source?m->source:"Source unknown");
   g_string_append_printf(line," · %s · cache %s old",state,retrieval);
   if(m->records)g_string_append_printf(line," · %u records",m->records);
   if(m->last_attempt_at>m->retrieved_at) {
      gchar *attempt=age_string(m->last_attempt_at,now);
      g_string_append_printf(line," · last request %s ago",attempt);
      g_free(attempt);
   }
   if(m->newest_observed_at>0) {
      g_string_append_printf(line," · newest observation %s old",newest);
      if(m->oldest_observed_at>0 &&
         m->oldest_observed_at<m->newest_observed_at)
         g_string_append_printf(line," (oldest %s)",oldest);
   } else g_string_append(line," · observation age unavailable");
   if(m->error && *m->error)g_string_append_printf(line," · %s",m->error);
   /* URL is exposed in the GTK tooltip; avoid widening layer rows. */
   g_free(retrieval);g_free(oldest);g_free(newest);
   return g_string_free(line,FALSE);
}
