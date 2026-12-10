//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
/* Connection progress events; no GTK dependency in the core client. */
#include <string.h>
#include <stdio.h>
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <rrclient/connecting.h>

/* Standalone presentation tests may omit the connection manager. */
extern bool rrclient_connect_track(const char *, unsigned) __attribute__((weak));
extern bool rrclient_connect_background(const char *) __attribute__((weak));

void rrclient_connect_progress(const char *profile, unsigned phase) {
   if (!profile || !*profile) {
      return;
   }
   if (rrclient_connect_track && !rrclient_connect_track(profile, phase)) return;
   rr_connect_progress_t value = {0};
   snprintf(value.profile, sizeof(value.profile), "%s", profile);
   value.phase = phase;
   value.background = rrclient_connect_background && rrclient_connect_background(profile);
   event_emit_message(&(rr_event_message_t){.name = RR_CONNECT_PROGRESS_EVENT, .sender = "core", .payload = &value, .length = sizeof(value)});
}
