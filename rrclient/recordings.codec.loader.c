// SPDX-License-Identifier: GPL-2.0-only
/* Client recording ABI proxy. The optional codec module owns FLAC, Vorbis
 * and Ogg; rrclient core needs only GModule and opaque encoder handles.
 * Windows currently retains the built-in implementation. */
#include <rrclient/recordings.codec.h>
#include <librustyaxe/core.h>
#include <glib.h>
#include <gmodule.h>
#include <string.h>

static struct {
   GModule *module;
   __typeof__(&rr_recording_encoder_open) encoder_open;
   __typeof__(&rr_recording_encoder_open_rate) encoder_open_rate;
   __typeof__(&rr_recording_encoder_open_format) encoder_open_format;
   __typeof__(&rr_recording_encoder_write) encoder_write;
   __typeof__(&rr_recording_encoder_close) encoder_close;
   __typeof__(&rr_recording_decoder_open) decoder_open;
   __typeof__(&rr_recording_decoder_seek) decoder_seek;
   __typeof__(&rr_recording_decoder_read) decoder_read;
   __typeof__(&rr_recording_decoder_rate) decoder_rate;
   __typeof__(&rr_recording_decoder_read_native) decoder_read_native;
   __typeof__(&rr_recording_decoder_duration) decoder_duration;
   __typeof__(&rr_recording_decoder_close) decoder_close;
} codecs;
static gsize codec_initialized;

static gboolean recording_codecs_ready(void) {
   if (g_once_init_enter(&codec_initialized)) {
      const char *directory = cfg_get("path.modules");
      if (!directory || !*directory)
         directory = "/usr/lib/rustyrig/modules/rrclient";
      char *path = g_build_filename(directory, "rrclient-recording-codecs.so", NULL);
      if (g_module_supported())
         codecs.module = g_module_open(path, G_MODULE_BIND_LOCAL);
#define RR_CODEC_RESOLVE(field, symbol) \
      (codecs.module && g_module_symbol(codecs.module, #symbol, (gpointer *)&codecs.field))
      gboolean ready =
         RR_CODEC_RESOLVE(encoder_open, rr_recording_encoder_open) &&
         RR_CODEC_RESOLVE(encoder_open_rate, rr_recording_encoder_open_rate) &&
         RR_CODEC_RESOLVE(encoder_open_format, rr_recording_encoder_open_format) &&
         RR_CODEC_RESOLVE(encoder_write, rr_recording_encoder_write) &&
         RR_CODEC_RESOLVE(encoder_close, rr_recording_encoder_close) &&
         RR_CODEC_RESOLVE(decoder_open, rr_recording_decoder_open) &&
         RR_CODEC_RESOLVE(decoder_seek, rr_recording_decoder_seek) &&
         RR_CODEC_RESOLVE(decoder_read, rr_recording_decoder_read) &&
         RR_CODEC_RESOLVE(decoder_rate, rr_recording_decoder_rate) &&
         RR_CODEC_RESOLVE(decoder_read_native, rr_recording_decoder_read_native) &&
         RR_CODEC_RESOLVE(decoder_duration, rr_recording_decoder_duration) &&
         RR_CODEC_RESOLVE(decoder_close, rr_recording_decoder_close);
#undef RR_CODEC_RESOLVE
      if (!ready) {
         Log(LOG_WARN, "recording.codec", "Recording codecs unavailable (%s). Install rustyrig-client-codecs and restart, or check path.modules.", path);
         if (codecs.module) g_module_close(codecs.module);
         memset(&codecs, 0, sizeof(codecs));
      }
      g_free(path);
      g_once_init_leave(&codec_initialized, 1);
   }
   return codecs.module != NULL;
}

rr_recording_encoder *rr_recording_encoder_open(const char *ogg, const char *flac,
                                               const rr_recording_tags *tags, const char *id) {
   return recording_codecs_ready() ? codecs.encoder_open(ogg, flac, tags, id) : NULL;
}
rr_recording_encoder *rr_recording_encoder_open_rate(const char *ogg, const char *flac,
                                                    const rr_recording_tags *tags, const char *id, unsigned rate) {
   return recording_codecs_ready() ? codecs.encoder_open_rate(ogg, flac, tags, id, rate) : NULL;
}
rr_recording_encoder *rr_recording_encoder_open_format(const char *ogg, const char *flac,
                                                      const rr_recording_tags *tags, const char *id,
                                                      unsigned rate, unsigned channels) {
   return recording_codecs_ready() ? codecs.encoder_open_format(ogg, flac, tags, id, rate, channels) : NULL;
}
gboolean rr_recording_encoder_write(rr_recording_encoder *encoder, const int16_t *pcm, size_t frames) {
   return recording_codecs_ready() && codecs.encoder_write(encoder, pcm, frames);
}
gboolean rr_recording_encoder_close(rr_recording_encoder *encoder) {
   return recording_codecs_ready() && codecs.encoder_close(encoder);
}
rr_recording_decoder *rr_recording_decoder_open(const char *path) {
   return recording_codecs_ready() ? codecs.decoder_open(path) : NULL;
}
gboolean rr_recording_decoder_seek(rr_recording_decoder *decoder, double seconds) {
   return recording_codecs_ready() && codecs.decoder_seek(decoder, seconds);
}
gssize rr_recording_decoder_read(rr_recording_decoder *decoder, int16_t *pcm, size_t frames) {
   return recording_codecs_ready() ? codecs.decoder_read(decoder, pcm, frames) : -1;
}
unsigned rr_recording_decoder_rate(const rr_recording_decoder *decoder) {
   return recording_codecs_ready() ? codecs.decoder_rate(decoder) : 0;
}
gssize rr_recording_decoder_read_native(rr_recording_decoder *decoder, int16_t *pcm, size_t frames) {
   return recording_codecs_ready() ? codecs.decoder_read_native(decoder, pcm, frames) : -1;
}
double rr_recording_decoder_duration(rr_recording_decoder *decoder) {
   return recording_codecs_ready() ? codecs.decoder_duration(decoder) : 0;
}
void rr_recording_decoder_close(rr_recording_decoder *decoder) {
   if (decoder && recording_codecs_ready()) codecs.decoder_close(decoder);
}
