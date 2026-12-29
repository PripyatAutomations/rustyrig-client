// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.quakes.h>
#include <assert.h>
#include <string.h>
int main(void) {
   const char *feed=
      "{\"type\":\"FeatureCollection\",\"features\":["
      "{\"type\":\"Feature\",\"properties\":{\"mag\":4.7,"
      "\"time\":1798500000000,\"place\":\"Test ridge\"},"
      "\"geometry\":{\"type\":\"Point\",\"coordinates\":[-73,40,8.5]}},"
      "{\"type\":\"Feature\",\"properties\":{\"mag\":null},"
      "\"geometry\":{\"type\":\"Point\",\"coordinates\":[-73,40,10]}}]}";
   rr_map_quakes_t *q=rr_map_quakes_parse(feed,strlen(feed));
   assert(q && q->events->len==1);
   rr_map_quake_t e=g_array_index(q->events,rr_map_quake_t,0);
   assert(e.latitude==40 && e.longitude==-73 && e.magnitude==4.7);
   assert(e.depth_km==8.5 && !strcmp(e.place,"Test ridge"));
   rr_map_quakes_free(q);
   const char *bad[]={
      "{\"type\":\"Other\",\"features\":[]}",
      "{\"type\":\"FeatureCollection\",\"features\":["
        "{\"type\":\"Bad\",\"properties\":{}}]}",
      "{\"type\":\"FeatureCollection\",\"features\":[}",
      "<xml>error</xml>"
   };
   for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)
      assert(!rr_map_quakes_parse(bad[i],strlen(bad[i])));
   assert(!rr_map_quakes_parse(feed,strlen(feed)-1));
   return 0;
}
