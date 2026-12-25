// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_AF_ZOOM_PREFS_H
#define RRCLIENT_AF_ZOOM_PREFS_H
#include <glib.h>
#include <math.h>
#define RR_AF_VIEW_DEFAULT_HZ 4000u
#define RR_AF_VIEW_MIN_HZ 125u
#define RR_AF_VIEW_MAX_HZ 192000u

/* Store absolute frequency bounds, not a fraction of the source clock.
 * A temporarily narrower source only constrains the displayed view. */
static inline unsigned rr_af_span_decode(const char *saved) {
   if (!saved || !*saved) {
      return RR_AF_VIEW_DEFAULT_HZ;
   }
   char *end = NULL;
   guint64 value = g_ascii_strtoull(saved, &end, 10);
   return end != saved && !*end && value >= RR_AF_VIEW_MIN_HZ &&
          value <= RR_AF_VIEW_MAX_HZ ? (unsigned)value : RR_AF_VIEW_DEFAULT_HZ;
}
static inline double rr_af_pan_decode(const char *saved) {
   if (!saved || !*saved) {
      return 0.;
   }
   char *end = NULL;
   double value = g_ascii_strtod(saved, &end);
   return end != saved && !*end && isfinite(value) && value >= 0. &&
          value <= RR_AF_VIEW_MAX_HZ ? value : 0.;
}
static inline void rr_af_view_bounds(unsigned preferred_span, double preferred_pan,
                                     unsigned limit, double *low, double *high) {
   double span = MIN(MAX(1u, preferred_span), MAX(1u, limit));
   *low = CLAMP(preferred_pan, 0., MAX(0., (double)limit - span));
   *high = *low + span;
}
#endif
