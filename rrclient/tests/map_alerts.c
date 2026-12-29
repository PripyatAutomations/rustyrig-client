// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.alerts.h>
#include <assert.h>
#include <string.h>
#include <time.h>
int main(void) {
   const char *feed=
      "{\"type\":\"FeatureCollection\",\"features\":["
      "{\"type\":\"Feature\",\"properties\":{\"event\":\"Tornado Warning\","
      "\"headline\":\"Synthetic test\",\"severity\":\"Extreme\","
      "\"expires\":\"2999-01-01T00:00:00Z\"},"
      "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":["
      "[[-76,39],[-75,39],[-75,40],[-76,40],[-76,39]]]}},"
      "{\"type\":\"Feature\",\"properties\":{\"event\":\"No polygon\"},"
      "\"geometry\":null}]}";
   rr_map_alerts_t *a=rr_map_alerts_parse(feed,strlen(feed));
   assert(a);
   assert(a->points->len==5);
   assert(a->rings->len==1);
   assert(a->features->len==2);
   rr_map_alert_ring_t r=g_array_index(a->rings,rr_map_alert_ring_t,0);
   assert(r.feature==0 && r.polygon==0 && r.ring==0 && r.count==5);
   rr_map_alert_feature_t *f=g_ptr_array_index(a->features,0);
   assert(f->severity==4 && !strcmp(f->event,"Tornado Warning"));
   assert(rr_map_alerts_active_count(a,time(NULL))==1);
   assert(rr_map_alerts_active_count(a,(time_t)32503680000LL)==0);
   rr_map_alerts_free(a);
   const char *bad="{\"type\":\"Polygon\",\"coordinates\":[[[999,0],[0,0],[0,1],[999,0]]]}";
   assert(!rr_map_alerts_parse(bad,strlen(bad)));
   assert(!rr_map_alerts_parse(feed,strlen(feed)-1));
   return 0;
}
