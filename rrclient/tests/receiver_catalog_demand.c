// SPDX-License-Identifier: GPL-2.0-only
/* Test the actual public catalog state machine without contacting any host. */
#include <assert.h>
#include "../receiver.catalog.public.c"

static rrconn_t peer = {.is_ws = true, .authenticated = true};
static unsigned statuses, lists, refreshes;

GMainContext *rrclient_core_context(void) {
   return g_main_context_default();
}

rrconn_t *rrclient_receiver_catalog_connection(void) {
   return &peer;
}

bool ws_send_dict(rrconn_t *from, rrconn_t *to, dict *message, int opcode) {
   (void)from;
   (void)opcode;
   assert(to == &peer);
   const char *cmd = dict_get(message, "directory.cmd", "");
   if (!strcmp(cmd, "status")) {
      statuses++;
   } else if (!strcmp(cmd, "list")) {
      lists++;
   } else if (!strcmp(cmd, "refresh")) {
      refreshes++;
   } else {
      assert(0);
   }
   return true;
}

bool receiver_directory_import_global_snapshot(const char *data, size_t length, const char *origin, time_t fetched) {
   (void)fetched;
   (void)data;
   (void)length;
   (void)origin;
   assert(0); /* This fixture tests metadata, never imports a snapshot. */
   return false;
}

static void status(Catalog *c, bool fetching, bool cached) {
   dict *message = dict_new();
   dict_add(message, "directory.provider", c->id);
   dict_add(message, "directory.request", c->token);
   dict_add(message, "directory.cmd", "status");
   dict_add_bool(message, "directory.fetching", fetching);
   dict_add(message, "directory.digest", cached ?
      "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" : "");
   dict_add_ullong(message, "directory.generation", 7);
   char *json = dict2json(message);
   received(NULL, json, &peer, NULL);
   free(json);
   dict_free(message);
}

/* Start the delayed status phase without waiting for the wall clock. */
static bool begin_request(Catalog *c, bool force) {
   if (!request_one(c, &peer, force, 250)) return false;
   assert(c->start_timer);
   rrclient_core_source_cancel(&c->start_timer);
   c->start_timer = 0;
   catalog_start(c);
   return true;
}

int main(void) {
   Catalog *c = &catalogs[0];
   assert(!statuses && !lists && !refreshes);
   assert(begin_request(c, false));
   assert(c->awaiting_status && statuses == 1 && !lists && !c->start_timer);
   status(c, true, true); /* Stale cache while upstream HTTP runs. */
   assert(c->awaiting_status && !lists);
   assert(request_one(c, &peer, false, 250)); /* Reopening coalesces. */
   assert(statuses == 1 && !lists);
   rrclient_core_source_cancel(&c->timer);
   expired(c);
   assert(statuses == 2 && !lists);
   status(c, false, true);
   assert(!c->awaiting_status && lists == 1);
   status(c, false, true); /* Status accompanying list is not a new request. */
   assert(lists == 1);
   reset(c);
   assert(begin_request(c, false));
   status(c, false, false); /* Disabled or failed provider with no cache. */
   assert(!c->connection && !c->timer && lists == 1);
   assert(begin_request(c, true));
   assert(refreshes == 1 && c->awaiting_status);
   status(c, true, false);
   assert(lists == 1);
   status(c, false, true);
   assert(lists == 2);
   reset(c);
   puts("PASS: demand-driven status, in-flight coalescing, fresh snapshot transfer and manual refresh");
   return 0;
}
