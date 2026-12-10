//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
// rrclient/rrclient.c
// Client connection state & core connect/disconnect/poll/autoconnect.
// Moved here from librrprotocol/rrclient.c - the library must not contain
// client behavior.
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/rrclient.h>
#include <rrclient/process.roles.h>
#include <glib.h>
#include <unistd.h>

#include <rrclient/ui.h>
#include <rrclient/connman.h>
#include <rrclient/dcc.h>
#include <rrclient/media.direct.h>
#include <librrprotocol/ws.h>
#include <librrprotocol/vfo.h>


/* The client core owns process roles; GTK only reads the registry. A fixed
 * bounded table avoids allocations and holds one short mutex per lookup.
 * These PIDs are also checked against /proc stat start ticks so recycled
 * process IDs can never borrow an earlier worker's category. */
#define RR_CLIENT_PROCESS_SLOTS 128
typedef struct {
   pid_t pid;
   uint64_t start_ticks;
   rr_client_process_role_t role;
} rr_client_process_entry_t;
static rr_client_process_entry_t rr_client_process_slots[RR_CLIENT_PROCESS_SLOTS];
static GMutex rr_client_process_lock;

static uint64_t rrclient_process_start_ticks(pid_t pid) {
#ifdef __linux__
   char path[64], line[4096];
   g_snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
   FILE *file = fopen(path, "r");
   if (!file) return 0;
   gboolean ok = fgets(line, sizeof(line), file) != NULL;
   fclose(file);
   if (!ok) return 0;
   char *end = strrchr(line, ')');
   if (!end || end[1] != ' ') return 0;
   unsigned field = 3;
   char *save = NULL;
   for (char *tok = strtok_r(end + 2, " ", &save); tok;
        tok = strtok_r(NULL, " ", &save), field++) {
      if (field == 22) return g_ascii_strtoull(tok, NULL, 10);
   }
#else
   (void)pid;
#endif
   return 0;
}

void rrclient_process_role_add(pid_t pid, rr_client_process_role_t role) {
   if (pid <= 0 || role <= RR_CLIENT_PROCESS_UNREGISTERED ||
       role > RR_CLIENT_PROCESS_OTHER) return;
   uint64_t start = rrclient_process_start_ticks(pid);
   if (!start) return;
   g_mutex_lock(&rr_client_process_lock);
   unsigned slot = RR_CLIENT_PROCESS_SLOTS;
   for (unsigned i = 0; i < RR_CLIENT_PROCESS_SLOTS; i++) {
      if (rr_client_process_slots[i].pid == pid) {
         slot = i;
         break;
      }
      if (!rr_client_process_slots[i].pid && slot == RR_CLIENT_PROCESS_SLOTS)
         slot = i;
   }
   if (slot < RR_CLIENT_PROCESS_SLOTS)
      rr_client_process_slots[slot] = (rr_client_process_entry_t){pid, start, role};
   g_mutex_unlock(&rr_client_process_lock);
}

void rrclient_process_role_remove(pid_t pid) {
   if (pid <= 0) return;
   g_mutex_lock(&rr_client_process_lock);
   for (unsigned i = 0; i < RR_CLIENT_PROCESS_SLOTS; i++) {
      if (rr_client_process_slots[i].pid == pid) {
         rr_client_process_slots[i] = (rr_client_process_entry_t){0};
         break;
      }
   }
   g_mutex_unlock(&rr_client_process_lock);
}

rr_client_process_role_t rrclient_process_role_lookup(pid_t pid, uint64_t start_ticks) {
   if (pid <= 0 || !start_ticks) return RR_CLIENT_PROCESS_UNREGISTERED;
   rr_client_process_role_t role = RR_CLIENT_PROCESS_UNREGISTERED;
   g_mutex_lock(&rr_client_process_lock);
   for (unsigned i = 0; i < RR_CLIENT_PROCESS_SLOTS; i++) {
      if (rr_client_process_slots[i].pid != pid) continue;
      if (rr_client_process_slots[i].start_ticks == start_ticks)
         role = rr_client_process_slots[i].role;
      else
         rr_client_process_slots[i] = (rr_client_process_entry_t){0};
      break;
   }
   g_mutex_unlock(&rr_client_process_lock);
   return role;
}

/* Compatibility token for the currently selected connection. */
char session_token[HTTP_TOKEN_LEN + 1];
const char *login_user = NULL;

/* Selected client sessions are transport-independent. */

rrconn_t *ws_tx_conn = NULL;
#ifdef USE_MONGOOSE
extern struct mg_mgr mgr;
#endif

bool rrclient_connect(const char *url) {
   return rrclient_connect_url(NULL, url);
}

bool rrclient_disconnect(void) {
   return disconnect_server(server_name);
}

void rrclient_poll_events(void) {
   rrclient_direct_poll();
   rrclient_dcc_poll();
#ifdef USE_MONGOOSE
   mg_mgr_poll(&mgr, 0);
#endif // USE_MONGOOSE
   /* Drain RTP again after transport dispatch, also on native-only builds. */
   rrclient_direct_poll();
}

bool rrclient_autoconnect(void) {
   const char *server = cfg_get_exp("server.auto-connect");

   if (server) {
      char server_name[256];
      snprintf(server_name, sizeof(server_name), "%s", server);
      free((void *)server);

      char fullkey[1024];
      snprintf(fullkey, sizeof(fullkey), "server:%s.server.url", server_name);
      const char *url = cfg_get_exp(fullkey);

      if (url) {
         rrclient_connect(url);
         free((void *)url);
      }
   }

   return false;
}
