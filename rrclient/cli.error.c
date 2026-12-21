//
// librrprotocol/cli.error.c: Client error handling
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// Do not pay money for this, except donations to the project, if you wish to.
// The software is not for sale. It is freely available, always.
//
// Licensed under MIT license, if built without mongoose or GPL if built with.

#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>

extern time_t now;

bool ws_handle_error_msg(rrconn_t *cptr, dict *d) {
   if (!cptr || !d) {
      Log(LOG_WARN, "remote.error",
          "Cannot process remote error: connection or message missing");
      return false;
   }
   if (!dict_get(d, "error.from", NULL))
      dict_add(d, "error.from", "***SERVER***");

   /* Include remote error details in tester logs, not just UI events.
    * Remote text is untrusted: bound it and flatten control characters. */
   const char *origin = dict_get(d, "error.from", "***SERVER***");
   const char *message = dict_get(d, "error.msg", NULL);
   char from[81], detail[321];
   snprintf(from, sizeof(from), "%.80s", origin ? origin : "***SERVER***");
   snprintf(detail, sizeof(detail), "%.320s",
            message && *message ? message : "Remote error has no description");
   for (char *p = from; *p; p++)
      if ((unsigned char)*p < 32 || (unsigned char)*p == 127) *p = ' ';
   for (char *p = detail; *p; p++)
      if ((unsigned char)*p < 32 || (unsigned char)*p == 127) *p = ' ';
   Log(LOG_WARN, "remote.error", "Remote error from %s: %s", from, detail);
   event_emit_dict("error", cptr, d);
   return true;
}
