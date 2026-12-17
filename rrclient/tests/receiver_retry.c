// SPDX-License-Identifier: GPL-2.0-only
/* Test the shared directory policy with real entry structures. */
#include <assert.h>
#include <stdio.h>
#include <rrclient/receiver.directory.h>

int main(void) {
   receiver_directory_entry_t r = {.driver = "kiwi", .url = "http://radio.invalid:8073", .ext_api = 1};
   assert(receiver_directory_entry_accessible(&r));
   assert(receiver_directory_entry_listed_available(&r));
   r.users_max = 8;
   r.ext_api = 4;
   assert(receiver_directory_entry_can_retry(&r));
   assert(!receiver_directory_entry_listed_available(&r));
   r.users_max = 0;
   r.offline = true;
   assert(receiver_directory_entry_can_retry(&r));
   assert(receiver_directory_entry_accessible(&r)); /* Allow explicit retries. */
   assert(!receiver_directory_entry_listed_available(&r));
   r.offline = false;
   r.local_state = "unreachable";
   assert(receiver_directory_entry_accessible(&r));
   assert(!receiver_directory_entry_listed_available(&r));
   r.local_state = "restricted";
   assert(!receiver_directory_entry_accessible(&r));
   r.local_state = "good";
   assert(receiver_directory_entry_accessible(&r));
   r.flagged = true;
   assert(receiver_directory_entry_accessible(&r)); /* User override. */
   r.local_state = "unknown";
   assert(!receiver_directory_entry_accessible(&r));
   r.local_state = "good";
   r.ext_api = 0;
   assert(receiver_directory_entry_web_only(&r));
   assert(!receiver_directory_entry_can_retry(&r)); /* Good cannot override web-only. */
   r.ext_api = -1;
   assert(receiver_directory_entry_accessible(&r)); /* Unknown != denied. */
   r.flagged = false;
   r.deleted = true;
   assert(receiver_directory_entry_accessible(&r)); /* Stale metadata is not a denial. */
   r.deleted = false;
   r.local_state = "unknown";
   r.driver = "spyserver";
   assert(receiver_directory_entry_can_retry(&r)); /* Public native SpyServer. */
   r.driver = "openwebrx";
   assert(receiver_directory_entry_can_retry(&r));
   r.driver = "unsupported";
   assert(!receiver_directory_entry_can_retry(&r)); /* No invented adapter. */
   puts("PASS: Public native SDR retries, local Good override, strict web-only opt-out");
   return 0;
}
