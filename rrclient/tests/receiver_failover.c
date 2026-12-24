// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/receiver.failover.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
   rr_failover_plan_t *p = rr_failover_plan_new();
   assert(p);
   assert(rr_failover_plan_add(p, "slow", 10));
   assert(rr_failover_plan_add(p, "fast", 100));
   assert(rr_failover_plan_add(p, "medium", 30));
   assert(!rr_failover_plan_add(p, "fast", 100));
   assert(rr_failover_plan_count(p) == 3);
   rr_failover_plan_start(p, false);
   assert(!strcmp(rr_failover_plan_next(p), "fast"));
   assert(!strcmp(rr_failover_plan_next(p), "medium"));
   assert(!strcmp(rr_failover_plan_next(p), "slow"));
   assert(!rr_failover_plan_next(p));
   rr_failover_plan_start(p, true);
   GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
   for (unsigned i = 0; i < 3; i++) {
      const char *next = rr_failover_plan_next(p);
      assert(next && !g_hash_table_contains(seen, next));
      g_hash_table_add(seen, (gpointer)next);
   }
   assert(!rr_failover_plan_next(p));
   assert(g_hash_table_size(seen) == 3);
   g_hash_table_unref(seen);
   rr_failover_plan_free(p);
   p = rr_failover_plan_new();
   assert(rr_failover_plan_add_ranked(p, "last", 100, 12));
   assert(rr_failover_plan_add_ranked(p, "older", 20, 1));
   assert(rr_failover_plan_add_ranked(p, "fresh-a", 1, 0));
   assert(rr_failover_plan_add_ranked(p, "fresh-b", 2, 0));
   for (unsigned trial = 0; trial < 100; trial++) {
      rr_failover_plan_start(p, true);
      const char *a = rr_failover_plan_next(p);
      const char *b = rr_failover_plan_next(p);
      assert(a && b && strcmp(a, b));
      assert(!strncmp(a, "fresh-", 6) && !strncmp(b, "fresh-", 6));
      assert(!strcmp(rr_failover_plan_next(p), "older"));
      assert(!strcmp(rr_failover_plan_next(p), "last"));
      assert(!rr_failover_plan_next(p));
   }
   rr_failover_plan_start(p, false);
   assert(!strcmp(rr_failover_plan_next(p), "last"));
   rr_failover_plan_free(p);
   puts("PASS: sequential priority, random shuffle and recent-candidate deferral");
   return 0;
}
