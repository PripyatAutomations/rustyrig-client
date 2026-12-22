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
#include <rrclient/connman.h>

extern time_t now;

bool ws_handle_error_msg(rrconn_t *cptr, dict *d) {
   if (!cptr || !d) {
      Log(LOG_WARN, "remote.error",
          "Cannot process remote error: connection or message missing");
      return false;
   }
   /* The receiving connection is authoritative for the immediate peer.
    * An error forwarded by a relay may name a different origin. Do not
    * confuse the peer with the owner of a remote room. */
   const char *profile = rrclient_connection_name(cptr);
   const char *domain = rrclient_connection_domain(cptr);
   const char *origin = dict_get(d, "error.from", NULL);
   const bool generic = !origin || !*origin || !strcmp(origin, "***SERVER***");
   const char *peer = domain && *domain ? domain : profile && *profile ? profile : "unknown peer";
   if (generic) {
      dict_add(d, "error.from", peer);
      origin = peer;
   }
   const char *message = dict_get(d, "error.msg", NULL);
   char from[81], via[81], node[161], detail[513];
   snprintf(from, sizeof(from), "%.80s", origin);
   snprintf(via, sizeof(via), "%.80s", profile && *profile ? profile : "(unknown profile)");
   snprintf(node, sizeof(node), "%.160s", peer);
   snprintf(detail, sizeof(detail), "%.512s",
            message && *message ? message : "Remote error has no description");
   char *fields[] = {from, via, node, detail};
   for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
      for (char *p = fields[i]; *p; p++) {
         if ((unsigned char)*p < 32 || (unsigned char)*p == 127) {
            *p = ' ';
         }
      }
   }
   Log(LOG_WARN, "remote.error", "Remote error from %s via profile=%s peer=%s: %s",
       from, via, node, detail);
   event_emit_dict("error", cptr, d);
   return true;
}
