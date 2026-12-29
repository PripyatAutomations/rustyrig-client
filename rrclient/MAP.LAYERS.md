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

The foF2/MUF raster, live lightning, PSK Reporter, repeater directory and
other catalog-adapter entries are **not** made live simply by adding a
checkbox. They still require verified source parsing, correct geographical
rendering, data-quality checks and a graceful offline/cache policy.

## Validation

Source-level integration changes on `v1.2.1-pre` only. A full GTK build,
runtime review of each online endpoint, and the map interaction test pass
remain necessary before claiming the work is production-ready.

## WeatherWise.app integration status

The map catalog includes **WeatherWise.app (radar / lightning / storm
tracks)** as a disabled, credential-gated provider entry; its optional
`weatherwise.app` credential slot is managed through RustyRig's private
API Keys dialog, not ordinary map settings. A saved value does not enable
the layer because no supported third-party WeatherWise.app API contract has
been established. A WeatherWise Plus/Pro subscription by itself does not
prove third-party API access or authorize reusing internal app endpoints.
Do not scrape authenticated app traffic, republish licensed radar or
lightning data, or infer API credentials from a user subscription.

Before enabling this provider, confirm the official service endpoint,
authentication method, rate limits, attribution and cache policy, data
redistribution/usage terms, and an actual schema fixture. Then add an
isolated headless parser, a rate-limited authenticated fetcher, source/age
status and a legend. NOAA's existing public radar and warning layers
remain independent of WeatherWise access.

This provider is **WeatherWise.app**, the severe-weather/radar application;
it is **not** the unrelated `weatherwise.fr` forecasting simulation API.
