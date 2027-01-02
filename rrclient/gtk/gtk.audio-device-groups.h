/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RR_GTK_AUDIO_DEVICE_GROUPS_H
#define RR_GTK_AUDIO_DEVICE_GROUPS_H
#include <glib.h>

static inline unsigned rr_audio_group_order(const char *backend) {
   static const char *const order[] = {
      "none", "pulse", "alsa", "coreaudio", "wasapi", "synthetic"
   };
   for (unsigned i = 0; i < G_N_ELEMENTS(order); i++) {
      if (!g_strcmp0(backend, order[i])) {
         return i;
      }
   }
   return !g_strcmp0(backend, "unavailable") ? 100u : 50u;
}
static inline int rr_audio_group_compare(const char *a, const char *b) {
   unsigned x = rr_audio_group_order(a), y = rr_audio_group_order(b);
   if (x != y) {
      return x < y ? -1 : 1;
   }
   return g_strcmp0(a, b);
}
static inline const char *rr_audio_group_label(const char *backend) {
   if (!g_strcmp0(backend, "none")) {
      return "System Managed";
   }
   if (!g_strcmp0(backend, "pulse")) {
      return "PulseAudio / PipeWire";
   }
   if (!g_strcmp0(backend, "alsa")) {
      return "ALSA";
   }
   if (!g_strcmp0(backend, "coreaudio")) {
      return "Core Audio";
   }
   if (!g_strcmp0(backend, "wasapi")) {
      return "WASAPI";
   }
   if (!g_strcmp0(backend, "synthetic")) {
      return "Test sources";
   }
   if (!g_strcmp0(backend, "unavailable")) {
      return "Unavailable / saved";
   }
   return backend && *backend ? backend : "Other";
}
/* Keep display strings bounded without changing the underlying device ID.
 * GTK may further ellipsize the label to fit the allocated column. */
static inline gchar *rr_audio_device_short_label(const char *description, const char *name) {
   const char *full = description && *description ? description : name;
   gchar *valid = g_utf8_make_valid(full ? full : "", -1);
   if (g_utf8_strlen(valid, -1) > 48) {
      gchar *prefix = g_utf8_substring(valid, 0, 28);
      gchar *suffix = g_utf8_substring(valid, g_utf8_strlen(valid, -1) - 16, g_utf8_strlen(valid, -1));
      gchar *shortened = g_strconcat(prefix, "…", suffix, NULL);
      g_free(prefix);
      g_free(suffix);
      g_free(valid);
      return shortened;
   }
   return valid;
}
#endif
