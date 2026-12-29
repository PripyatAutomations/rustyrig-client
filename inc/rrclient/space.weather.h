/* SPDX-License-Identifier: GPL-2.0-only
 * Headless NOAA global space-weather cache; no GTK or graphics dependency. */
#ifndef RRCLIENT_SPACE_WEATHER_H
#define RRCLIENT_SPACE_WEATHER_H
#include <glib.h>
G_BEGIN_DECLS
typedef struct {
   gboolean kp_valid, xray_valid, sfi_valid;
   double kp, xray_flux_w_m2, sfi_sfu;
   gint64 kp_observed, xray_observed, sfi_observed;
   gint64 kp_fetched, xray_fetched, sfi_fetched;
   char xray_class[16];
} rr_space_weather_snapshot_t;
/* Call from the owning GLib main context. Minimum refresh values are minutes.
 * Failed requests count toward minimum intervals; no concurrent duplicates. */
void rr_space_weather_refresh(guint kp_min_minutes,guint xray_min_minutes);
void rr_space_weather_snapshot(rr_space_weather_snapshot_t *out);
G_END_DECLS
#endif
