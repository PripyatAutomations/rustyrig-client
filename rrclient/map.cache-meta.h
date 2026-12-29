// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MAP_CACHE_META_H
#define RRCLIENT_MAP_CACHE_META_H
#include <glib.h>
/* Shared cache provenance: retrieval time is NOT observation time.
 * Unknown observation times remain unknown. Cached snapshots must not
 * masquerade as currently observed weather, spots or RF conditions. */
typedef struct {
   const char *source, *url, *error;
   gint64 retrieved_at, last_attempt_at;
   gint64 oldest_observed_at, newest_observed_at;
   gint64 stale_after_seconds;
   guint records;
   gboolean has_data, fetching;
} rr_map_cache_meta_t;
/* Caller owns result. Applies the same status semantics to every map feed. */
char *rr_map_cache_meta_format(const rr_map_cache_meta_t *meta,gint64 now);
#endif
