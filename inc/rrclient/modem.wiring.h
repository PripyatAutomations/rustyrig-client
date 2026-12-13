// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MODEM_WIRING_H
#define RRCLIENT_MODEM_WIRING_H
#include <stdbool.h>
#include <string.h>

/* Actual capture clock, not the listening bus or a proposed upsample.
 * This is shared by Patchbay cable snapping and core routing requests. */
static inline bool rr_modem_pcm_rate_compatible(const char *engine, unsigned rate) {
   if (!engine || !*engine) return false;
   if (!strcmp(engine,"acars") || !strcmp(engine,"fmlink")) return rate==48000;
   if (!strcmp(engine,"mt63") || !strcmp(engine,"pskr") ||
       !strcmp(engine,"psk8")) return rate==16000 || rate==44100 || rate==48000;
   /* Some legacy workers accept a disconnected source at creation. */
   return rate==0 || rate==16000 || rate==44100 || rate==48000;
}
#endif
