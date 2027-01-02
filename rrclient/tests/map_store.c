// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.store.h>
#include <assert.h>
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
static int count(sqlite3 *db, const char *sql) {
   sqlite3_stmt *q = NULL;
   assert(sqlite3_prepare_v2(db, sql, -1, &q, NULL) == SQLITE_OK);
   assert(sqlite3_step(q) == SQLITE_ROW);
   int n = sqlite3_column_int(q, 0);
   sqlite3_finalize(q);
   return n;
}
int main(int argc, char **argv) {
   assert(argc == 2);
   rr_map_bounds_t a;
   assert(rr_map_grid_bounds("FN31", &a));
   assert(fabs(a.west - (-74.)) < 1e-9 && fabs(a.south - 41.) < 1e-9);
   assert(fabs(a.east - (-72.)) < 1e-9 && fabs(a.north - 42.) < 1e-9);
   assert(rr_map_grid_bounds("FN31pr", &a));
   assert(a.lat > 41 && a.lat < 42);
   /* Reported VE1ZZ/VE1ZZZ Maidenhead locations: both are Canada,
    * NEVER eastern Russia or a positive (east) longitude. */
   assert(rr_map_grid_bounds("FN04jm",&a));
   assert(a.lon < -79. && a.lon > -80.);
   assert(a.lat > 44. && a.lat < 45.);
   assert(rr_map_grid_bounds("FN84ct",&a));
   assert(a.lon < -63. && a.lon > -64.);
   /* RR73 is a legitimate polar square but an FT8/FT4 handshake token.
    * Without a protocol check a sign-off after a callsign plots Russia. */
   assert(rr_map_grid_bounds("RR73",&a));
   assert(a.lon>170. && a.lat>80.);
   assert(!rr_map_decode_grid_token("ft8","RR73",&a));
   assert(!rr_map_decode_grid_token("FT4","rr73",&a));
   assert(rr_map_decode_grid_token("ft8","FN84ct",&a));
   assert(rr_map_decode_grid_token("manual","RR73",&a));
   assert(a.lat > 44. && a.lat < 45.);
   assert(!rr_map_grid_bounds("ZZ99", &a));
   assert(!rr_map_grid_bounds("FN3", &a));
   assert(!rr_map_grid_bounds("FN31p!", &a));
   rr_map_grid_place_t named = {0};
   assert(!rr_map_grid_place_lookup("INVALID", &named));
   assert(!named.country[0] && !named.region[0] && !named.place[0]);
   assert(rr_map_message_is_cq("CQ K1ABC FN31"));
   assert(rr_map_message_is_cq("cq dx K1ABC FN31"));
   assert(!rr_map_message_is_cq("K1ABC W1XYZ FN31"));
   assert(!rr_map_message_is_cq("KCQ1ABC FN31"));
   rr_map_aprs_position_t pos = {0};
   /* APRS position fixes are coordinates, not Maidenhead estimates. */
   assert(rr_map_aprs_position_parse("N0CALL-9>APRS,WIDE1-1:!4903.50N/07201.75W-Test", &pos));
   assert(!strcmp(pos.callsign, "N0CALL-9"));
   assert(fabs(pos.lat - (49. + 3.5 / 60.)) < 1e-8);
   assert(fabs(pos.lon - (-72. - 1.75 / 60.)) < 1e-8);
   assert(pos.symbol == '-' && pos.symbol_table == '/');
   assert(rr_map_aprs_position_parse("ch 0 K1ABC>APRS: =bad", &pos) == false);
   assert(rr_map_aprs_position_parse("K1ABC>APRS,WIDE2-1:@092345z3745.12N/12225.34W>Test", &pos));
   assert(fabs(pos.lat - (37. + 45.12 / 60.)) < 1e-8);
   assert(fabs(pos.lon - (-122. - 25.34 / 60.)) < 1e-8);
   /* Native compressed APRS position: four base91 digits per axis. */
   assert(rr_map_aprs_position_parse("K1ABC>APRS:!/:m(S;#2?>Test", &pos));
   assert(fabs(pos.lat - 38.8895) < 0.00001);
   assert(fabs(pos.lon - (-77.0352)) < 0.00001);
   assert(pos.symbol == '>');
   assert(!rr_map_aprs_position_parse("K1ABC>APRS:!9960.00N/07201.75W-Test", &pos));
   assert(!rr_map_aprs_position_parse("K1ABC>APRS:!4903.50N/18100.00W-Test", &pos));
   assert(!rr_map_aprs_position_parse("K1ABC>APRS:>Status report, no position", &pos));
   assert(!rr_map_aprs_position_parse("K1ABC>APRS:!4903.50X/07201.75W-Test", &pos));
   rr_map_store_t map = {0};
   assert(rr_map_store_open(&map, argv[1]));
   assert(map.map && map.spots && map.map != map.spots);
   assert(!rr_map_log_all_decodes(&map));
   rr_map_retention_t policy = {0};
   assert(rr_map_retention_get(&map, &policy));
   assert(policy.spots_days == 90 && policy.raw_days == 14);
   assert(policy.spots_max_rows == 50000 && policy.raw_max_rows == 25000);
   rr_map_retention_t invalid = policy;
   invalid.spots_days = 0;
   assert(!rr_map_retention_set(&map, &invalid));
   assert(!rr_map_decode_add(&map, "test", "ft8", 14074000, "CQ K1ABC FN31", 1733000000));
   assert(count(map.spots, "SELECT count(*) FROM raw_decodes") == 0);
   /* All decoded text appears in a bounded recent map feed by default,
    * without enabling optional full worker-output retention. */
   assert(rr_map_observation_add_origin(&map, "rx0", "ft8", 14074000, "CQ K1ABC FN31", 1733000000, true, NULL,"room:site/#rig1","EM98"));
   assert(count(map.spots,"SELECT count(*) FROM observations WHERE receiver_origin='room:site/#rig1' AND receiver_grid='EM98'")==1);
   double measured_snr = -12.5;
   assert(rr_map_observation_add_origin(&map, "rx0", "ft8", 14074000, "K1ABC W1XYZ -12", 1733000001, false, &measured_snr,"room:site/#rig1","INVALID"));
   assert(count(map.spots,"SELECT count(*) FROM observations WHERE receiver_grid=''")==1);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 2);
   assert(count(map.spots, "SELECT count(*) FROM observations WHERE is_cq=1") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations WHERE is_cq=0") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations WHERE snr IS NULL") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations WHERE snr=-12.5") == 1);
   /* These are independent view filters, not destructive log options. */
   assert(count(map.spots, "SELECT count(*) FROM observations "
                           "WHERE is_cq=1 AND located=1") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations "
                           "WHERE is_cq=0 AND located=1") == 0);
   assert(count(map.spots, "SELECT count(*) FROM observations "
                           "WHERE is_cq=0 AND located=0") == 1);
   assert(rr_map_set_log_all_decodes(&map, true));
   assert(rr_map_log_all_decodes(&map));
   assert(rr_map_decode_add_origin(&map, "test", "ft8", 14074000, "CQ K1ABC FN31", 1733000000,"room:site/#rig1","EM98"));
   assert(count(map.spots, "SELECT count(*) FROM raw_decodes WHERE receiver_origin='room:site/#rig1' AND receiver_grid='EM98'") == 1);
   assert(rr_map_set_log_all_decodes(&map, false));
   assert(rr_map_spot_add(&map, "server/ttyMODEM0", "ft8", "K1ABC", "FN31", 14074000, "CQ K1ABC FN31", 1733000000));
   assert(rr_map_spot_set_latest_snr(&map, -12.5));
   assert(count(map.spots, "SELECT count(*) FROM spots WHERE snr=-12.5") == 1);
   assert(!rr_map_spot_add(&map, "server", "ft8", "K1ABC", "NOT-A-GRID", 0, "", 1733000000));
   assert(rr_map_spot_add_origin(&map, "server/ttyMODEM0", "ft8", "W1XYZ", "FN31", 14074000, "K1ABC W1XYZ FN31", 1733000030,"room:site/#rig1","EM98"));
   assert(count(map.spots,"SELECT count(*) FROM spots WHERE receiver_origin='room:site/#rig1' AND source='server/ttyMODEM0'")==1);
   assert(count(map.spots,"SELECT count(*) FROM spots WHERE receiver_origin=''")==1);
   assert(rr_map_aprs_position_add_origin(&map, "rtl0", 144390000, "N0CALL-9>APRS,WIDE1-1:!4903.50N/07201.75W-Test", 1733000040,"url:http://receiver.example:8073","FN20"));
   assert(count(map.spots,"SELECT count(*) FROM spots WHERE receiver_origin='url:http://receiver.example:8073'")==1);
   assert(!rr_map_aprs_position_add(&map, "rtl0", 144390000, "N0CALL-9>APRS:>Status-only", 1733000040));
   assert(count(map.spots, "SELECT count(*) FROM spots WHERE mode='aprs' AND grid=''") == 1);
   sqlite3_stmt *aprs_q = NULL;
   assert(sqlite3_prepare_v2(map.spots, "SELECT lat,lon,callsign FROM spots WHERE mode='aprs'", -1, &aprs_q, NULL) == SQLITE_OK);
   assert(sqlite3_step(aprs_q) == SQLITE_ROW);
   assert(fabs(sqlite3_column_double(aprs_q, 0) - (49. + 3.5 / 60.)) < 1e-8);
   assert(fabs(sqlite3_column_double(aprs_q, 1) - (-72. - 1.75 / 60.)) < 1e-8);
   assert(!strcmp((const char *)sqlite3_column_text(aprs_q, 2), "N0CALL-9"));
   sqlite3_finalize(aprs_q);
   assert(count(map.spots, "SELECT count(*) FROM spots") == 3);
   assert(count(map.spots, "SELECT count(*) FROM spots WHERE is_cq=1") == 1);
   assert(count(map.spots, "SELECT count(*) FROM spots WHERE is_cq=0") == 2);
   /* Read-only cross-file queries, with both writers kept open. */
   if(map.spatialite) {
      assert(sqlite3_exec(map.map,"CREATE TABLE rr_test_regions(name TEXT,geometry BLOB);"
         "INSERT INTO rr_test_regions VALUES('test region',BuildMbr(-74,41,-72,42,4326))",
         NULL,NULL,NULL)==SQLITE_OK);
   }
   sqlite3 *gis=NULL;
   assert(rr_map_gis_open_readonly(&map,&gis));
   assert(sqlite3_db_readonly(gis,"main")==1);
   assert(sqlite3_db_readonly(gis,"history")==1);
   assert(count(gis,"SELECT count(*) FROM history.spots LEFT JOIN main.rr_map_layers ON 1=0")==3);
   assert(sqlite3_exec(gis,"DELETE FROM history.spots",NULL,NULL,NULL)==SQLITE_READONLY);
   if(map.spatialite)
      assert(count(gis,"SELECT count(*) FROM history.spots s JOIN main.rr_test_regions r "
         "ON ST_Intersects(r.geometry,MakePoint(s.lon,s.lat,4326))=1")==2);
   sqlite3_close(gis);
   if(map.spatialite)
      assert(sqlite3_exec(map.map,"DROP TABLE rr_test_regions",NULL,NULL,NULL)==SQLITE_OK);
   rr_map_spot_result_t matches[3]={0};
   size_t nmatch=0;
   rr_map_spot_query_t query={.lat=41.5,.lon=-73.,.radius_km=50.,
      .since=1733000000,.until=1733000040,.mode="FT8"};
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==2);
   rr_map_spot_query_t parsed=query;
   char mode_text[33],prefix_text[33],query_error[128];
   assert(rr_map_query_parse("spots AT 41.5 -73 WITHIN 50 KM LAST 1 H MODE ft8 PREFIX K1 CQ",
      &parsed,mode_text,prefix_text,query_error,sizeof(query_error)));
   assert(parsed.radius_km==50. && parsed.since==parsed.until-3600 && parsed.cq_only);
   assert(rr_map_query_spots(&map,&parsed,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==1);
   assert(!strcmp(matches[0].callsign,"K1ABC"));
   assert(!rr_map_query_parse("SPOTS WITHIN 10 MI",&parsed,mode_text,prefix_text,query_error,sizeof(query_error)));
   assert(parsed.radius_km==50. && *query_error);
   assert(!rr_map_query_parse("SPOTS CQ CQ",&parsed,mode_text,prefix_text,query_error,sizeof(query_error)));
   assert(!rr_map_query_parse("SPOTS LAST nan H",&parsed,mode_text,prefix_text,query_error,sizeof(query_error)));
   const char *completion[32];
   assert(rr_map_query_complete("","sp",completion,32)==1 && !strcmp(completion[0],"SPOTS"));
   assert(rr_map_query_complete("SPOTS ","wi",completion,32)==1 && !strcmp(completion[0],"WITHIN"));
   assert(rr_map_query_complete("SPOTS WITHIN 50 ","",completion,32)==1 && !strcmp(completion[0],"KM"));
   assert(rr_map_query_complete("SPOTS LAST 1 ","",completion,32)==3);
   assert(rr_map_query_complete("SPOTS MODE ","FT",completion,32)==2);
   assert(rr_map_query_complete("SPOTS CQ ","CQ",completion,32)==0);
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==2);
   assert(!strcmp(matches[0].callsign,"W1XYZ") && matches[0].distance_km<.001);
   assert(rr_map_query_spots(&map,&query,matches,1,&nmatch)==RR_MAP_QUERY_TRUNCATED && nmatch==1);
   query.callsign_prefix="k1";query.cq_only=true;
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==1);
   assert(matches[0].snr_known && matches[0].snr==-12.5);
   query.callsign_prefix="K%"; /* literal prefix, not a SQL wildcard */
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==0);
   assert(sqlite3_exec(map.spots,"INSERT INTO spots(received_at,source,mode,callsign,grid,lat,lon)"
      " VALUES(1733000040,'fixture','aprs','DATELINE','',0,-179.9)",NULL,NULL,NULL)==SQLITE_OK);
   query=(rr_map_spot_query_t){.lat=0.,.lon=179.9,.radius_km=30.,
      .since=1733000000,.until=1733000040};
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==1);
   assert(matches[0].distance_km>22. && matches[0].distance_km<23.);
   query.radius_km=10.;
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_OK && nmatch==0);
   query.radius_km=NAN;
   assert(rr_map_query_spots(&map,&query,matches,3,&nmatch)==RR_MAP_QUERY_ERROR);
   assert(sqlite3_exec(map.spots,"DELETE FROM spots WHERE callsign='DATELINE';"
      "DELETE FROM callsign_seen WHERE callsign='DATELINE'",NULL,NULL,NULL)==SQLITE_OK);
   assert(count(map.spots,"SELECT count(*) FROM spots")==3);
   /* Age pruning is independent of the raw logging checkbox and
    * preserves recent grids + APRS fixes. */
   assert(rr_map_spot_add(&map, "old", "ft8", "N1OLD", "FN31", 7074000, "CQ N1OLD FN31", 1700000000));
   assert(sqlite3_exec(map.spots,
                       "INSERT INTO raw_decodes(received_at,source,engine,frequency_hz,message)"
                       " VALUES(1700000000,'old','ft8',7074000,'old decode')",
                       NULL, NULL, NULL) == SQLITE_OK);
   policy.spots_days = policy.raw_days = 1;
   policy.spots_max_rows = policy.raw_max_rows = 100;
   assert(rr_map_retention_set(&map, &policy));
   assert(rr_map_store_prune(&map, 1733000100));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 3);
   assert(count(map.spots, "SELECT count(*) FROM raw_decodes") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 2);
   assert(count(map.map, "SELECT count(*) FROM rr_map_layers") == 0);
   /* Clear must remove only session decodes, preserving the independent
    * user preferences and geographical cache. New decodes must still work. */
   assert(rr_map_store_clear_decodes(&map));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 0);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 0);
   assert(count(map.spots, "SELECT count(*) FROM raw_decodes") == 0);
   assert(rr_map_log_all_decodes(&map) == false);
   assert(rr_map_retention_get(&map, &policy));
   assert(policy.spots_days == 1 && policy.raw_days == 1);
   assert(rr_map_observation_add(&map, "new-sdr", "ft8", 14074000,
                                 "CQ K2NEW FN31", 1733000101, true, NULL));
   assert(rr_map_spot_add(&map, "new-sdr", "ft8", "K2NEW", "FN31",
                          14074000, "CQ K2NEW FN31", 1733000101));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 1);
   assert(!rr_map_store_clear_decodes(NULL));
   assert(rr_map_store_clear_decodes(&map));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 0);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 0);
   rr_map_store_close(&map);
   /* A separate spots DB survives close/reopen, including protected records. */
   assert(rr_map_store_open(&map, argv[1]));
   assert(rr_map_spot_add_origin(&map, "restored", "ft8", "K3SAVE", "FN31",
                          14074000, "CQ K3SAVE FN31", 1733000400,"room:site/#rig2","EN90"));
   assert(rr_map_observation_add(&map, "restored", "ft8", 14074000,
                                  "CQ K3SAVE FN31", 1733000400, true, NULL));
   assert(rr_map_callsign_note_set(&map, "k3save", "Worked portable; great signal"));
   assert(rr_map_qso_add(&map, "K3SAVE", 1733000420, "20m", "FT8", 14074000,
                         "First contact"));
   assert(!rr_map_callsign_note_set(&map, "INVALID!", "no"));
   policy.observations_days = 3;
   policy.max_db_mib = 64;
   assert(rr_map_retention_set(&map, &policy));
   rr_map_store_close(&map);
   char file[1100];
   snprintf(file, sizeof(file), "%s/spots.sqlite3", argv[1]);
   struct stat disk;
   assert(stat(file, &disk) == 0 && disk.st_size > 0);
   assert(rr_map_store_open(&map, argv[1]));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 1);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 1);
   assert(count(map.spots, "SELECT count(*) FROM qso_history") == 1);
   assert(count(map.spots,"SELECT count(*) FROM spots WHERE receiver_origin='room:site/#rig2' AND receiver_grid='EN90' AND source='restored'")==1);
   char *memo = rr_map_callsign_note_get(&map, "K3SAVE");
   assert(memo && !strcmp(memo, "Worked portable; great signal"));
   g_free(memo);
   assert(rr_map_retention_get(&map, &policy));
   assert(policy.observations_days == 3 && policy.max_db_mib == 64);
   assert(rr_map_spots_db_bytes(&map) > 0);
   assert(rr_map_store_prune(&map, 1733000500));
   assert(rr_map_store_compact(&map));
   assert(count(map.spots, "SELECT count(*) FROM callsign_seen WHERE callsign='K3SAVE' AND last_cq=1733000400") == 1);
   assert(count(map.spots, "SELECT count(*) FROM qso_history") == 1);
   assert(count(map.spots, "SELECT count(*) FROM callsign_notes") == 1);
   assert(rr_map_store_clear_decodes(&map));
   assert(count(map.spots, "SELECT count(*) FROM spots") == 0);
   assert(count(map.spots, "SELECT count(*) FROM observations") == 0);
   assert(count(map.spots, "SELECT count(*) FROM qso_history") == 1);
   assert(count(map.spots, "SELECT count(*) FROM callsign_notes") == 1);
   assert(count(map.spots, "SELECT count(*) FROM callsign_seen") >= 1);
   assert(rr_map_callsign_note_set(&map, "K3SAVE", ""));
   assert(!rr_map_callsign_note_get(&map, "K3SAVE"));
   rr_map_store_close(&map);
   /* Retention caps still bound persistent history. */
   assert(rr_map_store_open(&map, argv[1]));
   /* Count cap keeps the most recent rows, not the first inserted ones. */
   assert(sqlite3_exec(map.spots,
                       "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM n WHERE x<125) "
                       "INSERT INTO raw_decodes(received_at,source,engine,frequency_hz,message)"
                       " SELECT 1733000000+x,'test','aprs',144390000,'packet' FROM n",
                       NULL, NULL, NULL) == SQLITE_OK);
   policy.spots_days = policy.raw_days = 1;
   policy.spots_max_rows = policy.raw_max_rows = 100;
   assert(rr_map_retention_set(&map, &policy));
   assert(rr_map_store_prune(&map, 1733000300));
   assert(count(map.spots, "SELECT count(*) FROM raw_decodes") == 100);
   rr_map_store_close(&map);
   puts("PASS: offline Maidenhead/APRS, durable spots, callsign/QSO records and pruning");
   return 0;
}
