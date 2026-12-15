/* Client-owned RustyScript SDR discovery and connection bindings.
 * SPDX-License-Identifier: GPL-2.0-only */
#include "script.sdr.h"
#include <rrclient/receiver.connect.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/rrclient.h>
#include <glib.h>
#include <string.h>

rrs_value_t *native_sdr_favorite(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *unused) {
   (void)unused;
   if (argc != 2 || rrs_value_type(argv[0]) != RRS_INT || rrs_value_type(argv[1]) != RRS_STRING || rrs_value_int(argv[0]) <= 0 ||
       rrs_value_int(argv[0]) > 30000000) {
      rrs_vm_raise(vm, "sdr.connect_favorite(frequency_hz, mode): expected 1..30000000 Hz");
      return NULL;
   }
   char *mode = g_ascii_strup(rrs_value_string(argv[1]), -1);
   const char *modes[] = {"AM", "SAM", "USB", "LSB", "CW", "CWR", "FM", "NFM", "IQ"};
   bool valid = false;
   for (unsigned i = 0; i < G_N_ELEMENTS(modes); i++) {
      if (!strcmp(mode, modes[i])) {
         valid = true;
         break;
      }
   }
   if (!valid) {
      g_free(mode);
      rrs_vm_raise(vm, "Unsupported SDR mode");
      return NULL;
   }
   char *url = rrclient_receiver_connect_favorite(rrs_value_int(argv[0]), mode);
   g_free(mode);
   rrs_value_t *result = url ? rrs_string(url) : rrs_null();
   g_free(url);
   return result;
}

/* Command parsing is deliberately separate from SDR lifecycle operations. */
rrs_value_t *native_sdr_args(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *unused) {
   (void)unused;
   if (argc != 1 || rrs_value_type(argv[0]) != RRS_STRING) {
      rrs_vm_raise(vm, "sdr.parse(args)");
      return NULL;
   }
   gchar **words = g_strsplit_set(rrs_value_string(argv[0]), " \t", -1);
   const char *parts[4] = {0};
   unsigned count = 0;
   for (unsigned i = 0; words[i]; i++) {
      if (*words[i]) {
         if (count == 4) {
            break;
         }
         parts[count++] = words[i];
      }
   }
   rrs_value_t *out = rrs_dictionary();
   const char *op = count ? parts[0] : "help";
   const char *target = count > 1 ? parts[1] : "";
   const char *mode = count > 2 ? parts[2] : "USB";
   const char *freq = target;
   if (g_ascii_isdigit(*op)) {
      freq = op;
      mode = count > 1 ? parts[1] : "USB";
      op = "open";
      if (count > 2) {
         op = "help";
      }
   } else if (!g_ascii_strcasecmp(op, "open")) {
      if (count < 2 || count > 3) {
         op = "help";
      }
   } else if ((!g_ascii_strcasecmp(op, "close") && count != 2) || (g_ascii_strcasecmp(op, "close") && count > 1)) {
      op = "help";
   }
   char *end = NULL;
   guint64 hz = g_ascii_strtoull(freq, &end, 10);
   if (!*freq || !end || *end || hz > 30000000) {
      hz = 0;
   }
   char *lower = g_ascii_strdown(op, -1);
   rrs_value_t *v = rrs_string(lower);
   rrs_dict_put(out, "action", v);
   rrs_value_free(v);
   v = rrs_integer(hz);
   rrs_dict_put(out, "hz", v);
   rrs_value_free(v);
   v = rrs_string(mode);
   rrs_dict_put(out, "mode", v);
   rrs_value_free(v);
   v = rrs_string(target);
   rrs_dict_put(out, "target", v);
   rrs_value_free(v);
   g_free(lower);
   g_strfreev(words);
   return out;
}
rrs_value_t *native_sdr_manage(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *user) {
   int op = GPOINTER_TO_INT(user);
   if (argc != (op == 2 ? 1 : 0) || (op == 2 && rrs_value_type(argv[0]) != RRS_STRING)) {
      rrs_vm_raise(vm, "sdr.favorites(), sdr.list(), sdr.disconnect(url_or_room)");
      return NULL;
   }
   if (!g_main_context_is_owner(rrclient_core_context())) {
      rrs_vm_raise(vm, "SDR management requires the core execution context");
      return NULL;
   }
   if (op == 2) {
      return rrs_boolean(rrclient_receiver_disconnect_target(rrs_value_string(argv[0])));
   }
   GString *out = g_string_new("");
   for (size_t i = 0; i < receiver_directory_count(); i++) {
      const receiver_directory_entry_t *r = receiver_directory_receiver(i);
      if (!r || (op == 0 ? !r->favorite : !rrclient_receiver_is_connected(r->url))) {
         continue;
      }
      g_string_append_printf(out, "%s — %s%s\n", r->url, r->name ? r->name : "", op == 0 && !receiver_directory_entry_accessible(r) ? " [unavailable]" : "");
   }
   rrs_value_t *result = rrs_string(out->str);
   g_string_free(out, TRUE);
   return result;
}

