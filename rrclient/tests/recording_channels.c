// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the real recorder queues and native FLAC encoder without GTK.
 * The test runner provides an isolated HOME so no user recordings are touched. */
#include <rrclient/recordings.h>
#include <rrclient/recordings.codec.h>
#include <librustyaxe/event-bus.h>
#include <glib.h>
#include <string.h>

void event_emit(const char *event, rrconn_t *connection, const char *data) {
   (void)event;
   (void)connection;
   (void)data;
}

static rr_recording_status status(unsigned id) {
   rr_recording_status st;
   rr_recordings_channel_status(id, &st);
   return st;
}

static void finalize(unsigned id) {
   rr_recordings_channel_stop(id, NULL);
   const gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
   while (status(id).finalizing && g_get_monotonic_time() < deadline) {
      g_usleep(10000);
   }
   rr_recording_status st = status(id);
   g_assert_false(st.recording);
   g_assert_false(st.finalizing);
   g_assert_false(st.failed);
   rr_recordings_channel_collect(id);
}

static guint64 decode_frames(const char *path) {
   rr_recording_decoder *decoder = rr_recording_decoder_open(path);
   g_assert_nonnull(decoder);
   g_assert_cmpuint(rr_recording_decoder_rate(decoder), ==, 16000);
   guint64 total = 0;
   int16_t pcm[1024 * 2];
   gssize n;
   while ((n = rr_recording_decoder_read_native(decoder, pcm, 1024)) > 0) {
      total += (guint64)n;
   }
   g_assert_cmpint(n, ==, 0);
   rr_recording_decoder_close(decoder);
   return total;
}

int main(void) {
   const rr_recording_tags tags = {.title = "Recorder regression", .sources = "test"};
   int16_t voice[640], silence[640] = {0};
   for (unsigned i = 0; i < G_N_ELEMENTS(voice); i++) {
      voice[i] = i & 1u ? 1600 : -1600;
   }

   g_assert_true(rr_recordings_channel_start(1, RR_RECORD_FLAC, &tags, "test.one",
                                             16000, 'L', TRUE, 20));
   g_assert_true(rr_recordings_channel_start(2, RR_RECORD_FLAC, &tags, "test.two",
                                             16000, 'L', FALSE, 0));
   g_assert_false(rr_recordings_channel_start(1, RR_RECORD_FLAC, &tags, "duplicate",
                                              16000, 'L', FALSE, 0));
   g_assert_true(status(1).paused);
   rr_recordings_channel_push(1, "test.one", 16000, silence, 640, 1);
   g_assert_cmpuint(status(1).frames, ==, 0);
   rr_recordings_channel_push(1, "wrong.source", 16000, voice, 640, 1);
   g_assert_cmpuint(status(1).frames, ==, 0);
   rr_recordings_channel_push(1, "test.one", 16000, voice, 640, 1);
   rr_recordings_channel_push(1, "test.one", 16000, silence, 640, 1);
   rr_recordings_channel_push(2, "test.two", 16000, voice, 640, 1);
   g_assert_cmpuint(status(1).frames, ==, 960);
   g_assert_cmpuint(status(2).frames, ==, 640);

   rr_recording_wave_bin bins[RR_RECORDING_LIVE_BINS];
   g_assert_cmpuint(rr_recordings_channel_wave(1, bins, G_N_ELEMENTS(bins)), ==, 3);
   g_assert_cmpint(bins[0].left_low, ==, -1600);
   g_assert_cmpint(bins[0].left_high, ==, 1600);
   g_assert_cmpint(bins[2].left_low, ==, 0);
   g_assert_cmpint(bins[2].left_high, ==, 0);

   g_usleep(350000);
   g_assert_true(status(1).recording && status(1).paused);
   g_assert_true(status(2).recording && status(2).paused);
   rr_recordings_channel_push(1, "test.one", 16000, voice, 320, 1);
   g_assert_false(status(1).paused);
   g_assert_true(status(2).paused);
   g_assert_cmpuint(status(1).frames, ==, 1280);
   rr_recordings_channel_push(2, "test.two", 48000, voice, 320, 1);
   g_assert_true(status(2).recording && status(2).rate_mismatch);
   g_assert_cmpuint(status(2).dropped, ==, 320);
   rr_recordings_channel_push(2, "test.two", 16000, voice, 320, 1);
   g_assert_false(status(2).rate_mismatch);
   finalize(1);
   g_assert_true(status(2).recording);
   finalize(2);

   char *dir = rr_recordings_directory();
   GDir *scan = g_dir_open(dir, 0, NULL);
   g_assert_nonnull(scan);
   unsigned seen = 0;
   const char *name;
   while ((name = g_dir_read_name(scan))) {
      if (!g_str_has_suffix(name, ".flac")) {
         continue;
      }
      char *path = g_build_filename(dir, name, NULL);
      if (strstr(name, " - ch01")) {
         g_assert_cmpuint(decode_frames(path), ==, 1280);
         seen |= 1u;
      } else if (strstr(name, " - ch02")) {
         g_assert_cmpuint(decode_frames(path), ==, 960);
         seen |= 2u;
      }
      g_free(path);
   }
   g_dir_close(scan);
   g_free(dir);
   g_assert_cmpuint(seen, ==, 3u);
   g_print("PASS: independent recorder channels, PCM gaps, silence tail and native FLAC lengths\n");
   return 0;
}
