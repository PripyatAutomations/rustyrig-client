// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_RF_ZOOM_PREFS_H
#define RRCLIENT_RF_ZOOM_PREFS_H
#include <glib.h>
#include <math.h>
#include <stdlib.h>

/* Persist one logical RF zoom (octaves) per waterfall. Earlier clients saved
 * native receiver zoom in the integer field but, on remote SDRs, mistakenly
 * saved the entire display zoom in the fractional field. Read both formats.
 * Newly written settings always have a true fraction below 1. */
static inline double rr_rf_zoom_decode(const char *saved, double fallback) {
   if (!saved || !*saved) return fallback;
   /* v2 distinguishes an intentional 1x preference from legacy 0:0,
    * which older clients wrote merely by closing an untouched widget. */
   if (g_str_has_prefix(saved, "v2:")) {
      char *end = NULL;
      double zoom = g_ascii_strtod(saved + 3, &end);
      return end != saved + 3 && !*end && isfinite(zoom) &&
             zoom >= 0. && zoom <= 6. ? zoom : fallback;
   }
   if (!strcmp(saved, "0:0")) return fallback;
   char *native_end = NULL;
   unsigned long native = strtoul(saved, &native_end, 10);
   if (native_end == saved || *native_end != ':' || native > 6) return fallback;
   char *fraction_end = NULL;
   double fraction = g_ascii_strtod(native_end + 1, &fraction_end);
   if (fraction_end == native_end + 1 || *fraction_end ||
       !isfinite(fraction) || fraction < 0. || fraction > 6.) return fallback;
   const double value = fraction >= 1. ? fraction : native + fraction;
   return value <= 6. ? value : fallback;
}
static inline char *rr_rf_zoom_encode(double zoom) {
   double clamped = isfinite(zoom) ? CLAMP(zoom, 0., 6.) : 2.;
   char value[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(value, sizeof(value), clamped);
   return g_strdup_printf("v2:%s", value);
}
static inline void rr_rf_zoom_local_levels(double preferred, unsigned low,
                                            unsigned high, unsigned *native,
                                            double *fractional) {
   double effective = CLAMP(preferred, (double)low, (double)high);
   *native = (unsigned)floor(effective);
   *fractional = effective - *native;
}
#endif
