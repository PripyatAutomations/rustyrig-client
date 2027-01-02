#include <rrclient/gtk.status-log.h>
// SPDX-License-Identifier: GPL-2.0-only
/* Offline plate-carree world map. Geometry comes from optional Natural Earth
 * SpatiaLite packages; the geographic graticule works without map data. */
#include "gtk.map.h"
#include "gtk.receiver-directory.h"
#include <gio/gio.h>
#include <rrclient/map.store.h>
#include "gtk.spots-history.h"
#include <rrclient/map.providers.h>
#include <rrclient/map.alerts.h>
#include <rrclient/map.metar.h>
#include <librustyrig/ionosonde.h>
#include <rrclient/map.iono-model.h>
#include <librustyaxe/http.client.h>
#include <rrclient/satellite.events.h>
#include <rrclient/sgp4.h>
#include <rrclient/map.wms.h>
#include <rrclient/map.quakes.h>
#include <rrclient/map.cache-meta.h>
#include <rrclient/map.pota.h>
#include <rrclient/map.pskreporter.h>
#include <rrclient/api.keys.h>
#include "gtk.file-editor.config.h"
#include <rrclient/space.weather.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/receiver.sources.h>
#include <rrclient/receiver.favorite-groups.h>
#include <rrclient/receiver.connect.h>
#include <rrclient/local.bridge.h>
#include <rrclient/local.modem.h>
#include <rrclient/audio.blocks.h>
#include <rrclient/audio.h>
#include <rrclient/modem.callsign.h>
#include <rrclient/watch.h>
#include <rrclient/database.h>
#include <rrclient/cmd.h>
#include <rrclient/vfo.snapshot.h>
#include "gtk.audio-routing.h"
#include "gtk.graph-toolbar.shared.h"
#include <librustyaxe/core.h>
#include <librustyaxe/json.h>
#include <librrprotocol/rrprotocol.h>
#include <librustyaxe/event-bus.h>
#include <cairo.h>
#include <glib.h>
#include <math.h>
#include <errno.h>
#include <ctype.h>
#include <glib/gstdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MAP_LAND110, MAP_LAND50, MAP_GRID, MAP_AURORA, MAP_APRS_TRAILS,
       MAP_APRS, MAP_DECODES, MAP_SDR, MAP_SAVED, MAP_GRAYLINE,
       MAP_DRAP, MAP_FOF2, MAP_MUF, MAP_KP, MAP_XRAY, MAP_LIGHTNING,
       MAP_WSPR, MAP_PSKREPORTER, MAP_REPEATERS, MAP_SATELLITES,
       MAP_PLACE_LABELS, MAP_LOCAL_PATHS, MAP_DISTANCE_RINGS, MAP_ANTIPODE,
       MAP_NWS_ALERTS, MAP_METAR_OBS, MAP_NEXRAD, MAP_GOES_IR, MAP_SOLAR_SUBPOINT, MAP_ANTISOLAR_POINT,
       MAP_LATITUDE_LINES, MAP_SOLAR_HOUR_LINES, MAP_GLOBAL_IR, MAP_LOCAL_FT_PATHS, MAP_USGS_QUAKES, MAP_SEA_TEMP_GRADIENT, MAP_SEA_TEMP_POINTS, MAP_LAND_TEMP, MAP_WEATHER_ICONS, MAP_METAR_WIND, MAP_METAR_TEMP_LABELS, MAP_POTA, MAP_WUNDERGROUND, MAP_EONET, MAP_EONET_FIRES, MAP_EONET_VOLCANOES,
       MAP_EONET_STORMS, MAP_EONET_FLOODS, MAP_EONET_LANDSLIDES,
       MAP_IONO_MUF_MARKERS, MAP_IONO_FOF2_MARKERS,
       MAP_IONO_MUF_COVERAGE, MAP_IONO_FOF2_COVERAGE,
       MAP_IONO_MUF_MODEL, MAP_IONO_FOF2_MODEL,
       MAP_TIMEZONES, MAP_LAYER_COUNT };
#define MAP_SAT_GROUP_COUNT 4
static const char *const map_layer_names[MAP_LAYER_COUNT] = {
   "110m basemap", "50m detail", "Maidenhead grid", "Aurora (NOAA)",
   "APRS trails", "APRS positions", "Modem decodes", "SDR receivers", "Saved markers",
   "Grayline / twilight", "HF absorption (D-RAP)", "Ionosphere foF2",
   "MUF estimate", "Geomagnetic Kp", "Solar X-ray", "Lightning",
   "Locally heard WSPR paths", "PSKReporter paths", "Repeaters", "Amateur satellites (SGP4)",
   "City & country labels", "Locally heard paths",
   "Great-circle distance rings", "Station antipode", "NOAA weather alerts", "METAR observations", "NEXRAD radar (NOAA)", "GOES infrared (NOAA)",
   "Solar subpoint", "Anti-solar point", "Equator / tropics / polar circles", "Local solar-hour meridians", "Global infrared mosaic", "Locally heard FT8/FT4 paths", "USGS earthquakes M2.5+",
   "Sea surface temperature (NOAA CoastWatch)", "Sea temperature stations (NOAA NDBC)",
   "Land air temperature (GFS field + METAR stations)", "Weather condition icons (METAR)",
   "METAR wind directions", "METAR station temperatures",
   "POTA activators (Parks on the Air)", "Weather Underground PWS",
   "NASA events — Other", "NASA wildfires", "NASA volcanoes",
   "NASA severe storms", "NASA floods", "NASA landslides",
   "Ionosonde MUF3000 observations", "Ionosonde foF2 observations",
   "Ionosonde MUF3000 interpolated coverage", "Ionosonde foF2 interpolated coverage",
   "KC2G MUF3000 model contours", "KC2G foF2 model contours",
   "Time zones (standard UTC offsets)"
};
/* All EONET categories use one feed and cache, with separate visibility. */
static gboolean map_eonet_layer(guint id) {
   return id>=MAP_EONET && id<=MAP_EONET_LANDSLIDES;
}
static guint map_eonet_category_layer(const char *category) {
   if(!g_strcmp0(category,"wildfires"))return MAP_EONET_FIRES;
   if(!g_strcmp0(category,"volcanoes"))return MAP_EONET_VOLCANOES;
   if(!g_strcmp0(category,"severeStorms"))return MAP_EONET_STORMS;
   if(!g_strcmp0(category,"floods"))return MAP_EONET_FLOODS;
   if(!g_strcmp0(category,"landslides"))return MAP_EONET_LANDSLIDES;
   return MAP_EONET;
}
static gboolean map_eonet_any_visible(const gboolean *visible) {
   for(guint id=MAP_EONET;id<=MAP_EONET_LANDSLIDES;id++)
      if(visible[id])return TRUE;
   return FALSE;
}
/* Missing data-source integrations are never presented as working overlays. */

/* Provider API tokens live exclusively in rrclient/api.keys's private
 * credential file. Never persist them with map settings or snapshots. */
static const char *map_layer_api_credential(guint id) {
   switch(id) {
   case MAP_WUNDERGROUND: return "weatherunderground";
   case MAP_REPEATERS: return "openrepeater";
   case MAP_LIGHTNING: return "lightning.provider";
   default: return NULL;
   }
}
static gboolean map_layer_has_key(guint id) {
   const char *name=map_layer_api_credential(id);
   if(!name)return TRUE;
   gchar *key=rrclient_api_key_get(name);
   gboolean present=key && *key;
   if(key){memset(key,0,strlen(key));g_free(key);}
   return present;
}
static gboolean map_wu_has_station(void) {
   gchar *station=rrclient_database_setting_get("map.wunderground.station");
   gboolean ok=station && *station;
   g_free(station);
   return ok;
}

static gboolean map_layer_ready(guint id) {
   return id<=MAP_SAVED || id==MAP_GRAYLINE || id==MAP_DRAP || id==MAP_PLACE_LABELS || id==MAP_LOCAL_PATHS ||
          id==MAP_DISTANCE_RINGS || id==MAP_ANTIPODE || id==MAP_WSPR || id==MAP_NWS_ALERTS || id==MAP_METAR_OBS || id==MAP_NEXRAD || id==MAP_GOES_IR || id==MAP_SOLAR_SUBPOINT ||
          id==MAP_ANTISOLAR_POINT || id==MAP_LATITUDE_LINES ||
          id==MAP_SOLAR_HOUR_LINES || id==MAP_TIMEZONES || id==MAP_GLOBAL_IR || id==MAP_LOCAL_FT_PATHS ||
          id==MAP_USGS_QUAKES || id==MAP_SEA_TEMP_GRADIENT || id==MAP_SEA_TEMP_POINTS || id==MAP_LAND_TEMP || id==MAP_WEATHER_ICONS ||
          id==MAP_METAR_WIND || id==MAP_METAR_TEMP_LABELS ||
          id==MAP_SATELLITES || id==MAP_POTA || id==MAP_PSKREPORTER ||
          id==MAP_IONO_MUF_MARKERS || id==MAP_IONO_FOF2_MARKERS ||
          id==MAP_IONO_MUF_COVERAGE || id==MAP_IONO_FOF2_COVERAGE ||
          id==MAP_IONO_MUF_MODEL || id==MAP_IONO_FOF2_MODEL ||
          map_eonet_layer(id); /* WU awaits validated fetch adapter */
}
static guint map_layer_refresh_default(guint id) {
   switch(id) {
   case MAP_NWS_ALERTS: return 2;
   case MAP_METAR_OBS: case MAP_WEATHER_ICONS:
   case MAP_METAR_WIND: case MAP_METAR_TEMP_LABELS: return 30;
   case MAP_NEXRAD: return 5;
   case MAP_GOES_IR: return 10;
   case MAP_GLOBAL_IR: return 60;
   case MAP_USGS_QUAKES: return 15;
   case MAP_SEA_TEMP_GRADIENT: return 1440;
   case MAP_SEA_TEMP_POINTS: return 60;
   case MAP_LAND_TEMP: return 180;
   case MAP_AURORA: case MAP_FOF2: case MAP_KP: return 15;
   case MAP_DRAP: case MAP_XRAY: case MAP_LIGHTNING:
   case MAP_PSKREPORTER: return 5;
   case MAP_IONO_MUF_MARKERS: case MAP_IONO_FOF2_MARKERS:
   case MAP_IONO_MUF_COVERAGE: case MAP_IONO_FOF2_COVERAGE:
   case MAP_IONO_MUF_MODEL: case MAP_IONO_FOF2_MODEL: return 15;
   case MAP_MUF: return 30;
   case MAP_REPEATERS: return 1440;
   case MAP_POTA: return 5;
   case MAP_WUNDERGROUND: return 10;
   case MAP_EONET: case MAP_EONET_FIRES: case MAP_EONET_VOLCANOES:
   case MAP_EONET_STORMS: case MAP_EONET_FLOODS:
   case MAP_EONET_LANDSLIDES: return 60;
   case MAP_SATELLITES: return 1; /* live ISS position; not TLE polling */
   default: return 0; /* computed locally or event-driven */
   }
}
static guint map_layer_refresh_floor(guint id) {
   switch(id) {
   case MAP_NWS_ALERTS: return 2;
   case MAP_METAR_OBS: case MAP_WEATHER_ICONS:
   case MAP_METAR_WIND: case MAP_METAR_TEMP_LABELS: return 5;
   case MAP_NEXRAD: return 5;
   case MAP_GOES_IR: return 5;
   case MAP_GLOBAL_IR: return 30;
   case MAP_USGS_QUAKES: return 5;
   case MAP_SEA_TEMP_GRADIENT: return 360;
   case MAP_SEA_TEMP_POINTS: return 30;
   case MAP_LAND_TEMP: return 60;
   case MAP_REPEATERS: return 60;
   case MAP_POTA: return 5;
   case MAP_WUNDERGROUND: return 10;
   case MAP_EONET: case MAP_EONET_FIRES: case MAP_EONET_VOLCANOES:
   case MAP_EONET_STORMS: case MAP_EONET_FLOODS:
   case MAP_EONET_LANDSLIDES: return 60;
   case MAP_SATELLITES: return 1; /* live ISS position API */
   case MAP_DRAP: case MAP_XRAY: case MAP_LIGHTNING:
   case MAP_PSKREPORTER: return 5;
   case MAP_IONO_MUF_MARKERS: case MAP_IONO_FOF2_MARKERS:
   case MAP_IONO_MUF_COVERAGE: case MAP_IONO_FOF2_COVERAGE:
   case MAP_IONO_MUF_MODEL: case MAP_IONO_FOF2_MODEL: return 5;
   case MAP_AURORA: case MAP_FOF2: case MAP_KP: case MAP_MUF: return 15;
   default: return 0;
   }
}
typedef struct {
   char id[64], title[160], category[40], url[256];
   char report_url[256], report_source[80];
   double lat,lon;
   gint64 observed_at; /* EONET geometry observation, not cache fetch. */
} MapEonetPoint;
typedef struct {
   char uuid[40], grid[9], name[128], callsign[32], note[1024], mode[32], source[128];
   guint64 frequency_hz;
   double lat, lon;
   gint64 created_at, last_decoded_at;
   guint symbol; /* 0 pin, 1 circle, 2 star, 3 diamond, 4 flag, 5 cross */
   GdkRGBA color;
} MapUserMarker;
typedef struct {
   char id[20];
   double lat,lon,celsius;
   gint64 observed_at;
} MapSeaPoint;
typedef struct {
   GtkWidget *page, *canvas, *decodes_view;
   GtkWidget *decodes_paned, *decodes_panel, *decodes_toggle;
   gboolean decodes_visible, decodes_positioned;
   gint decodes_width;
   gboolean initialized;
   rr_map_store_t store;
   char dataset_issue[2][256];
   GtkWidget *dataset_notice, *dataset_label;
   gboolean dataset_installing;
   char dataset_progress[256];
   sqlite3 *data[2];
   guint basemap_spatial_indexes[2];
   GArray *country_labels[2]; /* per-dataset, projected only at draw time */
   gboolean timezone_data[2], timezone_cached;
   GSubprocess *timezone_job;
   gint64 timezone_updated, timezone_attempt;
   char timezone_error[192];
   gboolean enabled[2], grid, cq_only, hide_unlocated, aprs_positions, aprs_trails;
   gboolean layer_visible[MAP_LAYER_COUNT];
   gboolean layer_hidden[MAP_LAYER_COUNT];
   gboolean hidden_layers_expanded;
   GtkWidget *layer_find;
   guint layer_opacity[MAP_LAYER_COUNT], layer_order[MAP_LAYER_COUNT], active_layer;
   guint layer_refresh_min[MAP_LAYER_COUNT]; /* 0: locally computed / event driven */
   rr_map_cache_meta_t cache_meta[MAP_LAYER_COUNT];
   GtkWidget *cache_status[MAP_LAYER_COUNT];
   guint cache_status_tick;
   gint64 aurora_last_attempt;
   gboolean aurora_fetching;
   GtkWidget *layer_list, *layers_window, *layers_scroll;
   GtkWidget *layers_paned, *layers_toggle;
   gboolean layers_visible, layers_positioned;
   gint layers_width;
   GtkWidget *aurora_status, *alerts_status;
   cairo_surface_t *aurora_surface;
   cairo_surface_t *drap_surface;
   cairo_surface_t *grayline_surface;
   gint64 grayline_minute;
   GtkWidget *drap_status;
   guint aurora_refresh, drap_refresh, alerts_refresh;
   rr_map_alerts_t *alerts_snapshot;
   rr_map_metar_snapshot_t *metar_snapshot;
   rr_iono_snapshot *iono_snapshot;
   GArray *iono_tiles[2]; /* MapIonoTile, generated off GUI thread */
   rr_map_iono_model *iono_model[2];
   gint64 iono_model_retrieved[2],iono_model_attempt[2];
   gboolean iono_model_fetching[2],iono_model_stopping;
   guint iono_model_timer;
   guint iono_timer;
   gint64 iono_attempt, iono_retrieved;
   gboolean iono_fetching, iono_stopping;
   guint metar_refresh;
   gint64 metar_last_attempt,metar_updated;
   guint iss_refresh_tick;
   gint64 iss_updated,iss_attempt;
   gboolean iss_fetching,iss_stopping;
   double iss_lat,iss_lon,iss_alt_km;
   guint tle_timer, tle_count[MAP_SAT_GROUP_COUNT];
   GArray *omm_elements[MAP_SAT_GROUP_COUNT];
   guint omm_count[MAP_SAT_GROUP_COUNT];
   gint64 omm_updated[MAP_SAT_GROUP_COUNT];
   gint64 tle_updated[MAP_SAT_GROUP_COUNT],tle_attempt[MAP_SAT_GROUP_COUNT];
   gboolean tle_fetching[MAP_SAT_GROUP_COUNT],tle_stopping;
   GtkWidget *tle_status, *satellite_search, *satellite_pass_status;
   GtkWidget *satnogs_status;
   guint64 satnogs_norad;
   GArray *satnogs_transmitters;
   gint64 satnogs_updated,satnogs_attempt,satnogs_expires;
   guint satnogs_timer;
   gboolean satnogs_fetching,satnogs_stopping;
   GHashTable *amsat_reports; /* NORAD guint64 -> latest observation unix time */
   gint64 amsat_updated,amsat_attempt;
   guint amsat_timer;
   gboolean amsat_fetching,amsat_stopping;
   guint satellite_pass_tick, satellite_alert_tick;
   guint64 satellite_selected;
   GHashTable *satellite_visible_ids; /* guint64 NORAD identifiers */
   gboolean satellite_above_horizon;
   guint satellite_min_elevation;
   GArray *satellite_alerts; /* MapSatelliteAlert; persisted per client. */
   GtkWidget *satellite_alert_rows, *satellite_lead, *satellite_elevation;
   gboolean metar_fetching,metar_stopping;
   GtkWidget *metar_status;
   GtkWidget *iss_status;
   rr_map_psk_t *psk_snapshot;
   gint64 psk_updated,psk_attempt;
   gboolean psk_fetching,psk_stopping;
   guint psk_timer;
   char psk_call[40];
   rr_map_pota_t *pota_snapshot;
   gint64 pota_updated,pota_attempt;
   gboolean pota_fetching,pota_stopping;
   guint pota_timer;
   rr_map_quakes_t *quakes_snapshot;
   gint64 quakes_updated,quakes_attempt;
   guint quakes_timer;
   gboolean quakes_fetching,quakes_stopping;
   GtkWidget *quakes_status,*pota_status;
   GArray *eonet_points;
   gint64 eonet_updated,eonet_attempt,eonet_valid_until;
   guint eonet_timer;
   gboolean eonet_fetching,eonet_stopping;
   GArray *sea_points;
   gint64 sea_points_updated,sea_points_attempt;
   guint sea_points_tick;
   gboolean sea_points_fetching,sea_points_stopping;
   GtkWidget *sea_points_status;
   cairo_surface_t *wms_surface[5];
   gint64 wms_updated[5],wms_attempt[5];
   gboolean wms_fetching[5],wms_stopping;
   char wms_error[5][160];
   guint wms_timer;
   GtkWidget *wms_status[5];
   gint64 alerts_last_attempt, alerts_updated;
   gboolean alerts_fetching, alerts_stopping;
   char alerts_error[96];
   gint64 drap_updated, drap_last_attempt;
   gboolean drap_fetching;
   gint64 aurora_updated;
   gboolean sdr_receivers, modem_decodes, saved_markers;
   gboolean legend_visible;
   gboolean spots_use_utc; /* Display preference only; SQLite timestamps stay UTC. */
   GtkWidget *legend_quick_toggle, *legend_settings_toggle;
   GtkWidget *measure_toggle, *measure_panel, *measure_status, *measure_list;
   GtkListStore *measure_store;
   gboolean measure_list_updating;
   double measure_context_lat, measure_context_lon;
   gint measure_context_segment, measure_context_point;
   gint measure_last_added; /* undo the second single-click preceding a double-click */
   double measure_last_x, measure_last_y;
   guint measure_mode; /* 0: rhumb/straight, 1: short great-circle, 2: long */
   gboolean measure_metric; /* Global distance preference: miles by default. */
   guint measure_points;
#define MAP_MEASURE_MAX_POINTS 64
   double measure_lat[MAP_MEASURE_MAX_POINTS], measure_lon[MAP_MEASURE_MAX_POINTS];
   gint measure_drag_point; /* 1-based point index, zero when not dragging */
   gboolean measure_hover;
   double measure_hover_lat, measure_hover_lon;
   gboolean measure_active;
   gint64 hf_checked_at;
   gboolean hf_cached;
   double hf_sfi,hf_k,hf_a;
   double legend_x, legend_y; /* Normalized [0,1] position within movable map area. */
   gboolean legend_dragging;
   double legend_drag_offset_x, legend_drag_offset_y;
   GPtrArray *user_markers; /* Persisted in client.db, never session spot DB. */
   rr_receiver_directory_snapshot_row_t *receivers;
   size_t receiver_count;
   rr_event_token_t receiver_token, receiver_sources_token;
   guint receiver_refresh, receiver_status_tick, receiver_sources_mask;
   gint64 graph_last_requested_us;
   rr_event_token_t receiver_catalog_token;
   guint aging_tick, locator_tick, retention_tick;
   guint decode_refresh_source;
   gboolean decode_dirty;
   rr_event_token_t locator_token;
   /* Locator events may describe several remote rig rooms, not just the
    * currently followed station. Never substitute our own grid for one. */
   rrclient_locator_snapshot_t rig_locators[32];
   guint rig_locator_count;
   gboolean center_pending, manual_pan, follow_rig;
   GtkWidget *follow_combo, *follow_button;
   gulong follow_combo_handler;
   guint follow_tick;
   char follow_target[512];
   char *follow_choices;
   gboolean station_valid;
   double station_lat,station_lon;
   double center_lat, center_lon;
   gdouble zoom, pan_x, pan_y, render_offset_x;
   double label_scale; /* User preference, independent of geographic zoom. */
   double spot_line_width; /* Cairo logical units for paths and trails. */
   double marker_scale; /* Relative size of actual map symbols. */
   double font_boost; /* GTK logical HiDPI font scaling; 1 on standard DPI. */
   GtkCssProvider *decode_css;
   guint label_size_save_source;
   gboolean dragging;
   gdouble drag_x, drag_y;
   rr_event_token_t token, watch_token;
   GHashTable *watch_spots; /* callsign -> last watch/own match; UI only */
   GPtrArray *watch_rules;  /* cached copies, never borrowed SQLite strings */
   gint64 watch_rules_checked_us;
   char own_call[32];
   struct {
      GdkRGBA water, land, border, text, grid, grid_text, trail, aprs, spot, aprs_text, spot_text;
   } palette;
} MapView;
static MapView map_view;
typedef struct {
   gboolean own;
   gint64 seen_us;
} MapWatchMark;
static gboolean map_watch_is_own(const MapView *v,const char *call) {
   return call && *call && v->own_call[0] &&
      !g_ascii_strcasecmp(v->own_call,call);
}
typedef struct {
   char *callsign,*mode,*band,*match_type;
   gboolean cq_only;
} MapWatchRule;
static void map_watch_rule_free(gpointer data) {
   MapWatchRule *r=data;
   if(!r) return;
   g_free(r->callsign);g_free(r->mode);g_free(r->band);
   g_free(r->match_type);g_free(r);
}
static void map_watch_rule_copy(const rrclient_watched_call_t *item,void *data) {
   GPtrArray *rules=data;
   if(!item || !item->callsign || !*item->callsign || rules->len>=256)
      return;
   MapWatchRule *rule=g_new0(MapWatchRule,1);
   rule->callsign=g_strdup(item->callsign);
   rule->mode=g_strdup(item->mode?item->mode:"Any");
   rule->band=g_strdup(item->band?item->band:"Any");
   rule->match_type=g_strdup(item->match_type?item->match_type:"Exact");
   rule->cq_only=item->cq_only;
   g_ptr_array_add(rules,rule);
}
/* Map draws must never enumerate SQLite rules for every marker. Refresh
 * a bounded, self-owned snapshot at most once per 15 seconds. This also
 * highlights previously logged spots after opening the map or reloading
 * the watchlist, even when their watch event occurred before map startup. */
static void map_watch_rules_refresh(MapView *v) {
   const gint64 now=g_get_monotonic_time();
   if(v->watch_rules && now-v->watch_rules_checked_us<15*G_TIME_SPAN_SECOND)
      return;
   GPtrArray *next=g_ptr_array_new_with_free_func(map_watch_rule_free);
   rrclient_database_watched_calls_foreach(map_watch_rule_copy,next);
   if(v->watch_rules) g_ptr_array_unref(v->watch_rules);
   v->watch_rules=next;
   v->watch_rules_checked_us=now;
}
static guint map_watch_rank(const MapView *v,const char *call,
                            const char *mode,guint64 hz,const char *message) {
   if(map_watch_is_own(v,call) ||
      (message && v->own_call[0] &&
       rr_modem_callsign_in_text(message,v->own_call))) return 2;
   gchar *key=call?g_ascii_strup(call,-1):NULL;
   const MapWatchMark *mark=v->watch_spots && key?
      g_hash_table_lookup(v->watch_spots,key):NULL;
   g_free(key);
   if(mark && g_get_monotonic_time()-mark->seen_us<12*G_TIME_SPAN_HOUR)
      return mark->own?2:1;
   const char *band=rr_modem_callsign_band(hz);
   if(!v->watch_rules) return 0;
   for(guint i=0;i<v->watch_rules->len;i++) {
      const MapWatchRule *rule=g_ptr_array_index(v->watch_rules,i);
      const gboolean mode_ok=!g_ascii_strcasecmp(rule->mode,"Any") ||
         (mode && (!g_ascii_strcasecmp(rule->mode,mode) ||
           (!g_ascii_strcasecmp(rule->mode,"PSK31") &&
            (!g_ascii_strcasecmp(mode,"BPSK31") ||
             !g_ascii_strcasecmp(mode,"QPSK31")))));
      const gboolean band_ok=!g_ascii_strcasecmp(rule->band,"Any") ||
         (band && !g_ascii_strcasecmp(rule->band,band));
      if(!mode_ok || !band_ok) continue;
      char *match=rr_watch_match(message && *message?message:call,
                                 rule->callsign,rule->match_type,
                                 rule->cq_only || v->cq_only);
      if(match) {
         g_free(match);
         return 1;
      }
   }
   return 0;
}
static void map_watch_event(const char *event,const char *data,
                            rrconn_t *client,void *unused) {
   (void)event;(void)client;(void)unused;
   if(!data || !*data) return;
   dict *d=json2dict(data);
   if(!d) return;
   const char *call=dict_get(d,"callsign","");
   const char *kind=dict_get(d,"kind","");
   if(*call && (!strcmp(kind,"own") || !strcmp(kind,"watchlist"))) {
      MapView *v=&map_view;
      if(!v->watch_spots)
         v->watch_spots=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
      MapWatchMark *mark=g_new0(MapWatchMark,1);
      mark->own=!strcmp(kind,"own") || map_watch_is_own(v,call);
      mark->seen_us=g_get_monotonic_time();
      gchar *key=g_ascii_strup(call,-1);
      g_hash_table_replace(v->watch_spots,key,mark);
      v->decode_dirty=TRUE;
      if(v->decodes_view && v->page && gtk_widget_get_mapped(v->page)) {
         /* The existing 8-Hz redraw scheduler handles sidebar and map. */
         extern void rr_gtk_map_watch_refresh_request(void);
         rr_gtk_map_watch_refresh_request();
      }
   }
   dict_free(d);
}

#define MAP_LAYERS_KEY "map.layers.v1"
#define MAP_LAYERS_REFRESH_KEY "map.layers.refresh.v2"
#define MAP_LAYERS_REFRESH_LEGACY_KEY "map.layers.refresh.v1"
#define MAP_AURORA_MIN_REFRESH 15u
#define MAP_AURORA_MAX_REFRESH (24u * 60u)
#define MAP_USER_MARKERS_KEY "map.user-markers.v1"
#define MAP_SAVED_MARKERS_LAYER_KEY "map.saved-markers.visible"
#define MAP_LEGEND_SETTINGS_KEY "map.legend.v1"
#define MAP_LABEL_SIZE_KEY "map.labels.size-percent"
#define MAP_SPOT_LINE_WIDTH_KEY "map.spots.line-width"
#define MAP_SPOT_USE_UTC_KEY "map.spots.use-utc-time"
#define MAP_MARKER_SCALE_KEY "map.spots.marker-scale-percent"
#define MAP_LABEL_MIN 75
#define MAP_LABEL_MAX 250
static double map_label_font(const MapView *v, double points) {
   return points * CLAMP(v->label_scale, .75, 2.50) * MAX(1.,v->font_boost);
}
/* Cairo uses logical coordinates; do not multiply blindly by the device
 * scale (GTK already scales the draw surface). Honor fractional text DPI,
 * and add a modest boost if the backend reports integer HiDPI only. */
static double map_font_dpi_boost(GtkWidget *widget) {
   if(!widget)return 1.;
   gint dpi=-1;
   GtkSettings *settings=gtk_widget_get_settings(widget);
   if(settings)g_object_get(settings,"gtk-xft-dpi",&dpi,NULL);
   const double ratio=dpi>0?(double)dpi/(1024.*96.):1.;
   return CLAMP(MAX(ratio,gtk_widget_get_scale_factor(widget)>1?1.2:1.),1.,1.8);
}
/* The recent-decodes feed is a compact text pane, not a geographic
 * label. Its font must not inherit the map label slider or the extra Cairo
 * HiDPI boost: GTK/Pango already convert point sizes to scaled text. */
static void map_decode_font_apply(MapView *v,gboolean attach) {
   if(!v->decodes_view)return;
   if(!v->decode_css)v->decode_css=gtk_css_provider_new();
   gtk_css_provider_load_from_data(v->decode_css,
      "textview { font-size: 9pt; }",-1,NULL);
   if(attach)gtk_style_context_add_provider(gtk_widget_get_style_context(v->decodes_view),
      GTK_STYLE_PROVIDER(v->decode_css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}
static gboolean map_label_size_save(gpointer data) {
   MapView *v = data;
   v->label_size_save_source = 0;
   unsigned percent = (unsigned)CLAMP(lround(v->label_scale * 100.), MAP_LABEL_MIN, MAP_LABEL_MAX);
   char text[12];
   g_snprintf(text, sizeof(text), "%u", percent);
   (void)rrclient_database_setting_set(MAP_LABEL_SIZE_KEY, text);
   return G_SOURCE_REMOVE;
}
/* Separate visual settings from the map-label font multiplier and DPI. */
static void map_spot_line_width_changed(GtkRange *range,gpointer user) {
   MapView *v=user;
   const double value=CLAMP(gtk_range_get_value(range),.25,16.);
   if(fabs(v->spot_line_width-value)<.001)return;
   v->spot_line_width=value;
   char text[24];
   g_snprintf(text,sizeof(text),"%.2f",value);
   (void)rrclient_database_setting_set(MAP_SPOT_LINE_WIDTH_KEY,text);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_marker_scale_changed(GtkRange *range,gpointer user) {
   MapView *v=user;
   const unsigned percent=(unsigned)CLAMP(lround(gtk_range_get_value(range)),15,200);
   if(fabs(v->marker_scale-percent/100.)<.001)return;
   v->marker_scale=percent/100.;
   char text[16];
   g_snprintf(text,sizeof(text),"%u",percent);
   (void)rrclient_database_setting_set(MAP_MARKER_SCALE_KEY,text);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
/* At world-wide zoom, honor small-display readability without making the
 * user's chosen percentage scale with device pixels. All values are GTK
 * logical/Cairo units, so fractional HiDPI scaling stays automatic. */
static double map_marker_draw_scale(const MapView *v) {
   const double zoom_factor=CLAMP(.7+(v->zoom-1.)*.2,.7,1.);
   return v->marker_scale*zoom_factor;
}
static void map_label_size_changed(GtkRange *range, gpointer data) {
   MapView *v = data;
   unsigned percent = (unsigned)CLAMP(lround(gtk_range_get_value(range)), MAP_LABEL_MIN, MAP_LABEL_MAX);
   if (fabs(v->label_scale - percent / 100.) < .001) return;
   v->label_scale = percent / 100.;
   if (v->label_size_save_source) g_source_remove(v->label_size_save_source);
   v->label_size_save_source = g_timeout_add(250, map_label_size_save, v);
   if (v->canvas) gtk_widget_queue_draw(v->canvas);
   map_decode_font_apply(v,FALSE);
}
#define MAP_USER_MARKER_LIMIT 512
static void map_user_markers_save(void) {
   MapView *v = &map_view;
   if (!v->user_markers) {
      return;
   }
   GKeyFile *key = g_key_file_new();
   for (guint i = 0; i < v->user_markers->len; i++) {
      const MapUserMarker *m = g_ptr_array_index(v->user_markers, i);
      g_key_file_set_string(key, m->uuid, "grid", m->grid);
      g_key_file_set_string(key, m->uuid, "name", m->name);
       g_key_file_set_string(key, m->uuid, "callsign", m->callsign);
       g_key_file_set_string(key, m->uuid, "note", m->note);
      g_key_file_set_string(key,m->uuid,"mode",m->mode);
      g_key_file_set_integer(key,m->uuid,"symbol",(gint)MIN(m->symbol,5u));
      g_key_file_set_string(key,m->uuid,"source",m->source);
      g_key_file_set_uint64(key,m->uuid,"frequency_hz",m->frequency_hz);
      g_key_file_set_int64(key,m->uuid,"created_at",m->created_at);
      g_key_file_set_int64(key,m->uuid,"last_decoded_at",m->last_decoded_at);
      g_key_file_set_double(key, m->uuid, "lat", m->lat);
      g_key_file_set_double(key, m->uuid, "lon", m->lon);
      char *color = gdk_rgba_to_string(&m->color);
      g_key_file_set_string(key, m->uuid, "color", color);
      g_free(color);
   }
   char *data = g_key_file_to_data(key, NULL, NULL);
   if (data) {
      rrclient_database_setting_set(MAP_USER_MARKERS_KEY, data);
   }
   g_free(data);
   g_key_file_unref(key);
}
static void map_saved_marker_heard(const char *call,const char *grid,gint64 when) {
   if(!map_view.user_markers || !call || !*call || when<=0) return;
   gboolean changed=FALSE;
   for(guint i=0;i<map_view.user_markers->len;i++) {
      MapUserMarker *m=g_ptr_array_index(map_view.user_markers,i);
      if((m->callsign[0] && !g_ascii_strcasecmp(m->callsign,call)) ||
         (!m->callsign[0] && grid && *grid && m->grid[0] &&
          !g_ascii_strcasecmp(m->grid,grid))) {
         if(when>m->last_decoded_at) {
            m->last_decoded_at=when;
            changed=TRUE;
         }
      }
   }
   if(changed) map_user_markers_save();
}
static void map_saved_markers_heard_in_text(const char *message,gint64 when,guint64 hz) {
   if(!message || !*message || when<=0 || !map_view.user_markers)return;
   gboolean changed=FALSE;
   for(guint i=0;i<map_view.user_markers->len;i++) {
      MapUserMarker *m=g_ptr_array_index(map_view.user_markers,i);
      if(!m->callsign[0] || when<m->last_decoded_at ||
         !rr_modem_callsign_in_text(message,m->callsign))continue;
      if(when>m->last_decoded_at){m->last_decoded_at=when;changed=TRUE;}
      /* An unknown RF dial never erases a previously valid frequency.
       * Where one is known, preserve the last-heard dial with the time. */
      if(hz && hz!=m->frequency_hz){m->frequency_hz=hz;changed=TRUE;}
   }
   if(changed)map_user_markers_save();
}
/* Shared modem band ranges already handle HF/VHF allocations. Unknown RF
 * tuning is never rendered as the misleading 0.000000 MHz. */
static void map_rf_frequency_label(guint64 hz,char *out,size_t capacity) {
   if(!out || !capacity)return;
   if(!hz) {
      g_strlcpy(out,"----",capacity);
      return;
   }
   const char *band=rr_modem_callsign_band(hz);
   if(band && *band && strcmp(band,"unknown") && strcmp(band,"—"))
      g_snprintf(out,capacity,"%.3f MHz (%s)",(double)hz/1000000.,band);
   else
      g_snprintf(out,capacity,"%.3f MHz",(double)hz/1000000.);
}
static char *map_marker_time(gint64 when) {
   if(when<=0) return g_strdup("Never / unknown");
   GDateTime *dt=g_date_time_new_from_unix_utc(when);
   char *text=dt?g_date_time_format(dt,"%Y-%m-%d %H:%M UTC"):g_strdup("Unknown");
   if(dt)g_date_time_unref(dt);
   return text;
}
static void map_user_markers_load(void) {
   MapView *v = &map_view;
   if (v->user_markers) {
      return;
   }
   v->user_markers = g_ptr_array_new_with_free_func(g_free);
   char *data = rrclient_database_setting_get(MAP_USER_MARKERS_KEY);
   GKeyFile *key = g_key_file_new();
   if (data && g_key_file_load_from_data(key, data, -1, G_KEY_FILE_NONE, NULL)) {
      gsize count = 0;
      gchar **groups = g_key_file_get_groups(key, &count);
      for (gsize i = 0; i < count && v->user_markers->len < MAP_USER_MARKER_LIMIT; i++) {
         MapUserMarker *m = g_new0(MapUserMarker, 1);
         char *grid = g_key_file_get_string(key, groups[i], "grid", NULL);
         char *name = g_key_file_get_string(key, groups[i], "name", NULL);
         char *color = g_key_file_get_string(key, groups[i], "color", NULL);
         char *call = g_key_file_get_string(key, groups[i], "callsign", NULL);
         char *note = g_key_file_get_string(key, groups[i], "note", NULL);
         char *mode=g_key_file_get_string(key,groups[i],"mode",NULL);
         char *source=g_key_file_get_string(key,groups[i],"source",NULL);
         rr_map_bounds_t bounds;
         const gboolean has_grid=grid && strlen(grid)<sizeof(m->grid) && rr_map_grid_bounds(grid,&bounds);
         const double lat=g_key_file_get_double(key,groups[i],"lat",NULL);
         const double lon=g_key_file_get_double(key,groups[i],"lon",NULL);
         const gboolean valid_coords=g_key_file_has_key(key,groups[i],"lat",NULL) &&
                    g_key_file_has_key(key,groups[i],"lon",NULL) &&
                    isfinite(lat) && isfinite(lon) && lat>=-90. && lat<=90. && lon>=-180. && lon<=180.;
         if ((has_grid || valid_coords) && g_uuid_string_is_valid(groups[i])) {
            g_strlcpy(m->uuid, groups[i], sizeof(m->uuid));
            g_strlcpy(m->grid,has_grid?grid:"",sizeof(m->grid));
            g_strlcpy(m->callsign,call?call:"",sizeof(m->callsign));
            g_strlcpy(m->note,note?note:"",sizeof(m->note));
            g_strlcpy(m->mode,mode?mode:"",sizeof(m->mode));
            gint symbol=g_key_file_get_integer(key,groups[i],"symbol",NULL);
            m->symbol=(guint)CLAMP(symbol,0,5);
            g_strlcpy(m->source,source?source:"",sizeof(m->source));
            m->frequency_hz=g_key_file_get_uint64(key,groups[i],"frequency_hz",NULL);
            m->created_at=g_key_file_get_int64(key,groups[i],"created_at",NULL);
            m->last_decoded_at=g_key_file_get_int64(key,groups[i],"last_decoded_at",NULL);
            g_strlcpy(m->name,name && *name ? name : has_grid ? grid : "Saved marker",sizeof(m->name));
            m->lat = has_grid?bounds.lat:lat;
            m->lon = has_grid?bounds.lon:lon;
            if (!color || !gdk_rgba_parse(&m->color, color)) {
               gdk_rgba_parse(&m->color, "#ffcc44");
            }
            g_ptr_array_add(v->user_markers, m);
         } else {
            g_free(m);
         }
         g_free(grid);
         g_free(name);
         g_free(color);
         g_free(call);
         g_free(note);
         g_free(mode);
         g_free(source);
      }
      g_strfreev(groups);
   }
   g_key_file_unref(key);
   g_free(data);
}
static MapUserMarker *map_user_marker_find(const char *uuid) {
   if (!uuid || !map_view.user_markers) {
      return NULL;
   }
   for (guint i = 0; i < map_view.user_markers->len; i++) {
      MapUserMarker *m = g_ptr_array_index(map_view.user_markers, i);
      if (!strcmp(m->uuid, uuid)) {
         return m;
      }
   }
   return NULL;
}
/* Keep map colors coherent with GTK (including user-customized themes).
 * GtkSettings alone is insufficient: XFCE themes may be dark even when
 * gtk-application-prefer-dark-theme is false. Use the actual text color and
 * theme background; the theme preference is a useful fallback. */
static GdkRGBA map_mix(GdkRGBA a, GdkRGBA b, double t) {
   GdkRGBA c = {a.red * (1. - t) + b.red * t, a.green * (1. - t) + b.green * t, a.blue * (1. - t) + b.blue * t, 1.};
   return c;
}
static GdkRGBA map_rgb(double r, double g, double b) {
   GdkRGBA c = {r, g, b, 1.};
   return c;
}
static double map_luma(GdkRGBA c) {
   return .2126 * c.red + .7152 * c.green + .0722 * c.blue;
}
static void map_palette_refresh(GtkWidget *canvas) {
   MapView *v = &map_view;
   GtkStyleContext *style = gtk_widget_get_style_context(canvas);
   GdkRGBA bg = {0}, fg = {0};
   GdkRGBA *theme_bg = NULL;
   gtk_style_context_get(style, GTK_STATE_FLAG_NORMAL, "background-color", &theme_bg, NULL);
   if (theme_bg) {
      bg = *theme_bg;
      gdk_rgba_free(theme_bg);
   }
   gtk_style_context_get_color(style, GTK_STATE_FLAG_NORMAL, &fg);
   GtkSettings *settings = gtk_widget_get_settings(canvas);
   gboolean prefer_dark = FALSE;
   if (settings) {
      g_object_get(settings, "gtk-application-prefer-dark-theme", &prefer_dark, NULL);
   }
   /* A dark GTK foreground reliably identifies dark themes when the
    * widget itself supplies no opaque background. */
   gboolean dark = prefer_dark || (map_luma(fg) > .55 && (bg.alpha < .1 || map_luma(bg) < .55));
   GdkRGBA base = (bg.alpha > .1) ? bg : (dark ? map_rgb(.13, .15, .18) : map_rgb(.94, .95, .96));
   GdkRGBA ink = (fg.alpha > .1) ? fg : (dark ? map_rgb(.85, .87, .89) : map_rgb(.14, .18, .22));
   if (dark && map_luma(base) > .45) {
      base = map_rgb(.13, .15, .18);
   }
   if (!dark && map_luma(base) < .55) {
      base = map_rgb(.94, .95, .96);
   }
   v->palette.water = map_mix(base, dark ? map_rgb(.07, .16, .23) : map_rgb(.70, .83, .92), dark ? .50 : .72);
   v->palette.land = map_mix(base, dark ? map_rgb(.28, .34, .32) : map_rgb(.77, .79, .70), dark ? .72 : .82);
   v->palette.border = map_mix(v->palette.land, ink, dark ? .36 : .50);
   v->palette.text = map_mix(ink, v->palette.land, dark ? .10 : .20);
   v->palette.grid = map_mix(v->palette.water, ink, dark ? .30 : .28);
   v->palette.grid_text = map_mix(ink, v->palette.water, dark ? .15 : .35);
   v->palette.trail = dark ? map_rgb(.43, .70, .89) : map_rgb(.09, .37, .61);
   v->palette.aprs = dark ? map_rgb(.47, .77, .96) : map_rgb(.05, .42, .72);
   v->palette.spot = dark ? map_rgb(.99, .62, .41) : map_rgb(.86, .20, .13);
   v->palette.aprs_text = map_mix(v->palette.aprs, ink, .45);
   v->palette.spot_text = map_mix(v->palette.spot, ink, .55);
   /* Blank means automatic GTK-derived color. Invalid values are ignored,
    * without changing the stored preference. Named themes use these same
    * theme.* config keys, so selecting a theme switches palettes too. */
   const char *mode = dark ? "dark" : "light";
   const struct {
      const char *name;
      GdkRGBA *color;
   } overrides[] = {{"water", &v->palette.water}, {"land", &v->palette.land},           {"border", &v->palette.border}, {"text", &v->palette.text},
                    {"grid", &v->palette.grid},   {"grid_text", &v->palette.grid_text}, {"aprs", &v->palette.aprs},     {"spot", &v->palette.spot}};
   for (unsigned i = 0; i < G_N_ELEMENTS(overrides); i++) {
      char key[64];
      g_snprintf(key, sizeof(key), "theme.map.%s.%s", mode, overrides[i].name);
      const char *value = cfg_get(key);
      GdkRGBA chosen;
      if (value && *value && gdk_rgba_parse(&chosen, value)) {
         *overrides[i].color = chosen;
      }
   }
   v->palette.aprs_text = map_mix(v->palette.aprs, ink, .45);
   v->palette.spot_text = map_mix(v->palette.spot, ink, .55);
}
static void map_source(cairo_t *cr, GdkRGBA color, double alpha) {
   cairo_set_source_rgba(cr, color.red, color.green, color.blue, color.alpha * alpha);
}
/* The band determines color; decoder mode determines geometry. Keep them
 * orthogonal so FT8/APRS/PSK on the same band use the same color. Use the
 * exact RF dial when available; a missing frequency is genuinely unknown. */
typedef enum { MAP_SHAPE_CIRCLE, MAP_SHAPE_SQUARE, MAP_SHAPE_STAR, MAP_SHAPE_TRIANGLE, MAP_SHAPE_DIAMOND, MAP_SHAPE_HEXAGON } MapShape;
typedef struct {
   const char *band, *hex;
} MapBandColor;
static const MapBandColor map_band_colors[] = {{"2200m", "#8D7FB0"}, {"630m", "#A17B48"}, {"160m", "#B15F70"}, {"80m", "#C67A35"}, {"60m", "#B8A13B"},
                                               {"40m", "#48A653"},   {"30m", "#39A899"},  {"20m", "#248DCD"},  {"17m", "#626DCC"}, {"15m", "#9A64C8"},
                                               {"12m", "#C15FAF"},   {"10m", "#D65B6A"},  {"6m", "#27A7AF"},   {"2m", "#69A53B"},  {"1.25m", "#BC9040"},
                                               {"70cm", "#BB6B35"},  {"33cm", "#8C89C9"}, {"23cm", "#7E9A55"}};
static GdkRGBA map_band_color(const MapView *v, guint64 frequency) {
   const char *band = rr_modem_callsign_band(frequency);
   if (band) {
      for (guint i = 0; i < G_N_ELEMENTS(map_band_colors); i++) {
         if (!strcmp(band, map_band_colors[i].band)) {
            GdkRGBA color;
            if (gdk_rgba_parse(&color, map_band_colors[i].hex)) {
               return color;
            }
         }
      }
   }
   return v->palette.spot; /* Unknown bands use the configured spot color. */
}
static MapShape map_mode_shape(const char *mode) {
   if (!mode) {
      return MAP_SHAPE_HEXAGON;
   }
   if (!g_ascii_strcasecmp(mode, "ft8") || !g_ascii_strcasecmp(mode, "ft4")) {
      return MAP_SHAPE_CIRCLE;
   }
   if (!g_ascii_strcasecmp(mode, "aprs")) {
      return MAP_SHAPE_STAR;
   }
   if (g_str_has_prefix(mode, "PSK") || g_str_has_prefix(mode, "psk") || !g_ascii_strcasecmp(mode, "bpsk31") || !g_ascii_strcasecmp(mode, "qpsk31")) {
      return MAP_SHAPE_SQUARE;
   }
   if (!g_ascii_strcasecmp(mode, "olivia")) {
      return MAP_SHAPE_TRIANGLE;
   }
   if (!g_ascii_strcasecmp(mode, "wefax") || !g_ascii_strcasecmp(mode, "sstv")) {
      return MAP_SHAPE_DIAMOND;
   }
   return MAP_SHAPE_HEXAGON;
}
/* Geometry is Cairo-native rather than a font glyph. The same drawing
 * routine is used for both map spots and the legend on every platform. */
static void map_marker(cairo_t *cr, MapShape shape, double x, double y, double radius) {
   cairo_save(cr);
   /* cairo_arc joins the current point unless the path is reset. Never
    * connect a marker to an earlier label, circle or map annotation. */
   cairo_new_path(cr);
   if (shape == MAP_SHAPE_CIRCLE) {
      cairo_arc(cr, x, y, radius, 0, 2 * M_PI);
   } else if (shape == MAP_SHAPE_SQUARE) {
      cairo_rectangle(cr, x - radius, y - radius, 2 * radius, 2 * radius);
   } else {
      int points = shape == MAP_SHAPE_STAR ? 10 : shape == MAP_SHAPE_TRIANGLE ? 3 : shape == MAP_SHAPE_DIAMOND ? 4 : 6;
      for (int n = 0; n < points; n++) {
         double angle = -M_PI / 2 + 2 * M_PI * n / points;
         double r = shape == MAP_SHAPE_STAR && n % 2 ? radius * .48 : radius;
         /* A diamond starts at top; square remains axis aligned. */
         double px = x + r * cos(angle), py = y + r * sin(angle);
         if (!n) {
            cairo_move_to(cr, px, py);
         } else {
            cairo_line_to(cr, px, py);
         }
      }
      cairo_close_path(cr);
   }
   cairo_fill_preserve(cr);
   /* One consistent dark outline is important at continent zoom: tiny
    * PSK squares, Olivia triangles and WEFAX diamonds otherwise collapse
    * visually into the same round-looking single colored pixel. */
   cairo_set_source_rgba(cr,.035,.055,.07,.92);
   cairo_set_line_width(cr,1.0);
   cairo_stroke(cr);
   cairo_restore(cr);
}
static void map_theme_changed(GtkWidget *widget, gpointer unused) {
   (void)unused;
   map_palette_refresh(widget);
   gtk_widget_queue_draw(widget);
}
void rr_gtk_map_theme_refresh(void) {
   if (map_view.canvas && GTK_IS_WIDGET(map_view.canvas)) {
      map_theme_changed(map_view.canvas, NULL);
   }
}
static void map_settings_changed(GtkSettings *settings, GParamSpec *pspec, gpointer canvas) {
   (void)settings;
   (void)pspec;
   if (GTK_IS_WIDGET(canvas)) {
      map_theme_changed(GTK_WIDGET(canvas), NULL);
   }
}

typedef struct {
   const uint8_t *p;
   size_t len, pos;
} Reader;
static gboolean read_u32(Reader *r, gboolean little, uint32_t *out) {
   if (r->len - r->pos < 4) {
      return FALSE;
   }
   const uint8_t *p = r->p + r->pos;
   r->pos += 4;
   *out = little ? ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24)
                 : ((uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24);
   return TRUE;
}
static gboolean read_double(Reader *r, gboolean little, double *out) {
   if (r->len - r->pos < 8) {
      return FALSE;
   }
   uint64_t v = 0;
   for (unsigned i = 0; i < 8; i++) {
      unsigned j = little ? 7 - i : i;
      v = (v << 8) | r->p[r->pos + j];
   }
   r->pos += 8;
   memcpy(out, &v, sizeof(v));
   return isfinite(*out);
}
/* Longitude is periodic, latitude is not: near a pole the globe
 * converges to a point and the equirectangular rectangular map ends.
 * Keep the north/south edges inside the viewport instead of allowing
 * unlimited blank ocean above 90 N or below 90 S. Zoom=1 pins both poles
 * at the viewport borders. Work in GTK logical dimensions (HiDPI safe). */
static void map_normalize_pan(MapView *v,int width,int height) {
   if(!v || width<=0 || height<=0 || !isfinite(v->zoom) || v->zoom<1.)return;
   const double period=(double)width*v->zoom;
   if(isfinite(v->pan_x) && period>0.)
      v->pan_x=remainder(v->pan_x,period);
   else
      v->pan_x=0.;
   const double limit=((double)height*v->zoom-height)/2.;
   v->pan_y=isfinite(v->pan_y)?CLAMP(v->pan_y,-limit,limit):0.;
}
static void project(MapView *v, double lon, double lat, int w, int h, double *x, double *y) {
   *x = ((lon + 180.) / 360. - .5) * w * v->zoom + w / 2. + v->pan_x;
   *y = (.5 - (lat + 90.) / 180.) * h * v->zoom + h / 2. + v->pan_y;
}
static gboolean geometry(Reader *r, cairo_t *cr, MapView *v, int w, int h, unsigned depth) {
   if (depth > 8 || r->pos >= r->len) {
      return FALSE;
   }
   unsigned endian = r->p[r->pos++];
   if (endian > 1) {
      return FALSE;
   }
   uint32_t type = 0, count = 0;
   if (!read_u32(r, endian == 1, &type)) {
      return FALSE;
   }
   /* Imported Natural Earth geometries are two-dimensional WKB. */
   if (type == 1) {
      double lon, lat, x, y;
      if (!read_double(r, endian == 1, &lon) || !read_double(r, endian == 1, &lat)) {
         return FALSE;
      }
      project(v, lon, lat, w, h, &x, &y);
      cairo_move_to(cr, x, y);
      cairo_arc(cr, x, y, 1.5, 0, 2 * M_PI);
      return TRUE;
   }
   if (type == 2 || type == 3) {
      uint32_t rings = 1;
      if (type == 3 && !read_u32(r, endian == 1, &rings)) {
         return FALSE;
      }
      if (rings > 200000) {
         return FALSE;
      }
      for (uint32_t j = 0; j < rings; j++) {
         if (!read_u32(r, endian == 1, &count) || count > 1000000) {
            return FALSE;
         }
         for (uint32_t i = 0; i < count; i++) {
            double lon, lat, x, y;
            if (!read_double(r, endian == 1, &lon) || !read_double(r, endian == 1, &lat)) {
               return FALSE;
            }
            project(v, lon, lat, w, h, &x, &y);
            if (!i) {
               cairo_move_to(cr, x, y);
            } else {
               cairo_line_to(cr, x, y);
            }
         }
         if (type == 3) {
            cairo_close_path(cr);
         }
      }
      return TRUE;
   }
   if (type == 4 || type == 5 || type == 6 || type == 7) {
      if (!read_u32(r, endian == 1, &count) || count > 200000) {
         return FALSE;
      }
      for (uint32_t i = 0; i < count; i++) {
         if (!geometry(r, cr, v, w, h, depth + 1)) {
            return FALSE;
         }
      }
      return TRUE;
   }
   return FALSE;
}
/* All basemap sources use WGS84. Compute the viewport separately for
 * each wrapped world copy, so index queries work across the date line. */
static gboolean map_viewport_bounds(const MapView *v,int w,int h,rr_map_bounds_t *box) {
   if(w<=0 || h<=0 || !isfinite(v->zoom) || v->zoom<=0.)return FALSE;
   const double x0=w/2.+v->pan_x+v->render_offset_x;
   const double y0=h/2.+v->pan_y;
   const double west=-x0*360./(w*v->zoom);
   const double east=(w-x0)*360./(w*v->zoom);
   const double south=(y0-h)*180./(h*v->zoom);
   const double north=y0*180./(h*v->zoom);
   if(east< -180. || west>180. || north< -90. || south>90.)return FALSE;
   *box=(rr_map_bounds_t){.west=MAX(-180.,west),.east=MIN(180.,east),
      .south=MAX(-90.,south),.north=MIN(90.,north)};
   return TRUE;
}
static void map_viewport_bind(sqlite3_stmt *q,const rr_map_bounds_t *box) {
   sqlite3_bind_double(q,1,box->west);
   sqlite3_bind_double(q,2,box->south);
   sqlite3_bind_double(q,3,box->east);
   sqlite3_bind_double(q,4,box->north);
}
static const char *const map_basemap_kinds[]={"land","countries","places","admin1"};
static void map_basemap_probe_indexes(MapView *v,unsigned i) {
   v->basemap_spatial_indexes[i]=0;
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(v->data[i],
      "SELECT spatial_index_enabled FROM geometry_columns "
      "WHERE lower(f_table_name)=lower(?1) AND lower(f_geometry_column)='geometry'",
      -1,&q,NULL)!=SQLITE_OK)return;
   for(unsigned k=0;k<G_N_ELEMENTS(map_basemap_kinds);k++) {
      char table[64];
      g_snprintf(table,sizeof(table),"ne%u_%s",i?50u:110u,map_basemap_kinds[k]);
      sqlite3_bind_text(q,1,table,-1,SQLITE_TRANSIENT);
      if(sqlite3_step(q)==SQLITE_ROW && sqlite3_column_int(q,0)==1)
         v->basemap_spatial_indexes[i]|=1u<<k;
      sqlite3_reset(q);
   }
   sqlite3_finalize(q);
}
static gchar *map_basemap_filter(const MapView *v,unsigned i,const char *kind) {
   for(unsigned k=0;k<G_N_ELEMENTS(map_basemap_kinds);k++)
      if(!strcmp(kind,map_basemap_kinds[k]) && (v->basemap_spatial_indexes[i]&(1u<<k)))
         return g_strdup_printf("rowid IN (SELECT rowid FROM SpatialIndex "
            "WHERE f_table_name='ne%u_%s' AND f_geometry_column='geometry' "
            "AND search_frame=BuildMbr(?1,?2,?3,?4,4326))",i?50u:110u,kind);
   /* Old valid maps may lack an R-tree. Reject nonvisible bounding boxes
    * before serializing their geometry, without requiring a reinstall. */
   return g_strdup("MbrIntersects(geometry,BuildMbr(?1,?2,?3,?4,4326))=1");
}
static void draw_layer(MapView *v, cairo_t *cr, int w, int h, int index, const char *kind) {
   if (!v->enabled[index] || !v->data[index]) {
      return;
   }
   rr_map_bounds_t box;
   if(!map_viewport_bounds(v,w,h,&box))return;
   /* World zoom already needs most features; avoid unnecessary index work. */
   gchar *filter=v->zoom>=2.?map_basemap_filter(v,index,kind):g_strdup("1");
   gchar *sql=g_strdup_printf("SELECT AsBinary(geometry) FROM ne%d_%s WHERE %s",
                              index?50:110,kind,filter);
   sqlite3_stmt *q=NULL;
   const int rc=sqlite3_prepare_v2(v->data[index],sql,-1,&q,NULL);
   g_free(filter);g_free(sql);
   if(rc!=SQLITE_OK)return;
   if(v->zoom>=2.)map_viewport_bind(q,&box);
   while (sqlite3_step(q) == SQLITE_ROW) {
      const void *blob = sqlite3_column_blob(q, 0);
      int n = sqlite3_column_bytes(q, 0);
      if (!blob || n <= 0) {
         continue;
      }
      Reader reader = {(const uint8_t *)blob, (size_t)n, 0};
      cairo_new_path(cr);
      if (!geometry(&reader, cr, v, w, h, 0)) {
         continue;
      }
      if (!strcmp(kind, "land")) {
         map_source(cr, v->palette.land, 1.);
         cairo_fill(cr);
      } else {
         map_source(cr, v->palette.border, index ? .72 : .40);
         cairo_set_line_width(cr, index ? .6 : .45);
         cairo_stroke(cr);
      }
   }
   sqlite3_finalize(q);
}
/* Display the globally important cities first. At high zoom admit a few
 * smaller local cities, but never permit label rectangles to overlap. */
typedef struct {
   double x0, y0, x1, y1;
} MapLabelRect;
static void draw_places(MapView *v, cairo_t *cr, int w, int h, int index) {
   if (!v->enabled[index] || !v->data[index]) {
      return;
   }
   /* At world zoom show only the largest population centers. More place
    * names appear as the operator zooms, constrained by label collisions. */
   const guint budget = v->zoom >= 8. ? 65u : v->zoom >= 4. ? 35u :
                        v->zoom >= 2. ? 14u : 8u;
   const guint max_labels = MIN(budget, (guint)MAX(4, (w * h) / 22000));
   MapLabelRect occupied[65];
   guint count = 0;
   map_source(cr, v->palette.text, .95);
   cairo_set_font_size(cr, map_label_font(v, 10.));
   rr_map_bounds_t viewport;
   if(!map_viewport_bounds(v,w,h,&viewport))return;
   gchar *filter=map_basemap_filter(v,index,"places");
   const unsigned scale=index?50:110;
   gchar *importance;
   if(v->zoom<2.)
      importance=g_strdup_printf("(rowid IN (SELECT rowid FROM ne%u_places "
         "ORDER BY pop_max DESC LIMIT 15) OR (featurecla='Admin-0 capital' AND pop_max>=500000))",scale);
   else if(v->zoom>=8.)
      importance=g_strdup_printf("(scalerank<=%u OR featurecla='Admin-0 capital')",v->zoom>=12.?7u:5u);
   else
      importance=g_strdup("1");
   gchar *sql=g_strdup_printf("SELECT name,X(geometry),Y(geometry) FROM ne%u_places "
      "WHERE %s AND %s ORDER BY pop_max DESC LIMIT %u",
      scale,filter,importance,v->zoom>=8.?1800u:350u);
   sqlite3_stmt *q=NULL;
   const int rc=sqlite3_prepare_v2(v->data[index],sql,-1,&q,NULL);
   g_free(sql);g_free(filter);g_free(importance);
   if(rc!=SQLITE_OK)return;
   map_viewport_bind(q,&viewport);
   while(sqlite3_step(q)==SQLITE_ROW && count<max_labels) {
         const char *name=(const char *)sqlite3_column_text(q,0);
         if(!name || !*name || sqlite3_column_type(q,1)==SQLITE_NULL ||
            sqlite3_column_type(q,2)==SQLITE_NULL)continue;
         const double lon=sqlite3_column_double(q,1),lat=sqlite3_column_double(q,2);
         if(!isfinite(lon)||!isfinite(lat))continue;
         double x,y;
         project(v,lon,lat,w,h,&x,&y);
         cairo_text_extents_t ext;
         cairo_text_extents(cr, name, &ext);
         MapLabelRect box = {x + 3., y - ext.height - 3., x + 7. + ext.width, y + 3.};
         if (box.x0 + v->render_offset_x < 1 || box.y0 < 1 || box.x1 + v->render_offset_x >= w - 1 || box.y1 >= h - 1) {
            continue;
         }
         gboolean overlap = FALSE;
         for (guint j = 0; j < count; j++) {
            MapLabelRect *prev = &occupied[j];
            if (box.x0 < prev->x1 + 5 && box.x1 + 5 > prev->x0 && box.y0 < prev->y1 + 3 && box.y1 + 3 > prev->y0) {
               overlap = TRUE;
               break;
            }
         }
         if (overlap) {
            continue;
         }
         occupied[count++] = box;
         cairo_move_to(cr, x + 3, y);
         cairo_show_text(cr, name);
   }
   sqlite3_finalize(q);
}
typedef struct {
   char name[192];
   double lon,lat;
   unsigned rank;
} MapCountryLabel;
/* Country anchors are expensive polygon operations. Compute once per
 * loaded scale (not on every redraw), including on older map packages. */
static GArray *map_country_labels(MapView *v,unsigned index) {
   if(v->country_labels[index])return v->country_labels[index];
   char sql[256];
   g_snprintf(sql,sizeof(sql),
      "SELECT name,X(ST_PointOnSurface(geometry)),Y(ST_PointOnSurface(geometry)),labelrank "
      "FROM ne%u_countries WHERE labelrank<=4 ORDER BY labelrank LIMIT 150",index?50u:110u);
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(v->data[index],sql,-1,&q,NULL)!=SQLITE_OK)return NULL;
   GArray *labels=g_array_new(FALSE,FALSE,sizeof(MapCountryLabel));
   int rc;
   while((rc=sqlite3_step(q))==SQLITE_ROW) {
      const char *name=(const char *)sqlite3_column_text(q,0);
      if(!name || !*name || sqlite3_column_type(q,1)==SQLITE_NULL ||
         sqlite3_column_type(q,2)==SQLITE_NULL)continue;
      MapCountryLabel label={.lon=sqlite3_column_double(q,1),
         .lat=sqlite3_column_double(q,2),.rank=(unsigned)sqlite3_column_int(q,3)};
      if(!isfinite(label.lat)||!isfinite(label.lon))continue;
      g_strlcpy(label.name,name,sizeof(label.name));
      g_array_append_val(labels,label);
   }
   sqlite3_finalize(q);
   if(rc!=SQLITE_DONE) {g_array_unref(labels);return NULL;}
   v->country_labels[index]=labels;
   return labels;
}
static void draw_countries(MapView *v, cairo_t *cr, int w, int h, int index) {
   if (!v->enabled[index] || !v->data[index] || v->zoom >= 4.) {
      return;
   }
   GArray *labels=map_country_labels(v,index);
   if(!labels)return;
   map_source(cr, v->palette.text, .90);
   cairo_set_font_size(cr, map_label_font(v, v->zoom >= 2. ? 11. : 10.));
   guint count = 0;
   guint limit = MIN(v->zoom >= 2. ? 35u : 18u, (guint)MAX(4, (w * h) / 35000));
   MapLabelRect occupied[35];
   for(guint i=0;i<labels->len && count<limit;i++) {
      const MapCountryLabel *label=&g_array_index(labels,MapCountryLabel,i);
      if(label->rank>(v->zoom>=2.?4u:2u))continue;
      const char *name=label->name;
      double x,y;
      project(v,label->lon,label->lat,w,h,&x,&y);
      cairo_text_extents_t ext;
      cairo_text_extents(cr, name, &ext);
      MapLabelRect box = {x, y - ext.height - 3., x + ext.width + 4., y + 4.};
      if (box.x0 + v->render_offset_x < 2 || box.y0 < 2 || box.x1 + v->render_offset_x >= w - 2 || box.y1 >= h - 2) {
         continue;
      }
      gboolean overlap = FALSE;
      for (guint j = 0; j < count; j++) {
         if (box.x0 < occupied[j].x1 + 12 && box.x1 + 12 > occupied[j].x0 && box.y0 < occupied[j].y1 + 6 && box.y1 + 6 > occupied[j].y0) {
            overlap = TRUE;
            break;
         }
      }
      if (overlap) {
         continue;
      }
      occupied[count++] = box;
      cairo_move_to(cr, x, y);
      cairo_show_text(cr, name);
   }
}
/* All geometry is rendered in the same continuous longitude coordinate.
 * The caller paints adjacent 360-degree copies when the viewport straddles
 * the antimeridian; data and marker coordinates remain canonical. */

#define MAP_AURORA_URL "https://services.swpc.noaa.gov/json/ovation_aurora_latest.json"
#define MAP_AURORA_MAX_BYTES (4u * 1024u * 1024u)
static gchar *map_aurora_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "ovation-aurora.json",NULL);
}
static void map_aurora_status_update(MapView *v) {
   if(!v->aurora_status)return;
   if(!v->aurora_surface) {
      gtk_label_set_text(GTK_LABEL(v->aurora_status),"Aurora: awaiting NOAA data");
      return;
   }
   gint64 age=MAX((gint64)0,(gint64)time(NULL)-v->aurora_updated);
   gchar *message=g_strdup_printf("Aurora: %s, %lld min old",
                   age>3600?"cached / stale":"NOAA OVATION",(long long)(age/60));
   gtk_label_set_text(GTK_LABEL(v->aurora_status),message);
   g_free(message);
}
/* The NOAA coordinates array has [longitude, latitude, intensity] triples.
 * Validate the whole bounded grid before replacing the last known good data. */
static gboolean map_aurora_parse(MapView *v,const gchar *json,gsize size) {
   if(!json || !size || size>MAP_AURORA_MAX_BYTES)return FALSE;
   const char *p=strstr(json,"\"coordinates\"");
   if(!p || !(p=strchr(p,'[')))return FALSE;
   p++;
   cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,360,181);
   if(cairo_surface_status(surface)!=CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(surface);return FALSE;
   }
   unsigned char *bytes=cairo_image_surface_get_data(surface);
   int stride=cairo_image_surface_get_stride(surface);
   memset(bytes,0,(size_t)stride*181);
   guint points=0;
   gboolean valid=TRUE;
   while(*p) {
      while(g_ascii_isspace(*p) || *p==',')p++;
      if(*p==']') {p++;break;}
      if(*p!='[') {valid=FALSE;break;}
      p++;
      long n[3];
      for(unsigned i=0;i<3;i++) {
         while(g_ascii_isspace(*p))p++;
         char *end;
         errno=0;
         n[i]=strtol(p,&end,10);
         if(errno || end==p) {valid=FALSE;break;}
         p=end;
         while(g_ascii_isspace(*p))p++;
         if(i<2 && *p++!=',') {valid=FALSE;break;}
      }
      if(!valid || *p!=']') {valid=FALSE;break;}
      p++;
      if(n[0]<0 || n[0]>=360 || n[1]<-90 || n[1]>90 ||
         n[2]<0 || n[2]>100) {valid=FALSE;break;}
      /* Cairo ARGB32 uses native-endian premultiplied channels. */
      guint value=(guint)n[2];
      if(value>=5) {
         guint alpha=(guint)(MIN(225u,35u+value*2u));
         guint red=value>=55?MIN(255u,(value-55u)*5u):0u;
         guint green=value<=65?170u+value:MAX(0,235-(int)(value-65u)*4);
         guint blue=value<35?120u-value*3u:0u;
         red=red*alpha/255u;green=green*alpha/255u;blue=blue*alpha/255u;
         guint32 pixel=(alpha<<24)|(red<<16)|(green<<8)|blue;
         int col=(int)((n[0]+180)%360);
         int row=90-(int)n[1];
         memcpy(bytes+row*stride+col*4,&pixel,sizeof(pixel));
      }
      points++;
      if(points>360u*181u) {valid=FALSE;break;}
   }
   if(!valid || points<50000u) {
      cairo_surface_destroy(surface);return FALSE;
   }
   cairo_surface_mark_dirty(surface);
   if(v->aurora_surface)cairo_surface_destroy(v->aurora_surface);
   v->aurora_surface=surface;
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   map_aurora_status_update(v);
   return TRUE;
}
static void map_aurora_draw(MapView *v,cairo_t *cr,int width,int height) {
   if(!v->aurora_surface)return;
   double x,y;
   project(v,-180.,90.,width,height,&x,&y);
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,width*v->zoom/360.,height*v->zoom/181.);
   cairo_set_source_surface(cr,v->aurora_surface,0.,0.);
   cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
   cairo_paint(cr);
   cairo_restore(cr);
}
static void map_aurora_received(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)unused;
   gchar *body=NULL,*err_text=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source),result,
                                                   &body,&err_text,&error);
   map_view.aurora_fetching=FALSE;
   if(ok && g_subprocess_get_successful(G_SUBPROCESS(source)) && body &&
      map_aurora_parse(&map_view,body,strlen(body))) {
      gchar *path=map_aurora_cache_path();
      gchar *folder=g_path_get_dirname(path);
      if(g_mkdir_with_parents(folder,0700)==0)
         (void)g_file_set_contents(path,body,-1,NULL);
      map_view.aurora_updated=(gint64)time(NULL);
      map_aurora_status_update(&map_view);
      g_free(folder);g_free(path);
   } else {
      g_debug("map: NOAA aurora refresh unavailable: %s",
              error?error->message:err_text?err_text:"invalid data");
      map_aurora_status_update(&map_view);
   }
   g_clear_error(&error);g_free(body);g_free(err_text);
}
static gboolean map_aurora_refresh(gpointer unused) {
   (void)unused;
   /* Poll only when requested, and don't refetch a fresh local cache on
    * every startup. This also bounds WAN requests from offline clients. */
   MapView *v=&map_view;
   if(!v->layer_visible[MAP_AURORA] || v->aurora_fetching)
      return G_SOURCE_CONTINUE;
   gint64 now=(gint64)time(NULL);
   gint64 interval=(gint64)v->layer_refresh_min[MAP_AURORA]*60;
   /* Never schedule more often than the user-selected minimum, including
    * after failed HTTP attempts. A recent validated cache also counts. */
   if((v->aurora_last_attempt && now-v->aurora_last_attempt<interval) ||
      (v->aurora_updated && now-v->aurora_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   GError *error=NULL;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--max-time","20","--max-filesize","4194304",
      MAP_AURORA_URL,NULL};
   GSubprocess *process=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(process) {
      v->aurora_fetching=TRUE;
      v->aurora_last_attempt=now;
      g_subprocess_communicate_utf8_async(process,NULL,NULL,map_aurora_received,NULL);
      g_object_unref(process);
   } else {
      g_debug("map: NOAA aurora fetch failed: %s",error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_aurora_load_cache(MapView *v) {
   gchar *path=map_aurora_cache_path(),*data=NULL;
   gsize len=0;
   if(g_file_get_contents(path,&data,&len,NULL) && map_aurora_parse(v,data,len)) {
      GStatBuf st;
      if(g_stat(path,&st)==0)v->aurora_updated=st.st_mtime;
   }
   g_free(data);g_free(path);
}


/* NOAA-style approximate solar position, calculated locally from UTC.
 * The terminator is the apparent solar altitude zero contour. Civil,
 * nautical and astronomical twilight end at -6, -12 and -18 degrees.
 * All geometry remains in equirectangular lon/lat map coordinates. */
static void map_solar_subpoint(time_t now,double *latitude,double *longitude) {
   struct tm utc={0};
#ifdef G_OS_WIN32
   gmtime_s(&utc,&now);
#else
   gmtime_r(&now,&utc);
#endif
   const double day=utc.tm_yday+1.;
   const double mins=utc.tm_hour*60.+utc.tm_min+utc.tm_sec/60.;
   const double gamma=2.*M_PI/365.*(day-1.+(mins/60.-12.)/24.);
   const double eqtime=229.18*(.000075+.001868*cos(gamma)
      -.032077*sin(gamma)-.014615*cos(2.*gamma)-.040849*sin(2.*gamma));
   const double dec=.006918-.399912*cos(gamma)+.070257*sin(gamma)
      -.006758*cos(2.*gamma)+.000907*sin(2.*gamma)
      -.002697*cos(3.*gamma)+.00148*sin(3.*gamma);
   /* Public map coordinates are degrees; declination is computed in radians. */
   *latitude=dec*180./M_PI;
   *longitude=(720.-mins-eqtime)/4.;
   while(*longitude>180.)*longitude-=360.;
   while(*longitude< -180.)*longitude+=360.;
}
static void map_grayline_draw(MapView *v,cairo_t *cr,int width,int height) {
   /* Recalculate the 2-degree twilight grid at most once a minute.
    * Drawing at decoder refresh rate is a simple raster blit. */
   const gint64 minute=(gint64)time(NULL)/60;
   if(!v->grayline_surface || v->grayline_minute!=minute) {
      double solar_lat=0.,solar_lon=0.;
      map_solar_subpoint(time(NULL),&solar_lat,&solar_lon);
      /* The grayline dot product uses radians, unlike map projection. */
      solar_lat*=M_PI/180.;
      cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,180,90);
      if(cairo_surface_status(surface)!=CAIRO_STATUS_SUCCESS) {
         cairo_surface_destroy(surface);
         return;
      }
      unsigned char *pixels=cairo_image_surface_get_data(surface);
      const int stride=cairo_image_surface_get_stride(surface);
      memset(pixels,0,(size_t)stride*90);
      for(guint row=0;row<90;row++) {
         const double latitude=(89.-(double)row)*M_PI/180.;
         for(guint col=0;col<180;col++) {
            const double ha=((double)col*2.-179.-solar_lon)*M_PI/180.;
            const double sin_alt=CLAMP(sin(latitude)*sin(solar_lat)+
                cos(latitude)*cos(solar_lat)*cos(ha),-1.,1.);
            const double altitude=asin(sin_alt)*180./M_PI;
            if(altitude>=0.)continue;
            const guint a=(guint)(255.*(altitude< -18.?0.52:
                     altitude< -12.?0.43:altitude< -6.?0.32:0.20));
            const guint red=(guint)(6.*a/255.);
            const guint green=(guint)(10.*a/255.);
            const guint blue=(guint)(43.*a/255.);
            const guint32 pixel=(a<<24)|(red<<16)|(green<<8)|blue;
            memcpy(pixels+row*stride+col*4,&pixel,sizeof(pixel));
         }
      }
      cairo_surface_mark_dirty(surface);
      if(v->grayline_surface)cairo_surface_destroy(v->grayline_surface);
      v->grayline_surface=surface;
      v->grayline_minute=minute;
   }
   double x,y;
   project(v,-180.,90.,width,height,&x,&y);
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,width*v->zoom/180.,height*v->zoom/90.);
   cairo_set_source_surface(cr,v->grayline_surface,0.,0.);
   cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
   cairo_paint(cr);
   cairo_restore(cr);
}

#define MAP_DRAP_URL "https://services.swpc.noaa.gov/text/drap_global_frequencies.txt"
#define MAP_DRAP_MAX_BYTES (512u * 1024u)
#define MAP_DRAP_ATTEMPT_KEY "map.feed.drap.attempted"
/* NOAA D-RAP numerical grid: 90 columns at -178...178 degrees lon
 * and 90 rows at 89...-89 degrees lat. Each value is the highest
 * frequency (MHz) affected by at least 1 dB of absorption, not dB. */
static gchar *map_drap_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "drap-global-frequencies.txt",NULL);
}
static gboolean map_drap_parse(MapView *v,const gchar *body,gsize len) {
   if(!body || len<1000 || len>MAP_DRAP_MAX_BYTES ||
      !g_str_has_prefix(body,"# DRAP Tabular Values"))return FALSE;
   gchar **lines=g_strsplit(body,"\n",-1);
   cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,90,90);
   if(cairo_surface_status(surface)!=CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(surface);g_strfreev(lines);return FALSE;
   }
   unsigned char *pixels=cairo_image_surface_get_data(surface);
   int stride=cairo_image_surface_get_stride(surface);
   memset(pixels,0,(size_t)stride*90);
   guint row=0;
   gboolean good=TRUE;
   for(guint n=0;lines[n];n++) {
      const char *p=lines[n];
      while(g_ascii_isspace(*p))p++;
      if(!g_ascii_isdigit(*p) && *p!='-')continue;
      char *end=NULL;
      errno=0;
      long latitude=strtol(p,&end,10);
      if(errno || end==p)continue;
      while(g_ascii_isspace(*end))end++;
      if(*end!='|')continue;
      if(row>=90 || latitude!=89-2*(long)row) {good=FALSE;break;}
      p=end+1;
      for(guint col=0;col<90;col++) {
         while(g_ascii_isspace(*p))p++;
         errno=0;
         double mhz=g_ascii_strtod(p,&end);
         if(errno || end==p || !isfinite(mhz) || mhz<0. || mhz>100.) {
            good=FALSE;break;
         }
         p=end;
         if(mhz>0.05) {
            double ratio=CLAMP(mhz/30.,0.,1.);
            guint a=(guint)(50.+170.*ratio);
            guint red=(guint)(160.+95.*ratio);
            guint green=(guint)(180.*(1.-ratio));
            guint blue=10u;
            guint32 px=(a<<24)|((red*a/255u)<<16)|
                         ((green*a/255u)<<8)|(blue*a/255u);
            memcpy(pixels+row*stride+col*4,&px,sizeof(px));
         }
      }
      if(!good)break;
      while(g_ascii_isspace(*p))p++;
      if(*p) {good=FALSE;break;}
      row++;
   }
   g_strfreev(lines);
   if(!good || row!=90) {cairo_surface_destroy(surface);return FALSE;}
   cairo_surface_mark_dirty(surface);
   if(v->drap_surface)cairo_surface_destroy(v->drap_surface);
   v->drap_surface=surface;
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   return TRUE;
}
static void map_drap_status_update(MapView *v) {
   if(!v->drap_status)return;
   if(!v->drap_surface) {
      gtk_label_set_text(GTK_LABEL(v->drap_status),"D-RAP: awaiting NOAA data");
      return;
   }
   gint64 age=MAX((gint64)0,(gint64)time(NULL)-v->drap_updated);
   gchar *label=g_strdup_printf("D-RAP (1 dB affected MHz): %lld min old%s",
                  (long long)(age/60),age>3600?" — stale":"");
   gtk_label_set_text(GTK_LABEL(v->drap_status),label);
   g_free(label);
}
static void map_drap_draw(MapView *v,cairo_t *cr,int width,int height) {
   if(!v->drap_surface)return;
   double x,y;
   project(v,-180.,90.,width,height,&x,&y);
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,width*v->zoom/90.,height*v->zoom/90.);
   cairo_set_source_surface(cr,v->drap_surface,0.,0.);
   cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
   cairo_paint(cr);
   cairo_restore(cr);
}
static void map_drap_received(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)unused;
   gchar *body=NULL,*stderr_text=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source),result,
                                                     &body,&stderr_text,&error);
   map_view.drap_fetching=FALSE;
   if(ok && g_subprocess_get_successful(G_SUBPROCESS(source)) && body &&
      map_drap_parse(&map_view,body,strlen(body))) {
      gchar *path=map_drap_cache_path(),*dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents(path,body,-1,NULL);
      map_view.drap_updated=(gint64)time(NULL);
      map_drap_status_update(&map_view);
      g_free(path);g_free(dir);
   } else {
      g_debug("map: NOAA D-RAP refresh failed: %s",
              error?error->message:stderr_text?stderr_text:"invalid data");
   }
   g_clear_error(&error);
   g_free(body);g_free(stderr_text);
}
static gboolean map_drap_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(!v->layer_visible[MAP_DRAP] || v->drap_fetching)return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   const gint64 interval=(gint64)v->layer_refresh_min[MAP_DRAP]*60;
   if((v->drap_last_attempt && now-v->drap_last_attempt<interval) ||
      (v->drap_updated && now-v->drap_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--max-time","20","--max-filesize","524288",
      MAP_DRAP_URL,NULL};
   GError *error=NULL;
   GSubprocess *process=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(process) {
      gchar *stamp=g_strdup_printf("%" G_GINT64_FORMAT,now);
      if(!rrclient_database_setting_set(MAP_DRAP_ATTEMPT_KEY,stamp)) {
         g_subprocess_force_exit(process);
         g_object_unref(process);
         g_free(stamp);
         return G_SOURCE_CONTINUE;
      }
      g_free(stamp);
      v->drap_last_attempt=now;
      v->drap_fetching=TRUE;
      g_subprocess_communicate_utf8_async(process,NULL,NULL,map_drap_received,NULL);
      g_object_unref(process);
   } else {
      g_debug("map: D-RAP request couldn't start: %s",
              error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_drap_load_cache(MapView *v) {
   gchar *path=map_drap_cache_path(),*data=NULL;
   gsize len=0;
   if(g_file_get_contents(path,&data,&len,NULL) && map_drap_parse(v,data,len)) {
      GStatBuf st;
      if(g_stat(path,&st)==0)v->drap_updated=st.st_mtime;
   }
   g_free(path);g_free(data);
   gchar *attempt=rrclient_database_setting_get(MAP_DRAP_ATTEMPT_KEY);
   if(attempt) {
      char *end=NULL;
      errno=0;
      gint64 parsed=g_ascii_strtoll(attempt,&end,10);
      if(!errno && end!=attempt && !*end && parsed>0 && parsed<=(gint64)time(NULL))
         v->drap_last_attempt=parsed;
      g_free(attempt);
   }
}


/* Public active alerts are GeoJSON FeatureCollections. The headless parser
 * is shared with future server/TUI views; GTK only owns Cairo rendering. */
#define MAP_NWS_URL "https://api.weather.gov/alerts/active"
static gchar *map_alerts_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "nws-active-alerts.geojson",NULL);
}
static void map_alerts_draw(MapView *v,cairo_t *cr,int width,int height) {
   if(!v->alerts_snapshot || !v->alerts_updated ||
      (gint64)time(NULL)-v->alerts_updated>7200)return;
   rr_map_alerts_t *s=v->alerts_snapshot;
   const gint64 now=(gint64)time(NULL);
   guint previous_feature=G_MAXUINT,previous_polygon=G_MAXUINT;
   guint severity=1;
   double polygon_anchor=0.;
   gboolean active=FALSE,have_path=FALSE;
   for(guint i=0;i<=s->rings->len;i++) {
      rr_map_alert_ring_t ring={0};
      if(i<s->rings->len)ring=g_array_index(s->rings,rr_map_alert_ring_t,i);
      if(have_path && (i==s->rings->len || ring.feature!=previous_feature ||
                       ring.polygon!=previous_polygon)) {
         const double red=severity>=3?.90:severity==2?.91:.85;
         const double green=severity>=3?.23:severity==2?.59:.81;
         const double blue=severity>=3?.18:severity==2?.18:.25;
         cairo_set_fill_rule(cr,CAIRO_FILL_RULE_EVEN_ODD);
         cairo_set_source_rgba(cr,red,green,blue,.23);
         cairo_fill_preserve(cr);
         cairo_set_source_rgba(cr,red,green,blue,.86);
         cairo_set_line_width(cr,1.25);
         cairo_stroke(cr);
         have_path=FALSE;
      }
      if(i==s->rings->len)break;
      if(ring.feature>=s->features->len)continue;
      rr_map_alert_feature_t *f=g_ptr_array_index(s->features,ring.feature);
      if(ring.feature!=previous_feature || ring.polygon!=previous_polygon) {
         previous_feature=ring.feature;
         previous_polygon=ring.polygon;
         active=!f->expires || f->expires>now;
         severity=f->severity;
         cairo_new_path(cr);
      }
      if(!active || ring.count<4 || ring.first>s->points->len ||
         ring.count>s->points->len-ring.first)continue;
      /* Unwrap each ring across the date line. Without this, Alaska /
       * Pacific warnings can fill nearly the entire world map. Keep holes
       * on the exterior ring's longitude copy. */
      double previous_lon=0.;
      if(!ring.ring) {
         const axe_geojson_position_t first=g_array_index(s->points,
                                            axe_geojson_position_t,ring.first);
         polygon_anchor=first.longitude;
      }
      for(guint n=0;n<ring.count;n++) {
         const axe_geojson_position_t p=g_array_index(s->points,
                                        axe_geojson_position_t,ring.first+n);
         double longitude=p.longitude;
         const double anchor=n?previous_lon:(ring.ring?polygon_anchor:longitude);
         while(longitude-anchor>180.)longitude-=360.;
         while(longitude-anchor< -180.)longitude+=360.;
         previous_lon=longitude;
         double x,y;
         project(v,longitude,p.latitude,width,height,&x,&y);
         if(!n)cairo_move_to(cr,x,y);
         else cairo_line_to(cr,x,y);
      }
      cairo_close_path(cr);
      have_path=TRUE;
   }
}
static void map_alerts_status_update(MapView *v) {
   if(!v->alerts_status)return;
   if(!v->alerts_snapshot) {
      gtk_label_set_text(GTK_LABEL(v->alerts_status),
          *v->alerts_error?v->alerts_error:"NWS: awaiting alert data");
      return;
   }
   gint64 age=MAX((gint64)0,(gint64)time(NULL)-v->alerts_updated);
   guint polygons=rr_map_alerts_active_count(v->alerts_snapshot,time(NULL));
   gchar *label=g_strdup_printf("NWS: %u alert polygon%s · %lld min old%s",
       polygons,polygons==1?"":"s",(long long)(age/60),
       age>7200?" · stale (hidden)":"");
   gtk_label_set_text(GTK_LABEL(v->alerts_status),label);
   g_free(label);
}
typedef struct {
   gchar *body;
   gboolean from_cache;
   gint64 cached_at;
} MapAlertsJob;
static void map_alerts_job_free(gpointer data) {
   MapAlertsJob *job=data;
   g_free(job->body);
   g_free(job);
}
static void map_alerts_parse_worker(GTask *task,gpointer source,
                                    gpointer data,GCancellable *cancel) {
   (void)source;(void)cancel;
   MapAlertsJob *job=data;
   if(job->from_cache) {
      gchar *path=map_alerts_cache_path();
      GStatBuf st;
      if(g_file_get_contents(path,&job->body,NULL,NULL) &&
         g_stat(path,&st)==0)job->cached_at=st.st_mtime;
      g_free(path);
   }
   rr_map_alerts_t *snapshot=job->body ?
      rr_map_alerts_parse(job->body,strlen(job->body)):NULL;
   if(snapshot && !job->from_cache) {
      gchar *path=map_alerts_cache_path();
      gchar *dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
            G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   g_task_return_pointer(task,snapshot,(GDestroyNotify)rr_map_alerts_free);
}
static void map_alerts_parsed(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)source;(void)unused;
   MapAlertsJob *job=g_task_get_task_data(G_TASK(result));
   rr_map_alerts_t *snapshot=g_task_propagate_pointer(G_TASK(result),NULL);
   if(!job->from_cache)map_view.alerts_fetching=FALSE;
   if(map_view.alerts_stopping) {
      rr_map_alerts_free(snapshot);
      return;
   }
   if(!snapshot ||
      (job->from_cache && map_view.alerts_updated>=job->cached_at)) {
      if(!snapshot && !job->from_cache)
         g_strlcpy(map_view.alerts_error,
             "NWS: invalid or oversized GeoJSON",sizeof(map_view.alerts_error));
      rr_map_alerts_free(snapshot);
      map_alerts_status_update(&map_view);
      return;
   }
   rr_map_alerts_free(map_view.alerts_snapshot);
   map_view.alerts_snapshot=snapshot;
   map_view.alerts_error[0]=0;
   map_view.alerts_updated=job->from_cache?job->cached_at:(gint64)time(NULL);
   map_alerts_status_update(&map_view);
   if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
}
static void map_alerts_received(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)unused;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source),
                                   result,&body,&errors,&error);
   if(!map_view.alerts_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) && body) {
      MapAlertsJob *job=g_new0(MapAlertsJob,1);
      job->body=g_steal_pointer(&body);
      GTask *task=g_task_new(NULL,NULL,map_alerts_parsed,NULL);
      g_task_set_task_data(task,job,map_alerts_job_free);
      g_task_run_in_thread(task,map_alerts_parse_worker);
      g_object_unref(task);
   } else {
      map_view.alerts_fetching=FALSE;
      if(!map_view.alerts_stopping) {
         g_strlcpy(map_view.alerts_error,"NWS: alert service unavailable",
                   sizeof(map_view.alerts_error));
         map_alerts_status_update(&map_view);
         g_debug("map: NWS alert refresh unavailable: %s",
                 error?error->message:errors?errors:"empty response");
      }
   }
   g_clear_error(&error);
   g_free(body);g_free(errors);
}
static gboolean map_alerts_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   map_alerts_status_update(v);
   if(v->canvas && v->layer_visible[MAP_NWS_ALERTS] && v->alerts_snapshot)
      gtk_widget_queue_draw(v->canvas);
   if(!v->layer_visible[MAP_NWS_ALERTS] || v->alerts_fetching)
      return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   const gint64 interval=(gint64)v->layer_refresh_min[MAP_NWS_ALERTS]*60;
   if((v->alerts_last_attempt && now-v->alerts_last_attempt<interval) ||
      (v->alerts_updated && now-v->alerts_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl")) {
      g_strlcpy(v->alerts_error,"NWS: curl is unavailable",sizeof(v->alerts_error));
      map_alerts_status_update(v);
      return G_SOURCE_CONTINUE;
   }
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","8388608",
      "--header","Accept: application/geo+json",
      "--header","User-Agent: RustyRig/1.2.1 (https://github.com/PripyatAutomations/rustyrig-client)",
      MAP_NWS_URL,NULL};
   GError *error=NULL;
   GSubprocess *p=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(p) {
      v->alerts_last_attempt=now;
      v->alerts_fetching=TRUE;
      g_subprocess_communicate_utf8_async(p,NULL,NULL,map_alerts_received,NULL);
      g_object_unref(p);
   } else {
      g_debug("map: NWS alert fetch failed: %s",
              error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_alerts_load_cache(MapView *v) {
   /* Disk I/O and the full JSON tree parse both stay off the GTK thread. */
   MapAlertsJob *job=g_new0(MapAlertsJob,1);
   job->from_cache=TRUE;
   GTask *task=g_task_new(NULL,NULL,map_alerts_parsed,NULL);
   g_task_set_task_data(task,job,map_alerts_job_free);
   g_task_run_in_thread(task,map_alerts_parse_worker);
   g_object_unref(task);
   map_alerts_status_update(v);
}

/* METAR observations are independent of radar imagery and are limited to a
 * small, stable global airport sample. Future viewport subscriptions can
 * replace this sample without touching the headless observation parser. */
#define MAP_METAR_URL "https://aviationweather.gov/api/site/metar?ids=KSEA,KSFO,KLAX,KDEN,KDFW,KORD,KATL,KJFK,KBOS,KMIA,KMSP,KLAS,PANC,PHNL,CYYZ,CYVR,CYUL,CYHZ,CYEG,CYWG,EGLL,EGCC,EGPH,EIDW,LFPG,LFML,LFBO,EDDF,EDDM,EDDB,EHAM,EBBR,LEMD,LEBL,LPPT,LIRF,LIMC,LOWW,LKPR,EPWA,EKCH,ENGM,ESSA,EFHK,BIKF,ULLI,UUEE,UUDD,URSS,UTTT,OERK,OEJN,OMDB,OTHH,OKBK,OIIE,VIDP,VABB,VOMM,VECC,VOBL,VOCI,VTBS,VTBD,VTSP,WSSS,WMKK,WIII,WADD,RJTT,RJAA,RJBB,RKSI,RKSS,ZBAA,ZSPD,ZGGG,VHHH,RPLL,RPVM,RCSS,YSSY,YMML,YBBN,YPPH,YPAD,NZAA,NZWN,NZCH,FAOR,FACT,FADN,FALA,HKJK,HAAB,DNMM,DRRN,HECA,HSSS,GMMN,DAAG,DTTA,FNLU,FQMA,SBGR,SBSP,SBRJ,SBBR,SBGL,SAEZ,SABE,SACO,SAME,SCEL,SCFA,SPJC,SPQU,SEQM,SKBO,SKRG,SVMI,MMMX,MMUN,MROC,MHLC,MGGT,MPTO,MDPC,TJSJ,TNCM,MYNN&format=json"
static gchar *map_metar_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "awc-metar.json",NULL);
}
/* Compact weather pictograms, drawn in Cairo logical units. Unlike the
 * METAR station-model layer these show only reported conditions. */
typedef struct { guint index; double x,y; } MapWeatherPin;
static const char *map_weather_name(rr_map_metar_weather_t weather) {
   switch(weather) {
   case RR_MAP_METAR_WEATHER_CLEAR:return "Clear";
   case RR_MAP_METAR_WEATHER_PARTLY_CLOUDY:return "Partly cloudy";
   case RR_MAP_METAR_WEATHER_CLOUDY:return "Cloudy / overcast";
   case RR_MAP_METAR_WEATHER_RAIN:return "Rain / showers";
   case RR_MAP_METAR_WEATHER_SNOW:return "Snow / frozen precipitation";
   case RR_MAP_METAR_WEATHER_THUNDER:return "Thunderstorms";
   case RR_MAP_METAR_WEATHER_FOG:return "Fog / mist / haze";
   default:return "Condition unavailable";
   }
}
static GArray *map_weather_pins(MapView *v,int w,int h) {
   GArray *pins=g_array_new(FALSE,FALSE,sizeof(MapWeatherPin));
   if(!v->metar_snapshot || !v->metar_updated ||
      (gint64)time(NULL)-v->metar_updated>10800)return pins;
   const unsigned cap=v->zoom<1.5?24:v->zoom<3.?42:v->zoom<6.?80:140;
   const double spacing=v->zoom<1.5?85.:v->zoom<3.?64.:v->zoom<6.?53.:43.;
   const gint64 now=(gint64)time(NULL);
   /* Significant weather wins crowded cells over nearby fair-weather
    * reports. The second pass fills remaining space with cloud/clear. */
   for(guint pass=0;pass<2 && pins->len<cap;pass++) {
      for(guint i=0;i<v->metar_snapshot->stations->len && pins->len<cap;i++) {
         const rr_map_metar_station_t *p=&g_array_index(
            v->metar_snapshot->stations,rr_map_metar_station_t,i);
         const gboolean significant=p->weather==RR_MAP_METAR_WEATHER_THUNDER ||
            p->weather==RR_MAP_METAR_WEATHER_SNOW ||
            p->weather==RR_MAP_METAR_WEATHER_RAIN ||
            p->weather==RR_MAP_METAR_WEATHER_FOG;
         if(p->weather==RR_MAP_METAR_WEATHER_UNKNOWN ||
            significant!=(pass==0) || p->observed_at<=0 ||
            p->observed_at>now+600 || now-p->observed_at>10800)continue;
         double x,y;
         project(v,p->longitude,p->latitude,w,h,&x,&y);
         /* Choose the visible world tile before spacing/hit testing so
          * stations near the date line do not vanish while panning. */
         const double period=w*v->zoom;
         if(period>0.)x+=round((w*.5-x)/period)*period;
         if(x<10.||x>w-10.||y<10.||y>h-10.)continue;
         gboolean blocked=FALSE;
         for(guint j=0;j<pins->len;j++) {
            const MapWeatherPin *other=&g_array_index(pins,MapWeatherPin,j);
            if(fabs(other->x-x)<spacing && fabs(other->y-y)<spacing) {
               blocked=TRUE;break;
            }
         }
         if(blocked)continue;
         MapWeatherPin pin={i,x,y};
         g_array_append_val(pins,pin);
      }
   }
   return pins;
}
static void map_weather_cloud(cairo_t *cr) {
   cairo_new_path(cr);
   cairo_arc(cr,-5.,1.,3.6,M_PI*.5,M_PI*1.5);
   cairo_arc(cr,-1.8,-2.,4.,M_PI,2.*M_PI);
   cairo_arc(cr,4.,0.,3.7,M_PI*1.5,M_PI*2.5);
   cairo_close_path(cr);
   cairo_set_source_rgba(cr,.87,.92,.97,1.);
   cairo_fill(cr);
   cairo_set_source_rgba(cr,.27,.40,.53,.92);
   cairo_set_line_width(cr,.8);
   cairo_new_path(cr);
   cairo_move_to(cr,-6.,4.);
   cairo_line_to(cr,6.,4.);
   cairo_stroke(cr);
}
static void map_weather_sun(cairo_t *cr,double cx,double cy) {
   cairo_set_source_rgb(cr,1.,.82,.25);
   cairo_new_path(cr);
   cairo_arc(cr,cx,cy,3.2,0.,2.*M_PI);
   cairo_fill(cr);
   cairo_set_line_width(cr,1.3);
   for(int j=0;j<8;j++) {
      const double a=j*M_PI/4.;
      cairo_move_to(cr,cx+5.*cos(a),cy+5.*sin(a));
      cairo_line_to(cr,cx+7.*cos(a),cy+7.*sin(a));
   }
   cairo_stroke(cr);
}
static void map_weather_symbol(cairo_t *cr,double x,double y,
                               rr_map_metar_weather_t weather,double scale) {
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,scale,scale);
   cairo_set_source_rgba(cr,.06,.12,.19,.88);
   cairo_new_path(cr);
   cairo_arc(cr,0.,0.,12.5,0.,2.*M_PI);
   cairo_fill(cr);
   cairo_set_line_width(cr,1.);
   cairo_set_source_rgba(cr,.44,.64,.75,.72);
   cairo_new_path(cr);
   cairo_arc(cr,0.,0.,12.1,0.,2.*M_PI);
   cairo_stroke(cr);
   if(weather==RR_MAP_METAR_WEATHER_CLEAR)map_weather_sun(cr,0.,0.);
   else if(weather==RR_MAP_METAR_WEATHER_FOG) {
      cairo_set_line_width(cr,1.9);
      cairo_set_source_rgba(cr,.80,.90,.95,.96);
      for(int j=-1;j<=1;j++) {
         cairo_new_path(cr);
         cairo_move_to(cr,-7.,j*4.);
         cairo_curve_to(cr,-3.,j*4.-1.8,2.,j*4.+1.8,7.,j*4.);
         cairo_stroke(cr);
      }
   } else {
      if(weather==RR_MAP_METAR_WEATHER_PARTLY_CLOUDY)
         map_weather_sun(cr,-4.5,-4.);
      map_weather_cloud(cr);
      if(weather==RR_MAP_METAR_WEATHER_RAIN) {
         cairo_set_source_rgb(cr,.28,.71,1.);
         cairo_set_line_width(cr,1.8);
         for(int j=-1;j<=1;j++) {
            cairo_move_to(cr,j*5.-1.,6.);
            cairo_line_to(cr,j*5.-3.,9.);
         }
         cairo_stroke(cr);
      } else if(weather==RR_MAP_METAR_WEATHER_SNOW) {
         cairo_set_source_rgb(cr,.76,.93,1.);
         cairo_set_line_width(cr,1.);
         for(int j=-1;j<=1;j++) {
            const double cx=j*5.,cy=8.;
            cairo_move_to(cr,cx-2.,cy);cairo_line_to(cr,cx+2.,cy);
            cairo_move_to(cr,cx,cy-2.);cairo_line_to(cr,cx,cy+2.);
            cairo_move_to(cr,cx-1.5,cy-1.5);cairo_line_to(cr,cx+1.5,cy+1.5);
         }
         cairo_stroke(cr);
      } else if(weather==RR_MAP_METAR_WEATHER_THUNDER) {
         cairo_set_source_rgb(cr,1.,.80,.20);
         cairo_new_path(cr);
         cairo_move_to(cr,1.,4.);
         cairo_line_to(cr,-3.,9.);
         cairo_line_to(cr,1.,9.);
         cairo_line_to(cr,-1.,12.);
         cairo_line_to(cr,6.,7.);
         cairo_line_to(cr,2.,7.);
         cairo_close_path(cr);
         cairo_fill(cr);
      }
   }
   cairo_restore(cr);
}
static void map_weather_icons_draw(MapView *v,cairo_t *cr,int w,int h) {
   GArray *pins=map_weather_pins(v,w,h);
   cairo_save(cr);
   for(guint i=0;i<pins->len;i++) {
      const MapWeatherPin *pin=&g_array_index(pins,MapWeatherPin,i);
      const rr_map_metar_station_t *station=&g_array_index(
         v->metar_snapshot->stations,rr_map_metar_station_t,pin->index);
      map_weather_symbol(cr,pin->x,pin->y,station->weather,
                         CLAMP((.68+.12*(v->zoom-1.))*
                            map_marker_draw_scale(v),.3,1.4));
   }
   cairo_restore(cr);
   g_array_unref(pins);
}
static gboolean map_weather_icons_hit(MapView *v,GtkWidget *widget,
                                       double px,double py,
                                       rr_map_metar_station_t *out) {
   if(!v->layer_visible[MAP_WEATHER_ICONS] || !v->metar_snapshot)return FALSE;
   GArray *pins=map_weather_pins(v,gtk_widget_get_allocated_width(widget),
                                 gtk_widget_get_allocated_height(widget));
   gboolean found=FALSE;
   for(guint i=0;i<pins->len;i++) {
      const MapWeatherPin *pin=&g_array_index(pins,MapWeatherPin,i);
      if(hypot(pin->x-px,pin->y-py)<=14.) {
         *out=g_array_index(v->metar_snapshot->stations,
                            rr_map_metar_station_t,pin->index);
         found=TRUE;
         break;
      }
   }
   g_array_unref(pins);
   return found;
}
static gchar *map_marker_details_with_receiver(MapView *v,const char *text,
                                                double lat,double lon,
                                                const char *source);
static gboolean map_weather_icons_tooltip(GtkWidget *widget,gint px,gint py,
                                         gboolean keyboard,GtkTooltip *tip,
                                         gpointer unused) {
   (void)unused;
   if(keyboard)return FALSE;
   rr_map_metar_station_t station={0};
   if(!map_weather_icons_hit(&map_view,widget,px,py,&station))return FALSE;
   gchar *label=g_strdup_printf("%s — %s%s%s",
      station.icao,map_weather_name(station.weather),
      station.weather_code[0]?" · ":"",
      station.weather_code[0]?station.weather_code:"");
   gchar *details=map_marker_details_with_receiver(&map_view,label,
                                station.latitude,station.longitude,NULL);
   gtk_tooltip_set_text(tip,details);
   g_free(details);g_free(label);
   return TRUE;
}
static void map_marker_details_menu_activate(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *text=g_object_get_data(G_OBJECT(item),"marker-details");
   if(!text)return;
   GtkWidget *parent=map_view.page?
      gtk_widget_get_toplevel(map_view.page):NULL;
   GtkWidget *dialog=gtk_message_dialog_new(
      GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_INFO,GTK_BUTTONS_CLOSE,"%s",text);
   gtk_window_set_title(GTK_WINDOW(dialog),"Marker Details");
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}
static void map_marker_details_menu_add(GtkWidget *menu,const char *text,
                                         double lat,double lon,
                                         const char *source) {
   gchar *details=map_marker_details_with_receiver(&map_view,text,lat,lon,source);
   GtkWidget *item=gtk_menu_item_new_with_label("Details…");
   g_object_set_data_full(G_OBJECT(item),"marker-details",details,g_free);
   g_signal_connect(item,"activate",
                    G_CALLBACK(map_marker_details_menu_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
}
/* Context Details should include the same previously queried callbook
 * summary that a map hover shows, without requesting QRZ again. */
static void map_marker_details_menu_add_callbook(GtkWidget *menu,
          const char *text,double lat,double lon,const char *source,
          const char *call) {
   gchar *base=map_marker_details_with_receiver(&map_view,text,lat,lon,source);
   gchar *cached=rrclient_callsign_cached_details(call);
   gchar *details=cached?
       g_strdup_printf("%s\n\nCallsign lookup (cached):\n%s",base,cached):
       g_strdup(base);
   GtkWidget *item=gtk_menu_item_new_with_label("Details…");
   g_object_set_data_full(G_OBJECT(item),"marker-details",details,g_free);
   g_signal_connect(item,"activate",
                    G_CALLBACK(map_marker_details_menu_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(cached);g_free(base);
}
static gboolean map_weather_icons_context(GtkWidget *widget,
                                           GdkEventButton *event,gpointer unused) {
   (void)unused;
   if(event->button!=GDK_BUTTON_SECONDARY)return FALSE;
   rr_map_metar_station_t station={0};
   if(!map_weather_icons_hit(&map_view,widget,event->x,event->y,&station))
      return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *detail=g_strdup_printf("METAR %s: %s",station.icao,
                                map_weather_name(station.weather));
   map_marker_details_menu_add(menu,detail,station.latitude,station.longitude,NULL);
   g_free(detail);
   gchar *heading=g_strdup_printf("%s — %s",station.icao,
                                   map_weather_name(station.weather));
   GtkWidget *label=gtk_menu_item_new_with_label(heading);
   gtk_widget_set_sensitive(label,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
   g_free(heading);
   if(station.weather_code[0]) {
      gchar *code=g_strdup_printf("METAR weather: %s",station.weather_code);
      label=gtk_menu_item_new_with_label(code);
      gtk_widget_set_sensitive(label,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
      g_free(code);
   }
   if(station.has_temperature) {
      gchar *temp=g_strdup_printf("Air: %.1f °C (%.1f °F)",
                    station.temperature_c,station.temperature_c*1.8+32.);
      label=gtk_menu_item_new_with_label(temp);
      gtk_widget_set_sensitive(label,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
      g_free(temp);
   }
   if(station.observed_at) {
      GDateTime *dt=g_date_time_new_from_unix_utc(station.observed_at);
      if(dt) {
         gchar *stamp=g_date_time_format(dt,"%Y-%m-%d %H:%M UTC");
         label=gtk_menu_item_new_with_label(stamp);
         gtk_widget_set_sensitive(label,FALSE);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
         g_free(stamp);
         g_date_time_unref(dt);
      }
   }
   g_signal_connect_swapped(menu,"selection-done",
                            G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}

/* Live ISS-only overlay. This does NOT claim to provide multi-satellite SGP4
 * orbit prediction. Observed timestamp is checked before display. */


/* CelesTrak OMM/CSV (CCSDS GP fields). Mean elements are NOT propagated as
 * two-body orbits. A native SGP4 consumer will use the validated records. */
typedef struct {
   char description[112],mode[28],status[24];
   double uplink_hz,downlink_hz;
} MapSatnogsTransmitter;
typedef struct {
   guint64 norad_id; /* supports 6+ digit catalog IDs */
   char name[128], epoch[64];
   double mean_motion, eccentricity, inclination, raan, arg_perigee;
   double mean_anomaly, bstar, mean_motion_dot, mean_motion_ddot;
   gint64 epoch_unix;
   double epoch_seconds;
   sgp4_state_t orbit;
   gboolean orbit_ready;
} MapOmmElement;
static const char *const map_tle_groups[MAP_SAT_GROUP_COUNT]={
   "amateur","stations","weather","science"};
static gchar *map_tle_path(guint group) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
       group==0?"celestrak-amateur.tle":group==1?"celestrak-stations.tle":
       group==2?"celestrak-weather.tle":"celestrak-science.tle",NULL);
}
static gchar *map_omm_path(guint group) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
       group==0?"celestrak-amateur.omm.csv":
       group==1?"celestrak-stations.omm.csv":
       group==2?"celestrak-weather.omm.csv":"celestrak-science.omm.csv",NULL);
}
static gboolean map_tle_valid_line(const char *line,char kind) {
   if(!line || strlen(line)!=69 || line[0]!=kind || line[1]!=' ')return FALSE;
   guint checksum=0;
   for(guint i=0;i<68;i++) {
      if(g_ascii_isdigit(line[i]))checksum+=line[i]-'0';
      else if(line[i]=='-')checksum++;
   }
   return g_ascii_isdigit(line[68]) &&
      checksum%10==(guint)(line[68]-'0');
}
static guint map_tle_validate(const char *body,gsize len) {
   if(!body || len<138 || len>1024*1024 ||
      !g_utf8_validate(body,len,NULL))return 0;
   gchar **lines=g_strsplit(body,"\n",-1);
   guint count=0;
   for(guint i=0;lines[i] && lines[i+1];i++) {
      g_strchomp(lines[i]);
      if(!map_tle_valid_line(lines[i],'1'))continue;
      g_strchomp(lines[i+1]);
      if(!map_tle_valid_line(lines[i+1],'2'))continue;
      if(strncmp(lines[i]+2,lines[i+1]+2,5))continue;
      count++;i++;
   }
   g_strfreev(lines);
   return count;
}
/* Strict RFC4180-like single-row parser: comma in names and "" escaping.
 * CelesTrak CSV fields are one record per line. Reject broken quoting. */
static GPtrArray *map_omm_csv_row(const char *line) {
   if(!line || strlen(line)>4096)return NULL;
   GPtrArray *fields=g_ptr_array_new_with_free_func(g_free);
   GString *field=g_string_new(NULL);
   gboolean quoted=FALSE,closed=FALSE,started=FALSE,valid=TRUE;
   for(const char *p=line; ;p++) {
      const char c=*p;
      if(!c || (c=='\r' && !p[1])) {
         if(quoted)valid=FALSE;
         if(valid)g_ptr_array_add(fields,g_string_free(field,FALSE));
         else g_string_free(field,TRUE);
         field=NULL;
         break;
      }
      if(c=='"') {
         if(quoted && p[1]=='"') {g_string_append_c(field,'"');p++;continue;}
         if(quoted) {quoted=FALSE;closed=TRUE;continue;}
         if(!started) {quoted=TRUE;started=TRUE;continue;}
         valid=FALSE;break;
      }
      if(c==',' && !quoted) {
         g_ptr_array_add(fields,g_string_free(field,FALSE));
         field=g_string_new(NULL);
         quoted=closed=started=FALSE;
         if(fields->len>64){valid=FALSE;break;}
         continue;
      }
      if(closed || c=='\n' || c=='\r'){valid=FALSE;break;}
      g_string_append_c(field,c);started=TRUE;
   }
   if(!valid){if(field)g_string_free(field,TRUE);g_ptr_array_unref(fields);return NULL;}
   return fields;
}
static gint map_omm_column(GPtrArray *columns,const char *name) {
   for(guint i=0;i<columns->len;i++)
      if(!g_strcmp0(g_ptr_array_index(columns,i),name))return (gint)i;
   return -1;
}
static gboolean map_omm_double(GPtrArray *fields,gint index,double *out) {
   if(index<0 || (guint)index>=fields->len)return FALSE;
   const char *value=g_ptr_array_index(fields,index);
   if(!value || !*value)return FALSE;
   gchar *end=NULL;
   const double d=g_ascii_strtod(value,&end);
   if(end==value || *end || !isfinite(d))return FALSE;
   *out=d;return TRUE;
}
static GArray *map_omm_parse(const char *data,gsize len) {
   if(!data || len<80 || len>2*1024*1024 ||
      !g_utf8_validate(data,len,NULL))return NULL;
   gchar **lines=g_strsplit(data,"\n",-1);
   GPtrArray *header=map_omm_csv_row(lines[0]);
   if(!header){g_strfreev(lines);return NULL;}
   const char *const names[]={"NORAD_CAT_ID","OBJECT_NAME","EPOCH",
       "MEAN_MOTION","ECCENTRICITY","INCLINATION","RA_OF_ASC_NODE",
       "ARG_OF_PERICENTER","MEAN_ANOMALY","BSTAR",
       "MEAN_MOTION_DOT","MEAN_MOTION_DDOT"};
   gint col[G_N_ELEMENTS(names)];
   gboolean valid=TRUE;
   for(guint i=0;i<G_N_ELEMENTS(names);i++) {
      col[i]=map_omm_column(header,names[i]);
      /* BSTAR and derivatives may legitimately be absent in GP records. */
      if(i<9 && col[i]<0)valid=FALSE;
   }
   GArray *elements=valid?g_array_new(FALSE,FALSE,sizeof(MapOmmElement)):NULL;
   for(guint i=1;elements && lines[i];i++) {
      if(!lines[i][0] || !strcmp(lines[i],"\r"))continue;
      if(elements->len>=20000){valid=FALSE;break;}
      GPtrArray *fields=map_omm_csv_row(lines[i]);
      if(!fields){valid=FALSE;break;}
      MapOmmElement e={0};
      const char *id=(guint)col[0]<fields->len?
         g_ptr_array_index(fields,col[0]):"";
      gchar *end=NULL;
      e.norad_id=g_ascii_strtoull(id,&end,10);
      const char *epoch=(guint)col[2]<fields->len?
         g_ptr_array_index(fields,col[2]):"";
      const char *name=(guint)col[1]<fields->len?
         g_ptr_array_index(fields,col[1]):"";
      /* CelesTrak GP timestamps are UTC without an explicit suffix. */
      GTimeZone *utc=g_time_zone_new_utc();
      GDateTime *date=g_date_time_new_from_iso8601(epoch,utc);
      g_time_zone_unref(utc);
      gboolean row_ok=id && *id && end && !*end &&
         e.norad_id>0 && e.norad_id<=999999999u &&
         name && *name && epoch && *epoch && date &&
         map_omm_double(fields,col[3],&e.mean_motion) &&
         map_omm_double(fields,col[4],&e.eccentricity) &&
         map_omm_double(fields,col[5],&e.inclination) &&
         map_omm_double(fields,col[6],&e.raan) &&
         map_omm_double(fields,col[7],&e.arg_perigee) &&
         map_omm_double(fields,col[8],&e.mean_anomaly);
      if(row_ok) {
         e.epoch_unix=g_date_time_to_unix(date);
         e.epoch_seconds=(double)e.epoch_unix+
            g_date_time_get_microsecond(date)/1000000.;
         row_ok=e.mean_motion>0. && e.mean_motion<20. &&
            e.eccentricity>=0. && e.eccentricity<1. &&
            e.inclination>=0. && e.inclination<=180. &&
            e.raan>=0. && e.raan<360. &&
            e.arg_perigee>=0. && e.arg_perigee<360. &&
            e.mean_anomaly>=0. && e.mean_anomaly<360.;
      }
      if(date)g_date_time_unref(date);
      if(row_ok) {
         /* The optional fields are required by SGP4 when present. */
         if(col[9]>=0 && !map_omm_double(fields,col[9],&e.bstar))
            row_ok=FALSE;
         if(col[10]>=0 && !map_omm_double(fields,col[10],&e.mean_motion_dot))
            row_ok=FALSE;
         if(col[11]>=0 && !map_omm_double(fields,col[11],&e.mean_motion_ddot))
            row_ok=FALSE;
      }
      if(row_ok) {
         /* OMM GP columns are degrees and revolutions/day, while SGP4
          * requires radians and radians/minute. Do not approximate Kepler. */
         sgp4_elements_t orbit={
            .epoch_jd=sgp4_unix_to_jd(e.epoch_seconds),
            .bstar=e.bstar,
            .inclination=sgp4_deg_to_rad(e.inclination),
            .raan=sgp4_deg_to_rad(e.raan),
            .eccentricity=e.eccentricity,
            .arg_perigee=sgp4_deg_to_rad(e.arg_perigee),
            .mean_anomaly=sgp4_deg_to_rad(e.mean_anomaly),
            .mean_motion=e.mean_motion*SGP4_TWO_PI/1440.
         };
         e.orbit_ready=sgp4_init(&e.orbit,&orbit)==SGP4_SUCCESS;
         g_strlcpy(e.name,name,sizeof(e.name));
         g_strlcpy(e.epoch,epoch,sizeof(e.epoch));
         g_array_append_val(elements,e);
      } else valid=FALSE;
      g_ptr_array_unref(fields);
      if(!valid)break; /* Never replace good catalog with a partial response. */
   }
   g_ptr_array_unref(header);
   g_strfreev(lines);
   if(!valid || !elements || elements->len==0) {
      if(elements)g_array_unref(elements);
      return NULL;
   }
   return elements;
}
static void map_tle_status_update(MapView *v) {
   if(!v->tle_status)return;
   const gint64 now=(gint64)time(NULL);
   GString *message=g_string_new("CelesTrak GP OMM/CSV catalogs (native SGP4):");
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      const char *status=v->omm_updated[group]?
         (now-v->omm_updated[group]>7*86400?"old cache":"cached"):"pending";
      guint usable=0;
      GArray *catalog=v->omm_elements[group];
      if(catalog)for(guint i=0;i<catalog->len;i++) {
         const MapOmmElement *e=&g_array_index(catalog,MapOmmElement,i);
         if(e->orbit_ready && llabs(now-e->epoch_unix)<=7*86400)usable++;
      }
      g_string_append_printf(message,
         "\n%s: %u objects · %u usable epochs (%s)",
         map_tle_groups[group],v->omm_count[group],usable,status);
   }
   gtk_label_set_text(GTK_LABEL(v->tle_status),message->str);
   g_string_free(message,TRUE);
}
static void map_omm_accept(MapView *v,guint group,const char *body,
                           gsize len,gint64 timestamp,gboolean save) {
   GArray *elements=map_omm_parse(body,len);
   if(!elements)return; /* Keep existing catalog on malformed HTTP response. */
   if(save) {
      gchar *path=map_omm_path(group);
      gchar *dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,body,len,
             G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   if(v->omm_elements[group])g_array_unref(v->omm_elements[group]);
   v->omm_elements[group]=elements;
   v->omm_count[group]=elements->len;
   v->omm_updated[group]=timestamp;
   map_tle_status_update(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_omm_load_cache(MapView *v,guint group) {
   gchar *path=map_omm_path(group),*body=NULL;
   gsize len=0;
   GStatBuf statbuf={0};
   if(!g_stat(path,&statbuf) && statbuf.st_size>=80 &&
      statbuf.st_size<=2*1024*1024 &&
      g_file_get_contents(path,&body,&len,NULL))
      map_omm_accept(v,group,body,len,statbuf.st_mtime,FALSE);
   g_free(body);g_free(path);
}
/* Retain offline compatibility with the former .tle caches. */
static void map_tle_load_cache(MapView *v,guint group) {
   gchar *path=map_tle_path(group),*body=NULL;
   gsize len=0;
   GStatBuf statbuf={0};
   if(!g_stat(path,&statbuf) && statbuf.st_size>=138 &&
      statbuf.st_size<=1024*1024 &&
      g_file_get_contents(path,&body,&len,NULL)) {
      v->tle_count[group]=map_tle_validate(body,len);
      v->tle_updated[group]=statbuf.st_mtime;
   }
   g_free(body);g_free(path);
   map_tle_status_update(v);
}
static void map_omm_received(GObject *source,GAsyncResult *result,gpointer data) {
   const guint group=GPOINTER_TO_UINT(data)-1u;
   MapView *v=&map_view;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   const gboolean ok=g_subprocess_communicate_utf8_finish(
      G_SUBPROCESS(source),result,&body,&errors,&error);
   v->tle_fetching[group]=FALSE;
   if(!v->tle_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) && body)
      map_omm_accept(v,group,body,strlen(body),(gint64)time(NULL),TRUE);
   if(!ok || !g_subprocess_get_successful(G_SUBPROCESS(source)))
      g_debug("map: CelesTrak OMM %s unavailable: %s",map_tle_groups[group],
              error?error->message:errors?errors:"HTTP failure");
   g_free(body);g_free(errors);g_clear_error(&error);
}
static gboolean map_tle_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   map_tle_status_update(v);
   if(v->tle_stopping || !v->layer_visible[MAP_SATELLITES] ||
      !g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   for(guint group=0;group<G_N_ELEMENTS(map_tle_groups);group++) {
      if(v->tle_fetching[group] ||
         (v->tle_attempt[group] && now-v->tle_attempt[group]<12*3600) ||
         (v->omm_updated[group] && now-v->omm_updated[group]<12*3600))
         continue;
      gchar *url=g_strdup_printf(
         "https://celestrak.org/NORAD/elements/gp.php?GROUP=%s&FORMAT=csv",
         map_tle_groups[group]);
      const char *const args[]={"curl","--fail","--silent","--show-error",
         "--location","--proto","=https","--proto-redir","=https",
         "--max-time","25","--max-filesize","2097152",url,NULL};
      GError *error=NULL;
      GSubprocess *proc=g_subprocess_newv(args,
         G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
      v->tle_attempt[group]=now;
      if(proc) {
         v->tle_fetching[group]=TRUE;
         g_subprocess_communicate_utf8_async(proc,NULL,NULL,
             map_omm_received,GUINT_TO_POINTER(group+1));
         g_object_unref(proc);
      }
      g_clear_error(&error);
      g_free(url);
   }
   return G_SOURCE_CONTINUE;
}

static gboolean map_iss_number(const char *json,const char *key,double *out) {
   gchar *pattern=g_strdup_printf("\\\"%s\\\"\\s*:\\s*(-?[0-9]+(?:\\.[0-9]+)?)",key);
   GRegex *regex=g_regex_new(pattern,0,0,NULL);
   g_free(pattern);
   if(!regex)return FALSE;
   GMatchInfo *match=NULL;
   gboolean found=g_regex_match(regex,json,0,&match);
   if(found) {
      gchar *number=g_match_info_fetch(match,1);
      gchar *end=NULL;
      double value=g_ascii_strtod(number,&end);
      found=end!=number && !*end && isfinite(value);
      if(found)*out=value;
      g_free(number);
   }
   if(match)g_match_info_free(match);
   g_regex_unref(regex);
   return found;
}
static void map_iss_received(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)unused;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   const gboolean ok=g_subprocess_communicate_utf8_finish(
      G_SUBPROCESS(source),result,&body,&errors,&error);
   MapView *v=&map_view;
   v->iss_fetching=FALSE;
   if(!v->iss_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) &&
      body && strlen(body)<8192) {
      double lat,lon,alt,stamp;
      if(map_iss_number(body,"latitude",&lat) &&
         map_iss_number(body,"longitude",&lon) &&
         map_iss_number(body,"altitude",&alt) &&
         map_iss_number(body,"timestamp",&stamp) &&
         lat>=-90. && lat<=90. && lon>=-180. && lon<=180. &&
         alt>=100. && alt<=2000. &&
         fabs((double)time(NULL)-stamp)<=300.) {
         v->iss_lat=lat;v->iss_lon=lon;v->iss_alt_km=alt;
         v->iss_updated=(gint64)stamp;
         if(v->canvas)gtk_widget_queue_draw(v->canvas);
      }
   }
   g_free(body);g_free(errors);g_clear_error(&error);
}
static void map_iss_status_update(MapView *v) {
   if(!v->iss_status)return;
   const gint64 age=v->iss_updated?
      (gint64)time(NULL)-v->iss_updated:INT64_MAX;
   gchar *message=age<=180?
      g_strdup_printf("ISS: %lld seconds old · %.0f km altitude",
         (long long)MAX((gint64)0,age),v->iss_alt_km):
      g_strdup("ISS: awaiting fresh position (stale data hidden)");
   gtk_label_set_text(GTK_LABEL(v->iss_status),message);
   g_free(message);
}
static gboolean map_iss_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   map_iss_status_update(v);
   if(v->canvas && v->layer_visible[MAP_SATELLITES])
      gtk_widget_queue_draw(v->canvas);
   if(v->iss_stopping || v->iss_fetching ||
      !v->layer_visible[MAP_SATELLITES] || v->satellite_selected!=25544)
      return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   if(v->iss_attempt && now-v->iss_attempt<
      (gint64)v->layer_refresh_min[MAP_SATELLITES]*60)
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","15","--max-filesize","8192",
      "https://api.wheretheiss.at/v1/satellites/25544",NULL};
   GError *error=NULL;
   GSubprocess *proc=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->iss_attempt=now;
   if(proc) {
      v->iss_fetching=TRUE;
      g_subprocess_communicate_utf8_async(proc,NULL,NULL,map_iss_received,NULL);
      g_object_unref(proc);
   }
   g_clear_error(&error);
   return G_SOURCE_CONTINUE;
}

/* SGP4 positions are produced in TEME. Convert via sidereal Earth rotation
 * into ECEF, then geodetic WGS84; reject stale epochs and failed orbits. */
static gboolean map_sgp4_position(const MapOmmElement *sat,double unix_time,
                                  double *lat,double *lon,double *alt) {
   if(!sat || !sat->orbit_ready ||
      fabs(unix_time-sat->epoch_seconds)>7.*86400.)return FALSE;
   sgp4_result_t state={0};
   if(sgp4_propagate(&sat->orbit,
       (unix_time-sat->epoch_seconds)/60.,&state)!=SGP4_SUCCESS)return FALSE;
   sgp4_vec3_t teme={state.r[0],state.r[1],state.r[2]},ecef={0};
   const double jd=sgp4_unix_to_jd(unix_time);
   sgp4_eci_to_ecef(&teme,sgp4_gstime(jd),&ecef);
   sgp4_geodetic_t geo={0};
   sgp4_ecef_to_geodetic(&ecef,&geo);
   if(!isfinite(geo.lat_rad) || !isfinite(geo.lon_rad) ||
      !isfinite(geo.alt_km) || geo.alt_km<100. ||
      geo.alt_km>100000.)return FALSE;
   if(lat)*lat=sgp4_rad_to_deg(geo.lat_rad);
   if(lon)*lon=remainder(sgp4_rad_to_deg(geo.lon_rad),360.);
   if(alt)*alt=geo.alt_km;
   return TRUE;
}
static const MapOmmElement *map_sgp4_find(MapView *v,guint64 norad_id) {
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      GArray *catalog=v->omm_elements[group];
      if(!catalog)continue;
      for(guint i=0;i<catalog->len;i++) {
         const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
         if(sat->norad_id==norad_id)return sat;
      }
   }
   return NULL;
}

static void map_satellite_icon(cairo_t *cr,double x,double y,
                               double scale,gboolean focused);
static void map_iss_draw(MapView *v,cairo_t *cr,int w,int h) {
   if(!v->iss_updated || (gint64)time(NULL)-v->iss_updated>180)return;
   const double earth=6371.0088;
   const double radius=acos(earth/(earth+v->iss_alt_km));
   const double lat0=v->iss_lat*M_PI/180.;
   const double lon0=v->iss_lon*M_PI/180.;
   const double period=w*v->zoom;
   double px,py;
   project(v,v->iss_lon,v->iss_lat,w,h,&px,&py);
   if(period>0.)px+=round((w*.5-px)/period)*period;
   cairo_save(cr);
   /* Unwrap the footprint just like the propagated satellite ring. */
   if(period>0.)for(int tile=-2;tile<=2;tile++) {
      gboolean started=FALSE;
      double last_x=0.;
      cairo_set_source_rgba(cr,.98,.67,.24,.88);
      cairo_set_line_width(cr,1.5);
      for(int i=0;i<=180;i++) {
         const double theta=2.*M_PI*i/180.;
         const double lat=asin(sin(lat0)*cos(radius)+
                        cos(lat0)*sin(radius)*cos(theta));
         const double lon=lon0+atan2(sin(theta)*sin(radius)*cos(lat0),
                            cos(radius)-sin(lat0)*sin(lat));
         double x,y;
         project(v,remainder(lon*180./M_PI,360.),lat*180./M_PI,w,h,&x,&y);
         x+=round(((started?last_x:w*.5)-x)/period)*period;
         last_x=x;
         x+=tile*period;
         if(!started) {
            cairo_new_path(cr);cairo_move_to(cr,x,y);
            started=TRUE;
         } else cairo_line_to(cr,x,y);
      }
      if(started)cairo_stroke(cr);
   }
   map_satellite_icon(cr,px,py,MAX(.7,map_marker_draw_scale(v)),TRUE);
   cairo_set_source_rgba(cr,.99,.98,.88,1.);
   cairo_set_font_size(cr,map_label_font(v,11.));
   cairo_move_to(cr,px+9.,py-7.);
   cairo_show_text(cr,"ISS");
   cairo_restore(cr);
}



static gboolean map_follow_position(MapView *v,double *lat,double *lon);
static gboolean map_sgp4_look(const MapOmmElement *sat,double when,
                             double observer_lat,double observer_lon,
                             sgp4_look_angles_t *angles) {
   if(!sat || !sat->orbit_ready ||
      fabs(when-sat->epoch_seconds)>7.*86400.)return FALSE;
   sgp4_result_t result={0};
   if(sgp4_propagate(&sat->orbit,
        (when-sat->epoch_seconds)/60.,&result)!=SGP4_SUCCESS)return FALSE;
   sgp4_vec3_t teme={result.r[0],result.r[1],result.r[2]},ecef={0};
   sgp4_eci_to_ecef(&teme,sgp4_gstime(sgp4_unix_to_jd(when)),&ecef);
   sgp4_geodetic_t observer={
      .lat_rad=sgp4_deg_to_rad(observer_lat),
      .lon_rad=sgp4_deg_to_rad(observer_lon),.alt_km=0.
   };
   sgp4_look_angles(&ecef,&observer,angles);
   return isfinite(angles->elevation_rad) &&
      isfinite(angles->azimuth_rad) && isfinite(angles->range_km);
}
/* Refine a zero-elevation transition by bisection (coarse search: 2 min). */
static double map_sgp4_horizon_cross(const MapOmmElement *sat,
                    double observer_lat,double observer_lon,
                    double low,double high,gboolean rising) {
   for(guint i=0;i<12;i++) {
      const double mid=(low+high)*.5;
      sgp4_look_angles_t angle={0};
      if(!map_sgp4_look(sat,mid,observer_lat,observer_lon,&angle))
         return high;
      if((angle.elevation_rad>=0.)==rising)high=mid;
      else low=mid;
   }
   return high;
}
static gchar *map_sgp4_pass_summary(MapView *v) {
   const MapOmmElement *sat=map_sgp4_find(v,v->satellite_selected);
   if(!sat)return g_strdup("No cached orbit for selected NORAD number.");
   const double now=(double)time(NULL);
   if(fabs(now-sat->epoch_seconds)>7.*86400.)
      return g_strdup("Satellite elements are older than 7 days; prediction hidden.");
   double observer_lat,observer_lon;
   if(!map_follow_position(v,&observer_lat,&observer_lon))
      return g_strdup("Select a connected, located rig/SDR for pass predictions.");
   sgp4_look_angles_t current={0};
   if(!map_sgp4_look(sat,now,observer_lat,observer_lon,&current))
      return g_strdup("SGP4 could not compute current look angles.");
   const gboolean above=current.elevation_rad>=0.;
   double next_aos=above?now:-1.,next_los=-1.;
   double previous=now,previous_elevation=current.elevation_rad;
   /* Search up to 24h ahead, then refine the first AOS and LOS.
    * This bounds work and reports no pass instead of inventing one. */
   for(double t=now+120.;t<=now+86400.;t+=120.) {
      sgp4_look_angles_t angles={0};
      if(!map_sgp4_look(sat,t,observer_lat,observer_lon,&angles))break;
      if(next_aos<0. && previous_elevation<0. && angles.elevation_rad>=0.)
         next_aos=map_sgp4_horizon_cross(sat,observer_lat,observer_lon,
                                         previous,t,TRUE);
      else if(next_aos>=0. && previous_elevation>=0. &&
              angles.elevation_rad<0.) {
         next_los=map_sgp4_horizon_cross(sat,observer_lat,observer_lon,
                                         previous,t,FALSE);
         break;
      }
      previous=t;previous_elevation=angles.elevation_rad;
   }
   if(next_aos<0.)return g_strdup_printf(
      "%s: no pass above 0° within 24h from selected receiver.",sat->name);
   GDateTime *a=g_date_time_new_from_unix_utc((gint64)next_aos);
   GDateTime *l=next_los>=0.?
      g_date_time_new_from_unix_utc((gint64)next_los):NULL;
   gchar *a_text=a?g_date_time_format(a,"%b %d %H:%M UTC"):g_strdup("?");
   gchar *l_text=l?g_date_time_format(l,"%b %d %H:%M UTC"):g_strdup("not within 24h");
   gchar *summary=above?
      g_strdup_printf("%s: visible now (az %.0f°, el %.0f°). LOS %s",
         sat->name,sgp4_rad_to_deg(current.azimuth_rad),
         sgp4_rad_to_deg(current.elevation_rad),l_text):
      g_strdup_printf("%s: AOS %s; LOS %s (0° horizon)",
         sat->name,a_text,l_text);
   g_free(a_text);g_free(l_text);
   if(a)g_date_time_unref(a);
   if(l)g_date_time_unref(l);
   return summary;
}
static gboolean map_sgp4_pass_refresh(gpointer user) {
   MapView *v=user;
   if(v->satellite_pass_status) {
      gchar *summary=map_sgp4_pass_summary(v);
      gtk_label_set_text(GTK_LABEL(v->satellite_pass_status),summary);
      g_free(summary);
   }
   return G_SOURCE_CONTINUE;
}

/* Follow multiple satellites; alerts are tied to a stable NORAD ID, not
 * the currently highlighted map satellite or a remote-control VFO.
 * Only client-side notifications; no CAT/PTT side effects. */
typedef struct {
   guint64 norad;
   guint lead_min, min_elevation;
   gint64 last_fired_aos, next_aos, next_los, last_computed;
   double max_elevation, station_lat, station_lon;
} MapSatelliteAlert;
#define MAP_SAT_ALERT_LIMIT 16
static void map_sat_alerts_save(MapView *v) {
   GString *saved=g_string_new("");
   if(v->satellite_alerts)
      for(guint i=0;i<v->satellite_alerts->len;i++) {
         const MapSatelliteAlert *a=&g_array_index(v->satellite_alerts,
                                                   MapSatelliteAlert,i);
         g_string_append_printf(saved,"%"G_GUINT64_FORMAT",%u,%u,%"G_GINT64_FORMAT";",
             a->norad,a->lead_min,a->min_elevation,a->last_fired_aos);
      }
   rrclient_database_setting_set("map.satellite.pass_alerts",saved->str);
   g_string_free(saved,TRUE);
}
static void map_sat_alerts_load(MapView *v) {
   if(v->satellite_alerts)return;
   v->satellite_alerts=g_array_new(FALSE,FALSE,sizeof(MapSatelliteAlert));
   char *setting=rrclient_database_setting_get("map.satellite.pass_alerts");
   if(!setting)return;
   gchar **rows=g_strsplit(setting,";",MAP_SAT_ALERT_LIMIT+2);
   for(guint i=0;rows[i] && v->satellite_alerts->len<MAP_SAT_ALERT_LIMIT;i++) {
      guint64 norad=0;
      unsigned lead=0,min_el=0;
      gint64 fired=0;
      char suffix=0;
      if(sscanf(rows[i],"%"SCNu64",%u,%u,%"SCNd64"%c",
          &norad,&lead,&min_el,&fired,&suffix)!=4 ||
         !norad || norad>=1000000000ULL || lead>120 || min_el>60 ||
         fired<0)continue;
      gboolean duplicate=FALSE;
      for(guint j=0;j<v->satellite_alerts->len;j++)
         if(g_array_index(v->satellite_alerts,MapSatelliteAlert,j).norad==norad)
            duplicate=TRUE;
      if(duplicate)continue;
      MapSatelliteAlert a={.norad=norad,.lead_min=lead,
         .min_elevation=min_el,.last_fired_aos=fired};
      g_array_append_val(v->satellite_alerts,a);
   }
   g_strfreev(rows);g_free(setting);
}
/* Find the first complete future pass that satisfies the minimum
 * maximum-elevation threshold. Reject incomplete window predictions rather
 * than sending an alert for an unverified pass. */
static gboolean map_sat_alert_next_pass(const MapOmmElement *sat,
                      double observer_lat,double observer_lon,
                      guint minimum,gint64 now,
                      gint64 *aos,gint64 *los,double *maximum) {
   if(!sat || fabs((double)now-sat->epoch_seconds)>7.*86400.)
      return FALSE;
   sgp4_look_angles_t prev={0};
   if(!map_sgp4_look(sat,(double)now,observer_lat,observer_lon,&prev))
      return FALSE;
   gboolean in_pass=prev.elevation_rad>=0.;
   double start=0.,peak=in_pass?prev.elevation_rad:-M_PI_2;
   for(gint64 t=now+120;t<=now+24*3600;t+=120) {
      sgp4_look_angles_t look={0};
      if(!map_sgp4_look(sat,(double)t,observer_lat,observer_lon,&look))
         return FALSE;
      if(!in_pass && prev.elevation_rad<0. && look.elevation_rad>=0.) {
         start=map_sgp4_horizon_cross(sat,observer_lat,observer_lon,
                                     t-120,t,TRUE);
         in_pass=TRUE;peak=look.elevation_rad;
      }
      if(in_pass && look.elevation_rad>peak)peak=look.elevation_rad;
      if(in_pass && prev.elevation_rad>=0. && look.elevation_rad<0.) {
         const double end=map_sgp4_horizon_cross(sat,observer_lat,observer_lon,
                                                t-120,t,FALSE);
         if(start>0.) {
            /* Refine peak between coarse samples, especially fast LEO passes. */
            for(double tpeak=MAX(start,(double)t-180.);
                       tpeak<end;tpeak+=15.) {
               sgp4_look_angles_t fine={0};
               if(map_sgp4_look(sat,tpeak,observer_lat,observer_lon,&fine))
                  peak=MAX(peak,fine.elevation_rad);
            }
         }
         if(start>0. && sgp4_rad_to_deg(peak)+0.001>=minimum) {
            *aos=(gint64)start;*los=(gint64)end;
            *maximum=sgp4_rad_to_deg(peak);
            return TRUE;
         }
         start=0.;in_pass=FALSE;peak=-M_PI_2;
      }
      prev=look;
   }
   return FALSE;
}

/* String escaping is performed on UTF-8 bytes; Unicode is preserved as UTF-8,
 * and JSON controls/quotes/backslashes are always escaped. */
static gchar *map_sat_json_string(const char *input) {
   GString *out=g_string_new("\"");
   for(const unsigned char *p=(const unsigned char *)(input?input:"");*p;p++) {
      if(*p=='\"' || *p=='\\') {
         g_string_append_c(out,'\\');g_string_append_c(out,(char)*p);
      } else if(*p<32)g_string_append_printf(out,"\\u%04x",*p);
      else g_string_append_c(out,(char)*p);
   }
   g_string_append_c(out,'\"');
   return g_string_free(out,FALSE);
}
/* The predictor owns only the event, never the notification. Clients,
 * builtins and RustyScript can independently subscribe to the domain. */
static void map_sat_alert_publish(const MapOmmElement *sat,
                                  const MapSatelliteAlert *alert,
                                  MapView *v,double latitude,double longitude) {
   gchar *name=map_sat_json_string(sat?sat->name:"Satellite");
   gchar *observer=map_sat_json_string(v->follow_target[0]?
                                      v->follow_target:"auto");
   gchar *event_id=g_strdup_printf("%"G_GUINT64_FORMAT":%"G_GINT64_FORMAT,
                                  alert->norad,alert->next_aos);
   gchar *id=map_sat_json_string(event_id);
   gchar *json=g_strdup_printf(
      "{\"kind\":\"aos_warning\",\"source\":\"sgp4_omm\","
      "\"norad_id\":%"G_GUINT64_FORMAT",\"name\":%s,"
      "\"event_id\":%s,\"aos_unix\":%"G_GINT64_FORMAT","
      "\"los_unix\":%"G_GINT64_FORMAT","
      "\"lead_minutes\":%u,\"minimum_peak_elevation_deg\":%u,"
      "\"maximum_elevation_deg\":%.3f,"
      "\"observer_latitude\":%.7f,\"observer_longitude\":%.7f,"
      "\"observer\":%s}",
      alert->norad,name,id,alert->next_aos,alert->next_los,
      alert->lead_min,alert->min_elevation,alert->max_elevation,
      latitude,longitude,observer);
   event_emit(RRCLIENT_SATELLITE_PASS_ALERT_EVENT,NULL,json);
   g_free(json);g_free(id);g_free(event_id);
   g_free(observer);g_free(name);
}
static void map_sat_alerts_rebuild(MapView *v);
static gboolean map_sat_alerts_tick(gpointer user) {
   MapView *v=user;
   if(!v->satellite_alerts || !v->satellite_alerts->len)return G_SOURCE_CONTINUE;
   /* Notifications must work even with the satellite map layer hidden. */
   double lat,lon;
   if(!map_follow_position(v,&lat,&lon))return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   gboolean save=FALSE,updated=FALSE;
   for(guint i=0;i<v->satellite_alerts->len;i++) {
      MapSatelliteAlert *alert=&g_array_index(v->satellite_alerts,
                                              MapSatelliteAlert,i);
      const MapOmmElement *sat=map_sgp4_find(v,alert->norad);
      if(!sat)continue;
      if(!alert->last_computed || now-alert->last_computed>=300 ||
         (alert->next_los && now>=alert->next_los) ||
         fabs(alert->station_lat-lat)>.00001 ||
         fabs(alert->station_lon-lon)>.00001) {
         gint64 aos=0,los=0;
         double max_el=0.;
         const gboolean found=map_sat_alert_next_pass(sat,lat,lon,
              alert->min_elevation,now,&aos,&los,&max_el);
         alert->last_computed=now;
         alert->station_lat=lat;alert->station_lon=lon;
         alert->next_aos=found?aos:0;
         alert->next_los=found?los:0;
         alert->max_elevation=found?max_el:0.;
         updated=TRUE;
      }
      if(alert->next_aos && alert->last_fired_aos!=alert->next_aos &&
         now>=alert->next_aos-(gint64)alert->lead_min*60 &&
         now<=alert->next_aos+30) {
         /* Set the deduplication marker before synchronous dispatch. */
         alert->last_fired_aos=alert->next_aos;
         map_sat_alert_publish(sat,alert,v,lat,lon);
         save=TRUE;
      }
   }
   if(save)map_sat_alerts_save(v);
   if(updated)map_sat_alerts_rebuild(v);
   return G_SOURCE_CONTINUE;
}
static void map_sat_alert_remove(GtkButton *button,gpointer user) {
   MapView *v=user;
   const guint64 norad=(guint64)(uintptr_t)
       g_object_get_data(G_OBJECT(button),"map-sat-alert-id");
   for(guint i=0;v->satellite_alerts && i<v->satellite_alerts->len;i++) {
      if(g_array_index(v->satellite_alerts,MapSatelliteAlert,i).norad==norad) {
         g_array_remove_index(v->satellite_alerts,i);
         map_sat_alerts_save(v);map_sat_alerts_rebuild(v);
         return;
      }
   }
}
static void map_sat_alerts_rebuild(MapView *v) {
   if(!v->satellite_alert_rows)return;
   GList *children=gtk_container_get_children(GTK_CONTAINER(v->satellite_alert_rows));
   for(GList *p=children;p;p=p->next)gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(children);
   for(guint i=0;v->satellite_alerts && i<v->satellite_alerts->len;i++) {
      const MapSatelliteAlert *a=&g_array_index(v->satellite_alerts,
                                                MapSatelliteAlert,i);
      const MapOmmElement *sat=map_sgp4_find(v,a->norad);
      GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
      GDateTime *arrival=a->next_aos?
         g_date_time_new_from_unix_local(a->next_aos):NULL;
      gchar *arrival_str=arrival?
         g_date_time_format(arrival,"%a %H:%M"):g_strdup("awaiting orbit");
      gchar *label=g_strdup_printf("%s (%"G_GUINT64_FORMAT") · %u min · ≥%u° · %s",
          sat?sat->name:"NORAD",a->norad,a->lead_min,a->min_elevation,arrival_str);
      g_free(arrival_str);
      if(arrival)g_date_time_unref(arrival);
      GtkWidget *name=gtk_label_new(label);
      g_free(label);
      gtk_label_set_xalign(GTK_LABEL(name),0.);
      gtk_label_set_ellipsize(GTK_LABEL(name),PANGO_ELLIPSIZE_END);
      gtk_widget_set_tooltip_text(name,sat?sat->name:"Orbit unavailable");
      gtk_box_pack_start(GTK_BOX(row),name,TRUE,TRUE,0);
      GtkWidget *remove=gtk_button_new_from_icon_name(
          "list-remove-symbolic",GTK_ICON_SIZE_MENU);
      gtk_widget_set_tooltip_text(remove,"Remove satellite pass alert");
      g_object_set_data(G_OBJECT(remove),"map-sat-alert-id",
                        (gpointer)(uintptr_t)a->norad);
      g_signal_connect(remove,"clicked",G_CALLBACK(map_sat_alert_remove),v);
      gtk_box_pack_end(GTK_BOX(row),remove,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(v->satellite_alert_rows),row,FALSE,FALSE,0);
   }
   gtk_widget_show_all(v->satellite_alert_rows);
}
static void map_sat_alert_add(GtkButton *button,gpointer user) {
   (void)button;
   MapView *v=user;
   if(!v->satellite_alerts ||
      v->satellite_alerts->len>=MAP_SAT_ALERT_LIMIT ||
      !map_sgp4_find(v,v->satellite_selected))return;
   for(guint i=0;i<v->satellite_alerts->len;i++)
      if(g_array_index(v->satellite_alerts,MapSatelliteAlert,i).norad==
         v->satellite_selected)return;
   const gchar *lead=gtk_combo_box_get_active_id(
                            GTK_COMBO_BOX(v->satellite_lead));
   const gchar *minimum=gtk_combo_box_get_active_id(
                            GTK_COMBO_BOX(v->satellite_elevation));
   MapSatelliteAlert a={.norad=v->satellite_selected,
      .lead_min=lead?(guint)atoi(lead):10,
      .min_elevation=minimum?(guint)atoi(minimum):10};
   g_array_append_val(v->satellite_alerts,a);
   map_sat_alerts_save(v);
   map_sat_alerts_rebuild(v);
   (void)map_sat_alerts_tick(v);
}

static void map_satnogs_select(MapView *v);
static gboolean map_sgp4_select_name(MapView *v,const char *query) {
   if(!query || !*query)return FALSE;
   char *end=NULL;
   guint64 numeric=g_ascii_strtoull(query,&end,10);
   if(end!=query && !*end && numeric>0 && numeric<1000000000ULL) {
      v->satellite_selected=numeric;
   } else {
      const MapOmmElement *match=NULL;
      for(guint g=0;g<MAP_SAT_GROUP_COUNT && !match;g++) {
         GArray *catalog=v->omm_elements[g];
         if(!catalog)continue;
         for(guint i=0;i<catalog->len;i++) {
            const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
            if(g_ascii_strcasecmp(query,sat->name)==0) {match=sat;break;}
         }
      }
      if(!match)return FALSE;
      v->satellite_selected=match->norad_id;
   }
   gchar *id=g_strdup_printf("%"G_GUINT64_FORMAT,v->satellite_selected);
   rrclient_database_setting_set("map.satellite.norad",id);
   g_free(id);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   map_sgp4_pass_refresh(v);
   map_satnogs_select(v);
   return TRUE;
}
static void map_satellite_search_enter(GtkEntry *entry,gpointer user) {
   MapView *v=user;
   if(map_sgp4_select_name(v,gtk_entry_get_text(entry))) {
      const MapOmmElement *sat=map_sgp4_find(v,v->satellite_selected);
      if(sat)gtk_entry_set_text(entry,sat->name);
   }
   /* Invalid names deliberately do not overwrite the persisted selection. */
}

/* The satellite picker uses GTK's own completion list, not a gigantic menu.
 * User input filters names/NORAD IDs; selecting a suggestion only changes
 * the map selection, never the rig or its frequency. */
static gboolean map_satellite_picker_match(GtkEntryCompletion *completion,
                                const gchar *key,GtkTreeIter *iter,gpointer unused) {
   (void)unused;
   GtkTreeModel *model=gtk_entry_completion_get_model(completion);
   gchar *label=NULL;
   gtk_tree_model_get(model,iter,0,&label,-1);
   if(!label)return FALSE;
   gchar *folded=g_utf8_casefold(label,-1);
   gchar *needle=g_utf8_casefold(key,-1);
   gboolean match=folded && needle && strstr(folded,needle)!=NULL;
   g_free(folded);g_free(needle);g_free(label);
   return match;
}
static gboolean map_satellite_picker_selected(GtkEntryCompletion *completion,
                      GtkTreeModel *model,GtkTreeIter *iter,gpointer user) {
   (void)completion;
   MapView *v=user;
   guint64 id=0;
   gchar *name=NULL;
   gtk_tree_model_get(model,iter,0,&name,1,&id,-1);
   gchar *number=g_strdup_printf("%"G_GUINT64_FORMAT,id);
   if(map_sgp4_select_name(v,number) && v->satellite_search)
      gtk_entry_set_text(GTK_ENTRY(v->satellite_search),name);
   g_free(number);g_free(name);
   return TRUE;
}
static void map_satellite_picker_populate(MapView *v) {
   if(!GTK_IS_ENTRY(v->satellite_search))return;
   GtkListStore *store=gtk_list_store_new(2,G_TYPE_STRING,G_TYPE_UINT64);
   /* All cached groups; NORAD IDs stable even if names are duplicated. */
   GHashTable *seen=g_hash_table_new_full(g_int64_hash,g_int64_equal,g_free,NULL);
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      GArray *catalog=v->omm_elements[group];
      if(!catalog)continue;
      for(guint i=0;i<catalog->len;i++) {
         const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
         guint64 id=sat->norad_id;
         if(g_hash_table_contains(seen,&id))continue;
         guint64 *saved_id=g_new(guint64,1);
         *saved_id=id;g_hash_table_add(seen,saved_id);
         gchar *label=g_strdup_printf("%s (%"G_GUINT64_FORMAT")",
                                      sat->name,id);
         GtkTreeIter iter;
         gtk_list_store_append(store,&iter);
         gtk_list_store_set(store,&iter,0,label,1,id,-1);
         g_free(label);
      }
   }
   g_hash_table_unref(seen);
   GtkEntryCompletion *completion=gtk_entry_completion_new();
   gtk_entry_completion_set_model(completion,GTK_TREE_MODEL(store));
   gtk_entry_completion_set_text_column(completion,0);
   gtk_entry_completion_set_match_func(completion,
                                      map_satellite_picker_match,NULL,NULL);
   gtk_entry_completion_set_minimum_key_length(completion,1);
   gtk_entry_completion_set_popup_completion(completion,TRUE);
   g_signal_connect(completion,"match-selected",
        G_CALLBACK(map_satellite_picker_selected),v);
   gtk_entry_set_completion(GTK_ENTRY(v->satellite_search),completion);
   g_object_unref(completion);g_object_unref(store);
}

/* SatNOGS DB provides transmitter metadata, not operational certainty.
 * The selected NORAD satellite is joined locally; no bulk scraping. */
static gchar *map_satnogs_file(guint64 id,const char *suffix) {
   gchar *name=g_strdup_printf("satnogs-tx-%"G_GUINT64_FORMAT"%s",id,suffix);
   gchar *path=g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",name,NULL);
   g_free(name);return path;
}
static GArray *map_satnogs_parse(const char *body) {
   if(!body || strlen(body)>512*1024 || *body!='[')return NULL;
   dict *d=json2dict(body);
   if(!d)return NULL;
   GArray *items=g_array_new(FALSE,FALSE,sizeof(MapSatnogsTransmitter));
   for(guint i=0;i<128;i++) {
      char key[96];
      g_snprintf(key,sizeof(key),"[%u].uuid",i);
      const char *uuid=dict_get(d,key,NULL);
      if(!uuid)break;
      MapSatnogsTransmitter tx={0};
      g_snprintf(key,sizeof(key),"[%u].description",i);
      g_strlcpy(tx.description,dict_get(d,key,"Transmitter"),sizeof(tx.description));
      g_snprintf(key,sizeof(key),"[%u].mode",i);
      g_strlcpy(tx.mode,dict_get(d,key,""),sizeof(tx.mode));
      g_snprintf(key,sizeof(key),"[%u].status",i);
      g_strlcpy(tx.status,dict_get(d,key,"unknown"),sizeof(tx.status));
      g_snprintf(key,sizeof(key),"[%u].uplink_low",i);
      tx.uplink_hz=dict_get_double(d,key,0.);
      g_snprintf(key,sizeof(key),"[%u].downlink_low",i);
      tx.downlink_hz=dict_get_double(d,key,0.);
      if(!isfinite(tx.uplink_hz)||tx.uplink_hz<0.||tx.uplink_hz>1e12)tx.uplink_hz=0.;
      if(!isfinite(tx.downlink_hz)||tx.downlink_hz<0.||tx.downlink_hz>1e12)tx.downlink_hz=0.;
      g_array_append_val(items,tx);
   }
   dict_free(d);
   return items;
}
static void map_satnogs_status_update(MapView *v) {
   if(!GTK_IS_LABEL(v->satnogs_status))return;
   GString *msg=g_string_new("SatNOGS DB · transmitter metadata (CC BY-SA 4.0)\n");
   if(!v->satnogs_transmitters || v->satnogs_norad!=v->satellite_selected)
      g_string_append(msg,"No cached transmitter data for this satellite.");
   else if(!v->satnogs_transmitters->len)
      g_string_append(msg,"No transmitter records in the current catalog.");
   else {
      const guint count=MIN(v->satnogs_transmitters->len,6u);
      for(guint i=0;i<count;i++) {
         const MapSatnogsTransmitter *tx=&g_array_index(
              v->satnogs_transmitters,MapSatnogsTransmitter,i);
         g_string_append_printf(msg,"%s [%s%s%s]\n",
             tx->description,tx->status,tx->mode[0]?", ":"",tx->mode);
         if(tx->uplink_hz>0.)g_string_append_printf(msg,
             "  Up %.6f MHz",tx->uplink_hz/1e6);
         if(tx->downlink_hz>0.)g_string_append_printf(msg,
             "  Down %.6f MHz",tx->downlink_hz/1e6);
         g_string_append_c(msg,'\n');
      }
      if(v->satnogs_transmitters->len>count)
         g_string_append_printf(msg,"… %u more records\n",
                                  v->satnogs_transmitters->len-count);
      if(v->satnogs_updated && (gint64)time(NULL)-v->satnogs_updated>86400)
         g_string_append(msg,"Cached metadata is over 24 hours old.\n");
   }
   gtk_label_set_text(GTK_LABEL(v->satnogs_status),msg->str);
   g_string_free(msg,TRUE);
}
static void map_satnogs_select(MapView *v) {
   if(v->satnogs_norad==v->satellite_selected)return;
   if(v->satnogs_transmitters)g_array_unref(v->satnogs_transmitters);
   v->satnogs_transmitters=NULL;
   v->satnogs_norad=v->satellite_selected;
   v->satnogs_updated=0;v->satnogs_attempt=0;v->satnogs_expires=0;
   gchar *path=map_satnogs_file(v->satnogs_norad,".json");
   gchar *body=NULL;
   GStatBuf st={0};
   if(!g_stat(path,&st) && st.st_size>0 && st.st_size<=512*1024 &&
      (gint64)time(NULL)-st.st_mtime<7*86400 &&
      g_file_get_contents(path,&body,NULL,NULL)) {
      v->satnogs_transmitters=map_satnogs_parse(body);
      if(v->satnogs_transmitters)v->satnogs_updated=st.st_mtime;
   }
   g_free(body);g_free(path);
   path=map_satnogs_file(v->satnogs_norad,".expiry");body=NULL;
   if(g_file_get_contents(path,&body,NULL,NULL)) {
      char *end=NULL;
      gint64 expires=g_ascii_strtoll(body,&end,10);
      if(end!=body && !*end && expires>0 && expires<(gint64)time(NULL)+86400)
         v->satnogs_expires=expires;
   }
   g_free(body);g_free(path);
   map_satnogs_status_update(v);
}
static void map_satnogs_received(GObject *obj,GAsyncResult *result,gpointer user) {
   (void)user;
   MapView *v=&map_view;
   guint64 *id=g_object_get_data(G_OBJECT(obj),"satnogs-id");
   gchar *body=NULL,*err=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(obj),
                                      result,&body,&err,&error);
   v->satnogs_fetching=FALSE;
   if(!v->satnogs_stopping && id && *id==v->satellite_selected && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(obj)) && body) {
      GArray *items=map_satnogs_parse(body);
      if(items) {
         if(v->satnogs_transmitters)g_array_unref(v->satnogs_transmitters);
         v->satnogs_transmitters=items;
         v->satnogs_updated=(gint64)time(NULL);
         gchar *path=map_satnogs_file(*id,".json");
         (void)g_file_set_contents_full(path,body,-1,
                 G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
         g_free(path);
         /* 12 hours by default; honor shorter server max-age if present. */
         guint ttl=12*3600;
         path=map_satnogs_file(*id,".headers");
         gchar *headers=NULL;
         if(g_file_get_contents(path,&headers,NULL,NULL)) {
            const char *cursor=headers,*last=NULL;
            while((cursor=g_strstr_len(cursor,-1,"max-age="))) {
               last=cursor+8;cursor+=8;
            }
            if(last) {
               char *end=NULL;
               guint64 age=g_ascii_strtoull(last,&end,10);
               if(end!=last && age<ttl)ttl=(guint)age;
            }
         }
         gchar *lower=headers?g_ascii_strdown(headers,-1):NULL;
         const gboolean no_store=lower && strstr(lower,"no-store")!=NULL;
         g_free(lower);g_free(headers);g_free(path);
         v->satnogs_expires=no_store?v->satnogs_updated:
                             v->satnogs_updated+ttl;
         if(no_store) {
            path=map_satnogs_file(*id,".json");
            (void)g_remove(path);g_free(path);
         }
         path=map_satnogs_file(*id,".expiry");
         if(no_store)(void)g_remove(path);
         else {
            gchar *text=g_strdup_printf("%"G_GINT64_FORMAT,v->satnogs_expires);
            (void)g_file_set_contents_full(path,text,-1,
                    G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
            g_free(text);
         }
         g_free(path);
         map_satnogs_status_update(v);
      }
   }
   g_free(body);g_free(err);g_clear_error(&error);
}
static gboolean map_satnogs_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(v->satnogs_stopping || v->satnogs_fetching ||
      !v->layer_visible[MAP_SATELLITES] || !v->satellite_selected)return G_SOURCE_CONTINUE;
   map_satnogs_select(v);
   const gint64 now=(gint64)time(NULL);
   if((v->satnogs_attempt && now-v->satnogs_attempt<1800) ||
      (v->satnogs_expires && now<v->satnogs_expires) ||
      !g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   gchar *url=g_strdup_printf(
      "https://db.satnogs.org/api/transmitters/?format=json&satellite__norad_cat_id=%"G_GUINT64_FORMAT,
      v->satellite_selected);
   gchar *header=map_satnogs_file(v->satellite_selected,".headers");
   gchar *dir=g_path_get_dirname(header);
   if(g_mkdir_with_parents(dir,0700)!=0) {
      g_free(dir);g_free(header);g_free(url);
      return G_SOURCE_CONTINUE;
   }
   g_free(dir);
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","524288",
      "--dump-header",header,
      "--header","User-Agent: RustyRig/1.2.1 (https://github.com/PripyatAutomations/rustyrig-client)",
      url,NULL};
   GError *error=NULL;
   GSubprocess *proc=g_subprocess_newv(argv,
       G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->satnogs_attempt=now;
   if(proc) {
      guint64 *id=g_new(guint64,1);*id=v->satellite_selected;
      g_object_set_data_full(G_OBJECT(proc),"satnogs-id",id,g_free);
      v->satnogs_fetching=TRUE;
      g_subprocess_communicate_utf8_async(proc,NULL,NULL,map_satnogs_received,NULL);
      g_object_unref(proc);
   }
   g_clear_error(&error);
   g_free(url);g_free(header);
   return G_SOURCE_CONTINUE;
}

/* AMSAT recent reception reports: an optional observational overlay on
 * satellite icons, never an assertion that an uplink is operational.
 * Only the newest bounded page is sampled; missing entries mean UNKNOWN. */
#define MAP_AMSAT_URL "https://status.amsat.org/api/v1/reports.php?hours=24&limit=500"
static gchar *map_amsat_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                            "amsat-recent-reports.json",NULL);
}
static GHashTable *map_amsat_parse(const char *body,gint64 now) {
   if(!body || strlen(body)>2u*1024u*1024u || *body!='{')return NULL;
   dict *d=json2dict(body);
   if(!d)return NULL;
   if(dict_get_type(d,"meta.count")==VAL_END) {
      dict_free(d);return NULL;
   }
   GHashTable *reports=g_hash_table_new_full(g_int64_hash,g_int64_equal,g_free,g_free);
   for(guint i=0;i<500;i++) {
      char key[100];
      g_snprintf(key,sizeof(key),"data[%u].norad_cat_id",i);
      guint64 norad=(guint64)dict_get_double(d,key,0.);
      if(!norad || norad>=1000000000ULL) {
         g_snprintf(key,sizeof(key),"data[%u].name",i);
         if(!dict_get(d,key,NULL))break;
         continue;
      }
      g_snprintf(key,sizeof(key),"data[%u].report",i);
      const char *report=dict_get(d,key,"");
      if(g_ascii_strcasecmp(report,"Heard") &&
         g_ascii_strcasecmp(report,"Telemetry Only") &&
         g_ascii_strcasecmp(report,"Crew Active"))continue;
      g_snprintf(key,sizeof(key),"data[%u].observation_time",i);
      const char *stamp=dict_get(d,key,"");
      GDateTime *date=g_date_time_new_from_iso8601(stamp,NULL);
      if(!date)continue;
      gint64 when=g_date_time_to_unix(date);
      g_date_time_unref(date);
      if(when<=now-86400 || when>now+300)continue;
      gint64 *existing=g_hash_table_lookup(reports,&norad);
      if(existing && *existing>=when)continue;
      guint64 *key_copy=g_new(guint64,1);*key_copy=norad;
      gint64 *value=g_new(gint64,1);*value=when;
      g_hash_table_replace(reports,key_copy,value);
   }
   dict_free(d);return reports;
}
static void map_amsat_accept(MapView *v,const char *body,gint64 updated,
                             gboolean save) {
   GHashTable *new_reports=map_amsat_parse(body,updated);
   if(!new_reports)return;
   if(v->amsat_reports)g_hash_table_unref(v->amsat_reports);
   v->amsat_reports=new_reports;
   v->amsat_updated=updated;
   if(save) {
      gchar *path=map_amsat_cache_path(),*dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,body,-1,
             G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_amsat_received(GObject *obj,GAsyncResult *result,gpointer user) {
   (void)user;
   MapView *v=&map_view;
   gchar *body=NULL,*errors=NULL;GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(obj),
                                       result,&body,&errors,&error);
   v->amsat_fetching=FALSE;
   if(!v->amsat_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(obj)) && body)
      map_amsat_accept(v,body,(gint64)time(NULL),TRUE);
   else if(!v->amsat_stopping)
      g_debug("map: AMSAT recent reports unavailable: %s",
              error?error->message:errors?errors:"empty response");
   g_free(body);g_free(errors);g_clear_error(&error);
}
static gboolean map_amsat_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   gint64 now=(gint64)time(NULL);
   if(v->amsat_stopping || v->amsat_fetching ||
      !v->layer_visible[MAP_SATELLITES] ||
      (v->amsat_attempt && now-v->amsat_attempt<900) ||
      !g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const args[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","2097152",
      "--header","User-Agent: RustyRig/1.2.1 (+https://github.com/PripyatAutomations/rustyrig-client)",
      MAP_AMSAT_URL,NULL};
   GError *error=NULL;
   GSubprocess *proc=g_subprocess_newv(args,
     G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->amsat_attempt=now;
   if(proc) {
      v->amsat_fetching=TRUE;
      g_subprocess_communicate_utf8_async(proc,NULL,NULL,map_amsat_received,NULL);
      g_object_unref(proc);
   } else {
      g_debug("map: AMSAT fetch could not start: %s",
              error?error->message:"unknown error");
   }
   g_clear_error(&error);
   return G_SOURCE_CONTINUE;
}
static void map_amsat_load_cache(MapView *v) {
   gchar *path=map_amsat_cache_path(),*body=NULL;
   GStatBuf st={0};
   if(g_stat(path,&st)==0 && st.st_size>0 && st.st_size<=2*1024*1024 &&
      (gint64)time(NULL)-st.st_mtime<86400 &&
      g_file_get_contents(path,&body,NULL,NULL))
      map_amsat_accept(v,body,st.st_mtime,FALSE);
   g_free(body);g_free(path);
}
static gboolean map_amsat_recent(MapView *v,guint64 norad) {
   if(!v->amsat_reports || !v->amsat_updated ||
      (gint64)time(NULL)-v->amsat_updated>3600)return FALSE;
   gint64 *observed=g_hash_table_lookup(v->amsat_reports,&norad);
   return observed && *observed>=(gint64)time(NULL)-86400;
}
static void map_amsat_halo(MapView *v,cairo_t *cr,
                            double x,double y,guint64 norad) {
   if(!map_amsat_recent(v,norad))return;
   cairo_save(cr);
   cairo_new_path(cr);
   cairo_arc(cr,x,y,MAX(12.,13.*map_marker_draw_scale(v)),
             0.,2.*M_PI);
   cairo_set_source_rgba(cr,.28,1.,.52,.85);
   cairo_set_line_width(cr,1.5);
   cairo_stroke(cr);
   cairo_restore(cr);
}

/* Visible satellites are an explicit set, independent of the one tracked
 * for ground tracks and pass alerts. Preserve NORAD IDs across catalog reloads. */
#define MAP_SAT_VISIBLE_KEY "map.satellite.visible.ids"
#define MAP_SAT_HORIZON_KEY "map.satellite.above_horizon"
#define MAP_SAT_MIN_ELEVATION_KEY "map.satellite.min_elevation"
static void map_sat_visible_save(MapView *v) {
   GString *ids=g_string_new(NULL);
   if(v->satellite_visible_ids) {
      GHashTableIter iter;
      gpointer key;
      g_hash_table_iter_init(&iter,v->satellite_visible_ids);
      while(g_hash_table_iter_next(&iter,&key,NULL)) {
         if(ids->len)g_string_append_c(ids,',');
         g_string_append_printf(ids,"%"G_GUINT64_FORMAT,*(guint64 *)key);
      }
   }
   rrclient_database_setting_set(MAP_SAT_VISIBLE_KEY,ids->str);
   g_string_free(ids,TRUE);
}
static gboolean map_sat_visible_has(MapView *v,guint64 id) {
   return v->satellite_visible_ids &&
          g_hash_table_contains(v->satellite_visible_ids,&id);
}
static void map_sat_visible_set(MapView *v,guint64 id,gboolean visible) {
   if(!v->satellite_visible_ids)return;
   if(visible) {
      if(!g_hash_table_contains(v->satellite_visible_ids,&id)) {
         guint64 *key=g_new(guint64,1);
         *key=id;
         g_hash_table_add(v->satellite_visible_ids,key);
      }
   } else g_hash_table_remove(v->satellite_visible_ids,&id);
}
static void map_satellite_icon(cairo_t *cr,double x,double y,
                               double scale,gboolean focused) {
   /* Solar wings + bus + antenna: unmistakable satellite silhouette at
    * HiDPI and small scale, never one of the six decoder spot polygons. */
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,scale,scale);
   cairo_set_source_rgba(cr,focused?1.:.52,focused?.78:.84,
                         focused?.24:1.,focused?1.:.88);
   cairo_set_line_width(cr,1.15);
   cairo_new_path(cr);
   cairo_rectangle(cr,-11.,-4.,7.,8.);
   cairo_rectangle(cr,4.,-4.,7.,8.);
   cairo_rectangle(cr,-2.5,-3.,5.,6.);
   cairo_fill_preserve(cr);
   cairo_set_source_rgba(cr,.07,.13,.20,.98);
   cairo_stroke(cr);
   cairo_new_path(cr);
   cairo_move_to(cr,-4.,0.);cairo_line_to(cr,4.,0.);
   cairo_move_to(cr,-7.5,-4.);cairo_line_to(cr,-7.5,4.);
   cairo_move_to(cr,7.5,-4.);cairo_line_to(cr,7.5,4.);
   cairo_move_to(cr,0.,-3.);cairo_line_to(cr,2.,-8.);
   cairo_set_line_width(cr,1.15);
   cairo_stroke(cr);
   cairo_restore(cr);
}
typedef struct {
   MapView *view;
   GtkListStore *store;
   GtkTreeModel *filtered;
   GtkWidget *search;
   GtkWidget *group_checks[MAP_SAT_GROUP_COUNT];
} MapSatVisibleDialog;
static gboolean map_sat_visible_filter(GtkTreeModel *model,
                                        GtkTreeIter *iter,gpointer data) {
   MapSatVisibleDialog *ui=data;
   const char *query=gtk_entry_get_text(GTK_ENTRY(ui->search));
   if(!query || !*query)return TRUE;
   gchar *name=NULL;
   gtk_tree_model_get(model,iter,1,&name,-1);
   gchar *hay=g_utf8_casefold(name?name:"",-1);
   gchar *needle=g_utf8_casefold(query,-1);
   gboolean found=hay && needle && strstr(hay,needle)!=NULL;
   g_free(name);g_free(hay);g_free(needle);
   return found;
}
static void map_sat_visible_search(GtkEditable *entry,gpointer data) {
   (void)entry;
   MapSatVisibleDialog *ui=data;
   gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(ui->filtered));
}
static void map_sat_visible_toggle(GtkCellRendererToggle *renderer,
                                   gchar *path,gpointer data) {
   (void)renderer;
   MapSatVisibleDialog *ui=data;
   GtkTreeIter filtered,child;
   if(!gtk_tree_model_get_iter_from_string(ui->filtered,&filtered,path))return;
   gtk_tree_model_filter_convert_iter_to_child_iter(
       GTK_TREE_MODEL_FILTER(ui->filtered),&child,&filtered);
   gboolean enabled=FALSE;
   guint64 id=0;
   gtk_tree_model_get(GTK_TREE_MODEL(ui->store),&child,0,&enabled,2,&id,-1);
   gtk_list_store_set(ui->store,&child,0,!enabled,-1);
   map_sat_visible_set(ui->view,id,!enabled);
   map_sat_visible_save(ui->view);
   if(ui->view->canvas)gtk_widget_queue_draw(ui->view->canvas);
}
static void map_sat_visible_group(GtkToggleButton *button,gpointer data) {
   MapSatVisibleDialog *ui=data;
   guint group=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"sat-group"));
   gboolean enable=gtk_toggle_button_get_active(button);
   GtkTreeIter iter;
   gboolean valid=gtk_tree_model_get_iter_first(GTK_TREE_MODEL(ui->store),&iter);
   while(valid) {
      guint64 id=0;
      guint row_group=0;
      gtk_tree_model_get(GTK_TREE_MODEL(ui->store),&iter,
                         2,&id,3,&row_group,-1);
      if(row_group==group) {
         gtk_list_store_set(ui->store,&iter,0,enable,-1);
         map_sat_visible_set(ui->view,id,enable);
      }
      valid=gtk_tree_model_iter_next(GTK_TREE_MODEL(ui->store),&iter);
   }
   map_sat_visible_save(ui->view);
   if(ui->view->canvas)gtk_widget_queue_draw(ui->view->canvas);
}
static void map_sat_horizon_changed(GtkToggleButton *button,gpointer data) {
   MapView *v=data;
   v->satellite_above_horizon=gtk_toggle_button_get_active(button);
   rrclient_database_setting_set(MAP_SAT_HORIZON_KEY,
                                  v->satellite_above_horizon?"1":"0");
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_sat_elevation_changed(GtkSpinButton *button,gpointer data) {
   MapView *v=data;
   v->satellite_min_elevation=CLAMP(
       gtk_spin_button_get_value_as_int(button),0,90);
   gchar *value=g_strdup_printf("%u",v->satellite_min_elevation);
   rrclient_database_setting_set(MAP_SAT_MIN_ELEVATION_KEY,value);
   g_free(value);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_sat_visible_bulk(GtkButton *button,gpointer data) {
   MapSatVisibleDialog *ui=data;
   const gboolean enable=GPOINTER_TO_INT(g_object_get_data(
                                G_OBJECT(button),"sat-visible-enable"));
   GtkTreeIter iter;
   gboolean valid=gtk_tree_model_get_iter_first(GTK_TREE_MODEL(ui->store),&iter);
   while(valid) {
      guint64 id=0;
      gtk_tree_model_get(GTK_TREE_MODEL(ui->store),&iter,2,&id,-1);
      gtk_list_store_set(ui->store,&iter,0,enable,-1);
      map_sat_visible_set(ui->view,id,enable);
      valid=gtk_tree_model_iter_next(GTK_TREE_MODEL(ui->store),&iter);
   }
   map_sat_visible_save(ui->view);
   if(ui->view->canvas)gtk_widget_queue_draw(ui->view->canvas);
}
static void map_sat_visible_choose(GtkButton *button,gpointer user) {
   (void)button;
   MapView *v=user;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "Visible satellites",NULL,GTK_DIALOG_MODAL,
      "_Close",GTK_RESPONSE_CLOSE,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog),450,460);
   GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   MapSatVisibleDialog ui={0};
   ui.view=v;
   ui.store=gtk_list_store_new(4,G_TYPE_BOOLEAN,G_TYPE_STRING,G_TYPE_UINT64,G_TYPE_UINT);
   ui.search=gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(ui.search),
      "Filter satellite name, group or NORAD ID");
   gtk_box_pack_start(GTK_BOX(content),ui.search,FALSE,FALSE,4);
   GtkWidget *groups=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   gtk_box_pack_start(GTK_BOX(content),groups,FALSE,FALSE,3);
   GHashTable *seen=g_hash_table_new_full(g_int64_hash,g_int64_equal,g_free,NULL);
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      GArray *catalog=v->omm_elements[group];
      if(!catalog)continue;
      for(guint i=0;i<catalog->len;i++) {
         const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
         if(g_hash_table_contains(seen,&sat->norad_id))continue;
         guint64 *key=g_new(guint64,1);*key=sat->norad_id;
         g_hash_table_add(seen,key);
         gchar *label=g_strdup_printf("%s  [%s, %"G_GUINT64_FORMAT"]",
                   sat->name,map_tle_groups[group],sat->norad_id);
         GtkTreeIter iter;
         gtk_list_store_append(ui.store,&iter);
         gtk_list_store_set(ui.store,&iter,
             0,map_sat_visible_has(v,sat->norad_id),
             1,label,2,sat->norad_id,3,group,-1);
         g_free(label);
      }
   }
   g_hash_table_unref(seen);
   for(guint i=0;i<MAP_SAT_GROUP_COUNT;i++) {
      ui.group_checks[i]=gtk_check_button_new_with_label(map_tle_groups[i]);
      g_object_set_data(G_OBJECT(ui.group_checks[i]),"sat-group",GUINT_TO_POINTER(i));
      gtk_box_pack_start(GTK_BOX(groups),ui.group_checks[i],FALSE,FALSE,0);
      g_signal_connect(ui.group_checks[i],"toggled",
                       G_CALLBACK(map_sat_visible_group),&ui);
   }
   GtkWidget *horizon=gtk_check_button_new_with_label(
      "Above receiver horizon only");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(horizon),
                                v->satellite_above_horizon);
   g_signal_connect(horizon,"toggled",G_CALLBACK(map_sat_horizon_changed),v);
   gtk_box_pack_start(GTK_BOX(content),horizon,FALSE,FALSE,3);
   GtkWidget *elevation=gtk_spin_button_new_with_range(0,90,1);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(elevation),v->satellite_min_elevation);
   g_signal_connect(elevation,"value-changed",G_CALLBACK(map_sat_elevation_changed),v);
   GtkWidget *elrow=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   gtk_box_pack_start(GTK_BOX(elrow),gtk_label_new("Minimum elevation (°)"),FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(elrow),elevation,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(content),elrow,FALSE,FALSE,3);
   gtk_widget_set_tooltip_text(horizon,
      "Uses the active located rig/SDR. When unavailable, hides additional "
      "satellites instead of assuming an observer position.");
   ui.filtered=gtk_tree_model_filter_new(GTK_TREE_MODEL(ui.store),NULL);
   gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(ui.filtered),
                                           map_sat_visible_filter,&ui,NULL);
   g_signal_connect(ui.search,"changed",G_CALLBACK(map_sat_visible_search),&ui);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_widget_set_vexpand(scroll,TRUE);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                  GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
   GtkWidget *tree=gtk_tree_view_new_with_model(ui.filtered);
   GtkCellRenderer *toggle=gtk_cell_renderer_toggle_new();
   g_signal_connect(toggle,"toggled",G_CALLBACK(map_sat_visible_toggle),&ui);
   gtk_tree_view_append_column(GTK_TREE_VIEW(tree),
      gtk_tree_view_column_new_with_attributes("Map",toggle,"active",0,NULL));
   GtkCellRenderer *name=gtk_cell_renderer_text_new();
   gtk_tree_view_append_column(GTK_TREE_VIEW(tree),
      gtk_tree_view_column_new_with_attributes("Satellite / group / NORAD",
                                               name,"text",1,NULL));
   gtk_container_add(GTK_CONTAINER(scroll),tree);
   gtk_box_pack_start(GTK_BOX(content),scroll,TRUE,TRUE,4);
   GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   GtkWidget *all=gtk_button_new_with_label("Select all");
   GtkWidget *none=gtk_button_new_with_label("Select none");
   g_object_set_data(G_OBJECT(all),"sat-visible-enable",GINT_TO_POINTER(1));
   g_signal_connect(all,"clicked",G_CALLBACK(map_sat_visible_bulk),&ui);
   g_signal_connect(none,"clicked",G_CALLBACK(map_sat_visible_bulk),&ui);
   gtk_box_pack_start(GTK_BOX(actions),all,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(actions),none,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(content),actions,FALSE,FALSE,4);
   gtk_widget_show_all(dialog);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
   g_object_unref(ui.filtered);
   g_object_unref(ui.store);
}

/* Track a complete orbit phase as one continuous unwrapped polyline.
 * Do not recenter EACH point at the map seam: that used to split paths
 * into dangling segments. Draw translated world copies and clip them at
 * the actual viewport, so the track reaches the left/right edges. */
static void map_sgp4_track_phase(MapView *v,cairo_t *cr,
     const MapOmmElement *sat,double now,int w,int h,
     double start_min,double end_min,gboolean upcoming) {
   const double world=(double)w*v->zoom;
   if(world<=0. || end_min<=start_min)return;
   cairo_save(cr);
   cairo_rectangle(cr,0.,0.,(double)w,(double)h);
   cairo_clip(cr);
   cairo_set_line_width(cr,MAX(1.5,v->spot_line_width));
   /* Same amber family for the same bird: upcoming is dimmer and dashed. */
   cairo_set_source_rgba(cr,upcoming?.96:.99,
                         upcoming?.75:.72,upcoming?.41:.28,
                         upcoming?.62:.91);
   const double dashes[]={8.,6.};
   if(upcoming)cairo_set_dash(cr,dashes,G_N_ELEMENTS(dashes),0.);
   /* Fine enough near polar turns; dynamically bounded for slow orbits. */
   const guint steps=(guint)ceil((end_min-start_min)/
                                  CLAMP((end_min-start_min)/240.,1.,3.));
   for(int copy=-2;copy<=2;copy++) {
      gboolean started=FALSE;
      double last_x=0.;
      cairo_new_path(cr);
      for(guint i=0;i<=steps;i++) {
         const double minutes=start_min+(end_min-start_min)*i/steps;
         double track_lat,track_lon,x,y;
         if(!map_sgp4_position(sat,now+minutes*60.,
                              &track_lat,&track_lon,NULL)) {
            if(started){cairo_stroke(cr);cairo_new_path(cr);started=FALSE;}
            continue;
         }
         project(v,track_lon,track_lat,w,h,&x,&y);
         if(!started)
            x+=round(((double)w*.5-x)/world)*world;
         else
            x+=round((last_x-x)/world)*world;
         last_x=x;
         x+=copy*world;
         if(!started){cairo_move_to(cr,x,y);started=TRUE;}
         else cairo_line_to(cr,x,y);
      }
      if(started)cairo_stroke(cr);
   }
   cairo_restore(cr);
}

static void map_sgp4_draw(MapView *v,cairo_t *cr,int w,int h) {
   const MapOmmElement *selected=map_sgp4_find(v,v->satellite_selected);
   const double now=(double)time(NULL);
   double lat,lon,alt;
   if(!selected || !map_sgp4_position(selected,now,&lat,&lon,&alt)) {
      /* Live ISS fallback only for ISS, never confuse another satellite
       * with the telemetry source of NORAD 25544. */
      if(v->satellite_selected==25544)map_iss_draw(v,cr,w,h);
      return;
   }
   cairo_save(cr);
   const double period=w*v->zoom;
   /* Anchor style changes to the satellite's actual orbital period.
    * A nearby future orbit is dashed amber, not a second spacecraft.
    * Geosynchronous satellites lack meaningful nearby repeated passes. */
   const double orbit_min=selected->mean_motion>0. ?
                          1440./selected->mean_motion : 0.;
   if(orbit_min>0. && orbit_min<360.) {
      /* One orbit centered on the current position, then one next orbit.
       * A ground track is not an observer-specific AOS/LOS pass. */
      map_sgp4_track_phase(v,cr,selected,now,w,h,
                           -.5*orbit_min,.5*orbit_min,FALSE);
      map_sgp4_track_phase(v,cr,selected,now,w,h,
                           .5*orbit_min,1.5*orbit_min,TRUE);
   } else {
      map_sgp4_track_phase(v,cr,selected,now,w,h,-90.,90.,FALSE);
   }
   /* Geometric line-of-sight horizon at zero-degree elevation, sea level.
    * This is NOT a satellite RF coverage model or link budget. */
   const double r=acos(6371.0088/(6371.0088+alt));
   const double lat0=lat*M_PI/180.,lon0=lon*M_PI/180.;
   cairo_set_source_rgba(cr,.99,.72,.28,.78);
   cairo_set_line_width(cr,MAX(1.,v->spot_line_width));
   /* The horizon ring also owns its world wrapping. Unwrap consecutive
    * points before painting copies so the seam does not split the ring. */
   if(period>0.)for(int copy=-2;copy<=2;copy++) {
      double last_x=0.;
      cairo_new_path(cr);
      for(int i=0;i<=180;i++) {
         double theta=2.*M_PI*i/180.;
         double plat=asin(sin(lat0)*cos(r)+cos(lat0)*sin(r)*cos(theta));
         double plon=lon0+atan2(sin(theta)*sin(r)*cos(lat0),
                                 cos(r)-sin(lat0)*sin(plat));
         double x,y;
         project(v,remainder(plon*180./M_PI,360.),plat*180./M_PI,w,h,&x,&y);
         x+=round(((i?last_x:w*.5)-x)/period)*period;
         last_x=x;
         x+=copy*period;
         if(!i)cairo_move_to(cr,x,y);
         else cairo_line_to(cr,x,y);
      }
      cairo_stroke(cr);
   }
   /* User-selected catalog subset; never arbitrate by catalog order. */
   double observer_lat=0.,observer_lon=0.;
   const gboolean have_observer=!v->satellite_above_horizon ||
       map_follow_position(v,&observer_lat,&observer_lon);
   for(guint group=0;group<MAP_SAT_GROUP_COUNT && have_observer;group++) {
      GArray *catalog=v->omm_elements[group];
      if(!catalog)continue;
      for(guint i=0;i<catalog->len;i++) {
         const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
         if(sat->norad_id==v->satellite_selected ||
            !map_sat_visible_has(v,sat->norad_id) ||
            !map_sgp4_position(sat,now,&lat,&lon,NULL))continue;
         if(v->satellite_above_horizon) {
            sgp4_look_angles_t look={0};
            if(!map_sgp4_look(sat,now,observer_lat,observer_lon,&look) ||
               sgp4_rad_to_deg(look.elevation_rad)<v->satellite_min_elevation)
               continue;
         }
         double x,y;
         project(v,lon,lat,w,h,&x,&y);
         if(period>0.)x+=round((w*.5-x)/period)*period;
         if(x<0.||x>w||y<0.||y>h)continue;
         map_satellite_icon(cr,x,y,MAX(.43,map_marker_draw_scale(v)*.65),FALSE);
         map_amsat_halo(v,cr,x,y,sat->norad_id);
      }
   }
   /* Restore selected satellite position after traversing catalog. */
   if(map_sgp4_position(selected,now,&lat,&lon,NULL)) {
      double x,y;
      project(v,lon,lat,w,h,&x,&y);
      if(period>0.)x+=round((w*.5-x)/period)*period;
      map_satellite_icon(cr,x,y,MAX(.7,map_marker_draw_scale(v)),TRUE);
      map_amsat_halo(v,cr,x,y,selected->norad_id);
      cairo_set_source_rgba(cr,.99,.98,.89,.98);
      cairo_set_font_size(cr,map_label_font(v,10.));
      cairo_move_to(cr,x+10.,y-8.);
      cairo_show_text(cr,selected->name);
   }
   cairo_restore(cr);
}
static void map_metar_draw(MapView *v,cairo_t *cr,int width,int height) {
   const gboolean wind_only=v->active_layer==MAP_METAR_WIND;
   const gboolean temp_only=v->active_layer==MAP_METAR_TEMP_LABELS;
   if(!v->metar_snapshot || !v->metar_updated ||
      (gint64)time(NULL)-v->metar_updated>10800)return;
   cairo_save(cr);
   GHashTable *occupied=(wind_only || temp_only)?
      g_hash_table_new(g_direct_hash,g_direct_equal):NULL;
   guint displayed=0;
   for(guint i=0;i<v->metar_snapshot->stations->len;i++) {
      if(occupied && displayed>=250)break;
      rr_map_metar_station_t station=g_array_index(
         v->metar_snapshot->stations,rr_map_metar_station_t,i);
      const gint64 now=(gint64)time(NULL);
      if(station.observed_at<=0 || station.observed_at>now+600 ||
         now-station.observed_at>10800)continue;
      double x,y;
      project(v,station.longitude,station.latitude,width,height,&x,&y);
      const double period=width*v->zoom;
      if(occupied && period>0.)x+=round((width*.5-x)/period)*period;
      if(x< -25. || x>width+25. || y< -25. || y>height+25.)continue;
      if(occupied) {
         if((wind_only && (!station.has_wind ||
              !isfinite(station.wind_degrees) || station.wind_knots<2.)) ||
            (temp_only && !station.has_temperature))continue;
         const gint spacing=v->zoom<2.?85:v->zoom<5.?60:45;
         const guint col=(guint)MAX(0.,floor((x+25.)/spacing));
         const guint row=(guint)MAX(0.,floor((y+25.)/spacing));
         const guint key=row*65536u+col+1u;
         if(g_hash_table_contains(occupied,GUINT_TO_POINTER(key)))continue;
         g_hash_table_add(occupied,GUINT_TO_POINTER(key));
         displayed++;
      }
      if(!wind_only && !temp_only && !v->layer_visible[MAP_LAND_TEMP]) {
         /* Aerodrome flag: METAR data must not masquerade as FT8. */
         const double scale=map_marker_draw_scale(v);
         cairo_new_path(cr);
         cairo_move_to(cr,x-3.*scale,y+5.*scale);
         cairo_line_to(cr,x-3.*scale,y-5.*scale);
         cairo_line_to(cr,x+5.*scale,y-3.*scale);
         cairo_line_to(cr,x-3.*scale,y-1.*scale);
         cairo_set_source_rgba(cr,.09,.68,.86,.87);
         cairo_set_line_width(cr,1.8*scale);
         cairo_stroke(cr);
      }
      /* METAR wind direction indicates where the wind comes FROM.
       * Draw a small arrow pointed downwind; missing direction (VRB)
       * remains a dot rather than an invented bearing. */
      if((wind_only || v->active_layer==MAP_METAR_OBS) &&
         v->zoom>=1.5 && station.has_wind &&
         isfinite(station.wind_degrees) && station.wind_knots>=2.) {
         const double angle=(station.wind_degrees+180.)*M_PI/180.;
         const double dx=sin(angle),dy=-cos(angle);
         const double length=CLAMP(station.wind_knots*.6,7.,18.);
         cairo_set_source_rgba(cr,.13,.76,.96,.88);
         cairo_set_line_width(cr,1.5);
         cairo_move_to(cr,x+dx*5.,y+dy*5.);
         cairo_line_to(cr,x+dx*(5.+length),y+dy*(5.+length));
         cairo_stroke(cr);
         double tipx=x+dx*(5.+length),tipy=y+dy*(5.+length);
         cairo_move_to(cr,tipx,tipy);
         cairo_line_to(cr,tipx-dx*5.-dy*3.,tipy-dy*5.+dx*3.);
         cairo_line_to(cr,tipx-dx*5.+dy*3.,tipy-dy*5.-dx*3.);
         cairo_close_path(cr);
         cairo_fill(cr);
      }
      if(wind_only || v->zoom<2.5 ||
         (!temp_only && v->layer_visible[MAP_LAND_TEMP]))continue;
      cairo_set_source_rgba(cr,.94,.97,.99,.95);
      cairo_set_font_size(cr,map_label_font(v,9.));
      if(!temp_only) {
         cairo_move_to(cr,x+6,y-4);
         cairo_show_text(cr,station.icao);
      }
      if(station.has_temperature) {
         char temperature[24];
         g_snprintf(temperature,sizeof(temperature),"%.0f C",
                    station.temperature_c);
         cairo_move_to(cr,x+6,y+8);
         cairo_show_text(cr,temperature);
      }
   }
   if(occupied)g_hash_table_unref(occupied);
   cairo_restore(cr);
}
static gboolean map_metar_context(GtkWidget *widget,GdkEventButton *event,
                                  gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      !(v->layer_visible[MAP_METAR_OBS] || v->layer_visible[MAP_LAND_TEMP] ||
        v->layer_visible[MAP_METAR_WIND] || v->layer_visible[MAP_METAR_TEMP_LABELS]) ||
      !v->metar_snapshot ||
      (gint64)time(NULL)-v->metar_updated>10800)return FALSE;
   int w=gtk_widget_get_allocated_width(widget);
   int h=gtk_widget_get_allocated_height(widget);
   double nearest=144.;
   rr_map_metar_station_t *selected=NULL;
   for(guint i=0;i<v->metar_snapshot->stations->len;i++) {
      rr_map_metar_station_t *station=&g_array_index(
         v->metar_snapshot->stations,rr_map_metar_station_t,i);
      const gint64 now=(gint64)time(NULL);
      if(station->observed_at<=0 || station->observed_at>now+600 ||
         now-station->observed_at>10800)continue;
      double x,y;
      project(v,station->longitude,station->latitude,w,h,&x,&y);
      double dx=x-event->x;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      const double dy=y-event->y,dist=dx*dx+dy*dy;
      if(dist<nearest){nearest=dist;selected=station;}
   }
   if(!selected)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *detail=g_strdup_printf("METAR %s",selected->icao);
   map_marker_details_menu_add(menu,detail,selected->latitude,
                               selected->longitude,NULL);
   g_free(detail);
   gchar *heading=g_strdup_printf("METAR: %s",selected->icao);
   GtkWidget *item=gtk_menu_item_new_with_label(heading);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(heading);
   gchar *temperature=selected->has_temperature ?
      g_strdup_printf("Temperature: %.1f C",selected->temperature_c) :
      g_strdup("Temperature: unavailable");
   item=gtk_menu_item_new_with_label(temperature);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(temperature);
   gchar *wind=selected->has_wind ?
      (isfinite(selected->wind_degrees) ?
         g_strdup_printf("Wind: %.0f kt from %.0f deg",selected->wind_knots,
                         selected->wind_degrees) :
         g_strdup_printf("Wind: %.0f kt, variable",selected->wind_knots)) :
      g_strdup("Wind: unavailable");
   item=gtk_menu_item_new_with_label(wind);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(wind);
   g_signal_connect_swapped(menu,"selection-done",
                           G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static void map_metar_status_update(MapView *v) {
   if(!v->metar_status)return;
   if(!v->metar_snapshot) {
      gtk_label_set_text(GTK_LABEL(v->metar_status),
                         "METAR: awaiting Aviation Weather data");
      return;
   }
   gint64 age=MAX((gint64)0,(gint64)time(NULL)-v->metar_updated);
   gchar *label=g_strdup_printf("METAR: %u stations · %lld min old%s",
      v->metar_snapshot->stations->len,(long long)(age/60),
      age>10800?" · stale (hidden)":"");
   gtk_label_set_text(GTK_LABEL(v->metar_status),label);
   g_free(label);
}
typedef struct {
   gchar *body;
   gboolean cached;
   gint64 timestamp;
} MapMetarJob;
static void map_metar_job_free(gpointer ptr) {
   MapMetarJob *job=ptr;
   g_free(job->body);g_free(job);
}
static void map_metar_worker(GTask *task,gpointer object,gpointer data,
                             GCancellable *cancel) {
   (void)object;(void)cancel;
   MapMetarJob *job=data;
   if(job->cached) {
      gchar *path=map_metar_cache_path();
      GStatBuf st;
      if(g_file_get_contents(path,&job->body,NULL,NULL) &&
         g_stat(path,&st)==0)job->timestamp=st.st_mtime;
      g_free(path);
   }
   rr_map_metar_snapshot_t *snapshot=job->body ?
      rr_map_metar_parse(job->body,strlen(job->body)):NULL;
   if(snapshot && !job->cached) {
      gchar *path=map_metar_cache_path(),*dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
                G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   g_task_return_pointer(task,snapshot,(GDestroyNotify)rr_map_metar_free);
}
static void map_metar_parsed(GObject *object,GAsyncResult *result,gpointer user) {
   (void)object;(void)user;
   MapMetarJob *job=g_task_get_task_data(G_TASK(result));
   rr_map_metar_snapshot_t *snapshot=g_task_propagate_pointer(G_TASK(result),NULL);
   if(!job->cached)map_view.metar_fetching=FALSE;
   if(map_view.metar_stopping ||
      (job->cached && map_view.metar_updated>=job->timestamp)) {
      rr_map_metar_free(snapshot);return;
   }
   if(snapshot) {
      rr_map_metar_free(map_view.metar_snapshot);
      map_view.metar_snapshot=snapshot;
      map_view.metar_updated=job->cached?job->timestamp:(gint64)time(NULL);
      if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
   }
   map_metar_status_update(&map_view);
}
static void map_metar_received(GObject *object,GAsyncResult *result,gpointer user) {
   (void)user;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object),
                                   result,&body,&errors,&error);
   if(!map_view.metar_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(object)) && body) {
      MapMetarJob *job=g_new0(MapMetarJob,1);
      job->body=g_steal_pointer(&body);
      GTask *task=g_task_new(NULL,NULL,map_metar_parsed,NULL);
      g_task_set_task_data(task,job,map_metar_job_free);
      g_task_run_in_thread(task,map_metar_worker);
      g_object_unref(task);
   } else {
      map_view.metar_fetching=FALSE;
      g_debug("map: METAR refresh failed: %s",
              error?error->message:errors?errors:"empty response");
   }
   g_clear_error(&error);g_free(errors);g_free(body);
}
static gboolean map_metar_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   map_metar_status_update(v);
   if(!(v->layer_visible[MAP_METAR_OBS] ||
        v->layer_visible[MAP_WEATHER_ICONS] ||
        v->layer_visible[MAP_LAND_TEMP] ||
        v->layer_visible[MAP_METAR_WIND] ||
        v->layer_visible[MAP_METAR_TEMP_LABELS]) || v->metar_fetching ||
      v->metar_stopping)return G_SOURCE_CONTINUE;
   gint64 now=(gint64)time(NULL);
   guint refresh=MAP_AURORA_MAX_REFRESH;
   const guint layers[]={MAP_METAR_OBS,MAP_WEATHER_ICONS,MAP_LAND_TEMP,
                          MAP_METAR_WIND,MAP_METAR_TEMP_LABELS};
   for(guint i=0;i<G_N_ELEMENTS(layers);i++)
      if(v->layer_visible[layers[i]])
         refresh=MIN(refresh,v->layer_refresh_min[layers[i]]);
   gint64 interval=(gint64)refresh*60;
   if((v->metar_last_attempt && now-v->metar_last_attempt<interval) ||
      (v->metar_updated && now-v->metar_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","2097152",
      "--header","Accept: application/json",
      "--header","User-Agent: RustyRig/1.2.1 (https://github.com/PripyatAutomations/rustyrig-client)",
      MAP_METAR_URL,NULL};
   GError *error=NULL;
   GSubprocess *p=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(p) {
      v->metar_last_attempt=now;
      v->metar_fetching=TRUE;
      g_subprocess_communicate_utf8_async(p,NULL,NULL,map_metar_received,NULL);
      g_object_unref(p);
   } else {
      g_debug("map: METAR process failed: %s",
              error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_metar_load_cache(void) {
   MapMetarJob *job=g_new0(MapMetarJob,1);
   job->cached=TRUE;
   GTask *task=g_task_new(NULL,NULL,map_metar_parsed,NULL);
   g_task_set_task_data(task,job,map_metar_job_free);
   g_task_run_in_thread(task,map_metar_worker);
   g_object_unref(task);
}

/* One numerical feed shared by all ionosonde overlays. Observation age,
 * NOT fetch time, determines visibility. Native HTTP is used so a clustered
 * rrserver can later supply the same normalized snapshot without curl. */
#define MAP_IONO_URL "https://prop.kc2g.com/api/stations.json"
typedef enum {
   MAP_IONO_UNKNOWN,       /* No valid observations: never invent a value. */
   MAP_IONO_INTERPOLATED,  /* Multiple reasonably close observations. */
   MAP_IONO_SPARSE         /* Wide-area estimate: visibly hatched. */
} MapIonoSupport;
typedef struct {
   double latitude, longitude, value, confidence;
   MapIonoSupport support;
} MapIonoTile;
static GArray *map_iono_make_tiles(const rr_iono_snapshot *snapshot,
                                  rr_iono_metric metric,gint64 now) {
   GArray *tiles=g_array_sized_new(FALSE,FALSE,sizeof(MapIonoTile),2701);
   /* Global 5-degree coverage, calculated off the GTK thread. Prefer
    * several close observations, then progressively wider support. Do not
    * silently extrapolate a numerical result into empty ocean regions. */
   for(int lat=-85;lat<=85;lat+=5) {
      for(int lon=-175;lon<=175;lon+=5) {
         MapIonoTile tile={(double)lat,(double)lon,NAN,0.,MAP_IONO_UNKNOWN};
         rr_iono_estimate est={0};
         if(rr_iono_interpolate(snapshot,metric,lat,lon,now,
                               7200,1200.,2,&est)) {
            tile.value=est.value;
            tile.confidence=est.confidence;
            tile.support=MAP_IONO_INTERPOLATED;
         } else if(rr_iono_interpolate(snapshot,metric,lat,lon,now,
                                      7200,5000.,1,&est)) {
            tile.value=est.value;
            /* Even if there are many distant sites, this remains a
             * speculative wide-area estimate, never a station reading. */
            tile.confidence=fmin(.30,est.confidence);
            tile.support=MAP_IONO_SPARSE;
         }
         g_array_append_val(tiles,tile);
      }
   }
   return tiles;
}
typedef struct {
   gboolean cached;
   rr_iono_snapshot *snapshot;
   GArray *tiles[2];
   gchar *body;
   gint64 stamp;
} MapIonoJob;
static gchar *map_iono_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig",
                           "ionosonde-kc2g.json",NULL);
}
static void map_iono_job_free(gpointer ptr) {
   MapIonoJob *job=ptr;
   if (!job)return;
   rr_iono_snapshot_free(job->snapshot);
   for(guint i=0;i<2;i++)if(job->tiles[i])g_array_unref(job->tiles[i]);
   g_free(job->body);
   g_free(job);
}
static void map_iono_worker(GTask *task,gpointer object,gpointer data,
                            GCancellable *cancellable) {
   (void)object;(void)cancellable;
   MapIonoJob *job=data;
   if(job->cached) {
      gchar *path=map_iono_cache_path();
      GStatBuf st;
      gsize bytes=0;
      if(g_file_get_contents(path,&job->body,&bytes,NULL) &&
         g_stat(path,&st)==0 && bytes<=2u*1024u*1024u)
         job->stamp=st.st_mtime;
      g_free(path);
   } else {
      rr_http_request_t req={.url=MAP_IONO_URL,
         .user_agent="RustyRig/1.2.1 (ionosonde observation map)",
         .connect_timeout_ms=8000,.timeout_ms=25000,
         .max_body=2u*1024u*1024u};
      rr_http_response_t res={0};
      if(rr_http_perform_redirects(&req,&res,3,NULL,NULL) &&
         res.status==200 && res.length && res.length<=2u*1024u*1024u)
         job->body=g_strndup(res.body,res.length);
      rr_http_response_clear(&res);
      job->stamp=time(NULL);
   }
   if(job->body)job->snapshot=rr_iono_parse_kc2g(job->body,strlen(job->body));
   if(job->snapshot) {
      job->tiles[0]=map_iono_make_tiles(job->snapshot,RR_IONO_MUF3000,time(NULL));
      job->tiles[1]=map_iono_make_tiles(job->snapshot,RR_IONO_FOF2,time(NULL));
   }
   if(job->snapshot && !job->cached) {
      gchar *path=map_iono_cache_path(),*dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
            G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   g_task_return_boolean(task,job->snapshot!=NULL);
}
static void map_iono_done(GObject *object,GAsyncResult *result,gpointer unused) {
   (void)object;(void)unused;
   MapIonoJob *job=g_task_get_task_data(G_TASK(result));
   gboolean ok=g_task_propagate_boolean(G_TASK(result),NULL);
   MapView *v=&map_view;
   if(!job->cached)v->iono_fetching=FALSE;
   if(v->iono_stopping || !ok ||
      (job->cached && v->iono_retrieved>=job->stamp))return;
   rr_iono_snapshot_free(v->iono_snapshot);
   v->iono_snapshot=job->snapshot;
   job->snapshot=NULL;
   for(guint i=0;i<2;i++) {
      if(v->iono_tiles[i])g_array_unref(v->iono_tiles[i]);
      v->iono_tiles[i]=job->tiles[i];
      job->tiles[i]=NULL;
   }
   v->iono_retrieved=job->stamp;
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static gboolean map_iono_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(v->iono_stopping || v->iono_fetching ||
      !(v->layer_visible[MAP_IONO_MUF_MARKERS] ||
        v->layer_visible[MAP_IONO_FOF2_MARKERS] ||
        v->layer_visible[MAP_IONO_MUF_COVERAGE] ||
        v->layer_visible[MAP_IONO_FOF2_COVERAGE]))return G_SOURCE_CONTINUE;
   gint64 now=time(NULL);
   guint minutes=G_MAXUINT;
   for(guint id=MAP_IONO_MUF_MARKERS;id<=MAP_IONO_FOF2_COVERAGE;id++)
      if(v->layer_visible[id])minutes=MIN(minutes,v->layer_refresh_min[id]);
   if(minutes<5)minutes=5;
   if(v->iono_attempt && now-v->iono_attempt<(gint64)minutes*60)
      return G_SOURCE_CONTINUE;
   v->iono_attempt=now;
   v->iono_fetching=TRUE;
   MapIonoJob *job=g_new0(MapIonoJob,1);
   GTask *task=g_task_new(NULL,NULL,map_iono_done,NULL);
   g_task_set_task_data(task,job,map_iono_job_free);
   g_task_run_in_thread(task,map_iono_worker);
   g_object_unref(task);
   return G_SOURCE_CONTINUE;
}
static void map_iono_load_cache(void) {
   MapIonoJob *job=g_new0(MapIonoJob,1);
   job->cached=TRUE;
   GTask *task=g_task_new(NULL,NULL,map_iono_done,NULL);
   g_task_set_task_data(task,job,map_iono_job_free);
   g_task_run_in_thread(task,map_iono_worker);
   g_object_unref(task);
}
static void map_iono_color(double value, rr_iono_metric metric,
                           double *r,double *g,double *b) {
   /* Consistent purple -> blue -> cyan -> green -> yellow -> red.
    * Different measurements have their own explicitly labelled scales. */
   static const double stops[6][3]={
      {.32,.18,.65},{.12,.43,.85},{.08,.7,.81},
      {.14,.73,.38},{.97,.76,.12},{.86,.21,.15}};
   double max=metric==RR_IONO_MUF3000?50.:15.;
   double x=CLAMP(value/max*5.,0.,5.);
   guint i=MIN(4u,(guint)x);
   double f=x-i;
   *r=stops[i][0]*(1.-f)+stops[i+1][0]*f;
   *g=stops[i][1]*(1.-f)+stops[i+1][1]*f;
   *b=stops[i][2]*(1.-f)+stops[i+1][2]*f;
}
/* The native station-details panel is the entry point to GIRO's ionogram
 * image browser. KC2G station records do not contain the DIDBase MID or
 * image time identifier, so NEVER synthesize a direct image URL. */
static void map_iono_open_portal(GtkButton *button,gpointer user) {
   (void)button;(void)user;
   GError *error=NULL;
   if(!gtk_show_uri_on_window(NULL,"https://giro.uml.edu/ionoweb/",
                              GDK_CURRENT_TIME,&error)) {
      g_warning("map: cannot open GIRO ionogram portal: %s",
                error?error->message:"unknown error");
      g_clear_error(&error);
   }
}
/* Verified GIRO publication: /IonogramMovies/24HOUR_<URSI>.GIF.
 * This is an actual animated 24h ionogram collection, not a synthesized
 * image or a computed numerical plot. Only a fixed allowlist is accepted:
 * never send arbitrary station names as URL path components. */
typedef struct { const char *name,*ursi; } MapIonoMovieStation;
static const MapIonoMovieStation map_iono_movie_stations[]={
   {"Almaty","AA343"},{"Alpena","AL945"},{"Ascension Is.","AS00Q"},
   {"Athens","AT138"},{"Austin","AU930"},{"Awase","AW426"},
   {"Boa Vista","BVJ03"},{"Campo Grande","CGK21"},
   {"Cachoeria Paulista","CAJ2M"},{"Chilton","RL052"},
   {"Dourbes","DB049"},{"Eareckson","EA653"},
   {"Ebro/Roquetes","EB040"},{"Eglin AFB","EG931"},
   {"Eielson","EI764"},{"El Arenosillo","EA036"},
   {"Fairford","FF051"},{"Fortaleza","FZA0M"},
   {"Gakona","GA762"},{"Gibilmanna","GM037"},
   {"Grahamstown","GR13L"},{"Guam","GU513"},
   {"Hermanus","HE13N"},{"I-Cheon","IC437"},
   {"Idaho National Lab","IF843"},{"Jeju Is.","JJ433"},
   {"Jicamarca","JI91J"},{"Juliusruh","JR055"},
   {"Kwajalein Is.","KJ609"},{"Lajes Terceira","LAA38"},
   {"Learmonth","LM42B"},{"Louisvale","LV12P"},
   {"Lualualei","LL721"},{"Millstone Hill","MHJ45"},
   {"Misawa","MI540"},{"Nicosia","NI135"},
   {"Pruhonice","PQ052"},{"Pt.Arguello","PA836"},
   {"Poker Flat","PF765"},{"Rome","RO041"},
   {"Santa Maria","SMK29"},{"San Vito","VT139"},
   {"Sao Luis","SAA0K"},{"Sopron","SO148"},
   {"Thule","THJ76"},{"Trivandrum","TM308"},
   {"Troll Station","TR0P2"},{"Tromso","TR169"},
   {"Wake Island","WA619"}
};
static const char *map_iono_movie_code(const char *name) {
   if(!name)return NULL;
   for(guint i=0;i<G_N_ELEMENTS(map_iono_movie_stations);i++) {
      const MapIonoMovieStation *s=&map_iono_movie_stations[i];
      if(!g_ascii_strcasecmp(name,s->name) ||
         !g_ascii_strcasecmp(name,s->ursi))
         return s->ursi;
   }
   return NULL;
}
typedef struct {
   GWeakRef image,status;
   char ursi[6];
   gchar *filename;
   gboolean loaded,from_cache;
} MapIonoMovieJob;
static void map_iono_movie_job_free(gpointer ptr) {
   MapIonoMovieJob *job=ptr;
   if(!job)return;
   g_weak_ref_clear(&job->image);
   g_weak_ref_clear(&job->status);
   g_free(job->filename);
   g_free(job);
}
static gboolean map_iono_gif_valid(const char *data,gsize len) {
   return data && len>=13 && len<=12u*1024u*1024u &&
      (!memcmp(data,"GIF89a",6) || !memcmp(data,"GIF87a",6));
}
static void map_iono_movie_worker(GTask *task,gpointer object,gpointer data,
                                   GCancellable *cancel) {
   (void)object;(void)cancel;
   MapIonoMovieJob *job=data;
   job->filename=g_strdup_printf("%s/rustyrig/ionograms/%s-24h.gif",
                                  g_get_user_cache_dir(),job->ursi);
   GStatBuf statbuf={0};
   gboolean fresh=g_stat(job->filename,&statbuf)==0 &&
                    time(NULL)>=statbuf.st_mtime &&
                    time(NULL)-statbuf.st_mtime<30*60;
   if(fresh) {
      gchar *cached=NULL;gsize bytes=0;
      if(g_file_get_contents(job->filename,&cached,&bytes,NULL) &&
         map_iono_gif_valid(cached,bytes)) {
         job->loaded=TRUE;job->from_cache=TRUE;
      }
      g_free(cached);
   }
   if(!job->loaded) {
      gchar *url=g_strdup_printf(
         "https://giro.uml.edu/IonogramMovies/24HOUR_%s.GIF",job->ursi);
      rr_http_request_t req={.url=url,.timeout_ms=25000,
         .connect_timeout_ms=8000,.max_body=12u*1024u*1024u,
         .user_agent="RustyRig/1.2.1 (GIRO ionogram movie viewer)"};
      rr_http_response_t response={0};
      if(rr_http_perform_redirects(&req,&response,3,NULL,NULL) &&
         response.status==200 &&
         map_iono_gif_valid(response.body,response.length)) {
         gchar *dir=g_path_get_dirname(job->filename);
         if(g_mkdir_with_parents(dir,0700)==0 &&
            g_file_set_contents_full(job->filename,response.body,
                (gssize)response.length,G_FILE_SET_CONTENTS_CONSISTENT,
                0600,NULL))
            job->loaded=TRUE;
         g_free(dir);
      }
      rr_http_response_clear(&response);
      g_free(url);
   }
   if(!job->loaded) {
      /* A failed refresh may display old imagery, but label it stale. */
      gchar *cached=NULL;gsize bytes=0;
      if(g_file_get_contents(job->filename,&cached,&bytes,NULL) &&
         map_iono_gif_valid(cached,bytes)) {
         job->loaded=TRUE;job->from_cache=TRUE;
      }
      g_free(cached);
   }
   g_task_return_boolean(task,job->loaded);
}
/* Explicit playback clock: GTK's stock animated GtkImage always plays and
 * cannot seek. Retain an independent iterator for stepping through the real
 * GIF frames. The frame numbers are NOT claimed to be DIDBase record times. */
typedef struct {
   GdkPixbufAnimation *animation;
   GdkPixbufAnimationIter *iter;
   GtkWidget *image, *label, *play;
   guint timer, frame;
   gint64 virtual_us;
   gboolean playing;
} MapIonoPlayback;
static GTimeVal map_iono_virtual_time(gint64 micros) {
   GTimeVal t={(glong)(micros/G_USEC_PER_SEC),
               (glong)(micros%G_USEC_PER_SEC)};
   return t;
}
static void map_iono_playback_present(MapIonoPlayback *p) {
   if(!p || !p->iter)return;
   GdkPixbuf *pixbuf=gdk_pixbuf_animation_iter_get_pixbuf(p->iter);
   if(pixbuf)gtk_image_set_from_pixbuf(GTK_IMAGE(p->image),pixbuf);
   gchar *label=g_strdup_printf("GIRO movie frame %u · sequence index, not observation time",
                                p->frame+1);
   gtk_label_set_text(GTK_LABEL(p->label),label);
   g_free(label);
}
static void map_iono_playback_step(MapIonoPlayback *p) {
   if(!p || !p->iter)return;
   int delay=gdk_pixbuf_animation_iter_get_delay_time(p->iter);
   if(delay<0) {p->playing=FALSE;gtk_button_set_label(GTK_BUTTON(p->play),"Play");return;}
   p->virtual_us+=(gint64)MAX(20,delay)*1000;
   GTimeVal now=map_iono_virtual_time(p->virtual_us);
   (void)gdk_pixbuf_animation_iter_advance(p->iter,&now);
   p->frame++;
   map_iono_playback_present(p);
}
static gboolean map_iono_playback_tick(gpointer user) {
   MapIonoPlayback *p=user;
   p->timer=0;
   if(!p->playing)return G_SOURCE_REMOVE;
   map_iono_playback_step(p);
   if(p->playing) {
      int ms=gdk_pixbuf_animation_iter_get_delay_time(p->iter);
      if(ms<0) {
         p->playing=FALSE;
         gtk_button_set_label(GTK_BUTTON(p->play),"Play");
      } else p->timer=g_timeout_add(MAX(40,ms),map_iono_playback_tick,p);
   }
   return G_SOURCE_REMOVE;
}
static void map_iono_playback_pause(MapIonoPlayback *p) {
   if(!p)return;
   p->playing=FALSE;
   if(p->timer){g_source_remove(p->timer);p->timer=0;}
   gtk_button_set_label(GTK_BUTTON(p->play),"Play");
}
static void map_iono_playback_restart(MapIonoPlayback *p) {
   if(!p || !p->animation)return;
   map_iono_playback_pause(p);
   if(p->iter)g_object_unref(p->iter);
   p->virtual_us=g_get_real_time();
   GTimeVal start=map_iono_virtual_time(p->virtual_us);
   p->iter=gdk_pixbuf_animation_get_iter(p->animation,&start);
   p->frame=0;
   map_iono_playback_present(p);
}
static void map_iono_playback_free(gpointer data) {
   MapIonoPlayback *p=data;
   if(!p)return;
   if(p->timer)g_source_remove(p->timer);
   if(p->iter)g_object_unref(p->iter);
   if(p->animation)g_object_unref(p->animation);
   g_free(p);
}
static void map_iono_playback_click(GtkButton *button,gpointer user) {
   MapIonoPlayback *p=user;
   const char *action=g_object_get_data(G_OBJECT(button),"iono-action");
   if(!p || !p->animation || !action)return;
   if(!strcmp(action,"play")) {
      if(p->playing)map_iono_playback_pause(p);
      else {
         p->playing=TRUE;
         gtk_button_set_label(GTK_BUTTON(p->play),"Pause");
         p->timer=g_timeout_add(1,map_iono_playback_tick,p);
      }
   } else if(!strcmp(action,"next")) {
      map_iono_playback_pause(p);
      map_iono_playback_step(p);
   } else if(!strcmp(action,"restart")) {
      map_iono_playback_restart(p);
   } else if(!strcmp(action,"previous")) {
      guint target=p->frame?p->frame-1:0;
      map_iono_playback_restart(p);
      /* Bounded rewind; no network IO, and no unbounded GTK blocking.
       * GIFs that exceed 512 frames are navigable forward only from reset. */
      for(guint i=0;i<target && i<512;i++)map_iono_playback_step(p);
   }
}
static void map_iono_playback_install(GtkWidget *image,
   GdkPixbufAnimation *animation) {
   MapIonoPlayback *p=g_object_get_data(G_OBJECT(image),"iono-playback");
   if(!p)return;
   map_iono_playback_pause(p);
   if(p->iter){g_object_unref(p->iter);p->iter=NULL;}
   if(p->animation)g_object_unref(p->animation);
   p->animation=g_object_ref(animation);
   map_iono_playback_restart(p);
}
static void map_iono_playback_controls(GtkWidget *image,GtkWidget *layout) {
   MapIonoPlayback *p=g_new0(MapIonoPlayback,1);
   p->image=image;
   GtkWidget *buttons=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   p->label=gtk_label_new("GIRO movie not loaded");
   gtk_label_set_xalign(GTK_LABEL(p->label),0.);
   gtk_box_pack_start(GTK_BOX(layout),p->label,FALSE,FALSE,0);
   const char *names[]={"Previous","Play","Next","Restart"};
   const char *actions[]={"previous","play","next","restart"};
   for(guint i=0;i<G_N_ELEMENTS(names);i++) {
      GtkWidget *button=gtk_button_new_with_label(names[i]);
      if(i==1)p->play=button;
      g_object_set_data(G_OBJECT(button),"iono-action",(gpointer)actions[i]);
      g_signal_connect(button,"clicked",G_CALLBACK(map_iono_playback_click),p);
      gtk_box_pack_start(GTK_BOX(buttons),button,FALSE,FALSE,0);
   }
   gtk_box_pack_start(GTK_BOX(layout),buttons,FALSE,FALSE,0);
   g_object_set_data_full(G_OBJECT(image),"iono-playback",p,
                          map_iono_playback_free);
}

static void map_iono_movie_done(GObject *object,GAsyncResult *result,
                                 gpointer unused) {
   (void)object;(void)unused;
   MapIonoMovieJob *job=g_task_get_task_data(G_TASK(result));
   (void)g_task_propagate_boolean(G_TASK(result),NULL);
   GtkWidget *image=g_weak_ref_get(&job->image);
   GtkWidget *status=g_weak_ref_get(&job->status);
   if(image && status) {
      if(job->loaded) {
         GError *error=NULL;
         GdkPixbufAnimation *animation=
             gdk_pixbuf_animation_new_from_file(job->filename,&error);
         if(animation) {
            map_iono_playback_install(image,animation);
            g_object_unref(animation);
            gtk_label_set_text(GTK_LABEL(status),job->from_cache?
               "GIRO: cached 24-hour ionogram movie (may be stale)":
               "GIRO: latest retrieved 24-hour ionogram movie");
         } else {
            gtk_label_set_text(GTK_LABEL(status),
                               "GIRO returned an unreadable ionogram image");
            g_clear_error(&error);
         }
      } else gtk_label_set_text(GTK_LABEL(status),
                     "GIRO movie unavailable; use Browse GIRO ionograms");
   }
   if(image)g_object_unref(image);
   if(status)g_object_unref(status);
}
static void map_iono_movie_start(GtkWidget *image,GtkWidget *status,
                                  const char *ursi) {
   if(!ursi || !map_iono_movie_code(ursi))return;
   MapIonoMovieJob *job=g_new0(MapIonoMovieJob,1);
   g_strlcpy(job->ursi,ursi,sizeof(job->ursi));
   g_weak_ref_init(&job->image,G_OBJECT(image));
   g_weak_ref_init(&job->status,G_OBJECT(status));
   gtk_label_set_text(GTK_LABEL(status),"Loading GIRO 24-hour ionogram movie…");
   GTask *task=g_task_new(NULL,NULL,map_iono_movie_done,NULL);
   g_task_set_task_data(task,job,map_iono_movie_job_free);
   g_task_run_in_thread(task,map_iono_movie_worker);
   g_object_unref(task);
}

static void map_iono_movie_select(GtkComboBox *combo,gpointer user) {
   GtkWidget *image=GTK_WIDGET(user);
   GtkWidget *status=g_object_get_data(G_OBJECT(image),"iono-movie-status");
   const char *ursi=gtk_combo_box_get_active_id(combo);
   if(ursi && status)map_iono_movie_start(image,status,ursi);
}
static void map_iono_station_details(const rr_iono_station *station) {
   if(!station)return;
   GtkWidget *window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
   gchar *title=g_strdup_printf("Ionosonde — %s",station->name);
   gtk_window_set_title(GTK_WINDOW(window),title);
   g_free(title);
   gtk_window_set_default_size(GTK_WINDOW(window),520,610);
   gtk_window_set_position(GTK_WINDOW(window),GTK_WIN_POS_CENTER);
   GtkWidget *layout=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
   gtk_container_set_border_width(GTK_CONTAINER(layout),12);
   gtk_container_add(GTK_CONTAINER(window),layout);
   GtkWidget *heading=gtk_label_new(NULL);
   gchar *markup=g_markup_printf_escaped("<b>%s</b>",station->name);
   gtk_label_set_markup(GTK_LABEL(heading),markup);
   g_free(markup);
   gtk_label_set_xalign(GTK_LABEL(heading),0.);
   gtk_box_pack_start(GTK_BOX(layout),heading,FALSE,FALSE,0);
   gchar *location=g_strdup_printf("%.4f°, %.4f°",
                                   station->latitude,station->longitude);
   GtkWidget *coords=gtk_label_new(location);
   gtk_label_set_xalign(GTK_LABEL(coords),0.);
   gtk_box_pack_start(GTK_BOX(layout),coords,FALSE,FALSE,0);
   g_free(location);
   gchar *date=NULL;
   if(station->observed_at) {
      GDateTime *utc=g_date_time_new_from_unix_utc(station->observed_at);
      if(utc) {
         date=g_date_time_format(utc,"%Y-%m-%d %H:%M UTC");
         g_date_time_unref(utc);
      }
   }
   GtkWidget *observed=gtk_label_new(date?date:"Observation time unknown");
   gtk_label_set_xalign(GTK_LABEL(observed),0.);
   gtk_box_pack_start(GTK_BOX(layout),observed,FALSE,FALSE,0);
   g_free(date);
   const char *names[RR_IONO_COUNT]={
      "MUF3000","foF2","foE","hmF2","TEC"
   };
   const char *units[RR_IONO_COUNT]={
      "MHz","MHz","MHz","km","TECU"
   };
   for(guint i=0;i<RR_IONO_COUNT;i++) {
      gchar *value=isfinite(station->value[i])?
         g_strdup_printf("%s: %.2f %s",names[i],station->value[i],units[i]):
         g_strdup_printf("%s: unavailable",names[i]);
      GtkWidget *line=gtk_label_new(value);
      gtk_label_set_xalign(GTK_LABEL(line),0.);
      gtk_box_pack_start(GTK_BOX(layout),line,FALSE,FALSE,0);
      g_free(value);
   }
   gchar *confidence=isfinite(station->confidence)?
      g_strdup_printf("Autoscaling confidence: %.0f / 100",
                      station->confidence):
      g_strdup("Autoscaling confidence: unknown");
   GtkWidget *score=gtk_label_new(confidence);
   gtk_label_set_xalign(GTK_LABEL(score),0.);
   gtk_box_pack_start(GTK_BOX(layout),score,FALSE,FALSE,0);
   g_free(confidence);
   const char *ursi=map_iono_movie_code(station->name);
   GtkWidget *hint=gtk_label_new(ursi?
      "GIRO's animated 24-hour ionogram movie for this station. "
      "For individual historical soundings, use the DIDBase portal.":
      "No verified GIRO movie code matched this station. "
      "Choose a GIRO station below to view its 24-hour movie, or use DIDBase.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_label_set_xalign(GTK_LABEL(hint),0.);
   gtk_box_pack_start(GTK_BOX(layout),hint,FALSE,FALSE,5);
   GtkWidget *station_picker=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(station_picker),
                             "none","Select a GIRO ionogram station…");
   for(guint i=0;i<G_N_ELEMENTS(map_iono_movie_stations);i++) {
      const MapIonoMovieStation *entry=&map_iono_movie_stations[i];
      gchar *label=g_strdup_printf("%s (%s)",entry->name,entry->ursi);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(station_picker),
                                entry->ursi,label);
      g_free(label);
   }
   gtk_box_pack_start(GTK_BOX(layout),station_picker,FALSE,FALSE,0);
   GtkWidget *movie_status=gtk_label_new("Select a station to load its GIRO movie.");
   gtk_label_set_xalign(GTK_LABEL(movie_status),0.);
   gtk_box_pack_start(GTK_BOX(layout),movie_status,FALSE,FALSE,0);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                  GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_size_request(scroll,420,280);
   GtkWidget *movie=gtk_image_new();
   gtk_container_add(GTK_CONTAINER(scroll),movie);
   gtk_box_pack_start(GTK_BOX(layout),scroll,TRUE,TRUE,2);
   map_iono_playback_controls(movie,layout);
   g_object_set_data(G_OBJECT(movie),"iono-movie-status",movie_status);
   g_signal_connect(station_picker,"changed",
                    G_CALLBACK(map_iono_movie_select),movie);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(station_picker),
                               ursi?ursi:"none");
   GtkWidget *open=gtk_button_new_with_label("Browse GIRO ionograms…");
   g_signal_connect(open,"clicked",G_CALLBACK(map_iono_open_portal),NULL);
   gtk_box_pack_start(GTK_BOX(layout),open,FALSE,FALSE,0);
   GtkWidget *attribution=gtk_label_new(
      "Observations: KC2G / GIRO. Noncommercial data; credit source observatories.");
   gtk_label_set_line_wrap(GTK_LABEL(attribution),TRUE);
   gtk_label_set_xalign(GTK_LABEL(attribution),0.);
   gtk_box_pack_start(GTK_BOX(layout),attribution,FALSE,FALSE,0);
   gtk_widget_show_all(window);
}
static gboolean map_iono_marker_context(GtkWidget *widget,
                                         GdkEventButton *event,gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(event->button!=GDK_BUTTON_SECONDARY || event->type!=GDK_BUTTON_PRESS ||
      !(v->layer_visible[MAP_IONO_MUF_MARKERS] ||
        v->layer_visible[MAP_IONO_FOF2_MARKERS]) ||
      !v->iono_snapshot || !v->iono_snapshot->stations)return FALSE;
   int w=gtk_widget_get_allocated_width(widget);
   int h=gtk_widget_get_allocated_height(widget);
   const gint64 now=time(NULL);
   const rr_iono_station *best=NULL;
   double closest=14.*14.;
   for(guint i=0;i<v->iono_snapshot->stations->len;i++) {
      const rr_iono_station *s=&g_array_index(
          v->iono_snapshot->stations,rr_iono_station,i);
      if(!s->observed_at || s->observed_at>now ||
         now-s->observed_at>7200 ||
         (!isfinite(s->value[RR_IONO_MUF3000]) &&
          !isfinite(s->value[RR_IONO_FOF2])))continue;
      double x,y;
      project(v,s->longitude,s->latitude,w,h,&x,&y);
      double dx=x-event->x,dy=y-event->y;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      double dist=dx*dx+dy*dy;
      if(dist<closest){closest=dist;best=s;}
   }
   if(!best)return FALSE;
   map_iono_station_details(best);
   return TRUE;
}

static void map_iono_coverage_draw(MapView *v,cairo_t *cr,int w,int h) {
   const guint which=v->active_layer==MAP_IONO_MUF_COVERAGE?0:1;
   GArray *tiles=v->iono_tiles[which];
   if(!tiles || !v->iono_retrieved)return;
   /* Continuous global grid. Hue means estimated frequency only when a
    * station-based estimate exists. Small diamonds = interpolated; diagonal
    * hatching = weak extrapolation; grey crosshatch = unknown. Actual
    * measurements live exclusively on the separate station-marker layers. */
   cairo_save(cr);
   for(guint i=0;i<tiles->len;i++) {
      const MapIonoTile *t=&g_array_index(tiles,MapIonoTile,i);
      double x0,y0,x1,y1;
      project(v,t->longitude-2.5,t->latitude+2.5,w,h,&x0,&y0);
      project(v,t->longitude+2.5,t->latitude-2.5,w,h,&x1,&y1);
      if(x1<0 || x0>w || y1<0 || y0>h)continue;
      const double width=x1-x0,height=y1-y0;
      if(width<=0 || height<=0)continue;
      if(t->support==MAP_IONO_UNKNOWN) {
         cairo_set_source_rgba(cr,.42,.44,.49,.08);
      } else {
         double red,green,blue;
         map_iono_color(t->value,which?RR_IONO_FOF2:RR_IONO_MUF3000,
                        &red,&green,&blue);
         cairo_set_source_rgba(cr,red,green,blue,
            t->support==MAP_IONO_SPARSE?
               .18+.22*CLAMP(t->confidence,0.,1.):
               .38+.52*CLAMP(t->confidence,0.,1.));
      }
      cairo_rectangle(cr,x0,y0,width,height);
      cairo_fill(cr);
      cairo_save(cr);
      cairo_rectangle(cr,x0,y0,width,height);
      cairo_clip(cr);
      /* In world coordinates, so the pattern stays attached to the map
       * during pan and zoom. Avoid dozens of strokes for tiny cells. */
      if(t->support==MAP_IONO_INTERPOLATED) {
         if(width>=10 && height>=10) {
            cairo_set_source_rgba(cr,.99,.99,.99,.19);
            cairo_rectangle(cr,x0+width*.5-1.2,y0+height*.5-1.2,2.4,2.4);
            cairo_fill(cr);
         }
      } else if(width>=4 && height>=4) {
         const double step=MAX(9.,MIN(20.,width/2.));
         cairo_set_source_rgba(cr,.95,.96,.98,
                              t->support==MAP_IONO_UNKNOWN?.16:.40);
         cairo_set_line_width(cr,1.);
         for(double offset=-height;offset<width+height;offset+=step) {
            cairo_move_to(cr,x0+offset,y0+height);
            cairo_line_to(cr,x0+offset+height,y0);
         }
         if(t->support==MAP_IONO_UNKNOWN) {
            for(double offset=-height;offset<width+height;offset+=step) {
               cairo_move_to(cr,x0+offset,y0);
               cairo_line_to(cr,x0+offset+height,y0+height);
            }
         }
         cairo_stroke(cr);
      }
      cairo_restore(cr);
   }
   cairo_restore(cr);
}
/* KC2G model contours: separate feed, cache, layer and provenance from
 * GIRO station observations and our locally interpolated coverage. */
typedef struct {
   guint which;
   gboolean cached;
   gchar *body;
   gint64 stamp;
   rr_map_iono_model *model;
} MapIonoModelJob;
static gchar *map_iono_model_cache_path(guint which) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig",
                   which?"iono-fof2-model.geojson":"iono-muf-model.geojson",NULL);
}
static void map_iono_model_job_free(gpointer data) {
   MapIonoModelJob *job=data;
   if(!job)return;
   g_free(job->body);
   rr_map_iono_model_free(job->model);
   g_free(job);
}
static void map_iono_model_worker(GTask *task,gpointer object,gpointer data,
                                   GCancellable *cancel) {
   (void)object;(void)cancel;
   MapIonoModelJob *job=data;
   if(job->cached) {
      gchar *path=map_iono_model_cache_path(job->which);
      gsize bytes=0;
      GStatBuf st={0};
      if(g_file_get_contents(path,&job->body,&bytes,NULL) &&
         bytes<=8u*1024u*1024u && g_stat(path,&st)==0)
         job->stamp=st.st_mtime;
      g_free(path);
   } else {
      const char *url=job->which?
         "https://prop.kc2g.com/renders/current/fof2-normal-now.geojson":
         "https://prop.kc2g.com/renders/current/mufd-normal-now.geojson";
      rr_http_request_t req={.url=url,.connect_timeout_ms=8000,
         .timeout_ms=25000,.max_body=8u*1024u*1024u,
         .user_agent="RustyRig/1.2.1 (KC2G ionosphere nowcast)"};
      rr_http_response_t response={0};
      if(rr_http_perform_redirects(&req,&response,3,NULL,NULL) &&
         response.status==200 && response.length &&
         response.length<=8u*1024u*1024u)
         job->body=g_strndup(response.body,response.length);
      rr_http_response_clear(&response);
      job->stamp=time(NULL);
   }
   if(job->body)
      job->model=rr_map_iono_model_parse(job->body,strlen(job->body));
   if(job->model && !job->cached) {
      gchar *path=map_iono_model_cache_path(job->which);
      gchar *dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
             G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   g_task_return_boolean(task,job->model!=NULL);
}
static void map_iono_model_done(GObject *object,GAsyncResult *result,
                                 gpointer unused) {
   (void)object;(void)unused;
   MapIonoModelJob *job=g_task_get_task_data(G_TASK(result));
   gboolean ok=g_task_propagate_boolean(G_TASK(result),NULL);
   MapView *v=&map_view;
   if(!job->cached)v->iono_model_fetching[job->which]=FALSE;
   if(v->iono_model_stopping || !ok ||
      (job->cached && v->iono_model_retrieved[job->which]>=job->stamp))
      return;
   rr_map_iono_model_free(v->iono_model[job->which]);
   v->iono_model[job->which]=job->model;
   job->model=NULL;
   v->iono_model_retrieved[job->which]=job->stamp;
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_iono_model_start(guint which,gboolean cached) {
   MapIonoModelJob *job=g_new0(MapIonoModelJob,1);
   job->which=which;
   job->cached=cached;
   GTask *task=g_task_new(NULL,NULL,map_iono_model_done,NULL);
   g_task_set_task_data(task,job,map_iono_model_job_free);
   g_task_run_in_thread(task,map_iono_model_worker);
   g_object_unref(task);
}
static gboolean map_iono_model_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(v->iono_model_stopping)return G_SOURCE_CONTINUE;
   gint64 now=time(NULL);
   for(guint i=0;i<2;i++) {
      guint id=i?MAP_IONO_FOF2_MODEL:MAP_IONO_MUF_MODEL;
      if(!v->layer_visible[id] || v->iono_model_fetching[i])continue;
      guint minutes=MAX(5u,v->layer_refresh_min[id]);
      if(v->iono_model_attempt[i] &&
         now-v->iono_model_attempt[i]<(gint64)minutes*60)continue;
      v->iono_model_attempt[i]=now;
      v->iono_model_fetching[i]=TRUE;
      map_iono_model_start(i,FALSE);
   }
   return G_SOURCE_CONTINUE;
}
static void map_iono_model_draw(MapView *v,cairo_t *cr,int w,int h) {
   guint which=v->active_layer==MAP_IONO_FOF2_MODEL?1:0;
   rr_map_iono_model *model=v->iono_model[which];
   if(!model || !model->contours || !model->points)return;
   gint64 age=time(NULL)-v->iono_model_retrieved[which];
   if(age<0 || age>6*3600)return;
   double period=w*v->zoom;
   cairo_save(cr);
   cairo_set_line_width(cr,1.5);
   for(guint i=0;i<model->contours->len;i++) {
      const rr_map_iono_contour *line=&g_array_index(
         model->contours,rr_map_iono_contour,i);
      double red,green,blue;
      map_iono_color(line->mhz,which?RR_IONO_FOF2:RR_IONO_MUF3000,
                     &red,&green,&blue);
      cairo_set_source_rgba(cr,red,green,blue,
                            .82*CLAMP((6*3600.-age)/(3*3600.),0.,1.));
      /* Model contours use DASHED linework; the solid circles remain
       * measured stations. Re-split at the antimeridian, never draw
       * an artificial horizontal line across the world. */
      const double dash[]={4.,4.};
      cairo_set_dash(cr,dash,2,0.);
      gboolean have=FALSE;
      double last_x=0.;
      cairo_new_path(cr);
      for(guint j=0;j<line->count;j++) {
         const rr_map_iono_position *p=&g_array_index(
            model->points,rr_map_iono_position,line->start+j);
         double x,y;
         project(v,p->lon,p->lat,w,h,&x,&y);
         if(!have || (period>0 && fabs(x-last_x)>period*.5))
            cairo_move_to(cr,x,y);
         else cairo_line_to(cr,x,y);
         last_x=x;
         have=TRUE;
      }
      cairo_stroke(cr);
   }
   cairo_restore(cr);
}

static void map_iono_draw(MapView *v,cairo_t *cr,int w,int h) {
   if(!v->iono_snapshot || !v->iono_snapshot->stations)return;
   rr_iono_metric metric=v->active_layer==MAP_IONO_MUF_MARKERS?
                         RR_IONO_MUF3000:RR_IONO_FOF2;
   gint64 now=time(NULL);
   cairo_save(cr);
   for(guint i=0;i<v->iono_snapshot->stations->len;i++) {
      const rr_iono_station *s=&g_array_index(
         v->iono_snapshot->stations,rr_iono_station,i);
      double value=s->value[metric];
      if(!isfinite(value) || !s->observed_at ||
         s->observed_at>now || now-s->observed_at>7200)continue;
      double x,y;
      project(v,s->longitude,s->latitude,w,h,&x,&y);
      if(x < -35 || x > w+35 || y < -25 || y > h+25)continue;
      double red,green,blue;
      map_iono_color(value,metric,&red,&green,&blue);
      double fade=CLAMP((7200.-(now-s->observed_at))/5400.,0.,1.);
      cairo_set_source_rgba(cr,red,green,blue,.35+.65*fade);
      cairo_arc(cr,x,y,4.5,0,2*G_PI);cairo_fill(cr);
      cairo_set_source_rgba(cr,.95,.97,1.,.9*fade);
      cairo_set_font_size(cr,map_label_font(v,9.));
      char label[24];
      g_snprintf(label,sizeof(label),"%.1f",value);
      cairo_move_to(cr,x+6,y-5);
      cairo_show_text(cr,label);
   }
   cairo_restore(cr);
}

/* Two native GTK raster overlays share one WMS 1.1.1 GetMap transport.
 * Keep fixed geographic BBOX/pixel dimensions to align with project(); GTK
 * compositor handles full-world wrapping and configured layer opacity.
 * WMS image bytes are decoded on GTK's main context after async subprocess
 * completion; full GeoJSON model parsing remains in worker threads. */
static const struct {
   const char *url,*layer,*title,*cache;
   guint map_id;
} map_wms_sources[5]={
   {"https://nowcoast.noaa.gov/geoserver/observations/weather_radar/ows",
    "mrms_base_reflectivity","NEXRAD / MRMS","nowcoast-mrms.png",MAP_NEXRAD},
   {"https://nowcoast.noaa.gov/geoserver/observations/satellite/ows",
    "goes_longwave_imagery","GOES longwave IR","nowcoast-goes-ir.png",MAP_GOES_IR},
   {"https://nowcoast.noaa.gov/geoserver/observations/satellite/ows",
    "global_longwave_imagery_mosaic","Global satellite IR","nowcoast-global-ir.png",MAP_GLOBAL_IR},
   {"https://coastwatch.pfeg.noaa.gov/erddap/wms/nesdisBLENDEDsstDNDaily/request",
    "nesdisBLENDEDsstDNDaily:analysed_sst", "Sea surface temperature (satellite)",
    "noaa-coastwatch-sst.png",MAP_SEA_TEMP_GRADIENT},
   {"https://coastwatch.pfeg.noaa.gov/erddap/wms/NCEP_Global_Best/request",
    "NCEP_Global_Best:tmp2m","Land air temperature (NOAA GFS)",
    "noaa-gfs-tmp2m.png",MAP_LAND_TEMP}
};
static gchar *map_wms_cache_path(guint which) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           map_wms_sources[which].cache,NULL);
}
static void map_wms_status_update(MapView *v,guint which) {
   if(which>=G_N_ELEMENTS(map_wms_sources) || !v->wms_status[which])return;
   gint64 age=v->wms_updated[which] ?
      MAX((gint64)0,(gint64)time(NULL)-v->wms_updated[which]):0;
   gchar *label=v->wms_surface[which] ?
      g_strdup_printf("%s: %lld min old%s",map_wms_sources[which].title,
        (long long)(age/60),
        age>(which==3?172800:which==4?43200:7200)?" (stale / hidden)":"") :
      g_strdup_printf("%s: %s",map_wms_sources[which].title,
         *v->wms_error[which]?v->wms_error[which]:"awaiting NOAA image");
   gtk_label_set_text(GTK_LABEL(v->wms_status[which]),label);
   g_free(label);
}
static cairo_surface_t *map_wms_decode_png(GBytes *bytes) {
   gsize length=0;
   const guchar *p=g_bytes_get_data(bytes,&length);
   if(!p || length<32 || length>8u*1024u*1024u ||
      memcmp(p,(const guint8[]){0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a},8) ||
      memcmp(p+12,"IHDR",4))return NULL;
   /* Reject decompression bombs before any pixel allocation. The GetMap
    * request requires exactly 1024 x 512; no arbitrary raster sizes. */
   guint32 image_w=((guint32)p[16]<<24)|((guint32)p[17]<<16)|
                   ((guint32)p[18]<<8)|p[19];
   guint32 image_h=((guint32)p[20]<<24)|((guint32)p[21]<<16)|
                   ((guint32)p[22]<<8)|p[23];
   if(image_w!=1024 || image_h!=512)return NULL;
   GError *error=NULL;
   GdkPixbufLoader *loader=gdk_pixbuf_loader_new_with_type("png",&error);
   if(!loader){g_clear_error(&error);return NULL;}
   gboolean good=gdk_pixbuf_loader_write(loader,p,length,&error) &&
                 gdk_pixbuf_loader_close(loader,&error);
   GdkPixbuf *pixbuf=good?gdk_pixbuf_loader_get_pixbuf(loader):NULL;
   /* A bounded full-world image, not arbitrary server-chosen dimensions. */
   cairo_surface_t *surface=NULL;
   if(pixbuf && gdk_pixbuf_get_width(pixbuf)==1024 &&
      gdk_pixbuf_get_height(pixbuf)==512)
      surface=gdk_cairo_surface_create_from_pixbuf(pixbuf,1,NULL);
   g_clear_error(&error);
   g_object_unref(loader);
   return surface;
}
static void map_wms_draw(MapView *v,cairo_t *cr,int w,int h,guint which) {
   if(which>=G_N_ELEMENTS(map_wms_sources) || !v->wms_surface[which] || !v->wms_updated[which] ||
      (gint64)time(NULL)-v->wms_updated[which]>(which==3?172800:which==4?43200:7200))return;
   double x,y;
   project(v,-180.,90.,w,h,&x,&y);
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_scale(cr,w*v->zoom/1024.,h*v->zoom/512.);
   cairo_set_source_surface(cr,v->wms_surface[which],0.,0.);
   cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
   cairo_paint(cr);
   cairo_restore(cr);
}
static void map_wms_received(GObject *source,GAsyncResult *res,gpointer user) {
   guint which=GPOINTER_TO_UINT(user);
   GBytes *out=NULL,*err=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_finish(G_SUBPROCESS(source),res,
                                                &out,&err,&error);
   map_view.wms_fetching[which]=FALSE;
   if(!map_view.wms_stopping) {
      cairo_surface_t *surface=(ok && g_subprocess_get_successful(
         G_SUBPROCESS(source)) && out)?map_wms_decode_png(out):NULL;
      if(surface) {
         if(map_view.wms_surface[which])
            cairo_surface_destroy(map_view.wms_surface[which]);
         map_view.wms_surface[which]=surface;
         map_view.wms_updated[which]=(gint64)time(NULL);
         map_view.wms_error[which][0]=0;
         /* Keep offline imagery, but never display when too old. */
         gsize len=0;
         const guchar *data=g_bytes_get_data(out,&len);
         gchar *path=map_wms_cache_path(which);
         gchar *dir=g_path_get_dirname(path);
         if(g_mkdir_with_parents(dir,0700)==0)
            (void)g_file_set_contents_full(path,(const gchar *)data,len,
                G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
         g_free(dir);g_free(path);
         if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
      } else {
         g_strlcpy(map_view.wms_error[which],
             "No valid image (check WMS provider/layer)",sizeof(map_view.wms_error[which]));
      }
      map_wms_status_update(&map_view,which);
   }
   g_clear_error(&error);
   if(out)g_bytes_unref(out);
   if(err)g_bytes_unref(err);
}
static gboolean map_wms_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   for(guint which=0;which<G_N_ELEMENTS(map_wms_sources);which++) {
      const guint id=map_wms_sources[which].map_id;
      map_wms_status_update(v,which);
      if(!v->layer_visible[id] || v->wms_fetching[which] ||
         v->wms_stopping)continue;
      const gint64 now=(gint64)time(NULL);
      const gint64 interval=(gint64)v->layer_refresh_min[id]*60;
      if((v->wms_attempt[which] && now-v->wms_attempt[which]<interval) ||
         (v->wms_updated[which] && now-v->wms_updated[which]<interval))
         continue;
      if(!g_find_program_in_path("curl")) {
         g_strlcpy(v->wms_error[which],"curl unavailable",
                   sizeof(v->wms_error[which]));continue;
      }
      /* ERDDAP's documented WMS contract is 1.3.0 with latitude-first
    * EPSG:4326 BBOX ordering; nowCOAST uses our existing 1.1.1 helper. */
   gchar *url=which>=3?
      g_strdup_printf("%s?service=WMS&version=1.3.0&request=GetMap"
         "&bbox=-89.99,-179.99,89.99,180.0&crs=EPSG:4326"
         "&width=1024&height=512&layers=%s&styles="
         "&format=image%%2Fpng&transparent=TRUE",
         map_wms_sources[which].url,map_wms_sources[which].layer):
      rr_map_wms_getmap_url(map_wms_sources[which].url,
                            map_wms_sources[which].layer,
                            1024,512,-180.,-90.,180.,90.);
      if(!url)continue;
      const char *const argv[]={"curl","--fail","--silent","--show-error",
         "--location","--proto","=https","--proto-redir","=https",
         "--max-time","30","--max-filesize","8388608",url,NULL};
      GError *error=NULL;
      GSubprocess *proc=g_subprocess_newv(argv,
          G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
      g_free(url);
      if(proc) {
         v->wms_attempt[which]=now;
         v->wms_fetching[which]=TRUE;
         g_subprocess_communicate_async(proc,NULL,NULL,map_wms_received,
                                          GUINT_TO_POINTER(which));
         g_object_unref(proc);
      } else {
         g_strlcpy(v->wms_error[which],"Unable to launch WMS request",
                   sizeof(v->wms_error[which]));
         g_clear_error(&error);
      }
   }
   return G_SOURCE_CONTINUE;
}
static void map_wms_load_cache(MapView *v,guint which) {
   gchar *path=map_wms_cache_path(which),*body=NULL;
   gsize size=0;
   if(g_file_get_contents(path,&body,&size,NULL)) {
      GBytes *bytes=g_bytes_new_take(body,size);
      cairo_surface_t *surface=map_wms_decode_png(bytes);
      if(surface) {
         GStatBuf st;
         v->wms_surface[which]=surface;
         if(g_stat(path,&st)==0)v->wms_updated[which]=st.st_mtime;
      }
      g_bytes_unref(bytes);
   }
   g_free(path);
}

/* Geographic reference overlays have no network source or timer.
 * Their geometry is recomputed on GTK's ordinary redraw/aging tick. */
static void map_solar_marker_draw(MapView *v,cairo_t *cr,int w,int h,
                                  gboolean opposite) {
   double lat=0.,lon=0.;
   map_solar_subpoint(time(NULL),&lat,&lon);
   if(opposite) {
      lat=-lat;
      lon=lon>=0.?lon-180.:lon+180.;
   }
   double x,y;
   project(v,lon,lat,w,h,&x,&y);
   cairo_save(cr);
   /* Noon and midnight each occupy one pole-to-pole meridian, not a
    * latitude circle. The opposite meridian completes the great circle.
    * Draw in this layer so its existing visibility, opacity and world
    * wrapping also apply to the line. */
   double meridian_x, north_y, south_y;
   project(v,lon,90.,w,h,&meridian_x,&north_y);
   project(v,lon,-90.,w,h,&meridian_x,&south_y);
   cairo_new_path(cr);
   cairo_move_to(cr,meridian_x,north_y);
   cairo_line_to(cr,meridian_x,south_y);
   const double midnight_dash[]={7.,4.};
   if(opposite)cairo_set_dash(cr,midnight_dash,2,0.);
   else cairo_set_dash(cr,NULL,0,0.);
   cairo_set_source_rgba(cr,.04,.06,.10,.85);
   cairo_set_line_width(cr,3.5);
   cairo_stroke_preserve(cr);
   if(opposite)cairo_set_source_rgba(cr,.46,.62,1.,.92);
   else cairo_set_source_rgba(cr,1.,.80,.13,.96);
   cairo_set_line_width(cr,1.6);
   cairo_stroke(cr);
   cairo_set_dash(cr,NULL,0,0.);
   /* Label the visible part of the meridian even when its geographic
    * subpoint is outside the viewport. Leave room for the point label. */
   const double top=MAX(0.,north_y),bottom=MIN((double)h,south_y);
   const double font=map_label_font(v,10.);
   if(bottom-top>3.*font) {
      const char *label=opposite?"00:00 solar":"12:00 solar";
      const double label_y=top+1.5*font;
      cairo_text_extents_t ext;
      cairo_set_font_size(cr,font);
      cairo_text_extents(cr,label,&ext);
      const double screen_x=meridian_x+v->render_offset_x;
      if(screen_x>=0. && screen_x<=w && fabs(label_y-y)>2.*font) {
         const double label_x=screen_x+ext.width+8.<=w ?
            meridian_x+5. : meridian_x-ext.width-5.;
         cairo_move_to(cr,label_x,label_y);
         cairo_text_path(cr,label);
         cairo_set_source_rgba(cr,.04,.06,.10,.92);
         cairo_set_line_width(cr,2.5);
         cairo_stroke_preserve(cr);
         if(opposite)cairo_set_source_rgba(cr,.68,.78,1.,1.);
         else cairo_set_source_rgba(cr,1.,.88,.37,1.);
         cairo_fill(cr);
      }
   }
   const double r=7.*map_marker_draw_scale(v);
   /* cairo_arc otherwise connects to an unfinished path from another layer. */
   cairo_new_path(cr);
   cairo_arc(cr,x,y,r,0.,2.*M_PI);
   cairo_set_source_rgba(cr,.05,.07,.1,.88);
   cairo_set_line_width(cr,2.5);
   cairo_stroke_preserve(cr);
   if(opposite)cairo_set_source_rgba(cr,.20,.28,.55,.94);
   else cairo_set_source_rgba(cr,1.,.80,.13,.96);
   cairo_fill(cr);
   cairo_set_source_rgba(cr,.96,.96,.98,.94);
   cairo_set_font_size(cr,map_label_font(v,10.));
   cairo_move_to(cr,x+11.,y+4.);
   cairo_show_text(cr,opposite?"Solar midnight":"Solar noon");
   cairo_restore(cr);
}
static void map_solar_hour_lines_draw(MapView *v,cairo_t *cr,int w,int h) {
   double solar_lat=0.,solar_lon=0.;
   map_solar_subpoint(time(NULL),&solar_lat,&solar_lon);
   (void)solar_lat;
   cairo_save(cr);
   for(int hour=0;hour<24;hour++) {
      /* Local solar noon is under the Sun; each 15 degrees east gains
       * one hour. Wrap to the canonical [-180,180] longitude interval. */
      double lon=solar_lon+(hour-12)*15.;
      while(lon>180.)lon-=360.;
      while(lon< -180.)lon+=360.;
      double x,y0,y1;
      project(v,lon,-90.,w,h,&x,&y0);
      project(v,lon,90.,w,h,&x,&y1);
      cairo_set_line_width(cr,hour==12 || hour==0?1.4:.6);
      cairo_set_source_rgba(cr,hour==12?1.:.78,
           .79,hour==12?.22:.85,
           hour==12?.52:.30);
      cairo_move_to(cr,x,y0);
      cairo_line_to(cr,x,y1);
      cairo_stroke(cr);
      if(v->zoom>=1.5) {
         char label[16];
         g_snprintf(label,sizeof(label),"%02d solar",hour);
         cairo_set_source_rgba(cr,.95,.96,.99,.85);
         cairo_set_font_size(cr,map_label_font(v,9.));
         double y;
         project(v,lon,65.,w,h,&x,&y);
         cairo_move_to(cr,x+3.,y);
         cairo_show_text(cr,label);
      }
   }
   cairo_restore(cr);
}
/* Natural Earth supplies standard offset polygons, not a live civil
 * clock/DST service. Prefer the detailed scale at high zoom, but allow
 * either installed dataset independently of its basemap visibility. */
#define MAP_TIMEZONE_URL "https://naturalearth.s3.amazonaws.com/10m_cultural/ne_10m_time_zones.zip"
static gboolean map_cache_status_refresh(gpointer user);
static void map_timezone_cache_probe(MapView *v) {
   sqlite3_stmt *q=NULL;
   v->timezone_cached=FALSE;
   if(!v->store.map || !v->store.spatialite)return;
   if(sqlite3_prepare_v2(v->store.map,
      "SELECT installed_at FROM rr_map_layers WHERE name='rr_timezones' "
      "AND EXISTS(SELECT 1 FROM rr_timezones WHERE geometry IS NOT NULL) "
      "AND EXISTS(SELECT 1 FROM rr_timezone_labels)",-1,&q,NULL)==SQLITE_OK &&
      sqlite3_step(q)==SQLITE_ROW) {
      v->timezone_updated=sqlite3_column_int64(q,0);
      v->timezone_cached=TRUE;
   }
   sqlite3_finalize(q);
}
static sqlite3 *map_timezone_db(const MapView *v,int *scale) {
   if(v->timezone_cached) {
      if(scale)*scale=0;
      return v->store.map;
   }
   const int preferred=v->zoom>=2.?1:0;
   for(int k=0;k<2;k++) {
      const int i=k?1-preferred:preferred;
      if(v->data[i] && v->timezone_data[i]) {
         if(scale)*scale=i?50:110;
         return v->data[i];
      }
   }
   return NULL;
}
static void map_timezone_received(GObject *object,GAsyncResult *result,gpointer unused) {
   (void)unused;
   GSubprocess *proc=G_SUBPROCESS(object);
   gchar *out=NULL,*err=NULL;
   GError *error=NULL;
   const gboolean ok=g_subprocess_communicate_utf8_finish(proc,result,&out,&err,&error) &&
      g_subprocess_get_successful(proc);
   MapView *v=&map_view;
   if(v->timezone_job==proc) {
      g_clear_object(&v->timezone_job);
      map_timezone_cache_probe(v);
      if(!ok || !v->timezone_cached) {
         const char *why=error?error->message:err && *err?err:"Cache import failed validation";
         g_snprintf(v->timezone_error,sizeof(v->timezone_error),"%.180s",why);
         Log(LOG_WARN,"map.timezones","Timezone cache: %s",v->timezone_error);
      } else v->timezone_error[0]=0;
      map_cache_status_refresh(v);
      if(v->canvas)gtk_widget_queue_draw(v->canvas);
   }
   g_free(out);g_free(err);g_clear_error(&error);
}
static void map_timezone_fetch(MapView *v) {
   if(!v->layer_visible[MAP_TIMEZONES] || v->timezone_job ||
      map_timezone_db(v,NULL) || v->timezone_attempt)return;
   v->timezone_attempt=(gint64)time(NULL);
   const char *path=v->store.map?sqlite3_db_filename(v->store.map,"main"):NULL;
   if(!path || !v->store.spatialite) {
      g_strlcpy(v->timezone_error,"SpatiaLite geography cache unavailable",sizeof(v->timezone_error));
      map_cache_status_refresh(v);
      return;
   }
   const char *argv[]={"/usr/lib/rustyrig/mapdata-fetch","--timezones-only",NULL};
   GSubprocessLauncher *launcher=g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE);
   g_subprocess_launcher_setenv(launcher,"RR_MAPDATA_CACHE_DB",path,TRUE);
   GError *error=NULL;
   v->timezone_job=g_subprocess_launcher_spawnv(launcher,argv,&error);
   g_object_unref(launcher);
   if(v->timezone_job) {
      v->timezone_error[0]=0;
      g_subprocess_communicate_utf8_async(v->timezone_job,NULL,NULL,map_timezone_received,NULL);
   } else {
      g_strlcpy(v->timezone_error,error?error->message:"Cannot start map importer",sizeof(v->timezone_error));
      g_clear_error(&error);
   }
   map_cache_status_refresh(v);
}
static void map_timezone_retry(GtkButton *button,gpointer user) {
   (void)button;
   MapView *v=user;
   v->timezone_attempt=0;
   map_timezone_fetch(v);
}
static void map_timezones_draw(MapView *v,cairo_t *cr,int w,int h) {
   int scale=0;
   sqlite3 *db=map_timezone_db(v,&scale);
   if(!db)return;
   char sql[320];
   if(scale)
      g_snprintf(sql,sizeof(sql),"SELECT AsBinary(geometry),zone FROM ne%d_timezones",scale);
   else
      g_strlcpy(sql,"SELECT AsBinary(geometry),zone FROM rr_timezones WHERE rowid IN "
         "(SELECT rowid FROM SpatialIndex WHERE f_table_name='rr_timezones' "
         "AND f_geometry_column='geometry' AND search_frame=BuildMbr(?1,?2,?3,?4,4326))",sizeof(sql));
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(db,sql,-1,&q,NULL)!=SQLITE_OK)return;
   if(!scale) {
      /* Invert the current tile's projection before decoding geometry. */
      const double x0=w/2.+v->pan_x+v->render_offset_x;
      const double y0=h/2.+v->pan_y;
      const double west=CLAMP((-x0)*360./(w*v->zoom),-180.,180.);
      const double east=CLAMP((w-x0)*360./(w*v->zoom),-180.,180.);
      const double south=CLAMP((y0-h)*180./(h*v->zoom),-90.,90.);
      const double north=CLAMP(y0*180./(h*v->zoom),-90.,90.);
      sqlite3_bind_double(q,1,west);
      sqlite3_bind_double(q,2,south);
      sqlite3_bind_double(q,3,east);
      sqlite3_bind_double(q,4,north);
   }
   cairo_save(cr);
   cairo_set_fill_rule(cr,CAIRO_FILL_RULE_EVEN_ODD);
   while(sqlite3_step(q)==SQLITE_ROW) {
      const void *blob=sqlite3_column_blob(q,0);
      const int size=sqlite3_column_bytes(q,0);
      const double offset=sqlite3_column_double(q,1);
      if(!blob || size<=0 || sqlite3_column_type(q,1)==SQLITE_NULL ||
         !isfinite(offset) || offset< -14. || offset>14.)continue;
      Reader reader={(const uint8_t *)blob,(size_t)size,0};
      cairo_new_path(cr);
      if(!geometry(&reader,cr,v,w,h,0))continue;
      /* Alternate a subtle cool/warm fill; outlines convey the actual
       * political and maritime boundary rather than ideal solar bands. */
      const gboolean warm=((int)floor(offset+14.))%2;
      cairo_set_source_rgba(cr,warm?.86:.30,warm?.59:.69,warm?.25:.90,.13);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr,.08,.11,.16,.70);
      cairo_set_line_width(cr,2.);
      cairo_stroke_preserve(cr);
      cairo_set_source_rgba(cr,.72,.84,.95,.86);
      cairo_set_line_width(cr,.8);
      cairo_stroke(cr);
   }
   cairo_new_path(cr);
   cairo_restore(cr);
   sqlite3_finalize(q);
}
/* A screen-space rail keeps labels above the geography rather than
 * scattered over cities and decoder spots. Prefer whole-hour labels at
 * world zoom; fractional offsets appear whenever there is room. */
static void map_timezones_labels_draw(MapView *v,cairo_t *cr,int w,int h) {
   sqlite3 *db=map_timezone_db(v,NULL);
   if(!db || w<=0 || h<=0)return;
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(db,
      "SELECT zone,lon FROM rr_timezone_labels ORDER BY (zone!=CAST(zone AS INTEGER)),zone",
      -1,&q,NULL)!=SQLITE_OK)return;
   const double period=w*v->zoom;
   const double font=map_label_font(v,10.);
   double px,north_y;
   project(v,0.,90.,w,h,&px,&north_y);
   const double top=MAX(0.,north_y)+2.;
   const double row_h=font+7.;
   if(period<=0. || top+2.*row_h>=h) {
      sqlite3_finalize(q);
      return;
   }
   struct {double left,right;unsigned row;} used[128];
   unsigned count=0;
   cairo_save(cr);
   cairo_set_font_size(cr,font);
   while(count<G_N_ELEMENTS(used) && sqlite3_step(q)==SQLITE_ROW) {
      const double offset=sqlite3_column_double(q,0);
      const double lon=sqlite3_column_double(q,1);
      if(!isfinite(offset)||offset< -14.||offset>14.||
         !isfinite(lon)||fabs(lon)>180.)continue;
      const int minutes=(int)lround(offset*60.);
      char label[24];
      if(abs(minutes)%60)
         g_snprintf(label,sizeof(label),"UTC%c%d:%02d",minutes<0?'-':'+',
                    abs(minutes)/60,abs(minutes)%60);
      else
         g_snprintf(label,sizeof(label),"UTC%+d",minutes/60);
      double x,y;
      project(v,lon,0.,w,h,&x,&y);
      x=w/2.+remainder(x-w/2.,period);
      cairo_text_extents_t ext;
      cairo_text_extents(cr,label,&ext);
      const double left=x-ext.width/2.-4.,right=x+ext.width/2.+4.;
      if(left<0. || right>w)continue;
      unsigned row=0;
      for(;row<2;row++) {
         gboolean collision=FALSE;
         for(unsigned j=0;j<count;j++)
            if(used[j].row==row && left<used[j].right+3. && right+3.>used[j].left) {
               collision=TRUE;break;
            }
         if(!collision)break;
      }
      if(row==2)continue;
      used[count].left=left;used[count].right=right;used[count++].row=row;
      const double baseline=top+row*row_h+font+2.;
      cairo_set_source_rgba(cr,.04,.07,.11,.90);
      cairo_rectangle(cr,left,top+row*row_h,right-left,row_h-1.);
      cairo_fill(cr);
      cairo_set_source_rgba(cr,.84,.92,1.,1.);
      cairo_move_to(cr,x-ext.width/2.-ext.x_bearing,baseline);
      cairo_show_text(cr,label);
   }
   cairo_restore(cr);
   sqlite3_finalize(q);
}
static void map_reference_latitudes_draw(MapView *v,cairo_t *cr,int w,int h) {
   static const struct {double lat;const char *label;} lines[]={
      {0.,"Equator"},{23.436,"Tropic of Cancer"},
      {-23.436,"Tropic of Capricorn"},
      {66.564,"Arctic Circle"},{-66.564,"Antarctic Circle"}};
   cairo_save(cr);
   for(guint i=0;i<G_N_ELEMENTS(lines);i++) {
      double x0,y0,x1,y1;
      project(v,-180.,lines[i].lat,w,h,&x0,&y0);
      project(v,180.,lines[i].lat,w,h,&x1,&y1);
      cairo_set_source_rgba(cr,.72,.77,.81,.48);
      cairo_set_line_width(cr,i==0?1.5:1.);
      const double dash[]={5.,5.};
      cairo_set_dash(cr,dash,2,0.);
      cairo_move_to(cr,x0,y0);
      cairo_line_to(cr,x1,y1);
      cairo_stroke(cr);
      cairo_set_dash(cr,NULL,0,0.);
      if(v->zoom>=1.5) {
         cairo_set_source_rgba(cr,.91,.94,.96,.8);
         cairo_set_font_size(cr,map_label_font(v,9.));
         cairo_move_to(cr,x0+10.,y0-4.);
         cairo_show_text(cr,lines[i].label);
      }
   }
   cairo_restore(cr);
}

/* NOAA NDBC latest_obs.txt provides *measured* water temperature (WTMP),
 * distinct from the satellite-interpolated sea-surface-temperature raster.
 * Never manufacture an observation from missing "MM" fields. */
#define MAP_NDBC_SST_URL "https://www.ndbc.noaa.gov/data/latest_obs/latest_obs.txt"
static gchar *map_sea_points_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "ndbc-water-temperature.txt",NULL);
}
static gboolean map_sea_temp_number(const char *s,double *value) {
   if(!s || !*s || !strcmp(s,"MM"))return FALSE;
   char *end=NULL;
   const double n=g_ascii_strtod(s,&end);
   if(s==end || !end || *end || !isfinite(n))return FALSE;
   *value=n;
   return TRUE;
}
static GArray *map_sea_points_parse(const char *text,gsize bytes) {
   if(!text || bytes>512u*1024u)return NULL;
   GArray *found=g_array_new(FALSE,FALSE,sizeof(MapSeaPoint));
   gchar **lines=g_strsplit(text,"\n",0);
   for(guint i=0;lines[i] && found->len<2000;i++) {
      if(!*lines[i] || *lines[i]=='#' || strlen(lines[i])>512)continue;
      gchar **parts=g_strsplit_set(lines[i]," \t\r",0);
      const char *fields[24]={0};
      guint count=0;
      for(guint j=0;parts[j] && count<G_N_ELEMENTS(fields);j++)
         if(*parts[j])fields[count++]=parts[j];
      if(count>=19 && strlen(fields[0])<20) {
         MapSeaPoint item={0};
         double lat,lon,celsius;
         if(map_sea_temp_number(fields[1],&lat) &&
            map_sea_temp_number(fields[2],&lon) &&
            map_sea_temp_number(fields[18],&celsius) &&
            fabs(lat)<=90. && fabs(lon)<=180. &&
            celsius>=-3. && celsius<=45.) {
            const int year=atoi(fields[3]),month=atoi(fields[4]);
            const int day=atoi(fields[5]),hour=atoi(fields[6]);
            const int minute=atoi(fields[7]);
            GDateTime *dt=(year>=2000 && year<=2100 && month>=1 && month<=12 &&
               day>=1 && day<=31 && hour>=0 && hour<=23 &&
               minute>=0 && minute<=59)?
               g_date_time_new_utc(year,month,day,hour,minute,0.):NULL;
            if(dt) {
               item.lat=lat;item.lon=lon;item.celsius=celsius;
               item.observed_at=g_date_time_to_unix(dt);
               g_strlcpy(item.id,fields[0],sizeof(item.id));
               g_array_append_val(found,item);
               g_date_time_unref(dt);
            }
         }
      }
      g_strfreev(parts);
   }
   g_strfreev(lines);
   return found;
}
static void map_sea_points_status_update(MapView *v) {
   if(!v->sea_points_status)return;
   const gint64 age=v->sea_points_updated?
      MAX((gint64)0,(gint64)time(NULL)-v->sea_points_updated):0;
   gchar *label=v->sea_points?
      g_strdup_printf("NOAA NDBC: %u water-temperature stations, %lld min old%s",
         v->sea_points->len,(long long)(age/60),
         age>21600?" (stale / hidden)":""):
      g_strdup("NOAA NDBC: awaiting water-temperature observations");
   gtk_label_set_text(GTK_LABEL(v->sea_points_status),label);
   g_free(label);
}
static gboolean map_sea_points_accept(MapView *v,const char *data,gsize size,
                                      gint64 updated) {
   if(!v || !data || size>512u*1024u)return FALSE;
   GArray *parsed=map_sea_points_parse(data,size);
   if(!parsed || parsed->len==0) {
      if(parsed)g_array_unref(parsed);
      return FALSE;
   }
   if(v->sea_points)g_array_unref(v->sea_points);
   v->sea_points=parsed;
   v->sea_points_updated=updated;
   map_sea_points_status_update(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   return TRUE;
}
static void map_sea_points_received(GObject *source,GAsyncResult *result,
                                    gpointer unused) {
   (void)unused;
   GBytes *output=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean good=g_subprocess_communicate_finish(G_SUBPROCESS(source),result,
                                                  &output,&errors,&error);
   MapView *v=&map_view;
   v->sea_points_fetching=FALSE;
   if(!v->sea_points_stopping && good &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) && output) {
      gsize length=0;
      const char *data=g_bytes_get_data(output,&length);
      if(length<=512u*1024u) {
         gchar *body=g_strndup(data,length);
         if(map_sea_points_accept(v,body,length,(gint64)time(NULL))) {
            gchar *path=map_sea_points_cache_path();
            gchar *dir=g_path_get_dirname(path);
            if(g_mkdir_with_parents(dir,0700)==0)
               (void)g_file_set_contents_full(path,body,length,
                  G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
            g_free(dir);g_free(path);
         }
         g_free(body);
      }
   }
   if(output)g_bytes_unref(output);
   if(errors)g_bytes_unref(errors);
   g_clear_error(&error);
   if(!v->sea_points_stopping)map_sea_points_status_update(v);
}
static void map_sea_points_load_cache(MapView *v) {
   gchar *path=map_sea_points_cache_path(),*body=NULL;
   gsize bytes=0;
   GStatBuf info={0};
   if(g_stat(path,&info)==0 && info.st_size>=0 &&
      info.st_size<=512*1024 &&
      g_file_get_contents(path,&body,&bytes,NULL))
      (void)map_sea_points_accept(v,body,bytes,info.st_mtime);
   g_free(body);g_free(path);
}
static gboolean map_sea_points_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(v->sea_points_stopping || v->sea_points_fetching ||
      !v->layer_visible[MAP_SEA_TEMP_POINTS])return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   const gint64 interval=(gint64)v->layer_refresh_min[MAP_SEA_TEMP_POINTS]*60;
   if((v->sea_points_attempt && now-v->sea_points_attempt<interval) ||
      (v->sea_points_updated && now-v->sea_points_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","524288",MAP_NDBC_SST_URL,NULL};
   GError *error=NULL;
   GSubprocess *proc=g_subprocess_newv(argv,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->sea_points_attempt=now;
   if(proc) {
      v->sea_points_fetching=TRUE;
      g_subprocess_communicate_async(proc,NULL,NULL,map_sea_points_received,NULL);
      g_object_unref(proc);
   }
   g_clear_error(&error);
   return G_SOURCE_CONTINUE;
}
/* A continuous blue-cyan-green-yellow-red palette for measured station SST.
 * This is colored observational data, not a spatial interpolation of buoys. */
static GdkRGBA map_sea_temp_color(double celsius) {
   const GdkRGBA colors[]={
      { .red=.18,.green=.30,.blue=.82,.alpha=1.},
      { .red=.12,.green=.72,.blue=.85,.alpha=1.},
      { .red=.34,.green=.82,.blue=.46,.alpha=1.},
      { .red=.98,.green=.77,.blue=.24,.alpha=1.},
      { .red=.94,.green=.29,.blue=.22,.alpha=1.}};
   const double scaled=CLAMP((celsius+2.)/34.,0.,1.)*4.;
   const guint index=MIN(3u,(guint)scaled);
   const double fraction=scaled-index;
   return (GdkRGBA){
      .red=colors[index].red+(colors[index+1].red-colors[index].red)*fraction,
      .green=colors[index].green+(colors[index+1].green-colors[index].green)*fraction,
      .blue=colors[index].blue+(colors[index+1].blue-colors[index].blue)*fraction,
      .alpha=1.};
}
/* Screen-space thinning prevents coastal buoy clusters from covering ham
 * decodes at world zoom.  Only the drawing is thinned; source data remains
 * intact for station hit-testing and details. */
static void map_sea_points_draw(MapView *v,cairo_t *cr,int w,int h) {
   if(!v->sea_points || !v->sea_points_updated ||
      (gint64)time(NULL)-v->sea_points_updated>21600 || w<=0 || h<=0)return;
   const gint64 now=(gint64)time(NULL);
   const int spacing=v->zoom<2.5?52:v->zoom<5.?34:v->zoom<8.?20:0;
   const int cols=spacing?(w+spacing-1)/spacing:0;
   const int rows=spacing?(h+spacing-1)/spacing:0;
   guint8 *occupied=spacing?g_malloc0((gsize)cols*rows):NULL;
   cairo_save(cr);
   for(guint i=0;i<v->sea_points->len;i++) {
      const MapSeaPoint *p=&g_array_index(v->sea_points,MapSeaPoint,i);
      if(p->observed_at>now+600 || now-p->observed_at>21600)continue;
      double x,y;
      project(v,p->lon,p->lat,w,h,&x,&y);
      if(x<0.||x>=w||y<0.||y>=h)continue;
      if(occupied) {
         const int cell_x=MIN(cols-1,(int)x/spacing);
         const int cell_y=MIN(rows-1,(int)y/spacing);
         guint8 *cell=&occupied[(gsize)cell_y*cols+cell_x];
         if(*cell)continue;
         *cell=1;
      }
      /* A slim thermometer/temperature bar, never a decoder spot shape. */
      const double scale=map_marker_draw_scale(v);
      const double size=MAX(4.,5.*scale);
      map_source(cr,map_sea_temp_color(p->celsius),.95);
      cairo_rectangle(cr,x-size*.28,y-size,size*.56,size*2.);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr,.03,.08,.15,.95);
      cairo_set_line_width(cr,1.);
      cairo_stroke(cr);
      cairo_move_to(cr,x+size*.45,y-size*.65);
      cairo_line_to(cr,x+size*.9,y-size*.65);
      cairo_move_to(cr,x+size*.45,y);
      cairo_line_to(cr,x+size*.9,y);
      cairo_move_to(cr,x+size*.45,y+size*.65);
      cairo_line_to(cr,x+size*.9,y+size*.65);
      cairo_stroke(cr);
      if(v->zoom>=5.) {
         char label[48];
         if(v->measure_metric)
            g_snprintf(label,sizeof(label),"%.1f°C",p->celsius);
         else g_snprintf(label,sizeof(label),"%.1f°F",p->celsius*1.8+32.);
         cairo_set_font_size(cr,map_label_font(v,9.));
         cairo_set_source_rgba(cr,.95,.97,.99,.95);
         cairo_move_to(cr,x+size+4.,y+3.);
         cairo_show_text(cr,label);
      }
   }
   cairo_restore(cr);
   g_free(occupied);
}
/* One integrated land-temperature layer: the global model field is
 * clipped to Natural Earth land polygons; real METAR thermometer points
 * share the same layer and never form an invented interpolation surface. */
static void map_land_temperature_draw(MapView *v,cairo_t *cr,int w,int h) {
   if(v->wms_surface[4] && v->wms_updated[4] &&
      (gint64)time(NULL)-v->wms_updated[4]<=43200) {
      const int edition=v->data[1]?1:v->data[0]?0:-1;
      if(edition>=0) {
         char sql[128];
         g_snprintf(sql,sizeof(sql),"SELECT AsBinary(geometry) FROM ne%d_land",
                    edition?50:110);
         sqlite3_stmt *stmt=NULL;
         if(sqlite3_prepare_v2(v->data[edition],sql,-1,&stmt,NULL)==SQLITE_OK) {
            cairo_save(cr);
            cairo_set_fill_rule(cr,CAIRO_FILL_RULE_EVEN_ODD);
            cairo_new_path(cr);
            while(sqlite3_step(stmt)==SQLITE_ROW) {
               const guint8 *blob=sqlite3_column_blob(stmt,0);
               const int length=sqlite3_column_bytes(stmt,0);
               if(blob && length>0) {
                  Reader reader={blob,(size_t)length,0};
                  (void)geometry(&reader,cr,v,w,h,0);
               }
            }
            sqlite3_finalize(stmt);
            cairo_clip(cr);
            map_wms_draw(v,cr,w,h,4);
            cairo_restore(cr);
         }
      }
   }
   if(!v->metar_snapshot || !v->metar_updated ||
      (gint64)time(NULL)-v->metar_updated>10800)return;
   cairo_save(cr);
   const double stops[]={-30.,-5.,12.,27.,45.};
   const GdkRGBA shades[]={
      {.red=.21,.green=.26,.blue=.76,.alpha=1.},
      {.red=.14,.green=.66,.blue=.93,.alpha=1.},
      {.red=.38,.green=.83,.blue=.56,.alpha=1.},
      {.red=.98,.green=.79,.blue=.22,.alpha=1.},
      {.red=.91,.green=.24,.blue=.20,.alpha=1.}};
   for(guint i=0;i<v->metar_snapshot->stations->len;i++) {
      const rr_map_metar_station_t *station=&g_array_index(
         v->metar_snapshot->stations,rr_map_metar_station_t,i);
      if(!station->has_temperature)continue;
      double x,y;
      project(v,station->longitude,station->latitude,w,h,&x,&y);
      if(x< -40.||x>w+40.||y< -40.||y>h+40.)continue;
      const double t=station->temperature_c;
      guint k=0;
      while(k<3 && t>stops[k+1])k++;
      const double f=CLAMP((t-stops[k])/(stops[k+1]-stops[k]),0.,1.);
      GdkRGBA color={
         .red=shades[k].red+(shades[k+1].red-shades[k].red)*f,
         .green=shades[k].green+(shades[k+1].green-shades[k].green)*f,
         .blue=shades[k].blue+(shades[k+1].blue-shades[k].blue)*f,
         .alpha=1.};
      /* Land station: thermometer with bulb and stem, not FT8 circle. */
      const double radius=MAX(3.5,5.5*map_marker_draw_scale(v));
      cairo_new_path(cr);
      cairo_move_to(cr,x,y-radius*1.6);
      cairo_line_to(cr,x,y+radius*.35);
      cairo_set_source_rgba(cr,.06,.11,.15,.95);
      cairo_set_line_width(cr,MAX(3.,radius*.75));
      cairo_stroke_preserve(cr);
      map_source(cr,color,.98);
      cairo_set_line_width(cr,MAX(1.5,radius*.42));
      cairo_stroke(cr);
      cairo_new_path(cr);
      cairo_arc(cr,x,y+radius*.7,radius*.55,0.,2.*M_PI);
      map_source(cr,color,.98);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr,.06,.11,.15,.95);
      cairo_set_line_width(cr,1.);
      cairo_stroke(cr);
      if(v->zoom>=2.3) {
         char label[40];
         if(v->measure_metric)g_snprintf(label,sizeof(label),"%.0f°C",t);
         else g_snprintf(label,sizeof(label),"%.0f°F",t*1.8+32.);
         cairo_set_font_size(cr,map_label_font(v,9.));
         cairo_set_source_rgba(cr,.97,.98,.99,.96);
         cairo_move_to(cr,x+radius+3.,y+3.);
         cairo_show_text(cr,label);
      }
   }
   cairo_restore(cr);
}
static gboolean map_sea_points_context(GtkWidget *widget,
                                         GdkEventButton *event,gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      !v->layer_visible[MAP_SEA_TEMP_POINTS] || !v->sea_points ||
      (gint64)time(NULL)-v->sea_points_updated>21600)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const MapSeaPoint *best=NULL;
   double nearest=14.*14.;
   for(guint i=0;i<v->sea_points->len;i++) {
      const MapSeaPoint *p=&g_array_index(v->sea_points,MapSeaPoint,i);
      double x,y;
      project(v,p->lon,p->lat,w,h,&x,&y);
      double dx=x-event->x;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      const double dy=y-event->y,dist=dx*dx+dy*dy;
      if(dist<nearest){nearest=dist;best=p;}
   }
   if(!best)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *detail=g_strdup_printf("NDBC %s: %.1f°C",
                                best->id,best->celsius);
   map_marker_details_menu_add(menu,detail,best->lat,best->lon,NULL);
   g_free(detail);
   gchar *heading=g_strdup_printf("NOAA NDBC: %s",best->id);
   GtkWidget *label=gtk_menu_item_new_with_label(heading);
   gtk_widget_set_sensitive(label,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
   g_free(heading);
   gchar *temperature=g_strdup_printf("Water: %.1f°C (%.1f°F)",
                                      best->celsius,best->celsius*1.8+32.);
   label=gtk_menu_item_new_with_label(temperature);
   gtk_widget_set_sensitive(label,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
   g_free(temperature);
   GDateTime *dt=g_date_time_new_from_unix_utc(best->observed_at);
   gchar *when=dt?g_date_time_format(dt,"%Y-%m-%d %H:%M UTC"):
                   g_strdup("Unknown observation time");
   label=gtk_menu_item_new_with_label(when);
   gtk_widget_set_sensitive(label,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),label);
   if(dt)g_date_time_unref(dt);
   g_free(when);
   g_signal_connect_swapped(menu,"selection-done",
      G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
/* Public USGS last-24h earthquake epicenters, not ShakeMap intensities.
 * Headless JSON parser and bounded retained cache; surface magnitudes are
 * labels rather than a prediction of felt shaking. */
#define MAP_USGS_QUAKE_URL "https://earthquake.usgs.gov/earthquakes/feed/v1.0/summary/2.5_day.geojson"
static gchar *map_quakes_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "usgs-quakes-day.geojson",NULL);
}


/* PSK Reporter is queried only for our configured station callsign. No
 * network-wide scrape. The documented service limit is >=5 minutes.
 * The retrieved path endpoints are Maidenhead grid centers. */
typedef struct { gchar *body; gchar call[40]; gint64 stamp; } MapPskJob;
static void map_psk_job_free(gpointer ptr) {
   MapPskJob *j=ptr;g_free(j->body);g_free(j);
}
static gchar *map_psk_cache_path(const char *call) {
   gchar *safe=g_strdup(call);
   for(char *p=safe;*p;p++)
      if(!g_ascii_isalnum(*p))*p='_';
   gchar *name=g_strdup_printf("pskreporter-%s.xml",safe);
   gchar *path=g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",name,NULL);
   g_free(name);g_free(safe);return path;
}
static void map_psk_worker(GTask *task,gpointer object,gpointer data,
                           GCancellable *cancel) {
   (void)object;(void)cancel;
   MapPskJob *j=data;
   rr_map_psk_t *parsed=j->body?
      rr_map_psk_parse(j->body,strlen(j->body),(gint64)time(NULL),j->call):NULL;
   if(parsed) {
      gchar *path=map_psk_cache_path(j->call);
      gchar *dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0 && j->stamp==0)
         (void)g_file_set_contents_full(path,j->body,-1,
                 G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(dir);g_free(path);
   }
   g_task_return_pointer(task,parsed,(GDestroyNotify)rr_map_psk_free);
}
static void map_psk_parsed(GObject *object,GAsyncResult *result,gpointer unused) {
   (void)object;(void)unused;
   MapPskJob *job=g_task_get_task_data(G_TASK(result));
   rr_map_psk_t *parsed=g_task_propagate_pointer(G_TASK(result),NULL);
   map_view.psk_fetching=FALSE;
   if(map_view.psk_stopping || g_ascii_strcasecmp(map_view.psk_call,job->call) ||
      (job->stamp && map_view.psk_updated>job->stamp)) {
      rr_map_psk_free(parsed);return;
   }
   if(parsed) {
      rr_map_psk_free(map_view.psk_snapshot);
      map_view.psk_snapshot=parsed;
      map_view.psk_updated=job->stamp?job->stamp:(gint64)time(NULL);
      if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
   }
}
static void map_psk_received(GObject *source,GAsyncResult *result,gpointer unused) {
   (void)unused;
   gchar *body=NULL,*err=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(
      G_SUBPROCESS(source),result,&body,&err,&error);
   if(ok && g_subprocess_get_successful(G_SUBPROCESS(source)) &&
      body && strlen(body)<=1024*1024 && !map_view.psk_stopping) {
      MapPskJob *job=g_new0(MapPskJob,1);
      job->body=g_steal_pointer(&body);
      g_strlcpy(job->call,map_view.psk_call,sizeof(job->call));
      GTask *task=g_task_new(NULL,NULL,map_psk_parsed,NULL);
      g_task_set_task_data(task,job,map_psk_job_free);
      g_task_run_in_thread(task,map_psk_worker);
      g_object_unref(task);
   } else {
      map_view.psk_fetching=FALSE;
      g_debug("map: PSK Reporter unavailable: %s",
              error?error->message:err?err:"HTTP failure");
   }
   g_free(body);g_free(err);g_clear_error(&error);
}
static gboolean map_psk_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(v->psk_stopping || !v->layer_visible[MAP_PSKREPORTER] ||
      v->psk_fetching || !v->own_call[0])return G_SOURCE_CONTINUE;
   /* Switching stations invalidates the source identity and cache. */
   if(g_ascii_strcasecmp(v->psk_call,v->own_call)) {
      rr_map_psk_free(v->psk_snapshot);v->psk_snapshot=NULL;
      g_strlcpy(v->psk_call,v->own_call,sizeof(v->psk_call));
      v->psk_updated=v->psk_attempt=0;
   }
   gint64 now=(gint64)time(NULL);
   const gint64 interval=MAX(300,(gint64)v->layer_refresh_min[MAP_PSKREPORTER]*60);
   if((v->psk_attempt && now-v->psk_attempt<interval) ||
      (v->psk_updated && now-v->psk_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   gchar *field=g_strdup_printf("callsign=%s",v->psk_call);
   const gchar *const argv[]={"curl","--fail","--silent","--show-error",
       "--location","--proto","=https","--proto-redir","=https",
       "--max-time","20","--max-filesize","1048576",
       "--get","--data-urlencode",field,
       "--data","flowStartSeconds=-3600&rptlimit=400&rronly=1&noactive=1",
       "https://retrieve.pskreporter.info/query",NULL};
   GError *error=NULL;
   GSubprocess *p=g_subprocess_newv(argv,
       G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->psk_attempt=now;
   if(p) {
      v->psk_fetching=TRUE;
      g_subprocess_communicate_utf8_async(p,NULL,NULL,map_psk_received,NULL);
      g_object_unref(p);
   } else {
      g_debug("map: PSK Reporter fetch launch failed: %s",
         error?error->message:"unknown");
      g_clear_error(&error);
   }
   g_free(field);
   return G_SOURCE_CONTINUE;
}
static void map_psk_load_cache(MapView *v) {
   if(!v->own_call[0])return;
   g_strlcpy(v->psk_call,v->own_call,sizeof(v->psk_call));
   gchar *path=map_psk_cache_path(v->own_call);
   GStatBuf st={0};
   gchar *body=NULL;
   if(g_stat(path,&st)==0 && st.st_size>=20 && st.st_size<=1024*1024 &&
      (gint64)time(NULL)-st.st_mtime<3600 &&
      g_file_get_contents(path,&body,NULL,NULL)) {
      MapPskJob *job=g_new0(MapPskJob,1);
      job->body=body;job->stamp=st.st_mtime;
      g_strlcpy(job->call,v->own_call,sizeof(job->call));
      GTask *task=g_task_new(NULL,NULL,map_psk_parsed,NULL);
      g_task_set_task_data(task,job,map_psk_job_free);
      g_task_run_in_thread(task,map_psk_worker);
      g_object_unref(task);
   } else g_free(body);
   g_free(path);
}
static void map_psk_draw(MapView *v,cairo_t *cr,int w,int h) {
   gint64 now=(gint64)time(NULL);
   if(!v->psk_snapshot || !v->psk_updated || now-v->psk_updated>3600)return;
   cairo_save(cr);
   cairo_set_line_width(cr,MAX(1.,v->spot_line_width*.85));
   for(guint i=0;i<v->psk_snapshot->paths->len;i++) {
      rr_map_psk_path_t *p=&g_array_index(v->psk_snapshot->paths,rr_map_psk_path_t,i);
      if(now-p->reported_at>3600 || p->reported_at>now+300)continue;
      double x1,y1,x2,y2;
      project(v,p->sender_lon,p->sender_lat,w,h,&x1,&y1);
      project(v,p->receiver_lon,p->receiver_lat,w,h,&x2,&y2);
      const double period=w*v->zoom;
      if(period>0.) {
         x1+=round((w*.5-x1)/period)*period;
         x2+=round((x1-x2)/period)*period;
      }
      if(fabs(x1-x2)>w*v->zoom*.5)continue;
      double opacity=CLAMP(1.-(double)(now-p->reported_at)/3600.,.12,.8);
      cairo_set_source_rgba(cr,.4,.86,.95,opacity);
      cairo_move_to(cr,x1,y1);cairo_line_to(cr,x2,y2);cairo_stroke(cr);
   }
   cairo_restore(cr);
}

/* POTA activator positions are approximate PARK locations, not operator GPS.
 * The source is keyless but unofficial: respect a 5-minute request floor. */
static gchar *map_pota_cache_path(void) {
   return g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",
                           "pota-activators.json",NULL);
}
typedef struct {
   gchar *body;
   gboolean cached;
   gint64 timestamp;
} MapPotaJob;
static void map_pota_job_free(gpointer data) {
   MapPotaJob *job=data;
   g_free(job->body);g_free(job);
}
static void map_pota_worker(GTask *task,gpointer object,gpointer user,
                            GCancellable *cancel) {
   (void)object;(void)cancel;
   MapPotaJob *job=user;
   if(job->cached) {
      gchar *path=map_pota_cache_path();
      GStatBuf info={0};
      if(g_stat(path,&info)==0 && info.st_size>=2 &&
         info.st_size<=2*1024*1024 &&
         g_file_get_contents(path,&job->body,NULL,NULL))
         job->timestamp=info.st_mtime;
      g_free(path);
   }
   rr_map_pota_t *result=job->body?
      rr_map_pota_parse(job->body,strlen(job->body),
        job->cached?job->timestamp:(gint64)time(NULL)):NULL;
   if(result && !job->cached) {
      gchar *path=map_pota_cache_path();
      gchar *directory=g_path_get_dirname(path);
      if(g_mkdir_with_parents(directory,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
                G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(directory);g_free(path);
   }
   g_task_return_pointer(task,result,(GDestroyNotify)rr_map_pota_free);
}
static void map_pota_parsed(GObject *object,GAsyncResult *result,gpointer user) {
   (void)object;(void)user;
   MapPotaJob *job=g_task_get_task_data(G_TASK(result));
   rr_map_pota_t *snapshot=g_task_propagate_pointer(G_TASK(result),NULL);
   if(!job->cached)map_view.pota_fetching=FALSE;
   if(map_view.pota_stopping ||
      (job->cached && map_view.pota_updated>=job->timestamp)) {
      rr_map_pota_free(snapshot);
      return;
   }
   if(snapshot) {
      rr_map_pota_free(map_view.pota_snapshot);
      map_view.pota_snapshot=snapshot;
      map_view.pota_updated=job->cached?job->timestamp:(gint64)time(NULL);
      if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
   }
}
static void map_pota_received(GObject *source,GAsyncResult *result,gpointer user) {
   (void)user;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   const gboolean ok=g_subprocess_communicate_utf8_finish(
       G_SUBPROCESS(source),result,&body,&errors,&error);
   if(!map_view.pota_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) &&
      body && strlen(body)<=2*1024*1024) {
      MapPotaJob *job=g_new0(MapPotaJob,1);
      job->body=g_steal_pointer(&body);
      GTask *task=g_task_new(NULL,NULL,map_pota_parsed,NULL);
      g_task_set_task_data(task,job,map_pota_job_free);
      g_task_run_in_thread(task,map_pota_worker);
      g_object_unref(task);
   } else {
      map_view.pota_fetching=FALSE;
      g_debug("map: POTA spots unavailable: %s",
              error?error->message:errors?errors:"empty response");
   }
   g_free(body);g_free(errors);g_clear_error(&error);
}
static gboolean map_pota_refresh(gpointer user) {
   (void)user;
   MapView *v=&map_view;
   if(!v->layer_visible[MAP_POTA] || v->pota_stopping ||
      v->pota_fetching)return G_SOURCE_CONTINUE;
   const gint64 now=(gint64)time(NULL);
   const gint64 interval=MAX((gint64)300,
                           (gint64)v->layer_refresh_min[MAP_POTA]*60);
   if((v->pota_attempt && now-v->pota_attempt<interval) ||
      (v->pota_updated && now-v->pota_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const gchar *const argv[]={"curl","--fail","--silent","--show-error",
       "--location","--proto","=https","--proto-redir","=https",
       "--max-time","20","--max-filesize","2097152",
       "--header","Accept: application/json",
       "--header","User-Agent: RustyRig/1.2.1",
       "https://api.pota.app/spot/activator",NULL};
   GError *error=NULL;
   GSubprocess *process=g_subprocess_newv(argv,
       G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(process) {
      v->pota_attempt=now;v->pota_fetching=TRUE;
      g_subprocess_communicate_utf8_async(process,NULL,NULL,map_pota_received,NULL);
      g_object_unref(process);
   } else {
      v->pota_attempt=now;
      g_debug("map: POTA request failed: %s",
              error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_pota_load_cache(void) {
   MapPotaJob *job=g_new0(MapPotaJob,1);
   job->cached=TRUE;
   GTask *task=g_task_new(NULL,NULL,map_pota_parsed,NULL);
   g_task_set_task_data(task,job,map_pota_job_free);
   g_task_run_in_thread(task,map_pota_worker);
   g_object_unref(task);
}
static void map_pota_draw(MapView *v,cairo_t *cr,int width,int height) {
   const gint64 now=(gint64)time(NULL);
   if(!v->pota_snapshot || !v->pota_updated ||
      now-v->pota_updated>900)return;
   cairo_save(cr);
   guint drawn=0;
   GHashTable *occupied=g_hash_table_new(g_direct_hash,g_direct_equal);
   const guint spacing=v->zoom<3.?58:38;
   for(guint i=0;i<v->pota_snapshot->spots->len && drawn<320;i++) {
      const rr_map_pota_spot_t *spot=&g_array_index(
          v->pota_snapshot->spots,rr_map_pota_spot_t,i);
      if(now>spot->expires_at || now-spot->observed_at>3600)continue;
      double x,y;
      project(v,spot->longitude,spot->latitude,width,height,&x,&y);
      const double period=width*v->zoom;
      if(period>0.)x+=round((width*.5-x)/period)*period;
      if(x< -24. || x>width+24. || y< -24. || y>height+24.)continue;
      guint col=(guint)MAX(0.,floor((x+24.)/spacing));
      guint row=(guint)MAX(0.,floor((y+24.)/spacing));
      guint key=row*65536u+col+1u;
      if(g_hash_table_contains(occupied,GUINT_TO_POINTER(key)))continue;
      g_hash_table_add(occupied,GUINT_TO_POINTER(key));
      double radius=6.*map_marker_draw_scale(v);
      /* Park placard has a rounded canopy; avoid the PSK square. */
      cairo_new_path(cr);
      cairo_move_to(cr,x-radius,y+radius);
      cairo_line_to(cr,x-radius,y-radius*.35);
      cairo_curve_to(cr,x-radius,y-radius*1.55,x+radius,y-radius*1.55,x+radius,y-radius*.35);
      cairo_line_to(cr,x+radius,y+radius);
      cairo_close_path(cr);
      cairo_set_source_rgba(cr,.11,.52,.29,.96);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr,.95,.91,.54,.95);
      cairo_set_line_width(cr,1.2);cairo_stroke(cr);
      cairo_set_source_rgba(cr,1.,1.,.92,.97);
      cairo_set_font_size(cr,map_label_font(v,9.));
      cairo_move_to(cr,x-radius*.48,y+radius*.45);
      cairo_show_text(cr,"P");
      if(v->zoom>=2.5) {
         cairo_move_to(cr,x+radius+4.,y-radius*.2);
         cairo_show_text(cr,spot->call);
      }
      drawn++;
   }
   g_hash_table_unref(occupied);
   cairo_restore(cr);
}


static void map_qrz_call_lookup(const char *call);
static void map_pota_qrz_action(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *call=g_object_get_data(G_OBJECT(item),"pota-call");
   if(call)map_qrz_call_lookup(call);
}
/* Right-click POTA reports show park identity and spot age. Park coordinates
 * are approximate reference points, never a claimed activator GPS fix. */
static gboolean map_pota_context(GtkWidget *widget,GdkEventButton *event,
                                 gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   const gint64 now=(gint64)time(NULL);
   if(event->button!=GDK_BUTTON_SECONDARY ||
      !v->layer_visible[MAP_POTA] || !v->pota_snapshot ||
      now-v->pota_updated>900)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const rr_map_pota_spot_t *best=NULL;
   double nearest=14.*14.;
   for(guint i=0;i<v->pota_snapshot->spots->len;i++) {
      const rr_map_pota_spot_t *spot=&g_array_index(
          v->pota_snapshot->spots,rr_map_pota_spot_t,i);
      if(now>spot->expires_at || now-spot->observed_at>3600)continue;
      double x,y;
      project(v,spot->longitude,spot->latitude,w,h,&x,&y);
      double dx=x-event->x;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      const double dy=y-event->y;
      const double d=dx*dx+dy*dy;
      if(d<nearest){nearest=d;best=spot;}
   }
   if(!best)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *detail=g_strdup_printf("POTA %s: %s (%s)",
                                best->call,best->park,best->name);
   map_marker_details_menu_add_callbook(menu,detail,
                     best->latitude,best->longitude,NULL,best->call);
   g_free(detail);
   gchar *lines[]={
      g_strdup_printf("%s · %s",best->call,best->park),
      g_strdup_printf("%s",best->name),
      best->frequency_khz>0.?
         g_strdup_printf("%.3f MHz · %s",
             best->frequency_khz/1000.,best->mode):
         g_strdup_printf("Frequency unknown · %s",best->mode),
      g_strdup_printf("Spotted %lld min ago · %s (via POTA)",
         (long long)MAX((gint64)0,(now-best->observed_at)/60),
         best->source),
      g_strdup("Location is the POTA park reference, not the operator's GPS")
   };
   for(guint i=0;i<G_N_ELEMENTS(lines);i++) {
      GtkWidget *item=gtk_menu_item_new_with_label(lines[i]);
      gtk_widget_set_sensitive(item,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
      g_free(lines[i]);
   }
   GtkWidget *lookup=gtk_menu_item_new_with_label("Lookup on QRZ");
   g_object_set_data_full(G_OBJECT(lookup),"pota-call",
                          g_strdup(best->call),g_free);
   gtk_widget_set_sensitive(lookup,best->call[0] && rrclient_qrz_lookup_available());
   g_signal_connect(lookup,"activate",G_CALLBACK(map_pota_qrz_action),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),lookup);
   g_signal_connect_swapped(menu,"selection-done",
                            G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}

static void map_quakes_draw(MapView *v,cairo_t *cr,int width,int height) {
   if(!v->quakes_snapshot || !v->quakes_updated ||
      (gint64)time(NULL)-v->quakes_updated>7200)return;
   const gint64 now=(gint64)time(NULL);
   cairo_save(cr);
   for(guint i=0;i<v->quakes_snapshot->events->len;i++) {
      const rr_map_quake_t q=g_array_index(v->quakes_snapshot->events,
                                           rr_map_quake_t,i);
      if(q.origin_utc>now+300 || q.origin_utc<now-86400)continue;
      double x,y;
      project(v,q.longitude,q.latitude,width,height,&x,&y);
      if(x< -30. || x>width+30. || y< -30. || y>height+30.)continue;
      const double r=CLAMP(2.5+MAX(0.,q.magnitude)*1.5,3.,16.)*
                     map_marker_draw_scale(v);
      /* Quake: exposed seismic trace with vertical rails, not the
       * diamond reserved for WEFAX/SSTV decodes. */
      cairo_new_path(cr);
      cairo_move_to(cr,x-r,y-r*.65);
      cairo_line_to(cr,x-r,y+r*.65);
      cairo_move_to(cr,x+r,y-r*.65);
      cairo_line_to(cr,x+r,y+r*.65);
      cairo_set_source_rgba(cr,.08,.12,.17,.88);
      cairo_set_line_width(cr,MAX(2.,r*.35));
      cairo_stroke(cr);
      if(q.magnitude>=5.)cairo_set_source_rgba(cr,.99,.36,.30,.96);
      else if(q.magnitude>=3.)cairo_set_source_rgba(cr,1.,.71,.24,.96);
      else cairo_set_source_rgba(cr,.82,.88,.48,.94);
      cairo_set_line_width(cr,MAX(1.,r*.15));
      cairo_stroke(cr);
      /* Short zig-zag resembles a classic seismic trace, including at
       * reduced marker scales on standard-DPI displays. */
      const double trace=MAX(2.5,r*.62);
      cairo_new_path(cr);
      cairo_move_to(cr,x-trace,y);
      cairo_line_to(cr,x-trace*.6,y);
      cairo_line_to(cr,x-trace*.35,y-trace*.65);
      cairo_line_to(cr,x,y+trace*.65);
      cairo_line_to(cr,x+trace*.25,y-trace*.38);
      cairo_line_to(cr,x+trace*.48,y);
      cairo_line_to(cr,x+trace,y);
      cairo_set_line_width(cr,MAX(1.,r*.17));
      cairo_stroke(cr);
      if(v->zoom>=2.5 && q.magnitude>=3.) {
         char label[24];
         g_snprintf(label,sizeof(label),"M %.1f",q.magnitude);
         cairo_set_source_rgba(cr,1.,.93,.82,.95);
         cairo_set_font_size(cr,map_label_font(v,10.));
         cairo_move_to(cr,x+r+3.,y);
         cairo_show_text(cr,label);
      }
   }
   cairo_restore(cr);
}
static gboolean map_quakes_context(GtkWidget *widget,GdkEventButton *event,
                                   gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      !v->layer_visible[MAP_USGS_QUAKES] || !v->quakes_snapshot ||
      (gint64)time(NULL)-v->quakes_updated>7200)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const gint64 now=(gint64)time(NULL);
   const rr_map_quake_t *best=NULL;
   double distance=15.*15.;
   for(guint i=0;i<v->quakes_snapshot->events->len;i++) {
      rr_map_quake_t *q=&g_array_index(v->quakes_snapshot->events,rr_map_quake_t,i);
      if(q->origin_utc>now+300 || q->origin_utc<now-86400)continue;
      double x,y;
      project(v,q->longitude,q->latitude,w,h,&x,&y);
      double dx=x-event->x,dy=y-event->y;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      double d=dx*dx+dy*dy;
      if(d<distance){distance=d;best=q;}
   }
   if(!best)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *detail=g_strdup_printf("Earthquake M%.1f: %s",
                                best->magnitude,best->place);
   map_marker_details_menu_add(menu,detail,best->latitude,best->longitude,NULL);
   g_free(detail);
   gchar *description=g_strdup_printf("M %.1f — %s",best->magnitude,best->place);
   GtkWidget *item=gtk_menu_item_new_with_label(description);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(description);
   gchar *depth=isfinite(best->depth_km) ?
      g_strdup_printf("Depth: %.1f km",best->depth_km) :
      g_strdup("Depth: unavailable");
   item=gtk_menu_item_new_with_label(depth);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(depth);
   gchar *age=g_strdup_printf("Observed: %lld min ago · USGS",
      (long long)MAX((gint64)0,(now-best->origin_utc)/60));
   item=gtk_menu_item_new_with_label(age);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_free(age);
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static void map_quakes_status_update(MapView *v) {
   if(!v->quakes_status)return;
   if(!v->quakes_snapshot) {
      gtk_label_set_text(GTK_LABEL(v->quakes_status),"USGS: awaiting earthquake data");
      return;
   }
   gint64 age=MAX((gint64)0,(gint64)time(NULL)-v->quakes_updated);
   gchar *label=g_strdup_printf("USGS: %u events · %lld min old%s",
      v->quakes_snapshot->events->len,(long long)(age/60),
      age>7200?" · stale (hidden)":"");
   gtk_label_set_text(GTK_LABEL(v->quakes_status),label);
   g_free(label);
}
typedef struct {
   gchar *body;
   gboolean cached;
   gint64 timestamp;
} MapQuakesJob;
static void map_quakes_job_free(gpointer data) {
   MapQuakesJob *job=data;
   g_free(job->body);g_free(job);
}
static void map_quakes_worker(GTask *task,gpointer obj,gpointer user,GCancellable *cancel) {
   (void)obj;(void)cancel;
   MapQuakesJob *job=user;
   if(job->cached) {
      gchar *path=map_quakes_cache_path();
      GStatBuf stat_data;
      if(g_file_get_contents(path,&job->body,NULL,NULL) &&
         g_stat(path,&stat_data)==0)job->timestamp=stat_data.st_mtime;
      g_free(path);
   }
   rr_map_quakes_t *snapshot=job->body ?
      rr_map_quakes_parse(job->body,strlen(job->body)):NULL;
   if(snapshot && !job->cached) {
      gchar *path=map_quakes_cache_path(),*dir=g_path_get_dirname(path);
      if(g_mkdir_with_parents(dir,0700)==0)
         (void)g_file_set_contents_full(path,job->body,-1,
                G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
      g_free(path);g_free(dir);
   }
   g_task_return_pointer(task,snapshot,(GDestroyNotify)rr_map_quakes_free);
}
static void map_quakes_parsed(GObject *object,GAsyncResult *result,gpointer user) {
   (void)object;(void)user;
   MapQuakesJob *job=g_task_get_task_data(G_TASK(result));
   rr_map_quakes_t *snapshot=g_task_propagate_pointer(G_TASK(result),NULL);
   if(!job->cached)map_view.quakes_fetching=FALSE;
   if(map_view.quakes_stopping ||
      (job->cached && map_view.quakes_updated>=job->timestamp)) {
      rr_map_quakes_free(snapshot);return;
   }
   if(snapshot) {
      rr_map_quakes_free(map_view.quakes_snapshot);
      map_view.quakes_snapshot=snapshot;
      map_view.quakes_updated=job->cached?job->timestamp:(gint64)time(NULL);
      if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
   }
   map_quakes_status_update(&map_view);
}
static void map_quakes_received(GObject *source,GAsyncResult *result,gpointer user) {
   (void)user;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source),
                                  result,&body,&errors,&error);
   if(!map_view.quakes_stopping && ok &&
      g_subprocess_get_successful(G_SUBPROCESS(source)) && body) {
      MapQuakesJob *job=g_new0(MapQuakesJob,1);
      job->body=g_steal_pointer(&body);
      GTask *task=g_task_new(NULL,NULL,map_quakes_parsed,NULL);
      g_task_set_task_data(task,job,map_quakes_job_free);
      g_task_run_in_thread(task,map_quakes_worker);
      g_object_unref(task);
   } else {
      map_view.quakes_fetching=FALSE;
      g_debug("map: USGS feed unavailable: %s",
              error?error->message:errors?errors:"empty response");
   }
   g_clear_error(&error);
   g_free(body);g_free(errors);
}
static gboolean map_quakes_refresh(gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   map_quakes_status_update(v);
   if(!v->layer_visible[MAP_USGS_QUAKES] || v->quakes_fetching ||
      v->quakes_stopping)return G_SOURCE_CONTINUE;
   gint64 now=(gint64)time(NULL);
   gint64 interval=(gint64)v->layer_refresh_min[MAP_USGS_QUAKES]*60;
   if((v->quakes_attempt && now-v->quakes_attempt<interval) ||
      (v->quakes_updated && now-v->quakes_updated<interval))
      return G_SOURCE_CONTINUE;
   if(!g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   const char *const argv[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","4194304",
      "--header","Accept: application/geo+json",
      "--header","User-Agent: RustyRig/1.2.1 (https://github.com/PripyatAutomations/rustyrig-client)",
      MAP_USGS_QUAKE_URL,NULL};
   GError *error=NULL;
   GSubprocess *p=g_subprocess_newv(argv,
       G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   if(p) {
      v->quakes_attempt=now;
      v->quakes_fetching=TRUE;
      g_subprocess_communicate_utf8_async(p,NULL,NULL,map_quakes_received,NULL);
      g_object_unref(p);
   } else {
      g_debug("map: USGS request failed: %s",
              error?error->message:"unknown");
      g_clear_error(&error);
   }
   return G_SOURCE_CONTINUE;
}
static void map_quakes_load_cache(void) {
   MapQuakesJob *job=g_new0(MapQuakesJob,1);
   job->cached=TRUE;
   GTask *task=g_task_new(NULL,NULL,map_quakes_parsed,NULL);
   g_task_set_task_data(task,job,map_quakes_job_free);
   g_task_run_in_thread(task,map_quakes_worker);
   g_object_unref(task);
}

/* EONET supplies event locations, not precise eyewitness positions.
 * Only draw supplied Point geometries; polygon centroids are not invented. */
#define MAP_EONET_URL "https://eonet.gsfc.nasa.gov/api/v3/events?status=open&days=14&limit=1000"
static gchar *map_eonet_cache_file(const char *suffix) {
   gchar *name=g_strdup_printf("eonet-events%s",suffix);
   gchar *path=g_build_filename(g_get_user_cache_dir(),"rustyrig","maps",name,NULL);
   g_free(name);return path;
}
static GArray *map_eonet_parse(const char *body) {
   if(!body || strlen(body)>4u*1024u*1024u)return NULL;
   dict *d=json2dict(body);
   if(!d || dict_get_type(d,"events[0].id")==VAL_END) {
      if(d)dict_free(d);
      return NULL;
   }
   GArray *points=g_array_new(FALSE,FALSE,sizeof(MapEonetPoint));
   for(guint i=0;i<1000;i++) {
      char key[120];
      g_snprintf(key,sizeof(key),"events[%u].id",i);
      const char *id=dict_get(d,key,NULL);
      if(!id)break;
      MapEonetPoint point={0};
      g_strlcpy(point.id,id,sizeof(point.id));
      g_snprintf(key,sizeof(key),"events[%u].title",i);
      g_strlcpy(point.title,dict_get(d,key,"Natural event"),sizeof(point.title));
      g_snprintf(key,sizeof(key),"events[%u].categories[0].id",i);
      g_strlcpy(point.category,dict_get(d,key,"other"),sizeof(point.category));
      g_snprintf(key,sizeof(key),"events[%u].link",i);
      const char *url=dict_get(d,key,"");
      if(g_str_has_prefix(url,"https://eonet.gsfc.nasa.gov/"))
         g_strlcpy(point.url,url,sizeof(point.url));
      g_snprintf(key,sizeof(key),"events[%u].sources[0].url",i);
      url=dict_get(d,key,"");
      if(g_str_has_prefix(url,"https://"))
         g_strlcpy(point.report_url,url,sizeof(point.report_url));
      g_snprintf(key,sizeof(key),"events[%u].sources[0].id",i);
      g_strlcpy(point.report_source,dict_get(d,key,"Source report"),
                sizeof(point.report_source));
      gboolean located=FALSE;
      for(guint j=0;j<32;j++) {
         g_snprintf(key,sizeof(key),"events[%u].geometry[%u].type",i,j);
         const char *type=dict_get(d,key,NULL);
         if(!type)break;
         if(strcmp(type,"Point"))continue;
         g_snprintf(key,sizeof(key),"events[%u].geometry[%u].coordinates[0]",i,j);
         double lon=dict_get_double(d,key,NAN);
         g_snprintf(key,sizeof(key),"events[%u].geometry[%u].coordinates[1]",i,j);
         double lat=dict_get_double(d,key,NAN);
         if(!isfinite(lon)||!isfinite(lat)||fabs(lon)>180.||fabs(lat)>90.)continue;
         point.lon=lon;point.lat=lat;located=TRUE;
         g_snprintf(key,sizeof(key),"events[%u].geometry[%u].date",i,j);
         const char *date=dict_get(d,key,NULL);
         if(date && *date) {
            GDateTime *dt=g_date_time_new_from_iso8601(date,NULL);
            if(dt) {
               point.observed_at=g_date_time_to_unix(dt);
               g_date_time_unref(dt);
            }
         }
      }
      if(located)g_array_append_val(points,point);
   }
   dict_free(d);
   return points;
}
static void map_eonet_receive(GObject *object,GAsyncResult *result,gpointer user) {
   (void)user;
   MapView *v=&map_view;
   gchar *body=NULL,*errors=NULL;
   GError *error=NULL;
   gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object),
                                                  result,&body,&errors,&error);
   v->eonet_fetching=FALSE;
   if(ok && !v->eonet_stopping && g_subprocess_get_successful(G_SUBPROCESS(object)) && body) {
      GArray *parsed=map_eonet_parse(body);
      if(parsed) {
         if(v->eonet_points)g_array_unref(v->eonet_points);
         v->eonet_points=parsed;
         const gint64 now=(gint64)time(NULL);
         v->eonet_updated=now;
         gchar *path=map_eonet_cache_file(".json");
         gchar *dir=g_path_get_dirname(path);
         if(!g_mkdir_with_parents(dir,0700))
            (void)g_file_set_contents_full(path,body,-1,G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
         g_free(dir);g_free(path);
         /* Honor HTTP max-age when supplied, otherwise one-hour fallback.
          * Upstream content remains usable offline for up to 48 hours. */
         guint ttl=3600;
         gchar *headers_path=map_eonet_cache_file(".headers"),*headers=NULL;
         if(g_file_get_contents(headers_path,&headers,NULL,NULL)) {
            const char *scan=headers,*found=NULL;
            while((scan=g_strstr_len(scan,-1,"max-age="))) {
               found=scan+8;scan+=8;
            }
            if(found) {
               char *end=NULL;
               guint64 seconds=g_ascii_strtoull(found,&end,10);
               if(end!=found && seconds<=86400)ttl=(guint)seconds;
            }
         }
         gchar *lower=headers?g_ascii_strdown(headers,-1):NULL;
         const gboolean no_store=lower && strstr(lower,"no-store")!=NULL;
         g_free(lower);g_free(headers);g_free(headers_path);
         v->eonet_valid_until=now+(no_store?0:ttl);
         if(no_store) {
            gchar *cache=map_eonet_cache_file(".json");
            (void)g_remove(cache);g_free(cache);
         }
         gchar *expiry=map_eonet_cache_file(".expiry");
         if(no_store)(void)g_remove(expiry);
         else {
            gchar *date=g_strdup_printf("%"G_GINT64_FORMAT,v->eonet_valid_until);
            (void)g_file_set_contents_full(expiry,date,-1,
                     G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
            g_free(date);
         }
         g_free(expiry);
         if(v->canvas)gtk_widget_queue_draw(v->canvas);
      }
   } else if(!v->eonet_stopping)
      g_debug("map: EONET request failed: %s",error?error->message:errors?errors:"empty");
   g_free(body);g_free(errors);g_clear_error(&error);
}
static gboolean map_eonet_refresh(gpointer user) {
   (void)user;
   MapView *v=&map_view;
   gint64 now=(gint64)time(NULL);
   guint interval=G_MAXUINT;
   for(guint id=MAP_EONET;id<=MAP_EONET_LANDSLIDES;id++)
      if(v->layer_visible[id])
         interval=MIN(interval,MAX(15u,v->layer_refresh_min[id])*60u);
   if(v->eonet_stopping||v->eonet_fetching||
      !map_eonet_any_visible(v->layer_visible)||
      (v->eonet_valid_until && now<v->eonet_valid_until)||
      (v->eonet_attempt && now-v->eonet_attempt<interval)||
      !g_find_program_in_path("curl"))return G_SOURCE_CONTINUE;
   gchar *header=map_eonet_cache_file(".headers");
   gchar *directory=g_path_get_dirname(header);
   if(g_mkdir_with_parents(directory,0700)!=0) {
      g_free(directory);g_free(header);
      return G_SOURCE_CONTINUE;
   }
   g_free(directory);
   const char *const args[]={"curl","--fail","--silent","--show-error",
      "--location","--proto","=https","--proto-redir","=https",
      "--max-time","25","--max-filesize","4194304",
      "--dump-header",header,
      "--header","User-Agent: RustyRig/1.2.1 (https://github.com/PripyatAutomations/rustyrig-client)",
      MAP_EONET_URL,NULL};
   GError *error=NULL;
   GSubprocess *p=g_subprocess_newv(args,
     G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error);
   v->eonet_attempt=now;
   if(p) {
      v->eonet_fetching=TRUE;
      g_subprocess_communicate_utf8_async(p,NULL,NULL,map_eonet_receive,NULL);
      g_object_unref(p);
   }
   g_clear_error(&error);g_free(header);
   return G_SOURCE_CONTINUE;
}
static void map_eonet_load_cache(MapView *v) {
   gchar *path=map_eonet_cache_file(".json"),*body=NULL;
   GStatBuf st={0};
   if(!g_stat(path,&st) && (gint64)time(NULL)-st.st_mtime<172800 &&
      st.st_size>0 && st.st_size<=4*1024*1024 &&
      g_file_get_contents(path,&body,NULL,NULL)) {
      v->eonet_points=map_eonet_parse(body);
      if(v->eonet_points)v->eonet_updated=st.st_mtime;
   }
   g_free(body);body=NULL;g_free(path);
   path=map_eonet_cache_file(".expiry");
   if(g_file_get_contents(path,&body,NULL,NULL)) {
      char *end=NULL;
      gint64 expiry=g_ascii_strtoll(body,&end,10);
      if(end!=body && !*end && expiry>0 && expiry<(gint64)time(NULL)+86400)
         v->eonet_valid_until=expiry;
   }
   g_free(body);g_free(path);
}
static void map_eonet_draw(MapView *v,cairo_t *cr,int w,int h,guint layer) {
   if(!v->eonet_points || (gint64)time(NULL)-v->eonet_updated>=172800)return;
   const gint spacing=v->zoom<2.?60:v->zoom<5.?36:20;
   GHashTable *occupied=g_hash_table_new(g_direct_hash,g_direct_equal);
   cairo_save(cr);
   for(guint i=0;i<v->eonet_points->len;i++) {
      MapEonetPoint *p=&g_array_index(v->eonet_points,MapEonetPoint,i);
      if(map_eonet_category_layer(p->category)!=layer)continue;
      double x,y;project(v,p->lon,p->lat,w,h,&x,&y);
      if(x<0.||x>=w||y<0.||y>=h)continue;
      guint col=(guint)x/spacing,row=(guint)y/spacing;
      gpointer key=GUINT_TO_POINTER(1+row*65536+col);
      if(g_hash_table_contains(occupied,key))continue;
      g_hash_table_add(occupied,key);
      const char *label="!";
      GdkRGBA color=map_rgb(.87,.71,.31);
      if(!strcmp(p->category,"wildfires")){label="F";color=map_rgb(.96,.37,.19);}
      else if(!strcmp(p->category,"volcanoes")){label="V";color=map_rgb(.93,.48,.20);}
      else if(!strcmp(p->category,"severeStorms")){label="S";color=map_rgb(.32,.70,.95);}
      else if(!strcmp(p->category,"floods")){label="W";color=map_rgb(.18,.58,.91);}
      else if(!strcmp(p->category,"landslides")){label="L";color=map_rgb(.68,.47,.30);}
      else if(!strcmp(p->category,"dustHaze")){label="D";color=map_rgb(.86,.75,.48);}
      const double r=MAX(7.,8.*map_marker_draw_scale(v));
      cairo_new_path(cr);
      cairo_move_to(cr,x-r,y-r);
      cairo_line_to(cr,x+r*.5,y-r);
      cairo_line_to(cr,x+r,y-r*.5);
      cairo_line_to(cr,x+r,y+r);
      cairo_line_to(cr,x-r,y+r);
      cairo_close_path(cr);
      map_source(cr,color,.9);cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr,.07,.12,.19,.95);
      cairo_set_line_width(cr,1.);cairo_stroke(cr);
      cairo_set_source_rgba(cr,.05,.09,.15,.98);
      cairo_set_font_size(cr,map_label_font(v,10.));
      cairo_move_to(cr,x-r*.4,y+r*.4);cairo_show_text(cr,label);
   }
   g_hash_table_unref(occupied);
   cairo_restore(cr);
}
static void map_eonet_open(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const gchar *url=g_object_get_data(G_OBJECT(item),"eonet-url");
   if(url && g_str_has_prefix(url,"https://"))
      (void)g_app_info_launch_default_for_uri(url,NULL,NULL);
}
static gboolean map_eonet_context(GtkWidget *widget,GdkEventButton *event,gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      !map_eonet_any_visible(v->layer_visible) || !v->eonet_points ||
      (gint64)time(NULL)-v->eonet_updated>=172800)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget),h=gtk_widget_get_allocated_height(widget);
   MapEonetPoint *closest=NULL;
   double distance=225.;
   for(guint i=0;i<v->eonet_points->len;i++) {
      MapEonetPoint *p=&g_array_index(v->eonet_points,MapEonetPoint,i);
      if(!v->layer_visible[map_eonet_category_layer(p->category)])continue;
      double x,y;project(v,p->lon,p->lat,w,h,&x,&y);
      double dx=x-event->x,dy=y-event->y;
      if(w*v->zoom>0.)dx=remainder(dx,w*v->zoom);
      double d=dx*dx+dy*dy;
      if(d<distance){distance=d;closest=p;}
   }
   if(!closest)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   map_marker_details_menu_add(menu,closest->title,
                               closest->lat,closest->lon,NULL);
   GtkWidget *item=gtk_menu_item_new_with_label(closest->title);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   item=gtk_menu_item_new_with_label(closest->category);
   gtk_widget_set_sensitive(item,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   if(closest->observed_at>0) {
      GDateTime *dt=g_date_time_new_from_unix_utc(closest->observed_at);
      if(dt) {
         gchar *time_label=g_date_time_format(dt,"%Y-%m-%d %H:%M UTC");
         item=gtk_menu_item_new_with_label(time_label);
         gtk_widget_set_sensitive(item,FALSE);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
         g_free(time_label);
         g_date_time_unref(dt);
      }
   }
   if(closest->url[0]) {
      item=gtk_menu_item_new_with_label("Open NASA event details");
      g_object_set_data_full(G_OBJECT(item),"eonet-url",
                             g_strdup(closest->url),g_free);
      g_signal_connect(item,"activate",G_CALLBACK(map_eonet_open),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   }
   if(closest->report_url[0]) {
      gchar *caption=g_strdup_printf("Read %s report",closest->report_source);
      item=gtk_menu_item_new_with_label(caption);
      g_free(caption);
      g_object_set_data_full(G_OBJECT(item),"eonet-url",
                             g_strdup(closest->report_url),g_free);
      g_signal_connect(item,"activate",G_CALLBACK(map_eonet_open),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   }
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}

/* Grid decodes are AREA estimates, not point fixes. Jitter their drawing
 * locations deterministically within the reported Maidenhead cell so two
 * callsigns in FN20 don't obscure one another. APRS fixes remain exact.
 * The same transform is used for drawing, paths and hit-testing; storage
 * and detail coordinates remain the original grid center. */
static void map_spot_display_position(const char *call,const char *grid,
                                      double *lat,double *lon) {
   if(!call || !*call || !grid || !*grid || !lat || !lon)return;
   rr_map_bounds_t box;
   if(!rr_map_grid_bounds(grid,&box))return;
   guint32 h=2166136261u;
   const char *parts[]={grid,call};
   for(unsigned part=0;part<2;part++) {
      for(const guchar *p=(const guchar *)parts[part];*p;p++) {
         h^=(guint32)g_ascii_toupper(*p);
         h*=16777619u;
      }
      h^=0xffu;h*=16777619u;
   }
   /* Six by six positions, with a small margin inside the cell. Fixed for
    * each call/grid regardless of arrival order, zoom or map reload. */
   const guint cell=h%36u;
   *lon=box.west+(box.east-box.west)*(.10+.80*((cell%6u)+.5)/6.);
   *lat=box.south+(box.north-box.south)*(.10+.80*((cell/6u)+.5)/6.);
}
/* Sample a true short great-circle route. Longitude is unwrapped between
 * samples; the existing map tiling keeps date-line crossings continuous.
 * For listening overlays, shift duplicates by integral world periods. */
/* Screen-space anchors at 20% and 80% of the actual great-circle arc. */
typedef struct {double x,y;} MapPathPoint;
typedef struct {double x0,y0,x1,y1;} MapPathSegment;
typedef struct {double x,y,width,height;} MapPathCaptionBox;
static double map_path_segment_distance(double x,double y,const MapPathSegment *s) {
   const double dx=s->x1-s->x0,dy=s->y1-s->y0;
   const double length2=dx*dx+dy*dy;
   const double t=length2>1.e-9?CLAMP(((x-s->x0)*dx+(y-s->y0)*dy)/length2,0.,1.):0.;
   return hypot(x-(s->x0+t*dx),y-(s->y0+t*dy));
}
static void map_great_circle_stroke(MapView *v,cairo_t *cr,int w,int h,
      double lat0,double lon0,double lat1,double lon1,double shift,
      MapPathPoint anchors[2],double *screen_length,GArray *path_segments) {
   if(!isfinite(lat0)||!isfinite(lon0)||!isfinite(lat1)||!isfinite(lon1))return;
   const double p0=lat0*M_PI/180.,p1=lat1*M_PI/180.;
   const double l0=lon0*M_PI/180.,l1=lon1*M_PI/180.;
   const double a[3]={cos(p0)*cos(l0),cos(p0)*sin(l0),sin(p0)};
   const double b[3]={cos(p1)*cos(l1),cos(p1)*sin(l1),sin(p1)};
   const double dot=CLAMP(a[0]*b[0]+a[1]*b[1]+a[2]*b[2],-1.,1.);
   const double angle=acos(dot);
   if(angle<1.e-9)return;
   double axis[3]={a[1]*b[2]-a[2]*b[1],
                   a[2]*b[0]-a[0]*b[2],
                   a[0]*b[1]-a[1]*b[0]};
   double norm=hypot(hypot(axis[0],axis[1]),axis[2]);
   if(norm<1.e-9) {
      /* Stable fallback for the otherwise ambiguous antipodal route. */
      const double ref[3]={0.,fabs(a[2])>.95?1.:0.,
                           fabs(a[2])>.95?0.:1.};
      axis[0]=a[1]*ref[2]-a[2]*ref[1];
      axis[1]=a[2]*ref[0]-a[0]*ref[2];
      axis[2]=a[0]*ref[1]-a[1]*ref[0];
      norm=hypot(hypot(axis[0],axis[1]),axis[2]);
   }
   if(norm<1.e-9)return;
   for(unsigned k=0;k<3;k++)axis[k]/=norm;
   const double tangent[3]={
      axis[1]*a[2]-axis[2]*a[1],
      axis[2]*a[0]-axis[0]*a[2],
      axis[0]*a[1]-axis[1]*a[0]};
   const unsigned steps=MAX(12,MIN(96,(unsigned)ceil(angle*90./M_PI)));
   const double period=w*v->zoom;
   double previous_x=0.,previous_y=0.,length=0.;
   cairo_new_path(cr);
   for(unsigned i=0;i<=steps;i++) {
      const double z=angle*(double)i/steps;
      const double x3=a[0]*cos(z)+tangent[0]*sin(z);
      const double y3=a[1]*cos(z)+tangent[1]*sin(z);
      const double z3=a[2]*cos(z)+tangent[2]*sin(z);
      const double lat=atan2(z3,hypot(x3,y3))*180./M_PI;
      const double lon=atan2(y3,x3)*180./M_PI;
      double x,y;
      project(v,lon,lat,w,h,&x,&y);
      if(i && period>0.)x+=round((previous_x-x)/period)*period;
      if(!i)cairo_move_to(cr,x+shift,y);
      else {
         cairo_line_to(cr,x+shift,y);
         length+=hypot(x-previous_x,y-previous_y);
         if(path_segments) {
            MapPathSegment segment={previous_x+shift,previous_y,x+shift,y};
            g_array_append_val(path_segments,segment);
         }
      }
      /* Exactly the same unwrapped projected points used for drawing:
       * captions must not use the endpoint chord on a plate-carree map. */
      if(anchors) {
         if(i==steps/5)anchors[0]=(MapPathPoint){x+shift,y};
         if(i==(steps*4)/5)anchors[1]=(MapPathPoint){x+shift,y};
      }
      previous_x=x;
      previous_y=y;
   }
   if(screen_length)*screen_length=length;
   cairo_stroke(cr);
}
/* Local spot paths and distance rings are rendered with active receiving
 * sources below, not from this client's unrelated station locator. */
static void map_antipode_draw(MapView *v,cairo_t *cr,int width,int height) {
   if(!v->station_valid)return;
   double lon=remainder(v->station_lon+180.,360.);
   double lat=-v->station_lat;
   double x,y;
   project(v,lon,lat,width,height,&x,&y);
   cairo_save(cr);
   map_source(cr,map_rgb(.98,.62,.18),.85);
   cairo_set_line_width(cr,2.2);
   cairo_arc(cr,x,y,9.,0.,2.*M_PI);
   cairo_stroke(cr);
   cairo_move_to(cr,x-13.,y);
   cairo_line_to(cr,x+13.,y);
   cairo_move_to(cr,x,y-13.);
   cairo_line_to(cr,x,y+13.);
   cairo_stroke(cr);
   cairo_select_font_face(cr,"Sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_BOLD);
   cairo_set_font_size(cr,map_label_font(v,10.));
   cairo_move_to(cr,x+14.,y-12.);
   cairo_show_text(cr,"Antipode");
   cairo_restore(cr);
}

static void map_draw_receivers(MapView *v, cairo_t *cr, int w, int h);
static void draw_world(MapView *v, cairo_t *cr, int w, int h) {
   if (v->active_layer == MAP_LAND110) draw_layer(v, cr, w, h, 0, "land");
   if (v->active_layer == MAP_LAND50) draw_layer(v, cr, w, h, 1, "land");
   if (v->grid && v->active_layer == MAP_GRID) {
      double step = v->zoom >= 4 ? 2. : 20.;
      map_source(cr, v->palette.grid, .34);
      cairo_set_line_width(cr, .5);
      for (double lon = -180.; lon <= 180.; lon += step) {
         double x, y0, y1;
         project(v, lon, -90., w, h, &x, &y0);
         project(v, lon, 90., w, h, &x, &y1);
         cairo_move_to(cr, x, y0);
         cairo_line_to(cr, x, y1);
      }
      for (double lat = -90.; lat <= 90.; lat += step / 2.) {
         double x0, x1, y;
         project(v, -180., lat, w, h, &x0, &y);
         project(v, 180., lat, w, h, &x1, &y);
         cairo_move_to(cr, x0, y);
         cairo_line_to(cr, x1, y);
      }
      cairo_stroke(cr);
      /* Label visible Maidenhead cells only when there is space to read
       * them. Use their geometric centers, not a callsign position. */
      double lon_step = step, lat_step = step / 2.;
      if (w * v->zoom * lon_step / 360. >= 42. * v->label_scale &&
          h * v->zoom * lat_step / 180. >= 18. * v->label_scale) {
         map_source(cr, v->palette.grid_text, .66);
         cairo_set_font_size(cr, map_label_font(v, 9.));
         /* Pixel spacing and viewport clipping bound visible labels.
          * A global 180-label cap exhausted southern rows first and
          * incorrectly left northern map regions unlabeled. */
         for (unsigned row = 0; row < (unsigned)(180. / lat_step); row++) {
            for (unsigned col = 0; col < (unsigned)(360. / lon_step); col++) {
               double lon = -180. + (col + .5) * lon_step;
               double lat = -90. + (row + .5) * lat_step, x, y;
               project(v, lon, lat, w, h, &x, &y);
               if (x + v->render_offset_x < 8 || x + v->render_offset_x > w - 42 || y < 12 || y > h - 4) {
                  continue;
               }
               unsigned f_lon = (unsigned)(col * lon_step / 20.);
               unsigned f_lat = (unsigned)(row * lat_step / 10.);
               char grid_name[5] = {(char)('A' + f_lon), (char)('A' + f_lat), 0, 0, 0};
               if (step == 2.) {
                  grid_name[2] = (char)('0' + (col % 10));
                  grid_name[3] = (char)('0' + (row % 10));
               }
               cairo_move_to(cr, x - 10, y);
               cairo_show_text(cr, grid_name);
            }
         }
      }
   }
   if (v->active_layer == MAP_LAND110) draw_layer(v, cr, w, h, 0, "countries");
   if (v->active_layer == MAP_LAND50) draw_layer(v, cr, w, h, 1, "countries");
   /* Admin-1 polygons are optional map-package content. At useful zoom
    * levels they add familiar state/province borders without network I/O. */
   if ((v->active_layer == MAP_LAND110 || v->active_layer == MAP_LAND50) && v->zoom >= 2.) {
      if (v->enabled[1] && v->data[1]) {
         draw_layer(v, cr, w, h, 1, "admin1");
      } else {
         draw_layer(v, cr, w, h, 0, "admin1");
      }
   }
   /* City/country names are a separate top-level overlay. They stay
    * readable above optional space-weather rasters and can be re-ordered
    * without requiring the corresponding basemap layer to be visible. */
   if(v->active_layer==MAP_PLACE_LABELS) {
      int edition=v->zoom>=2. && v->data[1] ? 1 : v->data[0] ? 0 : v->data[1] ? 1 : -1;
      if(edition>=0) {
         /* These two functions check v->enabled for each dataset; a
          * label-only map is valid even when both basemaps are hidden. */
         gboolean old=v->enabled[edition];
         v->enabled[edition]=TRUE;
         draw_countries(v,cr,w,h,edition);
         draw_places(v,cr,w,h,edition);
         v->enabled[edition]=old;
      }
   }
   if (v->active_layer == MAP_SDR) map_draw_receivers(v, cr, w, h);
   if (v->active_layer == MAP_AURORA) map_aurora_draw(v, cr, w, h);
   if (v->active_layer == MAP_DRAP) map_drap_draw(v, cr, w, h);
   if (v->active_layer == MAP_NWS_ALERTS) map_alerts_draw(v, cr, w, h);
   if (v->active_layer == MAP_METAR_OBS ||
       v->active_layer == MAP_METAR_WIND ||
       v->active_layer == MAP_METAR_TEMP_LABELS)
      map_metar_draw(v, cr, w, h);
   if (v->active_layer == MAP_WEATHER_ICONS)
      map_weather_icons_draw(v,cr,w,h);
   if (v->active_layer == MAP_NEXRAD) map_wms_draw(v,cr,w,h,0);
   if (v->active_layer == MAP_GOES_IR) map_wms_draw(v,cr,w,h,1);
   if (v->active_layer == MAP_GLOBAL_IR) map_wms_draw(v,cr,w,h,2);
   if (v->active_layer == MAP_SEA_TEMP_GRADIENT) map_wms_draw(v,cr,w,h,3);
   if (v->active_layer == MAP_SEA_TEMP_POINTS) map_sea_points_draw(v,cr,w,h);
   if (v->active_layer == MAP_LAND_TEMP) map_land_temperature_draw(v,cr,w,h);
   if (v->active_layer == MAP_USGS_QUAKES) map_quakes_draw(v,cr,w,h);
   if (map_eonet_layer(v->active_layer))
      map_eonet_draw(v,cr,w,h,v->active_layer);
   if (v->active_layer == MAP_POTA) map_pota_draw(v,cr,w,h);
   if (v->active_layer == MAP_IONO_MUF_MARKERS ||
       v->active_layer == MAP_IONO_FOF2_MARKERS)
      map_iono_draw(v,cr,w,h);
   if (v->active_layer == MAP_IONO_MUF_COVERAGE ||
       v->active_layer == MAP_IONO_FOF2_COVERAGE)
      map_iono_coverage_draw(v,cr,w,h);
   if (v->active_layer == MAP_IONO_MUF_MODEL ||
       v->active_layer == MAP_IONO_FOF2_MODEL)
      map_iono_model_draw(v,cr,w,h);
   if (v->active_layer == MAP_PSKREPORTER) map_psk_draw(v,cr,w,h);
   if (v->active_layer == MAP_SOLAR_SUBPOINT) map_solar_marker_draw(v,cr,w,h,FALSE);
   if (v->active_layer == MAP_ANTISOLAR_POINT) map_solar_marker_draw(v,cr,w,h,TRUE);
   if (v->active_layer == MAP_LATITUDE_LINES) map_reference_latitudes_draw(v,cr,w,h);
   if (v->active_layer == MAP_SOLAR_HOUR_LINES) map_solar_hour_lines_draw(v,cr,w,h);
   if (v->active_layer == MAP_TIMEZONES) map_timezones_draw(v,cr,w,h);
   if (v->active_layer == MAP_GRAYLINE) map_grayline_draw(v, cr, w, h);
   /* Active-source paths and rings use the common SDR/rig overlay. */
   if (v->active_layer == MAP_ANTIPODE) map_antipode_draw(v, cr, w, h);
   /* Draw reported APRS station trails underneath current markers.
    * A bounded recent history prevents pathological map queries and
    * never connects different callsigns or wraps across the globe. */
   if (v->active_layer == MAP_APRS_TRAILS && v->store.spots && v->aprs_positions && v->aprs_trails && !v->cq_only) {
      sqlite3_stmt *track = NULL;
      const char *sql = "SELECT callsign,lat,lon,received_at FROM ("
                        " SELECT callsign,lat,lon,received_at,"
                        " ROW_NUMBER() OVER (PARTITION BY callsign ORDER BY received_at DESC,id DESC) AS seq"
                        " FROM spots WHERE mode='aprs' AND grid='' AND received_at>=?1"
                        ") WHERE seq<=80 ORDER BY callsign,received_at ASC";
      if (sqlite3_prepare_v2(v->store.spots, sql, -1, &track, NULL) == SQLITE_OK) {
         sqlite3_bind_int64(track, 1, (sqlite3_int64)time(NULL) - 86400);
         char previous[40] = "";
         double old_lon = 0, old_lat = 0;
         int64_t old_when = 0;
         map_source(cr, v->palette.trail, .48);
         cairo_set_line_width(cr, v->spot_line_width);
         while (sqlite3_step(track) == SQLITE_ROW) {
            const char *call = (const char *)sqlite3_column_text(track, 0);
            if (!call || strlen(call) >= sizeof(previous)) {
               continue;
            }
            double lat = sqlite3_column_double(track, 1);
            double lon = sqlite3_column_double(track, 2);
            int64_t when = sqlite3_column_int64(track, 3);
            if (!isfinite(lat) || !isfinite(lon)) {
               continue;
            }
            if (!strcmp(previous, call) && when >= old_when && when - old_when <= 7200 && fabs(lon - old_lon) < 180. && fabs(lat - old_lat) < 20.) {
               map_great_circle_stroke(v,cr,w,h,old_lat,old_lon,lat,lon,0.,
                                     NULL,NULL,NULL);
            }
            g_strlcpy(previous, call, sizeof(previous));
            old_lon = lon;
            old_lat = lat;
            old_when = when;
         }
         cairo_stroke(cr);
      }
      sqlite3_finalize(track);
   }
   if (v->store.spots && (v->active_layer == MAP_APRS || v->active_layer == MAP_DECODES)) {
      map_watch_rules_refresh(v);
      sqlite3_stmt *q = NULL;
      /* Decoders often hear a callsign every 15 seconds. Plot the newest
       * reception of each callsign only, even if the reported locator
       * changes precision or source. Keep all history for details/trails.
       * Apply the CQ filter before choosing the newest qualifying decode. */
      const char *sql = v->cq_only ?
         "SELECT lon,lat,callsign,grid,received_at,mode,message,snr,frequency_hz "
         "FROM (SELECT lon,lat,callsign,grid,received_at,mode,message,snr,frequency_hz, "
         "ROW_NUMBER() OVER (PARTITION BY callsign COLLATE NOCASE "
         "ORDER BY received_at DESC,id DESC) AS rn FROM spots WHERE is_cq=1) "
         "WHERE rn=1 ORDER BY received_at DESC LIMIT 700"
         : "SELECT lon,lat,callsign,grid,received_at,mode,message,snr,frequency_hz "
           "FROM (SELECT lon,lat,callsign,grid,received_at,mode,message,snr,frequency_hz, "
           "ROW_NUMBER() OVER (PARTITION BY callsign COLLATE NOCASE "
           "ORDER BY received_at DESC,id DESC) AS rn FROM spots) "
           "WHERE rn=1 ORDER BY received_at DESC LIMIT 700";
      GHashTable *aprs_seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      unsigned plotted = 0, shown_labels = 0;
      MapLabelRect labels[90];
      const int64_t now = (int64_t)time(NULL);
      if (sqlite3_prepare_v2(v->store.spots, sql, -1, &q, NULL) == SQLITE_OK) {
         /* Place watched/own-call markers and labels before ordinary spots:
          * otherwise recent ordinary decodes can exhaust the collision/
          * label budget and hide the very hits the operator asked to see.
          * Reset the same prepared query rather than refreshing SQLite rules
          * or allocating another result set during painting. */
         for (unsigned priority_pass = 0; priority_pass < 2; priority_pass++) {
            if (priority_pass) sqlite3_reset(q);
         while (sqlite3_step(q) == SQLITE_ROW && plotted < 300) {
            const char *mode = (const char *)sqlite3_column_text(q, 5);
            const char *call = (const char *)sqlite3_column_text(q, 2);
            guint64 frequency = (guint64)sqlite3_column_int64(q, 8);
            const guint rank = map_watch_rank(v,call,mode,frequency,
                     (const char *)sqlite3_column_text(q,6));
            if ((priority_pass == 0 && !rank) || (priority_pass == 1 && rank))
               continue;
            const gboolean aprs = mode && !g_ascii_strcasecmp(mode, "aprs") && sqlite3_column_bytes(q, 3) == 0;
            if (!aprs && (!v->modem_decodes || v->active_layer != MAP_DECODES)) {
               continue;
            }
            if (aprs && (v->active_layer != MAP_APRS || !v->aprs_positions || !call || g_hash_table_contains(aprs_seen, call))) {
               continue;
            }
            if (aprs) {
               g_hash_table_add(aprs_seen, g_strdup(call));
            }
            double lon = sqlite3_column_double(q, 0), lat = sqlite3_column_double(q, 1), x, y;
            map_spot_display_position(call,
                (const char *)sqlite3_column_text(q,3),&lat,&lon);
            project(v, lon, lat, w, h, &x, &y);
            if (x + v->render_offset_x < 0 || x + v->render_offset_x > w || y < 0 || y > h) {
               continue;
            }
            int64_t received = sqlite3_column_int64(q, 4);
            double age = (double)MAX((int64_t)0, now - received);
            /* Station decodes are intentionally ephemeral, unlike APRS
             * position history. Each age tier changes both symbol and text;
             * at two hours the decode disappears from the map entirely.
             * Keep the newest receptions ahead of older ones when assigning
             * the finite label budget and resolving collisions. */
            if(!aprs && age>=120.*60.)continue;
            plotted++;
            double marker_age_scale=1.6,opacity=1.;
            if(!aprs) {
               if(age>=60.*60.) {
                  marker_age_scale=1.0;opacity=.60;
               } else if(age>=30.*60.) {
                  marker_age_scale=1.2;opacity=.73;
               } else if(age>=15.*60.) {
                  marker_age_scale=1.4;opacity=.86;
               }
            }

            GdkRGBA marker_color = rank==2?map_rgb(1.,.87,.13):
                rank==1?map_rgb(1.,.43,.12):map_band_color(v,frequency);
            /* Preserve MODE geometry on watched stations. A contrasting
             * outer ring and a larger center let them stand out among many
             * ordinary decodes without hiding whether this was FT8/APRS/etc.
             * Own calls are yellow; watchlist spots are orange. */
            MapShape marker_shape=map_mode_shape(mode);
            if(rank) {
               cairo_save(cr);
               map_source(cr,map_rgb(.05,.08,.11),opacity);
               cairo_new_path(cr);
               cairo_arc(cr,x,y,10.0*map_marker_draw_scale(v)*marker_age_scale,0.,2.*M_PI);
               cairo_fill(cr);
               map_source(cr,marker_color,opacity);
               cairo_set_line_width(cr,2.4*map_marker_draw_scale(v)*marker_age_scale);
               cairo_new_path(cr);
               cairo_arc(cr,x,y,8.2*map_marker_draw_scale(v)*marker_age_scale,0.,2.*M_PI);
               cairo_stroke(cr);
               cairo_restore(cr);
            }
            map_source(cr,rank?marker_color:map_band_color(v,frequency),opacity);
            map_marker(cr,marker_shape,x,y,(rank?5.4:4.8)*map_marker_draw_scale(v)*marker_age_scale);
            /* Recent labels are important even at the default zoom.
             * Try all sides instead of silently hiding a 3-minute-old FT8
             * call because the first placement collides with another call. */
            if (call && *call && shown_labels < G_N_ELEMENTS(labels)) {
               int64_t minutes = (int64_t)(age / 60.);
               char text[100];
               if (sqlite3_column_type(q, 7) != SQLITE_NULL)
                  g_snprintf(text,sizeof(text),"%s %+.0fdB %" G_GINT64_FORMAT "m",
                             call,sqlite3_column_double(q,7),minutes);
               else
                  g_snprintf(text,sizeof(text),"%s %" G_GINT64_FORMAT "m",
                             call,minutes);
               /* Keep label typography in step with the age-scaled
                * marker, including at wide-area zoom. The user's global
                * map-label size and GTK DPI scaling remain the base. */
               cairo_set_font_size(cr,map_label_font(v,9.)*marker_age_scale);
               cairo_text_extents_t ext;
               cairo_text_extents(cr,text,&ext);
               const double width=ext.x_advance+8.,height=ext.height+8.;
               const double gap=9.*map_marker_draw_scale(v)*marker_age_scale;
               const double candidates[8][2]={
                  {x+gap,y-height*.5},{x-gap-width,y-height*.5},
                  {x-width*.5,y-gap-height},{x-width*.5,y+gap},
                  {x+gap,y-gap-height},{x-gap-width,y-gap-height},
                  {x+gap,y+gap},{x-gap-width,y+gap}
               };
               for(guint candidate=0;candidate<G_N_ELEMENTS(candidates);candidate++) {
                  const double left=candidates[candidate][0];
                  const double top=candidates[candidate][1];
                  MapLabelRect bounds={left+v->render_offset_x,top,
                     left+v->render_offset_x+width,top+height};
                  if(bounds.x0<2.||bounds.x1>w-2.||
                     bounds.y0<2.||bounds.y1>h-2.)continue;
                  gboolean clash=FALSE;
                  for(unsigned j=0;j<shown_labels;j++)
                     if(bounds.x0<labels[j].x1+4. &&
                        bounds.x1+4.>labels[j].x0 &&
                        bounds.y0<labels[j].y1+3. &&
                        bounds.y1+3.>labels[j].y0) {
                        clash=TRUE;break;
                     }
                  if(clash)continue;
                  labels[shown_labels++]=bounds;
                  /* Watch hits need an unmistakable filled tag, not just
                   * an outline around an otherwise ordinary decode label.
                   * Keep black text on a bright opaque amber/yellow panel
                   * legible across satellite, weather and dark map layers. */
                  if (rank) {
                     cairo_save(cr);
                     cairo_set_line_width(cr,1.6);
                     map_source(cr,map_rgb(.04,.055,.075),.95);
                     cairo_rectangle(cr,left-1.,top-1.,width+2.,height+2.);
                     cairo_fill(cr);
                     map_source(cr,rank==2?map_rgb(1.,.9,.25):
                                   map_rgb(1.,.59,.17),.97);
                     cairo_rectangle(cr,left,top,width,height);
                     cairo_fill(cr);
                     map_source(cr,map_rgb(.11,.08,.04),1.);
                     cairo_move_to(cr,left+4.,top+4.-ext.y_bearing);
                     cairo_show_text(cr,text);
                     cairo_restore(cr);
                  } else {
                     map_source(cr,v->palette.land,.86*opacity);
                     cairo_rectangle(cr,left,top,width,height);
                     cairo_fill(cr);
                     map_source(cr,aprs?v->palette.aprs_text:v->palette.spot_text,opacity);
                     cairo_move_to(cr,left+4.,top+4.-ext.y_bearing);
                     cairo_show_text(cr,text);
                  }
                  break;
               }
            }
         }
         }
      }
      sqlite3_finalize(q);
      g_hash_table_destroy(aprs_seen);
   }
}


/* Active listening sources are independent of the directory's visibility.
 * Positions are only taken from confirmed stream-to-receiver metadata or
 * from a matching live remote-rig locator; never from this client's grid. */
typedef struct {
   char id[512], name[96], profile[128], room[128];
   double lat, lon;
   GdkRGBA color;
} MapListeningSource;
static GdkRGBA map_listening_color(unsigned index) {
   static const char *const hex[] = {
      "#ffbe4b","#56dbed","#f38bcb","#a5e66f",
      "#b3a2ff","#ff8871","#76d5ab","#efdb69",
      "#78aafa","#f6a45a","#e09bfa","#a0e3dd"
   };
   GdkRGBA color={0};
   gdk_rgba_parse(&color,hex[index%G_N_ELEMENTS(hex)]);
   return color;
}
/* The switch lane is its own graph SOURCE. Re-enter the native parent
 * utility's input so origins() reaches the real RX room/VFO source. */
static const rr_ag_view_node_t *map_listening_origin(
   const rr_audio_graph_snapshot_t *graph,const char *source) {
   if(!graph || !source || !*source)return NULL;
   char current[64];
   g_strlcpy(current,source,sizeof(current));
   for(unsigned depth=0;depth<12;depth++) {
      unsigned slot=0,out=0;
      char tail=0;
      rr_audio_utility_info_t info={0};
      if(sscanf(current,"proc.utility.%u.N%u%c",&slot,&out,&tail)==2 &&
         slot && out && rr_audio_utility_get(slot,&info) &&
         info.kind=='Z' && info.source_a[0]) {
         if(!strcmp(current,info.source_a))return NULL;
         g_strlcpy(current,info.source_a,sizeof(current));
         continue;
      }
      if(sscanf(current,"proc.utility.%u%c",&slot,&tail)==1 &&
         slot && rr_audio_utility_get(slot,&info) &&
         info.kind && !strchr("MTEPWJ",info.kind) && !info.source_b[0] && info.source_a[0]) {
         if(!strcmp(current,info.source_a))return NULL;
         g_strlcpy(current,info.source_a,sizeof(current));
         continue;
      }
      break;
   }
   rr_ag_origins_t origins={0};
   if(!rr_audio_graph_snapshot_origins(graph,current,
         RR_AG_CHANNEL_STEREO,&origins) ||
      origins.status!=RR_AG_ORIGIN_SINGLE_CANDIDATE ||
      origins.candidate_count!=1 ||
      origins.nodes[0]>=graph->node_count)return NULL;
   return &graph->nodes[origins.nodes[0]];
}
static guint map_listening_sources(MapView *v,
   const rr_audio_graph_snapshot_t *graph,
   MapListeningSource *items,guint capacity) {
   guint count=0;
   /* A connected local receiver is a legitimate listening source even
    * when the decoded-media graph has no remote stream_room. The directory
    * is a location source only; connection state comes from live receiver
    * and bridge sessions. This also works with the directory layer hidden. */
   for(size_t i=0;i<v->receiver_count && count<capacity;i++) {
      const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
      if(!r->url[0] || !r->grid[0] ||
         !(rrclient_local_bridge_ui_connected(r->url) ||
           rrclient_receiver_is_connected_any(r->url)))continue;
      rr_map_bounds_t place={0};
      if(!rr_map_grid_bounds(r->grid,&place))continue;
      gboolean seen=FALSE;
      for(guint k=0;k<count;k++)
         if(!strcmp(items[k].id,r->url)){seen=TRUE;break;}
      if(seen)continue;
      MapListeningSource *item=&items[count];
      g_strlcpy(item->id,r->url,sizeof(item->id));
      g_strlcpy(item->name,r->name[0]?r->name:r->url,sizeof(item->name));
      item->lat=place.lat;item->lon=place.lon;
      item->color=map_listening_color(count++);
   }
   /* A connected rig locator is a receiving origin just like an SDR.
    * Preserve its own profile/room identity; never borrow the client's
    * station location, even when there is no matching audio graph block. */
   for(guint i=0;i<v->rig_locator_count && count<capacity;i++) {
      const rrclient_locator_snapshot_t *rig=&v->rig_locators[i];
      rr_map_bounds_t place={0};
      if(!rig->online || !rig->room[0] ||
         !rr_map_grid_bounds(rig->grid,&place))continue;
      gboolean repeated=FALSE;
      for(guint k=0;k<count;k++)
         if(!strcmp(items[k].profile,rig->profile) &&
            !strcmp(items[k].room,rig->room) &&
            items[k].room[0]) {repeated=TRUE;break;}
      if(repeated)continue;
      MapListeningSource *item=&items[count];
      g_snprintf(item->id,sizeof(item->id),"%s/%s",rig->profile,rig->room);
      g_strlcpy(item->profile,rig->profile,sizeof(item->profile));
      g_strlcpy(item->room,rig->room,sizeof(item->room));
      g_strlcpy(item->name,rig->room,sizeof(item->name));
      item->lat=place.lat;item->lon=place.lon;
      item->color=map_listening_color(count++);
   }
   if(!graph)return count;
   for(guint i=0;i<graph->node_count && count<capacity;i++) {
      const rr_ag_view_node_t *node=&graph->nodes[i];
      if(node->type!=RR_AG_SOURCE ||
         node->health==RR_AG_FAILED || node->health==RR_AG_STOPPED)continue;
      const char *grid=NULL,*name=NULL;
      if(node->receiver_url[0]) {
         for(size_t k=0;k<v->receiver_count;k++)
            if(!strcmp(v->receivers[k].url,node->receiver_url)) {
               const rr_receiver_directory_snapshot_row_t *r=&v->receivers[k];
               if(r->grid[0])grid=r->grid;
               if(r->name[0])name=r->name;
               break;
            }
         if(!grid && node->receiver_grid[0])
            grid=node->receiver_grid;
      }
      if(!grid && node->receiver_grid[0])grid=node->receiver_grid;
      if(!grid && (node->stream_profile[0] || node->rig[0])) {
         for(guint k=0;k<v->rig_locator_count;k++) {
            const rrclient_locator_snapshot_t *rig=&v->rig_locators[k];
            if(!rig->online)continue;
            /* Local-rig graph nodes can lack a stream profile/room. Only
             * accept an exact rig/room identity in that case, never the
             * operator station's configured location as a proxy. */
            const gboolean exact_room=node->rig[0] && rig->room[0] &&
               (!strcmp(node->rig,rig->room) ||
                (strstr(node->rig,rig->room) &&
                 strlen(node->rig)>strlen(rig->room) &&
                 node->rig[strlen(node->rig)-strlen(rig->room)-1]=='.'));
            if(node->stream_profile[0] &&
               strcmp(rig->profile,node->stream_profile) && !exact_room)
               continue;
            if(node->stream_room[0] && strcmp(rig->room,node->stream_room) &&
               !exact_room)continue;
            if(!node->stream_profile[0] && !exact_room)continue;
            /* Missing stream_room cannot identify an arbitrary station if
             * several rooms are connected under the same server profile. */
            if(!node->stream_room[0] && !exact_room) {
               guint matches=0;
               for(guint m=0;m<v->rig_locator_count;m++)
                  if(v->rig_locators[m].online &&
                     !strcmp(v->rig_locators[m].profile,node->stream_profile))
                     matches++;
               if(matches!=1)continue;
            }
            grid=rig->grid;
            name=node->rig[0]?node->rig:rig->room;
            break;
         }
      }
      rr_map_bounds_t place={0};
      if(!grid || !rr_map_grid_bounds(grid,&place))continue;
      gboolean repeated=FALSE;
      for(guint k=0;k<count;k++)
         if((node->receiver_url[0] &&
             !strcmp(items[k].id,node->receiver_url)) ||
            (node->stream_room[0] && items[k].room[0] &&
             !strcmp(items[k].profile,node->stream_profile) &&
             !strcmp(items[k].room,node->stream_room)) ||
            (node->rig[0] && items[k].room[0] &&
             (!strcmp(node->rig,items[k].room) ||
              (g_str_has_suffix(node->rig,items[k].room) &&
               strlen(node->rig)>strlen(items[k].room) &&
               node->rig[strlen(node->rig)-strlen(items[k].room)-1]=='.')) &&
             (!node->stream_profile[0] ||
              !strcmp(node->stream_profile,items[k].profile))) ||
            !strcmp(items[k].id,node->id))
            repeated=TRUE;
      if(repeated)continue;
      MapListeningSource *item=&items[count];
      g_strlcpy(item->id,node->receiver_url[0]?node->receiver_url:node->id,sizeof(item->id));
      g_strlcpy(item->profile,node->stream_profile,sizeof(item->profile));
      g_strlcpy(item->room,node->stream_room,sizeof(item->room));
      g_strlcpy(item->name,name && *name?name:
                 node->rig[0]?node->rig:node->id,sizeof(item->name));
      item->lat=place.lat;item->lon=place.lon;
      item->color=map_listening_color(count++);
   }
   return count;
}
static void map_path_distance_bearing(double lat1,double lon1,double lat2,double lon2,
                                      double *distance_km,double *bearing_deg) {
   const double p1=lat1*M_PI/180.,p2=lat2*M_PI/180.;
   const double dl=remainder(lon2-lon1,360.)*M_PI/180.;
   const double a=pow(sin((p2-p1)*.5),2.)+
                  cos(p1)*cos(p2)*pow(sin(dl*.5),2.);
   *distance_km=6371.0088*2.*asin(sqrt(CLAMP(a,0.,1.)));
   const double east=sin(dl)*cos(p2);
   const double north=cos(p1)*sin(p2)-sin(p1)*cos(p2)*cos(dl);
   *bearing_deg=fmod(atan2(east,north)*180./M_PI+360.,360.);
}
/* Distance rings follow every real SDR/rig receiving marker. They are
 * geodesic radius contours and do not depend on the operator's own grid. */
static void map_listening_distance_rings(MapView *v,cairo_t *cr,int w,int h,
                                         const MapListeningSource *sources,
                                         guint count) {
   if(!v->layer_visible[MAP_DISTANCE_RINGS] ||
      !v->layer_opacity[MAP_DISTANCE_RINGS])return;
   static const double kilometers[]={1000.,3000.,5000.,10000.};
   const double period=w*v->zoom,earth_km=6371.0088;
   cairo_save(cr);
   cairo_set_line_width(cr,MAX(.55,v->spot_line_width*.7));
   const double dash[]={4.,5.};
   cairo_set_dash(cr,dash,G_N_ELEMENTS(dash),0.);
   for(guint k=0;k<count;k++) {
      const double lat0=sources[k].lat*M_PI/180.;
      const double lon0=sources[k].lon*M_PI/180.;
      for(guint ring=0;ring<G_N_ELEMENTS(kilometers);ring++) {
         const double radius=kilometers[ring]/earth_km;
         map_source(cr,sources[k].color,
            (ring==0?.48:.31)*v->layer_opacity[MAP_DISTANCE_RINGS]/100.);
         double previous_x=0.;
         cairo_new_path(cr);
         for(unsigned step=0;step<=180;step++) {
            const double bearing=2.*M_PI*step/180.;
            const double lat=asin(CLAMP(sin(lat0)*cos(radius)+
               cos(lat0)*sin(radius)*cos(bearing),-1.,1.));
            const double lon=lon0+atan2(sin(bearing)*sin(radius)*cos(lat0),
               cos(radius)-sin(lat0)*sin(lat));
            double x,y;
            project(v,remainder(lon*180./M_PI,360.),lat*180./M_PI,w,h,&x,&y);
            if(step && period>0.)x+=round((previous_x-x)/period)*period;
            if(!step)cairo_move_to(cr,x,y);
            else cairo_line_to(cr,x,y);
            previous_x=x;
         }
         cairo_path_t *path=cairo_copy_path(cr);
         cairo_new_path(cr);
         if(path && path->status==CAIRO_STATUS_SUCCESS) {
            for(int copy=-2;copy<=2;copy++) {
               cairo_save(cr);
               cairo_translate(cr,copy*period,0.);
               cairo_append_path(cr,path);
               cairo_stroke(cr);
               cairo_restore(cr);
            }
         }
         if(path)cairo_path_destroy(path);
      }
   }
   cairo_restore(cr);
}
static gint map_listening_match(const rr_audio_graph_snapshot_t *graph,
                                const MapListeningSource *items,guint count,
                                const char *source) {
   if(!source || !*source)return -1;
   /* Historical observations carry a captured identity, not a graph
    * socket that may have been rewired. Never fall through to tracing. */
   if(g_str_has_prefix(source,"url:") || g_str_has_prefix(source,"room:")) {
      gint match=-1;
      for(guint k=0;k<count;k++) {
         gboolean exact=FALSE;
         if(g_str_has_prefix(source,"url:"))
            exact=!strcmp(source+4,items[k].id);
         else if(items[k].profile[0] && items[k].room[0]) {
            char identity[sizeof(items[k].profile)+sizeof(items[k].room)+8];
            g_snprintf(identity,sizeof(identity),"room:%s/%s",items[k].profile,items[k].room);
            exact=!strcmp(source,identity);
         }
         if(exact) {
            if(match>=0)return -1;
            match=(gint)k;
         }
      }
      return match;
   }
   /* Decoder source IDs can directly name a live receiver or rig. */
   for(guint k=0;k<count;k++)
      if(!strcmp(items[k].id,source))return (gint)k;
   /* A bare room identifier is usable only when unique across sites. */
   gint unique_room=-1;
   for(guint k=0;k<count;k++)
      if(items[k].room[0] && !strcmp(items[k].room,source)) {
         if(unique_room>=0){unique_room=-1;break;}
         unique_room=(gint)k;
      }
   if(unique_room>=0)return unique_room;
   const rr_ag_view_node_t *origin=map_listening_origin(graph,source);
   if(origin) {
      for(guint k=0;k<count;k++)
         if(!strcmp(items[k].id,origin->id) ||
            (origin->receiver_url[0] &&
             !strcmp(items[k].id,origin->receiver_url)) ||
            (origin->stream_profile[0] && origin->stream_room[0] && items[k].room[0] &&
             !strcmp(items[k].profile,origin->stream_profile) &&
             !strcmp(items[k].room,origin->stream_room)))
            return (gint)k;
   }
   /* Even one located receiver is not proof that this decode originated
    * there: another source may be unlocated, disconnected or ambiguous. */
   return -1;
}
/* Same physical receiving origins and geodesic as the map path overlay.
 * If provenance is unknown, do not present a guessed receiver distance. */
static gchar *map_marker_receiver_distance(MapView *v,double lat,double lon,
                                           const char *source) {
   if(!isfinite(lat)||!isfinite(lon)||fabs(lat)>90.||fabs(lon)>180.)
      return g_strdup("Receiver distance: unknown (no valid position)");
   const rr_audio_graph_snapshot_t *graph=gtk_audio_routing_snapshot_view();
   MapListeningSource sources[32]={0};
   guint count=map_listening_sources(v,graph,sources,G_N_ELEMENTS(sources));
   if(!count)return g_strdup("Receiver distance: unavailable (no located receiver)");
   gint matched=source && *source?
      map_listening_match(graph,sources,count,source):-1;
   if(matched<0)return g_strdup("Receiver distance: unknown (source not resolved)");
   GString *result=g_string_new(NULL);
   for(guint i=0;i<count;i++) {
      if(i!=(guint)matched)continue;
      double km=0.,bearing=0.;
      map_path_distance_bearing(sources[i].lat,sources[i].lon,lat,lon,
                                &km,&bearing);
      if(!isfinite(km)||!isfinite(bearing))continue;
      char distance[96];
      if(v->measure_metric)
         g_snprintf(distance,sizeof(distance),"%.1f km (%.1f mi)",
                    km,km*.621371192);
      else
         g_snprintf(distance,sizeof(distance),"%.1f mi (%.1f km)",
                    km*.621371192,km);
      g_string_append_printf(result,"%s%s: %s · %03.0f° initial bearing",
          result->len?"\n":"From ",sources[i].name,distance,bearing);
   }
   if(!result->len)g_string_append(result,"Receiver distance: unavailable");
   return g_string_free(result,FALSE);
}
static gchar *map_marker_details_with_receiver(MapView *v,const char *text,
                                                double lat,double lon,
                                                const char *source) {
   gchar *distance=map_marker_receiver_distance(v,lat,lon,source);
   gchar *details=g_strdup_printf("%s\n%s",text?text:"",distance);
   g_free(distance);
   return details;
}
static void map_listening_overlay_draw(MapView *v,cairo_t *cr,int w,int h) {
   const rr_audio_graph_snapshot_t *graph=gtk_audio_routing_snapshot_view();
   MapListeningSource sources[32]={0};
   const guint count=map_listening_sources(v,graph,sources,
                                           G_N_ELEMENTS(sources));
   const double period=w*v->zoom;
   map_listening_distance_rings(v,cr,w,h,sources,count);
   /* Each path is attributed to one connected source. Layer toggles
    * control paths independently of decoder-marker visibility. */
   const gboolean paths_all=v->layer_visible[MAP_LOCAL_PATHS] &&
                            v->layer_opacity[MAP_LOCAL_PATHS]>0;
   const gboolean paths_wspr=v->layer_visible[MAP_WSPR] &&
                             v->layer_opacity[MAP_WSPR]>0;
   const gboolean paths_ft=v->layer_visible[MAP_LOCAL_FT_PATHS] &&
                           v->layer_opacity[MAP_LOCAL_FT_PATHS]>0;
   if(v->store.spots && (paths_all || paths_wspr || paths_ft)) {
      /* Captions are placed newest-first; keep earlier text and received
       * spot positions clear instead of stacking annotations on busy paths. */
      GArray *caption_boxes=g_array_new(FALSE,FALSE,sizeof(MapPathCaptionBox));
      GArray *spot_positions=g_array_new(FALSE,FALSE,sizeof(MapPathPoint));
      GArray *path_segments=g_array_new(FALSE,FALSE,sizeof(MapPathSegment));
      sqlite3_stmt *q=NULL;
      if(sqlite3_prepare_v2(v->store.spots,
         "SELECT receiver_origin,lat,lon,received_at,callsign,grid,mode,receiver_grid FROM ("
         "SELECT receiver_origin,lat,lon,received_at,callsign,grid,mode,receiver_grid,"
         "ROW_NUMBER() OVER (PARTITION BY receiver_origin,callsign COLLATE NOCASE "
         "ORDER BY received_at DESC,id DESC) AS rn "
         "FROM spots WHERE received_at>=?1 AND receiver_origin<>'') "
         "WHERE rn=1 ORDER BY received_at DESC LIMIT 240",
         -1,&q,NULL)==SQLITE_OK) {
         const gint64 now=(gint64)time(NULL);
         sqlite3_bind_int64(q,1,now-2*3600);
         guint drawn=0;
         while(sqlite3_step(q)==SQLITE_ROW && drawn<180) {
            const char *source=(const char *)sqlite3_column_text(q,0);
            const char *mode=(const char *)sqlite3_column_text(q,6);
            const gboolean wspr=mode && !g_ascii_strcasecmp(mode,"wspr");
            const gboolean ft=mode && (!g_ascii_strcasecmp(mode,"ft8") ||
                                       !g_ascii_strcasecmp(mode,"ft4"));
            if(!(paths_all || (paths_wspr && wspr) || (paths_ft && ft)))continue;
            const gint match=map_listening_match(graph,sources,count,source);
            rr_map_bounds_t receiver={0};
            const char *rx_grid=(const char *)sqlite3_column_text(q,7);
            if(!rx_grid || !rr_map_grid_bounds(rx_grid,&receiver))continue;
            /* Live identity selects the color only; historical endpoints
             * never move with a reconnect or an updated receiver locator. */
            GdkRGBA path_color=match>=0?sources[match].color:
               map_listening_color(g_str_hash(source));
            double lat=sqlite3_column_double(q,1);
            double lon=sqlite3_column_double(q,2);
            if(!isfinite(lat)||!isfinite(lon)||fabs(lat)>90.||fabs(lon)>180.)
               continue;
            /* Bearing and distance use the grid center, never the
             * display-only jitter used to separate overlapping dots. */
            double distance_km,bearing_deg;
            map_path_distance_bearing(receiver.lat,receiver.lon,lat,lon,
                                      &distance_km,&bearing_deg);
            map_spot_display_position(
               (const char *)sqlite3_column_text(q,4),
               (const char *)sqlite3_column_text(q,5),&lat,&lon);
            double x0,y0,x1,y1;
            project(v,receiver.lon,receiver.lat,w,h,&x0,&y0);
            project(v,lon,lat,w,h,&x1,&y1);
            if(period>0.)x1+=round((x0-x1)/period)*period;
            const gint64 received=sqlite3_column_int64(q,3);
            const double age=MAX((gint64)0,now-received);
            const double alpha=age>=3600.?.38:age>=1800.?.47:
                               age>=900.?.55:.78;
            cairo_save(cr);
            const guint layer_id=paths_all?MAP_LOCAL_PATHS:
                                 wspr && paths_wspr?MAP_WSPR:MAP_LOCAL_FT_PATHS;
            map_source(cr,path_color,
               alpha*v->layer_opacity[layer_id]/100.);
            cairo_set_line_width(cr,MAX(.25,v->spot_line_width));
            MapPathPoint anchors[2]={{0}};
            double path_length=0.;
            GArray *current_path_segments=g_array_new(FALSE,FALSE,sizeof(MapPathSegment));
            for(int tile=-2;tile<=2;tile++) {
               const double shift=tile*period;
               map_great_circle_stroke(v,cr,w,h,
                  receiver.lat,receiver.lon,lat,lon,shift,
                  tile==0?anchors:NULL,tile==0?&path_length:NULL,
                  tile==0?current_path_segments:NULL);
            }
            /* Prefer the least obstructed END of the curved path, keeping
             * captions off receiver pins, decode spots and prior captions.
             * An annotation can be omitted if both ends are crowded. */
            if(path_length>110. && age<3600.) {
               char caption[80],distance[40];
               if(v->measure_metric) {
                  if(distance_km<1.)g_snprintf(distance,sizeof(distance),"%.0f m",distance_km*1000.);
                  else g_snprintf(distance,sizeof(distance),"%.0f km",distance_km);
               } else g_snprintf(distance,sizeof(distance),"%.0f mi",distance_km*.621371192);
               g_snprintf(caption,sizeof(caption),"%s • %03.0f°",distance,bearing_deg);
               cairo_select_font_face(cr,"Sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
               cairo_set_font_size(cr,map_label_font(v,9.));
               cairo_text_extents_t ext;
               cairo_text_extents(cr,caption,&ext);
               MapPathCaptionBox best={0};
               double lowest=G_MAXDOUBLE;
               for(int tile=-2;tile<=2;tile++)for(guint end=0;end<2;end++)
                  for(int side=-1;side<=1;side+=2) {
                     const double cx=anchors[end].x+tile*period;
                     const double cy=anchors[end].y+side*13.;
                     MapPathCaptionBox box={cx-ext.x_advance*.5-5.,
                                            cy-14.,ext.x_advance+10.,18.};
                     if(box.x<4.||box.x+box.width>w-4.||
                        box.y<5.||box.y+box.height>h-5.)continue;
                     double penalty=0.;
                     /* Previously placed labels have priority (newest
                      * decoded paths are visited first). */
                     for(guint j=0;j<caption_boxes->len;j++) {
                        const MapPathCaptionBox *used=&g_array_index(
                             caption_boxes,MapPathCaptionBox,j);
                        const double overlap_x=MIN(box.x+box.width,
                            used->x+used->width)-MAX(box.x,used->x);
                        const double overlap_y=MIN(box.y+box.height,
                            used->y+used->height)-MAX(box.y,used->y);
                        if(overlap_x> -5. && overlap_y> -5.)
                           penalty+=10000.;
                     }
                     /* Receiver/source pins and visible spot endpoints
                      * should not be covered by label backgrounds. */
                     for(guint j=0;j<count;j++) {
                        double sx,sy;
                        project(v,sources[j].lon,sources[j].lat,w,h,&sx,&sy);
                        if(period>0.)sx+=round((cx-sx)/period)*period;
                        const double near_x=MAX(box.x-sx,MAX(0.,sx-(box.x+box.width)));
                        const double near_y=MAX(box.y-sy,MAX(0.,sy-(box.y+box.height)));
                        if(hypot(near_x,near_y)<22.)penalty+=2500.;
                     }
                     /* Paths converging on a receiver form a visibly busy
                      * hub even when a caption box does not touch the pin.
                      * Give that neighborhood a broad, smoothly falling
                      * penalty so labels naturally migrate toward the
                      * quieter, remote end of their own path. */
                     for(guint j=0;j<count;j++) {
                        double sx,sy;
                        project(v,sources[j].lon,sources[j].lat,w,h,&sx,&sy);
                        if(period>0.)sx+=round((cx-sx)/period)*period;
                        const double d=hypot(cx-sx,cy-sy);
                        if(d<115.)penalty+=1800.*(1.-d/115.);
                     }
                     /* Avoid laying text across other already-drawn
                      * great-circle paths. Segments are sampled from the
                      * actual projected arcs, not endpoint chords. */
                     for(guint j=0;j<path_segments->len;j++) {
                        MapPathSegment segment=g_array_index(
                           path_segments,MapPathSegment,j);
                        if(period>0.) {
                           const double mid=(segment.x0+segment.x1)*.5;
                           const double shift=round((cx-mid)/period)*period;
                           segment.x0+=shift;segment.x1+=shift;
                        }
                        const double d=map_path_segment_distance(
                           cx,cy,&segment);
                        if(d<58.)penalty+=1250.*(1.-d/58.);
                     }
                     for(guint j=0;j<spot_positions->len;j++) {
                        const MapPathPoint *spot=&g_array_index(
                             spot_positions,MapPathPoint,j);
                        const double sx=period>0.?
                           spot->x+round((cx-spot->x)/period)*period:spot->x;
                        const double near_x=MAX(box.x-sx,MAX(0.,sx-(box.x+box.width)));
                        const double near_y=MAX(box.y-spot->y,MAX(0.,spot->y-(box.y+box.height)));
                        if(hypot(near_x,near_y)<18.)penalty+=800.;
                     }
                     /* Score the current spot as well, and avoid placing
                      * labels too close to the map edge. */
                     const double spotx=period>0.?
                        x1+round((cx-x1)/period)*period:x1;
                     if(spotx>=box.x-16. && spotx<=box.x+box.width+16. &&
                        y1>=box.y-16. && y1<=box.y+box.height+16.)
                        penalty+=1000.;
                     penalty+=1./MAX(1.,MIN(MIN(box.x,w-box.x-box.width),
                                             MIN(box.y,h-box.y-box.height)));
                     if(penalty<lowest) {lowest=penalty;best=box;}
                  }
               if(lowest<800.) {
                  cairo_set_source_rgba(cr,.05,.08,.12,.9);
                  cairo_rectangle(cr,best.x,best.y,best.width,best.height);
                  cairo_fill(cr);
                  map_source(cr,path_color,MAX(.55,alpha));
                  cairo_move_to(cr,best.x+5.,best.y+14.);
                  cairo_show_text(cr,caption);
                  g_array_append_val(caption_boxes,best);
               }
            }
            if(current_path_segments->len)
               g_array_append_vals(path_segments,current_path_segments->data,
                                   current_path_segments->len);
            g_array_unref(current_path_segments);
            if(period>0.) {
               MapPathPoint endpoint={x1,y1};
               g_array_append_val(spot_positions,endpoint);
            }
            /* Match the receiving-source pin and the decoded spot with
             * the same outline, preserving the spot's mode/band glyph. */
            cairo_set_line_width(cr,1.8);
            for(int tile=-2;tile<=2;tile++) {
               const double sx=x1+tile*period;
               if(sx< -12.||sx>w+12.||y1< -12.||y1>h+12.)continue;
               cairo_new_path(cr);
               cairo_arc(cr,sx,y1,8.*map_marker_draw_scale(v),0.,2.*M_PI);
               cairo_stroke(cr);
            }
            cairo_restore(cr);
            drawn++;
         }
      }
      sqlite3_finalize(q);
      g_array_unref(path_segments);
      g_array_unref(spot_positions);
      g_array_unref(caption_boxes);
   }
   /* Draw last, so active listening pins remain visible over the map even
    * with the SDR directory layer disabled. */
   for(guint i=0;i<count;i++) {
      double x,y;
      project(v,sources[i].lon,sources[i].lat,w,h,&x,&y);
      for(int tile=-2;tile<=2;tile++) {
         const double px=x+tile*period;
         if(px< -18.||px>w+18.||y< -18.||y>h+18.)continue;
         cairo_save(cr);
         cairo_set_source_rgba(cr,.05,.08,.12,.94);
         cairo_arc(cr,px,y,10.*map_marker_draw_scale(v),0.,2.*M_PI);
         cairo_fill(cr);
         map_source(cr,sources[i].color,.98);
         cairo_set_line_width(cr,2.5);
         cairo_arc(cr,px,y,8.*map_marker_draw_scale(v),0.,2.*M_PI);
         cairo_stroke(cr);
         cairo_arc(cr,px,y,3.5*map_marker_draw_scale(v),0.,2.*M_PI);
         cairo_fill(cr);
         if(px>=0.&&px<w-90.&&y>=18.&&y<h-10.) {
            char short_name[96];
            /* Up to twenty UTF-8 glyphs may take eighty bytes. */
            g_utf8_strncpy(short_name,sources[i].name,20);
            cairo_set_font_size(cr,map_label_font(v,10.));
            cairo_text_extents_t ext;
            cairo_text_extents(cr,short_name,&ext);
            const double left=px+13.,top=y-14.;
            cairo_set_source_rgba(cr,.04,.08,.12,.83);
            cairo_rectangle(cr,left-3.,top-2.,ext.x_advance+7.,18.);
            cairo_fill(cr);
            map_source(cr,sources[i].color,1.);
            cairo_move_to(cr,left,top+11.);
            cairo_show_text(cr,short_name);
         }
         cairo_restore(cr);
      }
   }
}
/* Never read the core-owned receiver directory from the GTK thread.
 * Reuse the same immutable event snapshot as the directory browser. */
static void map_receiver_request(void) {
   rr_event_message_t request = {.name = "client.receiver.snapshot.request"};
   event_emit_message(&request);
}
static gboolean map_follow_refresh(gpointer data);
static gboolean map_receiver_status_tick(gpointer unused) {
   (void)unused;
   if (map_view.canvas && gtk_widget_get_mapped(map_view.canvas)) {
      const gint64 now=g_get_monotonic_time();
      if(now-map_view.graph_last_requested_us>=5*G_USEC_PER_SEC) {
         map_view.graph_last_requested_us=now;
         const guint8 marker=1;
         rr_event_message_t request={.name=RRCLIENT_AUDIO_SNAPSHOT_REQUEST,
                                     .payload=&marker,.length=sizeof(marker)};
         event_emit_message(&request);
         /* A redraw is needed for graph status, but NOT every second:
          * on a busy map that repeatedly reruns projection, path SQL and
          * all visible Cairo layer composition even with no new data. */
         gtk_widget_queue_draw(map_view.canvas);
      }
   }
   return G_SOURCE_CONTINUE;
}
static gboolean map_receiver_refresh(gpointer unused) {
   (void)unused;
   map_receiver_request();
   return G_SOURCE_CONTINUE;
}
static void map_receiver_snapshot(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if (!msg || !msg->payload || msg->length < sizeof(rr_receiver_directory_snapshot_header_t)) {
      return;
   }
   rr_receiver_directory_snapshot_header_t header;
   memcpy(&header, msg->payload, sizeof(header));
   /* The 10k-row cap also bounds byte multiplication for this fixed
    * receiver row type; comparing uint32_t count with SIZE_MAX on 64-bit
    * is provably false and fails -Werror=type-limits. */
   if (header.count > 10000 || msg->length != sizeof(header) + (size_t)header.count * sizeof(rr_receiver_directory_snapshot_row_t)) {
      return;
   }
   rr_receiver_directory_snapshot_row_t *rows = NULL;
   if (header.count) {
      rows = g_malloc((size_t)header.count * sizeof(*rows));
      memcpy(rows, (const guint8 *)msg->payload + sizeof(header), (size_t)header.count * sizeof(*rows));
   }
   g_free(map_view.receivers);
   map_view.receivers = rows;
   map_view.receiver_count = header.count;
   if (map_view.canvas) {
      gtk_widget_queue_draw(map_view.canvas);
   }
   /* Refresh follow choices when the directory actually changes instead
    * of doing an eager full directory rebuild each second. */
   map_follow_refresh(&map_view);
}
/* Draw a tiny outlined antenna tower rather than another decoder spot. */
static void map_receiver_tower(cairo_t *cr, double x, double y) {
   cairo_save(cr);
   cairo_set_line_width(cr, 1.25);
   cairo_set_source_rgba(cr, .04, .08, .12, .86);
   cairo_rectangle(cr, x - 6.5, y - 10.5, 13, 17);
   cairo_fill(cr);
   cairo_set_source_rgb(cr, .94, .79, .29);
   cairo_move_to(cr, x, y - 8);
   cairo_line_to(cr, x - 5, y + 5);
   cairo_move_to(cr, x, y - 8);
   cairo_line_to(cr, x + 5, y + 5);
   cairo_move_to(cr, x - 4, y + 2);
   cairo_line_to(cr, x + 4, y + 2);
   cairo_move_to(cr, x - 3, y - 2);
   cairo_line_to(cr, x + 3, y - 2);
   cairo_move_to(cr, x - 6, y + 5.5);
   cairo_line_to(cr, x + 6, y + 5.5);
   cairo_stroke(cr);
   cairo_arc(cr, x, y - 9, 1.75, 0, 2 * M_PI);
   cairo_fill(cr);
   cairo_restore(cr);
}
static gboolean map_receiver_visible(const rr_receiver_directory_snapshot_row_t *r) {
   return r && !r->deleted && r->grid[0] && r->url[0] && rr_sdr_source_visible(r->driver, r->catalog, r->manual, map_view.receiver_sources_mask);
}
static void map_draw_receivers(MapView *v, cairo_t *cr, int w, int h) {
   if (!v->sdr_receivers) {
      return;
   }
   for (size_t i = 0; i < v->receiver_count; i++) {
      const rr_receiver_directory_snapshot_row_t *r = &v->receivers[i];
      if (!map_receiver_visible(r)) {
         continue;
      }
      rr_map_bounds_t bounds;
      if (!rr_map_grid_bounds(r->grid, &bounds)) {
         continue;
      }
      double x, y;
      project(v, bounds.lon, bounds.lat, w, h, &x, &y);
      if (x + v->render_offset_x < -8 || x + v->render_offset_x > w + 8 || y < -12 || y > h + 8) {
         continue;
      }
      gboolean connected = rrclient_local_bridge_ui_connected(r->url) || rrclient_receiver_is_connected_any(r->url);
      gboolean connecting = !connected && rrclient_local_bridge_ui_connecting(r->url);
      if (connected || connecting) {
         /* A translucent status background keeps the tower recognizable. */
         cairo_save(cr);
         if (connected) {
            cairo_set_source_rgba(cr, .14, .78, .28, .68);
         } else {
            cairo_set_source_rgba(cr, 1., .82, .12, .75);
         }
         cairo_new_path(cr);
         cairo_arc(cr,x,y-3.*map_marker_draw_scale(v),
                   12.*map_marker_draw_scale(v),0.,2*M_PI);
         cairo_fill(cr);
         cairo_restore(cr);
      }
      cairo_save(cr);
      cairo_translate(cr,x,y);
      cairo_scale(cr,map_marker_draw_scale(v),map_marker_draw_scale(v));
      map_receiver_tower(cr,0.,0.);
      cairo_restore(cr);
   }
}
static void map_receiver_catalog_changed(const rr_event_message_t *msg, void *unused) {
   (void)msg;
   (void)unused;
   map_receiver_request();
}
static void map_receiver_sources_changed(const rr_event_message_t *msg, void *unused) {
   (void)msg;
   (void)unused;
   map_view.receiver_sources_mask = rr_sdr_sources_load();
   if (map_view.canvas) {
      gtk_widget_queue_draw(map_view.canvas);
   }
}
/* Normalize translation instead of allowing indefinite horizontal drift.
 * At zoom >= 1 a single world is at least one viewport wide; at most
 * two adjacent copies can be visible at any instant. */
/* User markers are deliberately overlaid after the map's wrapped world
 * copies, so each location is painted in each visible geographic tile. */
static void map_user_markers_draw(MapView *v, cairo_t *cr, int width, int height) {
   if (!v->saved_markers || !v->user_markers) {
      return;
   }
   double period = width * v->zoom;
   for (guint i = 0; i < v->user_markers->len; i++) {
      const MapUserMarker *m = g_ptr_array_index(v->user_markers, i);
      double x, y;
      project(v, m->lon, m->lat, width, height, &x, &y);
      for (int copy = -1; copy <= 1; copy++) {
         double px = x + copy * period;
         if (px < -110. || px > width + 110. || y < -16. || y > height + 16.) {
            continue;
         }
         cairo_save(cr);
         map_source(cr, m->color, .20);
         cairo_new_path(cr);
         cairo_arc(cr,px,y,11.*map_marker_draw_scale(v),0.,2*M_PI);
         cairo_fill(cr);
         map_source(cr, m->color, .98);
         cairo_set_line_width(cr,2.*map_marker_draw_scale(v));
         cairo_new_path(cr);
         const double sz=map_marker_draw_scale(v);
         /* Personal marker shapes are distinct from modem decode glyphs. */
         switch(MIN(m->symbol,5u)) {
         case 1: /* Dot */
            cairo_arc(cr,px,y,5.5*sz,0.,2.*M_PI);
            cairo_fill(cr);break;
         case 2: /* Five-point star */
            for(int k=0;k<10;k++) {
               double a=-M_PI/2.+k*M_PI/5.;
               double radius=(k&1?3.:8.)*sz;
               double x0=px+cos(a)*radius,y0=y+sin(a)*radius;
               if(!k)cairo_move_to(cr,x0,y0);else cairo_line_to(cr,x0,y0);
            }
            cairo_close_path(cr);cairo_fill(cr);break;
         case 3: /* Diamond */
            cairo_move_to(cr,px,y-8.*sz);cairo_line_to(cr,px+7.*sz,y);
            cairo_line_to(cr,px,y+8.*sz);cairo_line_to(cr,px-7.*sz,y);
            cairo_close_path(cr);cairo_fill(cr);break;
         case 4: /* Flag */
            cairo_move_to(cr,px-5.*sz,y+9.*sz);
            cairo_line_to(cr,px-5.*sz,y-9.*sz);
            cairo_line_to(cr,px+8.*sz,y-7.*sz);
            cairo_line_to(cr,px-5.*sz,y-2.*sz);
            cairo_close_path(cr);cairo_fill(cr);break;
         case 5: /* Cross */
            cairo_set_line_width(cr,3.5*sz);
            cairo_move_to(cr,px-7.*sz,y);cairo_line_to(cr,px+7.*sz,y);
            cairo_move_to(cr,px,y-7.*sz);cairo_line_to(cr,px,y+7.*sz);
            cairo_stroke(cr);break;
         default: /* Classic saved-location pushpin. */
            cairo_arc(cr,px,y-4.*sz,5.*sz,0.,2.*M_PI);
            cairo_fill(cr);
            cairo_new_path(cr);
            cairo_move_to(cr,px,y-1.*sz);
            cairo_line_to(cr,px,y+10.*sz);
            cairo_set_line_width(cr,2.5*sz);
            cairo_stroke(cr);break;
         }
         cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
         cairo_set_font_size(cr, map_label_font(v, 11.));
         char *caption = NULL;
         if (g_utf8_strlen(m->name, -1) > 28) {
            char *prefix = g_utf8_substring(m->name, 0, 27);
            caption = g_strconcat(prefix, "…", NULL);
            g_free(prefix);
         } else {
            caption = g_strdup(m->name);
         }
         cairo_text_extents_t ext;
         cairo_text_extents(cr, caption, &ext);
         double label_x = px - ext.x_bearing + 12.*map_marker_draw_scale(v);
         if (label_x + ext.width > width - 3.) {
            label_x = px - ext.x_bearing - ext.width - 14.;
         }
         double label_y = y + 4.;
         cairo_set_source_rgba(cr, 0., 0., 0., .75);
         cairo_rectangle(cr, label_x + ext.x_bearing - 3., label_y + ext.y_bearing - 3., ext.width + 6., ext.height + 6.);
         cairo_fill(cr);
         cairo_set_source_rgba(cr, 1., 1., 1., .98);
         cairo_move_to(cr, label_x, label_y);
         cairo_show_text(cr, caption);
         g_free(caption);
         cairo_restore(cr);
      }
   }
}
static MapUserMarker *map_user_marker_at(GtkWidget *widget, double px, double py) {
   MapView *v = &map_view;
   if (!v->saved_markers || !v->user_markers) {
      return NULL;
   }
   int width = gtk_widget_get_allocated_width(widget);
   int height = gtk_widget_get_allocated_height(widget);
   if (width <= 0 || height <= 0) {
      return NULL;
   }
   double period = width * v->zoom, nearest = 13. * 13.;
   MapUserMarker *found = NULL;
   for (guint i = 0; i < v->user_markers->len; i++) {
      MapUserMarker *m = g_ptr_array_index(v->user_markers, i);
      double x, y;
      project(v, m->lon, m->lat, width, height, &x, &y);
      double dx = period > 0. ? remainder(px - x, period) : px - x;
      double dy = py - y, dist = dx * dx + dy * dy;
      if (dist < nearest) {
         nearest = dist;
         found = m;
      }
   }
   return found;
}
/* Attach previously looked-up callbook details without refreshing QRZ or
 * running callsign-lookup from a pointer-motion/tooltip callback. */
static gchar *map_tooltip_with_callbook(const char *summary,const char *call) {
   gchar *cached=rrclient_callsign_cached_details(call);
   if(!cached)return g_strdup(summary);
   gchar *result=g_strdup_printf("%s\n\nCallsign lookup (cached):\n%s",summary,cached);
   g_free(cached);
   return result;
}
static gboolean map_user_marker_tooltip(GtkWidget *widget, gint x, gint y, gboolean keyboard, GtkTooltip *tooltip, gpointer unused) {
   (void)unused;
   if (keyboard) {
      return FALSE;
   }
   MapUserMarker *m = map_user_marker_at(widget, (double)x, (double)y);
   if (!m) {
      return FALSE;
   }
   char *created=map_marker_time(m->created_at);
   char *heard=map_marker_time(m->last_decoded_at);
   char freq[72];
   map_rf_frequency_label(m->frequency_hz,freq,sizeof(freq));
   char *body=g_strdup_printf("%s%s%s\n%s: %.6f°, %.6f°\n"
      "RF dial: %s\nCreated: %s\nLast decoded: %s%s%s",
      m->name,m->callsign[0]?" / ":"",m->callsign,
      m->grid[0]?"Grid / coordinates":"Coordinates",m->lat,m->lon,
      freq,created,heard,m->note[0]?"\nNote: ":"",m->note);
   g_free(created);g_free(heard);
   gchar *positioned=map_marker_details_with_receiver(&map_view,body,
                                                      m->lat,m->lon,NULL);
   gchar *details=map_tooltip_with_callbook(positioned,m->callsign);
   g_free(positioned);
   gtk_tooltip_set_text(tooltip, details);
   g_free(details);
   g_free(body);
   return TRUE;
}
/* A persistent marker is an operator annotation, not a decode. Editing
 * its coordinates or name must never rewrite the historical RX event. */
static gboolean map_saved_marker_edit(MapUserMarker *marker,gboolean creating) {
   if(!marker) return FALSE;
   GtkWidget *parent=map_view.page?gtk_widget_get_toplevel(map_view.page):NULL;
   GtkWidget *dlg=gtk_dialog_new_with_buttons(creating?
      (marker->source[0] && strcmp(marker->source,"Manual")?
       "Save decoded marker":"Place Marker"):"Edit saved marker",
      GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg),420,420);
   GtkWidget *grid=gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   gtk_grid_set_row_spacing(GTK_GRID(grid),8);
   gtk_grid_set_column_spacing(GTK_GRID(grid),8);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))),grid,TRUE,TRUE,0);
   GtkWidget *name=gtk_entry_new(),*call=gtk_entry_new(),*locator=gtk_entry_new();
   GtkWidget *lat=gtk_entry_new(),*lon=gtk_entry_new();
   GtkWidget *symbol=gtk_combo_box_text_new();
   const char *symbols[]={"Pushpin","Dot","Star","Diamond","Flag","Cross"};
   for(guint i=0;i<G_N_ELEMENTS(symbols);i++)
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(symbol),symbols[i]);
   gtk_combo_box_set_active(GTK_COMBO_BOX(symbol),(gint)MIN(marker->symbol,5u));
   gtk_entry_set_placeholder_text(GTK_ENTRY(lat),"e.g. 38.367000");
   gtk_entry_set_placeholder_text(GTK_ENTRY(lon),"e.g. -81.756000");
   GtkWidget *note=gtk_text_view_new();
   gtk_entry_set_max_length(GTK_ENTRY(name),127);
   gtk_entry_set_max_length(GTK_ENTRY(call),31);
   gtk_entry_set_max_length(GTK_ENTRY(locator),8);
   gtk_entry_set_text(GTK_ENTRY(name),marker->name);
   gtk_entry_set_text(GTK_ENTRY(call),marker->callsign);
   gtk_entry_set_text(GTK_ENTRY(locator),marker->grid);
   if(isfinite(marker->lat) && marker->lat>=-90. && marker->lat<=90.) {
      char coordinate[40];
      g_snprintf(coordinate,sizeof(coordinate),"%.6f",marker->lat);
      gtk_entry_set_text(GTK_ENTRY(lat),coordinate);
   }
   if(isfinite(marker->lon) && marker->lon>=-180. && marker->lon<=180.) {
      char coordinate[40];
      g_snprintf(coordinate,sizeof(coordinate),"%.6f",marker->lon);
      gtk_entry_set_text(GTK_ENTRY(lon),coordinate);
   }
   gtk_widget_set_tooltip_text(locator,
      "Optional Maidenhead grid (2/4/6/8 characters). If supplied, its center is used instead of the coordinate fields.");
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(note),GTK_WRAP_WORD_CHAR);
   gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note)),marker->note,-1);
   GtkWidget *inputs[]={name,call,locator,lat,lon,symbol,note};
   const char *field_titles[]={"Label","Callsign","Maidenhead grid","Latitude","Longitude","Symbol","Notes"};
   for(guint i=0;i<G_N_ELEMENTS(inputs);i++) {
      GtkWidget *label=gtk_label_new(field_titles[i]);
      gtk_label_set_xalign(GTK_LABEL(label),0.);
      gtk_widget_set_halign(label,GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid),label,0,(gint)i,1,1);
      if(i==6) {
         GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
         gtk_widget_set_size_request(scroll,320,100);
         gtk_container_add(GTK_CONTAINER(scroll),note);
         gtk_grid_attach(GTK_GRID(grid),scroll,1,(gint)i,1,1);
      } else {
         gtk_widget_set_hexpand(inputs[i],TRUE);
         gtk_grid_attach(GTK_GRID(grid),inputs[i],1,(gint)i,1,1);
      }
   }
   char *created=map_marker_time(marker->created_at);
   char *heard=map_marker_time(marker->last_decoded_at);
   char dial[72];
   map_rf_frequency_label(marker->frequency_hz,dial,sizeof(dial));
   char *provenance=g_strdup_printf(
      "Source: %s · Mode: %s · RF dial: %s\nCreated: %s\nLast decoded: %s",
      marker->source[0]?marker->source:"Manual",
      marker->mode[0]?marker->mode:"—",
      dial,created,heard);
   GtkWidget *meta=gtk_label_new(provenance);
   gtk_label_set_xalign(GTK_LABEL(meta),0.);
   gtk_label_set_line_wrap(GTK_LABEL(meta),TRUE);
   gtk_grid_attach(GTK_GRID(grid),meta,0,7,2,1);
   g_free(created);g_free(heard);g_free(provenance);
   gtk_widget_show_all(dlg);
   gboolean saved=FALSE;
   for(;;) {
      if(gtk_dialog_run(GTK_DIALOG(dlg))!=GTK_RESPONSE_ACCEPT)break;
      char *label=g_strdup(gtk_entry_get_text(GTK_ENTRY(name)));
      char *callsign=g_strdup(gtk_entry_get_text(GTK_ENTRY(call)));
      char *square=g_strdup(gtk_entry_get_text(GTK_ENTRY(locator)));
      g_strstrip(label);g_strstrip(callsign);g_strstrip(square);
      GtkTextBuffer *buf=gtk_text_view_get_buffer(GTK_TEXT_VIEW(note));
      GtkTextIter first,last;
      gtk_text_buffer_get_bounds(buf,&first,&last);
      char *memo=gtk_text_buffer_get_text(buf,&first,&last,FALSE);
      rr_map_bounds_t bounds={0};
      gboolean grid_valid=*square && rr_map_grid_bounds(square,&bounds);
      const char *latitude=gtk_entry_get_text(GTK_ENTRY(lat));
      const char *longitude=gtk_entry_get_text(GTK_ENTRY(lon));
      char *endlat=NULL,*endlon=NULL;
      double latitude_value=g_ascii_strtod(latitude,&endlat);
      double longitude_value=g_ascii_strtod(longitude,&endlon);
      while(endlat && g_ascii_isspace(*endlat))endlat++;
      while(endlon && g_ascii_isspace(*endlon))endlon++;
      gboolean coordinates_valid=latitude && *latitude &&
         longitude && *longitude && endlat!=latitude && endlon!=longitude &&
         endlat && !*endlat && endlon && !*endlon &&
         isfinite(latitude_value) && isfinite(longitude_value) &&
         latitude_value>=-90. && latitude_value<=90. &&
         longitude_value>=-180. && longitude_value<=180.;
      gboolean valid=!!*label && g_utf8_validate(label,-1,NULL) &&
          g_utf8_validate(memo,-1,NULL) && strlen(memo)<sizeof(marker->note) &&
          strlen(label)<sizeof(marker->name) &&
          strlen(square)<sizeof(marker->grid) &&
          (!*square || grid_valid) && (grid_valid || coordinates_valid);
      if(valid && (!creating || (map_view.user_markers &&
                     map_view.user_markers->len<MAP_USER_MARKER_LIMIT))) {
         g_strlcpy(marker->name,label,sizeof(marker->name));
         g_strlcpy(marker->callsign,callsign,sizeof(marker->callsign));
         g_strlcpy(marker->grid,square,sizeof(marker->grid));
         g_strlcpy(marker->note,memo,sizeof(marker->note));
         marker->lat=grid_valid?bounds.lat:latitude_value;
         marker->lon=grid_valid?bounds.lon:longitude_value;
         marker->symbol=(guint)MAX(0,gtk_combo_box_get_active(GTK_COMBO_BOX(symbol)));
         if(creating) {
            MapUserMarker *copy=g_new0(MapUserMarker,1);
            *copy=*marker;
            char *id=g_uuid_string_random();
            g_strlcpy(copy->uuid,id,sizeof(copy->uuid));
            g_free(id);
            if(!copy->created_at)copy->created_at=(gint64)time(NULL);
            g_ptr_array_add(map_view.user_markers,copy);
         }
         map_user_markers_save();
         if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
         saved=TRUE;
      } else {
         GtkWidget *err=gtk_message_dialog_new(GTK_WINDOW(dlg),GTK_DIALOG_MODAL,
            GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
            "Enter a label and either a valid Maidenhead grid or both "
            "latitude (-90..90) and longitude (-180..180). "
            "Check text lengths and the saved-marker limit.");
         gtk_dialog_run(GTK_DIALOG(err));
         gtk_widget_destroy(err);
      }
      g_free(label);g_free(callsign);g_free(square);g_free(memo);
      if(saved)break;
   }
   gtk_widget_destroy(dlg);
   return saved;
}
/* All Place Marker entry points use the same persistent editor.
 * The toolbar intentionally supplies no coordinates; a map context menu
 * supplies the right-click geographic position. */
typedef struct {
   gboolean has_location;
   double lat,lon;
} MapPlaceMarkerLocation;
static gboolean map_place_marker_idle(gpointer data) {
   MapPlaceMarkerLocation *location=data;
   if(!map_view.user_markers)map_user_markers_load();
   MapUserMarker marker={0};
   marker.lat=location->has_location?location->lat:NAN;
   marker.lon=location->has_location?location->lon:NAN;
   g_strlcpy(marker.source,"Manual",sizeof(marker.source));
   gdk_rgba_parse(&marker.color,"#ffcc44");
   (void)map_saved_marker_edit(&marker,TRUE);
   return G_SOURCE_REMOVE;
}
static void map_place_marker_activate(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   MapPlaceMarkerLocation *location=g_object_get_data(
      G_OBJECT(item),"map-place-location");
   MapPlaceMarkerLocation *snapshot=g_new0(MapPlaceMarkerLocation,1);
   if(location)*snapshot=*location;
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,map_place_marker_idle,
                   snapshot,g_free);
}
static void map_place_marker_button_clicked(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   MapPlaceMarkerLocation *location=g_new0(MapPlaceMarkerLocation,1);
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,map_place_marker_idle,
                   location,g_free);
}
static void map_saved_marker_edit_clicked(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *uuid=g_object_get_data(G_OBJECT(item),"map-marker-id");
   MapUserMarker *m=map_user_marker_find(uuid);
   if(m) (void)map_saved_marker_edit(m,FALSE);
}
static void map_callsign_lookup(const char *call) {
   if(!call || !*call || strlen(call)>24) return;
   for(const char *p=call;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='/')return;
   char *escaped=g_uri_escape_string(call,"/",TRUE);
   char *url=g_strdup_printf("https://www.qrz.com/db/%s",escaped);
   GError *error=NULL;
   GtkWidget *parent=map_view.page?gtk_widget_get_toplevel(map_view.page):NULL;
   if(!gtk_show_uri_on_window(GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,url,
                              GDK_CURRENT_TIME,&error)) {
      g_warning("Map callsign lookup: %s",error?error->message:"Unable to open URL");
      g_clear_error(&error);
   }
   g_free(url);g_free(escaped);
}
static void map_qrz_call_lookup(const char *call) {
   if(!call || !*call || strlen(call)>24 || !rrclient_qrz_lookup_available())
      return;
   for(const unsigned char *p=(const unsigned char *)call;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='/' && *p!='-' && *p!='.')
         return;
   char *args[]={(char *)"qrz",(char *)call,NULL};
   (void)cmd_qrz(2,args);
}
static void map_saved_marker_qrz_clicked(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *uuid=g_object_get_data(G_OBJECT(item),"map-marker-id");
   MapUserMarker *m=map_user_marker_find(uuid);
   if(m)map_qrz_call_lookup(m->callsign);
}
static void map_saved_marker_lookup_clicked(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *uuid=g_object_get_data(G_OBJECT(item),"map-marker-id");
   MapUserMarker *m=map_user_marker_find(uuid);
   if(m)map_callsign_lookup(m->callsign);
}
static void map_user_marker_rename(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *uuid = g_object_get_data(G_OBJECT(item), "map-marker-id");
   MapUserMarker *m = map_user_marker_find(uuid);
   if (!m) {
      return;
   }
   GtkWidget *parent = map_view.page ? gtk_widget_get_toplevel(map_view.page) : NULL;
   GtkWidget *dlg =
      gtk_dialog_new_with_buttons("Rename marker", GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                  "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *entry = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(entry), 127);
   gtk_entry_set_text(GTK_ENTRY(entry), m->name);
   gtk_container_set_border_width(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), 12);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), entry, FALSE, FALSE, 0);
   gtk_widget_show_all(dlg);
   if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
      char *text = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
      g_strstrip(text);
      if (*text && g_utf8_validate(text, -1, NULL)) {
         g_strlcpy(m->name, text, sizeof(m->name));
         map_user_markers_save();
         if (map_view.canvas) {
            gtk_widget_queue_draw(map_view.canvas);
         }
      }
      g_free(text);
   }
   gtk_widget_destroy(dlg);
}
static void map_user_marker_delete(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *uuid = g_object_get_data(G_OBJECT(item), "map-marker-id");
   if (!uuid || !map_view.user_markers) {
      return;
   }
   for (guint i = 0; i < map_view.user_markers->len; i++) {
      MapUserMarker *m = g_ptr_array_index(map_view.user_markers, i);
      if (strcmp(m->uuid, uuid)) {
         continue;
      }
      GtkWidget *parent=map_view.page?gtk_widget_get_toplevel(map_view.page):NULL;
      GtkWidget *dialog=gtk_message_dialog_new(
         GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,
         "Clear saved marker %s?",m->name);
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
         "This removes the persistent name, notes and timestamps. "
         "The original decoder history is not changed.");
      gtk_dialog_add_buttons(GTK_DIALOG(dialog),"_Cancel",GTK_RESPONSE_CANCEL,
                             "_Clear Marker",GTK_RESPONSE_ACCEPT,NULL);
      const gint answer=gtk_dialog_run(GTK_DIALOG(dialog));
      gtk_widget_destroy(dialog);
      if(answer!=GTK_RESPONSE_ACCEPT)return;
      g_ptr_array_remove_index(map_view.user_markers, i);
      map_user_markers_save();
      if (map_view.canvas) {
         gtk_widget_queue_draw(map_view.canvas);
      }
      return;
   }
}
static void map_user_marker_color(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *uuid = g_object_get_data(G_OBJECT(item), "map-marker-id");
   MapUserMarker *m = map_user_marker_find(uuid);
   if (!m) {
      return;
   }
   GtkWidget *parent = map_view.page ? gtk_widget_get_toplevel(map_view.page) : NULL;
   GtkWidget *dlg = gtk_color_chooser_dialog_new("Marker color", GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL);
   gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(dlg), &m->color);
   if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
      gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(dlg), &m->color);
      map_user_markers_save();
      if (map_view.canvas) {
         gtk_widget_queue_draw(map_view.canvas);
      }
   }
   gtk_widget_destroy(dlg);
}
static gboolean map_user_marker_context(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)unused;
   if (event->button != GDK_BUTTON_SECONDARY) {
      return FALSE;
   }
   MapUserMarker *m = map_user_marker_at(widget, event->x, event->y);
   if (!m) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   gchar *description=g_strdup_printf("%s%s%s%s%s",m->name,
      m->callsign[0]?" / ":"",m->callsign,
      m->note[0]?"\nNote: ":"",m->note);
   map_marker_details_menu_add_callbook(menu,description,m->lat,m->lon,
                                           NULL,m->callsign);
   g_free(description);
   const struct {
      const char *name;
      GCallback callback;
   } actions[] = {
      {"Edit Marker…",G_CALLBACK(map_saved_marker_edit_clicked)},
      {"Lookup Callsign",G_CALLBACK(map_saved_marker_lookup_clicked)},
      {"Lookup on QRZ",G_CALLBACK(map_saved_marker_qrz_clicked)},
      {"Rename",G_CALLBACK(map_user_marker_rename)},
      {"Clear Marker",G_CALLBACK(map_user_marker_delete)},
      {"Change Color",G_CALLBACK(map_user_marker_color)}};
   for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
      GtkWidget *action = gtk_menu_item_new_with_label(actions[i].name);
      g_object_set_data_full(G_OBJECT(action), "map-marker-id", g_strdup(m->uuid), g_free);
      if(i==1 && !m->callsign[0])gtk_widget_set_sensitive(action,FALSE);
      if(i==2 && (!m->callsign[0] || !rrclient_qrz_lookup_available()))
         gtk_widget_set_sensitive(action,FALSE);
      g_signal_connect(action, "activate", actions[i].callback, NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), action);
   }
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   return TRUE;
}
/* Equirectangular map: horizontal distance is measured along the latitude
 * passing through the viewport center. Keep the scale outside world tiling. */
/* A map-relative position survives window resizes and HiDPI changes.
 * Clamp to the drawable map viewport: the entire legend stays reachable. */
#define MAP_LEGEND_WIDTH 244.
#define MAP_LEGEND_HEIGHT 373.
#define MAP_LEGEND_MARGIN 12.
static gboolean map_legend_rect(MapView *v,int w,int h,double *x,double *y) {
   if(w<260 || h<380)return FALSE;
   const double max_x=MAX(0.,w-MAP_LEGEND_WIDTH);
   const double max_y=MAX(0.,h-MAP_LEGEND_HEIGHT);
   *x=CLAMP(v->legend_x,0.,1.)*max_x;
   *y=CLAMP(v->legend_y,0.,1.)*max_y;
   return TRUE;
}
static gboolean map_legend_hit(MapView *v,int w,int h,double px,double py) {
   double x,y;
   return v->legend_visible && map_legend_rect(v,w,h,&x,&y) &&
      px>=x && py>=y && px<x+MAP_LEGEND_WIDTH && py<y+MAP_LEGEND_HEIGHT;
}
static void map_legend_save(MapView *v);
/* The lower-left scale owns these controls, independent of toolbar DPI.
 * Keep its hit rectangle identical to its Cairo-drawn background. */
static double map_scale_x(MapView *v,int w,int h) {
   double lx=0.,ly=0.;
   return v->legend_visible && map_legend_rect(v,w,h,&lx,&ly) &&
          lx<265. && ly+MAP_LEGEND_HEIGHT>h-60. && w>=490 ?
          270. : 17.;
}
static gboolean map_scale_control_hit(MapView *v,int w,int h,
                                      double px,double py,int *which) {
   if(w<260 || h<75)return FALSE;
   const double x=map_scale_x(v,w,h)+2.;
   const double y=h-19.-67.;
   if(px<x || py<y || px>=x+100. || py>=y+28.)return FALSE;
   *which=(int)((px-x)/33.333333);
   return TRUE;
}
static void map_draw_scale(MapView *v, cairo_t *cr, int w, int h) {
   if (w < 130 || h < 75 || v->zoom <= 0.) {
      return;
   }
   double latitude = CLAMP(180. * v->pan_y / (h * v->zoom), -89.9, 89.9);
   double km_per_pixel = 40075.017 * cos(latitude * M_PI / 180.) / (w * v->zoom);
   if (!isfinite(km_per_pixel) || km_per_pixel <= 0.) {
      return;
   }
   const double available = MIN(150., MAX(50., w * .25));
   double target = available * km_per_pixel;
   double magnitude = pow(10., floor(log10(target)));
   double nice = target / magnitude >= 5. ? 5. : target / magnitude >= 2. ? 2. : 1.;
   double km = nice * magnitude;
   double pixels = km / km_per_pixel;
   if (!isfinite(pixels) || pixels < 1.) {
      return;
   }
   char metric[32],imperial[32],label[80];
   if(km>=1.)g_snprintf(metric,sizeof(metric),"%.0f km",km);
   else g_snprintf(metric,sizeof(metric),"%.0f m",km*1000.);
   const double miles=km*.621371192;
   if(miles>=.1)g_snprintf(imperial,sizeof(imperial),"%.1f mi",miles);
   else g_snprintf(imperial,sizeof(imperial),"%.0f ft",km*3280.839895);
   g_snprintf(label,sizeof(label),"%s / %s",
      v->measure_metric?metric:imperial,v->measure_metric?imperial:metric);
   cairo_save(cr);
   /* Keep the scale clear of a legend snapped to the bottom-left. */
   double legend_x=0.,legend_y=0.;
   const gboolean legend_bottom_left =
      v->legend_visible && map_legend_rect(v,w,h,&legend_x,&legend_y) &&
      legend_x<265. && legend_y+MAP_LEGEND_HEIGHT>h-60.;
   const double x = legend_bottom_left && w >= 490 ? 270. : 17., base = h - 19.;
   cairo_select_font_face(cr,"Sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr,map_label_font(v,12.));
   cairo_text_extents_t label_extents;
   cairo_text_extents(cr,label,&label_extents);
   cairo_set_source_rgba(cr, 0., 0., 0., .68);
   cairo_rectangle(cr, x - 8., base - 76.,
      MAX(MAX(pixels + 25.,label_extents.x_advance + 22.),114.),87.);
   cairo_fill(cr);
   /* Three compact scale-owned actions: minus, plus, locate active SDR.
    * Draw in logical pixels, no theme-dependent oversized toolbar buttons. */
   const char *symbols[]={"−","+","⌖"};
   cairo_set_font_size(cr,17.);
   for(int i=0;i<3;i++) {
      const double bx=x+2.+i*33.333333,by=base-67.;
      cairo_set_source_rgba(cr,.28,.36,.42,.82);
      cairo_rectangle(cr,bx,by,32.,28.);
      cairo_fill(cr);
      cairo_set_source_rgba(cr,.94,.97,1.,1.);
      cairo_move_to(cr,bx+10.,by+20.);
      cairo_show_text(cr,symbols[i]);
   }
   cairo_set_source_rgb(cr, 1., 1., 1.);
   cairo_set_line_width(cr, 2.);
   cairo_move_to(cr, x, base - 8.);
   cairo_line_to(cr, x, base);
   cairo_line_to(cr, x + pixels, base);
   cairo_line_to(cr, x + pixels, base - 8.);
   cairo_stroke(cr);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr, map_label_font(v, 12.));
   cairo_move_to(cr, x, base - 15.);
   cairo_show_text(cr, label);
   cairo_restore(cr);
}

static gboolean map_hf_xml_number(const char *xml,const char *tag,double *out) {
   gchar *open=g_strdup_printf("<%s>",tag);
   const char *p=strstr(xml,open);
   g_free(open);
   if(!p)return FALSE;
   p=strchr(p,'>');
   if(!p)return FALSE;
   p++;
   char *end=NULL;
   double val=g_ascii_strtod(p,&end);
   if(end==p || !isfinite(val) || val<0. || val>1000. || *end!='<')
      return FALSE;
   *out=val;
   return TRUE;
}
static void map_hf_conditions_refresh(MapView *v) {
   gint64 now=g_get_monotonic_time();
   if(v->hf_checked_at && now-v->hf_checked_at<60*G_TIME_SPAN_SECOND)return;
   v->hf_checked_at=now;
   gchar *xml=rrclient_database_setting_get("script.hf.cache.xml");
   v->hf_cached=xml && map_hf_xml_number(xml,"solarflux",&v->hf_sfi)
      && map_hf_xml_number(xml,"kindex",&v->hf_k)
      && map_hf_xml_number(xml,"aindex",&v->hf_a);
   g_free(xml);
}

/* Overlay legend stays on the map, outside repeated world tiles. */
/* Interactive map ruler. The projected straight line follows a constant
 * bearing (rhumb line); the short/long routes use great-circle geometry.
 * All reported distances are spherical approximations (R=6371.0088 km). */
#define MAP_MEASURE_RADIUS_KM 6371.0088
static double map_measure_lon_delta(double from,double to) {
   return remainder(to-from,360.)*M_PI/180.;
}
static void map_measure_vector(double lat,double lon,double out[3]) {
   const double p=lat*M_PI/180., l=lon*M_PI/180.;
   out[0]=cos(p)*cos(l);
   out[1]=cos(p)*sin(l);
   out[2]=sin(p);
}
static double map_measure_angle(const double a[3],const double b[3],
                                double axis[3]) {
   axis[0]=a[1]*b[2]-a[2]*b[1];
   axis[1]=a[2]*b[0]-a[0]*b[2];
   axis[2]=a[0]*b[1]-a[1]*b[0];
   const double norm=hypot(hypot(axis[0],axis[1]),axis[2]);
   const double dot=CLAMP(a[0]*b[0]+a[1]*b[1]+a[2]*b[2],-1.,1.);
   if(norm>1.e-10)for(unsigned i=0;i<3;i++)axis[i]/=norm;
   else {
      /* Identical or antipodal points have no unique great-circle plane. */
      double aux[3]={0.,0.,1.};
      if(fabs(a[2])>.95){aux[0]=0.;aux[1]=1.;aux[2]=0.;}
      axis[0]=a[1]*aux[2]-a[2]*aux[1];
      axis[1]=a[2]*aux[0]-a[0]*aux[2];
      axis[2]=a[0]*aux[1]-a[1]*aux[0];
      const double n=hypot(hypot(axis[0],axis[1]),axis[2]);
      if(n>0.)for(unsigned i=0;i<3;i++)axis[i]/=n;
   }
   return atan2(norm,dot);
}
static double map_measure_distance(double lat1_deg,double lon1,
                                   double lat2,double lon2,guint mode) {
   const double lat1=lat1_deg*M_PI/180.;
   const double latb=lat2*M_PI/180.;
   const double dl=map_measure_lon_delta(lon1,lon2);
   if(mode==0) {
      const double dp=latb-lat1;
      const double a=CLAMP(lat1,-M_PI/2+1.e-9,M_PI/2-1.e-9);
      const double b=CLAMP(latb,-M_PI/2+1.e-9,M_PI/2-1.e-9);
      const double psi=log(tan(M_PI/4+b/2)/tan(M_PI/4+a/2));
      const double q=fabs(psi)>1.e-10?dp/psi:cos(lat1);
      return MAP_MEASURE_RADIUS_KM*hypot(dp,q*dl);
   }
   double a[3],b[3],axis[3];
   map_measure_vector(lat1_deg,lon1,a);
   map_measure_vector(lat2,lon2,b);
   const double angle=map_measure_angle(a,b,axis);
   return MAP_MEASURE_RADIUS_KM*(mode==2?2.*M_PI-angle:angle);
}
static void map_measure_refresh(MapView *v);
static void map_measure_format(const MapView *v,double km,char *text,size_t size) {
   char metric[32],imperial[32];
   if(km<1.)g_snprintf(metric,sizeof(metric),"%.0f m",km*1000.);
   else g_snprintf(metric,sizeof(metric),"%.1f km",km);
   const double miles=km*.621371192;
   if(miles<.1)g_snprintf(imperial,sizeof(imperial),"%.0f ft",km*3280.839895);
   else g_snprintf(imperial,sizeof(imperial),"%.1f mi",miles);
   g_snprintf(text,size,"%s (%s)",
      v->measure_metric?metric:imperial,v->measure_metric?imperial:metric);
}
static void map_measure_units_changed(GtkComboBox *combo,gpointer user) {
   MapView *v=user;
   const gint index=gtk_combo_box_get_active(combo);
   if(index<0 || index>1)return;
   v->measure_metric=index==1;
   const char *choice=v->measure_metric?"metric":"miles";
   /* Update both the live global config and its persisted preference.
    * Other clients of units.distance should see the change immediately. */
   (void)cfg_set_value("units.distance",choice);
   (void)rrclient_database_setting_set("units.distance",choice);
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
/* Reorderable waypoint list carries each original index in column zero.
 * Reordering changes point order but never their geographical positions. */
static void map_measure_rows_reordered(GtkTreeModel *model,GtkTreePath *path,
                                      GtkTreeIter *iter,gint *order,gpointer user) {
   (void)path;(void)iter;(void)order;
   MapView *v=user;
   if(v->measure_list_updating || !v->measure_points)return;
   double lat[MAP_MEASURE_MAX_POINTS],lon[MAP_MEASURE_MAX_POINTS];
   memcpy(lat,v->measure_lat,sizeof(lat));
   memcpy(lon,v->measure_lon,sizeof(lon));
   GtkTreeIter row;
   gboolean more=gtk_tree_model_get_iter_first(model,&row);
   guint position=0;
   while(more && position<v->measure_points) {
      gint old=-1;
      gtk_tree_model_get(model,&row,0,&old,-1);
      if(old<0 || (guint)old>=v->measure_points)return;
      v->measure_lat[position]=lat[old];
      v->measure_lon[position]=lon[old];
      position++;
      more=gtk_tree_model_iter_next(model,&row);
   }
   if(position!=v->measure_points)return;
   v->measure_drag_point=0;
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_measure_list_refresh(MapView *v) {
   if(!v->measure_store)return;
   v->measure_list_updating=TRUE;
   gtk_list_store_clear(v->measure_store);
   double accumulated=0.;
   for(guint i=0;i<v->measure_points;i++) {
      char span[40],total[40],label[180];
      double km=0.;
      if(i)km=map_measure_distance(v->measure_lat[i-1],
          v->measure_lon[i-1],v->measure_lat[i],v->measure_lon[i],
          v->measure_mode);
      accumulated+=km;
      map_measure_format(v,km,span,sizeof(span));
      map_measure_format(v,accumulated,total,sizeof(total));
      g_snprintf(label,sizeof(label),
         "%u  %+.4f°, %+.4f°  · %s / %s",
         i+1,v->measure_lat[i],v->measure_lon[i],
         i?span:"start",total);
      GtkTreeIter row;
      gtk_list_store_append(v->measure_store,&row);
      gtk_list_store_set(v->measure_store,&row,0,(gint)i,1,label,-1);
   }
   v->measure_list_updating=FALSE;
}
static void map_measure_refresh(MapView *v) {
   if(!v->measure_status)return;
   map_measure_list_refresh(v);
   if(!v->measure_points) {
      gtk_label_set_text(GTK_LABEL(v->measure_status),
         v->measure_active?"Click map to add points":
                            "Stopped · double-click map to add a point");
      return;
   }
   double km=0.,span_km=0.;
   for(guint i=1;i<v->measure_points;i++) {
      span_km=map_measure_distance(v->measure_lat[i-1],v->measure_lon[i-1],
         v->measure_lat[i],v->measure_lon[i],v->measure_mode);
      km+=span_km;
   }
   if(v->measure_active && v->measure_hover &&
      v->measure_points<MAP_MEASURE_MAX_POINTS) {
      span_km=map_measure_distance(v->measure_lat[v->measure_points-1],
         v->measure_lon[v->measure_points-1],
         v->measure_hover_lat,v->measure_hover_lon,v->measure_mode);
      km+=span_km;
   }
   char msg[192],distance[40],span[40];
   map_measure_format(v,km,distance,sizeof(distance));
   map_measure_format(v,span_km,span,sizeof(span));
   g_snprintf(msg,sizeof(msg),"%u points • span %s • total %s%s",
      v->measure_points,span,distance,
      v->measure_points==MAP_MEASURE_MAX_POINTS?" • point limit reached":
      v->measure_active?" • click to add; double-click to stop":
        " • drag to move; double-click to add");
   gtk_label_set_text(GTK_LABEL(v->measure_status),msg);
}
static void map_measure_pixel_to_geo(MapView *v,double x,double y,
                                      int w,int h,double *lat,double *lon) {
   const double period=w*v->zoom;
   *lon=remainder((x-w/2.-v->pan_x)*360./period,360.);
   *lat=CLAMP(-(y-h/2.-v->pan_y)*180./(h*v->zoom),-90.,90.);
}
static void map_measure_project(MapView *v,double lat,double lon,
                                int w,int h,double *x,double *y) {
   project(v,lon,lat,w,h,x,y);
}
/* Compute a consistent unwrapped route, then clip copies to the map.
 * This avoids drawing a spurious line across the date line. */
static void map_measure_route(MapView *v,cairo_t *cr,int w,int h,
                              double lat1,double lon1,
                              double lat2,double lon2,guint mode) {
   const int steps=mode==0?1:128;
   double a[3],b[3],axis[3];
   map_measure_vector(lat1,lon1,a);
   map_measure_vector(lat2,lon2,b);
   const double angle=map_measure_angle(a,b,axis);
   const double full=mode==2?angle-2.*M_PI:angle;
   double first_x=0.,last_x=0.,first_y=0.,period=w*v->zoom;
   cairo_new_path(cr);
   for(int i=0;i<=steps;i++) {
      const double t=(double)i/steps;
      double lat,lon;
      if(mode==0) {
         lat=lat1+(lat2-lat1)*t;
         lon=lon1+map_measure_lon_delta(lon1,lon2)
            *180./M_PI*t;
      } else {
         const double z=full*t,cz=cos(z),sz=sin(z);
         const double cross[3]={
            axis[1]*a[2]-axis[2]*a[1],
            axis[2]*a[0]-axis[0]*a[2],
            axis[0]*a[1]-axis[1]*a[0]};
         const double p[3]={
            a[0]*cz+cross[0]*sz,a[1]*cz+cross[1]*sz,
            a[2]*cz+cross[2]*sz};
         lat=atan2(p[2],hypot(p[0],p[1]))*180./M_PI;
         lon=atan2(p[1],p[0])*180./M_PI;
      }
      double x,y;
      map_measure_project(v,lat,lon,w,h,&x,&y);
      if(i && period>0.)x+=round((last_x-x)/period)*period;
      if(!i){first_x=x;first_y=y;cairo_move_to(cr,x,y);}
      else cairo_line_to(cr,x,y);
      last_x=x;
   }
   /* Draw the same route in the wraparound tiles needed near the date line. */
   cairo_path_t *path=cairo_copy_path(cr);
   cairo_new_path(cr);
   if(path && path->status==CAIRO_STATUS_SUCCESS) {
      for(int copy=-2;copy<=2;copy++) {
         cairo_save(cr);
         cairo_translate(cr,copy*period,0.);
         cairo_append_path(cr,path);
         cairo_stroke_preserve(cr);
         cairo_restore(cr);
         cairo_new_path(cr);
      }
   }
   if(path)cairo_path_destroy(path);
   (void)first_x;(void)first_y;
}
static void map_measure_midpoint(double lat1,double lon1,double lat2,double lon2,
                                 guint mode,double *lat,double *lon) {
   if(mode==0) {
      *lat=(lat1+lat2)*.5;
      *lon=lon1+map_measure_lon_delta(lon1,lon2)*90./M_PI;
      return;
   }
   double a[3],b[3],axis[3];
   map_measure_vector(lat1,lon1,a);
   map_measure_vector(lat2,lon2,b);
   const double angle=map_measure_angle(a,b,axis);
   const double phase=(mode==2?angle-2.*M_PI:angle)*.5;
   const double cs=cos(phase),sn=sin(phase);
   const double cross[3]={axis[1]*a[2]-axis[2]*a[1],
                          axis[2]*a[0]-axis[0]*a[2],
                          axis[0]*a[1]-axis[1]*a[0]};
   const double p[3]={a[0]*cs+cross[0]*sn,a[1]*cs+cross[1]*sn,
                      a[2]*cs+cross[2]*sn};
   *lat=atan2(p[2],hypot(p[0],p[1]))*180./M_PI;
   *lon=atan2(p[1],p[0])*180./M_PI;
}
static void map_measure_draw(MapView *v,cairo_t *cr,int w,int h) {
   if(!v->measure_points)return;
   cairo_save(cr);
   cairo_rectangle(cr,0,0,w,h);
   cairo_clip(cr);
   const guint segments=(v->measure_points>1?v->measure_points-1:0)+
      (v->measure_active && v->measure_hover &&
       v->measure_points<MAP_MEASURE_MAX_POINTS?1:0);
   double cumulative_km=0.;
   for(guint i=0;i<segments;i++) {
      const gboolean preview=i==v->measure_points-1;
      const double lat2=preview?v->measure_hover_lat:v->measure_lat[i+1];
      const double lon2=preview?v->measure_hover_lon:v->measure_lon[i+1];
      cairo_set_source_rgba(cr,.08,.12,.16,.9);
      cairo_set_line_width(cr,4.);
      map_measure_route(v,cr,w,h,v->measure_lat[i],v->measure_lon[i],
                        lat2,lon2,v->measure_mode);
      cairo_set_source_rgb(cr,1.,.72,.16);
      cairo_set_line_width(cr,2.);
      map_measure_route(v,cr,w,h,v->measure_lat[i],v->measure_lon[i],
                        lat2,lon2,v->measure_mode);
      const double span_km=map_measure_distance(
         v->measure_lat[i],v->measure_lon[i],lat2,lon2,v->measure_mode);
      cumulative_km+=span_km;
      char span_text[40],total_text[40],caption[120];
      map_measure_format(v,span_km,span_text,sizeof(span_text));
      map_measure_format(v,cumulative_km,total_text,sizeof(total_text));
      g_snprintf(caption,sizeof(caption),"%u: %s  total %s",
                 i+1,span_text,total_text);
      double mid_lat,mid_lon,x,y;
      map_measure_midpoint(v->measure_lat[i],v->measure_lon[i],
                           lat2,lon2,v->measure_mode,&mid_lat,&mid_lon);
      map_measure_project(v,mid_lat,mid_lon,w,h,&x,&y);
      const double period=w*v->zoom;
      cairo_select_font_face(cr,"Sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
      cairo_set_font_size(cr,map_label_font(v,10.));
      cairo_text_extents_t ext;
      cairo_text_extents(cr,caption,&ext);
      for(int tile=-2;tile<=2;tile++) {
         const double px=x+tile*period;
         if(px-ext.x_advance*.5<4.||px+ext.x_advance*.5>w-4.||
            y<18.||y>h-16.)continue;
         const double left=px-ext.x_advance*.5-5.,top=y-22.;
         cairo_set_source_rgba(cr,.06,.09,.13,.88);
         cairo_rectangle(cr,left,top,ext.x_advance+10.,20.);
         cairo_fill(cr);
         cairo_set_source_rgb(cr,1.,.82,.37);
         cairo_move_to(cr,left+5.,top+14.);
         cairo_show_text(cr,caption);
      }
   }
   const double period=w*v->zoom;
   for(guint j=0;j<v->measure_points;j++) {
      double x,y;
      map_measure_project(v,v->measure_lat[j],v->measure_lon[j],w,h,&x,&y);
      for(int tile=-2;tile<=2;tile++) {
         const double xx=x+period*tile;
         if(xx< -8. || xx>w+8.)continue;
         cairo_new_path(cr);
         cairo_arc(cr,xx,y,v->measure_drag_point==(gint)j+1?7.:5.,0.,2.*M_PI);
         cairo_set_source_rgb(cr,.08,.12,.16);
         cairo_set_line_width(cr,3.);
         cairo_stroke_preserve(cr);
         cairo_set_source_rgb(cr,j==0?1.:.3,j==0?.72:.9,j==0?.16:1.);
         cairo_fill(cr);
      }
   }
   cairo_restore(cr);
}
static void map_draw_legend(MapView *v, cairo_t *cr, int w, int h) {
   double x,y;
   if(!v->legend_visible || !map_legend_rect(v,w,h,&x,&y))return;
   const double width=MAP_LEGEND_WIDTH, height=MAP_LEGEND_HEIGHT;
   cairo_save(cr);
   cairo_set_source_rgba(cr, 0.07, 0.09, 0.12, 0.87);
   cairo_rectangle(cr, x, y, width, height);
   cairo_fill(cr);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
   cairo_set_font_size(cr, 13.);
   cairo_set_source_rgb(cr, 1., 1., 1.);
   cairo_move_to(cr, x + 11., y + 21.);
   cairo_show_text(cr, "Map legend");
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr, 12.);
   for (guint i = 0; i < G_N_ELEMENTS(map_band_colors); i++) {
      double px = x + 12. + (i / 9) * 82., py = y + 41. + (i % 9) * 17.;
      GdkRGBA color;
      if (gdk_rgba_parse(&color, map_band_colors[i].hex)) {
         cairo_set_source_rgba(cr, color.red, color.green, color.blue, 1.);
      }
      cairo_new_path(cr);
      cairo_arc(cr, px + 5., py - 4., 4., 0, 2 * M_PI);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, 1., 1., 1.);
      cairo_move_to(cr, px + 14., py);
      cairo_show_text(cr, map_band_colors[i].band);
   }
   /* cairo_show_text has no font fallback for Unicode symbol glyphs on
    * minimal Linux/Win64 installations. Draw the REAL mode shapes here. */
   static const char *const mode_labels[] = {
      "FT8/FT4","PSK","APRS","Olivia","WEFAX/SSTV","Other"
   };
   static const MapShape mode_shapes[] = {
      MAP_SHAPE_CIRCLE,MAP_SHAPE_SQUARE,MAP_SHAPE_STAR,
      MAP_SHAPE_TRIANGLE,MAP_SHAPE_DIAMOND,MAP_SHAPE_HEXAGON
   };
   cairo_set_font_size(cr,11.);
   for(unsigned i=0;i<G_N_ELEMENTS(mode_shapes);i++) {
      const double px=x+17.+(i/3)*119., py=y+199.+(i%3)*16.;
      cairo_set_source_rgb(cr,.90,.92,.96);
      map_marker(cr,mode_shapes[i],px,py-3.,4.);
      cairo_move_to(cr,px+10.,py);
      cairo_show_text(cr,mode_labels[i]);
   }
   cairo_set_font_size(cr,11.);
   const double marks_y=y+257.;
   GdkRGBA watch=map_rgb(1.,.43,.12),own=map_rgb(1.,.87,.13);
   for(unsigned i=0;i<2;i++) {
      const double px=x+17.+i*119.;
      GdkRGBA col=i?own:watch;
      cairo_set_source_rgb(cr,col.red,col.green,col.blue);
      cairo_set_line_width(cr,2.);
      /* Isolate each ring: otherwise Cairo draws a diagonal from the
       * preceding text label's current point to this arc. */
      cairo_new_path(cr);
      cairo_arc(cr,px,marks_y-3.,7.,0.,2.*M_PI);
      cairo_stroke(cr);
      cairo_move_to(cr,px+11.,marks_y);
      cairo_set_source_rgb(cr,1.,1.,1.);
      cairo_show_text(cr,i?"Your call":"Watchlist");
   }
   /* Global measurements belong in a status strip, not geographic rasters.
    * Reuse the cached /hf feed without polling HAMQSL from map draws. */
   map_hf_conditions_refresh(v);
   rr_space_weather_snapshot_t weather={0};
   rr_space_weather_snapshot(&weather);
   cairo_set_font_size(cr,11.);
   cairo_set_source_rgb(cr,.85,.88,.94);
   char hf[100];
   if(weather.sfi_valid) {
      const gint64 age=MAX((gint64)0,(gint64)time(NULL)-weather.sfi_observed)/60;
      g_snprintf(hf,sizeof(hf),"NOAA SFI %.0f sfu · %lldm%s",
         weather.sfi_sfu,(long long)age,age>1440?" stale":"");
   } else if(v->hf_cached)
      g_snprintf(hf,sizeof(hf),"HF  SFI %.0f   K %.1f   A %.0f",
                 v->hf_sfi,v->hf_k,v->hf_a);
   else
      g_strlcpy(hf,"HF  Open /hf for conditions",sizeof(hf));
   cairo_move_to(cr,x+11.,y+305.);
   cairo_show_text(cr,hf);
   const gint64 now=(gint64)time(NULL);
   char global[100];
   if(weather.kp_valid) {
      gint64 age=MAX((gint64)0,now-weather.kp_observed)/60;
      g_snprintf(global,sizeof(global),"NOAA Kp %.2f   %lldm%s",
                 weather.kp,(long long)age,age>360?" stale":"");
   } else {
      g_strlcpy(global,"NOAA Kp: unavailable",sizeof(global));
   }
   cairo_move_to(cr,x+11.,y+324.);
   cairo_show_text(cr,global);
   if(weather.xray_valid) {
      gint64 age=MAX((gint64)0,now-weather.xray_observed)/60;
      g_snprintf(global,sizeof(global),"GOES X-ray %s   %lldm%s",
                 weather.xray_class,(long long)age,age>60?" stale":"");
   } else {
      g_strlcpy(global,"GOES X-ray: unavailable",sizeof(global));
   }
   cairo_move_to(cr,x+11.,y+343.);
   cairo_show_text(cr,global);
   cairo_restore(cr);
}
static void map_listening_overlay_draw(MapView *v,cairo_t *cr,int w,int h);
static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer unused) {
   (void)unused;
   MapView *v = &map_view;
   int w = gtk_widget_get_allocated_width(widget);
   int h = gtk_widget_get_allocated_height(widget);
   if (w <= 0 || h <= 0) {
      return FALSE;
   }
   /* Read the current GTK style at draw time as well; changing themes while
    * the map tab is hidden must still update on the next exposure. */
   map_palette_refresh(widget);
   const double dpi=map_font_dpi_boost(widget);
   if(fabs(dpi-v->font_boost)>.001) {
      v->font_boost=dpi;
      map_decode_font_apply(v,FALSE);
   }
   const double period = w * v->zoom;
   if (v->center_pending) {
      v->pan_x = -v->center_lon / 360. * period;
      v->pan_y = v->center_lat / 180. * h * v->zoom;
      v->center_pending = FALSE;
   }
   map_normalize_pan(v,w,h);
   map_source(cr, v->palette.water, 1.);
   cairo_paint(cr);
   cairo_save(cr);
   cairo_rectangle(cr, 0, 0, w, h);
   cairo_clip(cr);
   /* Independently composited layers preserve opacity and z-order. */
   for (unsigned slot = 0; slot < MAP_LAYER_COUNT; slot++) {
      const unsigned id = v->layer_order[slot];
      if (!v->layer_visible[id] || !v->layer_opacity[id]) continue;
      v->active_layer = id;
      cairo_push_group(cr);
      if (id == MAP_SAVED) {
         map_user_markers_draw(v, cr, w, h);
      } else if (id == MAP_SATELLITES) {
         /* Satellite tracks and horizon geometry wrap internally. Drawing
          * them in every base-world tile duplicates paths and markers. */
         v->render_offset_x=0.;
         map_sgp4_draw(v,cr,w,h);
      } else {
         for (int offset = -1; offset <= 1; offset++) {
            double origin = (1. - v->zoom) * w / 2. + v->pan_x + offset * period;
            if (origin >= w || origin + period <= 0) continue;
            cairo_save(cr);
            cairo_translate(cr, offset * period, 0.);
            v->render_offset_x = offset * period;
            draw_world(v, cr, w, h);
            cairo_restore(cr);
         }
      }
      if(id==MAP_TIMEZONES)map_timezones_labels_draw(v,cr,w,h);
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, v->layer_opacity[id] / 100.);
   }
   cairo_restore(cr);
   map_listening_overlay_draw(v,cr,w,h);
   map_draw_scale(v, cr, w, h);
   map_measure_draw(v, cr, w, h);
   map_draw_legend(v, cr, w, h);
   return FALSE;
}
/* Persistent spot history is pruned on the GTK-owned SQLite connection. */
static void map_decodes_refresh(MapView *v);
static gboolean retention_schedule(gpointer unused) {
   (void)unused;
   if (map_view.store.spots) {
      rr_map_store_prune(&map_view.store, (int64_t)time(NULL));
   }
   return G_SOURCE_CONTINUE;
}
static gboolean age_redraw(gpointer unused) {
   (void)unused;
   if (map_view.legend_visible && map_view.canvas &&
       gtk_widget_get_mapped(map_view.canvas))
      rr_space_weather_refresh(map_view.layer_refresh_min[MAP_KP],
                               map_view.layer_refresh_min[MAP_XRAY]);
   if (map_view.canvas && gtk_widget_get_mapped(map_view.canvas)) {
      gtk_widget_queue_draw(map_view.canvas);
   }
   if (map_view.decodes_view && gtk_widget_get_mapped(map_view.decodes_view)) {
      map_decodes_refresh(&map_view);
   }
   return G_SOURCE_CONTINUE;
}
static void cq_toggled(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   map_view.cq_only = gtk_toggle_button_get_active(button);
   map_decodes_refresh(&map_view);
   if (map_view.canvas) {
      gtk_widget_queue_draw(map_view.canvas);
   }
}
static void hide_unlocated_toggled(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   map_view.hide_unlocated = gtk_toggle_button_get_active(button);
   map_decodes_refresh(&map_view);
}
static void map_spot_time_toggled(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   map_view.spots_use_utc=gtk_toggle_button_get_active(button);
   rrclient_database_setting_set(MAP_SPOT_USE_UTC_KEY,
                                 map_view.spots_use_utc?"1":"0");
}
static void log_toggled(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   rr_map_set_log_all_decodes(&map_view.store, gtk_toggle_button_get_active(button));
}
static gboolean map_zoom_at(GtkWidget *widget, double x, double y, double factor) {
   MapView *v = &map_view;
   int w = gtk_widget_get_allocated_width(widget);
   int h = gtk_widget_get_allocated_height(widget);
   if (w <= 0 || h <= 0 || !isfinite(x) || !isfinite(y) || !isfinite(factor) || factor <= 0.) {
      return FALSE;
   }
   if (v->center_pending) {
      v->pan_x = -v->center_lon / 360. * w * v->zoom;
      v->pan_y = v->center_lat / 180. * h * v->zoom;
      v->center_pending = FALSE;
   }
   double old_zoom = v->zoom;
   double new_zoom = CLAMP(old_zoom * factor, 1., 16.);
   if (new_zoom == old_zoom) {
      return TRUE;
   }
   double ratio = new_zoom / old_zoom;
   v->pan_x = x - w / 2. - (x - w / 2. - v->pan_x) * ratio;
   v->pan_y = y - h / 2. - (y - h / 2. - v->pan_y) * ratio;
   v->zoom = new_zoom;
   map_normalize_pan(v,w,h);
   gtk_widget_queue_draw(widget);
   return TRUE;
}
static void map_zoom_to_receiver(MapView *v) {
   double lat=0.,lon=0.;
   if(!strcmp(v->follow_target,"station"))return;
   if(*v->follow_target && strcmp(v->follow_target,"auto")) {
      /* Respect an explicitly selected SDR or rig, but never interpret
       * a missing/offline target as a reason to relocate the map. */
      if(!map_follow_position(v,&lat,&lon))return;
   } else {
      /* Auto must use a genuinely connected receiver marker; unlike the
       * Follow chooser it cannot fall back to the station's grid. */
      MapListeningSource sources[32]={0};
      guint count=map_listening_sources(v,gtk_audio_routing_snapshot_view(),
                                      sources,G_N_ELEMENTS(sources));
      if(!count)return;
      lat=sources[0].lat;lon=sources[0].lon;
   }
   if(!v->follow_rig)v->manual_pan=TRUE; /* one-shot, not Follow */
   v->center_lat=lat;
   v->center_lon=lon;
   v->center_pending=TRUE;
   v->zoom=MAX(v->zoom,4.);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static gboolean map_scale_press(GtkWidget *widget,GdkEventButton *event,
                                gpointer unused) {
   (void)unused;
   if(event->button!=GDK_BUTTON_PRIMARY || event->type!=GDK_BUTTON_PRESS)
      return FALSE;
   MapView *v=&map_view;
   int part=-1;
   if(!map_scale_control_hit(v,gtk_widget_get_allocated_width(widget),
       gtk_widget_get_allocated_height(widget),event->x,event->y,&part))
      return FALSE;
   if(part==2)map_zoom_to_receiver(v);
   else (void)map_zoom_at(widget,gtk_widget_get_allocated_width(widget)/2.,
      gtk_widget_get_allocated_height(widget)/2.,
      part==1?1.25:1./1.25);
   return TRUE;
}
static gboolean scroll_event(GtkWidget *widget, GdkEventScroll *event, gpointer unused) {
   (void)unused;
   double factor;
   switch (event->direction) {
      case GDK_SCROLL_UP:
         factor = 1.25;
         break;
      case GDK_SCROLL_DOWN:
         factor = 1. / 1.25;
         break;
      case GDK_SCROLL_SMOOTH: {
         double dx = 0., dy = 0.;
         if (!gdk_event_get_scroll_deltas((GdkEvent *)event, &dx, &dy) || !isfinite(dy) || dy == 0.) {
            return FALSE;
         }
         factor = pow(1.25, -dy);
         break;
      }
      default:
         return FALSE;
   }
   return map_zoom_at(widget, event->x, event->y, factor);
}
static void map_measure_reset(GtkButton *button,gpointer user) {
   MapView *v=user;
   v->measure_points=0;
   v->measure_last_added=-1;
   v->measure_drag_point=0;
   v->measure_hover=FALSE;
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   (void)button;
}
static void map_measure_stop(GtkButton *button,gpointer user) {
   MapView *v=user;
   if(v->measure_toggle)
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->measure_toggle),FALSE);
   (void)button;
}
static void map_measure_mode_changed(GtkComboBox *combo,gpointer user) {
   MapView *v=user;
   gint mode=gtk_combo_box_get_active(combo);
   if(mode<0 || mode>2)return;
   v->measure_mode=(guint)mode;
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_measure_toggled(GtkToggleButton *toggle,gpointer user) {
   MapView *v=user;
   v->measure_active=gtk_toggle_button_get_active(toggle);
   /* Stopping drawing must not dismiss the measurement dialog. */
   if(v->measure_panel)
      gtk_widget_set_visible(v->measure_panel,
         v->measure_active || v->measure_points>0);
   if(!v->measure_active) {
      v->measure_last_added=-1;
      v->measure_hover=FALSE;
      v->measure_drag_point=0;
   }
   map_measure_refresh(v);
   if(v->canvas) {
      GdkWindow *window=gtk_widget_get_window(v->canvas);
      if(window) {
         GdkCursor *cursor=v->measure_active?
            gdk_cursor_new_from_name(gtk_widget_get_display(v->canvas),"crosshair"):NULL;
         gdk_window_set_cursor(window,cursor);
         if(cursor)g_object_unref(cursor);
      }
      gtk_widget_queue_draw(v->canvas);
   }
}
/* Screen-space hit testing uses the nearest wrapped copy at the date line. */
static gint map_measure_point_hit(MapView *v,GtkWidget *widget,double mx,double my) {
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const double period=w*v->zoom;
   double best=11.*11.;
   gint hit=-1;
   for(guint i=0;i<v->measure_points;i++) {
      double x,y;
      map_measure_project(v,v->measure_lat[i],v->measure_lon[i],w,h,&x,&y);
      const double dx=period>0.?remainder(mx-x,period):mx-x;
      const double d=dx*dx+(my-y)*(my-y);
      if(d<best){best=d;hit=(gint)i;}
   }
   return hit;
}
/* Distance in screen-space to the nearest measurement span. The
 * underlying geodesic is rendered by map_measure_route; subdividing
 * the span allows context insertion on short or long great arcs. */
/* Hit-test the actual rendered path (including long great-circle arc),
 * not its straight endpoint chord. Account for map longitude wrapping. */
static gint map_measure_segment_hit(MapView *v,GtkWidget *widget,
                                   double mx,double my) {
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const double period=w*v->zoom;
   if(period<=0.)return -1;
   double best=13.*13.;
   gint hit=-1;
   for(guint i=1;i<v->measure_points;i++) {
      const double lat1=v->measure_lat[i-1],lon1=v->measure_lon[i-1];
      const double lat2=v->measure_lat[i],lon2=v->measure_lon[i];
      double a[3],b[3],axis[3];
      map_measure_vector(lat1,lon1,a);
      map_measure_vector(lat2,lon2,b);
      const double angle=map_measure_angle(a,b,axis);
      const double full=v->measure_mode==2?angle-2.*M_PI:angle;
      const double cross[3]={
         axis[1]*a[2]-axis[2]*a[1],
         axis[2]*a[0]-axis[0]*a[2],
         axis[0]*a[1]-axis[1]*a[0]};
      const int steps=v->measure_mode==0?1:128;
      double px=0.,py=0.;
      for(int n=0;n<=steps;n++) {
         double t=(double)n/steps,lat,lon;
         if(v->measure_mode==0) {
            lat=lat1+(lat2-lat1)*t;
            lon=lon1+map_measure_lon_delta(lon1,lon2)*180./M_PI*t;
         } else {
            double z=full*t,c=cos(z),ss=sin(z);
            const double xyz[3]={
               a[0]*c+cross[0]*ss,
               a[1]*c+cross[1]*ss,
               a[2]*c+cross[2]*ss};
            lat=atan2(xyz[2],hypot(xyz[0],xyz[1]))*180./M_PI;
            lon=atan2(xyz[1],xyz[0])*180./M_PI;
         }
         double x,y;
         map_measure_project(v,lat,lon,w,h,&x,&y);
         if(n)x+=round((px-x)/period)*period;
         if(n) {
            double dx=x-px,dy=y-py,dd=dx*dx+dy*dy;
            for(int copy=-2;copy<=2;copy++) {
               double start=px+copy*period;
               double k=dd>0.?
                  CLAMP(((mx-start)*dx+(my-py)*dy)/dd,0.,1.):0.;
               double ex=mx-(start+k*dx),ey=my-(py+k*dy);
               double score=ex*ex+ey*ey;
               if(score<best){best=score;hit=(gint)i-1;}
            }
         }
         px=x;py=y;
      }
   }
   return hit;
}
static void map_measure_delete_point(MapView *v,guint index) {
   if(index>=v->measure_points)return;
   for(guint i=index+1;i<v->measure_points;i++) {
      v->measure_lat[i-1]=v->measure_lat[i];
      v->measure_lon[i-1]=v->measure_lon[i];
   }
   v->measure_points--;
   v->measure_drag_point=0;
   v->measure_hover=FALSE;
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_measure_insert(MapView *v,guint index,double lat,double lon) {
   if(v->measure_points>=MAP_MEASURE_MAX_POINTS)return;
   index=MIN(index,v->measure_points);
   for(guint i=v->measure_points;i>index;i--) {
      v->measure_lat[i]=v->measure_lat[i-1];
      v->measure_lon[i]=v->measure_lon[i-1];
   }
   v->measure_lat[index]=lat;
   v->measure_lon[index]=lon;
   v->measure_points++;
   v->measure_hover=FALSE;
   map_measure_refresh(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_measure_menu_action(GtkMenuItem *item,gpointer user) {
   MapView *v=user;
   const gint action=GPOINTER_TO_INT(g_object_get_data(
                                        G_OBJECT(item),"measurement-action"));
   switch(action) {
   case 1: map_measure_reset(NULL,v);break;
   case 2:
      if(v->measure_toggle)
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->measure_toggle),TRUE);
      break;
   case 3:
      if(v->measure_context_point>=0)
         map_measure_delete_point(v,(guint)v->measure_context_point);
      break;
   case 4:
      map_measure_insert(v,v->measure_context_segment>=0?
         (guint)v->measure_context_segment+1:v->measure_points,
         v->measure_context_lat,v->measure_context_lon);
      break;
   default:break;
   }
}
static void map_measure_menu_add(GtkWidget *menu,const char *title,
                                 gint action,MapView *v) {
   GtkWidget *item=gtk_menu_item_new_with_label(title);
   g_object_set_data(G_OBJECT(item),"measurement-action",
                     GINT_TO_POINTER(action));
   g_signal_connect(item,"activate",G_CALLBACK(map_measure_menu_action),v);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
}
static void map_canvas_menu_add_actions(GtkWidget *menu,GtkWidget *canvas);
static gboolean map_measure_press(GtkWidget *widget,GdkEventButton *event,
                                  gpointer unused) {
   MapView *v=&map_view;
   (void)unused;
   if(!v->measure_active && !v->measure_points)return FALSE;
   if(map_legend_hit(v,gtk_widget_get_allocated_width(widget),
       gtk_widget_get_allocated_height(widget),event->x,event->y))
      return FALSE;
   const gint hit=map_measure_point_hit(v,widget,event->x,event->y);
   if(event->button==3 && event->type==GDK_BUTTON_PRESS) {
      const gint segment=map_measure_segment_hit(v,widget,event->x,event->y);
      v->measure_context_point=hit;
      v->measure_context_segment=segment;
      map_measure_pixel_to_geo(v,event->x,event->y,
         gtk_widget_get_allocated_width(widget),
         gtk_widget_get_allocated_height(widget),
         &v->measure_context_lat,&v->measure_context_lon);
      GtkWidget *menu=gtk_menu_new();
      if(hit>=0)map_measure_menu_add(menu,"Remove point",3,v);
      else if(segment>=0 && v->measure_points<MAP_MEASURE_MAX_POINTS)
         map_measure_menu_add(menu,"Add point",4,v);
      if(!v->measure_active)
         map_measure_menu_add(menu,"Continue measuring",2,v);
      map_measure_menu_add(menu,"Clear measurement",1,v);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
      map_canvas_menu_add_actions(menu,widget);
      g_signal_connect_swapped(menu,"selection-done",
                               G_CALLBACK(gtk_widget_destroy),menu);
      gtk_widget_show_all(menu);
      gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
      return TRUE;
   }
   if(event->button!=1)return FALSE;
   if(event->type==GDK_2BUTTON_PRESS) {
      if(v->measure_active) {
         /* GDK_2BUTTON_PRESS replaces the normal second BUTTON_PRESS:
          * the first click already added the intended final waypoint. */
         v->measure_last_added=-1;
         map_measure_stop(NULL,v);
      } else if(hit<0) {
         double lat,lon;
         map_measure_pixel_to_geo(v,event->x,event->y,
            gtk_widget_get_allocated_width(widget),
            gtk_widget_get_allocated_height(widget),&lat,&lon);
         gint segment=map_measure_segment_hit(v,widget,event->x,event->y);
         map_measure_insert(v,segment>=0?(guint)segment+1:
                            v->measure_points,lat,lon);
      }
      return TRUE;
   }
   if(event->type!=GDK_BUTTON_PRESS)return TRUE;
   if(hit>=0) {
      v->measure_drag_point=hit+1;
      v->measure_last_added=-1;
      v->measure_hover=FALSE;
      gtk_widget_queue_draw(widget);
      return TRUE;
   }
   if(!v->measure_active)return FALSE; /* Stopped: pan normally; add only on double-click. */
   if(v->measure_points>=MAP_MEASURE_MAX_POINTS)return TRUE;
   double lat,lon;
   map_measure_pixel_to_geo(v,event->x,event->y,
      gtk_widget_get_allocated_width(widget),
      gtk_widget_get_allocated_height(widget),&lat,&lon);
   v->measure_last_added=(gint)v->measure_points;
   v->measure_last_x=event->x;
   v->measure_last_y=event->y;
   map_measure_insert(v,v->measure_points,lat,lon);
   return TRUE;
}
static gboolean map_legend_press(GtkWidget *widget,GdkEventButton *event,
                                 gpointer unused) {
   (void)unused;
   if(event->button!=1 ||
      !map_legend_hit(&map_view,gtk_widget_get_allocated_width(widget),
                            gtk_widget_get_allocated_height(widget),
                            event->x,event->y))return FALSE;
   if(event->type==GDK_2BUTTON_PRESS) {
      /* The second press follows a normal first press/release. Cancel any
       * drag before collapsing, and reuse the existing persisted visibility
       * toggle so the toolbar icon and Settings remain synchronized. */
      map_view.legend_dragging=FALSE;
      map_view.dragging=FALSE;
      if(map_view.legend_quick_toggle)
         gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(map_view.legend_quick_toggle),FALSE);
      return TRUE;
   }
   if(event->type!=GDK_BUTTON_PRESS)return TRUE;
   double x,y;
   map_legend_rect(&map_view,gtk_widget_get_allocated_width(widget),
                             gtk_widget_get_allocated_height(widget),&x,&y);
   map_view.legend_dragging=TRUE;
   map_view.dragging=FALSE;
   map_view.legend_drag_offset_x=event->x-x;
   map_view.legend_drag_offset_y=event->y-y;
   return TRUE;
}
static gboolean press(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)widget;
   (void)unused;
   if (event->button != 1) {
      return FALSE;
   }
   map_view.dragging = TRUE;
   if(map_view.follow_rig) {
      map_view.manual_pan = TRUE;
      if(map_view.follow_button)
         gtk_button_set_label(GTK_BUTTON(map_view.follow_button),"Resume");
   }
   map_view.drag_x = event->x;
   map_view.drag_y = event->y;
   return TRUE;
}
static gboolean motion(GtkWidget *widget, GdkEventMotion *event, gpointer unused) {
   (void)unused;
   if((map_view.measure_active || map_view.measure_drag_point) &&
      !map_view.legend_dragging) {
      if(map_view.measure_drag_point>0 &&
         (guint)map_view.measure_drag_point<=map_view.measure_points) {
         const guint at=(guint)map_view.measure_drag_point-1;
         map_measure_pixel_to_geo(&map_view,event->x,event->y,
            gtk_widget_get_allocated_width(widget),
            gtk_widget_get_allocated_height(widget),
            &map_view.measure_lat[at],&map_view.measure_lon[at]);
         map_measure_refresh(&map_view);
         gtk_widget_queue_draw(widget);
         return TRUE;
      }
      if(map_view.measure_active && map_view.measure_points &&
         map_view.measure_points<MAP_MEASURE_MAX_POINTS) {
         map_measure_pixel_to_geo(&map_view,event->x,event->y,
            gtk_widget_get_allocated_width(widget),
            gtk_widget_get_allocated_height(widget),
            &map_view.measure_hover_lat,&map_view.measure_hover_lon);
         map_view.measure_hover=TRUE;
         map_measure_refresh(&map_view);
         gtk_widget_queue_draw(widget);
         return TRUE;
      }
   }
   if(map_view.legend_dragging) {
      int w=gtk_widget_get_allocated_width(widget);
      int h=gtk_widget_get_allocated_height(widget);
      const double available_x=MAX(0.,w-MAP_LEGEND_WIDTH);
      const double available_y=MAX(0.,h-MAP_LEGEND_HEIGHT);
      map_view.legend_x=available_x>0. ?
         CLAMP((event->x-map_view.legend_drag_offset_x)/available_x,0.,1.) : 0.;
      map_view.legend_y=available_y>0. ?
         CLAMP((event->y-map_view.legend_drag_offset_y)/available_y,0.,1.) : 0.;
      gtk_widget_queue_draw(widget);
      return TRUE;
   }
   if (!map_view.dragging) {
      return FALSE;
   }
   map_view.pan_x += event->x - map_view.drag_x;
   map_view.pan_y += event->y - map_view.drag_y;
   map_normalize_pan(&map_view,gtk_widget_get_allocated_width(widget),
                     gtk_widget_get_allocated_height(widget));
   map_view.drag_x = event->x;
   map_view.drag_y = event->y;
   gtk_widget_queue_draw(widget);
   return TRUE;
}
static gboolean release(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)widget;
   (void)unused;
   if (event->button != 1) {
      return FALSE;
   }
   if(map_view.measure_drag_point) {
      map_view.measure_drag_point=0;
      map_measure_refresh(&map_view);
      gtk_widget_queue_draw(widget);
      return TRUE;
   }
   if(map_view.legend_dragging) {
      map_view.legend_dragging=FALSE;
      map_legend_save(&map_view);
      return TRUE;
   }
   map_view.dragging = FALSE;
   return TRUE;
}

static void map_receiver_connect(GtkMenuItem *item, gpointer user) {
   (void)user;
   const char *url = g_object_get_data(G_OBJECT(item), "rr-sdr-url");
   const char *driver = g_object_get_data(G_OBJECT(item), "rr-sdr-driver");
   gtk_receiver_directory_connect(url, driver, FALSE);
}

typedef struct {
   char action;
   char value[1024], state[128];
   char favorite;
} MapReceiverMutation;

static void map_favorite_group_choices(GtkComboBoxText *combo, const char *select) {
   gtk_combo_box_text_remove_all(combo);
   gtk_combo_box_text_append(combo, "", "Favorites (no group)");
   GPtrArray *groups = rr_receiver_favorite_groups();
   for (guint i = 0; i < groups->len; i++) {
      const char *name = g_ptr_array_index(groups, i);
      gtk_combo_box_text_append(combo, name, name);
   }
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), select ? select : "");
   if (gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) < 0) {
      gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
   }
   g_ptr_array_unref(groups);
}
static char *map_favorite_group_prompt(GtkWindow *owner, const char *title, const char *initial) {
   GtkWidget *dlg = gtk_dialog_new_with_buttons(title, owner, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel", GTK_RESPONSE_CANCEL, "_OK",
                                                GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *entry = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(entry), 80);
   if (initial) {
      gtk_entry_set_text(GTK_ENTRY(entry), initial);
   }
   gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Favorites group name");
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   gtk_container_set_border_width(GTK_CONTAINER(area), 10);
   gtk_box_pack_start(GTK_BOX(area), entry, TRUE, TRUE, 2);
   gtk_widget_show_all(dlg);
   char *name = NULL;
   if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
      name = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
   }
   if (name) {
      g_strstrip(name);
   }
   gtk_widget_destroy(dlg);
   return name;
}
static void map_favorite_group_error(GtkWindow *owner, const char *message) {
   GtkWidget *dlg = gtk_message_dialog_new(owner, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", message);
   gtk_dialog_run(GTK_DIALOG(dlg));
   gtk_widget_destroy(dlg);
}
static void map_receiver_favorite(GtkMenuItem *item, gpointer user) {
   (void)user;
   const char *url = g_object_get_data(G_OBJECT(item), "rr-sdr-url");
   if (!url || !*url || strlen(url) >= sizeof(((MapReceiverMutation *)0)->value)) {
      return;
   }
   gchar *url_owned = g_strdup(url);
   url = url_owned;
   gboolean adding = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "rr-favorite")) != 0;
   if (adding) {
      extern GtkWidget *main_window;
      GtkWindow *owner = GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL;
      GtkWidget *dialog = gtk_dialog_new_with_buttons("Organize SDR Favorite", owner, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
                                                      GTK_RESPONSE_CANCEL, "_Add to Favorites", GTK_RESPONSE_ACCEPT, NULL);
      enum { GROUP_NEW = 101, GROUP_RENAME, GROUP_DELETE };
      gtk_dialog_add_button(GTK_DIALOG(dialog), "_New Group", GROUP_NEW);
      gtk_dialog_add_button(GTK_DIALOG(dialog), "_Rename Group", GROUP_RENAME);
      gtk_dialog_add_button(GTK_DIALOG(dialog), "_Delete Group", GROUP_DELETE);
      GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
      gtk_container_set_border_width(GTK_CONTAINER(area), 12);
      GtkWidget *text = gtk_label_new("Choose a Favorites group for this SDR:");
      gtk_label_set_xalign(GTK_LABEL(text), 0.);
      gtk_box_pack_start(GTK_BOX(area), text, FALSE, FALSE, 4);
      GtkWidget *combo = gtk_combo_box_text_new();
      char *existing = rr_receiver_favorite_group_of(url);
      map_favorite_group_choices(GTK_COMBO_BOX_TEXT(combo), existing);
      g_free(existing);
      gtk_box_pack_start(GTK_BOX(area), combo, FALSE, FALSE, 4);
      gtk_widget_show_all(dialog);
      for (;;) {
         int action = gtk_dialog_run(GTK_DIALOG(dialog));
         if (action == GTK_RESPONSE_CANCEL || action == GTK_RESPONSE_DELETE_EVENT) {
            break;
         }
         const char *selected = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
         if (action == GROUP_NEW) {
            char *name = map_favorite_group_prompt(owner, "New Favorites Group", NULL);
            if (name && *name) {
               if (rr_receiver_favorite_group_create(name)) {
                  map_favorite_group_choices(GTK_COMBO_BOX_TEXT(combo), name);
                  event_emit("client.receiver-directory.changed", NULL, NULL);
               } else {
                  map_favorite_group_error(owner, "Unable to create group. Check for duplicates or invalid names.");
               }
            }
            g_free(name);
         } else if (action == GROUP_RENAME) {
            if (!selected || !*selected) {
               map_favorite_group_error(owner, "Select a custom group to rename.");
               continue;
            }
            char *old = g_strdup(selected);
            char *name = map_favorite_group_prompt(owner, "Rename Favorites Group", old);
            if (name && *name) {
               if (rr_receiver_favorite_group_rename(old, name)) {
                  map_favorite_group_choices(GTK_COMBO_BOX_TEXT(combo), name);
                  event_emit("client.receiver-directory.changed", NULL, NULL);
               } else {
                  map_favorite_group_error(owner, "Unable to rename group. Check for duplicates or invalid names.");
               }
            }
            g_free(old);
            g_free(name);
         } else if (action == GROUP_DELETE) {
            if (!selected || !*selected) {
               map_favorite_group_error(owner, "Select a custom group to delete.");
               continue;
            }
            char *old = g_strdup(selected);
            GtkWidget *confirm = gtk_message_dialog_new(owner, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                                                        "Delete Favorites group '%s'?", old);
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm), "Its receivers remain favorites and move to the default group.");
            gtk_dialog_add_buttons(GTK_DIALOG(confirm), "_Cancel", GTK_RESPONSE_CANCEL, "_Delete", GTK_RESPONSE_ACCEPT, NULL);
            gboolean accepted = gtk_dialog_run(GTK_DIALOG(confirm)) == GTK_RESPONSE_ACCEPT;
            gtk_widget_destroy(confirm);
            if (accepted) {
               if (rr_receiver_favorite_group_delete(old)) {
                  map_favorite_group_choices(GTK_COMBO_BOX_TEXT(combo), NULL);
                  event_emit("client.receiver-directory.changed", NULL, NULL);
               } else {
                  map_favorite_group_error(owner, "Could not delete group.");
               }
            }
            g_free(old);
         } else if (action == GTK_RESPONSE_ACCEPT) {
            char *group = g_strdup(selected ? selected : "");
            if (!rr_receiver_favorite_group_assign(url, group)) {
               map_favorite_group_error(owner, "Unable to save receiver's Favorites group.");
               g_free(group);
               continue;
            }
            g_free(group);
            MapReceiverMutation req = {.action = 'F', .favorite = 1};
            g_strlcpy(req.value, url, sizeof(req.value));
            rr_event_message_t msg = {.name = "client.receiver.directory.mutate", .payload = &req, .length = sizeof(req)};
            event_emit_message(&msg);
            map_receiver_request();
            break;
         }
      }
      gtk_widget_destroy(dialog);
      g_free(url_owned);
      return;
   }
   MapReceiverMutation req = {.action = 'F', .favorite = 0};
   g_strlcpy(req.value, url, sizeof(req.value));
   rr_event_message_t msg = {.name = "client.receiver.directory.mutate", .payload = &req, .length = sizeof(req)};
   event_emit_message(&msg);
   map_receiver_request();
   g_free(url_owned);
}
static void map_receiver_disconnect(GtkMenuItem *item, gpointer user) {
   (void)user;
   const char *url = g_object_get_data(G_OBJECT(item), "rr-sdr-url");
   const char *driver = g_object_get_data(G_OBJECT(item), "rr-sdr-driver");
   if (!url || !*url) {
      return;
   }
   if (rrclient_local_bridge_ui_connected(url) || rrclient_local_bridge_ui_connecting(url)) {
      rrclient_local_bridge_lifecycle_request_t req = {0};
      if (strlen(url) >= sizeof(req.url)) {
         return;
      }
      g_strlcpy(req.url, url, sizeof(req.url));
      g_strlcpy(req.driver, driver && *driver ? driver : "kiwi", sizeof(req.driver));
      req.disconnect = TRUE;
      rr_event_message_t msg = {.name = RRCLIENT_LOCAL_BRIDGE_LIFECYCLE_REQUEST, .payload = &req, .length = sizeof(req)};
      event_emit_message(&msg);
   } else {
      /* Remote connections are owned by core; do not mutate connection
       * state directly from the GTK map event callback. */
      if (strlen(url) >= 1024) {
         return;
      }
      char request[1024] = {0};
      g_strlcpy(request, url, sizeof(request));
      rr_event_message_t msg = {.name = "client.receiver.disconnect.request", .payload = request, .length = sizeof(request)};
      event_emit_message(&msg);
   }
}

static gboolean map_receiver_context(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)unused;
   MapView *v = &map_view;
   if (event->button != 3 || !v->sdr_receivers || !v->receivers) {
      return FALSE;
   }
   int w = gtk_widget_get_allocated_width(widget);
   int h = gtk_widget_get_allocated_height(widget);
   if (w <= 0 || h <= 0) {
      return FALSE;
   }
   double nearest = 12. * 12.;
   const rr_receiver_directory_snapshot_row_t *found = NULL;
   for (size_t i = 0; i < v->receiver_count; i++) {
      const rr_receiver_directory_snapshot_row_t *r = &v->receivers[i];
      if (r->deleted || !r->url[0] || !r->grid[0]) {
         continue;
      }
      rr_map_bounds_t bounds;
      if (!rr_map_grid_bounds(r->grid, &bounds)) {
         continue;
      }
      double x, y;
      project(v, bounds.lon, bounds.lat, w, h, &x, &y);
      double dx = x - event->x, dy = y - event->y;
      double period = w * v->zoom;
      if (period > 0) {
         dx = remainder(dx, period);
      }
      double distance = dx * dx + dy * dy;
      if (distance < nearest) {
         nearest = distance;
         found = r;
      }
   }
   if (!found) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   rr_map_bounds_t position={0};
   if(rr_map_grid_bounds(found->grid,&position)) {
      gchar *description=g_strdup_printf("%s (%s)",
          found->name[0]?found->name:"SDR receiver",found->grid);
      map_marker_details_menu_add(menu,description,
                                  position.lat,position.lon,NULL);
      g_free(description);
   }
   char *label = g_strdup_printf("%s (%s)", found->name[0] ? found->name : "SDR receiver", found->grid);
   GtkWidget *heading = gtk_menu_item_new_with_label(label);
   gtk_widget_set_sensitive(heading, FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), heading);
   g_free(label);
   gboolean local = rrclient_local_bridge_ui_connected(found->url);
   gboolean remote = rrclient_receiver_is_connected_any(found->url);
   gboolean connecting = rrclient_local_bridge_ui_connecting(found->url);
   GtkWidget *connect = gtk_menu_item_new_with_label(local || remote ? "Disconnect" : connecting ? "Cancel Connection" : "Connect");
   g_object_set_data_full(G_OBJECT(connect), "rr-sdr-url", g_strdup(found->url), g_free);
   g_object_set_data_full(G_OBJECT(connect), "rr-sdr-driver", g_strdup(found->driver), g_free);
   if (local || remote || connecting) {
      g_signal_connect(connect, "activate", G_CALLBACK(map_receiver_disconnect), NULL);
   } else {
      /* Apply the same explicit retry policy as the directory Connect button. */
      receiver_directory_entry_t entry = {.driver = found->driver, .catalog = (char *)found->catalog,
         .url = (char *)found->url, .ext_api = found->ext_api, .manual = found->manual,
         .flagged = found->flagged, .deleted = found->deleted, .local_state = (char *)found->local_state};
      gtk_widget_set_sensitive(connect, receiver_directory_entry_can_retry(&entry) &&
                               !rrclient_local_bridge_ui_failed(found->url));
      g_signal_connect(connect, "activate", G_CALLBACK(map_receiver_connect), NULL);
   }
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), connect);
   GtkWidget *favorite = gtk_menu_item_new_with_label(found->favorite ? "Remove from Favorites" : "Add to Favorites");
   g_object_set_data_full(G_OBJECT(favorite), "rr-sdr-url", g_strdup(found->url), g_free);
   g_object_set_data(G_OBJECT(favorite), "rr-favorite", GINT_TO_POINTER(found->favorite ? 0 : 1));
   g_signal_connect(favorite, "activate", G_CALLBACK(map_receiver_favorite), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), favorite);
   gtk_widget_show_all(menu);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   return TRUE;
}

typedef struct {
   MapUserMarker marker;
   char *details;
   char receiver_origin[1024], receiver_grid[16];
} MapDecodedContext;
static void map_decode_context_free(gpointer data) {
   MapDecodedContext *ctx=data;
   if(ctx){g_free(ctx->details);g_free(ctx);}
}
/* Match the spot's absolute UTC timestamp with a readable relative age. */
static char *map_decode_heard_age(gint64 heard) {
   if (heard <= 0) return g_strdup("unknown");
   const gint64 now=(gint64)time(NULL);
   if (heard > now + 60) return g_strdup("timestamp in future");
   const gint64 elapsed=MAX((gint64)0,now-heard);
   if (elapsed < 60) return g_strdup("just now");
   if (elapsed < 3600)
      return g_strdup_printf("%" G_GINT64_FORMAT " min ago",elapsed/60);
   if (elapsed < 86400)
      return g_strdup_printf("%" G_GINT64_FORMAT " hr %" G_GINT64_FORMAT " min ago",
                             elapsed/3600,(elapsed%3600)/60);
   return g_strdup_printf("%" G_GINT64_FORMAT " days %" G_GINT64_FORMAT " hr ago",
                          elapsed/86400,(elapsed%86400)/3600);
}
/* Historical distance must use the stored locator, not a live rig. */
static gchar *map_captured_receiver_details(MapView *v,const char *text,
                                      double lat,double lon,const char *grid) {
   rr_map_bounds_t receiver={0};
   if(!grid || !rr_map_grid_bounds(grid,&receiver))
      return g_strdup_printf("%s\nReceiver distance: unknown (location not captured)",text?text:"");
   double km=0.,bearing=0.;
   map_path_distance_bearing(receiver.lat,receiver.lon,lat,lon,&km,&bearing);
   if(!isfinite(km)||!isfinite(bearing))
      return g_strdup_printf("%s\nReceiver distance: unknown",text?text:"");
   return v->measure_metric?
      g_strdup_printf("%s\nReceiver grid at decode: %s\nApprox. %.1f km (%.1f mi) · %03.0f° initial bearing",
                      text?text:"",grid,km,km*.621371192,bearing):
      g_strdup_printf("%s\nReceiver grid at decode: %s\nApprox. %.1f mi (%.1f km) · %03.0f° initial bearing",
                      text?text:"",grid,km*.621371192,km,bearing);
}
static void map_decoded_details_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   MapDecodedContext *ctx=user;
   if(!ctx || !ctx->details)return;
   GtkWidget *parent=map_view.page?gtk_widget_get_toplevel(map_view.page):NULL;
   gchar *details=map_captured_receiver_details(&map_view,ctx->details,
        ctx->marker.lat,ctx->marker.lon,ctx->receiver_grid);
   gchar *cached=rrclient_callsign_cached_details(ctx->marker.callsign);
   gchar *display=cached?
      g_strdup_printf("%s\n\nCallsign lookup (cached):\n%s",details,cached):
      g_strdup(details);
   GtkWidget *dlg=gtk_message_dialog_new(GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_INFO,GTK_BUTTONS_CLOSE,"%s",display);
   g_free(display);g_free(cached);g_free(details);
   gtk_window_set_title(GTK_WINDOW(dlg),"Decoded station position");
   gtk_dialog_run(GTK_DIALOG(dlg));
   gtk_widget_destroy(dlg);
}
static void map_decoded_save_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   MapDecodedContext *ctx=user;
   if(ctx) {
      /* A nested modal editor can dispatch selection-done on the parent
       * GTK menu and free its attached context. Work on an independent
       * snapshot rather than borrowing menu-owned memory. */
      MapUserMarker copy=ctx->marker;
      (void)map_saved_marker_edit(&copy,TRUE);
   }
}
static void map_decoded_lookup_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   MapDecodedContext *ctx=user;
   if(ctx)map_callsign_lookup(ctx->marker.callsign);
}
static void map_decoded_qrz_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   MapDecodedContext *ctx=user;
   if(ctx)map_qrz_call_lookup(ctx->marker.callsign);
}
static void map_decoded_clear_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   MapDecodedContext *ctx=user;
   if(!ctx || !map_view.store.spots)return;
   char callsign[sizeof(ctx->marker.callsign)];
   char grid[sizeof(ctx->marker.grid)];
   g_strlcpy(callsign,ctx->marker.callsign,sizeof(callsign));
   g_strlcpy(grid,ctx->marker.grid,sizeof(grid));
   GtkWidget *parent=map_view.page?gtk_widget_get_toplevel(map_view.page):NULL;
   GtkWidget *confirm=gtk_message_dialog_new(
      GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,GTK_DIALOG_MODAL,
      GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,
      "Clear plotted decodes for %s at this position?",callsign);
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
      "Saved markers and the Recent Decodes feed are unaffected.");
   gtk_dialog_add_buttons(GTK_DIALOG(confirm),"_Cancel",GTK_RESPONSE_CANCEL,
                          "_Clear Marker",GTK_RESPONSE_ACCEPT,NULL);
   gint response=gtk_dialog_run(GTK_DIALOG(confirm));
   gtk_widget_destroy(confirm);
   if(response!=GTK_RESPONSE_ACCEPT)return;
   sqlite3_stmt *stmt=NULL;
   const char *sql="DELETE FROM spots WHERE callsign=?1 AND grid=?2";
   if(sqlite3_prepare_v2(map_view.store.spots,sql,-1,&stmt,NULL)==SQLITE_OK) {
      sqlite3_bind_text(stmt,1,callsign,-1,SQLITE_TRANSIENT);
      sqlite3_bind_text(stmt,2,grid,-1,SQLITE_TRANSIENT);
      (void)sqlite3_step(stmt);
   }
   sqlite3_finalize(stmt);
   if(map_view.canvas)gtk_widget_queue_draw(map_view.canvas);
}
/* A historic decode is labeled from its captured identity. A later
 * graph or a reused local VFO must never rewrite that attribution. */
static char *map_decode_source_name(const char *origin) {
   if(!origin || !*origin)return g_strdup("Unknown (not captured)");
   if(g_str_has_prefix(origin,"url:")) {
      const char *url=origin+4;
      for(size_t i=0;i<map_view.receiver_count;i++) {
         const rr_receiver_directory_snapshot_row_t *r=&map_view.receivers[i];
         if(!strcmp(r->url,url))
            return g_strdup_printf("%s (%s)",r->name[0]?r->name:url,url);
      }
      return g_strdup(url);
   }
   if(g_str_has_prefix(origin,"room:"))return g_strdup(origin+5);
   return g_strdup("Unknown (unrecognized identity)");
}
/* Right-click a decoded marker for its provenance and precision.
 * Grid positions remain approximate; packet coordinates are reported fixes.
 * No external geolocation or callsign database is consulted. */
/* Country right-click uses the actual Natural Earth polygon, not its
 * label anchor or the nearest populated place. DXCC and political country
 * boundaries can differ; the dialog explains this explicitly. */
static void map_prefix_country_open(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *country=g_object_get_data(G_OBJECT(item),"map-prefix-country");
   if(!country)return;
   const char *query=country;
   if(!g_ascii_strcasecmp(country,"United States of America"))query="United States";
   char report[8192];
   gboolean found=rrclient_prefix_report(query,report,sizeof(report));
   GtkWidget *dlg=gtk_dialog_new_with_buttons("Amateur callsign prefixes",
      GTK_IS_WINDOW(gtk_widget_get_toplevel(map_view.page)) ?
      GTK_WINDOW(gtk_widget_get_toplevel(map_view.page)):NULL,
      GTK_DIALOG_DESTROY_WITH_PARENT,"_Close",GTK_RESPONSE_CLOSE,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg),540,370);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   gtk_container_set_border_width(GTK_CONTAINER(body),10);
   GtkWidget *heading=gtk_label_new(NULL);
   gchar *markup=g_markup_printf_escaped("<b>%s</b>",country);
   gtk_label_set_markup(GTK_LABEL(heading),markup);
   g_free(markup);
   gtk_label_set_xalign(GTK_LABEL(heading),0.);
   gtk_box_pack_start(GTK_BOX(body),heading,FALSE,FALSE,3);
   GtkWidget *note=gtk_label_new(
      "Prefix rules are CTY.DAT DXCC entities, not necessarily political "
      "country allocations. Exact callsign exceptions and portable suffixes "
      "may affect a station's actual DXCC classification.");
   gtk_label_set_line_wrap(GTK_LABEL(note),TRUE);
   gtk_label_set_xalign(GTK_LABEL(note),0.);
   gtk_box_pack_start(GTK_BOX(body),note,FALSE,FALSE,4);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll,TRUE);
   GtkWidget *view=gtk_text_view_new();
   gtk_text_view_set_editable(GTK_TEXT_VIEW(view),FALSE);
   gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view),FALSE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view),GTK_WRAP_WORD_CHAR);
   gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view),8);
   gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view),8);
   GtkTextBuffer *buffer=gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
   gtk_text_buffer_set_text(buffer,found?report:
      "No matching CTY.DAT entity found for this country. "
      "This can be a political-country/DXCC naming mismatch, or the "
      "hamradio-files package may not be installed. "
      "Try /prefix CALLSIGN to look up a particular prefix.",-1);
   gtk_container_add(GTK_CONTAINER(scroll),view);
   gtk_box_pack_start(GTK_BOX(body),scroll,TRUE,TRUE,5);
   gtk_widget_show_all(dlg);
   gtk_dialog_run(GTK_DIALOG(dlg));
   gtk_widget_destroy(dlg);
}
/* Canvas actions reuse the exact toolbar controls and their persisted
 * settings, instead of maintaining a second set of map preferences.
 * Defer opening a popover until GDK's context-menu grab has ended. */
static gboolean map_canvas_menu_activate_button(gpointer user) {
   GtkWidget *button=GTK_WIDGET(user);
   if(GTK_IS_BUTTON(button))gtk_button_clicked(GTK_BUTTON(button));
   return G_SOURCE_REMOVE;
}
static void map_canvas_menu_toolbar_action(GtkMenuItem *item,gpointer user) {
   (void)item;
   GtkWidget *button=GTK_WIDGET(user);
   if(GTK_IS_BUTTON(button))
      g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,map_canvas_menu_activate_button,
                     g_object_ref(button),(GDestroyNotify)g_object_unref);
}
static void map_canvas_menu_add_item(GtkWidget *menu,const char *label,
                                     GtkWidget *button) {
   GtkWidget *item=gtk_menu_item_new_with_label(label);
   gtk_widget_set_sensitive(item,GTK_IS_BUTTON(button));
   if(GTK_IS_BUTTON(button))
      g_signal_connect(item,"activate",G_CALLBACK(map_canvas_menu_toolbar_action),button);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
}
/* The first GIS tool reads the durable history, independently of which
 * observation layers are visible. No query changes database records. */
static GtkWidget *map_query_spin(GtkGrid *grid,int row,const char *label,
                                 double min,double max,double step,double value,
                                 unsigned digits) {
   GtkWidget *caption=gtk_label_new(label);
   gtk_widget_set_halign(caption,GTK_ALIGN_START);
   gtk_grid_attach(grid,caption,0,row,1,1);
   GtkWidget *spin=gtk_spin_button_new_with_range(min,max,step);
   gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin),digits);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),value);
   gtk_grid_attach(grid,spin,1,row,1,1);
   return spin;
}
/* Tab completes the final token; ambiguous prefixes display candidates
 * without inserting an arbitrary choice. Empty/no-match Tab can still
 * traverse focus. Query text is optional and overrides form defaults. */
static gboolean map_query_complete_key(GtkWidget *widget,GdkEventKey *event,gpointer user) {
   if(event->keyval!=GDK_KEY_Tab || (event->state&(GDK_SHIFT_MASK|GDK_CONTROL_MASK|GDK_MOD1_MASK)))
      return FALSE;
   GtkEntry *entry=GTK_ENTRY(widget);
   const char *text=gtk_entry_get_text(entry);
   if(gtk_editable_get_position(GTK_EDITABLE(entry))!=g_utf8_strlen(text,-1))return FALSE;
   const char *partial=text+strlen(text);
   while(partial>text && !g_ascii_isspace(partial[-1]))partial--;
   gchar *before=g_strndup(text,partial-text);
   const char *matches[32];
   const size_t n=rr_map_query_complete(before,partial,matches,G_N_ELEMENTS(matches));
   if(!n) {g_free(before);return FALSE;}
   size_t common=strlen(matches[0]);
   for(size_t i=1;i<n;i++) {
      size_t j=0;
      while(j<common && matches[i][j] && matches[i][j]==matches[0][j])j++;
      common=j;
   }
   if(n==1 || common>strlen(partial)) {
      gchar *word=g_strndup(matches[0],common);
      gchar *updated=g_strconcat(before,word,n==1?" ":"",NULL);
      gtk_entry_set_text(entry,updated);
      gtk_editable_set_position(GTK_EDITABLE(entry),-1);
      g_free(updated);g_free(word);
   }
   GString *hint=g_string_new(n==1?"Completed: ":"Choices: ");
   for(size_t i=0;i<n;i++) {
      if(i)g_string_append(hint,"  ");
      g_string_append(hint,matches[i]);
   }
   gtk_label_set_text(GTK_LABEL(user),hint->str);
   g_string_free(hint,TRUE);g_free(before);
   return TRUE;
}
static gboolean map_query_idle(gpointer user) {
   const MapPlaceMarkerLocation *where=user;
   MapView *v=&map_view;
   if(!v->page || !v->canvas)return G_SOURCE_REMOVE;
   double lat=0.,lon=0.;
   if(where && where->has_location) {lat=where->lat;lon=where->lon;}
   else if(v->center_pending) {lat=v->center_lat;lon=v->center_lon;}
   else {
      const int w=gtk_widget_get_allocated_width(v->canvas);
      const int h=gtk_widget_get_allocated_height(v->canvas);
      if(w>0 && h>0)map_measure_pixel_to_geo(v,w/2.,h/2.,w,h,&lat,&lon);
   }
   GtkWidget *top=gtk_widget_get_toplevel(v->page);
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Spatial Query — Reception History",
      GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Close",GTK_RESPONSE_CLOSE,"_Query",GTK_RESPONSE_APPLY,
      "_Center on result",GTK_RESPONSE_ACCEPT,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog),800,480);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *fields=gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(fields),4);
   gtk_grid_set_column_spacing(GTK_GRID(fields),10);
   gtk_container_set_border_width(GTK_CONTAINER(fields),8);
   GtkWidget *latitude=map_query_spin(GTK_GRID(fields),0,"Latitude",-90.,90.,.1,lat,5);
   GtkWidget *longitude=map_query_spin(GTK_GRID(fields),1,"Longitude",-180.,180.,.1,lon,5);
   GtkWidget *radius=map_query_spin(GTK_GRID(fields),2,"Radius (km)",0.1,20020.,10.,500.,1);
   GtkWidget *minutes=map_query_spin(GTK_GRID(fields),3,"Last (minutes)",1.,129600.,1.,60.,0);
   GtkWidget *mode=gtk_entry_new(),*call=gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(mode),32);
   gtk_entry_set_max_length(GTK_ENTRY(call),32);
   gtk_entry_set_placeholder_text(GTK_ENTRY(mode),"All modes");
   gtk_entry_set_placeholder_text(GTK_ENTRY(call),"All callsigns");
   gtk_grid_attach(GTK_GRID(fields),gtk_label_new("Mode"),2,0,1,1);
   gtk_grid_attach(GTK_GRID(fields),mode,3,0,1,1);
   gtk_grid_attach(GTK_GRID(fields),gtk_label_new("Callsign prefix"),2,1,1,1);
   gtk_grid_attach(GTK_GRID(fields),call,3,1,1,1);
   GtkWidget *cq=gtk_check_button_new_with_label("CQ only");
   gtk_grid_attach(GTK_GRID(fields),cq,2,2,2,1);
   gtk_box_pack_start(GTK_BOX(body),fields,FALSE,FALSE,0);
   GtkWidget *expression=gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(expression),2048);
   gtk_entry_set_placeholder_text(GTK_ENTRY(expression),"SPOTS WITHIN 500 KM LAST 1 H MODE FT8");
   gtk_widget_set_tooltip_text(expression,"Optional query language; Tab completes keywords, units and common modes. Unspecified filters use the form above.");
   gtk_box_pack_start(GTK_BOX(body),expression,FALSE,FALSE,4);
   GtkWidget *syntax=gtk_label_new("SPOTS [AT lat lon] [WITHIN n KM] [LAST n MIN/H/D] [MODE name/ANY] [PREFIX text] [CQ] — Tab to complete");
   gtk_label_set_line_wrap(GTK_LABEL(syntax),TRUE);
   gtk_label_set_xalign(GTK_LABEL(syntax),0.);
   gtk_box_pack_start(GTK_BOX(body),syntax,FALSE,FALSE,2);
   GtkWidget *status=gtk_label_new("Query stored locations; Maidenhead locations are cell-center estimates.");
   g_signal_connect(expression,"key-press-event",G_CALLBACK(map_query_complete_key),status);
   gtk_entry_set_activates_default(GTK_ENTRY(expression),TRUE);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_APPLY);
   gtk_label_set_xalign(GTK_LABEL(status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(status),TRUE);
   gtk_box_pack_start(GTK_BOX(body),status,FALSE,FALSE,4);
   GtkListStore *list=gtk_list_store_new(8,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_STRING,
      G_TYPE_STRING,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_DOUBLE,G_TYPE_DOUBLE);
   GtkWidget *view=gtk_tree_view_new_with_model(GTK_TREE_MODEL(list));
   const char *titles[]={"UTC time","Callsign","Mode","Grid","Distance (km)","SNR (dB)"};
   for(unsigned col=0;col<G_N_ELEMENTS(titles);col++) {
      GtkCellRenderer *cell=gtk_cell_renderer_text_new();
      GtkTreeViewColumn *column=gtk_tree_view_column_new_with_attributes(titles[col],cell,"text",col,NULL);
      gtk_tree_view_column_set_resizable(column,TRUE);
      gtk_tree_view_append_column(GTK_TREE_VIEW(view),column);
   }
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_container_add(GTK_CONTAINER(scroll),view);
   gtk_box_pack_start(GTK_BOX(body),scroll,TRUE,TRUE,4);
   gtk_widget_show_all(dialog);
   for(;;) {
      const gint response=gtk_dialog_run(GTK_DIALOG(dialog));
      if(response==GTK_RESPONSE_ACCEPT) {
         GtkTreeIter selected;
         if(gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(view)),NULL,&selected)) {
            gtk_tree_model_get(GTK_TREE_MODEL(list),&selected,6,&v->center_lat,7,&v->center_lon,-1);
            v->center_pending=TRUE;
            v->manual_pan=TRUE;
            if(v->follow_rig && v->follow_button)
               gtk_button_set_label(GTK_BUTTON(v->follow_button),"Resume");
            gtk_widget_queue_draw(v->canvas);
            break;
         }
         gtk_label_set_text(GTK_LABEL(status),"Select a result first.");
         continue;
      }
      if(response!=GTK_RESPONSE_APPLY)break;
      const int64_t now=(int64_t)time(NULL);
      rr_map_spot_query_t query={
         .lat=gtk_spin_button_get_value(GTK_SPIN_BUTTON(latitude)),
         .lon=gtk_spin_button_get_value(GTK_SPIN_BUTTON(longitude)),
         .radius_km=gtk_spin_button_get_value(GTK_SPIN_BUTTON(radius)),
         .since=MAX((int64_t)0,now-60*(int64_t)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(minutes))),
         .until=now,.mode=gtk_entry_get_text(GTK_ENTRY(mode)),
         .callsign_prefix=gtk_entry_get_text(GTK_ENTRY(call)),
         .cq_only=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(cq))};
      char query_mode[33],query_prefix[33],error[256];
      const char *script=gtk_entry_get_text(GTK_ENTRY(expression));
      while(g_ascii_isspace(*script))script++;
      if(*script && !rr_map_query_parse(script,&query,query_mode,query_prefix,error,sizeof(error))) {
         gtk_list_store_clear(list);
         gtk_label_set_text(GTK_LABEL(status),error);
         continue;
      }
      rr_map_spot_result_t *rows=g_new0(rr_map_spot_result_t,RR_MAP_QUERY_MAX_RESULTS);
      size_t count=0;
      rr_map_query_status_t result=rr_map_query_spots(&v->store,&query,rows,RR_MAP_QUERY_MAX_RESULTS,&count);
      gtk_list_store_clear(list);
      for(size_t i=0;i<count;i++) {
         rr_map_spot_result_t *r=&rows[i];
         GDateTime *when=g_date_time_new_from_unix_utc(r->received_at);
         gchar *stamp=when?g_date_time_format(when,"%Y-%m-%d %H:%M:%S"):g_strdup("Unknown");
         if(when)g_date_time_unref(when);
         char distance[32],snr[32];
         g_snprintf(distance,sizeof(distance),"%.1f",r->distance_km);
         if(r->snr_known)g_snprintf(snr,sizeof(snr),"%.1f",r->snr);
         else g_strlcpy(snr,"—",sizeof(snr));
         GtkTreeIter iter;
         gtk_list_store_append(list,&iter);
         gtk_list_store_set(list,&iter,0,stamp,1,r->callsign,2,r->mode,
            3,r->grid,4,distance,5,snr,6,r->lat,7,r->lon,-1);
         g_free(stamp);
      }
      g_free(rows);
      gchar *summary=result==RR_MAP_QUERY_ERROR?g_strdup("Query failed: reception history unavailable or invalid filter."):
         g_strdup_printf("%zu observations%s. Grid positions are estimates.",
            count,result==RR_MAP_QUERY_TRUNCATED?" (limited; narrow the search)":"");
      gtk_label_set_text(GTK_LABEL(status),summary);
      g_free(summary);
   }
   gtk_widget_destroy(dialog);
   g_object_unref(list);
   return G_SOURCE_REMOVE;
}
static void map_query_activate(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   MapPlaceMarkerLocation *snapshot=g_new0(MapPlaceMarkerLocation,1);
   const MapPlaceMarkerLocation *clicked=g_object_get_data(G_OBJECT(item),"map-query-location");
   if(clicked)*snapshot=*clicked;
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,map_query_idle,snapshot,g_free);
}
static void map_query_button_clicked(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   g_idle_add(map_query_idle,NULL);
}
static void map_canvas_menu_add_actions(GtkWidget *menu,GtkWidget *canvas) {
   GtkWidget *place=gtk_menu_item_new_with_label("Place Marker…");
   MapPlaceMarkerLocation *location=g_new0(MapPlaceMarkerLocation,1);
   /* A right-click captured by any marker/country/measurement menu uses
    * the same last canvas click. No coordinates leak from toolbar actions. */
   MapPlaceMarkerLocation *clicked=g_object_get_data(
      G_OBJECT(canvas),"map-last-context-location");
   if(clicked)*location=*clicked;
   g_object_set_data_full(G_OBJECT(place),"map-place-location",
                          location,g_free);
   g_signal_connect(place,"activate",
                    G_CALLBACK(map_place_marker_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),place);
   GtkWidget *query=gtk_menu_item_new_with_label("Spatial Query…");
   MapPlaceMarkerLocation *query_location=g_new0(MapPlaceMarkerLocation,1);
   if(clicked)*query_location=*clicked;
   g_object_set_data_full(G_OBJECT(query),"map-query-location",query_location,g_free);
   g_signal_connect(query,"activate",G_CALLBACK(map_query_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),query);
   GtkWidget *layers=g_object_get_data(G_OBJECT(canvas),"map-layers-button");
   GtkWidget *settings=g_object_get_data(G_OBJECT(canvas),"map-settings-button");
   GtkWidget *sidebar=g_object_get_data(G_OBJECT(canvas),"map-decodes-button");
   map_canvas_menu_add_item(menu,"Layers",layers);
   map_canvas_menu_add_item(menu,"Settings",settings);
   map_canvas_menu_add_item(menu,
      map_view.decodes_visible?"Hide Decode Sidebar":"Show Decode Sidebar",sidebar);
}
static gboolean map_place_marker_context_capture(GtkWidget *canvas,
                                               GdkEventButton *event,
                                               gpointer unused) {
   (void)unused;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      event->type!=GDK_BUTTON_PRESS)return FALSE;
   const int w=gtk_widget_get_allocated_width(canvas);
   const int h=gtk_widget_get_allocated_height(canvas);
   if(w<=0 || h<=0)return FALSE;
   MapPlaceMarkerLocation *location=g_new0(MapPlaceMarkerLocation,1);
   map_measure_pixel_to_geo(&map_view,event->x,event->y,w,h,
                            &location->lat,&location->lon);
   location->has_location=TRUE;
   g_object_set_data_full(G_OBJECT(canvas),"map-last-context-location",
                          location,g_free);
   return FALSE;
}
static gboolean map_prefix_country_context(GtkWidget *widget,
   GdkEventButton *event,gpointer unused) {
   (void)unused;
   if(event->button!=3 || map_view.measure_active)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   if(w<=0||h<=0)return FALSE;
   double lat,lon;
   map_measure_pixel_to_geo(&map_view,event->x,event->y,w,h,&lat,&lon);
   gchar *country=NULL;
   for(int index=1;index>=0 && !country;index--) {
      if(!map_view.data[index])continue;
      char sql[256];
      g_snprintf(sql,sizeof(sql),
         "SELECT name FROM ne%d_countries "
         "WHERE ST_Contains(geometry,MakePoint(?1,?2,4326)) LIMIT 1",
         index?50:110);
      sqlite3_stmt *stmt=NULL;
      if(sqlite3_prepare_v2(map_view.data[index],sql,-1,&stmt,NULL)!=SQLITE_OK)
         continue;
      sqlite3_bind_double(stmt,1,lon);
      sqlite3_bind_double(stmt,2,lat);
      if(sqlite3_step(stmt)==SQLITE_ROW) {
         const char *value=(const char *)sqlite3_column_text(stmt,0);
         if(value && *value)country=g_strdup(value);
      }
      sqlite3_finalize(stmt);
   }
   if(!country)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *label=g_strdup_printf("Callsign prefixes: %s…",country);
   GtkWidget *item=gtk_menu_item_new_with_label(label);
   g_free(label);
   g_object_set_data_full(G_OBJECT(item),"map-prefix-country",country,g_free);
   g_signal_connect(item,"activate",G_CALLBACK(map_prefix_country_open),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      gtk_separator_menu_item_new());
   map_canvas_menu_add_actions(menu,widget);
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
/* Last right-click handler: station markers/measurements/providers have
 * already had priority. Empty ocean and basemap areas still expose tools. */
static gboolean map_canvas_background_context(GtkWidget *widget,
                                               GdkEventButton *event,
                                               gpointer unused) {
   (void)unused;
   if(event->button!=3 || event->type!=GDK_BUTTON_PRESS)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   map_canvas_menu_add_actions(menu,widget);
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static gboolean map_spot_details(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)unused;
   if (event->button != 3 || !map_view.store.spots) {
      return FALSE;
   }
   sqlite3_stmt *q = NULL;
   if (sqlite3_prepare_v2(map_view.store.spots,
                          "SELECT callsign,grid,lat,lon,mode,message,received_at,frequency_hz,source,receiver_origin,receiver_grid "
                          "FROM spots ORDER BY received_at DESC LIMIT 700",
                          -1, &q, NULL) != SQLITE_OK) {
      return FALSE;
   }
   int w = gtk_widget_get_allocated_width(widget);
   int h = gtk_widget_get_allocated_height(widget);
   double nearest = 14. * 14.;
   MapDecodedContext *picked=NULL;
   while (sqlite3_step(q) == SQLITE_ROW) {
      const char *call = (const char *)sqlite3_column_text(q, 0);
      const char *grid = (const char *)sqlite3_column_text(q, 1);
      const char *mode = (const char *)sqlite3_column_text(q, 4);
      if (!call || !mode) {
         continue;
      }
      gboolean aprs = !g_ascii_strcasecmp(mode, "aprs") && (!grid || !*grid);
      if (aprs && !map_view.aprs_positions) {
         continue;
      }
      if (!aprs && !map_view.modem_decodes) {
         continue;
      }
      if (map_view.cq_only) {
         const char *msg = (const char *)sqlite3_column_text(q, 5);
         if (!rr_map_message_is_cq(msg)) {
            continue;
         }
      }
      const gint64 received_at=sqlite3_column_int64(q,6);
      if(!aprs && received_at<=(gint64)time(NULL)-2*3600)continue;
      double lat = sqlite3_column_double(q, 2);
      double lon = sqlite3_column_double(q, 3);
      double display_lat=lat,display_lon=lon;
      map_spot_display_position(call,grid,&display_lat,&display_lon);
      double x, y;
      project(&map_view, display_lon, display_lat, w, h, &x, &y);
      /* Choose the nearest periodic copy, matching the rendered map. */
      double period = w * map_view.zoom;
      double dx = x - event->x, dy = y - event->y;
      if (period > 0.) {
         dx = remainder(dx, period);
      }
      double dist = dx * dx + dy * dy;
      if (dist >= nearest) {
         continue;
      }
      nearest = dist;
      int64_t received = sqlite3_column_int64(q, 6);
      GDateTime *utc=g_date_time_new_from_unix_utc(received);
      GDateTime *dt=utc && !map_view.spots_use_utc ?
         g_date_time_to_local(utc) : utc;
      char *when=dt ? g_date_time_format(dt,"%Y-%m-%d %H:%M %Z") :
                      g_strdup("Unknown time");
      if (utc && dt!=utc) g_date_time_unref(utc);
      char *heard_age=map_decode_heard_age(received);
      const char *msg = (const char *)sqlite3_column_text(q, 5);
      char *excerpt = g_strndup(msg ? msg : "", 300);
      gint64 frequency = sqlite3_column_int64(q, 7);
      char frequency_label[72];
      map_rf_frequency_label(frequency>0?(guint64)frequency:0,frequency_label,sizeof(frequency_label));
      if(picked) map_decode_context_free(picked);
      picked=g_new0(MapDecodedContext,1);
      g_strlcpy(picked->marker.name,call,sizeof(picked->marker.name));
      g_strlcpy(picked->marker.callsign,call,sizeof(picked->marker.callsign));
      g_strlcpy(picked->marker.grid,grid?grid:"",sizeof(picked->marker.grid));
      g_strlcpy(picked->marker.mode,mode,sizeof(picked->marker.mode));
      g_strlcpy(picked->marker.source,
         sqlite3_column_text(q,8)?(const char *)sqlite3_column_text(q,8):"",
         sizeof(picked->marker.source));
      g_strlcpy(picked->receiver_origin,sqlite3_column_text(q,9)?
                (const char *)sqlite3_column_text(q,9):"",sizeof(picked->receiver_origin));
      g_strlcpy(picked->receiver_grid,sqlite3_column_text(q,10)?
                (const char *)sqlite3_column_text(q,10):"",sizeof(picked->receiver_grid));
      picked->marker.lat=lat;
      picked->marker.lon=lon;
      picked->marker.frequency_hz=frequency>0?(guint64)frequency:0;
      picked->marker.created_at=(gint64)time(NULL);
      picked->marker.last_decoded_at=received;
      gdk_rgba_parse(&picked->marker.color,"#ffcc44");
      char *source_label=map_decode_source_name(picked->receiver_origin);
      picked->details = g_strdup_printf("%s (%s)\n%s\n"
                                "Latitude %.5f, longitude %.5f\n"
                                "%s\nFrequency: %s\nHeard: %s (%s)\nSource: %s\n\n%s",
                                call, mode, aprs ? "APRS reported packet coordinates" : "Approximate Maidenhead grid center", lat, lon,
                                aprs            ? "Packet position (not independently verified)"
                                : grid && *grid ? grid
                                                : "Grid unavailable",
                                frequency_label, when, heard_age, source_label, excerpt);
      g_free(source_label);
      g_free(heard_age);
      g_free(excerpt);
      g_free(when);
      if (dt) {
         g_date_time_unref(dt);
      }
   }
   sqlite3_finalize(q);
   if (!picked) return FALSE;
   GtkWidget *menu=gtk_menu_new();
   g_object_set_data_full(G_OBJECT(menu),"map-decode-context",picked,
                          map_decode_context_free);
   const struct {const char *label;GCallback callback;} actions[]={
      {"Details…",G_CALLBACK(map_decoded_details_action)},
      {"Lookup Callsign",G_CALLBACK(map_decoded_lookup_action)},
      {"Lookup on QRZ",G_CALLBACK(map_decoded_qrz_action)},
      {"Save Marker…",G_CALLBACK(map_decoded_save_action)},
      {"Clear Marker",G_CALLBACK(map_decoded_clear_action)}
   };
   for(guint i=0;i<G_N_ELEMENTS(actions);i++) {
      GtkWidget *action=gtk_menu_item_new_with_label(actions[i].label);
      if(i==1 && !picked->marker.callsign[0])
         gtk_widget_set_sensitive(action,FALSE);
      if(i==2 && (!picked->marker.callsign[0] || !rrclient_qrz_lookup_available()))
         gtk_widget_set_sensitive(action,FALSE);
      g_signal_connect(action,"activate",actions[i].callback,picked);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),action);
   }
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static gboolean valid_call(const char *call) {
   if (!call || strlen(call) < 3 || strlen(call) > 24) {
      return FALSE;
   }
   gboolean letter = FALSE, digit = FALSE;
   for (const char *p = call; *p; p++) {
      if (g_ascii_isalpha(*p)) {
         letter = TRUE;
      } else if (g_ascii_isdigit(*p)) {
         digit = TRUE;
      } else if (*p != '/') {
         return FALSE;
      }
   }
   return letter && digit;
}
/* All successful text decodes appear in the map's compact recent feed.
 * Only explicitly located spots get geographical markers. Neither callsign
 * prefixes nor the receiving rig's grid are a transmitter's position. */
typedef struct {gint start,end;guint rank;} MapWatchRange;
static void map_decodes_refresh(MapView *v) {
   if (!v->decodes_view || !v->store.spots) {
      return;
   }
   map_watch_rules_refresh(v);
   sqlite3_stmt *q = NULL;
   const char *sql = "SELECT message,engine,received_at,located,snr,frequency_hz FROM observations "
                     "WHERE (?1=0 OR is_cq=1) AND (?2=0 OR located=1) "
                     "ORDER BY received_at DESC,id DESC LIMIT 80";
   if (sqlite3_prepare_v2(v->store.spots, sql, -1, &q, NULL) != SQLITE_OK) {
      return;
   }
   sqlite3_bind_int(q, 1, v->cq_only ? 1 : 0);
   sqlite3_bind_int(q, 2, v->hide_unlocated ? 1 : 0);
   GString *lines = g_string_new("");
   GArray *watch_ranges=g_array_new(FALSE,FALSE,sizeof(MapWatchRange));
   int64_t now = (int64_t)time(NULL);
   unsigned count = 0;
   while (sqlite3_step(q) == SQLITE_ROW) {
      const char *message = (const char *)sqlite3_column_text(q, 0);
      const char *engine = (const char *)sqlite3_column_text(q, 1);
      int64_t age = MAX((int64_t)0, now - sqlite3_column_int64(q, 2)) / 60;
      gboolean located = sqlite3_column_int(q, 3) != 0;
      const gint line_start=(gint)lines->len;
      const guint64 frequency=(guint64)sqlite3_column_int64(q,5);
      guint watch_rank=map_watch_rank(v,NULL,engine,frequency,message);
      if(message && v->watch_spots && watch_rank!=2) {
         GHashTableIter it;
         gpointer key,value;
         g_hash_table_iter_init(&it,v->watch_spots);
         while(g_hash_table_iter_next(&it,&key,&value)) {
            const MapWatchMark *spot=value;
            if(g_get_monotonic_time()-spot->seen_us>12*G_TIME_SPAN_HOUR)
               continue;
            if(rr_modem_callsign_in_text(message,key)) {
               watch_rank=spot->own?2:1;
               if(watch_rank==2) break;
            }
         }
      }
      if(watch_rank) g_string_append(lines,watch_rank==2?"★ YOU  ":"★ WATCH  ");
      if (sqlite3_column_type(q, 4) != SQLITE_NULL) {
         g_string_append_printf(lines, "%3" G_GINT64_FORMAT "m %+3.0f dB %s%s  %s\n", age, sqlite3_column_double(q, 4), located ? "● " : "○ ",
                                engine ? engine : "", message ? message : "");
      } else {
         g_string_append_printf(lines, "%3" G_GINT64_FORMAT "m   -- dB %s%s  %s\n", age, located ? "● " : "○ ", engine ? engine : "", message ? message : "");
      }
      if(watch_rank) {
         const MapWatchRange mark={line_start,(gint)lines->len,watch_rank};
         g_array_append_val(watch_ranges,mark);
      }
      count++;
   }
   if (!count) {
      g_string_append(lines, v->hide_unlocated ? "No located decodes match these filters." : "No decodes match these filters.");
   }
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->decodes_view));
   gtk_text_buffer_set_text(buffer, lines->str, -1);
   for(guint i=0;i<watch_ranges->len;i++) {
      const MapWatchRange *mark=&g_array_index(watch_ranges,MapWatchRange,i);
      const char *tag_name=mark->rank==2?"map-own-call":"map-watched-call";
      GtkTextTag *tag=gtk_text_tag_table_lookup(
         gtk_text_buffer_get_tag_table(buffer),tag_name);
      if(!tag)
         tag=gtk_text_buffer_create_tag(buffer,tag_name,
            "foreground","#241e08",
            "background",mark->rank==2?"#ffe073":"#ffb34d",
            "weight",PANGO_WEIGHT_BOLD,NULL);
      GtkTextIter from,to;
      gtk_text_buffer_get_iter_at_offset(buffer,&from,mark->start);
      gtk_text_buffer_get_iter_at_offset(buffer,&to,mark->end);
      gtk_text_buffer_apply_tag(buffer,tag,&from,&to);
   }
   g_array_unref(watch_ranges);
   g_string_free(lines, TRUE);
   sqlite3_finalize(q);
}
/* Decoder data is recorded immediately, but GTK text layout and map
 * re-rendering are batched to at most ~8 Hz. Hidden map tabs do no UI
 * work; the next map event flushes the latest session state. */
static gboolean map_decode_flush(gpointer user) {
   MapView *v = user;
   v->decode_refresh_source = 0;
   if (!v->decode_dirty || !v->page || !gtk_widget_get_mapped(v->page)) {
      return G_SOURCE_REMOVE;
   }
   v->decode_dirty = FALSE;
   if (v->decodes_view) {
      map_decodes_refresh(v);
   }
   if (v->canvas) {
      gtk_widget_queue_draw(v->canvas);
   }
   return G_SOURCE_REMOVE;
}
static void map_decode_schedule(MapView *v);
void rr_gtk_map_watch_refresh_request(void) {
   /* A saved rule might have changed or been deleted. Drop the cached
    * matcher before the next canvas draw, even if the map is hidden. */
   map_view.watch_rules_checked_us=0;
   map_decode_schedule(&map_view);
}
static void map_decode_schedule(MapView *v) {
   v->decode_dirty = TRUE;
   if (!v->page || !gtk_widget_get_mapped(v->page) || v->decode_refresh_source) {
      return;
   }
   v->decode_refresh_source = g_timeout_add(125, map_decode_flush, v);
}
static void map_decode_page_mapped(GtkWidget *widget, gpointer user) {
   (void)widget;
   MapView *v = user;
   if (v->decode_dirty) {
      map_decode_schedule(v);
   }
}
static void decoded(const rr_event_message_t *event, void *unused) {
   (void)unused;
   if (!event || !event->payload || event->length != sizeof(rr_local_modem_decode_t)) {
      return;
   }
   const rr_local_modem_decode_t *d = event->payload;
   if (!g_ascii_strcasecmp(d->engine, "sstv") || !g_ascii_strcasecmp(d->engine, "wefax") || !g_ascii_strcasecmp(d->engine, "hell")) {
      return;
   }
   int64_t timestamp = (int64_t)time(NULL);
   char *plain = NULL;
   double snr = 0.;
   gboolean has_snr = FALSE;
   if (d->line[0] == '{') {
      dict *record = json2dict(d->line);
      if (!record) {
         return;
      }
      const char *type = dict_get(record, "type", "");
      const char *text = dict_get(record, "text", NULL);
      if (text && *text && (g_ascii_strcasecmp(d->engine, "ft8") || !strcmp(type, "ft8.decode"))) {
         plain = g_strdup(text);
      }
      if (dict_get_type(record, "snr") != VAL_END && dict_get_type(record, "snr") != VAL_NULL) {
         if (dict_get_type(record, "snr") == VAL_STR) {
            const char *raw = dict_get(record, "snr", "");
            char *tail = NULL;
            snr = g_ascii_strtod(raw, &tail);
            has_snr = tail && tail != raw && !*tail && isfinite(snr);
         } else {
            snr = dict_get_double(record, "snr", 0.);
            has_snr = isfinite(snr);
         }
      }
      dict_free(record);
   } else if (*d->line) {
      plain = g_strdup(d->line);
   }
   if (!plain || !*plain) {
      g_free(plain);
      return;
   }
   /* Full worker envelopes remain opt-in; the map feed stores only text. */
   rr_map_decode_add_origin(&map_view.store, d->source, d->engine, d->frequency_hz, d->line, timestamp,d->receiver_origin,d->receiver_grid);
   gboolean located = FALSE;
   if (!g_ascii_strcasecmp(d->engine, "aprs")) {
      located = rr_map_aprs_position_add_origin(&map_view.store, d->source, d->frequency_hz, plain, timestamp,d->receiver_origin,d->receiver_grid);
      if(located) {
         rr_map_aprs_position_t position={0};
         if(rr_map_aprs_position_parse(plain,&position))
            map_saved_marker_heard(position.callsign,NULL,timestamp);
      }
      if (located && has_snr) {
         rr_map_spot_set_latest_snr(&map_view.store, snr);
      }
   } else if (g_ascii_strcasecmp(d->engine, "multimon") && g_ascii_strcasecmp(d->engine, "navtex")) {
      /* Utility/pager text is an unlocated decode, never an amateur
       * callsign+Maidenhead pair guessed from arbitrary message bodies. */
      gchar **tokens = g_strsplit_set(plain, " \t\r\n", 0);
      for (int i = 1; tokens[i]; i++) {
         rr_map_bounds_t bounds;
         if (strlen(tokens[i]) < 4 || !rr_map_decode_grid_token(d->engine,tokens[i], &bounds) || !valid_call(tokens[i - 1])) {
            continue;
         }
         located = rr_map_spot_add_origin(&map_view.store, d->source, d->engine, tokens[i - 1], tokens[i], d->frequency_hz, plain, timestamp,d->receiver_origin,d->receiver_grid);
         if(located) map_saved_marker_heard(tokens[i-1],tokens[i],timestamp);
         if (located && has_snr) {
            rr_map_spot_set_latest_snr(&map_view.store, snr);
         }
         break;
      }
      g_strfreev(tokens);
   }
   rr_map_observation_add_origin(&map_view.store, d->source, d->engine, d->frequency_hz, plain, timestamp, located, has_snr ? &snr : NULL,d->receiver_origin,d->receiver_grid);
   /* Last heard is tied to the callsign appearing in a complete decode,
    * not to whether that decode carried a valid geographical locator. */
   map_saved_markers_heard_in_text(plain,timestamp,d->frequency_hz);
   g_free(plain);
   map_decode_schedule(&map_view);
}

/* The Maidenhead center is an approximate station location, not an exact fix.
 * Saved fixed station grids take precedence over a remote rig's locator. */
static gboolean map_center_grid(MapView *v, const char *grid, gboolean force) {
   rr_map_bounds_t bounds;
   if (!rr_map_grid_bounds(grid, &bounds)) {
      return FALSE;
   }
   v->station_lon=bounds.lon;
   v->station_lat=bounds.lat;
   v->station_valid=TRUE;
   if (v->manual_pan && !force) {
      return FALSE;
   }
   v->center_lon = bounds.lon;
   v->center_lat = bounds.lat;
   v->center_pending = TRUE;
   if (v->canvas) {
      gtk_widget_queue_draw(v->canvas);
   }
   return TRUE;
}

/* Map navigation only. Selecting a target must never change radio CAT/PTT. */
static gboolean map_follow_position(MapView *v,double *lat,double *lon) {
   const char *key=v->follow_target;
   if(!strcmp(key,"station")) {
      if(!v->station_valid)return FALSE;
      *lat=v->station_lat;*lon=v->station_lon;return TRUE;
   }
   if(!*key || !strcmp(key,"auto")) {
      /* Fallback until the active-radio selection is published by the client.
       * Stable first connected entry; don't chase unrelated locator events. */
      for(guint i=0;i<v->rig_locator_count;i++) {
         rr_map_bounds_t b;
         if(v->rig_locators[i].online &&
            rr_map_grid_bounds(v->rig_locators[i].grid,&b)) {
            *lat=b.lat;*lon=b.lon;return TRUE;
         }
      }
      for(size_t i=0;i<v->receiver_count;i++) {
         const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
         rr_map_bounds_t b;
         if(r->url[0] &&
            (rrclient_receiver_is_connected_any(r->url) ||
             rrclient_local_bridge_ui_connected(r->url)) &&
            rr_map_grid_bounds(r->grid,&b)) {
            *lat=b.lat;*lon=b.lon;return TRUE;
         }
      }
      if(v->station_valid){*lat=v->station_lat;*lon=v->station_lon;return TRUE;}
      return FALSE;
   }
   if(g_str_has_prefix(key,"rig:")) {
      for(guint i=0;i<v->rig_locator_count;i++) {
         const rrclient_locator_snapshot_t *r=&v->rig_locators[i];
         gchar *id=g_strdup_printf("rig:%s/%s",r->profile,r->room);
         gboolean match=!strcmp(id,key);
         g_free(id);
         rr_map_bounds_t b;
         if(match && r->online && rr_map_grid_bounds(r->grid,&b)) {
            *lat=b.lat;*lon=b.lon;return TRUE;
         }
      }
   } else if(g_str_has_prefix(key,"sdr:")) {
      for(size_t i=0;i<v->receiver_count;i++) {
         const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
         rr_map_bounds_t b;
         if(!strcmp(key+4,r->url) &&
            (rrclient_receiver_is_connected_any(r->url) ||
             rrclient_local_bridge_ui_connected(r->url)) &&
            rr_map_grid_bounds(r->grid,&b)) {
            *lat=b.lat;*lon=b.lon;return TRUE;
         }
      }
   }
   return FALSE; /* Unknown or offline: preserve current viewport. */
}
static void map_follow_center(MapView *v,gboolean force) {
   double lat,lon;
   if(!v->follow_rig || (v->manual_pan && !force) ||
      !map_follow_position(v,&lat,&lon))return;
   if(!force && !v->center_pending &&
      fabs(v->center_lat-lat)<1e-6 && fabs(v->center_lon-lon)<1e-6)return;
   v->center_lat=lat;v->center_lon=lon;v->center_pending=TRUE;
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
static void map_follow_select(GtkComboBox *combo,gpointer data) {
   MapView *v=data;
   const char *id=gtk_combo_box_get_active_id(combo);
   if(!id)return;
   g_strlcpy(v->follow_target,id,sizeof(v->follow_target));
   rrclient_database_setting_set("map.follow.target",v->follow_target);
   if(v->follow_rig){
      v->manual_pan=FALSE;
      if(v->follow_button)gtk_button_set_label(GTK_BUTTON(v->follow_button),"Following");
      map_follow_center(v,TRUE);
   }
}
static void map_follow_clicked(GtkButton *button,gpointer data) {
   MapView *v=data;
   if(v->follow_rig && v->manual_pan) {
      /* Resume an intentionally suspended follow without disabling it. */
      v->manual_pan=FALSE;
   } else {
      v->follow_rig=!v->follow_rig;
      v->manual_pan=FALSE;
      rrclient_database_setting_set("map.follow.enabled",v->follow_rig?"1":"0");
   }
   gtk_button_set_label(button,v->follow_rig?"Following":"Follow");
   if(v->follow_rig)map_follow_center(v,TRUE);
}
static gboolean map_follow_refresh(gpointer data) {
   MapView *v=data;
   if(!v->follow_combo)return G_SOURCE_CONTINUE;
   /* Rebuilding a GtkComboBoxText while its popup is open can swallow
    * pointer releases and make the server/receiver picker impossible to
    * dismiss. Keep its model stable until the user has closed it. */
   gboolean popup_shown=FALSE;
   g_object_get(G_OBJECT(v->follow_combo),"popup-shown",&popup_shown,NULL);
   if(popup_shown)return G_SOURCE_CONTINUE;
   GString *available=g_string_new("");
   for(guint i=0;i<v->rig_locator_count;i++) {
      const rrclient_locator_snapshot_t *r=&v->rig_locators[i];
      rr_map_bounds_t b;
      if(r->online && rr_map_grid_bounds(r->grid,&b))
         g_string_append_printf(available,"rig:%s/%s;",r->profile,r->room);
   }
   for(size_t i=0;i<v->receiver_count;i++) {
      const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
      rr_map_bounds_t b;
      if(r->url[0] &&
         (rrclient_receiver_is_connected_any(r->url) ||
          rrclient_local_bridge_ui_connected(r->url)) &&
         rr_map_grid_bounds(r->grid,&b))
         g_string_append_printf(available,"sdr:%s;",r->url);
   }
   if(g_strcmp0(v->follow_choices,available->str)) {
      g_free(v->follow_choices);
      v->follow_choices=g_string_free(available,FALSE);
      if(v->follow_combo_handler)
         g_signal_handler_block(v->follow_combo,v->follow_combo_handler);
      GtkComboBoxText *combo=GTK_COMBO_BOX_TEXT(v->follow_combo);
      gtk_combo_box_text_remove_all(combo);
      gtk_combo_box_text_append(combo,"auto","Auto (connected / station)");
      if(v->station_valid)
         gtk_combo_box_text_append(combo,"station","My station (configured)");
      for(guint i=0;i<v->rig_locator_count;i++) {
         const rrclient_locator_snapshot_t *r=&v->rig_locators[i];
         rr_map_bounds_t b;
         if(!r->online || !rr_map_grid_bounds(r->grid,&b))continue;
         gchar *id=g_strdup_printf("rig:%s/%s",r->profile,r->room);
         gchar *label=g_strdup_printf("%s · %s",r->profile,r->room);
         gtk_combo_box_text_append(combo,id,label);
         g_free(id);g_free(label);
      }
      for(size_t i=0;i<v->receiver_count;i++) {
         const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
         rr_map_bounds_t b;
         if(!r->url[0] ||
            !(rrclient_receiver_is_connected_any(r->url) ||
              rrclient_local_bridge_ui_connected(r->url)) ||
            !rr_map_grid_bounds(r->grid,&b))continue;
         gchar *id=g_strdup_printf("sdr:%s",r->url);
         gtk_combo_box_text_append(combo,id,r->name[0]?r->name:r->url);
         g_free(id);
      }
      if(!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo),v->follow_target)) {
         if(strcmp(v->follow_target,"auto"))
            gtk_combo_box_text_append(combo,v->follow_target,"Offline selected radio");
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo),v->follow_target);
      }
      if(v->follow_combo_handler)
         g_signal_handler_unblock(v->follow_combo,v->follow_combo_handler);
   } else g_string_free(available,TRUE);
   map_follow_center(v,FALSE);
   return G_SOURCE_CONTINUE;
}

static void map_locator_snapshot(const char *event, const void *data, size_t size, rrconn_t *conn, void *unused) {
   (void)event;
   (void)conn;
   (void)unused;
   MapView *v = &map_view;
   if (!data || size != sizeof(rrclient_locator_snapshot_t)) return;
   const rrclient_locator_snapshot_t *snap=data;
   if (!memchr(snap->profile,0,sizeof(snap->profile)) ||
       !memchr(snap->room,0,sizeof(snap->room)) ||
       !memchr(snap->grid,0,sizeof(snap->grid))) return;
   rr_map_bounds_t bounds;
   if (snap->online && rr_map_grid_bounds(snap->grid,&bounds)) {
      guint i=0;
      for(;i<v->rig_locator_count;i++)
         if(!strcmp(v->rig_locators[i].profile,snap->profile) &&
            !strcmp(v->rig_locators[i].room,snap->room)) break;
      if(i==v->rig_locator_count && i<G_N_ELEMENTS(v->rig_locators))
         v->rig_locator_count++;
      if(i<v->rig_locator_count) v->rig_locators[i]=*snap;
   } else {
      for(guint i=0;i<v->rig_locator_count;i++)
         if(!strcmp(v->rig_locators[i].profile,snap->profile) &&
            !strcmp(v->rig_locators[i].room,snap->room)) {
            v->rig_locators[i]=v->rig_locators[--v->rig_locator_count];
            break;
         }
   }
   if (v->canvas) gtk_widget_queue_draw(v->canvas);
   map_follow_refresh(v);
}
static gboolean map_locator_request(gpointer unused) {
   (void)unused;
   /* Keep remote rig location metadata available even if the user
    * isn't following a rig or displaying the SDR directory. */
   event_emit(RRCLIENT_LOCATOR_REQUEST_EVENT, NULL, NULL);
   return G_SOURCE_CONTINUE;
}
static void map_station_reload(MapView *v) {
   char *own=rrclient_database_setting_get("station.callsign");
   if(!own || !*own) {
      g_free(own);
      own=rrclient_database_setting_get("modem.my_callsign");
   }
   g_strlcpy(v->own_call,own && g_ascii_strcasecmp(own,"N0CALL")?own:"",
             sizeof(v->own_call));
   g_free(own);
   char *grid = rrclient_database_setting_get("station.gridsquare");
   const char *configured = grid ? grid : cfg_get("site:gridsquare");
   v->station_valid = FALSE;
   if(configured && *configured)map_center_grid(v,configured,FALSE);
   event_emit(RRCLIENT_LOCATOR_REQUEST_EVENT,NULL,NULL);
   map_follow_center(v,FALSE);
   g_free(grid);
}
/* First-run prompt happens only once. An empty grid explicitly enables
 * follow-active-rig, while N0CALL represents no amateur callsign. */
static void station_setup_dialog(gboolean first_run) {
   if (first_run) {
      char *complete = rrclient_database_setting_get("station.setup.complete");
      gboolean done = complete && !strcmp(complete, "1");
      g_free(complete);
      if (done) {
         return;
      }
   }
   extern GtkWidget *main_window;
   GtkWindow *parent = GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL;
   GtkWidget *dlg = gtk_dialog_new_with_buttons(first_run ? "Station details" : "Edit station details", parent,
                                                GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   GtkWidget *form = gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(form), 14);
   gtk_grid_set_row_spacing(GTK_GRID(form), 9);
   gtk_grid_set_column_spacing(GTK_GRID(form), 10);
   GtkWidget *intro = gtk_label_new("Enter your callsign, or N0CALL if you have none.\n"
                                    "Leave the grid square blank for mobile operation: the map will follow\n"
                                    "the active rig's reported location when available.");
   gtk_label_set_xalign(GTK_LABEL(intro), 0);
   gtk_grid_attach(GTK_GRID(form), intro, 0, 0, 2, 1);
   GtkWidget *call = gtk_entry_new(), *grid = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(call), 32);
   gtk_entry_set_max_length(GTK_ENTRY(grid), 8);
   gtk_entry_set_placeholder_text(GTK_ENTRY(call), "N0CALL");
   gtk_entry_set_placeholder_text(GTK_ENTRY(grid), "e.g. EN31eo (optional)");
   char *saved_call = rrclient_database_setting_get("station.callsign");
   char *prior_call = rrclient_database_setting_get("modem.my_callsign");
   char *saved_grid = rrclient_database_setting_get("station.gridsquare");
   gtk_entry_set_text(GTK_ENTRY(call), saved_call && *saved_call ? saved_call : prior_call && *prior_call ? prior_call : "N0CALL");
   const char *prior = saved_grid ? saved_grid : cfg_get("site:gridsquare");
   if (prior) {
      gtk_entry_set_text(GTK_ENTRY(grid), prior);
   }
   g_free(saved_call);
   g_free(prior_call);
   g_free(saved_grid);
   gtk_grid_attach(GTK_GRID(form), gtk_label_new("Callsign"), 0, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(form), call, 1, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(form), gtk_label_new("Grid square"), 0, 2, 1, 1);
   gtk_grid_attach(GTK_GRID(form), grid, 1, 2, 1, 1);
   gtk_box_pack_start(GTK_BOX(area), form, TRUE, TRUE, 0);
   gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
   gtk_widget_show_all(dlg);
   for (;;) {
      if (gtk_dialog_run(GTK_DIALOG(dlg)) != GTK_RESPONSE_ACCEPT) {
         break;
      }
      const char *c = gtk_entry_get_text(GTK_ENTRY(call));
      const char *g = gtk_entry_get_text(GTK_ENTRY(grid));
      rr_map_bounds_t bounds;
      gboolean valid_call = *c && strlen(c) <= 32;
      for (const unsigned char *p = (const unsigned char *)c; valid_call && *p; p++) {
         if (!g_ascii_isalnum(*p) && *p != '/') {
            valid_call = FALSE;
         }
      }
      if (!valid_call || (*g && !rr_map_grid_bounds(g, &bounds))) {
         GtkWidget *error = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE,
                                                   "Enter a callsign (N0CALL for none) and a valid 2/4/6/8-character "
                                                   "Maidenhead grid, or leave the grid empty for mobile.");
         gtk_dialog_run(GTK_DIALOG(error));
         gtk_widget_destroy(error);
         continue;
      }
      char *normalized = g_ascii_strup(c, -1);
      char *grid_upper = g_ascii_strup(g, -1);
      rrclient_database_setting_set("station.callsign", normalized);
      rrclient_database_setting_set("station.gridsquare", grid_upper);
      rrclient_database_setting_set("station.setup.complete", "1");
      rrclient_database_setting_set("modem.my_callsign", strcmp(normalized, "N0CALL") ? normalized : "");
      map_station_reload(&map_view);
      g_free(normalized);
      g_free(grid_upper);
      break;
   }
   gtk_widget_destroy(dlg);
}
void rr_gtk_map_station_setup_prompt(void) {
   station_setup_dialog(TRUE);
}
/* Retention limits apply to the persistent spot/decode database. */
static void map_history_clicked(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!map_view.store.spots) {
      return;
   }
   rr_map_retention_t policy;
   if (!rr_map_retention_get(&map_view.store, &policy)) {
      return;
   }
   extern GtkWidget *main_window;
   GtkWidget *dlg =
      gtk_dialog_new_with_buttons("Spots database settings", GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL,
                                  GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel", GTK_RESPONSE_CANCEL,
                                  "_Compact now", GTK_RESPONSE_APPLY, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *grid = gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_grid_set_row_spacing(GTK_GRID(grid), 9);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
   const char *labels[] = {"Located spots kept (days)", "Raw decodes kept (days)", "Maximum located spots", "Maximum raw decodes",
                            "Recent decodes kept (days)", "Soft database size limit (MiB)"};
   unsigned values[] = {policy.spots_days, policy.raw_days, policy.spots_max_rows, policy.raw_max_rows,
                         policy.observations_days, policy.max_db_mib};
   GtkWidget *spins[6];
   for (unsigned i = 0; i < 6; i++) {
      GtkWidget *label = gtk_label_new(labels[i]);
      gtk_label_set_xalign(GTK_LABEL(label), 0);
      double minimum = i == 5 ? 16 : (i == 2 || i == 3 ? 100 : 1);
      double maximum = i == 5 ? 8192 : (i == 2 || i == 3 ? 500000 : 3650);
      spins[i] = gtk_spin_button_new_with_range(minimum, maximum, i == 2 || i == 3 ? 100 : 1);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[i]), values[i]);
      gtk_grid_attach(GTK_GRID(grid), label, 0, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), spins[i], 1, i, 1, 1);
   }
   GtkWidget *note = gtk_label_new("The separate spots.sqlite3 persists across restarts and upgrades. "
                                   "Size limit is a soft target; SQLite may need VACUUM to reclaim file space. "
                                   "Cleanup never deletes callsign notes or QSOs. Raw logging stays opt-in.");
   gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
   gtk_label_set_xalign(GTK_LABEL(note), 0);
   gtk_grid_attach(GTK_GRID(grid), note, 0, 6, 2, 1);
   gchar *allocated = g_format_size(rr_map_spots_db_bytes(&map_view.store));
   gchar *size_message = g_strdup_printf("SQLite main file allocated: %s (excluding WAL)", allocated);
   GtkWidget *size_label = gtk_label_new(size_message);
   gtk_label_set_xalign(GTK_LABEL(size_label), 0);
   gtk_grid_attach(GTK_GRID(grid), size_label, 0, 7, 2, 1);
   g_free(allocated);
   g_free(size_message);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
   gtk_widget_show_all(dlg);
   gint response;
   while ((response = gtk_dialog_run(GTK_DIALOG(dlg))) == GTK_RESPONSE_APPLY) {
      if (!rr_map_store_compact(&map_view.store)) {
         gtk_label_set_text(GTK_LABEL(size_label), "Database compaction failed (check for other readers).");
      } else {
         gchar *current = g_format_size(rr_map_spots_db_bytes(&map_view.store));
         gchar *display = g_strdup_printf("SQLite main file allocated: %s (excluding WAL)", current);
         gtk_label_set_text(GTK_LABEL(size_label), display);
         g_free(current);
         g_free(display);
      }
   }
   if (response == GTK_RESPONSE_ACCEPT) {
      rr_map_retention_t changed = {0};
      changed.spots_days = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[0]));
      changed.raw_days = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[1]));
      changed.spots_max_rows = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[2]));
      changed.raw_max_rows = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[3]));
      changed.observations_days = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[4]));
      changed.max_db_mib = (unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spins[5]));
      if (rr_map_retention_set(&map_view.store, &changed)) {
         retention_schedule(NULL);
      }
   }
   gtk_widget_destroy(dlg);
}
void rr_gtk_map_station_settings_show(void) {
   station_setup_dialog(FALSE);
}
/* Resolution order: explicit test/operator override, per-user install,
 * machine-wide install. A broken higher-priority file must not mask a valid
 * shared dataset. Each SQLite handle owns its path independently. */
static gboolean open_dataset_file(MapView *v, unsigned i, const char *path) {
   if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
      return FALSE;
   }
   sqlite3 *db = NULL;
   if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
      g_snprintf(v->dataset_issue[i], sizeof(v->dataset_issue[i]), "%um map cannot be opened: %s", i ? 50u : 110u, path);
      if (db) {
         sqlite3_close(db);
      }
      return FALSE;
   }
   sqlite3_enable_load_extension(db, 1);
   char *error = NULL;
   int rc = sqlite3_load_extension(db, "mod_spatialite", NULL, &error);
   sqlite3_enable_load_extension(db, 0);
   if (rc != SQLITE_OK) {
      g_snprintf(v->dataset_issue[i], sizeof(v->dataset_issue[i]), "%um map exists, but SpatiaLite could not load: %.140s", i ? 50u : 110u,
                 error ? error : sqlite3_errmsg(db));
      sqlite3_free(error);
      sqlite3_close(db);
      return FALSE;
   }
   sqlite3_free(error);
   const char *layers[] = {"land", "countries", "places"};
   for (unsigned j = 0; j < G_N_ELEMENTS(layers); j++) {
      char sql[160];
      g_snprintf(sql, sizeof(sql), "SELECT AsBinary(geometry) FROM ne%u_%s LIMIT 1", i ? 50u : 110u, layers[j]);
      sqlite3_stmt *q = NULL;
      rc = sqlite3_prepare_v2(db, sql, -1, &q, NULL);
      if (rc == SQLITE_OK) {
         rc = sqlite3_step(q);
      }
      if (rc != SQLITE_ROW || !q || sqlite3_column_bytes(q, 0) <= 0) {
         g_snprintf(v->dataset_issue[i], sizeof(v->dataset_issue[i]), "%um map has a missing/empty %s layer: %.130s", i ? 50u : 110u, layers[j],
                    rc == SQLITE_ROW ? "invalid geometry" : sqlite3_errmsg(db));
         sqlite3_finalize(q);
         sqlite3_close(db);
         return FALSE;
      }
      sqlite3_finalize(q);
   }
   /* Optional extension: older basemaps remain valid. */
   char tz_sql[192];
   g_snprintf(tz_sql,sizeof(tz_sql),
      "SELECT AsBinary(geometry),zone FROM ne%u_timezones WHERE zone IS NOT NULL LIMIT 1",
      i?50u:110u);
   sqlite3_stmt *tz=NULL;
   gboolean tz_ok=sqlite3_prepare_v2(db,tz_sql,-1,&tz,NULL)==SQLITE_OK &&
      sqlite3_step(tz)==SQLITE_ROW && sqlite3_column_bytes(tz,0)>0;
   sqlite3_finalize(tz);
   tz=NULL;
   v->timezone_data[i]=tz_ok &&
      sqlite3_prepare_v2(db,"SELECT zone,lon FROM rr_timezone_labels LIMIT 1",-1,&tz,NULL)==SQLITE_OK &&
      sqlite3_step(tz)==SQLITE_ROW;
   sqlite3_finalize(tz);
   v->data[i] = db;
   map_basemap_probe_indexes(v,i);
   v->dataset_issue[i][0] = 0;
   return TRUE;
}
static void open_dataset(MapView *v, unsigned i) {
   g_clear_pointer(&v->country_labels[i],g_array_unref);
   v->basemap_spatial_indexes[i]=0;
   v->timezone_data[i]=FALSE;
   v->dataset_issue[i][0] = 0;
   if (v->data[i]) {
      sqlite3_close(v->data[i]);
      v->data[i] = NULL;
   }
   const char *override = g_getenv("RR_MAPDATA_DIR");
   char *user_dir = g_build_filename(g_get_user_data_dir(), "rustyrig", "maps", NULL);
   const char *locations[] = {override, "/usr/share/rustyrig/maps", user_dir};
   gboolean found = FALSE;
   for (unsigned j = 0; j < G_N_ELEMENTS(locations); j++) {
      if (!locations[j] || !*locations[j]) {
         continue;
      }
      char *path = g_strdup_printf("%s/%um.sqlite3", locations[j], i ? 50u : 110u);
      if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
         found = TRUE;
      }
      if (open_dataset_file(v, i, path)) {
         g_message("map: using %um Natural Earth database: %s", i ? 50u : 110u, path);
         g_free(path);
         break;
      }
      g_free(path);
   }
   if (!v->data[i]) {
      if (!v->dataset_issue[i][0]) {
         g_snprintf(v->dataset_issue[i], sizeof(v->dataset_issue[i]), "%um Natural Earth map not installed (checked user and system maps)", i ? 50u : 110u);
      }
      g_message("map: %s%s", v->dataset_issue[i], found ? "; try Repair maps" : "; use Install maps");
   }
   g_free(user_dir);
}
static void map_dataset_status_refresh(MapView *v) {
   if (!v->dataset_notice || !v->dataset_label) {
      return;
   }
   if (v->dataset_progress[0]) {
      gtk_label_set_text(GTK_LABEL(v->dataset_label), v->dataset_progress);
      gtk_widget_show_all(v->dataset_notice);
      return;
   }
   if (v->data[0] && v->data[1]) {
      gtk_widget_hide(v->dataset_notice);
      return;
   }
   char *message = g_strdup_printf("%s\n%s\n%s",
                                   !v->data[0] && !v->data[1] ? "No offline basemap: only the Maidenhead grid and decoder spots are available."
                                                              : "Partial offline map: one optional Natural Earth scale is unavailable.",
                                   v->data[0] ? "110m basemap: ready" : v->dataset_issue[0], v->data[1] ? "50m detail: ready" : v->dataset_issue[1]);
   gtk_label_set_text(GTK_LABEL(v->dataset_label), message);
   gtk_widget_show_all(v->dataset_notice);
   g_free(message);
}
static void map_layers_rebuild(MapView *v);
static void map_dataset_recheck(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   MapView *v = &map_view;
   v->dataset_progress[0] = 0;
   for (unsigned i = 0; i < 2; i++) {
      if (v->data[i]) {
         sqlite3_close(v->data[i]);
         v->data[i] = NULL;
      }
      open_dataset(v, i);
   }
   map_dataset_status_refresh(v);
   map_layers_rebuild(v);
   if (v->canvas) {
      gtk_widget_queue_draw(v->canvas);
   }
}
/* Never run a privileged helper as the unprivileged client process.
 * pkexec invokes only the fixed, packaged mapdata-fetch path, not a shell.
 * Per-user installs use XDG_DATA_HOME and need no credentials. */
static void map_dataset_install_launch(gboolean system);
static void map_dataset_install_complete(GObject *object, GAsyncResult *result, gpointer user_data) {
   gboolean system = GPOINTER_TO_INT(user_data);
   GSubprocess *process = G_SUBPROCESS(object);
   char *output = NULL, *errors = NULL;
   GError *error = NULL;
   gboolean communicated = g_subprocess_communicate_utf8_finish(process, result, &output, &errors, &error);
   gboolean ok = communicated && g_subprocess_get_successful(process);
   MapView *v = &map_view;
   v->dataset_installing = FALSE;
   if (ok) {
      g_strlcpy(v->dataset_progress, system ? "System map download complete; rechecking datasets…" : "User map download complete; rechecking datasets…",
                sizeof(v->dataset_progress));
      for (unsigned i = 0; i < 2; i++) {
         open_dataset(v, i);
      }
      if (v->data[0] && v->data[1]) {
         g_strlcpy(v->dataset_progress, system ? "System maps installed successfully." : "Personal maps installed successfully.", sizeof(v->dataset_progress));
      } else {
         g_strlcpy(v->dataset_progress, "Download finished, but some map layers failed validation. Check the client log.", sizeof(v->dataset_progress));
      }
      map_dataset_status_refresh(v);
      map_layers_rebuild(v);
      if (v->canvas) {
         gtk_widget_queue_draw(v->canvas);
      }
   } else {
      g_warning("map: %s install failed: %s%s%s", system ? "system" : "user", error ? error->message : "helper exited unsuccessfully", errors ? " — " : "",
                errors ? errors : "");
      g_snprintf(v->dataset_progress, sizeof(v->dataset_progress), "%s map install failed: %.175s", system ? "System" : "Personal",
                 error               ? error->message
                 : errors && *errors ? errors
                                     : "download or import failed");
      map_dataset_status_refresh(v);
      if (system && v->page) {
         extern GtkWidget *main_window;
         GtkWidget *prompt =
            gtk_message_dialog_new(GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                   "System map installation was not completed. Install a personal copy "
                                   "in your home directory instead? (No administrator privileges required.)");
         gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(prompt), "%s",
                                                  errors && *errors ? errors
                                                  : error           ? error->message
                                                                    : "Authorization was declined or unavailable.");
         gboolean fallback = gtk_dialog_run(GTK_DIALOG(prompt)) == GTK_RESPONSE_YES;
         gtk_widget_destroy(prompt);
         if (fallback) {
            map_dataset_install_launch(FALSE);
         }
      }
   }
   g_clear_error(&error);
   g_free(output);
   g_free(errors);
}
static void map_dataset_install_launch(gboolean system) {
   MapView *v = &map_view;
   if (v->dataset_installing) {
      return;
   }
   const char *helper = "/usr/lib/rustyrig/mapdata-fetch";
   if (!g_file_test(helper, G_FILE_TEST_IS_EXECUTABLE)) {
      g_strlcpy(v->dataset_progress, "The map downloader is not installed. Install/reinstall rustyrig-common.", sizeof(v->dataset_progress));
      map_dataset_status_refresh(v);
      return;
   }
   gchar *user_dir = NULL;
   if (system && !g_find_program_in_path("pkexec")) {
      g_strlcpy(v->dataset_progress,
                "Graphical system authorization (pkexec) is unavailable. "
                "Choose Personal install or install system maps from a terminal.",
                sizeof(v->dataset_progress));
      map_dataset_status_refresh(v);
      return;
   }
   GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
   if (!system) {
      user_dir = g_build_filename(g_get_user_data_dir(), "rustyrig", "maps", NULL);
      g_subprocess_launcher_setenv(launcher, "RR_MAPDATA_DIR", user_dir, TRUE);
   }
   const char *system_argv[] = {"pkexec", helper, "--force", "110", "50", NULL};
   const char *user_argv[] = {helper, "--force", "110", "50", NULL};
   GError *error = NULL;
   GSubprocess *process = g_subprocess_launcher_spawnv(launcher, system ? system_argv : user_argv, &error);
   g_object_unref(launcher);
   g_free(user_dir);
   if (!process) {
      g_snprintf(v->dataset_progress, sizeof(v->dataset_progress), "Could not start %s map installer: %.170s", system ? "system" : "personal",
                 error ? error->message : "unknown error");
      g_warning("map: %s", v->dataset_progress);
      map_dataset_status_refresh(v);
      g_clear_error(&error);
      return;
   }
   v->dataset_installing = TRUE;
   g_strlcpy(v->dataset_progress,
             system ? "Installing shared Natural Earth maps (authorization may be requested)…" : "Installing Natural Earth maps into your home directory…",
             sizeof(v->dataset_progress));
   map_dataset_status_refresh(v);
   g_subprocess_communicate_utf8_async(process, NULL, NULL, map_dataset_install_complete, GINT_TO_POINTER(system));
   g_object_unref(process);
}
static void map_dataset_install_clicked(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   MapView *v = &map_view;
   if (v->dataset_installing) {
      return;
   }
   extern GtkWidget *main_window;
   GtkWidget *dialog = gtk_message_dialog_new(GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                              GTK_BUTTONS_NONE, "Download Natural Earth map data?");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "Install both offline map scales (110m and 50m). A system install "
                                                                        "uses PolicyKit authorization; a personal install writes to your home directory.");
   gtk_dialog_add_button(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL);
   gtk_dialog_add_button(GTK_DIALOG(dialog), "_Personal install", GTK_RESPONSE_NO);
   gtk_dialog_add_button(GTK_DIALOG(dialog), "_System install", GTK_RESPONSE_YES);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_YES);
   gint answer = gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
   if (answer == GTK_RESPONSE_YES && !g_find_program_in_path("pkexec")) {
      GtkWidget *fallback =
         gtk_message_dialog_new(GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                "Graphical administrator authorization is unavailable. "
                                "Install maps under your user account instead?");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(fallback), "This requires no root access, sudo membership or system configuration.");
      answer = gtk_dialog_run(GTK_DIALOG(fallback)) == GTK_RESPONSE_YES ? GTK_RESPONSE_NO : GTK_RESPONSE_CANCEL;
      gtk_widget_destroy(fallback);
   }
   if (answer == GTK_RESPONSE_YES || answer == GTK_RESPONSE_NO) {
      map_dataset_install_launch(answer == GTK_RESPONSE_YES);
   }
}
static void map_dataset_help(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   extern GtkWidget *main_window;
   GtkWidget *dialog =
      gtk_dialog_new_with_buttons("Install or repair offline maps", GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL,
                                  GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, "_Copy commands", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *body = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *instructions = gtk_label_new("Natural Earth map data is optional and downloaded by the administrator, "
                                           "not by rrclient. Run ONE of these in a terminal:\n\n"
                                           "sudo dpkg-reconfigure rustyrig-common\n\n"
                                           "Or install both scales directly:\n"
                                           "sudo /usr/lib/rustyrig/mapdata-fetch 110 50\n\n"
                                           "If a dataset is incomplete, repair it with:\n"
                                           "sudo /usr/lib/rustyrig/mapdata-fetch --force 110 50\n\n"
                                           "If SpatiaLite is missing, install libsqlite3-mod-spatialite. "
                                           "Then click Recheck map data here; restarting RustyRig is unnecessary.");
   gtk_label_set_line_wrap(GTK_LABEL(instructions), TRUE);
   gtk_label_set_xalign(GTK_LABEL(instructions), 0);
   gtk_widget_set_margin_start(instructions, 12);
   gtk_widget_set_margin_end(instructions, 12);
   gtk_widget_set_margin_top(instructions, 10);
   gtk_widget_set_margin_bottom(instructions, 10);
   gtk_box_pack_start(GTK_BOX(body), instructions, TRUE, TRUE, 0);
   gtk_widget_show_all(dialog);
   if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
      GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
      gtk_clipboard_set_text(clipboard, "sudo /usr/lib/rustyrig/mapdata-fetch 110 50", -1);
      gtk_clipboard_store(clipboard);
   }
   gtk_widget_destroy(dialog);
}

/* Persistent per-client visual stack: row order is back-to-front. */
static void map_layers_save(MapView *v) {
   GString *str=g_string_new(NULL);
   for (unsigned i=0;i<MAP_LAYER_COUNT;i++) {
      const unsigned id=v->layer_order[i];
      g_string_append_printf(str,"%u,%u,%u;",id,v->layer_visible[id]?1u:0u,
                             v->layer_opacity[id]);
   }
   (void)rrclient_database_setting_set(MAP_LAYERS_KEY,str->str);
   g_string_free(str,TRUE);
   /* Stable identifiers rather than row order so reordering preserves cadence. */
   GString *refresh=g_string_new(NULL);
   for(guint id=0;id<MAP_LAYER_COUNT;id++)
      g_string_append_printf(refresh,"%u:%u;",id,v->layer_refresh_min[id]);
   (void)rrclient_database_setting_set(MAP_LAYERS_REFRESH_KEY,refresh->str);
   g_string_free(refresh,TRUE);
}
static void map_layers_load(MapView *v) {
   for(unsigned i=0;i<MAP_LAYER_COUNT;i++) {
      v->layer_order[i]=i;
      v->layer_visible[i]=i!=MAP_AURORA && i!=MAP_SOLAR_SUBPOINT &&
          i!=MAP_ANTISOLAR_POINT && i!=MAP_LATITUDE_LINES &&
          i!=MAP_SOLAR_HOUR_LINES && i!=MAP_TIMEZONES &&
          i!=MAP_NEXRAD && i!=MAP_GOES_IR && i!=MAP_GLOBAL_IR && i!=MAP_USGS_QUAKES &&
         !map_eonet_layer(i) &&
         i!=MAP_SEA_TEMP_GRADIENT && i!=MAP_SEA_TEMP_POINTS &&
         i!=MAP_LAND_TEMP && i!=MAP_WEATHER_ICONS &&
         i!=MAP_ANTIPODE && i!=MAP_POTA && map_layer_ready(i);
      v->layer_opacity[i]=100;
      v->layer_refresh_min[i]=map_layer_refresh_default(i);
   }
   v->layer_opacity[MAP_GRID]=80;
   v->layer_opacity[MAP_GRAYLINE]=65;
   v->layer_opacity[MAP_PLACE_LABELS]=100;
   v->layer_opacity[MAP_AURORA]=75;
   v->layer_opacity[MAP_NEXRAD]=70;
   v->layer_opacity[MAP_GOES_IR]=50;
   v->layer_opacity[MAP_GLOBAL_IR]=40;
   v->layer_opacity[MAP_SEA_TEMP_GRADIENT]=60;
   v->layer_opacity[MAP_SEA_TEMP_POINTS]=100;
   v->layer_opacity[MAP_LAND_TEMP]=65;
   v->layer_opacity[MAP_WEATHER_ICONS]=90;
   v->layer_opacity[MAP_USGS_QUAKES]=85;
   v->layer_opacity[MAP_SOLAR_SUBPOINT]=100;
   v->layer_opacity[MAP_ANTISOLAR_POINT]=90;
   v->layer_opacity[MAP_LATITUDE_LINES]=65;
   v->layer_opacity[MAP_SOLAR_HOUR_LINES]=55;
   v->layer_opacity[MAP_TIMEZONES]=80;
   v->layer_opacity[MAP_LOCAL_PATHS]=75;
   v->layer_opacity[MAP_WSPR]=85;
   v->layer_opacity[MAP_LOCAL_FT_PATHS]=85;
   v->layer_opacity[MAP_DISTANCE_RINGS]=70;
   v->layer_visible[MAP_SAVED]=v->saved_markers;
   gboolean place_order_preference=FALSE;
   gboolean custom_layer_order=FALSE;
   gchar *saved=rrclient_database_setting_get(MAP_LAYERS_KEY);
   if(saved) {
      gchar **parts=g_strsplit(saved,";",MAP_LAYER_COUNT+2);
      gboolean seen[MAP_LAYER_COUNT]={0},valid=TRUE;
      unsigned order[MAP_LAYER_COUNT],vis[MAP_LAYER_COUNT],opacity[MAP_LAYER_COUNT];
      guint count=0;
      for(;count<MAP_LAYER_COUNT && parts[count] && *parts[count];count++) {
         unsigned id,visible,alpha; char end;
         if(sscanf(parts[count],"%u,%u,%u%c",&id,&visible,&alpha,&end)!=3 ||
            id>=MAP_LAYER_COUNT || visible>1 || alpha>100 || seen[id]) {
            valid=FALSE;break;
         }
         seen[id]=TRUE;order[count]=id;vis[id]=visible;opacity[id]=alpha;
         if(id==MAP_PLACE_LABELS)place_order_preference=TRUE;
      }
      /* Preserve settings from the former nine-layer format, appending
       * new overlays after the user's existing order instead of resetting it. */
      if(valid && count>0 && (!parts[count] || !*parts[count])) {
         custom_layer_order=TRUE;
         for(guint id=0;id<MAP_LAYER_COUNT;id++) {
            if(seen[id])continue;
            /* Newly introduced temperature fields go behind decoder/SDR
             * markers even for existing saved stacks. Preserve every
             * operator-defined relative order among older layers. */
            if(map_eonet_layer(id) ||
               id==MAP_SEA_TEMP_GRADIENT || id==MAP_SEA_TEMP_POINTS ||
               id==MAP_LAND_TEMP || id==MAP_WEATHER_ICONS ||
               id==MAP_METAR_WIND || id==MAP_METAR_TEMP_LABELS) {
               guint where=0;
               while(where<count && order[where]!=MAP_APRS_TRAILS)where++;
               if(where<count) {
                  memmove(&order[where+1],&order[where],
                          (count-where)*sizeof(order[0]));
                  order[where]=id;
                  count++;
                  continue;
               }
            }
            order[count++]=id;
         }
         /* An older combined-EONET preference covered every category.
          * Expand that one checkbox on upgrade; all newly created
          * installations still default each NASA category to off. */
         if(seen[MAP_EONET] && vis[MAP_EONET]) {
            gboolean old_format=TRUE;
            for(guint id=MAP_EONET_FIRES;id<=MAP_EONET_LANDSLIDES;id++)
               if(seen[id])old_format=FALSE;
            if(old_format) {
               for(guint id=MAP_EONET_FIRES;id<=MAP_EONET_LANDSLIDES;id++)
                  v->layer_visible[id]=TRUE;
            }
         }
         for(unsigned i=0;i<MAP_LAYER_COUNT;i++) {
            guint id=order[i];
            v->layer_order[i]=id;
            if(seen[id]) {
               v->layer_visible[id]=vis[id] && map_layer_ready(id);
               v->layer_opacity[id]=opacity[id];
            }
         }
      }
      g_strfreev(parts);
      g_free(saved);
   }
   /* Hidden is a sidebar grouping independent of the rendering stack.
    * Hidden layers always start disabled, including after client restart. */
   gchar *hidden=rrclient_database_setting_get("map.layers.sidebar.hidden");
   if(hidden) {
      gchar **parts=g_strsplit(hidden,",",-1);
      for(guint i=0;parts[i];i++) {
         char *end=NULL;
         guint64 id=g_ascii_strtoull(parts[i],&end,10);
         if(end!=parts[i] && !*end && id<MAP_LAYER_COUNT) {
            v->layer_hidden[id]=TRUE;
            v->layer_visible[id]=FALSE;
         }
      }
      g_strfreev(parts);
      g_free(hidden);
   }
   /* On first use, radar/satellite/weather fields are a background:
    * render them before APRS, decoder, SDR and saved-marker overlays.
    * Preserve operator-customized z-order exactly as stored. */
   if(!custom_layer_order) {
      guint layer_ids[MAP_LAYER_COUNT];
      guint n=0;
      const guint backgrounds[]={MAP_NWS_ALERTS,MAP_METAR_OBS,
                                  MAP_EONET,MAP_EONET_FIRES,MAP_EONET_VOLCANOES,
                                  MAP_EONET_STORMS,MAP_EONET_FLOODS,
                                  MAP_EONET_LANDSLIDES,
                                  MAP_NEXRAD,MAP_GOES_IR,MAP_GLOBAL_IR,
                                  MAP_SEA_TEMP_GRADIENT,MAP_LAND_TEMP,MAP_WEATHER_ICONS,
                                  MAP_METAR_WIND,MAP_METAR_TEMP_LABELS};
      for(guint i=0;i<MAP_LAYER_COUNT;i++) {
         const guint id=v->layer_order[i];
         if(id==MAP_APRS_TRAILS) {
            for(guint j=0;j<G_N_ELEMENTS(backgrounds);j++)
               layer_ids[n++]=backgrounds[j];
         }
         gboolean is_weather=FALSE;
         for(guint j=0;j<G_N_ELEMENTS(backgrounds);j++)
            if(id==backgrounds[j])is_weather=TRUE;
         if(!is_weather)layer_ids[n++]=id;
      }
      if(n==MAP_LAYER_COUNT)
         memcpy(v->layer_order,layer_ids,sizeof(layer_ids));
   }
   /* By default, map names are painted above all weather and RF overlays.
    * Once an operator has saved a place-label position, honor their choice. */
   if(!place_order_preference) {
      guint position=0;
      while(position<MAP_LAYER_COUNT && v->layer_order[position]!=MAP_PLACE_LABELS)
         position++;
      if(position<MAP_LAYER_COUNT) {
         for(guint k=position;k+1<MAP_LAYER_COUNT;k++)
            v->layer_order[k]=v->layer_order[k+1];
         v->layer_order[MAP_LAYER_COUNT-1]=MAP_PLACE_LABELS;
      }
   }
   gchar *refresh=rrclient_database_setting_get(MAP_LAYERS_REFRESH_KEY);
   if(refresh) {
      gchar **rows=g_strsplit(refresh,";",MAP_LAYER_COUNT+1);
      for(guint i=0;rows[i];i++) {
         guint id=0,mins=0;char extra=0;
         if(sscanf(rows[i],"%u:%u%c",&id,&mins,&extra)==2 &&
            id<MAP_LAYER_COUNT && map_layer_refresh_floor(id) &&
            mins>=map_layer_refresh_floor(id) && mins<=MAP_AURORA_MAX_REFRESH)
            v->layer_refresh_min[id]=mins;
      }
      g_strfreev(rows);g_free(refresh);
   } else {
      refresh=rrclient_database_setting_get(MAP_LAYERS_REFRESH_LEGACY_KEY);
      if(refresh) {
         char *end=NULL;errno=0;
         unsigned long mins=strtoul(refresh,&end,10);
         if(!errno && end!=refresh && !*end &&
            mins>=MAP_AURORA_MIN_REFRESH && mins<=MAP_AURORA_MAX_REFRESH)
            v->layer_refresh_min[MAP_AURORA]=(guint)mins;
         g_free(refresh);
      }
   }
   /* Never retain an enabled credential-gated layer after a key is removed,
    * including when restoring previously saved settings. */
   for(guint id=0;id<MAP_LAYER_COUNT;id++)
      if(map_layer_api_credential(id) && !map_layer_has_key(id))
         v->layer_visible[id]=FALSE;
   v->enabled[0]=v->layer_visible[MAP_LAND110];
   v->enabled[1]=v->layer_visible[MAP_LAND50];
   v->grid=v->layer_visible[MAP_GRID];
   v->saved_markers=v->layer_visible[MAP_SAVED];
   v->aprs_positions=v->layer_visible[MAP_APRS];
   v->aprs_trails=v->layer_visible[MAP_APRS_TRAILS];
   v->modem_decodes=v->layer_visible[MAP_DECODES];
   v->sdr_receivers=v->layer_visible[MAP_SDR];
}
static void map_layers_apply(MapView *v) {
   v->enabled[0]=v->layer_visible[MAP_LAND110];
   v->enabled[1]=v->layer_visible[MAP_LAND50];
   v->grid=v->layer_visible[MAP_GRID];
   v->saved_markers=v->layer_visible[MAP_SAVED];
   v->aprs_positions=v->layer_visible[MAP_APRS];
   v->aprs_trails=v->layer_visible[MAP_APRS_TRAILS];
   v->modem_decodes=v->layer_visible[MAP_DECODES];
   v->sdr_receivers=v->layer_visible[MAP_SDR];
   (void)rrclient_database_setting_set(MAP_SAVED_MARKERS_LAYER_KEY,
                                       v->saved_markers?"1":"0");
   map_layers_save(v);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
   map_timezone_fetch(v);
}
static void map_layers_rebuild(MapView *v);
static void map_layer_visible_changed(GtkToggleButton *button,gpointer user) {
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT)return;
   gboolean previous=map_view.layer_visible[id];
   const gboolean allow=map_layer_ready(id) && map_layer_has_key(id) &&
      (id!=MAP_WUNDERGROUND || map_wu_has_station());
   map_view.layer_visible[id]=allow && gtk_toggle_button_get_active(button);
   if(id==MAP_TIMEZONES && !previous && map_view.layer_visible[id])
      map_view.timezone_attempt=0;
   if(!allow && gtk_toggle_button_get_active(button))
      gtk_toggle_button_set_active(button,FALSE);
   map_layers_apply(&map_view);
   if(id==MAP_AURORA && !previous && map_view.layer_visible[id])
      (void)map_aurora_refresh(NULL);
   if(id==MAP_DRAP && !previous && map_view.layer_visible[id])
      (void)map_drap_refresh(NULL);
   if(id==MAP_NWS_ALERTS && !previous && map_view.layer_visible[id])
      (void)map_alerts_refresh(NULL);
   if((id==MAP_METAR_OBS || id==MAP_LAND_TEMP || id==MAP_WEATHER_ICONS ||
       id==MAP_METAR_WIND || id==MAP_METAR_TEMP_LABELS) &&
      !previous && map_view.layer_visible[id])
      (void)map_metar_refresh(NULL);
   if((id==MAP_NEXRAD || id==MAP_GOES_IR || id==MAP_GLOBAL_IR ||
       id==MAP_SEA_TEMP_GRADIENT || id==MAP_LAND_TEMP) && !previous && map_view.layer_visible[id])
      (void)map_wms_refresh(NULL);
   if(id==MAP_SEA_TEMP_POINTS && !previous && map_view.layer_visible[id])
      (void)map_sea_points_refresh(NULL);
   if(id==MAP_USGS_QUAKES && !previous && map_view.layer_visible[id])
      (void)map_quakes_refresh(NULL);
   if(map_eonet_layer(id) && !previous && map_view.layer_visible[id])
      (void)map_eonet_refresh(NULL);
   if(id==MAP_POTA && !previous && map_view.layer_visible[id])
      (void)map_pota_refresh(NULL);
   if((id==MAP_IONO_MUF_MARKERS || id==MAP_IONO_FOF2_MARKERS ||
       id==MAP_IONO_MUF_COVERAGE || id==MAP_IONO_FOF2_COVERAGE) &&
      !previous && map_view.layer_visible[id])
      (void)map_iono_refresh(NULL);
   if((id==MAP_IONO_MUF_MODEL || id==MAP_IONO_FOF2_MODEL) &&
      !previous && map_view.layer_visible[id])
      (void)map_iono_model_refresh(NULL);
   if(id==MAP_PSKREPORTER && !previous && map_view.layer_visible[id])
      (void)map_psk_refresh(NULL);
   if(id==MAP_SATELLITES && !previous && map_view.layer_visible[id]) {
      (void)map_satnogs_refresh(NULL);
      (void)map_amsat_refresh(NULL);
      (void)map_tle_refresh(NULL);
      (void)map_iss_refresh(NULL);
   }
}
static void map_layer_refresh_changed(GtkSpinButton *spin,gpointer user) {
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT || !map_layer_refresh_floor(id))return;
   map_view.layer_refresh_min[id]=(guint)CLAMP(
      gtk_spin_button_get_value_as_int(spin),
      (int)map_layer_refresh_floor(id),(int)MAP_AURORA_MAX_REFRESH);
   map_layers_save(&map_view);
}
static void map_layer_opacity_changed(GtkRange *scale,gpointer user) {
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT)return;
   map_view.layer_opacity[id]=(guint)CLAMP(lround(gtk_range_get_value(scale)),0,100);
   map_layers_apply(&map_view);
}
/* The wheel is navigation within the Layers sidebar, never a value edit.
 * GTK3 ranges/spin buttons otherwise intercept the event and change values
 * merely because the pointer happened to cross a control while scrolling.
 * Forward the event to the shared sidebar scroller and consume it here. */
static gboolean map_layers_window_scroll(GtkWidget *window,
   GdkEventScroll *event,gpointer user);
static gboolean map_layer_control_scroll(GtkWidget *widget,
   GdkEventScroll *event,gpointer unused) {
   (void)unused;
   return map_layers_window_scroll(widget,event,&map_view);
}
/* Empty panel area is not a scroll dead zone: redirect unhandled wheel
 * events to the Layers list. Native scroll handling on the list and
 * numeric controls runs before this window-level fallback. */
/* Non-invasive hover summary for decoded and live receiver markers.
 * This is deliberately read-only: context menus still own commands and
 * detailed editing. Do not execute lookups or network requests on motion. */
static gboolean map_scale_tooltip(GtkWidget *widget,gint px,gint py,
                                  gboolean keyboard,GtkTooltip *tip,
                                  gpointer unused) {
   (void)unused;
   if(keyboard)return FALSE;
   int part=-1;
   if(!map_scale_control_hit(&map_view,gtk_widget_get_allocated_width(widget),
      gtk_widget_get_allocated_height(widget),px,py,&part))return FALSE;
   gtk_tooltip_set_text(tip,part==0?"Zoom out":
      part==1?"Zoom in":"Locate selected / active receiver");
   return TRUE;
}
/* Point-marker hit testing shared by hover and Details for orbital,
 * solar and antipodal builtins. These are rendered geographic points; do
 * not confuse an image overlay or a coverage curve with a marker. */
typedef struct {
   char name[160],note[160];
   double lat,lon;
} MapReferenceHit;
static gboolean map_reference_hit(GtkWidget *canvas,double px,double py,
                                  MapReferenceHit *hit) {
   MapView *v=&map_view;
   const int w=gtk_widget_get_allocated_width(canvas);
   const int h=gtk_widget_get_allocated_height(canvas);
   if(w<=0 || h<=0)return FALSE;
   const double period=w*v->zoom;
   double nearest=14.*14.;
   gboolean found=FALSE;
#define MAP_TRY_REFERENCE(LAT,LON,NAME,NOTE) do { \
   double _lat=(LAT),_lon=(LON),_x=0.,_y=0.; \
   project(v,_lon,_lat,w,h,&_x,&_y); \
   double _dx=period>0.?remainder(_x-px,period):_x-px; \
   double _d=_dx*_dx+(_y-py)*(_y-py); \
   if(_d<nearest){nearest=_d;found=TRUE;hit->lat=_lat;hit->lon=_lon; \
      g_strlcpy(hit->name,(NAME),sizeof(hit->name)); \
      g_strlcpy(hit->note,(NOTE),sizeof(hit->note));} \
} while(0)
   if((v->layer_visible[MAP_SOLAR_SUBPOINT] && v->layer_opacity[MAP_SOLAR_SUBPOINT]) ||
      (v->layer_visible[MAP_ANTISOLAR_POINT] && v->layer_opacity[MAP_ANTISOLAR_POINT])) {
      double lat,lon;
      map_solar_subpoint(time(NULL),&lat,&lon);
      if(v->layer_visible[MAP_SOLAR_SUBPOINT] && v->layer_opacity[MAP_SOLAR_SUBPOINT])
         MAP_TRY_REFERENCE(lat,lon,"Solar noon","Subsolar point");
      if(v->layer_visible[MAP_ANTISOLAR_POINT] && v->layer_opacity[MAP_ANTISOLAR_POINT])
         MAP_TRY_REFERENCE(-lat,remainder(lon+180.,360.),
                           "Solar midnight","Antisolar point");
   }
   if(v->layer_visible[MAP_ANTIPODE] && v->layer_opacity[MAP_ANTIPODE] && v->station_valid)
      MAP_TRY_REFERENCE(-v->station_lat,remainder(v->station_lon+180.,360.),
                         "Station antipode","Opposite the configured station");
   if(v->layer_visible[MAP_SATELLITES] && v->layer_opacity[MAP_SATELLITES]) {
      const double now=(double)time(NULL);
      const MapOmmElement *selected=map_sgp4_find(v,v->satellite_selected);
      gboolean selected_ok=FALSE;
      double lat=0.,lon=0.,alt=0.;
      if(selected)selected_ok=map_sgp4_position(selected,now,&lat,&lon,&alt);
      if(selected_ok) {
         char note[160];
         g_snprintf(note,sizeof(note),"NORAD %" G_GUINT64_FORMAT " · altitude %.0f km (ground-track distance)",
                    selected->norad_id,alt);
         MAP_TRY_REFERENCE(lat,lon,selected->name,note);
         double observer_lat=0.,observer_lon=0.;
         const gboolean have_observer=!v->satellite_above_horizon ||
            map_follow_position(v,&observer_lat,&observer_lon);
         if(have_observer)for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
            GArray *catalog=v->omm_elements[group];
            if(!catalog)continue;
            for(guint i=0;i<catalog->len;i++) {
               const MapOmmElement *sat=&g_array_index(catalog,MapOmmElement,i);
               if(sat->norad_id==v->satellite_selected ||
                  !map_sat_visible_has(v,sat->norad_id) ||
                  !map_sgp4_position(sat,now,&lat,&lon,&alt))continue;
               if(v->satellite_above_horizon) {
                  sgp4_look_angles_t look={0};
                  if(!map_sgp4_look(sat,now,observer_lat,observer_lon,&look) ||
                     sgp4_rad_to_deg(look.elevation_rad)<v->satellite_min_elevation)
                     continue;
               }
               char note[160];
               g_snprintf(note,sizeof(note),"NORAD %" G_GUINT64_FORMAT " · altitude %.0f km (ground-track distance)",
                          sat->norad_id,alt);
               MAP_TRY_REFERENCE(lat,lon,sat->name,note);
            }
         }
      } else if(v->satellite_selected==25544 &&
                v->iss_updated && (gint64)time(NULL)-v->iss_updated<=180) {
         MAP_TRY_REFERENCE(v->iss_lat,v->iss_lon,"ISS",
                           "Live ISS ground position (not slant range)");
      }
   }
#undef MAP_TRY_REFERENCE
   return found;
}
static gboolean map_reference_marker_tooltip(GtkWidget *widget,gint px,gint py,
                                            gboolean keyboard,GtkTooltip *tip,
                                            gpointer unused) {
   (void)unused;
   if(keyboard)return FALSE;
   MapReferenceHit hit={0};
   if(!map_reference_hit(widget,px,py,&hit))return FALSE;
   gchar *summary=g_strdup_printf("%s\n%s\n%.5f°, %.5f°",
                                hit.name,hit.note,hit.lat,hit.lon);
   gchar *details=map_marker_details_with_receiver(&map_view,summary,
                                                    hit.lat,hit.lon,NULL);
   gtk_tooltip_set_text(tip,details);
   g_free(details);g_free(summary);
   return TRUE;
}
/* Live graph/rig receiver markers may have no SDR-directory row, so
 * provide Details directly from the same source snapshot as the hover. */
static gboolean map_listening_marker_context(GtkWidget *widget,
                                              GdkEventButton *event,
                                              gpointer unused) {
   (void)unused;
   if(event->button!=GDK_BUTTON_SECONDARY ||
      event->type!=GDK_BUTTON_PRESS)return FALSE;
   MapView *v=&map_view;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   if(w<=0 || h<=0)return FALSE;
   MapListeningSource sources[32]={0};
   guint count=map_listening_sources(v,gtk_audio_routing_snapshot_view(),
                                    sources,G_N_ELEMENTS(sources));
   const double period=w*v->zoom;
   const MapListeningSource *nearest_source=NULL;
   double nearest=14.*14.;
   for(guint i=0;i<count;i++) {
      double x,y;
      project(v,sources[i].lon,sources[i].lat,w,h,&x,&y);
      const double dx=period>0.?remainder(x-event->x,period):x-event->x;
      const double d=dx*dx+(y-event->y)*(y-event->y);
      if(d<nearest){nearest=d;nearest_source=&sources[i];}
   }
   if(!nearest_source)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *summary=g_strdup_printf("%s (active receiver)\n%s%s%s\n%.5f°, %.5f°",
         nearest_source->name,nearest_source->profile,
         nearest_source->room[0]?" / ":"",nearest_source->room,
         nearest_source->lat,nearest_source->lon);
   map_marker_details_menu_add(menu,summary,nearest_source->lat,
                               nearest_source->lon,NULL);
   g_free(summary);
   g_signal_connect_swapped(menu,"selection-done",
                            G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static gboolean map_reference_marker_context(GtkWidget *widget,
                                             GdkEventButton *event,
                                             gpointer unused) {
   (void)unused;
   if(event->button!=GDK_BUTTON_SECONDARY || event->type!=GDK_BUTTON_PRESS)
      return FALSE;
   MapReferenceHit hit={0};
   if(!map_reference_hit(widget,event->x,event->y,&hit))return FALSE;
   GtkWidget *menu=gtk_menu_new();
   gchar *summary=g_strdup_printf("%s\n%s\n%.5f°, %.5f°",
                                 hit.name,hit.note,hit.lat,hit.lon);
   map_marker_details_menu_add(menu,summary,hit.lat,hit.lon,NULL);
   g_free(summary);
   g_signal_connect_swapped(menu,"selection-done",
                            G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static gboolean map_eonet_marker_tooltip(GtkWidget *widget,gint px,gint py,
                                          gboolean keyboard,GtkTooltip *tip,
                                          gpointer unused) {
   (void)unused;
   MapView *v=&map_view;
   if(keyboard || !map_eonet_any_visible(v->layer_visible) || !v->eonet_points ||
      (gint64)time(NULL)-v->eonet_updated>=172800)return FALSE;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   const double period=w*v->zoom;
   const MapEonetPoint *found=NULL;
   double nearest=15.*15.;
   for(guint i=0;i<v->eonet_points->len;i++) {
      const MapEonetPoint *p=&g_array_index(v->eonet_points,MapEonetPoint,i);
      if(!v->layer_visible[map_eonet_category_layer(p->category)])continue;
      double x,y;
      project(v,p->lon,p->lat,w,h,&x,&y);
      const double dx=period>0.?remainder(x-px,period):x-px;
      const double d=dx*dx+(y-py)*(y-py);
      if(d<nearest){nearest=d;found=p;}
   }
   if(!found)return FALSE;
   gchar *title=g_strdup_printf("%s\n%s",found->title,found->category);
   gchar *details=map_marker_details_with_receiver(v,title,found->lat,
                                                    found->lon,NULL);
   gtk_tooltip_set_text(tip,details);
   g_free(details);g_free(title);
   return TRUE;
}
static gboolean map_marker_summary_tooltip(GtkWidget *widget,gint px,gint py,
                                           gboolean keyboard,GtkTooltip *tip,
                                           gpointer unused) {
   (void)unused;
   if(keyboard || map_view.dragging)return FALSE;
   MapView *v=&map_view;
   const int w=gtk_widget_get_allocated_width(widget);
   const int h=gtk_widget_get_allocated_height(widget);
   if(w<1 || h<1)return FALSE;
   const double period=w*v->zoom;
   /* Match the receiving markers actually drawn on the map. Connected
    * remote rig sources are not necessarily in the SDR directory. */
   MapListeningSource sources[32]={0};
   const guint count=map_listening_sources(v,
      gtk_audio_routing_snapshot_view(),sources,G_N_ELEMENTS(sources));
   double listening_nearest=14.*14.;
   const MapListeningSource *listening=NULL;
   for(guint i=0;i<count;i++) {
      double x,y;
      project(v,sources[i].lon,sources[i].lat,w,h,&x,&y);
      const double dx=period>0.?remainder(x-px,period):x-px;
      const double distance=dx*dx+(y-py)*(y-py);
      if(distance<listening_nearest) {
         listening_nearest=distance;
         listening=&sources[i];
      }
   }
   if(listening) {
      char *summary=g_strdup_printf(
         "%s (active receiver)\n%s%s%s\n%.5f°, %.5f°",
         listening->name,listening->profile,
         listening->room[0]?" / ":"",listening->room,
         listening->lat,listening->lon);
      gchar *details=map_marker_details_with_receiver(v,summary,
                                      listening->lat,listening->lon,NULL);
      gtk_tooltip_set_text(tip,details);
      g_free(details);g_free(summary);
      return TRUE;
   }
   if(v->sdr_receivers && v->receivers) {
      double closest=14.*14.;
      const rr_receiver_directory_snapshot_row_t *found=NULL;
      for(size_t i=0;i<v->receiver_count;i++) {
         const rr_receiver_directory_snapshot_row_t *r=&v->receivers[i];
         rr_map_bounds_t bounds;
         if(r->deleted || !r->url[0] || !r->grid[0] ||
            !rr_map_grid_bounds(r->grid,&bounds))continue;
         double x,y;
         project(v,bounds.lon,bounds.lat,w,h,&x,&y);
         double dx=period>0.?remainder(x-px,period):x-px;
         const double dy=y-py,dist=dx*dx+dy*dy;
         if(dist<closest){closest=dist;found=r;}
      }
      if(found) {
         const gboolean connected=
            rrclient_local_bridge_ui_connected(found->url) ||
            rrclient_receiver_is_connected_any(found->url);
         char *summary=g_strdup_printf(
            "%s\nGrid: %s\nDriver: %s\nStatus: %s\n%s",
            found->name[0]?found->name:"SDR receiver",found->grid,
            found->driver[0]?found->driver:"Unknown",
            connected?"Connected":"Not connected",found->url);
         rr_map_bounds_t position={0};
         if(rr_map_grid_bounds(found->grid,&position)) {
            gchar *details=map_marker_details_with_receiver(v,summary,
                                  position.lat,position.lon,NULL);
            gtk_tooltip_set_text(tip,details);
            g_free(details);
         } else gtk_tooltip_set_text(tip,summary);
         g_free(summary);
         return TRUE;
      }
   }
   if(v->layer_visible[MAP_SEA_TEMP_POINTS] && v->sea_points &&
      (gint64)time(NULL)-v->sea_points_updated<=21600) {
      for(guint i=0;i<v->sea_points->len;i++) {
         const MapSeaPoint *p=&g_array_index(v->sea_points,MapSeaPoint,i);
         double x,y;
         project(v,p->lon,p->lat,w,h,&x,&y);
         const double dx=period>0.?remainder(x-px,period):x-px;
         if(dx*dx+(y-py)*(y-py)>14.*14.)continue;
         char *summary=g_strdup_printf(
            "NOAA NDBC %s\nSea temperature: %.1f°C (%.1f°F)",
            p->id,p->celsius,p->celsius*1.8+32.);
         gchar *details=map_marker_details_with_receiver(v,summary,
                                             p->lat,p->lon,NULL);
         gtk_tooltip_set_text(tip,details);
         g_free(details);g_free(summary);
         return TRUE;
      }
   }
   if(v->layer_visible[MAP_USGS_QUAKES] && v->quakes_snapshot &&
      (gint64)time(NULL)-v->quakes_updated<=7200) {
      for(guint i=0;i<v->quakes_snapshot->events->len;i++) {
         const rr_map_quake_t *q=&g_array_index(
            v->quakes_snapshot->events,rr_map_quake_t,i);
         const gint64 current=(gint64)time(NULL);
         if(q->origin_utc>current+300 || q->origin_utc<current-86400)
            continue;
         double x,y;
         project(v,q->longitude,q->latitude,w,h,&x,&y);
         const double dx=period>0.?remainder(x-px,period):x-px;
         if(dx*dx+(y-py)*(y-py)>15.*15.)continue;
         char *summary=g_strdup_printf(
            "Earthquake M %.1f\n%s\nDepth: %.1f km",
            q->magnitude,q->place,q->depth_km);
         gchar *details=map_marker_details_with_receiver(v,summary,
                                             q->latitude,q->longitude,NULL);
         gtk_tooltip_set_text(tip,details);
         g_free(details);g_free(summary);
         return TRUE;
      }
   }
   if((v->layer_visible[MAP_METAR_OBS] ||
       v->layer_visible[MAP_METAR_WIND] ||
       v->layer_visible[MAP_METAR_TEMP_LABELS] ||
       v->layer_visible[MAP_LAND_TEMP]) &&
       v->metar_snapshot &&
       (gint64)time(NULL)-v->metar_updated<=10800) {
      double nearest=12.*12.;
      const rr_map_metar_station_t *best=NULL;
      for(guint i=0;i<v->metar_snapshot->stations->len;i++) {
         const rr_map_metar_station_t *p=&g_array_index(
             v->metar_snapshot->stations,rr_map_metar_station_t,i);
         if(p->observed_at<=0 || (gint64)time(NULL)-p->observed_at>10800)
            continue;
         double x,y;
         project(v,p->longitude,p->latitude,w,h,&x,&y);
         const double dx=period>0.?remainder(x-px,period):x-px;
         const double dist=dx*dx+(y-py)*(y-py);
         if(dist<nearest){nearest=dist;best=p;}
      }
      if(best) {
         char *temperature=best->has_temperature?
            g_strdup_printf("%.1f°C",best->temperature_c):
            g_strdup("Unavailable");
         char *wind=best->has_wind?
            g_strdup_printf("%.0f kt",best->wind_knots):
            g_strdup("Unavailable");
         char *summary=g_strdup_printf(
            "METAR %s\nTemperature: %s\nWind: %s",
            best->icao,temperature,wind);
         gchar *details=map_marker_details_with_receiver(v,summary,
                                      best->latitude,best->longitude,NULL);
         gtk_tooltip_set_text(tip,details);
         g_free(details);
         g_free(temperature);g_free(wind);g_free(summary);
         return TRUE;
      }
   }
   if(v->layer_visible[MAP_POTA] && v->pota_snapshot &&
      (gint64)time(NULL)-v->pota_updated<=900) {
      double nearest=14.*14.;
      const rr_map_pota_spot_t *best=NULL;
      for(guint i=0;i<v->pota_snapshot->spots->len;i++) {
         const rr_map_pota_spot_t *p=&g_array_index(
            v->pota_snapshot->spots,rr_map_pota_spot_t,i);
         if((gint64)time(NULL)>p->expires_at ||
            (gint64)time(NULL)-p->observed_at>3600)continue;
         double x,y;
         project(v,p->longitude,p->latitude,w,h,&x,&y);
         const double dx=period>0.?remainder(x-px,period):x-px;
         const double dist=dx*dx+(y-py)*(y-py);
         if(dist<nearest){nearest=dist;best=p;}
      }
      if(best) {
         char *summary=g_strdup_printf(
            "POTA %s · %s\n%s\n%.3f MHz · %s",
            best->call,best->park,best->name,
            best->frequency_khz/1000.,best->mode);
         gchar *positioned=map_marker_details_with_receiver(v,summary,
                                           best->latitude,best->longitude,NULL);
         gchar *details=map_tooltip_with_callbook(positioned,best->call);
         gtk_tooltip_set_text(tip,details);
         g_free(positioned);g_free(details);g_free(summary);
         return TRUE;
      }
   }
   if(!v->store.spots)return FALSE;
   sqlite3_stmt *q=NULL;
   if(sqlite3_prepare_v2(v->store.spots,
      "SELECT callsign,grid,lat,lon,mode,message,received_at,frequency_hz,source,receiver_origin,receiver_grid "
      "FROM spots ORDER BY received_at DESC LIMIT 700",
      -1,&q,NULL)!=SQLITE_OK)return FALSE;
   gboolean found=FALSE;
   double closest=14.*14.;
   char *summary=NULL;
   double selected_lat=0.,selected_lon=0.;
   char selected_source[16]={0};
   while(sqlite3_step(q)==SQLITE_ROW) {
      const char *call=(const char *)sqlite3_column_text(q,0);
      const char *grid=(const char *)sqlite3_column_text(q,1);
      const char *mode=(const char *)sqlite3_column_text(q,4);
      if(!call || !mode)continue;
      const gboolean aprs=!g_ascii_strcasecmp(mode,"aprs") &&
                           (!grid || !*grid);
      if((aprs && !v->aprs_positions) || (!aprs && !v->modem_decodes))
         continue;
      const gint64 received=sqlite3_column_int64(q,6);
      if(!aprs && received<(gint64)time(NULL)-7200)continue;
      const char *message=(const char *)sqlite3_column_text(q,5);
      if(v->cq_only && !rr_map_message_is_cq(message))continue;
      double lat=sqlite3_column_double(q,2),lon=sqlite3_column_double(q,3);
      map_spot_display_position(call,grid,&lat,&lon);
      double x,y;
      project(v,lon,lat,w,h,&x,&y);
      const double dx=period>0.?remainder(x-px,period):x-px;
      const double dist=dx*dx+(y-py)*(y-py);
      if(dist>=closest)continue;
      closest=dist;
      selected_lat=sqlite3_column_double(q,2);
      selected_lon=sqlite3_column_double(q,3);
      const char *rx_source=(const char *)sqlite3_column_text(q,10);
      g_strlcpy(selected_source,rx_source?rx_source:"",
                sizeof(selected_source));
      gint64 hz=sqlite3_column_int64(q,7);
      char freq[72];
      map_rf_frequency_label(hz>0?(guint64)hz:0,freq,sizeof(freq));
      g_free(summary);
      char *excerpt=g_strndup(message?message:"",160);
      summary=g_strdup_printf(
         "%s · %s%s%s\nFrequency: %s\nHeard: %lld min ago%s%s",
         call,mode,grid&&*grid?" · ":"",grid?grid:"",
         freq,(long long)MAX((gint64)0,((gint64)time(NULL)-received)/60),
         *excerpt?"\n":"",excerpt);
      g_free(excerpt);
      found=TRUE;
   }
   sqlite3_finalize(q);
   if(found) {
      /* Resolve the nearest displayed station's call from its summary
       * header, never from potentially unrelated decoder text. */
      const char *end=strchr(summary,' ');
      gchar *positioned=map_captured_receiver_details(v,summary,
                                     selected_lat,selected_lon,selected_source);
      if(end && end>summary && end-summary<=24) {
         gchar *call=g_strndup(summary,(gsize)(end-summary));
         gchar *details=map_tooltip_with_callbook(positioned,call);
         gtk_tooltip_set_text(tip,details);
         g_free(details);g_free(call);
      } else gtk_tooltip_set_text(tip,positioned);
      g_free(positioned);
   }
   g_free(summary);
   return found;
}
static gboolean map_layers_window_scroll(GtkWidget *window,
   GdkEventScroll *event,gpointer user) {
   (void)window;
   MapView *v=user;
   if(!v->layers_scroll)return FALSE;
   double delta;
   switch(event->direction) {
   case GDK_SCROLL_UP:delta=-1.;break;
   case GDK_SCROLL_DOWN:delta=1.;break;
   case GDK_SCROLL_SMOOTH: {
      double dx=0.,dy=0.;
      if(!gdk_event_get_scroll_deltas((GdkEvent *)event,&dx,&dy) ||
         !isfinite(dy))return FALSE;
      delta=dy;break;
   }
   default:return FALSE;
   }
   GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(
      GTK_SCROLLED_WINDOW(v->layers_scroll));
   const double low=gtk_adjustment_get_lower(adj);
   const double high=MAX(low,gtk_adjustment_get_upper(adj)-
                                  gtk_adjustment_get_page_size(adj));
   gtk_adjustment_set_value(adj,
      CLAMP(gtk_adjustment_get_value(adj)+
         delta*gtk_adjustment_get_step_increment(adj),low,high));
   return TRUE;
}
static gboolean map_layer_is_geographic(guint id) {
   return id!=MAP_KP && id!=MAP_XRAY;
}
/* Explicit grip-only GTK DnD prevents opacity sliders, buttons and
 * checkboxes from becoming accidental drag sources. Stable IDs, not
 * visible row indices, are transferred within this application. */
static void map_layer_hidden_save(MapView *v);
#define MAP_LAYER_DROP_SHOW MAP_LAYER_COUNT
#define MAP_LAYER_DROP_HIDE (MAP_LAYER_COUNT+1)
static gchar map_layer_target_mime[]="application/x-rustyrig-map-layer";
static GtkTargetEntry map_layer_drag_targets[]={
   {map_layer_target_mime,GTK_TARGET_SAME_APP,0}
};
static void map_layer_drag_data_get(GtkWidget *widget,GdkDragContext *context,
                                   GtkSelectionData *selection,guint info,
                                   guint time_,gpointer user) {
   (void)widget;(void)context;(void)info;(void)time_;
   guint id=GPOINTER_TO_UINT(user);
   gtk_selection_data_set(selection,
      gdk_atom_intern_static_string("application/x-rustyrig-map-layer"),
      8,(const guchar *)&id,sizeof(id));
}
static gboolean map_layer_rebuild_idle(gpointer unused) {
   (void)unused;
   if(map_view.layer_list)map_layers_rebuild(&map_view);
   return G_SOURCE_REMOVE;
}
/* Insert relative to a stable target ID, not the filtered row index.
 * Calculate the destination after removing the source. */
static gboolean map_layer_move(MapView *v,guint source,guint target,gboolean after) {
   if(source==target || source>=MAP_LAYER_COUNT || target>=MAP_LAYER_COUNT)
      return FALSE;
   guint from=MAP_LAYER_COUNT,to=MAP_LAYER_COUNT;
   for(guint i=0;i<MAP_LAYER_COUNT;i++) {
      if(v->layer_order[i]==source)from=i;
      if(v->layer_order[i]==target)to=i;
   }
   if(from>=MAP_LAYER_COUNT || to>=MAP_LAYER_COUNT)return FALSE;
   guint dest=to-(from<to?1u:0u)+(after?1u:0u);
   if(dest==from)return FALSE;
   if(from<dest)
      memmove(&v->layer_order[from],&v->layer_order[from+1],
              (dest-from)*sizeof(guint));
   else
      memmove(&v->layer_order[dest+1],&v->layer_order[dest],
              (from-dest)*sizeof(guint));
   v->layer_order[dest]=source;
   return TRUE;
}
static void map_layer_drag_received(GtkWidget *widget,GdkDragContext *context,
                                    gint x,gint y,GtkSelectionData *data,
                                    guint info,guint time_,gpointer user) {
   (void)x;(void)info;
   gboolean success=FALSE;
   if(gtk_selection_data_get_length(data)==sizeof(guint) &&
      gtk_selection_data_get_format(data)==8) {
      guint source=MAP_LAYER_COUNT,target=GPOINTER_TO_UINT(user);
      memcpy(&source,gtk_selection_data_get_data(data),sizeof(source));
      if(source<MAP_LAYER_COUNT && map_layer_is_geographic(source) &&
         (target==MAP_LAYER_DROP_SHOW || target==MAP_LAYER_DROP_HIDE ||
          (target<MAP_LAYER_COUNT && map_layer_is_geographic(target)))) {
         gboolean hide=target==MAP_LAYER_DROP_HIDE ||
            (target<MAP_LAYER_COUNT && map_view.layer_hidden[target]);
         gboolean changed=map_view.layer_hidden[source]!=hide;
         /* Changing sections changes visibility. Moving within one section
          * only changes ordering and retains the checkbox state. */
         if(changed) {
            map_view.layer_hidden[source]=hide;
            map_view.layer_visible[source]=!hide && map_layer_ready(source) &&
               map_layer_has_key(source) &&
               (source!=MAP_WUNDERGROUND || map_wu_has_station());
            map_layer_hidden_save(&map_view);
            success=TRUE;
         }
         if(target<MAP_LAYER_COUNT &&
            map_layer_move(&map_view,source,target,
                           y>=gtk_widget_get_allocated_height(widget)/2))
            success=TRUE;
         if(success) {
            map_layers_apply(&map_view);
            g_idle_add(map_layer_rebuild_idle,NULL);
         }
      }
   }
   gtk_drag_finish(context,success,FALSE,time_);
}
/* Layer rows deliberately use two lines. A one-line row with a long
 * label, scale, refresh spin and two move buttons forces the entire GTK
 * settings popover wider than the monitor and creates a horizontal scrollbar.
 * Allow vertical scrolling, never horizontal scrolling. */

/* One provenance/freshness model shared by *all* network overlays.
 * Cache age is download time; observed_at is taken from individual records,
 * never invented from the cache file's mtime or the HTTP request time. */
static gboolean map_cache_metadata(MapView *v,guint id,rr_map_cache_meta_t *m) {
   memset(m,0,sizeof(*m));
   switch(id) {
   case MAP_TIMEZONES:
      m->source="Natural Earth · standard UTC offsets";
      m->url=MAP_TIMEZONE_URL;
      m->retrieved_at=v->timezone_updated;
      m->last_attempt_at=v->timezone_attempt;
      m->has_data=map_timezone_db(v,NULL)!=NULL;
      m->fetching=v->timezone_job!=NULL;
      m->error=v->timezone_error;
      break;
   case MAP_AURORA:
      m->source="NOAA SWPC · OVATION";
      m->url="https://services.swpc.noaa.gov/";
      m->retrieved_at=v->aurora_updated;
      m->last_attempt_at=v->aurora_last_attempt;
      m->has_data=v->aurora_surface!=NULL;
      m->fetching=v->aurora_fetching;m->stale_after_seconds=3600;break;
   case MAP_DRAP:
      m->source="NOAA SWPC · D-RAP";
      m->url="https://services.swpc.noaa.gov/";
      m->retrieved_at=v->drap_updated;m->last_attempt_at=v->drap_last_attempt;
      m->has_data=v->drap_surface!=NULL;m->fetching=v->drap_fetching;
      m->stale_after_seconds=3600;break;
   case MAP_NWS_ALERTS:
      m->source="NOAA National Weather Service · alerts";
      m->url="https://api.weather.gov/alerts/active";
      m->retrieved_at=v->alerts_updated;
      m->last_attempt_at=v->alerts_last_attempt;
      m->has_data=v->alerts_snapshot!=NULL;m->fetching=v->alerts_fetching;
      m->error=v->alerts_error;
      m->stale_after_seconds=7200;break;
   case MAP_METAR_OBS:case MAP_WEATHER_ICONS:
   case MAP_METAR_WIND:case MAP_METAR_TEMP_LABELS:
      m->source="NOAA Aviation Weather Center · METAR";
      m->url="https://aviationweather.gov/";
      m->retrieved_at=v->metar_updated;m->last_attempt_at=v->metar_last_attempt;
      m->has_data=v->metar_snapshot!=NULL;m->fetching=v->metar_fetching;
      m->stale_after_seconds=10800;
      if(v->metar_snapshot && v->metar_snapshot->stations) {
         m->records=v->metar_snapshot->stations->len;
         for(guint i=0;i<v->metar_snapshot->stations->len;i++) {
            const rr_map_metar_station_t *item=&g_array_index(
               v->metar_snapshot->stations,rr_map_metar_station_t,i);
            if(item->observed_at<=0)continue;
            if(!m->oldest_observed_at || item->observed_at<m->oldest_observed_at)
               m->oldest_observed_at=item->observed_at;
            if(item->observed_at>m->newest_observed_at)
               m->newest_observed_at=item->observed_at;
         }
      }
      break;
   case MAP_NEXRAD:case MAP_GOES_IR:case MAP_GLOBAL_IR:
   case MAP_SEA_TEMP_GRADIENT:case MAP_LAND_TEMP:
      for(guint i=0;i<G_N_ELEMENTS(map_wms_sources);i++) {
         if(map_wms_sources[i].map_id!=id)continue;
         m->source=map_wms_sources[i].title;
         m->url=map_wms_sources[i].url;
         m->retrieved_at=v->wms_updated[i];
         m->last_attempt_at=v->wms_attempt[i];
         m->has_data=v->wms_surface[i]!=NULL;
         m->fetching=v->wms_fetching[i];
         m->error=v->wms_error[i];
         m->stale_after_seconds=i==3?172800:i==4?43200:7200;
         return TRUE;
      }
      return FALSE;
   case MAP_SEA_TEMP_POINTS:
      m->source="NOAA NDBC · sea temperature stations";
      m->url="https://www.ndbc.noaa.gov/";
      m->retrieved_at=v->sea_points_updated;
      m->last_attempt_at=v->sea_points_attempt;
      m->has_data=v->sea_points!=NULL;m->fetching=v->sea_points_fetching;
      m->stale_after_seconds=7200;
      if(v->sea_points) {
         m->records=v->sea_points->len;
         for(guint i=0;i<v->sea_points->len;i++) {
            const MapSeaPoint *p=&g_array_index(v->sea_points,MapSeaPoint,i);
            if(p->observed_at<=0)continue;
            if(!m->oldest_observed_at || p->observed_at<m->oldest_observed_at)
               m->oldest_observed_at=p->observed_at;
            if(p->observed_at>m->newest_observed_at)
               m->newest_observed_at=p->observed_at;
         }
      }
      break;
   case MAP_USGS_QUAKES:
      m->source="USGS · earthquakes (M2.5+)";
      m->url="https://earthquake.usgs.gov/earthquakes/feed/v1.0/";
      m->retrieved_at=v->quakes_updated;m->last_attempt_at=v->quakes_attempt;
      m->has_data=v->quakes_snapshot!=NULL;m->fetching=v->quakes_fetching;
      m->stale_after_seconds=7200;
      if(v->quakes_snapshot && v->quakes_snapshot->events) {
         m->records=v->quakes_snapshot->events->len;
         for(guint i=0;i<v->quakes_snapshot->events->len;i++) {
            const rr_map_quake_t *q=&g_array_index(
               v->quakes_snapshot->events,rr_map_quake_t,i);
            if(q->origin_utc<=0)continue;
            if(!m->oldest_observed_at || q->origin_utc<m->oldest_observed_at)
               m->oldest_observed_at=q->origin_utc;
            if(q->origin_utc>m->newest_observed_at)
               m->newest_observed_at=q->origin_utc;
         }
      }
      break;
   case MAP_EONET: case MAP_EONET_FIRES: case MAP_EONET_VOLCANOES:
   case MAP_EONET_STORMS: case MAP_EONET_FLOODS:
   case MAP_EONET_LANDSLIDES:
      m->source="NASA EONET · natural events";
      m->url="https://eonet.gsfc.nasa.gov/api/v3/events";
      m->retrieved_at=v->eonet_updated;
      m->last_attempt_at=v->eonet_attempt;
      m->has_data=v->eonet_points!=NULL;
      m->fetching=v->eonet_fetching;
      m->stale_after_seconds=172800;
      if(v->eonet_points) {
         for(guint i=0;i<v->eonet_points->len;i++) {
            const MapEonetPoint *point=&g_array_index(
               v->eonet_points,MapEonetPoint,i);
            if(map_eonet_category_layer(point->category)!=id)continue;
            m->records++;
            if(point->observed_at>0) {
               if(!m->oldest_observed_at ||
                  point->observed_at<m->oldest_observed_at)
                  m->oldest_observed_at=point->observed_at;
               if(point->observed_at>m->newest_observed_at)
                  m->newest_observed_at=point->observed_at;
            }
         }
      }
      break;
   case MAP_SATELLITES:
      m->source="CelesTrak · GP OMM/CSV (orbital epochs)";
      m->url="https://celestrak.org/NORAD/elements/";
      m->stale_after_seconds=7*86400;
      for(guint i=0;i<MAP_SAT_GROUP_COUNT;i++) {
         if(v->omm_updated[i]>m->retrieved_at)m->retrieved_at=v->omm_updated[i];
         if(v->tle_attempt[i]>m->last_attempt_at)
            m->last_attempt_at=v->tle_attempt[i];
         m->records+=v->omm_count[i];
         if(v->omm_elements[i])m->has_data=TRUE;
         if(v->tle_fetching[i])m->fetching=TRUE;
         GArray *catalog=v->omm_elements[i];
         if(catalog)for(guint j=0;j<catalog->len;j++) {
            const MapOmmElement *e=&g_array_index(catalog,MapOmmElement,j);
            if(e->epoch_unix<=0)continue;
            if(!m->oldest_observed_at ||
               e->epoch_unix<m->oldest_observed_at)
               m->oldest_observed_at=e->epoch_unix;
            if(e->epoch_unix>m->newest_observed_at)
               m->newest_observed_at=e->epoch_unix;
         }
      }
      break;
   case MAP_PSKREPORTER:
      m->source="PSK Reporter · N1DQ / Philip Gladstone";
      m->url="https://pskreporter.info/pskdev.html";
      m->retrieved_at=v->psk_updated;
      m->last_attempt_at=v->psk_attempt;
      m->has_data=v->psk_snapshot!=NULL;
      m->fetching=v->psk_fetching;
      m->stale_after_seconds=3600;
      if(v->psk_snapshot) {
         m->records=v->psk_snapshot->paths->len;
         m->oldest_observed_at=v->psk_snapshot->oldest;
         m->newest_observed_at=v->psk_snapshot->newest;
      }
      break;
   case MAP_POTA:
      m->source="Parks on the Air · live activator spots";
      m->url="https://api.pota.app/spot/activator";
      m->retrieved_at=v->pota_updated;m->last_attempt_at=v->pota_attempt;
      m->has_data=v->pota_snapshot!=NULL;m->fetching=v->pota_fetching;
      m->stale_after_seconds=900;
      if(v->pota_snapshot && v->pota_snapshot->spots) {
         m->records=v->pota_snapshot->spots->len;
         for(guint i=0;i<v->pota_snapshot->spots->len;i++) {
            const rr_map_pota_spot_t *p=&g_array_index(
               v->pota_snapshot->spots,rr_map_pota_spot_t,i);
            if(!m->oldest_observed_at || p->observed_at<m->oldest_observed_at)
               m->oldest_observed_at=p->observed_at;
            if(p->observed_at>m->newest_observed_at)
               m->newest_observed_at=p->observed_at;
         }
      }
      break;
   default: return FALSE; /* local and event-driven layers have no HTTP cache */
   }
   return TRUE;
}
static gboolean map_cache_status_refresh(gpointer user) {
   MapView *v=user;
   for(guint id=0;id<MAP_LAYER_COUNT;id++) {
      rr_map_cache_meta_t meta={0};
      if(!map_cache_metadata(v,id,&meta))continue;
      v->cache_meta[id]=meta;
      if(v->cache_status[id]) {
         gchar *status=rr_map_cache_meta_format(&meta,(gint64)time(NULL));
         gtk_label_set_text(GTK_LABEL(v->cache_status[id]),status);
         gtk_widget_set_tooltip_text(v->cache_status[id],
           meta.url?meta.url:meta.source);
         g_free(status);
      }
   }
   return G_SOURCE_CONTINUE;
}

static void map_layer_open_api_keys(GtkButton *button,gpointer user) {
   (void)button;
   MapView *v=user;
   rrclient_cfg_api_keys_show(v->page);
   /* API key state may have changed; rebuild in the same Layers panel. */
   map_layers_rebuild(v);
}
static void map_layer_hidden_save(MapView *v) {
   GString *ids=g_string_new(NULL);
   for(guint id=0;id<MAP_LAYER_COUNT;id++)
      if(v->layer_hidden[id])g_string_append_printf(ids,"%u,",id);
   rrclient_database_setting_set("map.layers.sidebar.hidden",ids->str);
   g_string_free(ids,TRUE);
}
static void map_layer_hide_activate(GtkMenuItem *item,gpointer user) {
   (void)item;
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT)return;
   map_view.layer_hidden[id]=!map_view.layer_hidden[id];
   map_view.layer_visible[id]=!map_view.layer_hidden[id] &&
      map_layer_ready(id) && map_layer_has_key(id) &&
      (id!=MAP_WUNDERGROUND || map_wu_has_station());
   map_layer_hidden_save(&map_view);
   map_layers_apply(&map_view);
   map_layers_rebuild(&map_view);
}
/* Keyboard/context-menu alternative to dragging. Skip the other section
 * and non-geographic feeds, but keep their saved order intact. */
static guint map_layer_neighbor(MapView *v,guint id,gint direction) {
   gint position=-1;
   for(guint i=0;i<MAP_LAYER_COUNT;i++)
      if(v->layer_order[i]==id) { position=(gint)i; break; }
   if(position<0)return MAP_LAYER_COUNT;
   for(gint i=position+direction;i>=0 && i<(gint)MAP_LAYER_COUNT;i+=direction) {
      guint candidate=v->layer_order[i];
      if(candidate<MAP_LAYER_COUNT && map_layer_is_geographic(candidate) &&
         v->layer_hidden[candidate]==v->layer_hidden[id])
         return candidate;
   }
   return MAP_LAYER_COUNT;
}
static void map_layer_move_activate(GtkMenuItem *item,gpointer user) {
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT)return;
   gint direction=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item),"layer-direction"));
   if(direction!=1 && direction!=-1)return;
   guint target=map_layer_neighbor(&map_view,id,direction);
   if(target<MAP_LAYER_COUNT && map_layer_move(&map_view,id,target,direction>0)) {
      map_layers_apply(&map_view);
      g_idle_add(map_layer_rebuild_idle,NULL);
   }
}
static gboolean map_layer_row_context(GtkWidget *row,GdkEventButton *event,
                                      gpointer user) {
   (void)row;
   if(event->type!=GDK_BUTTON_PRESS || event->button!=3)return FALSE;
   guint id=GPOINTER_TO_UINT(user);
   if(id>=MAP_LAYER_COUNT)return FALSE;
   GtkWidget *menu=gtk_menu_new();
   GtkWidget *item=gtk_menu_item_new_with_label(
      map_view.layer_hidden[id]?"Show in list":"Hide");
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   g_signal_connect(item,"activate",G_CALLBACK(map_layer_hide_activate),GUINT_TO_POINTER(id));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
   for(gint direction=-1;direction<=1;direction+=2) {
      GtkWidget *move=gtk_menu_item_new_with_label(direction<0?"Move up":"Move down");
      gtk_widget_set_sensitive(move,map_layer_neighbor(&map_view,id,direction)<MAP_LAYER_COUNT);
      g_object_set_data(G_OBJECT(move),"layer-direction",GINT_TO_POINTER(direction));
      g_signal_connect(move,"activate",G_CALLBACK(map_layer_move_activate),GUINT_TO_POINTER(id));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),move);
   }
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
static void map_hidden_layers_expanded(GObject *object,GParamSpec *spec,
                                       gpointer user) {
   (void)spec;
   MapView *v=user;
   /* Search may temporarily open the section; do not persist that state. */
   if(v->layer_find && *gtk_entry_get_text(GTK_ENTRY(v->layer_find)))return;
   v->hidden_layers_expanded=gtk_expander_get_expanded(GTK_EXPANDER(object));
   rrclient_database_setting_set("map.layers.sidebar.hidden-expanded",
                                 v->hidden_layers_expanded?"1":"0");
}
static void map_layer_find_changed(GtkEditable *entry,gpointer user) {
   (void)entry;
   MapView *v=user;
   map_layers_rebuild(v);
   /* A rebuilt list must not retain the old scroll offset when its
    * content changes size (for example after filtering). */
   if(GTK_IS_SCROLLED_WINDOW(v->layers_scroll)) {
      GtkAdjustment *adjust=gtk_scrolled_window_get_vadjustment(
         GTK_SCROLLED_WINDOW(v->layers_scroll));
      gtk_adjustment_set_value(adjust,gtk_adjustment_get_lower(adjust));
   }
}
static void map_layers_rebuild(MapView *v) {
   if(!v->layer_list)return;
   v->alerts_status=NULL;
   v->metar_status=NULL;
   v->iss_status=NULL;
   v->tle_status=NULL;
   v->satnogs_status=NULL;
   v->satellite_search=NULL;
   v->satellite_pass_status=NULL;
   v->satellite_alert_rows=NULL;
   v->satellite_lead=NULL;
   v->satellite_elevation=NULL;
   v->quakes_status=NULL;
   v->sea_points_status=NULL;
   v->pota_status=NULL;
   memset(v->cache_status,0,sizeof(v->cache_status));
   for(guint n=0;n<G_N_ELEMENTS(map_wms_sources);n++)v->wms_status[n]=NULL;
   GList *children=gtk_container_get_children(GTK_CONTAINER(v->layer_list));
   for(GList *p=children;p;p=p->next)gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(children);
   const char *find=v->layer_find?gtk_entry_get_text(GTK_ENTRY(v->layer_find)):"";
   gchar *needle=g_utf8_casefold(find,-1);
   for(guint pass=0;pass<2;pass++) {
      GtkWidget *destination=v->layer_list;
      if(pass) {
         GtkWidget *divider=gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
         gtk_box_pack_start(GTK_BOX(v->layer_list),divider,FALSE,FALSE,5);
         GtkWidget *section=gtk_expander_new("Hidden Layers");
         gtk_widget_set_tooltip_text(section,
            "Expand to manage hidden layers; drop a layer here to hide and disable it");
         gtk_expander_set_expanded(GTK_EXPANDER(section),
            v->hidden_layers_expanded || (needle && *needle));
         destination=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
         gtk_container_add(GTK_CONTAINER(section),destination);
         gtk_drag_dest_set(section,GTK_DEST_DEFAULT_ALL,
            map_layer_drag_targets,G_N_ELEMENTS(map_layer_drag_targets),GDK_ACTION_MOVE);
         g_signal_connect(section,"drag-data-received",
            G_CALLBACK(map_layer_drag_received),GUINT_TO_POINTER(MAP_LAYER_DROP_HIDE));
         g_signal_connect(section,"notify::expanded",
            G_CALLBACK(map_hidden_layers_expanded),v);
         gtk_box_pack_start(GTK_BOX(v->layer_list),section,FALSE,FALSE,5);
      } else {
         GtkWidget *section=gtk_event_box_new();
         GtkWidget *heading=gtk_label_new("— Layers —");
         gtk_label_set_xalign(GTK_LABEL(heading),0.);
         gtk_style_context_add_class(gtk_widget_get_style_context(heading),"dim-label");
         gtk_container_add(GTK_CONTAINER(section),heading);
         gtk_drag_dest_set(section,GTK_DEST_DEFAULT_ALL,
            map_layer_drag_targets,G_N_ELEMENTS(map_layer_drag_targets),GDK_ACTION_MOVE);
         g_signal_connect(section,"drag-data-received",
            G_CALLBACK(map_layer_drag_received),GUINT_TO_POINTER(MAP_LAYER_DROP_SHOW));
         gtk_box_pack_start(GTK_BOX(v->layer_list),section,FALSE,FALSE,5);
      }
   for(guint position=0;position<MAP_LAYER_COUNT;position++) {
      const guint id=v->layer_order[position];
      /* Corrupt/old saved layout IDs must never index the layer arrays. */
      if(id>=MAP_LAYER_COUNT || id==MAP_KP || id==MAP_XRAY ||
         v->layer_hidden[id]!=(pass==1))continue;
      gchar *folded=g_utf8_casefold(map_layer_names[id],-1);
      gboolean found=!needle || !*needle || strstr(folded,needle)!=NULL;
      g_free(folded);
      if(!found)continue;
      /* GtkBox has no event window. Give each row a real DnD target
       * while keeping its checkbox, expander and slider interactive. */
      GtkWidget *row=gtk_event_box_new();
      gtk_event_box_set_visible_window(GTK_EVENT_BOX(row),FALSE);
      GtkWidget *group=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
      gtk_container_add(GTK_CONTAINER(row),group);
      gtk_widget_add_events(row,GDK_BUTTON_PRESS_MASK);
      g_signal_connect(row,"button-press-event",G_CALLBACK(map_layer_row_context),GUINT_TO_POINTER(id));
      GtkWidget *header=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3);
      const char *required=map_layer_api_credential(id);
      const gboolean has_key=map_layer_has_key(id);
      const gboolean can_enable=map_layer_ready(id) &&
         (!required || has_key) &&
         (id!=MAP_WUNDERGROUND || map_wu_has_station());
      gchar *checkbox_label=required && !has_key?
         g_strdup_printf("%s — API Key Reqd",map_layer_names[id]):
         id==MAP_WUNDERGROUND && !map_wu_has_station()?
         g_strdup_printf("%s — Station ID Required",map_layer_names[id]):
         !map_layer_ready(id)?
         g_strdup_printf("%s — Source adapter pending",map_layer_names[id]):
         g_strdup(map_layer_names[id]);
      GtkWidget *check=gtk_check_button_new_with_label(checkbox_label);
      g_free(checkbox_label);
      GtkWidget *check_label=gtk_bin_get_child(GTK_BIN(check));
      if(GTK_IS_LABEL(check_label)) {
         gtk_label_set_line_wrap(GTK_LABEL(check_label),TRUE);
         gtk_label_set_line_wrap_mode(GTK_LABEL(check_label),PANGO_WRAP_WORD_CHAR);
         gtk_label_set_xalign(GTK_LABEL(check_label),0.);
      }
      gtk_widget_set_hexpand(check,TRUE);
      gtk_widget_set_halign(check,GTK_ALIGN_FILL);
      if(!can_enable)v->layer_visible[id]=FALSE;
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check),
         can_enable && v->layer_visible[id]);
      gtk_widget_set_sensitive(check,can_enable && !v->layer_hidden[id]);
      if(id==MAP_TIMEZONES)gtk_widget_set_tooltip_text(check,
         "Downloads and caches boundaries on first enable; standard offsets, no daylight saving.");
      else if(!has_key && required)gtk_widget_set_tooltip_text(check,
         "API Key Reqd — configure this provider in API Keys.");
      else if(id==MAP_WUNDERGROUND && !map_wu_has_station())
         gtk_widget_set_tooltip_text(check,
            "Enter the PWS Station ID for your Weather Underground subscription.");
      else if(!map_layer_ready(id))gtk_widget_set_tooltip_text(check,
            "Source adapter pending. Saving a key does not enable unsupported data.");
      /* Checkboxes only toggle the layer; they never move it between
       * sections. Explicit Hide/Show or cross-divider DnD does that. */
      g_signal_connect(check,"button-press-event",
         G_CALLBACK(map_layer_row_context),GUINT_TO_POINTER(id));
      g_signal_connect(check,"toggled",
         G_CALLBACK(map_layer_visible_changed),GUINT_TO_POINTER(id));
      gtk_box_pack_start(GTK_BOX(header),check,TRUE,TRUE,0);

      if(id==MAP_TIMEZONES) {
         GtkWidget *retry=gtk_button_new_with_label("Retry");
         gtk_widget_set_tooltip_text(retry,"Retry a missing timezone dataset; existing cache is reused");
         g_signal_connect(retry,"clicked",G_CALLBACK(map_timezone_retry),v);
         gtk_box_pack_start(GTK_BOX(header),retry,FALSE,FALSE,2);
      }
      if(required) {
         GtkWidget *keys=gtk_button_new_with_label("API Keys…");
         gtk_widget_set_tooltip_text(keys,
             "Open the central credential manager; tokens are stored privately");
         g_signal_connect(keys,"clicked",G_CALLBACK(map_layer_open_api_keys),v);
         gtk_box_pack_start(GTK_BOX(header),keys,FALSE,FALSE,2);
      }
      GtkWidget *grip=gtk_event_box_new();
      GtkWidget *drag_label=gtk_label_new("⠿");
      gtk_widget_set_size_request(grip,30,26);
      gtk_widget_add_events(grip,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_POINTER_MOTION_MASK);
      gtk_widget_set_tooltip_text(grip,"Drag to the upper/lower half of another row to move before/after it; drag across Hidden Layers to hide/show");
      g_signal_connect(grip,"button-press-event",G_CALLBACK(map_layer_row_context),GUINT_TO_POINTER(id));
      gtk_container_add(GTK_CONTAINER(grip),drag_label);
      gtk_drag_source_set(grip,GDK_BUTTON1_MASK,
         map_layer_drag_targets,G_N_ELEMENTS(map_layer_drag_targets),
         GDK_ACTION_MOVE);
      g_signal_connect(grip,"drag-data-get",
         G_CALLBACK(map_layer_drag_data_get),GUINT_TO_POINTER(id));
      gtk_box_pack_start(GTK_BOX(header),grip,FALSE,FALSE,3);
      /* The grip is a child event window; accept drops there as well
       * as on the enclosing row, so handle-to-handle dragging works. */
      gtk_drag_dest_set(row,GTK_DEST_DEFAULT_ALL,
         map_layer_drag_targets,G_N_ELEMENTS(map_layer_drag_targets),
         GDK_ACTION_MOVE);
      g_signal_connect(row,"drag-data-received",
         G_CALLBACK(map_layer_drag_received),GUINT_TO_POINTER(id));
      gtk_drag_dest_set(grip,GTK_DEST_DEFAULT_ALL,
         map_layer_drag_targets,G_N_ELEMENTS(map_layer_drag_targets),
         GDK_ACTION_MOVE);
      g_signal_connect(grip,"drag-data-received",
         G_CALLBACK(map_layer_drag_received),GUINT_TO_POINTER(id));
      gtk_box_pack_start(GTK_BOX(group),header,FALSE,FALSE,0);
      /* Keep all layer toggles immediately browsable; provider details
       * and per-layer controls are available on demand. */
      GtkWidget *expander=gtk_expander_new("Options");
      GtkWidget *details=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
      gtk_container_add(GTK_CONTAINER(expander),details);
      gtk_box_pack_start(GTK_BOX(group),expander,FALSE,FALSE,0);


      GtkWidget *controls=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
      GtkWidget *opacity=gtk_label_new("Opacity");
      gtk_box_pack_start(GTK_BOX(controls),opacity,FALSE,FALSE,0);
      GtkWidget *scale=gtk_scale_new_with_range(
         GTK_ORIENTATION_HORIZONTAL,0,100,5);
      gtk_scale_set_digits(GTK_SCALE(scale),0);
      gtk_scale_set_value_pos(GTK_SCALE(scale),GTK_POS_RIGHT);
      gtk_widget_set_hexpand(scale,TRUE);
      gtk_widget_set_size_request(scale,70,-1);
      gtk_range_set_value(GTK_RANGE(scale),v->layer_opacity[id]);
      g_signal_connect(scale,"scroll-event",
         G_CALLBACK(map_layer_control_scroll),NULL);
      g_signal_connect(scale,"value-changed",
         G_CALLBACK(map_layer_opacity_changed),GUINT_TO_POINTER(id));
      gtk_box_pack_start(GTK_BOX(controls),scale,TRUE,TRUE,0);
      gtk_box_pack_start(GTK_BOX(details),controls,FALSE,FALSE,0);

      if(map_layer_refresh_floor(id)) {
         GtkWidget *refresh_row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
         gtk_box_pack_start(GTK_BOX(refresh_row),
            gtk_label_new("Refresh (min)"),FALSE,FALSE,0);
         GtkWidget *refresh=gtk_spin_button_new_with_range(
            map_layer_refresh_floor(id),MAP_AURORA_MAX_REFRESH,5);
         gtk_spin_button_set_value(GTK_SPIN_BUTTON(refresh),
            v->layer_refresh_min[id]);
         gtk_widget_set_tooltip_text(refresh,
            "Minimum minutes between upstream requests; provider floor enforced.");
         gtk_widget_set_sensitive(refresh,map_layer_ready(id));
         g_signal_connect(refresh,"scroll-event",
            G_CALLBACK(map_layer_control_scroll),NULL);
         g_signal_connect(refresh,"value-changed",
            G_CALLBACK(map_layer_refresh_changed),GUINT_TO_POINTER(id));
         gtk_box_pack_start(GTK_BOX(refresh_row),refresh,FALSE,FALSE,0);
         gtk_box_pack_start(GTK_BOX(details),refresh_row,FALSE,FALSE,0);
      }
      rr_map_cache_meta_t cache_info={0};
      if(map_cache_metadata(v,id,&cache_info)) {
         GtkWidget *provenance=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(provenance),0.);
         gtk_label_set_line_wrap(GTK_LABEL(provenance),TRUE);
         gtk_label_set_line_wrap_mode(GTK_LABEL(provenance),PANGO_WRAP_WORD_CHAR);
         gtk_widget_set_tooltip_text(provenance,
            cache_info.url?cache_info.url:cache_info.source);
         gtk_box_pack_start(GTK_BOX(details),provenance,FALSE,FALSE,1);
         v->cache_status[id]=provenance;
      }
      if(id==MAP_SATELLITES) {
         v->iss_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->iss_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->iss_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->iss_status,FALSE,FALSE,1);
         map_iss_status_update(v);
         v->tle_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->tle_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->tle_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->tle_status,FALSE,FALSE,1);
         map_tle_status_update(v);
         GtkWidget *entry=gtk_entry_new();
         v->satellite_search=entry;
         gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
            "NORAD number or exact satellite name, then Enter");
         gchar *sat_name=NULL;
         const MapOmmElement *chosen=map_sgp4_find(v,v->satellite_selected);
         if(chosen) sat_name=g_strdup(chosen->name);
         else sat_name=g_strdup_printf("%"G_GUINT64_FORMAT,v->satellite_selected);
         gtk_entry_set_text(GTK_ENTRY(entry),sat_name);
         g_free(sat_name);
         g_signal_connect(entry,"activate",
                          G_CALLBACK(map_satellite_search_enter),v);
         map_satellite_picker_populate(v);
         gtk_box_pack_start(GTK_BOX(details),entry,FALSE,FALSE,1);
         GtkWidget *visible=gtk_button_new_with_label("Choose visible satellites…");
         gtk_widget_set_tooltip_text(visible,
            "Choose exactly which cached satellites appear on the map; "
            "the tracked satellite above is always shown.");
         g_signal_connect(visible,"clicked",
                          G_CALLBACK(map_sat_visible_choose),v);
         gtk_box_pack_start(GTK_BOX(details),visible,FALSE,FALSE,1);
         v->satnogs_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->satnogs_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->satnogs_status),TRUE);
         gtk_widget_set_tooltip_text(v->satnogs_status,
            "SatNOGS community transmitters. Active catalog status is not "
            "proof a satellite was recently heard.");
         gtk_box_pack_start(GTK_BOX(details),v->satnogs_status,FALSE,FALSE,4);
         map_satnogs_select(v);
         map_satnogs_status_update(v);
         GtkWidget *amsat_note=gtk_label_new(
            "Green halo: a recent positive AMSAT reception report (24h). "
            "Only the newest 500 reports are sampled; no halo means unknown, "
            "not a confirmed inactive satellite. Source: status.amsat.org (CC BY 4.0).");
         gtk_label_set_xalign(GTK_LABEL(amsat_note),0.);
         gtk_label_set_line_wrap(GTK_LABEL(amsat_note),TRUE);
         gtk_box_pack_start(GTK_BOX(details),amsat_note,FALSE,FALSE,3);
         v->satellite_pass_status=gtk_label_new(NULL);
         gtk_label_set_line_wrap(GTK_LABEL(v->satellite_pass_status),TRUE);
         gtk_label_set_xalign(GTK_LABEL(v->satellite_pass_status),0.);
         gtk_box_pack_start(GTK_BOX(details),v->satellite_pass_status,FALSE,FALSE,1);
         map_sgp4_pass_refresh(v);
         GtkWidget *alert_header=gtk_label_new("Pass alerts for selected satellites");
         gtk_label_set_xalign(GTK_LABEL(alert_header),0.);
         gtk_box_pack_start(GTK_BOX(details),alert_header,FALSE,FALSE,1);
         GtkWidget *alert_controls=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
         GtkWidget *lead=gtk_combo_box_text_new();
         v->satellite_lead=lead;
         const guint lead_values[]={0,5,10,15,30,60,120};
         for(guint k=0;k<G_N_ELEMENTS(lead_values);k++){
            gchar *id=g_strdup_printf("%u",lead_values[k]);
            gchar *label=g_strdup_printf("%u min before AOS",lead_values[k]);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lead),id,label);
            g_free(id);g_free(label);
         }
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(lead),"10");
         gtk_widget_set_tooltip_text(lead,"Lead time before predicted satellite arrival");
         gtk_box_pack_start(GTK_BOX(alert_controls),lead,TRUE,TRUE,0);
         GtkWidget *elevation=gtk_combo_box_text_new();
         v->satellite_elevation=elevation;
         const guint elevations[]={0,5,10,20,30,45,60};
         for(guint k=0;k<G_N_ELEMENTS(elevations);k++){
            gchar *id=g_strdup_printf("%u",elevations[k]);
            gchar *label=g_strdup_printf("≥%u° peak",elevations[k]);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(elevation),id,label);
            g_free(id);g_free(label);
         }
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(elevation),"10");
         gtk_widget_set_tooltip_text(elevation,"Ignore passes with a lower peak elevation");
         gtk_box_pack_start(GTK_BOX(alert_controls),elevation,TRUE,TRUE,0);
         gtk_box_pack_start(GTK_BOX(details),alert_controls,FALSE,FALSE,1);
         GtkWidget *add_alert=gtk_button_new_with_label("Alert for selected satellite");
         gtk_widget_set_tooltip_text(add_alert,
            "Save a notification for the current NORAD satellite and station");
         g_signal_connect(add_alert,"clicked",G_CALLBACK(map_sat_alert_add),v);
         gtk_box_pack_start(GTK_BOX(details),add_alert,FALSE,FALSE,1);
         v->satellite_alert_rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
         gtk_box_pack_start(GTK_BOX(details),v->satellite_alert_rows,FALSE,FALSE,1);
         map_sat_alerts_rebuild(v);
      }
      if(id==MAP_NWS_ALERTS) {
         v->alerts_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->alerts_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->alerts_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->alerts_status,FALSE,FALSE,1);
         map_alerts_status_update(v);
      }
      if(id==MAP_USGS_QUAKES) {
         v->quakes_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->quakes_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->quakes_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->quakes_status,FALSE,FALSE,1);
         map_quakes_status_update(v);
      }
      if(id==MAP_SEA_TEMP_POINTS) {
         v->sea_points_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->sea_points_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->sea_points_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->sea_points_status,FALSE,FALSE,1);
         map_sea_points_status_update(v);
      }
      if(id==MAP_METAR_OBS) {
         v->metar_status=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->metar_status),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->metar_status),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->metar_status,FALSE,FALSE,1);
         map_metar_status_update(v);
      }
      if(id==MAP_NEXRAD || id==MAP_GOES_IR || id==MAP_GLOBAL_IR ||
         id==MAP_SEA_TEMP_GRADIENT || id==MAP_LAND_TEMP) {
         guint which=id==MAP_NEXRAD?0:id==MAP_GOES_IR?1:
                       id==MAP_GLOBAL_IR?2:id==MAP_SEA_TEMP_GRADIENT?3:4;
         v->wms_status[which]=gtk_label_new(NULL);
         gtk_label_set_xalign(GTK_LABEL(v->wms_status[which]),0.);
         gtk_label_set_line_wrap(GTK_LABEL(v->wms_status[which]),TRUE);
         gtk_box_pack_start(GTK_BOX(details),v->wms_status[which],FALSE,FALSE,1);
         map_wms_status_update(v,which);
      }
      gtk_box_pack_start(GTK_BOX(destination),row,FALSE,FALSE,3);
      gtk_box_pack_start(GTK_BOX(destination),
         gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),FALSE,FALSE,0);
   }
   }
   g_free(needle);
   GtkWidget *heading=gtk_label_new("Global legend feeds (minimum refresh)");
   gtk_label_set_xalign(GTK_LABEL(heading),0.);
   gtk_label_set_line_wrap(GTK_LABEL(heading),TRUE);
   gtk_box_pack_start(GTK_BOX(v->layer_list),heading,FALSE,FALSE,5);
   for(guint k=0;k<2;k++) {
      const guint id=k?MAP_XRAY:MAP_KP;
      GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
      GtkWidget *label=gtk_label_new(k?"GOES X-ray":"NOAA planetary Kp");
      gtk_label_set_xalign(GTK_LABEL(label),0.);
      gtk_widget_set_hexpand(label,TRUE);
      gtk_box_pack_start(GTK_BOX(row),label,TRUE,TRUE,0);
      GtkWidget *spin=gtk_spin_button_new_with_range(
         map_layer_refresh_floor(id),MAP_AURORA_MAX_REFRESH,5);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),v->layer_refresh_min[id]);
      g_signal_connect(spin,"scroll-event",
         G_CALLBACK(map_layer_control_scroll),NULL);
      g_signal_connect(spin,"value-changed",
         G_CALLBACK(map_layer_refresh_changed),GUINT_TO_POINTER(id));
      gtk_box_pack_end(GTK_BOX(row),spin,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(v->layer_list),row,FALSE,FALSE,2);
   }
   /* Planned providers are listed but never selectable until fully wired
    * to acquisition, rendering and failure handling. Legacy IDs are stable. */
   GtkWidget *upcoming=gtk_expander_new("Additional data sources (planned)");
   gtk_widget_set_margin_top(upcoming,8);
   GtkWidget *planned=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   gtk_container_add(GTK_CONTAINER(upcoming),planned);
   gtk_box_pack_start(GTK_BOX(v->layer_list),upcoming,FALSE,FALSE,3);
   for(size_t i=0;i<rr_map_provider_count();i++) {
      const rr_map_provider_desc_t *provider=
         rr_map_provider_get((rr_map_provider_id_t)i);
      if(!provider || provider->adapter_implemented)continue;
      GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
      GtkWidget *name=gtk_label_new(provider->name);
      gtk_label_set_xalign(GTK_LABEL(name),0.);
      gtk_widget_set_hexpand(name,TRUE);
      gtk_widget_set_sensitive(name,FALSE);
      gtk_widget_set_tooltip_text(name,provider->attribution);
      gtk_box_pack_start(GTK_BOX(row),name,TRUE,TRUE,0);
      GtkWidget *state=gtk_label_new(provider->requires_credentials ?
                                    "Needs adapter + key" : "Needs adapter");
      gtk_widget_set_sensitive(state,FALSE);
      gtk_box_pack_end(GTK_BOX(row),state,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(planned),row,FALSE,FALSE,2);
   }
   map_cache_status_refresh(v);
   gtk_widget_show_all(v->layer_list);
}

void rr_gtk_map_init(void) {
   MapView *v = &map_view;
   if (v->initialized) {
      return;
   }
   v->initialized = TRUE;
   v->enabled[0] = v->enabled[1] = v->grid = TRUE;
   v->aprs_positions = TRUE;
   v->aprs_trails = TRUE;
   v->sdr_receivers = TRUE;
   v->modem_decodes = TRUE;
   char *unit_setting=rrclient_database_setting_get("units.distance");
   const char *unit_value=unit_setting?unit_setting:cfg_get("units.distance");
   v->measure_metric=unit_value && !g_ascii_strcasecmp(unit_value,"metric");
   g_free(unit_setting);
   char *utc_setting=rrclient_database_setting_get(MAP_SPOT_USE_UTC_KEY);
   v->spots_use_utc=utc_setting && !strcmp(utc_setting,"1");
   g_free(utc_setting);
   v->saved_markers=TRUE;
   char *layer=rrclient_database_setting_get(MAP_SAVED_MARKERS_LAYER_KEY);
   if(layer){v->saved_markers=strcmp(layer,"0")!=0;g_free(layer);}
   map_layers_load(v);
   char *hidden_open=rrclient_database_setting_get("map.layers.sidebar.hidden-expanded");
   v->hidden_layers_expanded=hidden_open && !strcmp(hidden_open,"1");
   g_free(hidden_open);
   v->cache_status_tick=g_timeout_add_seconds(30,map_cache_status_refresh,v);
   map_aurora_load_cache(v);
   map_drap_load_cache(v);
   map_alerts_load_cache(v);
   v->alerts_refresh=g_timeout_add_seconds(60,map_alerts_refresh,NULL);
   (void)map_alerts_refresh(NULL);
   map_metar_load_cache();
   map_iono_load_cache();
   for(guint i=0;i<2;i++)map_iono_model_start(i,TRUE);
   v->iono_model_timer=g_timeout_add_seconds(60,map_iono_model_refresh,NULL);
   (void)map_iono_model_refresh(NULL);
   v->iono_timer=g_timeout_add_seconds(60,map_iono_refresh,NULL);
   (void)map_iono_refresh(NULL);
   v->metar_refresh=g_timeout_add_seconds(60,map_metar_refresh,NULL);
   (void)map_metar_refresh(NULL);
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      map_tle_load_cache(v,group);
      map_omm_load_cache(v,group);
   }
   v->tle_timer=g_timeout_add_seconds(300,map_tle_refresh,NULL);
   v->satellite_pass_tick=g_timeout_add_seconds(120,map_sgp4_pass_refresh,v);
   v->satnogs_timer=g_timeout_add_seconds(300,map_satnogs_refresh,NULL);
   (void)map_satnogs_refresh(NULL);
   map_amsat_load_cache(v);
   v->amsat_timer=g_timeout_add_seconds(300,map_amsat_refresh,NULL);
   (void)map_amsat_refresh(NULL);
   v->satellite_alert_tick=g_timeout_add_seconds(30,map_sat_alerts_tick,v);
   (void)map_tle_refresh(NULL);
   v->iss_refresh_tick=g_timeout_add_seconds(30,map_iss_refresh,NULL);
   (void)map_iss_refresh(NULL);
   map_sea_points_load_cache(v);
   v->sea_points_tick=g_timeout_add_seconds(60,map_sea_points_refresh,NULL);
   (void)map_sea_points_refresh(NULL);
   map_psk_load_cache(v);
   v->psk_timer=g_timeout_add_seconds(60,map_psk_refresh,NULL);
   (void)map_psk_refresh(NULL);
   map_pota_load_cache();
   v->pota_timer=g_timeout_add_seconds(60,map_pota_refresh,NULL);
   (void)map_pota_refresh(NULL);
   map_quakes_load_cache();
   map_eonet_load_cache(v);
   v->eonet_timer=g_timeout_add_seconds(60,map_eonet_refresh,NULL);
   (void)map_eonet_refresh(NULL);
   v->quakes_timer=g_timeout_add_seconds(60,map_quakes_refresh,NULL);
   (void)map_quakes_refresh(NULL);
   for(guint i=0;i<G_N_ELEMENTS(map_wms_sources);i++)map_wms_load_cache(v,i);
   v->wms_timer=g_timeout_add_seconds(60,map_wms_refresh,NULL);
   (void)map_wms_refresh(NULL);
   v->drap_refresh=g_timeout_add_seconds(60,map_drap_refresh,NULL);
   (void)map_drap_refresh(NULL);
   v->aurora_refresh=g_timeout_add_seconds(60,map_aurora_refresh,NULL);
   (void)map_aurora_refresh(NULL);
   /* First use: visible in the bottom-right. After that, keep both the
    * user's free-drag position and their open/closed preference. */
   v->legend_visible = TRUE;
   v->legend_x = 1.;
   v->legend_y = 1.;
   v->label_scale = 1.;
   v->spot_line_width = 1.5;
   v->marker_scale = 1.;
   char *spot_line_setting=rrclient_database_setting_get(MAP_SPOT_LINE_WIDTH_KEY);
   if(spot_line_setting) {
      char *end=NULL;
      double value=g_ascii_strtod(spot_line_setting,&end);
      if(end!=spot_line_setting && !*end && isfinite(value) &&
         value>=.25 && value<=16.)v->spot_line_width=value;
      g_free(spot_line_setting);
   }
   char *marker_setting=rrclient_database_setting_get(MAP_MARKER_SCALE_KEY);
   if(marker_setting) {
      char *end=NULL;
      long percent=strtol(marker_setting,&end,10);
      if(end!=marker_setting && !*end && percent>=15 && percent<=200)
         v->marker_scale=percent/100.;
      g_free(marker_setting);
   }
   char *label_setting = rrclient_database_setting_get(MAP_LABEL_SIZE_KEY);
   if (label_setting) {
      char *end = NULL;
      long percent = strtol(label_setting, &end, 10);
      if (end != label_setting && !*end && percent >= MAP_LABEL_MIN && percent <= MAP_LABEL_MAX)
         v->label_scale = percent / 100.;
      g_free(label_setting);
   }
   char *legend_settings = rrclient_database_setting_get(MAP_LEGEND_SETTINGS_KEY);
   if (legend_settings) {
      unsigned shown=0,corner=1;
      double x=0.,y=0.;
      if(sscanf(legend_settings,"%u %lf %lf",&shown,&x,&y)==3 &&
         isfinite(x) && isfinite(y) &&
         x>=0. && x<=1. && y>=0. && y<=1.) {
         v->legend_visible=shown!=0;
         v->legend_x=x;
         v->legend_y=y;
      } else if(sscanf(legend_settings,"%u %u",&shown,&corner)==2 &&
                corner<4) {
         /* The retired corner selector no longer controls placement.
          * Preserve its visibility choice, but start the draggable legend
          * bottom-right until the user puts it somewhere else. */
         v->legend_visible=shown!=0;
         v->legend_x=1.;
         v->legend_y=1.;
      }
      g_free(legend_settings);
   }
   v->decodes_visible = TRUE;
   v->decodes_width = 295;
   v->layers_visible = TRUE;
   v->layers_width = 335;
   char *layers_open=rrclient_database_setting_get("map.layers.sidebar.visible");
   if(layers_open){v->layers_visible=strcmp(layers_open,"0")!=0;g_free(layers_open);}
   char *layers_size=rrclient_database_setting_get("map.layers.sidebar.width");
   if(layers_size) {
      char *end=NULL;
      gint64 saved=g_ascii_strtoll(layers_size,&end,10);
      if(end!=layers_size && !*end && saved>=180 && saved<=1200)
         v->layers_width=(gint)saved;
      g_free(layers_size);
   }
   v->receiver_sources_mask = rr_sdr_sources_load();
   v->hide_unlocated = TRUE;
   v->zoom = 1.;
   map_sat_alerts_load(v);
   v->satellite_visible_ids=g_hash_table_new_full(
         g_int64_hash,g_int64_equal,g_free,NULL);
   char *horizon_setting=rrclient_database_setting_get(MAP_SAT_HORIZON_KEY);
   v->satellite_above_horizon=horizon_setting && !strcmp(horizon_setting,"1");
   g_free(horizon_setting);
   char *elevation_setting=rrclient_database_setting_get(MAP_SAT_MIN_ELEVATION_KEY);
   if(elevation_setting) {
      char *end=NULL;
      long elevation=strtol(elevation_setting,&end,10);
      if(end!=elevation_setting && !*end && elevation>=0 && elevation<=90)
         v->satellite_min_elevation=(guint)elevation;
      g_free(elevation_setting);
   }
   char *visible_ids=rrclient_database_setting_get(MAP_SAT_VISIBLE_KEY);
   if(visible_ids) {
      gchar **tokens=g_strsplit(visible_ids,",",-1);
      for(guint i=0;tokens[i];i++) {
         char *end=NULL;
         guint64 id=g_ascii_strtoull(tokens[i],&end,10);
         if(end!=tokens[i] && !*end && id>0 && id<1000000000ULL)
            map_sat_visible_set(v,id,TRUE);
      }
      g_strfreev(tokens);
      g_free(visible_ids);
   }
   v->satellite_selected=25544; /* ISS; selection is persistent. */
   char *sat_setting=rrclient_database_setting_get("map.satellite.norad");
   if(sat_setting && *sat_setting) {
      char *end=NULL;
      guint64 id=g_ascii_strtoull(sat_setting,&end,10);
      if(end!=sat_setting && !*end && id>0 && id<1000000000ULL)
         v->satellite_selected=id;
   }
   g_free(sat_setting);
   g_strlcpy(v->follow_target,"auto",sizeof(v->follow_target));
   char *follow_setting=rrclient_database_setting_get("map.follow.target");
   if(follow_setting && *follow_setting)
      g_strlcpy(v->follow_target,follow_setting,sizeof(v->follow_target));
   g_free(follow_setting);
   follow_setting=rrclient_database_setting_get("map.follow.enabled");
   v->follow_rig=follow_setting && !strcmp(follow_setting,"1");
   g_free(follow_setting);
   map_user_markers_load();
   rr_map_store_open(&v->store, NULL);
   if (v->store.spots) {
      retention_schedule(NULL);
      v->retention_tick = g_timeout_add_seconds(3600, retention_schedule, NULL);
   }
   open_dataset(v, 0);
   open_dataset(v, 1);
   map_timezone_cache_probe(v);
   map_timezone_fetch(v);
   v->token = event_on_message_domain_token(RR_LOCAL_MODEM_DECODE, decoded, NULL, "gtk");
   v->watch_token = event_on_domain_token(RR_WATCH_CALLSIGN_EVENT, map_watch_event, NULL, "gtk");
   v->receiver_token = event_on_message_domain_token("client.ui.receiver.snapshot", map_receiver_snapshot, NULL, "gtk");
   v->receiver_catalog_token = event_on_message_domain_token("client.receiver-directory.changed", map_receiver_catalog_changed, NULL, "gtk");
   v->receiver_sources_token = event_on_message_domain_token("client.receiver.sources.changed", map_receiver_sources_changed, NULL, "gtk");
   v->receiver_refresh = g_timeout_add_seconds(120, map_receiver_refresh, NULL);
   /* Connection state changes are not necessarily directory catalog changes. */
   v->receiver_status_tick = g_timeout_add_seconds(1, map_receiver_status_tick, NULL);
   map_receiver_request();
   v->locator_token = event_on_binary_domain_token(RRCLIENT_LOCATOR_SNAPSHOT_EVENT, map_locator_snapshot, NULL, "gtk");
   v->locator_tick = g_timeout_add_seconds(15, map_locator_request, NULL);
   /* The directory may hold several thousand receivers: scanning every
    * second makes input handling and popup dismissal sluggish. */
   v->follow_tick = g_timeout_add_seconds(5,map_follow_refresh,v);
   v->aging_tick = g_timeout_add_seconds(60, age_redraw, NULL);
   map_station_reload(v);
}
static void map_page_destroyed(GtkWidget *widget, gpointer unused) {
   (void)widget;
   (void)unused;
   if (map_view.decode_refresh_source) {
      g_source_remove(map_view.decode_refresh_source);
      map_view.decode_refresh_source = 0;
   }
   map_view.page = NULL;
   map_view.canvas = NULL;
   map_view.decodes_view = NULL;
   map_view.decodes_paned = NULL;
   map_view.decodes_panel = NULL;
   map_view.layers_paned = NULL;
   map_view.layers_toggle = NULL;
   map_view.layers_positioned = FALSE;
   map_view.layers_window = NULL;
   map_view.layers_scroll = NULL;
   map_view.decodes_toggle = NULL;
   map_view.legend_quick_toggle = NULL;
   map_view.measure_toggle = NULL;
   map_view.follow_combo = NULL;
   map_view.follow_combo_handler = 0;
   map_view.follow_button = NULL;
   map_view.measure_panel = NULL;
   map_view.measure_status = NULL;
   map_view.measure_list = NULL;
   map_view.measure_store = NULL;
   map_view.measure_active = FALSE;
   map_view.measure_points = 0;
   map_view.legend_settings_toggle = NULL;
   map_view.decodes_positioned = FALSE;
   map_view.layer_list = NULL;
   map_view.aurora_status = NULL;
   map_view.drap_status = NULL;
   map_view.dataset_notice = NULL;
   map_view.dataset_label = NULL;
   map_view.dragging = FALSE;
   map_view.legend_dragging = FALSE;
}
static void map_legend_save(MapView *v) {
   char data[80];
   g_snprintf(data,sizeof(data),"%u %.6f %.6f",
      v->legend_visible?1u:0u,CLAMP(v->legend_x,0.,1.),
      CLAMP(v->legend_y,0.,1.));
   (void)rrclient_database_setting_set(MAP_LEGEND_SETTINGS_KEY, data);
}
static void map_legend_toggled(GtkToggleButton *toggle, gpointer user) {
   MapView *v = user;
   gboolean visible = gtk_toggle_button_get_active(toggle);
   /* Both controls change the same persisted preference. Keep them in sync
    * without dispatching a duplicate update from the mirrored toggle. */
   if(v->legend_quick_toggle && GTK_WIDGET(toggle)!=v->legend_quick_toggle &&
      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(v->legend_quick_toggle))!=visible)
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->legend_quick_toggle),visible);
   if(v->legend_settings_toggle && GTK_WIDGET(toggle)!=v->legend_settings_toggle &&
      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(v->legend_settings_toggle))!=visible)
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->legend_settings_toggle),visible);
   if(v->legend_visible==visible)return;
   v->legend_visible=visible;
   map_legend_save(v);
   if(visible)
      rr_space_weather_refresh(v->layer_refresh_min[MAP_KP],
                               v->layer_refresh_min[MAP_XRAY]);
   if(v->canvas)gtk_widget_queue_draw(v->canvas);
}
/* Preserve the visible feed width across hide/show and map page recreation. */
static void map_decodes_splitter_positioned(GObject *object, GParamSpec *pspec, gpointer user) {
   (void)pspec;
   MapView *v = user;
   if (!v->decodes_positioned || !v->decodes_visible) {
      return;
   }
   gint width = gtk_widget_get_allocated_width(GTK_WIDGET(object));
   gint panel = width - gtk_paned_get_position(GTK_PANED(object));
   if (width > 100 && panel >= 120) {
      v->decodes_width = panel;
   }
}
static void map_decodes_splitter_allocate(GtkWidget *widget, GdkRectangle *allocation, gpointer user) {
   MapView *v = user;
   if (v->decodes_positioned || !v->decodes_visible || allocation->width < 150) {
      return;
   }
   v->decodes_positioned = TRUE;
   gtk_paned_set_position(GTK_PANED(widget), MAX(1, allocation->width - MIN(v->decodes_width, allocation->width - 1)));
}
static void map_decodes_set_visible(MapView *v, gboolean visible) {
   v->decodes_visible = visible;
   if (v->decodes_panel) {
      if (visible) {
         gtk_widget_show(v->decodes_panel);
         v->decodes_positioned = FALSE;
         /* Restore the previous width after the pane has been allocated. */
         gtk_widget_queue_resize(v->decodes_paned);
      } else {
         gtk_widget_hide(v->decodes_panel);
      }
   }
   if (v->decodes_toggle) {
      gtk_button_set_label(GTK_BUTTON(v->decodes_toggle), visible ? "Hide Decodes" : "Show Decodes");
   }
}
/* Explicit session reset; do not disconnect receivers, reset decoder
 * workers, or remove user markers and map geography. Incoming decodes may
 * immediately repopulate the map after this action. */
static void map_clear_decodes_clicked(GtkButton *button, gpointer user) {
   (void)button;
   MapView *v = user;
   GtkWidget *parent = v->page ? gtk_widget_get_toplevel(v->page) : NULL;
   GtkWidget *confirm = gtk_message_dialog_new(
      GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
      "Clear all decodes from this map session?");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
      "Removes decoded stations, APRS trails, the recent-decodes list and "
      "optional raw decode history. Saved markers and SDR receivers stay. "
      "New incoming decodes will appear normally.");
   gtk_dialog_add_buttons(GTK_DIALOG(confirm), "_Cancel", GTK_RESPONSE_CANCEL,
                          "_Clear Decodes", GTK_RESPONSE_ACCEPT, NULL);
   const gint response = gtk_dialog_run(GTK_DIALOG(confirm));
   gtk_widget_destroy(confirm);
   if (response != GTK_RESPONSE_ACCEPT)
      return;
   if (!rr_map_store_clear_decodes(&v->store)) {
      GtkWidget *error = gtk_message_dialog_new(
         GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL,
         GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
         "Could not clear decode history");
      gtk_dialog_run(GTK_DIALOG(error));
      gtk_widget_destroy(error);
      return;
   }
   /* Refresh immediately, including when the map was previously filtered.
    * No UI timer or in-flight flush should display stale history. */
   v->decode_dirty = FALSE;
   if (v->decode_refresh_source) {
      g_source_remove(v->decode_refresh_source);
      v->decode_refresh_source = 0;
   }
   map_decodes_refresh(v);
   if (v->canvas)
      gtk_widget_queue_draw(v->canvas);
}
static void map_callsign_history_clicked(GtkButton *button, gpointer user) {
   (void)button;
   MapView *v = user;
   GtkWidget *top = v->page ? gtk_widget_get_toplevel(v->page) : NULL;
   rr_gtk_spots_history_show(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, &v->store);
}
static void map_decodes_toggle_clicked(GtkButton *button, gpointer user) {
   (void)button;
   MapView *v = user;
   map_decodes_set_visible(v, !v->decodes_visible);
}
/* Keep the map toolbar compact in GTK logical units. Apply the provider
 * to individual buttons so it does not affect the client's global theme. */
static void map_compact_button(GtkWidget *button) {
   static GtkCssProvider *css;
   if(!css) {
      css=gtk_css_provider_new();
      gtk_css_provider_load_from_data(css,
         /* GTK logical sizes: calmer chrome at 96 DPI without pixel-sized
          * icons that become microscopic under fractional/HiDPI scaling. */
         "button { min-height: 24px; min-width: 0; padding: 2px 6px;"
         " font-size: 9pt; border-radius: 4px; border-width: 1px;"
         " background-image: none; }"
         "button:hover { background-color: alpha(@theme_selected_bg_color, .18); }",
         -1,NULL);
   }
   gtk_style_context_add_provider(gtk_widget_get_style_context(button),
      GTK_STYLE_PROVIDER(css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

/* Constrain the filters to the current monitor's GTK logical workarea.
 * The scroll window owns overflow instead of enlarging the popover. */
/* The map settings menu uses a compact root with drill-down pages: a
 * GTK-native equivalent of the patchbay settings submenus, but capable of
 * hosting actual sliders and controls. No hidden settings or second dialog. */
static void map_settings_goto(GtkButton *button, gpointer user) {
   GtkStack *stack=GTK_STACK(user);
   const char *page=g_object_get_data(G_OBJECT(button),"map-settings-page");
   if(page)gtk_stack_set_visible_child_name(stack,page);
   GtkWidget *popover=gtk_widget_get_ancestor(GTK_WIDGET(button),GTK_TYPE_POPOVER);
   if(popover)gtk_widget_queue_resize(popover);
}
static GtkWidget *map_settings_item(GtkWidget *stack,const char *title,
                                     const char *page) {
   GtkWidget *button=gtk_button_new_with_label(title);
   gtk_widget_set_halign(button,GTK_ALIGN_FILL);
   g_object_set_data(G_OBJECT(button),"map-settings-page",(gpointer)page);
   g_signal_connect(button,"clicked",G_CALLBACK(map_settings_goto),stack);
   return button;
}
static GtkWidget *map_settings_section(GtkWidget *stack,const char *title) {
   GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);
   gtk_container_set_border_width(GTK_CONTAINER(box),7);
   GtkWidget *back=map_settings_item(stack,"‹  Settings","menu");
   gtk_widget_set_halign(back,GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(box),back,FALSE,FALSE,0);
   GtkWidget *heading=gtk_label_new(NULL);
   gchar *markup=g_markup_printf_escaped("<b>%s</b>",title);
   gtk_label_set_markup(GTK_LABEL(heading),markup);
   g_free(markup);
   gtk_label_set_xalign(GTK_LABEL(heading),0.);
   gtk_box_pack_start(GTK_BOX(box),heading,FALSE,FALSE,4);
   return box;
}
static void map_filters_popup_size(GtkWidget *popover,gpointer scroll_widget) {
   GtkWidget *scroll=GTK_WIDGET(scroll_widget);
   GtkStack *stack=g_object_get_data(G_OBJECT(scroll),"map-settings-stack");
   const char *page=stack?gtk_stack_get_visible_child_name(stack):NULL;
   gboolean root=!page||!strcmp(page,"menu");
   GdkDisplay *display=gtk_widget_get_display(popover);
   GdkWindow *window=gtk_widget_get_window(popover);
   GdkMonitor *monitor=window ?
      gdk_display_get_monitor_at_window(display,window) :
      gdk_display_get_primary_monitor(display);
   GdkRectangle work={0,0,800,700};
   if(monitor)gdk_monitor_get_workarea(monitor,&work);
   const gint width=MIN(MAX(240,work.width-48),root?300:440);
   const gint available_height=MAX(170,work.height-120);
   const gint ceiling=MIN(available_height,root?420:520);
   gint minimum=0,natural=0;
   /* A GtkStack does not keep all pages mapped; ask the selected child for
    * its natural height instead of allocating a fixed-height popover to
    * every settings submenu. Only long lists should need vertical scroll. */
   GtkWidget *visible=stack?gtk_stack_get_visible_child(stack):NULL;
   if(visible)gtk_widget_get_preferred_height(visible,&minimum,&natural);
   const gint desired=MAX(minimum,natural)+12;
   const gint height=MIN(ceiling,MAX(1,desired));
   gtk_widget_set_size_request(scroll,width,height);
}
static void map_settings_visible_changed(GObject *stack,GParamSpec *pspec,
                                          gpointer popover) {
   (void)pspec;
   GtkWidget *scroll=g_object_get_data(stack,"map-settings-scroll");
   if(scroll)map_filters_popup_size(GTK_WIDGET(popover),scroll);
}
static void map_settings_popup_show(GtkWidget *popover,gpointer scroll) {
   GtkStack *stack=g_object_get_data(G_OBJECT(scroll),"map-settings-stack");
   const char *page=g_object_get_data(G_OBJECT(popover),"map-settings-open-page");
   if(stack)gtk_stack_set_visible_child_name(stack,page?page:"menu");
   g_object_set_data(G_OBJECT(popover),"map-settings-open-page",NULL);
   map_filters_popup_size(popover,scroll);
}
/* Layers are an independent, reusable floating panel, not a popover page.
 * The list is the ONLY scrollable region: other controls always remain
 * visible. GTK uses logical coordinates across HiDPI and fractional scaling. */
/* Snapshot the full currently visible map viewport with its live layers,
 * distance measurements, listening paths and legend. No desktop pixels,
 * sidebar or transient dialogs are captured; the patchbay shared action
 * provides Copy to Clipboard / Save as PNG with the in-app response UI. */
static GdkPixbuf *map_photo_render(GtkWidget *canvas) {
   if(!GTK_IS_WIDGET(canvas))return NULL;
   const int width=gtk_widget_get_allocated_width(canvas);
   const int height=gtk_widget_get_allocated_height(canvas);
   if(width<=0 || height<=0 || width>8192 || height>8192 ||
      (gint64)width*height>36000000)return NULL;
   cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_RGB24,width,height);
   if(cairo_surface_status(surface)!=CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(surface);
      return NULL;
   }
   cairo_t *cr=cairo_create(surface);
   gtk_widget_draw(canvas,cr);
   cairo_destroy(cr);
   GdkPixbuf *result=gdk_pixbuf_get_from_surface(surface,0,0,width,height);
   cairo_surface_destroy(surface);
   return result;
}
static void map_layers_panel_destroy(GtkWidget *widget,gpointer user) {
   MapView *v=user;
   (void)widget;
   v->layers_window=NULL;
   v->layers_scroll=NULL;
   v->layer_list=NULL;
   v->layer_find=NULL;
   v->alerts_status=NULL;
   v->metar_status=NULL;
   v->quakes_status=NULL;
   for(guint n=0;n<G_N_ELEMENTS(map_wms_sources);n++)v->wms_status[n]=NULL;
}
/* A persistent, resizable map child rather than a transient popup.
 * GTK paned owns the geometry; never set the scroll list's fixed height. */
static void map_layers_sidebar_positioned(GObject *object,
                                          GParamSpec *spec,gpointer data) {
   (void)spec;
   MapView *v=data;
   if(!v->layers_visible || !v->layers_positioned)return;
   const gint width=gtk_widget_get_allocated_width(GTK_WIDGET(object));
   const gint position=gtk_paned_get_position(GTK_PANED(object));
   if(width>240 && position>=180 && position<width-100 &&
      position!=v->layers_width) {
      v->layers_width=position;
      char saved[20];
      g_snprintf(saved,sizeof(saved),"%d",position);
      rrclient_database_setting_set("map.layers.sidebar.width",saved);
   }
}
static void map_layers_sidebar_allocate(GtkWidget *widget,
                                        GdkRectangle *allocation,gpointer data) {
   MapView *v=data;
   if(v->layers_positioned || !v->layers_visible || allocation->width<240)
      return;
   v->layers_positioned=TRUE;
   gtk_paned_set_position(GTK_PANED(widget),
      MIN(v->layers_width,MAX(180,allocation->width-120)));
}
static void map_layers_sidebar_visible(MapView *v,gboolean visible) {
   v->layers_visible=visible;
   if(v->layers_window) {
      gtk_widget_set_no_show_all(v->layers_window,!visible);
      if(visible) {
         gtk_widget_show(v->layers_window);
         v->layers_positioned=FALSE;
         if(v->layers_paned)gtk_widget_queue_resize(v->layers_paned);
         /* Reopening is a fresh browse, not a continuation of the last
          * long scroll down to the "planned" providers. */
         if(GTK_IS_SCROLLED_WINDOW(v->layers_scroll)) {
            GtkAdjustment *adjust=gtk_scrolled_window_get_vadjustment(
               GTK_SCROLLED_WINDOW(v->layers_scroll));
            gtk_adjustment_set_value(adjust,gtk_adjustment_get_lower(adjust));
         }
      } else gtk_widget_hide(v->layers_window);
   }
   if(GTK_IS_TOGGLE_BUTTON(v->layers_toggle) &&
      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(v->layers_toggle))!=visible)
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->layers_toggle),visible);
   rrclient_database_setting_set("map.layers.sidebar.visible",visible?"1":"0");
}
static void map_layers_toolbar_clicked(GtkToggleButton *button,gpointer data) {
   MapView *v=data;
   map_layers_sidebar_visible(v,gtk_toggle_button_get_active(button));
}
static void map_layers_sidebar_close(GtkButton *button,gpointer data) {
   (void)button;
   map_layers_sidebar_visible(data,FALSE);
}
static GtkWidget *map_layers_sidebar_new(MapView *v) {
   GtkWidget *window=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
   v->layers_window=window;
   gtk_widget_set_size_request(window,180,-1);
   gtk_widget_set_hexpand(window,FALSE);
   gtk_widget_set_vexpand(window,TRUE);
   g_signal_connect(window,"destroy",G_CALLBACK(map_layers_panel_destroy),v);
   g_signal_connect(window,"scroll-event",
      G_CALLBACK(map_layers_window_scroll),v);
   GtkWidget *panel=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
   gtk_container_set_border_width(GTK_CONTAINER(panel),8);
   gtk_widget_set_vexpand(panel,TRUE);
   gtk_box_pack_start(GTK_BOX(window),panel,TRUE,TRUE,0);
   GtkWidget *header=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   GtkWidget *title=gtk_label_new(NULL);
   gtk_label_set_markup(GTK_LABEL(title),"<b>Layers &amp; overlays</b>");
   gtk_label_set_xalign(GTK_LABEL(title),0.);
   gtk_widget_set_hexpand(title,TRUE);
   gtk_box_pack_start(GTK_BOX(header),title,TRUE,TRUE,0);
   GtkWidget *close=gtk_button_new_from_icon_name(
      "window-close-symbolic",GTK_ICON_SIZE_MENU);
   gtk_button_set_relief(GTK_BUTTON(close),GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(close,"Hide Layers sidebar");
   g_signal_connect(close,"clicked",G_CALLBACK(map_layers_sidebar_close),v);
   gtk_box_pack_end(GTK_BOX(header),close,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(panel),header,FALSE,FALSE,0);
   GtkWidget *find=gtk_search_entry_new();
   v->layer_find=find;
   gtk_entry_set_placeholder_text(GTK_ENTRY(find),"Find layers…");
   gtk_widget_set_tooltip_text(find,"Find layers in both sections; checkboxes toggle in place, drag across the divider to hide or restore");
   g_signal_connect(find,"changed",G_CALLBACK(map_layer_find_changed),v);
   gtk_box_pack_start(GTK_BOX(panel),find,FALSE,FALSE,0);
   /* Reserve vertical space for browsing layers, not always-visible
    * global sliders. Their values and callbacks are unchanged. */
   GtkWidget *display=gtk_expander_new("Display options");
   GtkWidget *display_options=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
   gtk_container_add(GTK_CONTAINER(display),display_options);
   gtk_box_pack_start(GTK_BOX(panel),display,FALSE,FALSE,0);
   GtkWidget *line_label=gtk_label_new("Spot / trail line thickness");
   gtk_label_set_xalign(GTK_LABEL(line_label),0.);
   gtk_box_pack_start(GTK_BOX(display_options),line_label,FALSE,FALSE,0);
   GtkWidget *line_slider=gtk_scale_new_with_range(
      GTK_ORIENTATION_HORIZONTAL,.25,16.,.25);
   gtk_scale_set_digits(GTK_SCALE(line_slider),2);
   gtk_scale_set_value_pos(GTK_SCALE(line_slider),GTK_POS_RIGHT);
   gtk_range_set_value(GTK_RANGE(line_slider),v->spot_line_width);
   g_signal_connect(line_slider,"scroll-event",
      G_CALLBACK(map_layer_control_scroll),NULL);
   gtk_widget_set_tooltip_text(line_slider,
      "Line width in logical map units for locally heard paths and APRS trails.");
   g_signal_connect(line_slider,"value-changed",
      G_CALLBACK(map_spot_line_width_changed),v);
   gtk_box_pack_start(GTK_BOX(display_options),line_slider,FALSE,FALSE,0);
   GtkWidget *marker_label=gtk_label_new("Marker scale");
   gtk_label_set_xalign(GTK_LABEL(marker_label),0.);
   gtk_box_pack_start(GTK_BOX(display_options),marker_label,FALSE,FALSE,0);
   GtkWidget *marker_slider=gtk_scale_new_with_range(
      GTK_ORIENTATION_HORIZONTAL,15,200,5);
   gtk_scale_set_digits(GTK_SCALE(marker_slider),0);
   gtk_scale_set_value_pos(GTK_SCALE(marker_slider),GTK_POS_RIGHT);
   gtk_range_set_value(GTK_RANGE(marker_slider),round(v->marker_scale*100.));
   g_signal_connect(marker_slider,"scroll-event",
      G_CALLBACK(map_layer_control_scroll),NULL);
   gtk_widget_set_tooltip_text(marker_slider,
      "Scale decoder, APRS, saved-marker and SDR receiver symbols (15–200%).");
   g_signal_connect(marker_slider,"value-changed",
      G_CALLBACK(map_marker_scale_changed),v);
   gtk_box_pack_start(GTK_BOX(display_options),marker_slider,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(panel),
      gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),FALSE,FALSE,4);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   v->layers_scroll=scroll;
   gtk_widget_set_vexpand(scroll,TRUE);
   gtk_widget_set_valign(scroll,GTK_ALIGN_FILL);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),120);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
      GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll),TRUE);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll),FALSE);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll),FALSE);
   v->layer_list=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
   gtk_container_add(GTK_CONTAINER(scroll),v->layer_list);
   gtk_box_pack_start(GTK_BOX(panel),scroll,TRUE,TRUE,0);
   map_layers_rebuild(v);
   gtk_widget_show_all(window);
   /* A previously scrolled sidebar can retain a near-bottom adjustment
    * through reconstruction, making only the final Planned section visible.
    * Open it from the first actual layer every time. */
   GtkAdjustment *adjust=gtk_scrolled_window_get_vadjustment(
      GTK_SCROLLED_WINDOW(scroll));
   gtk_adjustment_set_value(adjust,gtk_adjustment_get_lower(adjust));
   return window;
}
static gboolean map_settings_button_press(GtkWidget *button,GdkEventButton *event,
                                          gpointer user) {
   (void)event;
   gtk_popover_set_relative_to(GTK_POPOVER(user),button);
   return FALSE;
}
/* Tiny embedded legend/key pictogram, independent of icon theme and SVG
 * loader availability: three colored spots with their legend strokes. */
/* Draw a miniature ruler rather than depending on the host icon theme. */
static gboolean map_measure_icon_draw(GtkWidget *widget,cairo_t *cr,gpointer user) {
   (void)user;
   const double x=(gtk_widget_get_allocated_width(widget)-16.)/2.;
   const double y=(gtk_widget_get_allocated_height(widget)-16.)/2.;
   cairo_save(cr);
   cairo_translate(cr,x,y);
   cairo_rotate(cr,-M_PI/5.);
   cairo_set_line_width(cr,1.4);
   cairo_set_source_rgb(cr,.88,.90,.94);
   cairo_rectangle(cr,-1.,3.,18.,9.);
   cairo_stroke(cr);
   for(int i=0;i<6;i++) {
      cairo_move_to(cr,1.+i*2.8,3.);
      cairo_line_to(cr,1.+i*2.8,i%2?6.:8.);
   }
   cairo_stroke(cr);
   cairo_restore(cr);
   return FALSE;
}
static gboolean map_legend_icon_draw(GtkWidget *widget,cairo_t *cr,gpointer user) {
   (void)user;
   const double dx=(gtk_widget_get_allocated_width(widget)-16.)*.5;
   const double dy=(gtk_widget_get_allocated_height(widget)-16.)*.5;
   const double colors[3][3]={{.94,.63,.21},{.33,.77,.91},{.54,.85,.40}};
   cairo_save(cr);
   cairo_translate(cr,dx,dy);
   for(int i=0;i<3;i++) {
      double y=3.+i*5.;
      cairo_new_path(cr);
      cairo_set_source_rgb(cr,colors[i][0],colors[i][1],colors[i][2]);
      cairo_arc(cr,3.3,y,1.8,0.,2.*M_PI);
      cairo_fill(cr);
      cairo_new_path(cr);
      cairo_set_source_rgba(cr,.88,.91,.94,.94);
      cairo_set_line_width(cr,1.5);
      cairo_move_to(cr,7.5,y);
      cairo_line_to(cr,14.,y);
      cairo_stroke(cr);
   }
   cairo_restore(cr);
   return FALSE;
}
void rr_gtk_map_show(void) {
   MapView *v = &map_view;
   rr_gtk_map_init();
   extern GtkWidget *main_notebook;
   if (!GTK_IS_NOTEBOOK(main_notebook)) {
      return;
   }
   if (v->page) {
      int index = gtk_notebook_page_num(GTK_NOTEBOOK(main_notebook), v->page);
      if (index >= 0) {
         gtk_notebook_set_current_page(GTK_NOTEBOOK(main_notebook), index);
         return;
      }
      /* The main notebook was recreated; never reuse a page belonging to it. */
      v->page = NULL;
      v->canvas = NULL;
   }
   v->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
   v->dataset_notice = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   v->dataset_label = gtk_label_new(NULL);
   gtk_label_set_xalign(GTK_LABEL(v->dataset_label), 0);
   gtk_label_set_line_wrap(GTK_LABEL(v->dataset_label), TRUE);
   gtk_widget_set_hexpand(v->dataset_label, TRUE);
   gtk_box_pack_start(GTK_BOX(v->dataset_notice), v->dataset_label, TRUE, TRUE, 4);
   GtkWidget *install = gtk_button_new_with_label("Install/Repair maps");
   gtk_widget_set_tooltip_text(install, "Download both Natural Earth scales system-wide or to your home directory");
   g_signal_connect(install, "clicked", G_CALLBACK(map_dataset_install_clicked), NULL);
   gtk_box_pack_end(GTK_BOX(v->dataset_notice), install, FALSE, FALSE, 2);
   GtkWidget *help = gtk_button_new_with_label("How to fix");
   g_signal_connect(help, "clicked", G_CALLBACK(map_dataset_help), NULL);
   gtk_box_pack_end(GTK_BOX(v->dataset_notice), help, FALSE, FALSE, 2);
   GtkWidget *retry = gtk_button_new_with_label("Recheck map data");
   g_signal_connect(retry, "clicked", G_CALLBACK(map_dataset_recheck), NULL);
   gtk_box_pack_end(GTK_BOX(v->dataset_notice), retry, FALSE, FALSE, 2);
   gtk_box_pack_start(GTK_BOX(v->page), v->dataset_notice, FALSE, FALSE, 2);
   g_object_set_data(G_OBJECT(v->page), "rr-tab-hidden", GINT_TO_POINTER(1));
   g_object_set_data(G_OBJECT(v->page), "rr-main-zoom", GINT_TO_POINTER(1));
   g_signal_connect(v->page, "destroy", G_CALLBACK(map_page_destroyed), NULL);
   GtkWidget *options = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
   gtk_container_set_border_width(GTK_CONTAINER(options), 2);
   GtkWidget *lookup = gtk_button_new_with_label("Place Marker");
   gtk_widget_set_tooltip_text(lookup,
      "Create a persistent marker using a label, symbol and grid or coordinates");
   g_signal_connect(lookup,"clicked",
                    G_CALLBACK(map_place_marker_button_clicked),NULL);
   gtk_box_pack_start(GTK_BOX(options), lookup, FALSE, FALSE, 1);
   GtkWidget *query=gtk_button_new_with_label("Spatial Query");
   gtk_widget_set_tooltip_text(query,"Search reception history by geographic radius, time and attributes");
   g_signal_connect(query,"clicked",G_CALLBACK(map_query_button_clicked),NULL);
   gtk_box_pack_start(GTK_BOX(options),query,FALSE,FALSE,1);
   GtkWidget *history = gtk_button_new_with_label("Spots DB");
   gtk_widget_set_tooltip_text(history, "Configure persistent spots.sqlite3 retention, size, and recent decode history");
   g_signal_connect(history, "clicked", G_CALLBACK(map_history_clicked), NULL);
   gtk_box_pack_start(GTK_BOX(options), history, FALSE, FALSE, 1);
   GtkWidget *callbook = gtk_button_new_with_label("Callsign History");
   gtk_widget_set_tooltip_text(callbook, "View last heard/CQ, manage callsign notes and local QSO records");
   g_signal_connect(callbook, "clicked", G_CALLBACK(map_callsign_history_clicked), v);
   gtk_box_pack_start(GTK_BOX(options), callbook, FALSE, FALSE, 1);
   GtkWidget *clear_decodes = gtk_button_new_with_label("Clear Decodes");
   gtk_widget_set_tooltip_text(clear_decodes,
      "Clear stored decoded markers, APRS trails and recent-decodes feed without disconnecting the SDR");
   g_signal_connect(clear_decodes, "clicked",
                    G_CALLBACK(map_clear_decodes_clicked), v);
   gtk_box_pack_start(GTK_BOX(options), clear_decodes, FALSE, FALSE, 1);
   GtkWidget *follow_combo=gtk_combo_box_text_new();
   v->follow_combo=follow_combo;
   gtk_widget_set_tooltip_text(follow_combo,"Map reference radio; does not affect CAT or PTT");
   gtk_box_pack_start(GTK_BOX(options),follow_combo,FALSE,FALSE,1);
   v->follow_combo_handler=g_signal_connect(
      follow_combo,"changed",G_CALLBACK(map_follow_select),v);
   GtkWidget *follow_button=gtk_button_new_with_label(v->follow_rig?"Following":"Follow");
   v->follow_button=follow_button;
   gtk_widget_set_tooltip_text(follow_button,"Track selected receiver; drag to pause, click Resume to continue");
   g_signal_connect(follow_button,"clicked",G_CALLBACK(map_follow_clicked),v);
   gtk_box_pack_start(GTK_BOX(options),follow_button,FALSE,FALSE,1);
   map_follow_refresh(v);

   GtkWidget *filters_button = gtk_menu_button_new();
   GtkWidget *filters_label = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
   GtkWidget *filters_gear = gtk_image_new_from_icon_name("emblem-system-symbolic", GTK_ICON_SIZE_BUTTON);
   GtkWidget *filters_text = gtk_label_new("Settings");
   gtk_box_pack_start(GTK_BOX(filters_label), filters_gear, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(filters_label), filters_text, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(filters_button), filters_label);
   gtk_widget_show_all(filters_label);
   gtk_widget_set_tooltip_text(filters_button, "Map settings: layers, decodes, appearance and map data");
   GtkWidget *filters_popover = gtk_popover_new(filters_button);
   GtkWidget *settings_stack=gtk_stack_new();
   gtk_stack_set_transition_type(GTK_STACK(settings_stack),GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
   gtk_stack_set_transition_duration(GTK_STACK(settings_stack),150);
   gtk_stack_set_hhomogeneous(GTK_STACK(settings_stack),FALSE);
   gtk_stack_set_vhomogeneous(GTK_STACK(settings_stack),FALSE);
   GtkWidget *settings_menu=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
   gtk_container_set_border_width(GTK_CONTAINER(settings_menu),8);
   GtkWidget *menu_title=gtk_label_new("Map settings");
   gtk_label_set_xalign(GTK_LABEL(menu_title),0.);
   gtk_box_pack_start(GTK_BOX(settings_menu),menu_title,FALSE,FALSE,3);
   const struct {const char *title,*page;} settings_items[]={
      {"Decodes & filters  ›","decodes"},
      {"Appearance & legend  ›","appearance"},
      {"Map data & conditions  ›","data"}
   };
   for(guint i=0;i<G_N_ELEMENTS(settings_items);i++)
      gtk_box_pack_start(GTK_BOX(settings_menu),
         map_settings_item(settings_stack,settings_items[i].title,settings_items[i].page),
         FALSE,FALSE,0);
   gtk_stack_add_named(GTK_STACK(settings_stack),settings_menu,"menu");

   GtkWidget *decodes_page=map_settings_section(settings_stack,"Decodes & filters");
   GtkWidget *appearance_page=map_settings_section(settings_stack,"Appearance & legend");
   GtkWidget *data_page=map_settings_section(settings_stack,"Map data & conditions");
   GtkWidget *distance_row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
   gtk_box_pack_start(GTK_BOX(distance_row),
      gtk_label_new("Distance units"),FALSE,FALSE,0);
   GtkWidget *distance_units=gtk_combo_box_text_new();
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(distance_units),"Miles");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(distance_units),"Metric (km / m)");
   gtk_combo_box_set_active(GTK_COMBO_BOX(distance_units),v->measure_metric?1:0);
   g_signal_connect(distance_units,"changed",
      G_CALLBACK(map_measure_units_changed),v);
   gtk_box_pack_end(GTK_BOX(distance_row),distance_units,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(appearance_page),distance_row,FALSE,FALSE,3);
   GtkWidget *font_label = gtk_label_new("Map label size");
   gtk_widget_set_halign(font_label, GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(appearance_page), font_label, FALSE, FALSE, 0);
   GtkWidget *font_slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, MAP_LABEL_MIN, MAP_LABEL_MAX, 5);
   gtk_scale_set_digits(GTK_SCALE(font_slider), 0);
   gtk_scale_set_value_pos(GTK_SCALE(font_slider), GTK_POS_RIGHT);
   gtk_range_set_value(GTK_RANGE(font_slider), round(v->label_scale * 100.));
   gtk_widget_set_size_request(font_slider, 140, -1);
   gtk_widget_set_tooltip_text(font_slider, "Scale all map labels without changing geographic zoom (75–250%). Saved per client.");
   g_signal_connect(font_slider, "value-changed", G_CALLBACK(map_label_size_changed), v);
   gtk_box_pack_start(GTK_BOX(appearance_page), font_slider, FALSE, FALSE, 0);
   GtkWidget *cq = gtk_check_button_new_with_label("CQ Only");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cq), v->cq_only);
   gtk_widget_set_tooltip_text(cq, "Filter both map markers and recent decodes to CQ calls");
   g_signal_connect(cq, "toggled", G_CALLBACK(cq_toggled), NULL);
   gtk_box_pack_start(GTK_BOX(decodes_page), cq, FALSE, FALSE, 0);
   GtkWidget *hide = gtk_check_button_new_with_label("Hide unlocated");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hide), v->hide_unlocated);
   gtk_widget_set_tooltip_text(hide, "Hide decodes without an explicit grid or APRS position");
   g_signal_connect(hide, "toggled", G_CALLBACK(hide_unlocated_toggled), NULL);
   gtk_box_pack_start(GTK_BOX(decodes_page), hide, FALSE, FALSE, 0);
   GtkWidget *log = gtk_check_button_new_with_label("Log all decodes");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(log), rr_map_log_all_decodes(&v->store));
   gtk_widget_set_tooltip_text(log, "Full raw decoder logging (opt-in, stored in spots.sqlite3)");
   g_signal_connect(log, "toggled", G_CALLBACK(log_toggled), NULL);
   gtk_box_pack_start(GTK_BOX(decodes_page), log, FALSE, FALSE, 0);
   GtkWidget *utc_time=gtk_check_button_new_with_label("Use UTC time");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(utc_time),v->spots_use_utc);
   gtk_widget_set_tooltip_text(utc_time,
      "Show UTC instead of local time in decoded station spot details. Relative ages are unchanged.");
   g_signal_connect(utc_time,"toggled",G_CALLBACK(map_spot_time_toggled),NULL);
   gtk_box_pack_start(GTK_BOX(decodes_page),utc_time,FALSE,FALSE,0);
   GtkWidget *legend_toggle = gtk_check_button_new_with_label("Show map legend");
   v->legend_settings_toggle=legend_toggle;
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(legend_toggle), v->legend_visible);
   gtk_widget_set_tooltip_text(legend_toggle, "Draw the RF-band color and decode-shape legend over the map");
   g_signal_connect(legend_toggle, "toggled", G_CALLBACK(map_legend_toggled), v);
   gtk_box_pack_start(GTK_BOX(appearance_page), legend_toggle, FALSE, FALSE, 0);
   GtkWidget *legend_hint=gtk_label_new(
      "Drag the legend to reposition it. Double-click to minimize it to the map icon.");
   gtk_label_set_xalign(GTK_LABEL(legend_hint),0.);
   gtk_label_set_line_wrap(GTK_LABEL(legend_hint),TRUE);
   gtk_box_pack_start(GTK_BOX(appearance_page),legend_hint,FALSE,FALSE,0);
   gtk_stack_add_named(GTK_STACK(settings_stack),decodes_page,"decodes");
   gtk_stack_add_named(GTK_STACK(settings_stack),appearance_page,"appearance");

   GtkWidget *map_data=gtk_button_new_with_label("Install / repair map data…");
   gtk_widget_set_tooltip_text(map_data,
      "Manage the Natural Earth map datasets and storage location");
   g_signal_connect(map_data,"clicked",G_CALLBACK(map_dataset_install_clicked),NULL);
   gtk_box_pack_start(GTK_BOX(data_page),map_data,FALSE,FALSE,0);
   v->aurora_status=gtk_label_new(NULL);
   gtk_label_set_xalign(GTK_LABEL(v->aurora_status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(v->aurora_status),TRUE);
   gtk_box_pack_start(GTK_BOX(data_page),v->aurora_status,FALSE,FALSE,2);
   map_aurora_status_update(v);
   v->drap_status=gtk_label_new(NULL);
   gtk_label_set_xalign(GTK_LABEL(v->drap_status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(v->drap_status),TRUE);
   gtk_box_pack_start(GTK_BOX(data_page),v->drap_status,FALSE,FALSE,2);
   map_drap_status_update(v);
   gtk_stack_add_named(GTK_STACK(settings_stack),data_page,"data");
   gtk_stack_set_visible_child_name(GTK_STACK(settings_stack),"menu");
   /* A single scroll surface contains whichever submenu is currently
    * visible. No nested scrollers or giant all-settings popup. */
   GtkWidget *filters_scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(filters_scroll),
      GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_overlay_scrolling(
      GTK_SCROLLED_WINDOW(filters_scroll),TRUE);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(filters_scroll),FALSE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(filters_scroll),1);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(filters_scroll),FALSE);
   /* The scroller itself owns the maximum extent; no horizontal adjustments
    * can become visible even when themes increase control minimum widths. */
   gtk_container_add(GTK_CONTAINER(filters_scroll),settings_stack);
   gtk_container_add(GTK_CONTAINER(filters_popover),filters_scroll);
   g_object_set_data(G_OBJECT(filters_scroll),"map-settings-stack",settings_stack);
   g_object_set_data(G_OBJECT(settings_stack),"map-settings-scroll",filters_scroll);
   g_signal_connect(filters_popover,"show",
      G_CALLBACK(map_settings_popup_show),filters_scroll);
   g_signal_connect(settings_stack,"notify::visible-child",
      G_CALLBACK(map_settings_visible_changed),filters_popover);
   map_filters_popup_size(filters_popover,filters_scroll);
   gtk_widget_show_all(filters_scroll);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(filters_button), filters_popover);
   g_signal_connect(filters_button,"button-press-event",
      G_CALLBACK(map_settings_button_press),filters_popover);
   gtk_box_pack_end(GTK_BOX(options), filters_button, FALSE, FALSE, 1);
   /* Keep the Layers toggle at the LEFT of the toolbar for rapid
    * show/hide while comparing a layer against the live map. */
   GtkWidget *layers_shortcut=gtk_toggle_button_new_with_label("Layers");
   v->layers_toggle=layers_shortcut;
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(layers_shortcut),v->layers_visible);
   gtk_widget_set_tooltip_text(layers_shortcut,
      "Show or hide the resizable map Layers sidebar");
   g_signal_connect(layers_shortcut,"toggled",
      G_CALLBACK(map_layers_toolbar_clicked),v);
   gtk_box_pack_start(GTK_BOX(options),layers_shortcut,FALSE,FALSE,1);
   gtk_box_reorder_child(GTK_BOX(options),layers_shortcut,0);
   GtkWidget *photo_button=rr_gtk_graph_photo_button_new_named(
      map_photo_render,"Map Screenshot",
      "Capture the entire visible map viewport, including layers, paths, measurements and legend.",
      "rustyrig-map.png");
   gtk_widget_set_tooltip_text(photo_button,
      "Map Screenshot: Copy to Clipboard or Save as PNG");
   gtk_box_pack_end(GTK_BOX(options),photo_button,FALSE,FALSE,1);
   v->decodes_toggle = gtk_button_new_with_label(v->decodes_visible ? "Hide Decodes" : "Show Decodes");
   gtk_widget_set_tooltip_text(v->decodes_toggle, "Show or hide the resizable recent-decodes sidebar");
   g_signal_connect(v->decodes_toggle, "clicked", G_CALLBACK(map_decodes_toggle_clicked), v);
   gtk_box_pack_end(GTK_BOX(options), v->decodes_toggle, FALSE, FALSE, 1);
   /* All map toolbar buttons share compact geometry; this is scoped to the
    * map and scales naturally with the GTK font/DPI setting. */
   for(GList *item=gtk_container_get_children(GTK_CONTAINER(options)); item;) {
      GList *next=item->next;
      if(GTK_IS_BUTTON(item->data))map_compact_button(GTK_WIDGET(item->data));
      g_list_free_1(item);
      item=next;
   }
   /* The map has its own action row; don't let its natural width force
    * a half-width client window wider than the desktop layout permits. */
   GtkWidget *options_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(options_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(options_scroll), 1);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(options_scroll), FALSE);
   gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(options_scroll), TRUE);
   gtk_widget_set_hexpand(options_scroll, TRUE);
   gtk_container_add(GTK_CONTAINER(options_scroll), options);
   gtk_box_pack_start(GTK_BOX(v->page), options_scroll, FALSE, FALSE, 0);
   v->canvas = gtk_drawing_area_new();
   g_object_set_data(G_OBJECT(photo_button),"rr-graph-photo-canvas",v->canvas);
   /* Context actions reference the live toolbar to keep state in sync. */
   g_object_set_data(G_OBJECT(v->canvas),"map-layers-button",layers_shortcut);
   g_object_set_data(G_OBJECT(v->canvas),"map-settings-button",filters_button);
   g_object_set_data(G_OBJECT(v->canvas),"map-decodes-button",v->decodes_toggle);
   gtk_widget_set_hexpand(v->canvas, TRUE);
   gtk_widget_set_vexpand(v->canvas, TRUE);
   gtk_widget_set_size_request(v->canvas, 1, 1);
   gtk_widget_add_events(v->canvas, GDK_SCROLL_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
   g_signal_connect(v->canvas, "draw", G_CALLBACK(draw), NULL);
   g_signal_connect(v->canvas, "style-updated", G_CALLBACK(map_theme_changed), NULL);
   GtkSettings *map_settings = gtk_widget_get_settings(v->canvas);
   if (map_settings) {
      g_signal_connect_object(map_settings, "notify::gtk-application-prefer-dark-theme", G_CALLBACK(map_settings_changed), v->canvas, 0);
   }
   g_signal_connect(v->canvas, "scroll-event", G_CALLBACK(scroll_event), NULL);
   gtk_widget_set_has_tooltip(v->canvas, TRUE);
   g_signal_connect(v->canvas,"query-tooltip",
                    G_CALLBACK(map_scale_tooltip),NULL);
   g_signal_connect(v->canvas,"query-tooltip",
                    G_CALLBACK(map_weather_icons_tooltip),NULL);
   g_signal_connect(v->canvas, "query-tooltip", G_CALLBACK(map_user_marker_tooltip), NULL);
   g_signal_connect(v->canvas, "query-tooltip",
                    G_CALLBACK(map_reference_marker_tooltip), NULL);
   g_signal_connect(v->canvas, "query-tooltip",
                    G_CALLBACK(map_eonet_marker_tooltip), NULL);
   g_signal_connect(v->canvas, "query-tooltip",
                    G_CALLBACK(map_marker_summary_tooltip), NULL);
   /* Legend hit-testing precedes map actions, but normal clicks still
    * reach receiver/marker handlers and the original pan handler. */
   /* Capture BEFORE any provider-specific right-click handler consumes
    * the event, so all canvas context menus can offer Place Marker. */
   g_signal_connect(v->canvas,"button-press-event",
                    G_CALLBACK(map_place_marker_context_capture),NULL);
   g_signal_connect(v->canvas,"button-press-event",G_CALLBACK(map_scale_press),NULL);
   g_signal_connect(v->canvas,"button-press-event",G_CALLBACK(map_measure_press),NULL);
   g_signal_connect(v->canvas,"button-press-event",G_CALLBACK(map_legend_press),NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_user_marker_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_receiver_context), NULL);
   g_signal_connect(v->canvas, "button-press-event",
                    G_CALLBACK(map_listening_marker_context),NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_weather_icons_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_metar_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_iono_marker_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_sea_points_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_quakes_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_eonet_context), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_pota_context), NULL);
   g_signal_connect(v->canvas, "button-press-event",
                    G_CALLBACK(map_reference_marker_context),NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(press), NULL);
   g_signal_connect(v->canvas, "button-press-event", G_CALLBACK(map_spot_details), NULL);
   g_signal_connect(v->canvas,"button-press-event",
                    G_CALLBACK(map_prefix_country_context),NULL);
   g_signal_connect(v->canvas,"button-press-event",
                    G_CALLBACK(map_canvas_background_context),NULL);
   g_signal_connect(v->canvas, "button-release-event", G_CALLBACK(release), NULL);
   g_signal_connect(v->canvas, "motion-notify-event", G_CALLBACK(motion), NULL);
   /* A persistent, small toggle in the map's lower-right corner.
    * GtkOverlay preserves Cairo's logical canvas coordinates and keeps the
    * control accessible even after the legend itself is hidden. */
   GtkWidget *map_overlay=gtk_overlay_new();
   gtk_container_add(GTK_CONTAINER(map_overlay),v->canvas);
   GtkWidget *legend_quick=gtk_toggle_button_new();
   v->legend_quick_toggle=legend_quick;
   GtkWidget *legend_icon=gtk_drawing_area_new();
   gtk_widget_set_size_request(legend_icon,16,16);
   g_signal_connect(legend_icon,"draw",G_CALLBACK(map_legend_icon_draw),NULL);
   gtk_container_add(GTK_CONTAINER(legend_quick),legend_icon);
   gtk_widget_set_tooltip_text(legend_quick,"Show or hide map legend");
   gtk_widget_set_halign(legend_quick,GTK_ALIGN_END);
   gtk_widget_set_valign(legend_quick,GTK_ALIGN_END);
   gtk_widget_set_margin_end(legend_quick,9);
   gtk_widget_set_margin_bottom(legend_quick,9);
   gtk_widget_set_size_request(legend_quick,28,28);
   gtk_widget_set_name(legend_quick,"map-legend-quick-toggle");
   GtkCssProvider *legend_css=gtk_css_provider_new();
   gtk_css_provider_load_from_data(legend_css,
      "#map-legend-quick-toggle { min-height: 24px; min-width: 24px; "
      "padding: 3px; opacity: 0.88; }",-1,NULL);
   gtk_style_context_add_provider(gtk_widget_get_style_context(legend_quick),
      GTK_STYLE_PROVIDER(legend_css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(legend_css);
   GtkWidget *tools=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   gtk_widget_set_halign(tools,GTK_ALIGN_END);
   gtk_widget_set_valign(tools,GTK_ALIGN_END);
   gtk_widget_set_margin_end(tools,9);
   gtk_widget_set_margin_bottom(tools,9);
   gtk_widget_set_margin_end(legend_quick,0);
   gtk_widget_set_margin_bottom(legend_quick,0);
   gtk_widget_set_halign(legend_quick,GTK_ALIGN_FILL);
   gtk_widget_set_valign(legend_quick,GTK_ALIGN_CENTER);
   GtkWidget *measure=gtk_toggle_button_new();
   v->measure_toggle=measure;
   gtk_widget_set_size_request(measure,28,28);
   GtkWidget *measure_icon=gtk_drawing_area_new();
   gtk_widget_set_size_request(measure_icon,16,16);
   g_signal_connect(measure_icon,"draw",G_CALLBACK(map_measure_icon_draw),NULL);
   gtk_container_add(GTK_CONTAINER(measure),measure_icon);
   gtk_widget_set_tooltip_text(measure,
      "Measure distance: click start and end points; choose straight, short or long great-circle");
   g_signal_connect(measure,"toggled",G_CALLBACK(map_measure_toggled),v);
   gtk_box_pack_start(GTK_BOX(tools),measure,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(tools),legend_quick,FALSE,FALSE,0);
   gtk_overlay_add_overlay(GTK_OVERLAY(map_overlay),tools);
   gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(map_overlay),tools,FALSE);
   GtkWidget *measure_panel=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
   v->measure_panel=measure_panel;
   gtk_widget_set_halign(measure_panel,GTK_ALIGN_END);
   gtk_widget_set_valign(measure_panel,GTK_ALIGN_START);
   gtk_widget_set_margin_end(measure_panel,10);
   gtk_widget_set_margin_top(measure_panel,10);
   GtkStyleContext *mstyle=gtk_widget_get_style_context(measure_panel);
   gtk_style_context_add_class(mstyle,"app-notification");
   gtk_container_set_border_width(GTK_CONTAINER(measure_panel),7);
   GtkWidget *mode=gtk_combo_box_text_new();
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode),"Straight line (rhumb)");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode),"Great circle · short path");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode),"Great circle · long path");
   gtk_combo_box_set_active(GTK_COMBO_BOX(mode),0);
   g_signal_connect(mode,"changed",G_CALLBACK(map_measure_mode_changed),v);
   gtk_box_pack_start(GTK_BOX(measure_panel),mode,FALSE,FALSE,0);
   GtkWidget *status=gtk_label_new("Click map to add points");
   v->measure_status=status;
   gtk_label_set_xalign(GTK_LABEL(status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(status),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(status),42);
   gtk_widget_set_tooltip_text(status,
      "Click to add, double-click to stop. Drag to move points; "
      "right-click a waypoint to remove it. Stop keeps the line on the map.");
   gtk_box_pack_start(GTK_BOX(measure_panel),status,FALSE,FALSE,0);
   /* Compact, vertically scrolling waypoint list with native GTK DnD. */
   GtkListStore *points=gtk_list_store_new(2,G_TYPE_INT,G_TYPE_STRING);
   v->measure_store=points;
   GtkWidget *list=gtk_tree_view_new_with_model(GTK_TREE_MODEL(points));
   v->measure_list=list;
   gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(list),FALSE);
   gtk_tree_view_set_reorderable(GTK_TREE_VIEW(list),TRUE);
   GtkCellRenderer *renderer=gtk_cell_renderer_text_new();
   gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(list),-1,
                                                "Points",renderer,"text",1,NULL);
   g_signal_connect(points,"rows-reordered",
                    G_CALLBACK(map_measure_rows_reordered),v);
   GtkWidget *point_scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(point_scroll),
                                  GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_size_request(point_scroll,310,118);
   gtk_widget_set_tooltip_text(list,
      "Drag rows to reorder points; drag map points to reposition them.");
   gtk_container_add(GTK_CONTAINER(point_scroll),list);
   gtk_box_pack_start(GTK_BOX(measure_panel),point_scroll,FALSE,FALSE,0);
   g_object_unref(points);
   GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
   GtkWidget *clear=gtk_button_new_with_label("Clear");
   g_signal_connect(clear,"clicked",G_CALLBACK(map_measure_reset),v);
   gtk_box_pack_start(GTK_BOX(actions),clear,TRUE,TRUE,0);
   GtkWidget *stop=gtk_button_new_with_label("Stop");
   gtk_widget_set_tooltip_text(stop,"Finish editing, keep the route visible");
   g_signal_connect(stop,"clicked",G_CALLBACK(map_measure_stop),v);
   gtk_box_pack_start(GTK_BOX(actions),stop,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(measure_panel),actions,FALSE,FALSE,0);
   gtk_overlay_add_overlay(GTK_OVERLAY(map_overlay),measure_panel);
   gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(map_overlay),measure_panel,FALSE);
   /* The map page calls gtk_widget_show_all() after assembly. Keep this
    * panel excluded so only the ruler toggle can reveal it. */
   gtk_widget_show_all(measure_panel);
   gtk_widget_set_no_show_all(measure_panel,TRUE);
   gtk_widget_hide(measure_panel);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(legend_quick),v->legend_visible);
   g_signal_connect(legend_quick,"toggled",G_CALLBACK(map_legend_toggled),v);
   v->decodes_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
   v->decodes_positioned = FALSE;
   gtk_widget_set_hexpand(v->decodes_paned, TRUE);
   gtk_widget_set_vexpand(v->decodes_paned, TRUE);
   gtk_paned_pack1(GTK_PANED(v->decodes_paned), map_overlay, TRUE, FALSE);
   GtkWidget *feed = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
   v->decodes_panel = feed;
   gtk_widget_set_size_request(feed, 120, -1);
   GtkWidget *feed_title = gtk_label_new("Recent decodes · ● located  ○ unlocated");
   gtk_label_set_xalign(GTK_LABEL(feed_title), 0.);
   gtk_box_pack_start(GTK_BOX(feed), feed_title, FALSE, FALSE, 2);
   GtkWidget *feed_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(feed_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   v->decodes_view = gtk_text_view_new();
   gtk_text_view_set_editable(GTK_TEXT_VIEW(v->decodes_view), FALSE);
   gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(v->decodes_view), FALSE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v->decodes_view), GTK_WRAP_WORD_CHAR);
   gtk_text_view_set_monospace(GTK_TEXT_VIEW(v->decodes_view), TRUE);
   v->font_boost=map_font_dpi_boost(v->canvas);
   map_decode_font_apply(v,TRUE);
   gtk_widget_set_tooltip_text(v->decodes_view, "Last 80 decodes matching the selected CQ and location filters. "
                                                "Age is in minutes; SNR is only shown when measured by the decoder.");
   gtk_container_add(GTK_CONTAINER(feed_scroll), v->decodes_view);
   gtk_box_pack_start(GTK_BOX(feed), feed_scroll, TRUE, TRUE, 0);
   gtk_paned_pack2(GTK_PANED(v->decodes_paned), feed, FALSE, FALSE);
   g_signal_connect(v->decodes_paned, "size-allocate", G_CALLBACK(map_decodes_splitter_allocate), v);
   g_signal_connect(v->decodes_paned, "notify::position", G_CALLBACK(map_decodes_splitter_positioned), v);
   v->layers_paned=gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
   gtk_widget_set_hexpand(v->layers_paned,TRUE);
   gtk_widget_set_vexpand(v->layers_paned,TRUE);
   GtkWidget *layers_sidebar=map_layers_sidebar_new(v);
   gtk_paned_pack1(GTK_PANED(v->layers_paned),layers_sidebar,FALSE,FALSE);
   gtk_paned_pack2(GTK_PANED(v->layers_paned),v->decodes_paned,TRUE,FALSE);
   g_signal_connect(v->layers_paned,"size-allocate",
      G_CALLBACK(map_layers_sidebar_allocate),v);
   g_signal_connect(v->layers_paned,"notify::position",
      G_CALLBACK(map_layers_sidebar_positioned),v);
   gtk_box_pack_start(GTK_BOX(v->page),v->layers_paned,TRUE,TRUE,0);
   g_signal_connect(v->page, "map", G_CALLBACK(map_decode_page_mapped), v);
   map_decodes_refresh(v);
   v->decode_dirty = FALSE;
   GtkWidget *label = gtk_label_new("Map");
   gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), v->page, label);
   gtk_widget_set_no_show_all(label, TRUE);
   gtk_widget_hide(label);
   gtk_widget_show_all(v->page);
   if(!v->layers_visible) {
      gtk_widget_set_no_show_all(v->layers_window,TRUE);
      gtk_widget_hide(v->layers_window);
   }
   if (!v->decodes_visible) {
      gtk_widget_hide(v->decodes_panel);
   }
   map_dataset_status_refresh(v);
   gtk_widget_hide(label);
   gtk_notebook_set_current_page(GTK_NOTEBOOK(main_notebook), gtk_notebook_page_num(GTK_NOTEBOOK(main_notebook), v->page));
}
void rr_gtk_map_shutdown(void) {
   MapView *v = &map_view;
   v->alerts_stopping=TRUE;
   v->metar_stopping=TRUE;
   v->iono_stopping=TRUE;
   v->iono_model_stopping=TRUE;
   if(v->iono_model_timer) {
      g_source_remove(v->iono_model_timer);v->iono_model_timer=0;
   }
   for(guint i=0;i<2;i++) {
      rr_map_iono_model_free(v->iono_model[i]);
      v->iono_model[i]=NULL;
   }
   if(v->iono_timer){g_source_remove(v->iono_timer);v->iono_timer=0;}
   rr_iono_snapshot_free(v->iono_snapshot);v->iono_snapshot=NULL;
   for(guint i=0;i<2;i++) {
      if(v->iono_tiles[i])g_array_unref(v->iono_tiles[i]);
      v->iono_tiles[i]=NULL;
   }
   v->sea_points_stopping=TRUE;
   if(v->sea_points_tick){g_source_remove(v->sea_points_tick);v->sea_points_tick=0;}
   if(v->sea_points){g_array_unref(v->sea_points);v->sea_points=NULL;}
   if(v->cache_status_tick)g_source_remove(v->cache_status_tick);
   v->cache_status_tick=0;
   v->psk_stopping=TRUE;
   if(v->psk_timer)g_source_remove(v->psk_timer);
   rr_map_psk_free(v->psk_snapshot);v->psk_snapshot=NULL;
   v->pota_stopping=TRUE;
   if(v->pota_timer){g_source_remove(v->pota_timer);v->pota_timer=0;}
   rr_map_pota_free(v->pota_snapshot);v->pota_snapshot=NULL;
   v->eonet_stopping=TRUE;
   if(v->eonet_timer)g_source_remove(v->eonet_timer);
   if(v->eonet_points)g_array_unref(v->eonet_points);
   v->eonet_points=NULL;
   v->quakes_stopping=TRUE;
   if(v->quakes_timer){g_source_remove(v->quakes_timer);v->quakes_timer=0;}
   rr_map_quakes_free(v->quakes_snapshot);
   v->quakes_snapshot=NULL;
   if(v->timezone_job) {
      g_subprocess_force_exit(v->timezone_job);
      g_clear_object(&v->timezone_job);
   }
   v->wms_stopping=TRUE;
   if(v->wms_timer){g_source_remove(v->wms_timer);v->wms_timer=0;}
   for(guint i=0;i<G_N_ELEMENTS(map_wms_sources);i++) {
      if(v->wms_surface[i])cairo_surface_destroy(v->wms_surface[i]);
      v->wms_surface[i]=NULL;
   }
   if(v->metar_refresh) {g_source_remove(v->metar_refresh);v->metar_refresh=0;}
   rr_map_metar_free(v->metar_snapshot);
   v->metar_snapshot=NULL;
   if(v->alerts_refresh) {g_source_remove(v->alerts_refresh);v->alerts_refresh=0;}
   rr_map_alerts_free(v->alerts_snapshot);
   v->alerts_snapshot=NULL;
   if (v->decode_css) {
      g_object_unref(v->decode_css);
      v->decode_css=NULL;
   }
   if (v->label_size_save_source) {
      g_source_remove(v->label_size_save_source);
      map_label_size_save(v);
   }
   if (v->token) {
      event_off_token(v->token);
   }
   if(v->watch_token) event_off_token(v->watch_token);
   if (v->decode_refresh_source) {
      g_source_remove(v->decode_refresh_source);
   }
   if (v->aging_tick) {
      g_source_remove(v->aging_tick);
   }
   if (v->retention_tick) {
      g_source_remove(v->retention_tick);
   }
   if (v->locator_tick) {
      g_source_remove(v->locator_tick);
   }
   if (v->locator_token) {
      event_off_token(v->locator_token);
   }
   if (v->receiver_token) {
      event_off_token(v->receiver_token);
   }
   if (v->receiver_sources_token) {
      event_off_token(v->receiver_sources_token);
   }
   if (v->receiver_catalog_token) {
      event_off_token(v->receiver_catalog_token);
   }
   if (v->receiver_refresh) {
      g_source_remove(v->receiver_refresh);
   }
   if (v->receiver_status_tick) {
      g_source_remove(v->receiver_status_tick);
   }
   g_free(v->receivers);
   v->iss_stopping=TRUE;
   v->tle_stopping=TRUE;
   if(v->tle_timer)g_source_remove(v->tle_timer);
   if(v->satellite_pass_tick)g_source_remove(v->satellite_pass_tick);
   v->satnogs_stopping=TRUE;
   if(v->satnogs_timer)g_source_remove(v->satnogs_timer);
   v->amsat_stopping=TRUE;
   if(v->amsat_timer)g_source_remove(v->amsat_timer);
   if(v->amsat_reports)g_hash_table_unref(v->amsat_reports);
   v->amsat_reports=NULL;
   if(v->satnogs_transmitters)g_array_unref(v->satnogs_transmitters);
   v->satnogs_transmitters=NULL;
   if(v->satellite_alert_tick)g_source_remove(v->satellite_alert_tick);
   if(v->satellite_alerts)g_array_unref(v->satellite_alerts);
   v->satellite_alerts=NULL;
   for(guint group=0;group<MAP_SAT_GROUP_COUNT;group++) {
      if(v->omm_elements[group])g_array_unref(v->omm_elements[group]);
      v->omm_elements[group]=NULL;
   }
   if(v->satellite_visible_ids) {
      g_hash_table_unref(v->satellite_visible_ids);
      v->satellite_visible_ids=NULL;
   }
   if(v->iss_refresh_tick)g_source_remove(v->iss_refresh_tick);
   if(v->follow_tick)g_source_remove(v->follow_tick);
   g_free(v->follow_choices);
   if (v->page) {
      gtk_widget_destroy(v->page);
   }
   for (unsigned i = 0; i < 2; i++) {
      g_clear_pointer(&v->country_labels[i],g_array_unref);
      if (v->data[i]) {
         sqlite3_close(v->data[i]);
      }
   }
   rr_map_store_close(&v->store);
   g_clear_pointer(&v->user_markers, g_ptr_array_unref);
   g_clear_pointer(&v->watch_spots,g_hash_table_unref);
   g_clear_pointer(&v->watch_rules,g_ptr_array_unref);
   memset(v, 0, sizeof(*v));
}
