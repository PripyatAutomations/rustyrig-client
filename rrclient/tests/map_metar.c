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
   /* Weather icons require observed METAR fields. Never guess sunshine from
    * a missing weather code/sky condition. */
   const char *conditions="[{"
      "\"icaoId\":\"KTS1\",\"lat\":40,\"lon\":-74,\"wxString\":\"+TSRA\","
      "\"cover\":\"OVC\",\"obsTime\":1798500000},"
      "{\"icaoId\":\"KSN1\",\"lat\":41,\"lon\":-73,\"wxString\":\"-SN\"},"
      "{\"icaoId\":\"KFG1\",\"lat\":42,\"lon\":-72,\"wxString\":\"BR\"},"
      "{\"icaoId\":\"KRA1\",\"lat\":43,\"lon\":-71,\"wxString\":\"-RA\"},"
      "{\"icaoId\":\"KCL1\",\"lat\":44,\"lon\":-70,\"cover\":\"CLR\"},"
      "{\"icaoId\":\"KPC1\",\"lat\":45,\"lon\":-69,\"cover\":\"SCT\"},"
      "{\"icaoId\":\"KOV1\",\"lat\":46,\"lon\":-68,\"cover\":\"BKN\"},"
      "{\"icaoId\":\"KUN1\",\"lat\":47,\"lon\":-67}]";
   rr_map_metar_snapshot_t *weather=rr_map_metar_parse(conditions,strlen(conditions));
   assert(weather && weather->stations->len==8);
   const rr_map_metar_weather_t expected[]={
      RR_MAP_METAR_WEATHER_THUNDER,RR_MAP_METAR_WEATHER_SNOW,
      RR_MAP_METAR_WEATHER_FOG,RR_MAP_METAR_WEATHER_RAIN,
      RR_MAP_METAR_WEATHER_CLEAR,RR_MAP_METAR_WEATHER_PARTLY_CLOUDY,
      RR_MAP_METAR_WEATHER_CLOUDY,RR_MAP_METAR_WEATHER_UNKNOWN};
   for(guint i=0;i<G_N_ELEMENTS(expected);i++) {
      rr_map_metar_station_t item=g_array_index(weather->stations,
                                                  rr_map_metar_station_t,i);
      assert(item.weather==expected[i]);
      if(i==0) {
         assert(item.observed_at==1798500000);
         assert(!strcmp(item.weather_code,"+TSRA"));
      }
   }
   rr_map_metar_free(weather);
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
