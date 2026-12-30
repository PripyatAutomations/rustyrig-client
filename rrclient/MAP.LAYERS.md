# Map online layers: provenance, age, and cache policy

The **Layers** panel uses the shared `map.cache-meta` status formatter for
online sources. It distinguishes the time a response was retrieved from the
time a station, spot, quake, or satellite orbit was observed. Provider URLs
are available on the status label's tooltip. Fetching, missing data, response
age, record count, and last request time are reported where known.

## Integrated sources

| Layer(s) | Provider | Observation / cache policy |
| --- | --- | --- |
| Aurora | NOAA SWPC OVATION | Cached raster; stale cache identified separately from observation time |
| D-RAP | NOAA SWPC | Cached raster; no fabricated observation timestamp |
| Weather warnings | NOAA NWS | Public active-alert GeoJSON |
| METAR, wind, station temperature, weather icons | NOAA Aviation Weather Center | Only dated station observations up to 3 hours old render; cache timestamp reported separately |
| Radar, satellite IR, worldwide IR, SST and land temperature | NOAA nowCOAST / CoastWatch | WMS imagery with independent age and source |
| Sea temperature stations | NOAA NDBC | Point observations with recorded timestamps |
| Earthquakes | USGS | Quake origin timestamps, magnitude and feed freshness |
| Satellite orbits | CelesTrak GP OMM/CSV | Separate catalog download age **and orbital epoch** age. Invalid / old epochs never become usable just because the cache refreshed |
| POTA activators | Parks on the Air, public spot feed | Keyless feed, minimum 5-minute refresh, park-reference coordinates, per-spot timestamp and remaining lifetime; past-expiry spots hidden |
| PSK Reporter paths | PSK Reporter query API | Current station callsign only, XML reception reports, minimum 5-minute refresh, 1-hour valid window and bounded file cache; not a global activity scrape |
| NASA natural events (five categories plus Other) | NASA EONET v3 | One shared keyless JSON feed and 48-hour maximum cached display; independent wildfire, volcano, severe-storm, flood, landslide and Other toggles; category-specific marker counts and event timestamps |

POTA markers denote **park locations**, not precisely tracked activator GPS
positions. Right-click a visible marker for park, callsign, mode/frequency,
report source and spot age. The feed's `expire` is the remaining lifetime
at the time of retrieval; on reload the original file timestamp is used to
avoid extending a cached spot's lifetime.

No cache or online source data is permitted to fabricate receiver location,
weather measurements or satellite positions. Missing timestamps are unknown,
not implicitly current. Legacy locally computed map layers (grid, solar
terminator, paths, markers, etc.) intentionally have no network cache age.

## Outstanding

The foF2/MUF raster, live lightning, external APRS-IS station feed,
repeater directory, SOTA and GloTEC raster are **not** made live merely
by exposing a checkbox or catalog entry. They still need source adapters,
geographical rendering, source checks and offline/cache handling.

NASA EONET is curated event information, not a warning/evacuation service.
Only explicit Point geometries are plotted (not fabricated centroids for
Polygon events). Categories share one download and cache; enabling multiple
categories does not cause duplicate network requests. Each remains opt-in.
The old combined EONET checkbox is migrated to category selections; its
original layer slot now represents the remaining event categories.

## Validation

Source-level integration changes on `v1.2.1-pre` only. A full GTK build,
runtime review of each online endpoint, and the map interaction test pass
remain necessary before claiming the work is production-ready.
