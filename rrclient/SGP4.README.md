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
