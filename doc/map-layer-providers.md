# RustyRig map data layers (v1.2.1-pre)

The GTK map's original layer IDs are preserved. New IDs are appended so
saved order/visibility/opacity preferences survive upgrades.

## Integrated (not yet build/runtime-verified)

- NOAA/NWS active warnings: GeoJSON polygon layer, async refresh, severity
  shading, 2-minute minimum, last-valid cache and 2-hour hide-on-stale.
  Uses the native `librustyaxe/geojson.h` callback parser. Features with
  null geometry are not inventively positioned.
- Aviation Weather Center METAR: fixed, bounded sample of major world
  airports; 30-minute default, minimum 5 minutes. Airport points, temperature
  and downwind arrow when direction is known. Last-valid cache, hidden after
  3 hours of unsuccessful refresh. This is *observation data*, not a gridded
  wind/temperature forecast.
- Existing locally calculated Maidenhead and greyline, NOAA OVATION and
  D-RAP, KP and solar X-ray continue on existing paths.

## Infrastructure committed

- `map.providers.c` records stable keys, source types, refresh floors and
  adapter status.
- `map.alerts.c` and `map.metar.c` normalize API payloads into headless
  snapshot arrays.
- `map.wms.c` constructs WMS 1.1.1 GetMap URLs in EPSG:4326 using
  longitude-latitude bounds. Its URL builder is not itself a renderer or
  source adapter. Do not mark radar/GOES operational until verified current
  GetCapabilities layer names, image decoding, cache, time dimensions and
  GTK rendering are wired in.
- Dedicated parser and URL-construction tests are in `rrclient/tests`.
  These have NOT been run by the automated changes.

## Follow-up priority

1. Run local build and isolated native tests with the matching
   `librustyaxe` `v1.2.1-pre` SDK installed. Keep CI off until requested.
2. Validate live NWS/AWC responses and confirm layer paint ordering, HiDPI,
   cache behavior, warning expiration and API rate limits.
3. Introduce shared HTTP fetch/cache and verified WMS capability discovery.
   Prefer RustyAxe's native HTTP interface over external curl on Windows.
4. NEXRAD and GOES WMS/raster overlays, including safe time filtering.
5. GloTEC TEC grid, then APRS-IS and amateur-radio directories. The NOAA
   GloTEC latest product can temporarily contain `[]`; no fabricated data.
6. Keep local/remote rig/SDR markers and measurement tools independent of
   public weather feeds; no changes to PTT or graph execution.

## Public data endpoints

- NWS: `https://api.weather.gov/alerts/active`
- AWC: `https://aviationweather.gov/api/site/metar`
- GloTEC: `https://services.swpc.noaa.gov/products/glotec/geojson_2d_urt.json`
- NOAA nowCOAST: verify current WMS GetCapabilities before choosing layers.

Only source `v1.2.1-pre` branches are modified. Do not alter rrpk master or
source main, and do not trigger CI unless explicitly requested.
