// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_STORE_H
#define RRCLIENT_MAP_STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>

/* Separate map geography cache and durable per-user spots.sqlite3.
 * Decoder history and operator notes never write to client.db. */
typedef struct {
   sqlite3 *map;
   sqlite3 *spots;
   bool spatialite;
} rr_map_store_t;
bool rr_map_store_open(rr_map_store_t *store, const char *directory);
void rr_map_store_close(rr_map_store_t *store);

/* Maidenhead locator center and enclosing rectangle, geographic degrees.
 * 2/4/6/8-character precision; never an exact station location. */
typedef struct {
   double west, south, east, north, lat, lon;
} rr_map_bounds_t;
bool rr_map_grid_bounds(const char *grid, rr_map_bounds_t *out);
/* Decoder text parsing must reject control words that also resemble grids. */
bool rr_map_decode_grid_token(const char *engine,const char *token,rr_map_bounds_t *out);

/* Optional offline geographical names for an approximate Maidenhead area.
 * Country/region require full-grid polygon containment; locality is the
 * nearest populated place to the grid center, with approximate distance. */
typedef struct {
   char place[128], region[128], country[128];
   double place_distance_km;
} rr_map_grid_place_t;
bool rr_map_grid_place_lookup(const char *grid, rr_map_grid_place_t *out);

/* Dedicated read-only GIS connection: main is the geography cache,
 * history is the attached spots database. Caller closes the connection.
 * No settings/client.db, operator writes or arbitrary script SQL. */
bool rr_map_gis_open_readonly(const rr_map_store_t *store, sqlite3 **out);

/* UTC Unix seconds, decimal degrees, spherical great-circle km.
 * Grid coordinates are cell-center estimates. Most recent matches first.
 * TRUNCATED means more results/candidates may exist. Caller owns rows. */
#define RR_MAP_QUERY_MAX_RESULTS 500
typedef struct {
   double lat, lon, radius_km;
   int64_t since, until;
   const char *callsign_prefix, *mode;
   bool cq_only;
} rr_map_spot_query_t;
typedef struct {
   int64_t id, received_at, frequency_hz;
   double lat, lon, distance_km, snr;
   bool snr_known;
   char callsign[33], grid[9], mode[33];
} rr_map_spot_result_t;
typedef enum {
   RR_MAP_QUERY_ERROR=-1, RR_MAP_QUERY_OK=0, RR_MAP_QUERY_TRUNCATED=1
} rr_map_query_status_t;
rr_map_query_status_t rr_map_query_spots(const rr_map_store_t *store,
   const rr_map_spot_query_t *query, rr_map_spot_result_t *rows,
   size_t capacity, size_t *count);

/* Text query syntax (case-insensitive keywords):
 * SPOTS [AT lat lon] [WITHIN number KM] [LAST number MIN|H|D]
 *       [MODE name|ANY] [PREFIX text] [CQ]
 * Unspecified clauses inherit query's defaults. On success, query may
 * refer to the caller-owned mode/prefix buffers. On error no mutation.
 * Completion accepts complete preceding tokens and a partial token;
 * returned strings are static, never SQL fragments. */
bool rr_map_query_parse(const char *text, rr_map_spot_query_t *query,
   char mode[33], char prefix[33], char *error, size_t error_size);
size_t rr_map_query_complete(const char *before,const char *partial,
   const char **matches,size_t capacity);

/* Only explicitly located decodes become markers. Recent observations persist
 * in spots.sqlite3; optional full raw-decode logging remains opt-in. */
/* Returns true only for a standalone CQ token, not substrings of callsigns. */
bool rr_map_message_is_cq(const char *message);
bool rr_map_spot_add(rr_map_store_t *store, const char *source, const char *mode, const char *callsign, const char *grid, uint64_t frequency_hz,
                     const char *message, int64_t timestamp);
/* A captured receiver identity is separate from the decoder input ID.
 * NULL/empty origin is unknown; never reconstruct it from a later graph. */
bool rr_map_spot_add_origin(rr_map_store_t *store,const char *source,const char *mode,
   const char *callsign,const char *grid,uint64_t frequency_hz,const char *message,
   int64_t timestamp,const char *origin,const char *receiver_grid);
/* Parse an uncompressed APRS AX.25 position report from a Dire Wolf
 * text line (CALL>APRS,...:!DDMM.hhN/DDDMM.hhWsymbol). This is an actual
 * reported coordinate, unlike an approximate Maidenhead cell center.
 * Rejects malformed fields, ambiguous positions and non-position packets. */
typedef struct {
   char callsign[33];
   double lat, lon;
   char symbol_table, symbol;
} rr_map_aprs_position_t;
bool rr_map_aprs_position_parse(const char *line, rr_map_aprs_position_t *out);
/* Location is stored with an empty grid, keeping existing grid-based spots
 * intact and retaining source/frequency/decoded packet provenance. */
bool rr_map_aprs_position_add(rr_map_store_t *store, const char *source, uint64_t frequency_hz, const char *message, int64_t timestamp);
bool rr_map_aprs_position_add_origin(rr_map_store_t *store,const char *source,
   uint64_t frequency_hz,const char *message,int64_t timestamp,const char *origin,const char *receiver_grid);

/* Retention bounds are separate from raw logging opt-in.
 * Protected callsign notes and manually saved QSOs are never pruned. */
typedef struct {
   unsigned spots_days, raw_days, spots_max_rows, raw_max_rows;
   unsigned observations_days, max_db_mib;
} rr_map_retention_t;
bool rr_map_retention_get(rr_map_store_t *store, rr_map_retention_t *out);
bool rr_map_retention_set(rr_map_store_t *store, const rr_map_retention_t *value);
bool rr_map_store_prune(rr_map_store_t *store, int64_t now);
/* Clear stored decode markers, APRS trails, recent feed and optional raw
 * logs. Never delete user notes, QSO history or map markers. */
bool rr_map_store_clear_decodes(rr_map_store_t *store);
bool rr_map_store_maintain_at(const char *directory, int64_t now);
bool rr_map_log_all_decodes(rr_map_store_t *store);
bool rr_map_set_log_all_decodes(rr_map_store_t *store, bool enabled);
bool rr_map_decode_add(rr_map_store_t *store, const char *source, const char *engine, uint64_t frequency_hz, const char *message, int64_t timestamp);
bool rr_map_decode_add_origin(rr_map_store_t *store,const char *source,const char *engine,
   uint64_t frequency_hz,const char *message,int64_t timestamp,const char *origin,const char *receiver_grid);
/* Bounded persistent decode feed, independent of map visibility and
 * raw logging. snr is NULL when not measured by the decoder. */
bool rr_map_spot_set_latest_snr(rr_map_store_t *store, double snr);
bool rr_map_observation_add(rr_map_store_t *store, const char *source, const char *engine, uint64_t frequency_hz, const char *message, int64_t timestamp,
                            bool located, const double *snr);
bool rr_map_observation_add_origin(rr_map_store_t *store,const char *source,const char *engine,
   uint64_t frequency_hz,const char *message,int64_t timestamp,bool located,const double *snr,
   const char *origin,const char *receiver_grid);
/* Durable local operator history; the caller owns returned strings. */
bool rr_map_callsign_note_set(rr_map_store_t *store, const char *callsign, const char *note);
char *rr_map_callsign_note_get(rr_map_store_t *store, const char *callsign);
bool rr_map_qso_add(rr_map_store_t *store, const char *callsign, int64_t started_at,
                    const char *band, const char *mode, uint64_t frequency_hz,
                    const char *notes);
/* Estimated SQLite allocated size, including unused pages (main DB only). */
uint64_t rr_map_spots_db_bytes(rr_map_store_t *store);
/* Explicit maintenance: VACUUM, then checkpoint WAL to reclaim unused disk space. */
bool rr_map_store_compact(rr_map_store_t *store);
#endif
