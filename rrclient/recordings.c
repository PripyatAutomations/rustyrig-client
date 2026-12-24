// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
// Client-side PCM recording and playback. GPL-2.0-only.
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <rrclient/recordings.h>
#include <rrclient/recordings.codec.h>
#include <librustyrig/audio.engine.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#define read _read
#define write _write
#define close _close
#else
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <pthread.h>
#endif
#include <errno.h>
#include <stdio.h>

#define RATE 16000
#define QUEUE_FRAMES (48000u * 4u)
typedef struct {
   GMutex lock;
   GCond ready;
   int16_t *ring;
   size_t head, used;
   gboolean recording, stopping, failed, collecting, rate_mismatch;
   gint accepting;
   unsigned track;
   gboolean pause_silence;
   guint64 silence_frames, tail_frames;
   gint64 last_pcm_us;
   rr_recording_wave_bin wave[RR_RECORDING_LIVE_BINS], peak;
   unsigned wave_head, wave_count, peak_frames;
   GThread *worker;
   rr_recording_tags tags;
   char *ogg, *flac, *id;
   guint64 dropped, frames;
   unsigned rate;
   char source[64], channel;
   char stop_reason[128];
   gint64 started_us, stopped_us;
} Recorder;
/* Snapshot metadata before handing the request to the encoder thread. Never retain GTK-owned strings beyond the initiating callback. */
static void recording_tags_copy(rr_recording_tags *dst, const rr_recording_tags *src) {
   dst->title = g_strdup(src->title);
   dst->user = g_strdup(src->user);
   dst->start_time = g_strdup(src->start_time);
   dst->site = g_strdup(src->site);
   dst->server = g_strdup(src->server);
   dst->rig = g_strdup(src->rig);
   dst->vfo = g_strdup(src->vfo);
   dst->frequency = g_strdup(src->frequency);
   dst->mode = g_strdup(src->mode);
   dst->grid = g_strdup(src->grid);
   dst->latitude = g_strdup(src->latitude);
   dst->longitude = g_strdup(src->longitude);
   dst->location_source = g_strdup(src->location_source);
   dst->sources = g_strdup(src->sources);
}

static void recording_tags_clear(rr_recording_tags *tags) {
   g_free((char *)tags->title);
   g_free((char *)tags->user);
   g_free((char *)tags->start_time);
   g_free((char *)tags->site);
   g_free((char *)tags->server);
   g_free((char *)tags->rig);
   g_free((char *)tags->vfo);
   g_free((char *)tags->frequency);
   g_free((char *)tags->mode);
   g_free((char *)tags->grid);
   g_free((char *)tags->latitude);
   g_free((char *)tags->longitude);
   g_free((char *)tags->location_source);
   g_free((char *)tags->sources);
   memset(tags, 0, sizeof(*tags));
}

static Recorder recorders[RR_RECORDING_CHANNEL_MAX + 1];
static gsize initialized;
static GMutex playback_lock;
static GCond playback_ready;
static gboolean playback_stop;
static GThread *playback_thread;
static char *playback_path;
static rr_recording_playback_fn playback_output;
static rr_recording_playback_dual_fn playback_dual_output;
static unsigned playback_hq_rate;
static GMutex wave_lock;
static GCond wave_finished;
static guint64 wave_generation;
static unsigned wave_workers;
static gboolean wave_shutting_down;
static gboolean playback_seek, playback_reverse, playback_paused;
static double playback_target;

static void ensure_init(void) {
   if (g_once_init_enter(&initialized)) {
      for (unsigned i = 0; i <= RR_RECORDING_CHANNEL_MAX; i++) {
         g_mutex_init(&recorders[i].lock);
         g_cond_init(&recorders[i].ready);
         recorders[i].track = i;
      }
      g_mutex_init(&playback_lock);
      g_cond_init(&playback_ready);
      g_mutex_init(&wave_lock);
      g_cond_init(&wave_finished);
      g_once_init_leave(&initialized, 1);
   }
}

char *rr_recordings_directory(void) {
   const char *home = g_get_home_dir();
   char *dir = g_build_filename(home, ".local", "share", "rustyrig", "recordings", NULL);
   g_mkdir_with_parents(dir, 0700);

   return dir;
}

static char *safe(const char *text) {
   char *s = g_strdup(text && *text ? text : "unknown");

   for (char *p = s; *p; p++) {
      if (!g_ascii_isalnum(*p) && !strchr("._-", *p)) {
         *p = '_';
      }
   }

   return s;
}

/* Human-readable filenames, while keeping exact Hz/mode/site in Ogg/FLAC tags. Never concatenate an unknown CAT mode onto a naked frequency integer. */
static char *recording_frequency(const char *hz_text) {
   if (!hz_text || !*hz_text) {
      return NULL;
   }
   char *end = NULL;
   guint64 hz = g_ascii_strtoull(hz_text, &end, 10);

   if (end == hz_text || *end || !hz) {
      return NULL;
   }
   double value = hz >= 1000000 ? (double)hz / 1000000.0 : hz >= 1000 ? (double)hz / 1000.0 : (double)hz;
   const char *unit = hz >= 1000000 ? "MHz" : hz >= 1000 ? "kHz" : "Hz";
   char number[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_formatd(number, sizeof(number), "%.6f", value);
   char *dot = strchr(number, '.');

   if (dot) {
      char *p = number + strlen(number) - 1;
      while (p > dot && *p == '0') {
         *p-- = 0;
      }

      if (p == dot) {
         *p = 0;
      }
   }

   return g_strdup_printf("%s %s", number, unit);
}

static char *recording_stem(const rr_recording_tags *tags, const char *stamp) {
   char *frequency = recording_frequency(tags->frequency);
   const char *mode = tags->mode && *tags->mode && g_ascii_strcasecmp(tags->mode, "unknown") ? tags->mode : NULL;
   const char *site = tags->site && *tags->site ? tags->site : NULL;
   const char *rig = tags->rig && *tags->rig ? tags->rig : NULL;
   const char *vfo = tags->vfo && *tags->vfo ? tags->vfo : NULL;
   gboolean generic = (!site || !strcmp(site, "local")) && (!rig || !strcmp(rig, "receiver"));
   /* For client-local SDRs prefer their actual PCM source identifier. */
   const char *source = tags->sources && *tags->sources ? tags->sources : NULL;
   char *source_name = source ? g_strndup(source, strcspn(source, ",; \n\t")) : NULL;
   char *location = generic ? g_strdup(source_name && *source_name ? source_name : "Local monitor")
                            : g_strdup_printf("%s%s%s%s%s", site ? site : "Remote", rig ? "." : "", rig ? rig : "", vfo && *vfo ? "." : "", vfo ? vfo : "");
   char *safe_location = safe(location);
   char *safe_mode = mode ? safe(mode) : NULL;
   char *stem =
      g_strdup_printf("%s - %s%s%s - %s - RX", stamp, frequency ? frequency : "Audio", safe_mode ? " " : "", safe_mode ? safe_mode : "", safe_location);
   g_free(frequency);
   g_free(location);
   g_free(source_name);
   g_free(safe_location);
   g_free(safe_mode);

   return stem;
}

static char *make_path(const char *base, const char *suffix) {
   char *dir = rr_recordings_directory();
   char *path = g_strdup_printf("%s/%s.%s", dir, base, suffix);
   g_free(dir);

   return path;
}

/* Append the finish timestamp after encoding; both formats share the metadata ID. */
static char *rename_with_end(const char *oldpath, const char *stamp) {
   if (!oldpath || !*oldpath) {
      return NULL;
   }
   const char *ext = strrchr(oldpath, '.');

   if (!ext) {
      return g_strdup(oldpath);
   }
   char *prefix = g_strndup(oldpath, ext - oldpath);
   /* Keep end date on multi-day captures; avoid repeating it otherwise. */
   const char *time = strchr(stamp, '_');
   char *basename = g_path_get_basename(oldpath);
   gboolean same_day =
      strlen(stamp) >= 10 && g_str_has_prefix(basename, stamp) ? TRUE : strlen(stamp) >= 10 && strlen(basename) >= 10 && !strncmp(basename, stamp, 10);
   char *newpath = g_strdup_printf("%s - end-%s%s", prefix, same_day && time ? time + 1 : stamp, ext);
   g_free(basename);

   /* Never replace an existing recording during finalization. */
   if (g_file_test(newpath, G_FILE_TEST_EXISTS) || g_rename(oldpath, newpath)) {
      g_free(newpath);
      newpath = g_strdup(oldpath);
   }
   g_free(prefix);

   return newpath;
}

static gpointer recorder_worker(gpointer data) {
   Recorder *r = data;
   int16_t block[1024 * 2];
   rr_recording_encoder *encoder = rr_recording_encoder_open_format(r->ogg, r->flac, &r->tags, r->id, r->rate, r->channel == 'S' ? 2 : 1);
   recording_tags_clear(&r->tags);
   gboolean ok = encoder != NULL;

   if (!ok) {
      g_warning("Unable to initialize Ogg/FLAC recording encoder (install rustyrig-client-codecs and check path.modules)");
   }
   while (ok) {
      g_mutex_lock(&r->lock);
      while (!r->used && !r->stopping) {
         g_cond_wait(&r->ready, &r->lock);
      }
      size_t n = MIN(r->used, (size_t)1024);
      size_t first = MIN(n, (size_t)(QUEUE_FRAMES - r->head));
      memcpy(block, r->ring + r->head * 2, first * 2 * sizeof(int16_t));

      if (n > first) {
         memcpy(block + first * 2, r->ring, (n - first) * 2 * sizeof(int16_t));
      }
      r->head = (r->head + n) % QUEUE_FRAMES;
      r->used -= n;
      gboolean done = r->stopping && n == 0;
      g_mutex_unlock(&r->lock);

      if (done) {
         break;
      }

      if (n && !rr_recording_encoder_write(encoder, block, n)) {
         g_atomic_int_set(&r->accepting, FALSE);
         g_mutex_lock(&r->lock);
         r->dropped += n;
         g_mutex_unlock(&r->lock);
         ok = FALSE;
         break;
      }
   }

   g_atomic_int_set(&r->accepting, FALSE);
   if (encoder && !rr_recording_encoder_close(encoder)) {
      ok = FALSE;
   }

   if (ok) {
      GDateTime *end_time = g_date_time_new_now_local();
      char *end_stamp = g_date_time_format(end_time, "%Y-%m-%d_%H-%M-%S");

      if (r->ogg) {
         char *renamed = rename_with_end(r->ogg, end_stamp);
         g_free(r->ogg);
         r->ogg = renamed;
      }

      if (r->flac) {
         char *renamed = rename_with_end(r->flac, end_stamp);
         g_free(r->flac);
         r->flac = renamed;
      }
      g_free(end_stamp);
      g_date_time_unref(end_time);
   }
   g_mutex_lock(&r->lock);
   if (!r->stopped_us) {
      r->stopped_us = g_get_monotonic_time();
   }
   if (!ok) {
      r->dropped += r->used;
      r->used = 0;
   }
   r->failed = !ok;
   r->recording = FALSE;
   r->stopping = FALSE;
   g_mutex_unlock(&r->lock);
   // The event includes paths, status and drop count; the GTK subscriber owns its UI changes.
   char *info = g_strdup_printf("%s\n%s\n%s\n%" G_GUINT64_FORMAT "\n%s", ok ? "ok" : "error", r->ogg ? r->ogg : "", r->flac ? r->flac : "", r->dropped,
                                r->stop_reason);
   if (r->track == 0) {
      event_emit("client.recordings.finished", NULL, info);
   } else {
      if (!ok) {
         g_warning("Recording channel %u encoder failed; check codec logs and disk space", r->track);
      }
      event_emit("client.recordings.refresh", NULL, NULL);
   }
   g_free(info);

   return NULL;
}

gboolean rr_recordings_start(rr_recording_format format, const rr_recording_tags *tags) {
   return rr_recordings_start_source(format, tags, "local.mix.rx.lq", 16000, 'S');
}
gboolean rr_recordings_start_source(rr_recording_format format, const rr_recording_tags *tags, const char *source, unsigned rate, char channel) {
   return rr_recordings_channel_start(0, format, tags, source, rate, channel, FALSE, 0);
}
gboolean rr_recordings_channel_start(unsigned id, rr_recording_format format, const rr_recording_tags *tags,
                                    const char *source, unsigned rate, char channel,
                                    gboolean pause_silence, unsigned tail_ms) {
   if (id > RR_RECORDING_CHANNEL_MAX) {
      return FALSE;
   }
   ensure_init();
   rr_recordings_channel_collect(id);
   Recorder *r = &recorders[id];

   if (!tags || !source || !*source || strlen(source) >= sizeof(r->source) || (rate != 16000 && rate != 44100 && rate != 48000) || !channel ||
       !strchr("SLRM", channel) || format < RR_RECORD_OGG || format > RR_RECORD_BOTH) {
      return FALSE;
   }
   g_mutex_lock(&r->lock);
   gboolean busy = r->recording || r->worker != NULL;
   if (busy || r->collecting) {
      g_mutex_unlock(&r->lock);
      return FALSE;
   }
   GDateTime *now = g_date_time_new_now_local();
   char *stamp = g_date_time_format(now, "%Y-%m-%d_%H-%M-%S");
   /* UUID stays in metadata, never in the visible filename. */
   char *uuid = g_uuid_string_random();
   char *stem = recording_stem(tags, stamp);
   if (id) {
      char *track_stem = g_strdup_printf("%s - ch%02u", stem, id);
      g_free(stem);
      stem = track_stem;
   }
   char *base = NULL;

   for (unsigned serial = 1; serial < 1000000; serial++) {
      g_free(base);
      base = serial == 1 ? g_strdup(stem) : g_strdup_printf("%s (%u)", stem, serial);
      char *candidate_ogg = make_path(base, "ogg");
      char *candidate_flac = make_path(base, "flac");
      gboolean occupied = g_file_test(candidate_ogg, G_FILE_TEST_EXISTS) || g_file_test(candidate_flac, G_FILE_TEST_EXISTS);
      g_free(candidate_ogg);
      g_free(candidate_flac);

      if (!occupied) {
         break;
      }

      if (serial == 999999) {
         g_warning("Unable to allocate an unused recording filename");
         g_free(stem);
         g_free(base);
         g_free(uuid);
         g_free(stamp);
         g_date_time_unref(now);

         g_mutex_unlock(&r->lock);
         return FALSE;
      }
   }

   g_free(stem);
   char *ogg = format != RR_RECORD_FLAC ? make_path(base, "ogg") : NULL;
   char *flac = format != RR_RECORD_OGG ? make_path(base, "flac") : NULL;
   g_free(base);
   g_free(stamp);
   g_date_time_unref(now);
   r->ring = g_new(int16_t, QUEUE_FRAMES * 2);
   r->ogg = ogg;
   r->flac = flac;
   r->id = uuid;
   recording_tags_copy(&r->tags, tags);
   r->head = r->used = 0;
   r->dropped = 0;
   r->frames = 0;
   r->failed = FALSE;
   r->rate_mismatch = FALSE;
   r->last_pcm_us = 0;
   r->pause_silence = pause_silence;
   r->tail_frames = (guint64)rate * MIN(tail_ms, 5000u) / 1000u;
   r->silence_frames = r->tail_frames; /* No leading silence while armed. */
   r->wave_head = r->wave_count = r->peak_frames = 0;
   r->peak = (rr_recording_wave_bin){0};
   r->rate = rate;
   r->channel = channel;
   g_strlcpy(r->source, source, sizeof(r->source));
   r->started_us = g_get_monotonic_time();
   r->stopped_us = 0;
   r->stop_reason[0] = 0;
   r->stopping = FALSE;
   r->recording = TRUE;
   g_atomic_int_set(&r->accepting, TRUE);
   r->worker = g_thread_new("rr-record-encoder", recorder_worker, r);
   g_mutex_unlock(&r->lock);

   return TRUE;
}

void rr_recordings_push(const int16_t *pcm, size_t frames) {
   rr_recordings_push_source("local.mix.rx.lq", 16000, pcm, frames);
}
void rr_recordings_push_source(const char *source, unsigned rate, const int16_t *pcm, size_t frames) {
   rr_recordings_channel_push(0, source, rate, pcm, frames, 2);
}
static void recorder_peak(Recorder *r, int16_t l, int16_t right) {
   if (!r->peak_frames) {
      r->peak = (rr_recording_wave_bin){l, l, right, right};
   } else {
      r->peak.left_low = MIN(r->peak.left_low, l);
      r->peak.left_high = MAX(r->peak.left_high, l);
      r->peak.right_low = MIN(r->peak.right_low, right);
      r->peak.right_high = MAX(r->peak.right_high, right);
   }
   if (++r->peak_frames >= MAX(1u, r->rate / 50u)) {
      r->wave[r->wave_head] = r->peak;
      r->wave_head = (r->wave_head + 1) % RR_RECORDING_LIVE_BINS;
      r->wave_count = MIN(r->wave_count + 1, RR_RECORDING_LIVE_BINS);
      r->peak_frames = 0;
   }
}
void rr_recordings_channel_push(unsigned id, const char *source, unsigned rate,
                               const int16_t *pcm, size_t frames, unsigned channels) {
   if (!initialized || id > RR_RECORDING_CHANNEL_MAX || !source || !pcm || !frames ||
       frames > QUEUE_FRAMES || (channels != 1 && channels != 2)) {
      return;
   }
   Recorder *r = &recorders[id];
   if (!g_atomic_int_get(&r->accepting)) {
      return; /* Idle tracks must not wait for path creation or cleanup. */
   }
   /* Copy under the short queue lock. The worker never encodes or writes
    * files under this lock, and unrelated channels have separate locks. */
   g_mutex_lock(&r->lock);
   if (!r->recording || r->stopping ||
       (strcmp(r->source, source) && (strcmp(r->source, "auto") || strcmp(source, "local.mix.rx.hq")))) {
      g_mutex_unlock(&r->lock);
      return;
   }
   if (rate != r->rate) {
      /* Graph recorders keep the encoder armed across source outages.
       * Incompatible clocks cannot be written into the same container. */
      if (id) {
         r->dropped += frames;
         r->rate_mismatch = TRUE;
      } else {
         g_atomic_int_set(&r->accepting, FALSE);
         r->stopped_us = g_get_monotonic_time();
         r->stopping = TRUE;
         g_strlcpy(r->stop_reason, "Recording source sample rate changed", sizeof(r->stop_reason));
         g_cond_signal(&r->ready);
      }
      g_mutex_unlock(&r->lock);
      return;
   }
   r->rate_mismatch = FALSE;
   if (r->pause_silence) {
      /* Exact digital silence only. Preserve weak RF audio and don't
       * confuse a comfort-noise generator with missing PCM. */
      gboolean silent = TRUE;
      for (size_t i = 0; i < frames; i++) {
         int16_t l = pcm[i * channels];
         int16_t right = channels == 2 ? pcm[i * 2 + 1] : l;
         if ((r->channel == 'L' ? l : r->channel == 'R' ? right :
              r->channel == 'M' ? (int16_t)(((int32_t)l + right) / 2) :
              (l != 0 || right != 0)) != 0) {
            silent = FALSE;
            break;
         }
      }
      if (silent) {
         frames = (size_t)MIN((guint64)frames,
            r->tail_frames > r->silence_frames ? r->tail_frames - r->silence_frames : 0);
         r->silence_frames += frames;
      } else {
         r->silence_frames = 0;
      }
      if (!frames) {
         g_mutex_unlock(&r->lock);
         return;
      }
   }
   if (frames <= QUEUE_FRAMES - r->used) {
      const size_t tail = (r->head + r->used) % QUEUE_FRAMES;
      for (size_t i = 0; i < frames; i++) {
         int16_t l = pcm[i * channels], right = channels == 2 ? pcm[i * 2 + 1] : l;
         if (r->channel != 'S') {
            l = right = r->channel == 'L' ? l : r->channel == 'R' ? right :
                        (int16_t)(((int32_t)l + right) / 2);
         }
         const size_t out = ((tail + i) % QUEUE_FRAMES) * 2;
         r->ring[out] = l;
         r->ring[out + 1] = right;
         recorder_peak(r, l, right);
      }
      r->used += frames;
      r->frames += frames;
      r->last_pcm_us = g_get_monotonic_time();
      g_cond_signal(&r->ready);
   } else {
      r->dropped += frames;
   }
   g_mutex_unlock(&r->lock);
}
void rr_recordings_channel_stop(unsigned id, const char *reason) {
   if (id > RR_RECORDING_CHANNEL_MAX) {
      return;
   }
   ensure_init();
   Recorder *r = &recorders[id];
   g_mutex_lock(&r->lock);
   if (r->recording && !r->stopping) {
      r->stopped_us = g_get_monotonic_time();
      if (reason) {
         g_strlcpy(r->stop_reason, reason, sizeof(r->stop_reason));
      }
      r->stopping = TRUE;
      g_atomic_int_set(&r->accepting, FALSE);
      g_cond_signal(&r->ready);
   }
   g_mutex_unlock(&r->lock);
}
void rr_recordings_stop(void) {
   rr_recordings_channel_stop(0, NULL);
}
void rr_recordings_stop_reason(const char *reason) {
   rr_recordings_channel_stop(0, reason);
}
gboolean rr_recordings_active(void) {
   rr_recording_status status;
   rr_recordings_channel_status(0, &status);
   return status.recording;
}
void rr_recordings_channel_status(unsigned id, rr_recording_status *status) {
   if (!status) {
      return;
   }
   memset(status, 0, sizeof(*status));
   if (id > RR_RECORDING_CHANNEL_MAX) {
      return;
   }
   ensure_init();
   Recorder *r = &recorders[id];
   g_mutex_lock(&r->lock);
   const gint64 now = g_get_monotonic_time();
   *status = (rr_recording_status){
      .recording = r->recording && !r->stopping,
      .finalizing = r->recording && r->stopping,
      .paused = r->recording && !r->stopping &&
                (!r->last_pcm_us || now - r->last_pcm_us >= 250 * G_TIME_SPAN_MILLISECOND),
      .failed = r->failed, .rate_mismatch = r->rate_mismatch,
      .queued_ms = r->rate ? (unsigned)(r->used * 1000u / r->rate) : 0,
      .elapsed_us = r->started_us ? MAX((gint64)0, (r->stopped_us ? r->stopped_us : now) - r->started_us) : 0,
      .frames = r->frames, .dropped = r->dropped, .rate = r->rate, .channel = r->channel};
   g_strlcpy(status->source, r->source, sizeof(status->source));
   g_mutex_unlock(&r->lock);
}
void rr_recordings_status(rr_recording_status *status) {
   rr_recordings_channel_status(0, status);
}
unsigned rr_recordings_channel_wave(unsigned id, rr_recording_wave_bin *bins, unsigned capacity) {
   if (!bins || !capacity || id > RR_RECORDING_CHANNEL_MAX) {
      return 0;
   }
   ensure_init();
   Recorder *r = &recorders[id];
   g_mutex_lock(&r->lock);
   unsigned count = MIN(capacity, r->wave_count);
   unsigned first = (r->wave_head + RR_RECORDING_LIVE_BINS - count) % RR_RECORDING_LIVE_BINS;
   for (unsigned i = 0; i < count; i++) {
      bins[i] = r->wave[(first + i) % RR_RECORDING_LIVE_BINS];
   }
   g_mutex_unlock(&r->lock);
   return count;
}
void rr_recordings_channel_collect(unsigned id) {
   if (id > RR_RECORDING_CHANNEL_MAX) {
      return;
   }
   ensure_init();
   Recorder *r = &recorders[id];
   g_mutex_lock(&r->lock);
   GThread *thread = r->worker;
   if (!thread || r->recording || r->collecting) {
      g_mutex_unlock(&r->lock);
      return;
   }
   r->collecting = TRUE;
   g_mutex_unlock(&r->lock);
   g_thread_join(thread);
   g_mutex_lock(&r->lock);
   r->worker = NULL;
   g_clear_pointer(&r->ring, g_free);
   g_clear_pointer(&r->ogg, g_free);
   g_clear_pointer(&r->flac, g_free);
   g_clear_pointer(&r->id, g_free);
   r->collecting = FALSE;
   g_mutex_unlock(&r->lock);
}
void rr_recordings_collect(void) {
   rr_recordings_channel_collect(0);
}

/* Native decoder workers own codec state; GTK and the audio callback never decode. */
static gboolean playback_control(double *seek_to, gboolean *reverse, gboolean *stop) {
   g_mutex_lock(&playback_lock);
   while (playback_paused && !playback_stop && !playback_seek) {
      g_cond_wait(&playback_ready, &playback_lock);
   }
   *stop = playback_stop;
   gboolean seek = playback_seek;

   if (seek) {
      *seek_to = playback_target;
      *reverse = playback_reverse;
      playback_seek = FALSE;
   }
   g_mutex_unlock(&playback_lock);

   return seek;
}

typedef struct {
   rr_pcm_resampler_t *rx, *hq;
   unsigned source_rate, hq_rate;
   rr_recording_playback_dual_fn output;
} playback_conversion_t;
static void playback_conversion_reset(playback_conversion_t *c) {
   rr_pcm_resampler_free(c->rx);
   rr_pcm_resampler_free(c->hq);
   c->rx = c->hq = NULL;
   c->source_rate = 0;
}
static gboolean playback_conversion_init(playback_conversion_t *c, unsigned source_rate) {
   if (c->rx && c->hq && c->source_rate == source_rate) {
      return TRUE;
   }
   playback_conversion_reset(c);
   c->source_rate = source_rate;
   c->rx = rr_pcm_resampler_new(source_rate, RATE);
   c->hq = rr_pcm_resampler_new(source_rate, c->hq_rate);
   return c->rx && c->hq;
}
static void playback_convert(playback_conversion_t *c, const int16_t *pcm, size_t frames, gboolean finish) {
   rr_pcm_resampler_t *converters[] = {c->rx, c->hq};
   unsigned rates[] = {RATE, c->hq_rate};
   int16_t out[1024 * 2];
   for (unsigned i = 0; i < G_N_ELEMENTS(converters); i++) {
      size_t produced = 0;
      gboolean ok = finish ? rr_pcm_resampler_finish(converters[i], out, 1024, &produced)
                           : rr_pcm_resampler_process(converters[i], pcm, frames, out, 1024, &produced);
      if (ok && produced) {
         c->output(out, produced, rates[i]);
      }
   }
}

static gpointer playback_worker(gpointer unused) {
   (void)unused;
   char *path;
   rr_recording_playback_fn output;
   playback_conversion_t conversion = {0};
   double position;
   gboolean reverse;
   g_mutex_lock(&playback_lock);
   path = g_strdup(playback_path);
   output = playback_output;
   conversion.output = playback_dual_output;
   conversion.hq_rate = playback_hq_rate;
   position = playback_target;
   reverse = playback_reverse;
   playback_seek = FALSE;
   g_mutex_unlock(&playback_lock);
   gint64 last_update = 0;
   gboolean stop = FALSE;

   for (;;) {
      double requested = position;
      gboolean next_direction = reverse;

      if (playback_control(&requested, &next_direction, &stop)) {
         position = MAX(0.0, requested);
         reverse = next_direction;
         playback_conversion_reset(&conversion);
      }

      if (stop || (reverse && position <= 0.0)) {
         break;
      }
      double start = reverse ? MAX(0.0, position - 4.0) : position;
      rr_recording_decoder *decoder = rr_recording_decoder_open(path);

      if (!decoder || !rr_recording_decoder_seek(decoder, start)) {
         g_warning("Unable to open or seek recording decoder: %s", path);
         rr_recording_decoder_close(decoder);
         break;
      }
      const unsigned rate = conversion.output ? rr_recording_decoder_rate(decoder) : RATE;
      if (rate < 8000 || rate > 192000 || (conversion.output && !playback_conversion_init(&conversion, rate))) {
         rr_recording_decoder_close(decoder);
         break;
      }
      const size_t chunk_frames = rate / 50u;
      gboolean restart = FALSE, ended = FALSE;
      int16_t block[3840 * 2];

      if (reverse) {
         /* Reverse bounded four-second windows, not entire recordings. */
         size_t wanted = (size_t)((position - start) * rate);
         int16_t *segment = g_new(int16_t, (wanted + 1) * 2);
         size_t count = 0;
         while (count < wanted && !stop && !restart) {
            if (playback_control(&requested, &next_direction, &stop)) {
               position = MAX(0.0, requested);
               reverse = next_direction;
               restart = TRUE;
               break;
            }

            if (stop) {
               break;
            }
            gssize got = conversion.output
               ? rr_recording_decoder_read_native(decoder, segment + count * 2, MIN(wanted - count, chunk_frames))
               : rr_recording_decoder_read(decoder, segment + count * 2, MIN(wanted - count, chunk_frames));

            if (got <= 0) {
               break;
            }
            count += (size_t)got;
         }

         if (!stop && !restart) {
            for (size_t off = count; off;) {
               if (playback_control(&requested, &next_direction, &stop)) {
                  position = MAX(0.0, requested);
                  reverse = next_direction;
                  restart = TRUE;
                  break;
               }

               if (stop) {
                  break;
               }
               size_t frames = MIN(off, chunk_frames);

               for (size_t i = 0; i < frames; ++i) {
                  block[i * 2] = segment[(off - 1 - i) * 2];
                  block[i * 2 + 1] = segment[(off - 1 - i) * 2 + 1];
               }

               if (conversion.output) {
                  playback_convert(&conversion, block, frames, FALSE);
               } else if (output) {
                  output(block, frames);
               }
               double elapsed = (double)frames / rate;
               position = MAX(0.0, position - elapsed);
               off -= frames;
               gint64 tick = g_get_monotonic_time();

               if (tick - last_update >= 100000) {
                  char value[G_ASCII_DTOSTR_BUF_SIZE];
                  g_ascii_formatd(value, sizeof(value), "%.6f", position);
                  event_emit(RR_RECORDING_PLAYBACK_POSITION, NULL, value);
                  last_update = tick;
               }
               g_usleep((gulong)(elapsed * 1000000.0));
            }
         }
         ended = count > 0;
         g_free(segment);
      } else {
         for (;;) {
            if (playback_control(&requested, &next_direction, &stop)) {
               position = MAX(0.0, requested);
               reverse = next_direction;
               restart = TRUE;
               break;
            }

            if (stop) {
               break;
            }
            gssize got = conversion.output ? rr_recording_decoder_read_native(decoder, block, chunk_frames)
                                          : rr_recording_decoder_read(decoder, block, chunk_frames);

            if (got <= 0) {
               if (got < 0) {
                  g_warning("Recording decoder error: %s", path);
               }
               ended = TRUE;
               break;
            }

            if (conversion.output) {
               playback_convert(&conversion, block, (size_t)got, FALSE);
            } else if (output) {
               output(block, (size_t)got);
            }
            double elapsed = (double)got / rate;
            position += elapsed;
            gint64 tick = g_get_monotonic_time();

            if (tick - last_update >= 100000) {
               char value[G_ASCII_DTOSTR_BUF_SIZE];
               g_ascii_formatd(value, sizeof(value), "%.6f", position);
               event_emit(RR_RECORDING_PLAYBACK_POSITION, NULL, value);
               last_update = tick;
            }
            g_usleep((gulong)(elapsed * 1000000.0));
         }
      }
      rr_recording_decoder_close(decoder);

      if (stop) {
         break;
      }

      if (restart) {
         playback_conversion_reset(&conversion);
         continue;
      }

      if (!reverse || position <= 0.0001 || !ended) {
         break;
      }
      // Reverse uses four-second segments, keeping PCM memory bounded.
   }

   if (!stop && conversion.rx && conversion.hq) {
      playback_convert(&conversion, NULL, 0, TRUE);
   }
   playback_conversion_reset(&conversion);
   g_free(path);
   event_emit("client.recordings.playback-decoded", NULL, stop ? "stopped" : "eof");

   return NULL;
}

static gboolean playback_start(const char *path, double seconds, gboolean reverse, rr_recording_playback_fn output,
                                rr_recording_playback_dual_fn dual, unsigned hq_rate) {
   ensure_init();

   if (!path || (!output && !dual) || (dual && hq_rate != 44100 && hq_rate != 48000)) {
      return FALSE;
   }
   g_mutex_lock(&playback_lock);

   if (playback_thread) {
      g_mutex_unlock(&playback_lock);

      return FALSE;
   }
   playback_stop = playback_seek = playback_paused = FALSE;
   playback_reverse = reverse;
   playback_target = MAX(seconds, 0.0);
   playback_path = g_strdup(path);
   playback_output = output;
   playback_dual_output = dual;
   playback_hq_rate = hq_rate;
   playback_thread = g_thread_new("rr-record-playback", playback_worker, NULL);
   g_mutex_unlock(&playback_lock);

   return TRUE;
}

gboolean rr_recordings_play_at(const char *path, double seconds, gboolean reverse, rr_recording_playback_fn output) {
   return playback_start(path, seconds, reverse, output, NULL, 0);
}
gboolean rr_recordings_play_at_dual(const char *path, double seconds, gboolean reverse, unsigned hq_rate, rr_recording_playback_dual_fn output) {
   return playback_start(path, seconds, reverse, NULL, output, hq_rate);
}

gboolean rr_recordings_play(const char *path, rr_recording_playback_fn output) {
   return rr_recordings_play_at(path, 0.0, FALSE, output);
}

gboolean rr_recordings_play_busy(void) {
   ensure_init();
   g_mutex_lock(&playback_lock);
   gboolean busy = playback_thread != NULL;
   g_mutex_unlock(&playback_lock);

   return busy;
}

gboolean rr_recordings_play_reposition(const char *path, double seconds, gboolean reverse) {
   ensure_init();
   g_mutex_lock(&playback_lock);
   gboolean found = playback_thread && !playback_stop && playback_path && !g_strcmp0(path, playback_path);

   if (found) {
      playback_target = MAX(0.0, seconds);
      playback_reverse = reverse;
      playback_seek = TRUE;
      playback_paused = FALSE;
      g_cond_broadcast(&playback_ready);
   }
   g_mutex_unlock(&playback_lock);

   return found;
}

void rr_recordings_play_pause(gboolean pause) {
   ensure_init();
   g_mutex_lock(&playback_lock);
   playback_paused = pause;
   g_cond_broadcast(&playback_ready);
   g_mutex_unlock(&playback_lock);
}

void rr_recordings_play_stop(void) {
   ensure_init();
   g_mutex_lock(&playback_lock);
   playback_stop = TRUE;
   playback_paused = FALSE;
   g_cond_broadcast(&playback_ready);
   g_mutex_unlock(&playback_lock);
}

void rr_recordings_play_collect(void) {
   ensure_init();
   g_mutex_lock(&playback_lock);
   GThread *thread = playback_thread;
   playback_thread = NULL;
   g_mutex_unlock(&playback_lock);

   if (thread) {
      g_thread_join(thread);
   }
   g_clear_pointer(&playback_path, g_free);
}

/* A compact, bounded-memory overview of even very long recordings. Mono 800 Hz analysis yields min/max envelopes in up to 4096 time bins. */
typedef struct {
   char *path;
   guint64 generation;
} waveform_request;
static gpointer waveform_worker(gpointer data) {
   waveform_request *request = data;
   char *path = request->path;
   guint64 generation = request->generation;
   gboolean canceled = FALSE;
   rr_recording_waveform *wave = g_new0(rr_recording_waveform, 1);
   g_strlcpy(wave->path, path, sizeof(wave->path));
   rr_recording_decoder *decoder = rr_recording_decoder_open(path);

   if (decoder) {
      gint16 raw[1024 * 2];
      gint16 lows[2] = {G_MAXINT16, G_MAXINT16};
      gint16 highs[2] = {G_MININT16, G_MININT16};
      guint width = 20, phase = 0;
      guint64 frames = 0;
      gboolean error = FALSE;

      for (;;) {
         g_mutex_lock(&wave_lock);
         canceled = wave_shutting_down || generation != wave_generation;
         g_mutex_unlock(&wave_lock);

         if (canceled) {
            break;
         }
         gssize n = rr_recording_decoder_read(decoder, raw, 1024);

         if (n <= 0) {
            error = n < 0;
            break;
         }

         for (gssize j = 0; j < n; ++j) {
            frames++;

            for (unsigned c = 0; c < 2; ++c) {
               gint16 sample = raw[j * 2 + c];
               lows[c] = MIN(lows[c], sample);
               highs[c] = MAX(highs[c], sample);
            }

            if (++phase == width) {
               wave->bins[wave->count++] = (rr_recording_wave_bin){lows[0], highs[0], lows[1], highs[1]};
               phase = 0;
               lows[0] = lows[1] = G_MAXINT16;
               highs[0] = highs[1] = G_MININT16;

               if (wave->count == RR_RECORDING_WAVE_BINS) {
                  for (guint k = 0; k < RR_RECORDING_WAVE_BINS / 2; k++) {
                     rr_recording_wave_bin x = wave->bins[k * 2], y = wave->bins[k * 2 + 1];
                     wave->bins[k] = (rr_recording_wave_bin){MIN(x.left_low, y.left_low), MAX(x.left_high, y.left_high), MIN(x.right_low, y.right_low),
                                                             MAX(x.right_high, y.right_high)};
                  }

                  wave->count /= 2;
                  width *= 2;
               }
            }
         }
      }

      if (phase && wave->count < RR_RECORDING_WAVE_BINS) {
         wave->bins[wave->count++] = (rr_recording_wave_bin){lows[0], highs[0], lows[1], highs[1]};
      }
      wave->duration = rr_recording_decoder_duration(decoder);

      if (wave->duration <= 0) {
         wave->duration = (double)frames / RATE;
      }
      wave->success = !canceled && !error && frames > 0;
      rr_recording_decoder_close(decoder);
   } else {
      g_warning("Unable to analyze recording waveform: %s", path);
   }
   g_mutex_lock(&wave_lock);
   gboolean current = !wave_shutting_down && generation == wave_generation;
   g_mutex_unlock(&wave_lock);

   if (current) {
      event_emit_binary(RR_RECORDING_WAVEFORM_READY, NULL, wave, sizeof(*wave));
   }
   g_mutex_lock(&wave_lock);
   wave_workers--;
   g_cond_broadcast(&wave_finished);
   g_mutex_unlock(&wave_lock);
   g_free(wave);
   g_free(path);
   g_free(request);

   return NULL;
}

void rr_recordings_waveform_request(const char *path) {
   if (!path || !*path) {
      return;
   }
   ensure_init();
   g_mutex_lock(&wave_lock);

   if (wave_shutting_down) {
      g_mutex_unlock(&wave_lock);

      return;
   }
   waveform_request *request = g_new0(waveform_request, 1);
   request->path = g_strdup(path);
   request->generation = ++wave_generation;
   wave_workers++;
   g_mutex_unlock(&wave_lock);
   GThread *thread = g_thread_new("rr-record-waveform", waveform_worker, request);
   g_thread_unref(thread);
}

/* Flush native codecs and join worker threads on client shutdown. */
void rr_recordings_shutdown(void) {
   ensure_init();
   g_mutex_lock(&wave_lock);
   wave_shutting_down = TRUE;
   wave_generation++;
   while (wave_workers) {
      g_cond_wait(&wave_finished, &wave_lock);
   }
   g_mutex_unlock(&wave_lock);
   for (unsigned i = 0; i <= RR_RECORDING_CHANNEL_MAX; i++) {
      rr_recordings_channel_stop(i, NULL);
   }
   for (unsigned i = 0; i <= RR_RECORDING_CHANNEL_MAX; i++) {
      Recorder *r = &recorders[i];
      g_mutex_lock(&r->lock);
      GThread *thread = r->worker;
      r->worker = NULL;
      g_mutex_unlock(&r->lock);
      if (thread) {
         g_thread_join(thread);
      }
      g_clear_pointer(&r->ring, g_free);
      g_clear_pointer(&r->ogg, g_free);
      g_clear_pointer(&r->flac, g_free);
      g_clear_pointer(&r->id, g_free);
   }
   rr_recordings_play_stop();
   rr_recordings_play_collect();
}
