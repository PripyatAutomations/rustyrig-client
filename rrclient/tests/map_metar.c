// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.metar.h>
#include <assert.h>
#include <string.h>
int main(void) {
   const char *json="[{\"icaoId\":\"KEWR\",\"lat\":40.6925,"
      "\"lon\":-74.1687,\"temp\":3,\"wdir\":220,\"wspd\":14},"
      "{\"icaoId\":\"EGLL\",\"lat\":51.48,\"lon\":-0.46}]";
   rr_map_metar_snapshot_t *s=rr_map_metar_parse(json,strlen(json));
   assert(s && s->stations->len==2);
   rr_map_metar_station_t p=g_array_index(s->stations,rr_map_metar_station_t,0);
   assert(!strcmp(p.icao,"KEWR") && p.latitude>40. && p.latitude<41.);
   assert(p.has_temperature && p.temperature_c==3.);
   assert(p.has_wind && p.wind_knots==14.);
   p=g_array_index(s->stations,rr_map_metar_station_t,1);
   assert(!p.has_wind && !p.has_temperature);
   rr_map_metar_free(s);
   const char *bad[]={
      "[{\"icaoId\":\"KEWR\",\"lat\":90.1,\"lon\":0}]",
      "[{\"icaoId\":\"KEWR\",\"lat\":0,\"lon\":181}]",
      "[{\"icaoId\":\"KEWR\",\"lat\":\"not a coordinate\",\"lon\":0}]",
      "[{\"icaoId\":\"KEWR\",\"lat\":0,\"lon\":0},]",
      "[{\"icaoId\":\"bad;rm\",\"lat\":0,\"lon\":0}]"
   };
   for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)
      assert(!rr_map_metar_parse(bad[i],strlen(bad[i])));
   assert(!rr_map_metar_parse(json,strlen(json)-1));
   return 0;
}
