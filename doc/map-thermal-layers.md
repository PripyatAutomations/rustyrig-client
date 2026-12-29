# Thermal map layers and measurement units

The map now supports separate, independently movable layers for:
- **Sea surface temperature gradient**: NOAA CoastWatch NESDIS geo-polar
  blended day/night SST, fetched as a cached global WMS PNG (model/
  satellite analysis; **not** individual buoy observations).
- **Sea temperature stations**: NOAA NDBC latest observations, plotted
  only when WTMP is a valid measured value, with a station ID, UTC time,
  and both °C and °F on right-click. The source omits absent values.
- **Land air temperature**: one composite layer. A NOAA/NCEP GFS global
  2-metre temperature analysis/forecast WMS field is clipped to Natural
  Earth land polygons. Measured METAR station temperatures from the
  Aviation Weather Center's geographically distributed airport sample
  appear above that field. These are two different evidence types and
  are never interpolated together to invent station measurements.

All sources are HTTPS, explicitly bounded for response size and rate.
The NOAA ERDDAP images use WMS 1.3.0 (EPSG:4326 latitude/longitude
axis order); other weather imagery retains WMS 1.1.1. Original raw
imagery and observations are cached under the per-user map cache.
A stale cache is not drawn indefinitely. Each layer has its own
visibility, opacity and refresh settings. New thermal layers default
**off**, and their initial position is behind APRS, decoder, SDR and
saved-marker overlays, including on migration from older saved stacks.
Enabling a layer requests its source; no upstream request is needed
when both its visibility and cached data are disabled.

The land layer uses exactly one GTK layer slot, not two independently
ordered overlays. When the separate METAR layer is also enabled,
duplicate METAR station circles and text are suppressed; its wind arrows
remain available.

**Caveat:** The global model field is not a ground-truth observation,
and the airport/buoy observations are sparse. Neither is a full-resolution
live thermometer for every terrestrial or ocean coordinate. NOAA and
third-party WMS availability must be tested on connected installations.

## Map interaction

The scale bar shows both km and miles, the selected distance unit first.
The measuring tool uses the same ordering for each segment, accumulated
distance, total distance and measurement list, e.g. `12.4 mi (20.0 km)`.
At short distances the labels automatically use metres or feet.

Layer order can now be changed by dragging the **⠿** handle onto
another row. Dragging the opacity slider or clicking the visibility
checkbox cannot reorder rows. The new order is saved in the existing
map-layer preference alongside visibility and opacity; up/down controls
are no longer needed.
