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
- NOAA nowCOAST MRMS radar and GOES longwave infrared: shared WMS 1.1.1
  geographic GetMap raster path, alpha-ordered with other map layers.
  Experimental until observed GetCapabilities layer IDs and PNG payloads
  have been tested on a real installation. Full-world 1024x512 images,
  5/10-minute default refresh, 2-hour stale-image hiding and small
  on-disk cache. Turn on each source explicitly.
- Solar noon point, anti-solar (midnight) point, equator/tropics/polar
  circles and local-solar-hour meridians are calculated locally. All
  are optional and independent of remote feeds. Solar geometry uses
  existing RustyRig subsolar calculations.
- USGS M2.5+ earthquakes in the last 24 hours: bounded public GeoJSON
  Point feed, magnitude-scaled markers with 15-minute default refresh and
  two-hour cache staleness limit. Opt-in; this is epicenter data, not shaking
  prediction, tsunami warning, or alerting.
- Locally heard WSPR and FT8/FT4 reception paths: independent filters over
  locally decoded session spots with valid Maidenhead grids and this station's
  configured position. These are not remote reception reports or live
  WSPRnet / PSKReporter feeds, and do not initiate network polling.
- The solar-weather legend also uses the cached NOAA/SWPC 10.7 cm flux
  observation (SFI in solar flux units), independently of HAMQSL /hf visits.
  Kp and X-ray are already provided by the same headless cache; timestamp
  and stale age are shown without pretending that fetch time is observation
  time. Tested via a deterministic offline cache fixture (source only;
  execution still required).
- NOAA global infrared mosaic: third WMS raster source, broader geographic
  coverage and approximately hourly nominal refresh. Available as a separate
  opt-in, independent of the regional GOES layer.
- Existing locally calculated Maidenhead and greyline, NOAA OVATION and
  D-RAP, KP and solar X-ray continue on existing paths.

## Infrastructure committed

- `map.providers.c` records stable keys, source types, refresh floors and
  adapter status.
- `map.alerts.c` and `map.metar.c` normalize API payloads into headless
  snapshot arrays.
- `map.wms.c` constructs WMS 1.1.1 GetMap URLs in EPSG:4326 using
  longitude-latitude bounds. The GTK raster adapter now renders GetMap PNG and caches successful responses.
  GetCapabilities discovery and precise observation-time dimensions remain
  outstanding; never label acquisition time as actual observation time.
- Dedicated parser and URL-construction tests are in `rrclient/tests`.
  These have NOT been run by the automated changes.

## EONET and previously integrated ham feeds (December 2026)

- NASA EONET v3 now has separate opt-in wildfire, volcano, severe-storm,
  flood, landslide and Other map layers. All six share a single HTTP fetch
  and disk cache; Point coordinates and their dated geometries are kept as
  supplied. The provider does not fabricate centroids for event polygons.
  Old saved combined-layer visibility expands to the new categories.
- Keyless POTA activator spots and station-scoped PSK Reporter paths already
  have bounded GTK fetch/parser/cache/paint paths. Their headless provider
  catalog descriptors are now marked as implemented, with SOTA explicitly
  still pending. These are not evidence of runtime verification.
- The remaining foF2/MUF, GloTEC, lightning, repeater and APRS-IS adapters
  still require distinct live source integrations. Do not label them
  implemented based solely on EONET categories or locally decoded APRS.

### Data attribution

NASA EONET: https://eonet.gsfc.nasa.gov/api/v3/events
PSK Reporter: https://pskreporter.info/pskdev

## Follow-up priority

1. Run local build and isolated native tests with the matching
   `librustyaxe` `v1.2.1-pre` SDK installed. Keep CI off until requested.
2. Validate live NWS/AWC responses and confirm layer paint ordering, HiDPI,
   cache behavior, warning expiration and API rate limits.
3. Introduce shared HTTP fetch/cache and verified WMS capability discovery.
   Prefer RustyAxe's native HTTP interface over external curl on Windows.
4. Verify nowCOAST NEXRAD/GOES capabilities, imagery coverage, time metadata
   and requested layer IDs; then add GetCapabilities discovery and replay.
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

## Ionosonde observation markers (source integration; unverified)

Two independently switchable layers, MUF3000 and foF2, use the same KC2G
stations.json request and shared librustyrig ionosonde parser. Native RustyAxe
HTTP, bounded responses, 15-minute default refresh (5-minute minimum),
last-good disk cache, and measurement-age fading/hiding at two hours. The
marker number is MHz; distinct color scales are MUF 0–50 and foF2 0–15 MHz.
This is measured-station data, not a worldwide prediction. Attribution:
GIRO observatories, KC2G propagation data; noncommercial use only.
Interpolation, cluster delivery, station detail interaction and ionogram
viewer are still pending. These source changes have not been built/tested.

## Interpolated ionosonde coverage (unverified)

Two independently switchable coverage layers, MUF3000 and foF2, share the
numerical observation fetch/cache with the point layers. Each snapshot is
sampled on an approximately 5-degree plate-carree grid in a worker thread;
only cells with two recent stations within 900 km are painted. Colors use
the same scales as their measured markers, but opacity conveys spatial
confidence. No extrapolation into unsupported regions. This is a derived
estimate, not direct observation or a propagation forecast. The GTK paint
path only draws precomputed cells; it does not perform interpolation.

### Global coverage and provenance patterns

Every 5-degree world cell is now categorized. Two valid observations within
1200 km permit **interpolated** color (subtle dot texture); if not available,
a valid observation within 5000 km permits **weak extrapolation** (reduced
saturation/opacity and diagonal hatching). If neither exists, the cell is
**unknown** (grey crosshatching, with *no* assigned frequency). Measured
station readings appear as separately enabled colored point markers, not as
unmarked color cells. These fallback distances are an operator-visible
approximation policy, not an assertion of global geophysical accuracy.

The preferred next global background is a properly time-stamped model product
such as KC2G's published nowcast GeoJSON or NOAA GloTEC foF2 grid. Keep
model output visually distinct from direct station observations and from
our own IDW interpolation. No model feed is used by this change.

### Modeled global contours (source integrated; unverified)

Two independent opt-in layers render KC2G's model GeoJSON contours for MUF3000
and foF2. The bounded native HTTP fetch and last-good disk cache are separate
from measured station snapshots. Model lines are dashed and are NEVER used as
station observations. Refresh defaults to 15 minutes (minimum 5); model
contours are hidden six hours after successful retrieval. The source
publishes contour values as GeoJSON `properties.level-value`. Model source
availability and schema have not been verified live in this environment;
source integration requires local build and endpoint validation.

### Ionosonde station inspection (GTK)

Right-click a recent measured MUF or foF2 station marker to open a native GTK
station-details window with timestamp, coordinates, MUF3000, foF2, foE,
hmF2, TEC and confidence. The **Browse GIRO ionograms** control opens
GIRO's documented DIDBase portal for ionogram images and sounding history.
KC2G station snapshots do not supply DIDBase image/session keys, so direct
in-app image rendering and automatic station selection remain outstanding.
Do not claim that clicking the portal opens a specific ionogram automatically.

### Embedded 24-hour ionogram movies

For stations matching GIRO's published URSI-code list, the native station
window fetches the actual animated `24HOUR_<URSI>.GIF` image from
`https://giro.uml.edu/IonogramMovies/`. The image is shown in a GTK
scroll pane using GdkPixbufAnimation. Bounded HTTPS transport, strict
GIF signature and payload-size validation, per-station on-demand disk cache
and stale-cache labeling protect client resources. No polling occurs until
opening station details. The DIDBase portal button remains for individual
historic soundings and stations without a matching movie. URSI station names
must match the allowlist; unmatched sites are never assigned a guessed code.
Full per-sounding image retrieval/navigation is still pending.

A GIRO station picker now accompanies the movie viewer, so stations not
matched by KC2G's naming convention can still be selected explicitly.
The picker identifies each station by both name and authoritative URSI code.
Changing station loads its own cached 24h movie on demand.

The GIRO movie viewer now has native Play/Pause, Previous, Next and Restart
controls. These step through real animated GIF frames; frames do NOT carry
individually verified DIDBase record timestamps or full-resolution raw image
references. We deliberately label them sequence indices and retain the DIDBase
portal for date/time-specific source records.
