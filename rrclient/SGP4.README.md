# Native SGP4/SDP4 in RustyRig

Vendored from [Andrew C. Young's C99 SGP4/SDP4 implementation](https://github.com/vaelen/sgp4),
based on Vallado's [CelesTrak reference](https://celestrak.org/software/vallado-sw.php).
Source and header carry upstream copyright/SPDX-MIT; see `SGP4.LICENSE`.

The map consumes CelesTrak OMM/CSV catalogs already cached in
`~/.cache/rustyrig/maps/celestrak-{amateur,stations}.omm.csv`.
Each valid OMM row is converted to SGP4 radians/radians-per-minute with UTC
fractional epoch precision. The renderer calculates TEME ECI, rotates to ECEF
using Greenwich sidereal time, and converts to WGS84 geodetic coordinates.

The satellite map layer provides current selected-object location, a
past/future ground track, approximate geometric horizon (0 degree elevation,
sea-level spherical Earth) and sparse other satellite markers. Type a NORAD
number or exact catalog name in the layer panel and press Enter.

For a selected **located rig or SDR**, the panel also provides current
azimuth/elevation/range and first AOS/LOS within the next 24 hours, using a
coarse search followed by horizon-crossing bisection. **Map selection does
not operate the radio** (no CAT/PTT or Doppler correction).

Safety/accuracy boundaries:
- An orbital epoch older than seven days is not used for prediction.
- Download caches have separate 12-hour request floors; redraws do not fetch.
- The live ISS feed is only a fallback when the selected NORAD ID is 25544
  and no usable SGP4 state is available.
- The horizon is geometric, not a propagation/link-budget footprint.
- Local AOS/LOS assumes the selected rig's grid center at zero elevation.
- Verify against authoritative Vallado reference vectors, including deep-space
  resonances, before relying on tight pass or Doppler estimates.

A standalone smoke test is available:

```sh
cc -std=c99 -Wall -Wextra -Irrclient tests/map.sgp4-smoke.c rrclient/sgp4.c -lm -o /tmp/map-sgp4-smoke
/tmp/map-sgp4-smoke
```

This file documents the integration; it does not imply that CI or a full
client build has been run.

## Satellite pass alerts and scripting

The map's satellite picker supports up to 16 watched NORAD IDs per client, each
with an independent AOS lead time (0, 5, 10, 15, 30, 60 or 120 minutes) and
minimum peak-elevation threshold. Watches persist locally and are evaluated
against the map's selected, located rig/SDR (or explicitly configured station).
Alerts are generated only when recent validated orbital elements and a
complete qualifying pass exist.

The pass predictor emits the **client event-bus event**
`satellite.pass.alert`, with a UTF-8 JSON payload containing:

- `kind: "aos_warning"`, `source: "sgp4_omm"`
- `norad_id`, `name`, `event_id` (NORAD/AOS deduplication key)
- `aos_unix`, `los_unix`, `lead_minutes`
- `minimum_peak_elevation_deg`, `maximum_elevation_deg`
- `observer_latitude`, `observer_longitude`, `observer` station key

The core's default builtin subscriber produces a console/bell/desktop alert.
Additional event-bus subscribers, including RustyScript event handlers where
the scripting host exposes the shared bus, may process the same payload. It
never changes CAT, PTT, or VFO selection.

RustyScript can also request an unrelated desktop notification:

```text
ui.notify("My title", "Message from the script")
ui.notify("My title", "Message from the script", "replaceable-id")
```

This sends the local event `client.desktop.notification.request`; the core
uses the frontend notification operation, which already targets optional
**libnotify** on Linux/GTK. If that frontend does not support desktop
notifications, a registered GApplication may handle the request instead.
There is no shell execution, and notifications are capped at 12 per minute.
Return value means request accepted, not guaranteed OS delivery.

## Actionable GTK pass alert dialog

On `satellite.pass.alert`, the GTK frontend now presents a nonblocking
pass alert dialog with **Dismiss** and **Tune Rig**. The alert includes the
satellite, arrival time, peak elevation and observer. Dismiss leaves the rig
untouched. Tune Rig requires a user-entered **receive frequency** in MHz
(1 Hz precision), because the cached OMM orbit catalog contains **no
verified transponder/downlink frequency**. It uses the same CAT/SDR tuning
requests as the normal frequency entry, and never keys PTT. For an explicit
rig observer, the current control room must match the observer's room;
otherwise the dialog refuses tuning and asks the user to select that room.
The tuning command is sent only after the user clicks Tune Rig. The dialog
keeps open if the rig rejects the request.

Future SatNOGS transponder metadata can supply suggested verified receive
frequencies, with their sources and freshness; it must never silently tune
a rig based only on orbital elements.
