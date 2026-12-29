// SPDX-License-Identifier: GPL-2.0-only
/* No HTTP request: exercise the real space-weather cache and JSON parser. */
#include <rrclient/space.weather.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <assert.h>
#include <stdlib.h>
int main(void) {
   const char *root=g_getenv("XDG_CACHE_HOME");
   assert(root && *root);
   gchar *directory=g_build_filename(root,"rustyrig","space-weather",NULL);
   assert(g_mkdir_with_parents(directory,0700)==0);
   gchar *path=g_build_filename(directory,"noaa-sfi.json",NULL);
   GDateTime *now=g_date_time_new_now_utc();
   gchar *stamp=g_date_time_format(now,"%Y-%m-%dT%H:%M:%S");
   gchar *json=g_strdup_printf("[{\"flux\":132.7,\"time_tag\":\"%s\"}]",stamp);
   assert(g_file_set_contents(path,json,-1,NULL));
   rr_space_weather_snapshot_t s={0};
   rr_space_weather_snapshot(&s);
   assert(s.sfi_valid);
   assert(s.sfi_sfu>132.6 && s.sfi_sfu<132.8);
   assert(s.sfi_observed>0);
   assert(!s.kp_valid && !s.xray_valid);
   g_free(json);g_free(stamp);
   g_date_time_unref(now);
   g_unlink(path);
   g_free(path);g_free(directory);
   return 0;
}
