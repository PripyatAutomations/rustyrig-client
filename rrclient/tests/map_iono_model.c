// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.iono-model.h>
#include <assert.h>
#include <math.h>
#include <string.h>
int main(void) {
   const char *json="{\"type\":\"FeatureCollection\",\"features\":["
      "{\"type\":\"Feature\",\"properties\":{\"level-value\":17.0},"
      "\"geometry\":{\"type\":\"MultiLineString\",\"coordinates\":["
      "[[-80,40],[-75,41]],[[-72,43],[-70,45]]]}},"
      "{\"type\":\"Feature\",\"properties\":{\"level-value\":7},"
      "\"geometry\":{\"type\":\"LineString\",\"coordinates\":"
      "[[10,-20],[15,-18]]}}]}";
   rr_map_iono_model *m=rr_map_iono_model_parse(json,strlen(json));
   assert(m && m->contours->len==3 && m->points->len==6);
   rr_map_iono_contour c=g_array_index(m->contours,rr_map_iono_contour,0);
   assert(fabs(c.mhz-17.)<.001 && c.count==2);
   rr_map_iono_model_free(m);
   assert(!rr_map_iono_model_parse("[]",2));
   return 0;
}
