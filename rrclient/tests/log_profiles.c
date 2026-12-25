/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <librustyaxe/logger.h>
#include "../gtk/gtk.log-profiles.h"

int main(void) {
   assert(!strcmp(log_presets[0].name, "Normal"));
   assert(!strcmp(log_presets[0].rules, "*:warn,client.health:info,cluster.health:info"));
   assert(log_presets[0].server_rules && !*log_presets[0].server_rules);
   assert(rr_server_log_action("", false) == RR_SERVER_LOG_NEEDS_RULES);
   assert(rr_server_log_action(NULL, false) == RR_SERVER_LOG_NEEDS_RULES);
   assert(rr_server_log_action(" \t", true) == RR_SERVER_LOG_NEEDS_RULES);
   assert(rr_server_log_action("", true) == RR_SERVER_LOG_RESET);
   assert(rr_server_log_action("media.decoder:debug", false) == RR_SERVER_LOG_APPLY);
   log_clear_filters();
   assert(log_add_filter("*", LOG_WARN));
   assert(debug_filter("media.decoder", LOG_INFO));
   assert(!debug_filter("media.decoder", LOG_WARN));
   assert(!debug_filter("media.decoder", LOG_CRIT));
   assert(!debug_filter("media.decoder", LOG_AUDIT));

   unsigned remote = 0;
   for (unsigned i = 1; i < G_N_ELEMENTS(log_presets); ++i) {
      const LogPreset *preset = &log_presets[i];
      assert(strcmp(preset->name, log_presets[0].name) != 0);
      if (!preset->server_rules) continue;
      if (!logger_diagnostic_override_set(preset->server_rules, 300))
         g_error("Rejected built-in server preset: %s", preset->name);
      assert(logger_diagnostic_override_remaining() > 0);
      assert(debug_filter("auth.login", LOG_DEBUG));
      assert(debug_filter("media.auth", LOG_DEBUG));
      assert(debug_filter("ws.chat", LOG_DEBUG));
      if (!strcmp(preset->name, "Transmit audio / PTT")) {
         assert(!debug_filter("media.decoder", LOG_DEBUG));
         assert(!debug_filter("audio.ic", LOG_DEBUG));
         assert(!debug_filter("audio.graph.playback", LOG_DEBUG));
      }
      if (!strcmp(preset->name, "Audio devices / no sound")) {
         assert(!debug_filter("audio.graph.capture", LOG_DEBUG));
         assert(!debug_filter("audio.graph.playback", LOG_DEBUG));
      }
      if (!strcmp(preset->name, "Remote Routing / Apply"))
         assert(!debug_filter("routing", LOG_DEBUG));
      ++remote;
   }
   assert(remote >= 5);
   assert(!logger_diagnostic_override_set("*:warn", 300));
   assert(logger_diagnostic_override_set(log_presets[0].server_rules, 0));
   assert(!logger_diagnostic_override_remaining());
   assert(debug_filter("media.decoder", LOG_DEBUG));
   log_clear_filters();
   puts("PASS: quiet defaults, server preset validation and protected audit/security filtering");
}
