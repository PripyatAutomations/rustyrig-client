//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_CONNECTING_H
#define RRCLIENT_CONNECTING_H
#include <stdbool.h>
#define RR_CONNECT_PROGRESS_EVENT "client.ui.connecting.progress"
enum {
   RR_CONNECT_PHASE_LOOKUP = 0,
   RR_CONNECT_PHASE_TRANSPORT = 1,
   RR_CONNECT_PHASE_AUTHORIZED = 2,
   RR_CONNECT_PHASE_CATALOG = 3,
   RR_CONNECT_PHASE_COMPLETE = 4,
   RR_CONNECT_PHASE_FAILED = 5
};
typedef struct {
   char profile[128];
   unsigned phase;
   bool background; /* Automatic reconnect: keep the GTK sign-on modal hidden. */
} rr_connect_progress_t;
void rrclient_connect_progress(const char *profile, unsigned phase);
/* Internal core connection-manager watchdog. False suppresses stale/duplicate progress. */
bool rrclient_connect_track(const char *profile, unsigned phase);
/* Informational only; the core always tracks timeouts even for hidden retries. */
bool rrclient_connect_background(const char *profile);
#endif
