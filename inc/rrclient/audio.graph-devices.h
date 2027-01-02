/* SPDX-License-Identifier: GPL-2.0-only
 * Graph-owned local audio device inventory. The document records selected
 * physical endpoints; runtime stream wiring remains a separate graph concern.
 * A document with no devices delegates to PulseAudio/PipeWire defaults.
 */
#ifndef RRCLIENT_AUDIO_GRAPH_DEVICES_H
#define RRCLIENT_AUDIO_GRAPH_DEVICES_H
#include <glib.h>
#include <string.h>

#define RR_AUDIO_GRAPH_DEVICES_KEY "audio.graph.devices.v1"

/* Derive an ordered host selection from the graph device records. The
 * returned list is only an adapter for the existing device enumerator. */
static inline char *rr_audio_graph_devices_list(const char *document,
                                                 gboolean capture) {
   GString *list = g_string_new(NULL);
   GKeyFile *file = g_key_file_new();
   if (!document || !*document ||
       !g_key_file_load_from_data(file, document, strlen(document),
                                  G_KEY_FILE_NONE, NULL)) {
      g_key_file_unref(file);
      return g_string_free(list, FALSE);
   }
   gint count = g_key_file_get_integer(file, "devices", "count", NULL);
   if (count < 0 || count > 512)
      count = 0;
   for (gint i = 0; i < count; i++) {
      char group[32];
      g_snprintf(group, sizeof(group), "device.%d", i);
      char *direction = g_key_file_get_string(file, group, "direction", NULL);
      char *name = g_key_file_get_string(file, group, "identity", NULL);
      if (direction && name && *name && strlen(name) < 256 &&
          g_utf8_validate(name, -1, NULL) &&
          !strchr(name, ';') &&
          !strcmp(direction, capture ? "capture" : "playback")) {
         if (list->len)
            g_string_append_c(list, ';');
         g_string_append(list, name);
      }
      g_free(name);
      g_free(direction);
   }
   g_key_file_unref(file);
   return g_string_free(list, FALSE);
}

/* Store selected devices as independent records, not two parallel config
 * strings. Stable runtime graph IDs remain associated with device identity
 * through the existing device-slot registry. */
static inline char *rr_audio_graph_devices_document(const char *captures,
                                                     const char *playbacks) {
   GKeyFile *file = g_key_file_new();
   const char *selection[] = {captures, playbacks};
   guint count = 0;
   for (unsigned direction = 0; direction < G_N_ELEMENTS(selection); direction++) {
      gchar **names = g_strsplit(selection[direction] ? selection[direction] : "",
                                 ";", -1);
      for (guint i = 0; names[i]; i++) {
         char *name = g_strstrip(names[i]);
         if (!*name || !strcmp(name, "none") || strlen(name) >= 256 ||
             !g_utf8_validate(name, -1, NULL))
            continue;
         char group[32];
         g_snprintf(group, sizeof(group), "device.%u", count++);
         g_key_file_set_string(file, group, "direction",
                               direction ? "playback" : "capture");
         g_key_file_set_string(file, group, "identity", name);
      }
      g_strfreev(names);
   }
   g_key_file_set_integer(file, "devices", "version", 1);
   g_key_file_set_integer(file, "devices", "count", (gint)count);
   char *data = g_key_file_to_data(file, NULL, NULL);
   g_key_file_unref(file);
   return data;
}
#endif
