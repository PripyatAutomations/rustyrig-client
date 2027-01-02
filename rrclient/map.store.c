// SPDX-License-Identifier: GPL-2.0-only
/* Standalone map/spots stores: neither requires a basemap to exist. */
#include <rrclient/map.store.h>
#include <glib.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* A CQ is a standalone decoded token, not a substring of another word. */
bool rr_map_message_is_cq(const char *message) {
   if (!message) {
      return false;
   }
   const unsigned char *p = (const unsigned char *)message;
   while (*p) {
      while (*p && isspace(*p)) {
         p++;
      }
      const unsigned char *start = p;
      while (*p && !isspace(*p)) {
         p++;
      }
      if (p - start == 2 && g_ascii_toupper(start[0]) == 'C' && g_ascii_toupper(start[1]) == 'Q') {
         return true;
      }
   }
   return false;
}
static bool run(sqlite3 *db, const char *sql);
/* Fixed internal table names only. Add columns without rewriting old observations. */
static bool provenance_upgrade(sqlite3 *db,const char *table) {
   char sql[160];
   g_snprintf(sql,sizeof(sql),"PRAGMA table_info(%s)",table);
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(db,sql,-1,&q,NULL)!=SQLITE_OK)return false;
   bool origin=false,grid=false;
   int rc;
   while((rc=sqlite3_step(q))==SQLITE_ROW) {
      const char *name=(const char *)sqlite3_column_text(q,1);
      if(name && !strcmp(name,"receiver_origin"))origin=true;
      if(name && !strcmp(name,"receiver_grid"))grid=true;
   }
   sqlite3_finalize(q);
   if(rc!=SQLITE_DONE)return false;
   if(!origin) {
      g_snprintf(sql,sizeof(sql),"ALTER TABLE %s ADD COLUMN receiver_origin TEXT NOT NULL DEFAULT ''",table);
      if(!run(db,sql))return false;
   }
   if(!grid) {
      g_snprintf(sql,sizeof(sql),"ALTER TABLE %s ADD COLUMN receiver_grid TEXT NOT NULL DEFAULT ''",table);
      if(!run(db,sql))return false;
   }
   return true;
}
static bool spot_schema_upgrade(sqlite3 *db) {
   sqlite3_stmt *q = NULL;
   bool column = false;
   if (sqlite3_prepare_v2(db, "PRAGMA table_info(spots)", -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   while (sqlite3_step(q) == SQLITE_ROW) {
      const char *name = (const char *)sqlite3_column_text(q, 1);
      if (name && !strcmp(name, "is_cq")) {
         column = true;
      }
   }
   sqlite3_finalize(q);
   if(!provenance_upgrade(db,"spots") || !provenance_upgrade(db,"raw_decodes") ||
      !provenance_upgrade(db,"observations"))return false;
   /* Old databases do not carry numeric signal reports. Preserve the
    * difference between unknown SNR and a measured 0 dB value. */
   sqlite3_stmt *snr_columns = NULL;
   bool has_snr = false;
   if (sqlite3_prepare_v2(db, "PRAGMA table_info(spots)", -1, &snr_columns, NULL) != SQLITE_OK) {
      return false;
   }
   while (sqlite3_step(snr_columns) == SQLITE_ROW) {
      const char *name = (const char *)sqlite3_column_text(snr_columns, 1);
      if (name && !strcmp(name, "snr")) {
         has_snr = true;
      }
   }
   sqlite3_finalize(snr_columns);
   if (!has_snr && !run(db, "ALTER TABLE spots ADD COLUMN snr REAL")) {
      return false;
   }
   if (!column) {
      if (!run(db, "ALTER TABLE spots ADD COLUMN is_cq INTEGER NOT NULL DEFAULT 0")) {
         return false;
      }
      /* Upgrade existing spots once without deleting history. */
      if (!run(db, "UPDATE spots SET is_cq = CASE WHEN "
                   "(' ' || upper(replace(replace(replace(message,char(9),' '),"
                   "char(10),' '),char(13),' ')) || ' ') LIKE '% CQ %' "
                   "THEN 1 ELSE 0 END")) {
         return false;
      }
   }
   return run(db, "CREATE INDEX IF NOT EXISTS spots_cq_time "
                  "ON spots(is_cq,received_at DESC)");
}
static bool run(sqlite3 *db, const char *sql) {
   char *error = NULL;
   int rc = sqlite3_exec(db, sql, NULL, NULL, &error);
   if (rc != SQLITE_OK) {
      g_warning("map database: %s", error ? error : sqlite3_errmsg(db));
      sqlite3_free(error);
   }
   return rc == SQLITE_OK;
}
static bool connect_db(sqlite3 **out, const char *directory, const char *file) {
   char *path = g_build_filename(directory, file, NULL);
   int rc = sqlite3_open_v2(path, out, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
   g_free(path);
   if (rc != SQLITE_OK) {
      return false;
   }
   sqlite3_busy_timeout(*out, 1500);
   return run(*out, "PRAGMA journal_mode=WAL; PRAGMA foreign_keys=ON;");
}
bool rr_map_store_open(rr_map_store_t *store, const char *directory) {
   if (!store) {
      return false;
   }
   memset(store, 0, sizeof(*store));
   char *default_dir = NULL;
   if (!directory) {
      const char *base = g_get_user_state_dir();
      default_dir = g_build_filename(base, "rustyrig", NULL);
      directory = default_dir;
   }
   if (g_mkdir_with_parents(directory, 0700) != 0) {
      g_free(default_dir);
      return false;
   }
   /* Keep operator data separate from client.db and the geography cache.
    * Reopen the existing spots.sqlite3, preserving older installations'
    * recorded spots and any future callbook/QSO records across upgrades. */
   bool ok = connect_db(&store->map, directory, "map.sqlite3") &&
             connect_db(&store->spots, directory, "spots.sqlite3");
   g_free(default_dir);
   if (!ok) {
      rr_map_store_close(store);
      return false;
   }
   /* SpatiaLite is optional. Load only the locally installed module, never
    * an arbitrary extension or a path received from a radio/server.
    * ogr2ogr's SQLite/SpatiaLite driver can import Natural Earth layers. */
   sqlite3_enable_load_extension(store->map, 1);
   int rc = sqlite3_load_extension(store->map, "mod_spatialite", NULL, NULL);
   sqlite3_enable_load_extension(store->map, 0);
   store->spatialite = rc == SQLITE_OK;
   if (store->spatialite) {
      /* Initialize the user map database as a genuine SpatiaLite catalog,
       * preserving existing metadata when reopening it. */
      sqlite3_stmt *check = NULL;
      int initialized = 1;
      if (sqlite3_prepare_v2(store->map, "SELECT CheckSpatialMetaData()", -1, &check, NULL) == SQLITE_OK && sqlite3_step(check) == SQLITE_ROW) {
         initialized = sqlite3_column_int(check, 0);
      }
      sqlite3_finalize(check);
      if (!initialized && !run(store->map, "SELECT InitSpatialMetaData(1)")) {
         goto failed;
      }
   }
   if (!run(store->map, "CREATE TABLE IF NOT EXISTS rr_map_layers("
                        "name TEXT PRIMARY KEY, scale INTEGER NOT NULL CHECK(scale IN (50,110)),"
                        "kind TEXT NOT NULL, source TEXT NOT NULL DEFAULT 'Natural Earth',"
                        "installed_at INTEGER NOT NULL DEFAULT (unixepoch()));")) {
      goto failed;
   }
   if (!run(store->spots, "CREATE TABLE IF NOT EXISTS settings("
                          "key TEXT PRIMARY KEY,value TEXT NOT NULL);"
                          "INSERT OR IGNORE INTO settings VALUES('log_all_decodes','0');"
                          "INSERT OR IGNORE INTO settings VALUES('spots_days','90');"
                          "INSERT OR IGNORE INTO settings VALUES('raw_days','14');"
                          "INSERT OR IGNORE INTO settings VALUES('spots_max_rows','50000');"
                          "INSERT OR IGNORE INTO settings VALUES('raw_max_rows','25000');"
                          "INSERT OR IGNORE INTO settings VALUES('observations_days','7');"
                          "INSERT OR IGNORE INTO settings VALUES('max_db_mib','256');"
                          "CREATE TABLE IF NOT EXISTS spots("
                          "id INTEGER PRIMARY KEY,received_at INTEGER NOT NULL,"
                          "source TEXT NOT NULL,mode TEXT NOT NULL,callsign TEXT NOT NULL,"
                          "grid TEXT NOT NULL,lat REAL NOT NULL,lon REAL NOT NULL,"
                          "frequency_hz INTEGER NOT NULL DEFAULT 0,message TEXT NOT NULL DEFAULT '',is_cq INTEGER NOT NULL DEFAULT 0);"
                          "CREATE INDEX IF NOT EXISTS spots_time ON spots(received_at);"
                          "CREATE INDEX IF NOT EXISTS spots_call_time ON spots(callsign,received_at);"
                          /* Session storage is bounded by the retention settings below. */
                          "CREATE TABLE IF NOT EXISTS raw_decodes("
                          "id INTEGER PRIMARY KEY,received_at INTEGER NOT NULL,"
                          "source TEXT NOT NULL,engine TEXT NOT NULL,frequency_hz INTEGER NOT NULL,"
                          "message TEXT NOT NULL);"
                          "CREATE INDEX IF NOT EXISTS decode_time ON raw_decodes(received_at);"
                          /* The compact map feed is always-on but independently bounded. Unlike
                           * optional raw logs, it retains only short decoder messages. */
                          "CREATE TABLE IF NOT EXISTS observations("
                          "id INTEGER PRIMARY KEY,received_at INTEGER NOT NULL,"
                          "source TEXT NOT NULL,engine TEXT NOT NULL,frequency_hz INTEGER NOT NULL,"
                          "message TEXT NOT NULL,is_cq INTEGER NOT NULL,located INTEGER NOT NULL,"
                          "snr REAL);"
                          "CREATE INDEX IF NOT EXISTS observations_time "
                          "ON observations(received_at DESC);"
                          /* Operator records are never subject to automated retention. */
                          "CREATE TABLE IF NOT EXISTS callsign_seen("
                          "callsign TEXT PRIMARY KEY COLLATE NOCASE,"
                          "first_seen INTEGER NOT NULL,last_seen INTEGER NOT NULL,"
                          "last_cq INTEGER NOT NULL DEFAULT 0,seen_count INTEGER NOT NULL DEFAULT 0);"
                          "CREATE TABLE IF NOT EXISTS callsign_notes("
                          "callsign TEXT PRIMARY KEY COLLATE NOCASE, note TEXT NOT NULL,"
                          "modified_at INTEGER NOT NULL);"
                          "CREATE TABLE IF NOT EXISTS qso_history("
                          "id INTEGER PRIMARY KEY, callsign TEXT NOT NULL COLLATE NOCASE,"
                          "started_at INTEGER NOT NULL, band TEXT NOT NULL DEFAULT '',"
                          "mode TEXT NOT NULL DEFAULT '', frequency_hz INTEGER NOT NULL DEFAULT 0,"
                          "notes TEXT NOT NULL DEFAULT '');"
                          "CREATE INDEX IF NOT EXISTS qso_call_time ON qso_history(callsign,started_at DESC);")) {
      goto failed;
   }
   if (!spot_schema_upgrade(store->spots)) {
      goto failed;
   }
   /* Existing databases gain the is_cq column before installing this trigger. */
   if (!run(store->spots,
         "CREATE TRIGGER IF NOT EXISTS spots_seen_insert AFTER INSERT ON spots"
         " WHEN NEW.callsign<>'' BEGIN "
         "INSERT INTO callsign_seen(callsign,first_seen,last_seen,last_cq,seen_count)"
         " VALUES(upper(NEW.callsign),NEW.received_at,NEW.received_at,"
         " CASE WHEN NEW.is_cq=1 THEN NEW.received_at ELSE 0 END,1)"
         " ON CONFLICT(callsign) DO UPDATE SET"
         " first_seen=min(first_seen,excluded.first_seen),"
         " last_seen=max(last_seen,excluded.last_seen),"
         " last_cq=max(last_cq,excluded.last_cq),"
         " seen_count=seen_count+1;"
         "END;")) goto failed;
   /* One-time aggregation for installations that already had persistent spots.
    * Do not overwrite cumulative records generated by the insert trigger. */
   if (!run(store->spots,
         "INSERT OR IGNORE INTO callsign_seen(callsign,first_seen,last_seen,last_cq,seen_count)"
         " SELECT upper(callsign),min(received_at),max(received_at),"
         " coalesce(max(CASE WHEN is_cq=1 THEN received_at END),0),count(*)"
         " FROM spots WHERE callsign<>'' GROUP BY upper(callsign)")) goto failed;
   return true;
failed:
   rr_map_store_close(store);
   return false;
}
void rr_map_store_close(rr_map_store_t *store) {
   if (!store) {
      return;
   }
   if (store->map) {
      sqlite3_close(store->map);
   }
   if (store->spots) {
      sqlite3_close(store->spots);
   }
   memset(store, 0, sizeof(*store));
}
bool rr_map_grid_bounds(const char *grid, rr_map_bounds_t *out) {
   if (!grid || !out) {
      return false;
   }
   size_t n = strlen(grid);
   if (n < 2 || n > 8 || (n & 1)) {
      return false;
   }
   double lon = -180., lat = -90., dx = 20., dy = 10.;
   for (size_t i = 0; i < n; i += 2) {
      int a = g_ascii_toupper(grid[i]), b = g_ascii_toupper(grid[i + 1]);
      if (i == 0) {
         if (a < 'A' || a > 'R' || b < 'A' || b > 'R') {
            return false;
         }
         lon += (a - 'A') * 20.;
         lat += (b - 'A') * 10.;
      } else if (i == 2) {
         if (a < '0' || a > '9' || b < '0' || b > '9') {
            return false;
         }
         dx = 2.;
         dy = 1.;
         lon += (a - '0') * dx;
         lat += (b - '0') * dy;
      } else if (i == 4) {
         if (a < 'A' || a > 'X' || b < 'A' || b > 'X') {
            return false;
         }
         dx = 2. / 24.;
         dy = 1. / 24.;
         lon += (a - 'A') * dx;
         lat += (b - 'A') * dy;
      } else {
         if (a < '0' || a > '9' || b < '0' || b > '9') {
            return false;
         }
         dx = 2. / 240.;
         dy = 1. / 240.;
         lon += (a - '0') * dx;
         lat += (b - '0') * dy;
      }
   }
   *out = (rr_map_bounds_t){.west = lon, .south = lat, .east = lon + dx, .north = lat + dy, .lon = lon + dx / 2., .lat = lat + dy / 2.};
   return true;
}
/* FT8/FT4 'RR73' is an end-of-QSO acknowledgement, not a locator.
 * The same four characters happen to satisfy the Maidenhead grammar
 * (RR73 -> 175 E, 83 N). Never plot it from a decode; a user-entered
 * RR73 can still be treated as a real grid through rr_map_grid_bounds. */
bool rr_map_decode_grid_token(const char *engine,const char *token,rr_map_bounds_t *out) {
   if(!engine || !token || !out)return false;
   if((!g_ascii_strcasecmp(engine,"ft8") ||
       !g_ascii_strcasecmp(engine,"ft4")) &&
      !g_ascii_strcasecmp(token,"RR73"))
      return false;
   return rr_map_grid_bounds(token,out);
}
/* This lookup is deliberately separate from decoder spot storage. It reads
 * optional shared map packages but never writes them, and it does not
 * imply that the operator is located at a point within the locator. */
static bool map_geography_containment(sqlite3 *db, const char *table, const rr_map_bounds_t *box, char *value, size_t capacity) {
   char sql[512];
   snprintf(sql, sizeof(sql),
            "SELECT name FROM %s WHERE "
            "MbrContains(geometry,BuildMbr(?1,?2,?3,?4,4326)) "
            "AND ST_Contains(geometry,BuildMbr(?1,?2,?3,?4,4326)) LIMIT 2",
            table);
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_double(q, 1, box->west);
   sqlite3_bind_double(q, 2, box->south);
   sqlite3_bind_double(q, 3, box->east);
   sqlite3_bind_double(q, 4, box->north);
   bool valid = false;
   if (sqlite3_step(q) == SQLITE_ROW) {
      const char *name = (const char *)sqlite3_column_text(q, 0);
      if (name && *name) {
         g_strlcpy(value, name, capacity);
         valid = sqlite3_step(q) != SQLITE_ROW;
      }
   }
   sqlite3_finalize(q);
   if (!valid) {
      value[0] = 0;
   }
   return valid;
}
static void map_nearest_place(sqlite3 *db, const char *table, const rr_map_bounds_t *box, rr_map_grid_place_t *out) {
   char sql[512];
   /* A 4-degree bounding search limits work to nearby places. The final
    * 200 km cutoff avoids calling a far-away capital a local city. */
   snprintf(sql, sizeof(sql),
            "SELECT name,ST_X(geometry),ST_Y(geometry) FROM %s WHERE "
            "MbrIntersects(geometry,BuildMbr(?1,?2,?3,?4,4326))",
            table);
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK) {
      return;
   }
   sqlite3_bind_double(q, 1, box->lon - 4.);
   sqlite3_bind_double(q, 2, box->lat - 4.);
   sqlite3_bind_double(q, 3, box->lon + 4.);
   sqlite3_bind_double(q, 4, box->lat + 4.);
   double best = 200.;
   while (sqlite3_step(q) == SQLITE_ROW) {
      const char *name = (const char *)sqlite3_column_text(q, 0);
      if (!name || !*name) {
         continue;
      }
      double lon = sqlite3_column_double(q, 1), lat = sqlite3_column_double(q, 2);
      double dlat = (lat - box->lat) * (M_PI / 180.);
      double dlon = (lon - box->lon) * (M_PI / 180.);
      double x = sin(dlat / 2.), y = sin(dlon / 2.);
      double h = x * x + cos(lat * M_PI / 180.) * cos(box->lat * M_PI / 180.) * y * y;
      double distance = 12742. * asin(sqrt(fmin(1., fmax(0., h))));
      if (distance >= best) {
         continue;
      }
      best = distance;
      g_strlcpy(out->place, name, sizeof(out->place));
      out->place_distance_km = distance;
   }
   sqlite3_finalize(q);
}
bool rr_map_grid_place_lookup(const char *grid, rr_map_grid_place_t *out) {
   rr_map_bounds_t box;
   if (!out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   if (!rr_map_grid_bounds(grid, &box) || strlen(grid) < 4) {
      return false;
   }
   const char *override = g_getenv("RR_MAPDATA_DIR");
   char *user_dir = g_build_filename(g_get_user_data_dir(), "rustyrig", "maps", NULL);
   const char *directories[] = {override, "/usr/share/rustyrig/maps", user_dir};
   for (int scale = 50; scale <= 110; scale += 60) {
      for (unsigned i = 0; i < G_N_ELEMENTS(directories); i++) {
         if (!directories[i] || !*directories[i]) {
            continue;
         }
         char *path = g_strdup_printf("%s/%dm.sqlite3", directories[i], scale);
         if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_free(path);
            continue;
         }
         sqlite3 *db = NULL;
         int rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
         g_free(path);
         if (rc != SQLITE_OK) {
            if (db) {
               sqlite3_close(db);
            }
            continue;
         }
         sqlite3_enable_load_extension(db, 1);
         rc = sqlite3_load_extension(db, "mod_spatialite", NULL, NULL);
         sqlite3_enable_load_extension(db, 0);
         if (rc != SQLITE_OK) {
            sqlite3_close(db);
            continue;
         }
         char table[48];
         if (!out->country[0]) {
            snprintf(table, sizeof(table), "ne%d_countries", scale);
            map_geography_containment(db, table, &box, out->country, sizeof(out->country));
         }
         if (!out->region[0]) {
            snprintf(table, sizeof(table), "ne%d_admin1", scale);
            map_geography_containment(db, table, &box, out->region, sizeof(out->region));
         }
         if (!out->place[0]) {
            snprintf(table, sizeof(table), "ne%d_places", scale);
            map_nearest_place(db, table, &box, out);
         }
         sqlite3_close(db);
         /* One valid local/source database per scale is enough. */
         break;
      }
   }
   g_free(user_dir);
   return out->country[0] || out->region[0] || out->place[0];
}
/* Own connection so attaching a dataset never mutates a live writer.
 * The only attached path is obtained from our existing store, not SQL
 * supplied by a caller. URI mode=ro protects both files independently. */
bool rr_map_gis_open_readonly(const rr_map_store_t *store, sqlite3 **out) {
   if(!out)return false;
   *out=NULL;
   if(!store || !store->map || !store->spots)return false;
   const char *geo=sqlite3_db_filename(store->map,"main");
   const char *spots=sqlite3_db_filename(store->spots,"main");
   if(!geo || !*geo || !spots || !*spots)return false;
   gchar *uri=g_filename_to_uri(spots,NULL,NULL);
   if(!uri)return false;
   gchar *readonly=g_strconcat(uri,"?mode=ro",NULL);
   g_free(uri);
   sqlite3 *db=NULL;
   sqlite3_stmt *q=NULL;
   bool ok=sqlite3_open_v2(geo,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_URI|SQLITE_OPEN_FULLMUTEX,NULL)==SQLITE_OK;
   if(ok) {
      sqlite3_busy_timeout(db,250);
      if(store->spatialite) {
         sqlite3_enable_load_extension(db,1);
         ok=sqlite3_load_extension(db,"mod_spatialite",NULL,NULL)==SQLITE_OK;
         sqlite3_enable_load_extension(db,0);
      }
   }
   if(ok)ok=sqlite3_prepare_v2(db,"ATTACH DATABASE ?1 AS history",-1,&q,NULL)==SQLITE_OK;
   if(ok)ok=sqlite3_bind_text(q,1,readonly,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
             sqlite3_step(q)==SQLITE_DONE;
   sqlite3_finalize(q);
   g_free(readonly);
   if(ok)ok=sqlite3_db_readonly(db,"main")==1 &&
             sqlite3_db_readonly(db,"history")==1 &&
             sqlite3_exec(db,"PRAGMA query_only=ON",NULL,NULL,NULL)==SQLITE_OK;
   if(!ok) {if(db)sqlite3_close(db);return false;}
   *out=db;
   return true;
}

/* One vocabulary for the headless parser and UI completion. The language
 * compiles into typed parameters, not concatenated SQL. */
static const struct {const char *name;unsigned args;} map_query_clauses[]={
   {"AT",2},{"WITHIN",2},{"LAST",2},{"MODE",1},{"PREFIX",1},{"CQ",0}
};
static int map_query_clause(const char *word) {
   for(unsigned i=0;i<G_N_ELEMENTS(map_query_clauses);i++)
      if(!g_ascii_strcasecmp(word,map_query_clauses[i].name))return (int)i;
   return -1;
}
static bool map_query_number(const char *word,double *value) {
   char *end=NULL;
   *value=g_ascii_strtod(word,&end);
   return end!=word && !*end && isfinite(*value);
}
bool rr_map_query_parse(const char *text,rr_map_spot_query_t *query,
   char mode[33],char prefix[33],char *error,size_t error_size) {
   if(error && error_size)error[0]=0;
   if(!text || !query || !mode || !prefix || strlen(text)>2048) {
      if(error && error_size)g_strlcpy(error,"Invalid or oversized query",error_size);
      return false;
   }
   gchar **argv=NULL;
   gint argc=0;
   if(!g_shell_parse_argv(text,&argc,&argv,NULL) || argc<1 ||
      g_ascii_strcasecmp(argv[0],"SPOTS")) {
      if(error && error_size)g_strlcpy(error,"Query must start with SPOTS",error_size);
      g_strfreev(argv);return false;
   }
   rr_map_spot_query_t q=*query;
   char new_mode[33]="",new_prefix[33]="";
   unsigned seen=0;
   const char *why=NULL;
   for(int i=1;i<argc && !why;) {
      int clause=map_query_clause(argv[i++]);
      if(clause<0) {why="Unknown clause (AT, WITHIN, LAST, MODE, PREFIX, CQ)";break;}
      if(seen&(1u<<clause)) {why="Duplicate clause";break;}
      if((unsigned)(argc-i)<map_query_clauses[clause].args) {why="Incomplete clause";break;}
      seen|=1u<<clause;
      double x=0.,y=0.;
      switch(clause) {
      case 0:
         if(!map_query_number(argv[i],&x) || !map_query_number(argv[i+1],&y) ||
            fabs(x)>90. || fabs(y)>180.)why="AT requires valid latitude longitude";
         else {q.lat=x;q.lon=y;}
         break;
      case 1:
         if(!map_query_number(argv[i],&x) || x<0. || x>20020. ||
            g_ascii_strcasecmp(argv[i+1],"KM"))why="WITHIN requires 0–20020 KM";
         else q.radius_km=x;
         break;
      case 2: {
         const char *unit=argv[i+1];
         const double multiplier=!g_ascii_strcasecmp(unit,"MIN")?60.:
            !g_ascii_strcasecmp(unit,"H")?3600.:!g_ascii_strcasecmp(unit,"D")?86400.:0.;
         if(!map_query_number(argv[i],&x) || x<=0. || !multiplier ||
            x>7776000./multiplier || q.until<0)why="LAST requires a positive duration, up to 90 days (MIN, H, D)";
         else {const int64_t seconds=(int64_t)ceil(x*multiplier);q.since=q.until>seconds?q.until-seconds:0;}
         break;
      }
      case 3:
         if(!*argv[i] || strlen(argv[i])>32)why="MODE requires a name (up to 32 bytes) or ANY";
         else if(g_ascii_strcasecmp(argv[i],"ANY"))g_strlcpy(new_mode,argv[i],sizeof(new_mode));
         break;
      case 4:
         if(!*argv[i] || strlen(argv[i])>32)why="PREFIX requires a nonempty value (up to 32 bytes)";
         else g_strlcpy(new_prefix,argv[i],sizeof(new_prefix));
         break;
      case 5:q.cq_only=true;break;
      }
      i+=(int)map_query_clauses[clause].args;
   }
   g_strfreev(argv);
   if(why) {if(error && error_size)g_strlcpy(error,why,error_size);return false;}
   if(seen&(1u<<3)) {g_strlcpy(mode,new_mode,33);q.mode=mode;}
   if(seen&(1u<<4)) {g_strlcpy(prefix,new_prefix,33);q.callsign_prefix=prefix;}
   *query=q;
   return true;
}
size_t rr_map_query_complete(const char *before,const char *partial,
   const char **matches,size_t capacity) {
   if(!before || !partial || !matches || !capacity || strlen(before)>2048)return 0;
   static const char *const start[]={"SPOTS"};
   static const char *const km[]={"KM"};
   static const char *const units[]={"MIN","H","D"};
   static const char *const modes[]={"ANY","APRS","CW","FT4","FT8","JT65","JT9","MFSK32","MFSK64",
      "NAVTEX","OLIVIA","PSK31","RTTY","SSTV","WEFAX","WSPR"};
   const char *choices[G_N_ELEMENTS(map_query_clauses)];
   const char *const *options=NULL;
   size_t n=0;
   gchar *line=g_strdup(before);
   g_strstrip(line);
   gchar **argv=NULL;
   gint argc=0;
   unsigned seen=0;
   if(!*line) {options=start;n=G_N_ELEMENTS(start);}
   else if(g_shell_parse_argv(line,&argc,&argv,NULL) && argc>0 &&
           !g_ascii_strcasecmp(argv[0],"SPOTS")) {
      bool valid=true,waiting=false;
      for(int i=1;i<argc;) {
         int clause=map_query_clause(argv[i++]);
         if(clause<0 || (seen&(1u<<clause))) {valid=false;break;}
         seen|=1u<<clause;
         unsigned supplied=(unsigned)(argc-i);
         if(supplied<map_query_clauses[clause].args) {
            waiting=true;
            if(clause==1 && supplied==1) {options=km;n=G_N_ELEMENTS(km);}
            else if(clause==2 && supplied==1) {options=units;n=G_N_ELEMENTS(units);}
            else if(clause==3) {options=modes;n=G_N_ELEMENTS(modes);}
            break;
         }
         i+=(int)map_query_clauses[clause].args;
      }
      if(valid && !waiting) {
         options=choices;
         for(unsigned i=0;i<G_N_ELEMENTS(map_query_clauses);i++)
            if(!(seen&(1u<<i)))choices[n++]=map_query_clauses[i].name;
      }
   }
   size_t count=0;
   for(size_t i=0;i<n && count<capacity;i++)
      if(!g_ascii_strncasecmp(options[i],partial,strlen(partial)))matches[count++]=options[i];
   g_strfreev(argv);g_free(line);
   return count;
}

/* Indexed time window and spherical-cap bounding box before exact
 * great-circle filtering. Longitude wrap and polar caps are explicit.
 * No spatial extension required for the reception position query. */
rr_map_query_status_t rr_map_query_spots(const rr_map_store_t *store,
   const rr_map_spot_query_t *query, rr_map_spot_result_t *rows,
   size_t capacity, size_t *count) {
   if(count)*count=0;
   if(!query || !rows || !count || !capacity || capacity>RR_MAP_QUERY_MAX_RESULTS ||
      !isfinite(query->lat) || fabs(query->lat)>90. ||
      !isfinite(query->lon) || fabs(query->lon)>180. ||
      !isfinite(query->radius_km) || query->radius_km<0. ||
      query->radius_km>20020. || query->since<0 || query->until<query->since ||
      (query->callsign_prefix && strlen(query->callsign_prefix)>32) ||
      (query->mode && strlen(query->mode)>32))
      return RR_MAP_QUERY_ERROR;
   const double rad=M_PI/180., radius=6371.;
   const double angular=fmin(M_PI,query->radius_km/radius);
   const double latitude=query->lat*rad;
   const double south=fmax(-90.,query->lat-angular/rad);
   const double north=fmin(90.,query->lat+angular/rad);
   double half_lon=180.;
   if(south> -90. && north<90.)
      half_lon=asin(fmin(1.,sin(angular)/cos(latitude)))/rad;
   sqlite3 *db=NULL;
   if(!rr_map_gis_open_readonly(store,&db))return RR_MAP_QUERY_ERROR;
   sqlite3_stmt *q=NULL;
   const char *sql=
      "SELECT id,received_at,frequency_hz,lat,lon,callsign,grid,mode,snr "
      "FROM history.spots WHERE received_at BETWEEN ?1 AND ?2 "
      "AND lat BETWEEN ?3 AND ?4 "
      "AND (abs(lon-?5)<=?6 OR abs(lon-?5)>=360.-?6) "
      "AND (?7='' OR substr(callsign,1,length(?7))=?7 COLLATE NOCASE) "
      "AND (?8='' OR mode=?8 COLLATE NOCASE) AND (?9=0 OR is_cq=1) "
      "ORDER BY received_at DESC,id DESC LIMIT 20001";
   if(sqlite3_prepare_v2(db,sql,-1,&q,NULL)!=SQLITE_OK) {
      sqlite3_close(db);return RR_MAP_QUERY_ERROR;
   }
   sqlite3_bind_int64(q,1,query->since);
   sqlite3_bind_int64(q,2,query->until);
   sqlite3_bind_double(q,3,south);
   sqlite3_bind_double(q,4,north);
   sqlite3_bind_double(q,5,query->lon);
   sqlite3_bind_double(q,6,half_lon);
   sqlite3_bind_text(q,7,query->callsign_prefix?query->callsign_prefix:"",-1,SQLITE_TRANSIENT);
   sqlite3_bind_text(q,8,query->mode?query->mode:"",-1,SQLITE_TRANSIENT);
   sqlite3_bind_int(q,9,query->cq_only);
   rr_map_query_status_t status=RR_MAP_QUERY_OK;
   unsigned scanned=0;
   int rc;
   while((rc=sqlite3_step(q))==SQLITE_ROW) {
      if(++scanned>20000) {status=RR_MAP_QUERY_TRUNCATED;break;}
      const double lat=sqlite3_column_double(q,3),lon=sqlite3_column_double(q,4);
      if(!isfinite(lat) || fabs(lat)>90. || !isfinite(lon) || fabs(lon)>180.)continue;
      const double dlat=(lat-query->lat)*rad;
      const double dlon=remainder(lon-query->lon,360.)*rad;
      const double x=sin(dlat/2.),y=sin(dlon/2.);
      const double hav=x*x+cos(latitude)*cos(lat*rad)*y*y;
      const double distance=2.*radius*asin(sqrt(fmin(1.,fmax(0.,hav))));
      if(distance>query->radius_km+1e-8)continue;
      if(*count==capacity) {status=RR_MAP_QUERY_TRUNCATED;break;}
      rr_map_spot_result_t *out=&rows[(*count)++];
      memset(out,0,sizeof(*out));
      out->id=sqlite3_column_int64(q,0);
      out->received_at=sqlite3_column_int64(q,1);
      out->frequency_hz=sqlite3_column_int64(q,2);
      out->lat=lat;out->lon=lon;out->distance_km=distance;
      const char *call=(const char *)sqlite3_column_text(q,5);
      const char *grid=(const char *)sqlite3_column_text(q,6);
      const char *mode=(const char *)sqlite3_column_text(q,7);
      g_strlcpy(out->callsign,call?call:"",sizeof(out->callsign));
      g_strlcpy(out->grid,grid?grid:"",sizeof(out->grid));
      g_strlcpy(out->mode,mode?mode:"",sizeof(out->mode));
      out->snr_known=sqlite3_column_type(q,8)!=SQLITE_NULL;
      out->snr=sqlite3_column_double(q,8);
   }
   if(rc!=SQLITE_DONE && rc!=SQLITE_ROW) { *count=0;status=RR_MAP_QUERY_ERROR; }
   sqlite3_finalize(q);
   sqlite3_close(db);
   return status;
}
/* Persist only a validated locator attached to a captured identity. */
static void bind_provenance(sqlite3_stmt *q,int index,const char *origin,const char *grid) {
   bool known=origin && *origin && strlen(origin)<1024;
   rr_map_bounds_t bounds;
   sqlite3_bind_text(q,index,known?origin:"",-1,SQLITE_TRANSIENT);
   sqlite3_bind_text(q,index+1,known && grid && rr_map_grid_bounds(grid,&bounds)?grid:"",-1,SQLITE_TRANSIENT);
}
bool rr_map_spot_add(rr_map_store_t *store, const char *source, const char *mode, const char *callsign, const char *grid, uint64_t frequency_hz,
                     const char *message, int64_t timestamp) {
   return rr_map_spot_add_origin(store,source,mode,callsign,grid,frequency_hz,message,timestamp,NULL,NULL);
}
bool rr_map_spot_add_origin(rr_map_store_t *store,const char *source,const char *mode,
   const char *callsign,const char *grid,uint64_t frequency_hz,const char *message,
   int64_t timestamp,const char *origin,const char *receiver_grid) {
   if (!store || !store->spots || !source || !mode || !callsign || !grid) {
      return false;
   }
   rr_map_bounds_t bounds;
   if (!rr_map_grid_bounds(grid, &bounds) || strlen(callsign) > 32 || strlen(source) > 128 || strlen(mode) > 32 || (message && strlen(message) > 2048)) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   const char *sql = "INSERT INTO spots(received_at,source,mode,callsign,"
                     "grid,lat,lon,frequency_hz,message,is_cq,receiver_origin,receiver_grid) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)";
   if (sqlite3_prepare_v2(store->spots, sql, -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int64(q, 1, timestamp);
   sqlite3_bind_text(q, 2, source, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 3, mode, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 4, callsign, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 5, grid, -1, SQLITE_TRANSIENT);
   sqlite3_bind_double(q, 6, bounds.lat);
   sqlite3_bind_double(q, 7, bounds.lon);
   sqlite3_bind_int64(q, 8, (sqlite3_int64)frequency_hz);
   sqlite3_bind_text(q, 9, message ? message : "", -1, SQLITE_TRANSIENT);
   sqlite3_bind_int(q, 10, rr_map_message_is_cq(message));
   bind_provenance(q,11,origin,receiver_grid);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
/* Strict uncompressed APRS latitude/longitude decoder. We deliberately
 * do not guess coordinates from a callsign or the human-readable Dire Wolf
 * annotations; only a full AX.25 position field counts as a location. */
static bool aprs_digits(const char *s, size_t n) {
   for (size_t i = 0; i < n; i++) {
      if (!g_ascii_isdigit(s[i])) {
         return false;
      }
   }
   return true;
}
static bool aprs_coordinate(const char *s, bool latitude, double *out) {
   unsigned degrees = latitude ? 2u : 3u;
   size_t len = degrees + 6u;
   if (!aprs_digits(s, degrees + 2) || s[degrees + 2] != '.' || !aprs_digits(s + degrees + 3, 2)) {
      return false;
   }
   char hemisphere = s[len - 1];
   if (latitude ? (hemisphere != 'N' && hemisphere != 'S') : (hemisphere != 'E' && hemisphere != 'W')) {
      return false;
   }
   unsigned deg = 0;
   for (unsigned i = 0; i < degrees; i++) {
      deg = deg * 10u + (unsigned)(s[i] - '0');
   }
   unsigned min = (unsigned)(s[degrees] - '0') * 10u + (unsigned)(s[degrees + 1] - '0');
   unsigned centi = (unsigned)(s[degrees + 3] - '0') * 10u + (unsigned)(s[degrees + 4] - '0');
   if (min >= 60u || deg > (latitude ? 90u : 180u) || (deg == (latitude ? 90u : 180u) && (min || centi))) {
      return false;
   }
   *out = (double)deg + ((double)min + (double)centi / 100.) / 60.;
   if (hemisphere == 'S' || hemisphere == 'W') {
      *out = -*out;
   }
   return true;
}
/* APRS compressed position: symbol table, four base-91 latitude chars,
 * four base-91 longitude chars, and symbol. No altitude/course guessing. */
static bool aprs_base91(const char *s, unsigned *out) {
   unsigned value = 0;
   for (unsigned i = 0; i < 6; i++) {
      if ((unsigned char)s[i] < 33 || (unsigned char)s[i] > 123) {
         return false;
      }
      value = value * 91u + (unsigned)((unsigned char)s[i] - 33);
   }
   *out = value;
   return true;
}
static bool aprs_compressed(const char *s, double *lat, double *lon, char *table, char *symbol) {
   if (strlen(s) < 10) {
      return false;
   }
   char t = s[0];
   if (t != '/' && t != '\\' && !g_ascii_isalnum(t)) {
      return false;
   }
   unsigned encoded_lat = 0, encoded_lon = 0;
   if (!aprs_base91(s + 1, &encoded_lat) || !aprs_base91(s + 5, &encoded_lon)) {
      return false;
   }
   double la = 90. - (double)encoded_lat / 380926.;
   double lo = -180. + (double)encoded_lon / 190463.;
   if (!isfinite(la) || !isfinite(lo) || fabs(la) > 90. || fabs(lo) > 180. || (unsigned char)s[9] < 33 || (unsigned char)s[9] > 126) {
      return false;
   }
   *lat = la;
   *lon = lo;
   *table = t;
   *symbol = s[9];
   return true;
}
bool rr_map_aprs_position_parse(const char *line, rr_map_aprs_position_t *out) {
   if (!line || !out || strlen(line) > 2048) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   /* Dire Wolf may prepend a channel indicator or timestamp. Look for an
    * AX.25 source token, then stop at the first ':' after its '>'. */
   const char *candidate = line;
   for (; *candidate; candidate++) {
      if (candidate != line && !g_ascii_isspace(candidate[-1])) {
         continue;
      }
      const char *p = candidate;
      unsigned size = 0;
      bool alpha = false, digit = false;
      while ((g_ascii_isalnum(*p) || *p == '-') && size < 15) {
         alpha |= g_ascii_isalpha(*p) != 0;
         digit |= g_ascii_isdigit(*p) != 0;
         p++;
         size++;
      }
      if (!size || !alpha || !digit || *p != '>') {
         continue;
      }
      const char *colon = strchr(p + 1, ':');
      if (!colon || colon - p > 100) {
         continue;
      }
      /* No embedded line breaks or malformed destination/path. */
      bool path_ok = true;
      for (const char *q = p + 1; q < colon; q++) {
         if (!(g_ascii_isalnum(*q) || *q == '-' || *q == ',' || *q == '*')) {
            path_ok = false;
            break;
         }
      }
      if (!path_ok || colon == p + 1) {
         continue;
      }
      const char *payload = colon + 1;
      if (!*payload || !strchr("!=/@", *payload)) {
         continue;
      }
      bool timestamped = (*payload == '/' || *payload == '@');
      payload++;
      if (timestamped) {
         if (strlen(payload) < 7u || !aprs_digits(payload, 6) || !strchr("zh/", payload[6])) {
            continue;
         }
         payload += 7;
      }
      double lat = 0, lon = 0;
      char table = 0, symbol = 0;
      /* An uncompressed-looking packet with invalid coordinates must
       * never be reinterpreted as base91. That could invent a location. */
      bool plain_form = strlen(payload) >= 19 && payload[4] == '.';
      if (plain_form) {
         if (!aprs_coordinate(payload, true, &lat) || !aprs_coordinate(payload + 9, false, &lon)) {
            continue;
         }
         table = payload[8];
         symbol = payload[18];
         if ((table != '/' && table != '\\') || (unsigned char)symbol < 33 || (unsigned char)symbol > 126) {
            continue;
         }
      } else if (!aprs_compressed(payload, &lat, &lon, &table, &symbol)) {
         continue;
      }
      if (size >= sizeof(out->callsign)) {
         continue;
      }
      for (unsigned i = 0; i < size; i++) {
         out->callsign[i] = g_ascii_toupper(candidate[i]);
      }
      out->callsign[size] = 0;
      out->lat = lat;
      out->lon = lon;
      out->symbol_table = table;
      out->symbol = symbol;
      return true;
   }
   return false;
}
bool rr_map_aprs_position_add(rr_map_store_t *store, const char *source, uint64_t frequency_hz, const char *message, int64_t timestamp) {
   return rr_map_aprs_position_add_origin(store,source,frequency_hz,message,timestamp,NULL,NULL);
}
bool rr_map_aprs_position_add_origin(rr_map_store_t *store,const char *source,
   uint64_t frequency_hz,const char *message,int64_t timestamp,const char *origin,const char *receiver_grid) {
   if (!store || !store->spots || !source || !message || strlen(source) > 128 || strlen(message) > 2048) {
      return false;
   }
   rr_map_aprs_position_t position;
   if (!rr_map_aprs_position_parse(message, &position)) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   const char *sql = "INSERT INTO spots(received_at,source,mode,callsign,"
                     "grid,lat,lon,frequency_hz,message,is_cq,receiver_origin,receiver_grid) "
                     "VALUES(?1,?2,'aprs',?3,'',?4,?5,?6,?7,0,?8,?9)";
   if (sqlite3_prepare_v2(store->spots, sql, -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int64(q, 1, timestamp);
   sqlite3_bind_text(q, 2, source, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 3, position.callsign, -1, SQLITE_TRANSIENT);
   sqlite3_bind_double(q, 4, position.lat);
   sqlite3_bind_double(q, 5, position.lon);
   sqlite3_bind_int64(q, 6, (sqlite3_int64)frequency_hz);
   sqlite3_bind_text(q, 7, message, -1, SQLITE_TRANSIENT);
   bind_provenance(q,8,origin,receiver_grid);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
/* Defaults remain conservative even for an upgraded or damaged settings
 * table. Row count caps are independent of SQLite page allocation. */
static rr_map_retention_t retention_defaults(void) {
   return (rr_map_retention_t){90u, 14u, 50000u, 25000u, 7u, 256u};
}
static bool retention_valid(const rr_map_retention_t *v) {
   return v && v->spots_days >= 1 && v->spots_days <= 3650 && v->raw_days >= 1 && v->raw_days <= 3650 && v->spots_max_rows >= 100 &&
          v->spots_max_rows <= 500000 && v->raw_max_rows >= 100 && v->raw_max_rows <= 500000 &&
          v->observations_days >= 1 && v->observations_days <= 3650 &&
          v->max_db_mib >= 16 && v->max_db_mib <= 8192;
}
bool rr_map_retention_get(rr_map_store_t *store, rr_map_retention_t *out) {
   if (!store || !store->spots || !out) {
      return false;
   }
   *out = retention_defaults();
   const char *const names[] = {"spots_days", "raw_days", "spots_max_rows", "raw_max_rows", "observations_days", "max_db_mib"};
   unsigned *const slots[] = {&out->spots_days, &out->raw_days, &out->spots_max_rows, &out->raw_max_rows,
                             &out->observations_days, &out->max_db_mib};
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots, "SELECT value FROM settings WHERE key=?1", -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   for (unsigned i = 0; i < 6; i++) {
      sqlite3_reset(q);
      sqlite3_clear_bindings(q);
      sqlite3_bind_text(q, 1, names[i], -1, SQLITE_STATIC);
      if (sqlite3_step(q) != SQLITE_ROW) {
         continue;
      }
      const char *value = (const char *)sqlite3_column_text(q, 0);
      if (!value || !*value) {
         continue;
      }
      char *end = NULL;
      guint64 parsed = g_ascii_strtoull(value, &end, 10);
      if (end && !*end && parsed <= 500000) {
         *slots[i] = (unsigned)parsed;
      }
   }
   sqlite3_finalize(q);
   if (!retention_valid(out)) {
      *out = retention_defaults();
      return false;
   }
   return true;
}
bool rr_map_retention_set(rr_map_store_t *store, const rr_map_retention_t *v) {
   if (!store || !store->spots || !retention_valid(v)) {
      return false;
   }
   if (!run(store->spots, "BEGIN IMMEDIATE")) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   bool good = sqlite3_prepare_v2(store->spots,
                                  "INSERT INTO settings(key,value) VALUES(?1,?2) "
                                  "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
                                  -1, &q, NULL) == SQLITE_OK;
   const char *names[] = {"spots_days", "raw_days", "spots_max_rows", "raw_max_rows", "observations_days", "max_db_mib"};
   unsigned values[] = {v->spots_days, v->raw_days, v->spots_max_rows, v->raw_max_rows,
                        v->observations_days, v->max_db_mib};
   for (unsigned i = 0; good && i < 6; i++) {
      char number[24];
      snprintf(number, sizeof(number), "%u", values[i]);
      sqlite3_reset(q);
      sqlite3_clear_bindings(q);
      sqlite3_bind_text(q, 1, names[i], -1, SQLITE_STATIC);
      sqlite3_bind_text(q, 2, number, -1, SQLITE_TRANSIENT);
      good = sqlite3_step(q) == SQLITE_DONE;
   }
   sqlite3_finalize(q);
   if (!good) {
      run(store->spots, "ROLLBACK");
      return false;
   }
   return run(store->spots, "COMMIT");
}
static bool retention_delete_before(sqlite3 *db, const char *table, int64_t before) {
   char sql[140];
   snprintf(sql, sizeof(sql), "DELETE FROM %s WHERE received_at < ?1", table);
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int64(q, 1, before);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
static bool retention_cap_rows(sqlite3 *db, const char *table, unsigned max) {
   char sql[250];
   /* Keep most recent N observations, not necessarily highest IDs after
    * a historical import. Tables are fixed literals, never user input. */
   snprintf(sql, sizeof(sql),
            "DELETE FROM %s WHERE id IN "
            "(SELECT id FROM %s ORDER BY received_at DESC,id DESC LIMIT -1 OFFSET ?1)",
            table, table);
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int(q, 1, (int)max);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
bool rr_map_store_clear_decodes(rr_map_store_t *store) {
   if (!store || !store->spots)
      return false;
   sqlite3 *db = store->spots;
   /* One transaction avoids leaving the map/feed out of sync if a write
    * fails. SQLite settings and cached geography are deliberately untouched. */
   if (!run(db, "BEGIN IMMEDIATE"))
      return false;
   if (!run(db, "DELETE FROM spots;"
                "DELETE FROM observations;"
                "DELETE FROM raw_decodes;")) {
      (void)run(db, "ROLLBACK");
      return false;
   }
   if (!run(db, "COMMIT")) {
      (void)run(db, "ROLLBACK");
      return false;
   }
   return true;
}
static uint64_t map_pragma_u64(sqlite3 *db, const char *sql) {
   sqlite3_stmt *q = NULL;
   uint64_t n = 0;
   if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) == SQLITE_OK &&
       sqlite3_step(q) == SQLITE_ROW)
      n = (uint64_t)sqlite3_column_int64(q, 0);
   sqlite3_finalize(q);
   return n;
}
uint64_t rr_map_spots_db_bytes(rr_map_store_t *store) {
   if (!store || !store->spots) return 0;
   uint64_t pages = map_pragma_u64(store->spots, "PRAGMA page_count");
   uint64_t size = map_pragma_u64(store->spots, "PRAGMA page_size");
   return pages * size;
}
bool rr_map_store_compact(rr_map_store_t *store) {
   if (!store || !store->spots) return false;
   /* Explicit operator action only, never from the live decoder hot path. */
   if (!run(store->spots, "VACUUM")) return false;
   return sqlite3_wal_checkpoint_v2(store->spots, NULL,
                                    SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL) == SQLITE_OK;
}
/* Trim oldest expendable history in bounded batches; never drop manual records.
 * SQLite's file may remain larger until a later VACUUM/checkpoint. */
static bool map_prune_capacity(sqlite3 *db, unsigned max_mib) {
   const uint64_t budget = (uint64_t)max_mib * 1024u * 1024u;
   const char *tables[] = {"raw_decodes", "observations", "spots"};
   uint64_t page_size = map_pragma_u64(db, "PRAGMA page_size");
   if (!page_size) return false;
   for (unsigned pass = 0; pass < 128; pass++) {
      uint64_t used = map_pragma_u64(db, "PRAGMA page_count") -
                      map_pragma_u64(db, "PRAGMA freelist_count");
      if (used * page_size <= budget) return true;
      bool deleted = false;
      for (unsigned t = 0; t < G_N_ELEMENTS(tables); t++) {
         char sql[256];
         g_snprintf(sql, sizeof(sql),
            "DELETE FROM %s WHERE id IN "
            "(SELECT id FROM %s ORDER BY received_at ASC,id ASC LIMIT 250)",
            tables[t], tables[t]);
         if (!run(db, sql)) return false;
         if (sqlite3_changes(db) > 0) { deleted = true; break; }
      }
      if (!deleted) return true; /* Protected notes/QSOs cannot be pruned. */
   }
   return true; /* Remaining history gets trimmed on the next maintenance pass. */
}
bool rr_map_store_prune(rr_map_store_t *store, int64_t now) {
   if (!store || !store->spots || now < 86400) {
      return false;
   }
   rr_map_retention_t v;
   if (!rr_map_retention_get(store, &v)) {
      return false;
   }
   sqlite3 *db = store->spots;
   if (!run(db, "BEGIN IMMEDIATE")) {
      return false;
   }
   bool ok = retention_delete_before(db, "spots", now - (int64_t)v.spots_days * 86400) &&
             retention_delete_before(db, "raw_decodes", now - (int64_t)v.raw_days * 86400) && retention_delete_before(db, "observations", now - (int64_t)v.observations_days * 86400) &&
             retention_cap_rows(db, "spots", v.spots_max_rows) && retention_cap_rows(db, "raw_decodes", v.raw_max_rows) &&
             retention_cap_rows(db, "observations", 5000) &&
             map_prune_capacity(db, v.max_db_mib);
   if (!ok) {
      run(db, "ROLLBACK");
      return false;
   }
   if (!run(db, "COMMIT")) {
      return false;
   }
   /* PASSIVE checkpoint does not stall the map renderer or decoder writer. */
   sqlite3_wal_checkpoint_v2(db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
   return true;
}
bool rr_map_store_maintain_at(const char *directory, int64_t now) {
   gchar *default_dir = NULL;
   if (!directory) {
      default_dir = g_build_filename(g_get_user_state_dir(), "rustyrig", NULL);
      directory = default_dir;
   }
   char *path = g_build_filename(directory, "spots.sqlite3", NULL);
   sqlite3 *db = NULL;
   bool ok = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL) == SQLITE_OK;
   g_free(path);
   g_free(default_dir);
   if (ok) {
      sqlite3_busy_timeout(db, 1500);
      rr_map_store_t local = {.spots = db};
      ok = rr_map_store_prune(&local, now);
   }
   if (db) {
      sqlite3_close(db);
   }
   return ok;
}
bool rr_map_log_all_decodes(rr_map_store_t *store) {
   if (!store || !store->spots) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   bool enabled = false;
   if (sqlite3_prepare_v2(store->spots, "SELECT value FROM settings WHERE key='log_all_decodes'", -1, &q, NULL) == SQLITE_OK && sqlite3_step(q) == SQLITE_ROW) {
      enabled = !strcmp((const char *)sqlite3_column_text(q, 0), "1");
   }
   sqlite3_finalize(q);
   return enabled;
}

bool rr_map_set_log_all_decodes(rr_map_store_t *store, bool enabled) {
   if (!store || !store->spots) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots,
                          "INSERT INTO settings(key,value) VALUES('log_all_decodes',?1)"
                          " ON CONFLICT(key) DO UPDATE SET value=excluded.value",
                          -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_text(q, 1, enabled ? "1" : "0", -1, SQLITE_STATIC);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
bool rr_map_decode_add(rr_map_store_t *store, const char *source, const char *engine, uint64_t frequency_hz, const char *message, int64_t timestamp) {
   return rr_map_decode_add_origin(store,source,engine,frequency_hz,message,timestamp,NULL,NULL);
}
bool rr_map_decode_add_origin(rr_map_store_t *store,const char *source,const char *engine,
   uint64_t frequency_hz,const char *message,int64_t timestamp,const char *origin,const char *receiver_grid) {
   if (!store || !store->spots || !source || !engine || !message || !rr_map_log_all_decodes(store) || strlen(source) > 128 || strlen(engine) > 32 ||
       strlen(message) > 2048) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots,
                          "INSERT INTO raw_decodes(received_at,source,engine,frequency_hz,message,receiver_origin,receiver_grid)"
                          " VALUES(?1,?2,?3,?4,?5,?6,?7)",
                          -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int64(q, 1, timestamp);
   sqlite3_bind_text(q, 2, source, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 3, engine, -1, SQLITE_TRANSIENT);
   sqlite3_bind_int64(q, 4, (sqlite3_int64)frequency_hz);
   sqlite3_bind_text(q, 5, message, -1, SQLITE_TRANSIENT);
   bind_provenance(q,6,origin,receiver_grid);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}

/* Keep only compact observations in the session database. */
bool rr_map_observation_add(rr_map_store_t *store, const char *source, const char *engine, uint64_t frequency_hz, const char *message, int64_t timestamp,
                            bool located, const double *snr) {
   return rr_map_observation_add_origin(store,source,engine,frequency_hz,message,timestamp,located,snr,NULL,NULL);
}
bool rr_map_observation_add_origin(rr_map_store_t *store,const char *source,const char *engine,
   uint64_t frequency_hz,const char *message,int64_t timestamp,bool located,const double *snr,
   const char *origin,const char *receiver_grid) {
   if (!store || !store->spots || !source || !engine || !message || !*message || strlen(source) > 128 || strlen(engine) > 32) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots,
                          "INSERT INTO observations(received_at,source,engine,frequency_hz,"
                          "message,is_cq,located,snr,receiver_origin,receiver_grid) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)",
                          -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_int64(q, 1, timestamp);
   sqlite3_bind_text(q, 2, source, -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 3, engine, -1, SQLITE_TRANSIENT);
   sqlite3_bind_int64(q, 4, (sqlite3_int64)frequency_hz);
   sqlite3_bind_text(q, 5, message, (int)MIN(strlen(message), 256u), SQLITE_TRANSIENT);
   sqlite3_bind_int(q, 6, rr_map_message_is_cq(message));
   sqlite3_bind_int(q, 7, located ? 1 : 0);
   if (snr && isfinite(*snr)) {
      sqlite3_bind_double(q, 8, *snr);
   } else {
      sqlite3_bind_null(q, 8);
   }
   bind_provenance(q,9,origin,receiver_grid);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}

/* Called only immediately after a successful located-spot insertion, on
 * the same GTK-owned connection. NULL means no actual decoder SNR value. */
bool rr_map_spot_set_latest_snr(rr_map_store_t *store, double snr) {
   if (!store || !store->spots || !isfinite(snr)) {
      return false;
   }
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots, "UPDATE spots SET snr=?1 WHERE id=?2", -1, &q, NULL) != SQLITE_OK) {
      return false;
   }
   sqlite3_bind_double(q, 1, snr);
   sqlite3_bind_int64(q, 2, sqlite3_last_insert_rowid(store->spots));
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}


/* Callsign/operator annotations deliberately live outside retention tables.
 * Empty text deletes a note; QSO entries remain until explicitly edited. */
static bool map_callsign_valid(const char *call) {
   if (!call || !*call || strlen(call) > 32) return false;
   for (const unsigned char *p = (const unsigned char *)call; *p; p++)
      if (!g_ascii_isalnum(*p) && *p != '/') return false;
   return true;
}
bool rr_map_callsign_note_set(rr_map_store_t *store, const char *call, const char *note) {
   if (!store || !store->spots || !map_callsign_valid(call) || !note ||
       strlen(note) > 65536) return false;
   const char *sql = *note
      ? "INSERT INTO callsign_notes(callsign,note,modified_at) VALUES(upper(?1),?2,unixepoch()) "
        "ON CONFLICT(callsign) DO UPDATE SET note=excluded.note,modified_at=excluded.modified_at"
      : "DELETE FROM callsign_notes WHERE callsign=?1 COLLATE NOCASE";
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots, sql, -1, &q, NULL) != SQLITE_OK) return false;
   sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
   if (*note) sqlite3_bind_text(q, 2, note, -1, SQLITE_TRANSIENT);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
char *rr_map_callsign_note_get(rr_map_store_t *store, const char *call) {
   if (!store || !store->spots || !map_callsign_valid(call)) return NULL;
   sqlite3_stmt *q = NULL;
   char *note = NULL;
   if (sqlite3_prepare_v2(store->spots,
          "SELECT note FROM callsign_notes WHERE callsign=?1 COLLATE NOCASE",
          -1, &q, NULL) == SQLITE_OK) {
      sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
      if (sqlite3_step(q) == SQLITE_ROW)
         note = g_strdup((const char *)sqlite3_column_text(q, 0));
   }
   sqlite3_finalize(q);
   return note;
}
bool rr_map_qso_add(rr_map_store_t *store, const char *call, int64_t when,
                    const char *band, const char *mode, uint64_t frequency_hz,
                    const char *notes) {
   if (!store || !store->spots || !map_callsign_valid(call) || when <= 0 ||
       frequency_hz > INT64_MAX || (band && strlen(band) > 32) ||
       (mode && strlen(mode) > 32) || (notes && strlen(notes) > 65536)) return false;
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(store->spots,
         "INSERT INTO qso_history(callsign,started_at,band,mode,frequency_hz,notes)"
         " VALUES(upper(?1),?2,?3,?4,?5,?6)", -1, &q, NULL) != SQLITE_OK)
      return false;
   sqlite3_bind_text(q, 1, call, -1, SQLITE_TRANSIENT);
   sqlite3_bind_int64(q, 2, when);
   sqlite3_bind_text(q, 3, band ? band : "", -1, SQLITE_TRANSIENT);
   sqlite3_bind_text(q, 4, mode ? mode : "", -1, SQLITE_TRANSIENT);
   sqlite3_bind_int64(q, 5, (sqlite3_int64)frequency_hz);
   sqlite3_bind_text(q, 6, notes ? notes : "", -1, SQLITE_TRANSIENT);
   bool ok = sqlite3_step(q) == SQLITE_DONE;
   sqlite3_finalize(q);
   return ok;
}
