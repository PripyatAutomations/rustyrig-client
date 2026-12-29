// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_SATELLITE_EVENTS_H
#define RRCLIENT_SATELLITE_EVENTS_H
/* Public client event-bus name, subscribed to exactly like watch events.
 * Payload is UTF-8 JSON; fields are stable for scripts and builtin handlers.
 * "kind": "aos_warning" (one event per predicted pass per watched NORAD)
 * "source": "sgp4_omm"
 * "norad_id": integer; "name": string; "aos_unix","los_unix": UTC seconds
 * "lead_minutes","minimum_peak_elevation_deg","maximum_elevation_deg": numbers
 * "observer_latitude","observer_longitude": degrees; "observer": map station key
 * "event_id": deterministic "<NORAD>:<AOS>" deduplication key.
 *
 * The event bus is local to the rrclient process; network relays of pass
 * alerts require a separate explicit policy. This event must never key PTT.
 */
#define RRCLIENT_SATELLITE_PASS_ALERT_EVENT "satellite.pass.alert"
#endif
