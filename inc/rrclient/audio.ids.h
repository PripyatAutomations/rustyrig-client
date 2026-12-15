// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_AUDIO_IDS_H
#define RRCLIENT_AUDIO_IDS_H
#include <glib.h>
#include <string.h>
/* Canonical device speaker mixer: local.dspN.speaker.hq ->
 * local.dspN.mix.speaker.hq. Returned string is owned by the caller. */
static inline gchar *rr_client_speaker_mixer_id(const char *speaker) {
   if (!speaker || !g_str_has_prefix(speaker, "local.dsp")) return NULL;
   const char *suffix = strstr(speaker, ".speaker.");
   if (!suffix) return NULL;
   return g_strdup_printf("%.*s.mix%s", (int)(suffix - speaker), speaker, suffix);
}
static inline gchar *rr_client_speaker_from_mixer(const char *mixer) {
   if (!mixer || !g_str_has_prefix(mixer, "local.dsp")) return NULL;
   const char *suffix = strstr(mixer, ".mix.speaker.");
   if (!suffix) return NULL;
   return g_strdup_printf("%.*s%s", (int)(suffix - mixer), mixer, suffix + 4);
}
static inline gboolean rr_client_is_speaker_mixer(const char *id) {
   return id && g_str_has_prefix(id, "local.dsp") && strstr(id, ".mix.speaker.") != NULL;
}
#endif
