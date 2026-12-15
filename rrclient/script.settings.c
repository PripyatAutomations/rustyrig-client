/* Client-owned RustyScript persisted settings bindings.
 * SPDX-License-Identifier: GPL-2.0-only */
#include "script.settings.h"
#include <rrclient/database.h>
#include <glib.h>
#include <string.h>

rrs_value_t *native_script_settings(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *user) {
   bool write = GPOINTER_TO_INT(user) != 0;
   if (argc != (write ? 2 : 1) || rrs_value_type(argv[0]) != RRS_STRING) {
      rrs_vm_raise(vm, "setting.get(key) / setting.set(key,value)");
      return NULL;
   }
   const char *name = rrs_value_string(argv[0]);
   if (!*name || strlen(name) > 160) {
      rrs_vm_raise(vm, "Invalid setting key");
      return NULL;
   }
   /* Stable across client restarts and script reloads; not generation-scoped. */
   char *key = g_strconcat("script.", name, NULL);
   if (!write) {
      char *value = rrclient_database_setting_get(key);
      rrs_value_t *ret = value ? rrs_string(value) : rrs_null();
      g_free(value);
      g_free(key);
      return ret;
   }
   char num[G_ASCII_DTOSTR_BUF_SIZE], *value = NULL;
   switch (rrs_value_type(argv[1])) {
      case RRS_STRING:
         value = g_strdup(rrs_value_string(argv[1]));
         break;
      case RRS_INT:
         value = g_strdup_printf("%" G_GINT64_FORMAT, (gint64)rrs_value_int(argv[1]));
         break;
      case RRS_FLOAT:
         g_ascii_dtostr(num, sizeof(num), rrs_value_float(argv[1]));
         value = g_strdup(num);
         break;
      case RRS_BOOL:
         value = g_strdup(rrs_value_bool(argv[1]) ? "true" : "false");
         break;
      default:
         rrs_vm_raise(vm, "Unsupported setting value");
         g_free(key);
         return NULL;
   }
   bool ok = rrclient_database_setting_set(key, value);
   g_free(value);
   g_free(key);
   return rrs_boolean(ok);
}
