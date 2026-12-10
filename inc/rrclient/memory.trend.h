/* SPDX-License-Identifier: GPL-2.0-only
 * RSS trend heuristic, intentionally distinct from a heap leak detector.
 * Samples are minute-scale baselines: allocations held by the process,
 * caches and allocator retention are all included in RSS. */
#ifndef RRCLIENT_MEMORY_TREND_H
#define RRCLIENT_MEMORY_TREND_H
#include <stddef.h>
#include <math.h>
#define RR_MEMORY_TREND_POINTS 60
typedef struct {
   double mib[RR_MEMORY_TREND_POINTS];
   unsigned used, next;
} rr_memory_trend_t;
typedef enum {
   RR_MEMORY_STABLE,
   RR_MEMORY_STEP,
   RR_MEMORY_SUSTAINED_GROWTH
} rr_memory_trend_result_t;
static inline void rr_memory_trend_add(rr_memory_trend_t *trend, double rss_mib) {
   if (!trend || !isfinite(rss_mib) || rss_mib < 0.) return;
   trend->mib[trend->next] = rss_mib;
   trend->next = (trend->next + 1) % RR_MEMORY_TREND_POINTS;
   if (trend->used < RR_MEMORY_TREND_POINTS) trend->used++;
}
static inline rr_memory_trend_result_t rr_memory_trend_check(const rr_memory_trend_t *trend,
                                                              double *change_mib) {
   if (change_mib) *change_mib = 0.;
   if (!trend || trend->used < 12) return RR_MEMORY_STABLE;
   unsigned n = trend->used;
   unsigned begin = (trend->next + RR_MEMORY_TREND_POINTS - n) % RR_MEMORY_TREND_POINTS;
   /* Smooth the endpoints; skip the first two seconds after a new action. */
   double first = 0., last = 0.;
   for (unsigned i = 0; i < 3; i++) {
      first += trend->mib[(begin + i) % RR_MEMORY_TREND_POINTS] / 3.;
      last += trend->mib[(begin + n - i - 1) % RR_MEMORY_TREND_POINTS] / 3.;
   }
   double delta = last - first;
   if (change_mib) *change_mib = delta;
   if (delta < 8.) return RR_MEMORY_STABLE;
   unsigned rises = 0, falls = 0;
   double biggest = 0.;
   for (unsigned i = 1; i < n; i++) {
      double previous = trend->mib[(begin + i - 1) % RR_MEMORY_TREND_POINTS];
      double current = trend->mib[(begin + i) % RR_MEMORY_TREND_POINTS];
      double difference = current - previous;
      if (difference > .4) rises++;
      if (difference < -.4) falls++;
      if (difference > biggest) biggest = difference;
   }
   /* A single inventory load or new decoder buffer is step growth, not a
    * repeated leak. Require rises across multiple sampling windows with
    * little recovery and without a dominating step. */
   if (biggest > delta * .45) return RR_MEMORY_STEP;
   if (rises >= 6 && rises >= falls * 2 && n >= 12)
      return RR_MEMORY_SUSTAINED_GROWTH;
   return RR_MEMORY_STABLE;
}
#endif
