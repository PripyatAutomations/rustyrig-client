//
// rrclient/ui.bell.c: Support for bells/sounds in the GUI
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/ui.h>
/* Bells are requests to the core graph source, not terminal/GTK bells.
 * No route means no audible UI sound. */
void ui_message_bell(void) {
   event_emit_message(&(rr_event_message_t){
      .name="client.audio.ui.bell", .sender="ui", .payload=NULL, .length=0
   });
}
