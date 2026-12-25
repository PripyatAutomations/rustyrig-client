// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_ROOMTX_CODEC_POLICY_H
#define RRCLIENT_ROOMTX_CODEC_POLICY_H
#include <stdbool.h>

/* Codec readiness is deliberately independent of the PTT grant.
 * Prewarm only a usable, subscribed TX channel with an explicitly wired
 * audio/PTT path (or an already confirmed grant). RF TX remains blocked
 * separately by the server-confirmed grant and graph's PTT input. */
static inline bool rr_roomtx_codec_wanted(bool negotiated,
                                           bool graph_wired,
                                           bool grant_confirmed) {
   return negotiated && (graph_wired || grant_confirmed);
}

#endif
