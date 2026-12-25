// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
// Client monitor recording API. GPL-2.0-only.
#ifndef RRCLIENT_RECORDINGS_H
#define RRCLIENT_RECORDINGS_H
#include <glib.h>
#include <stdint.h>
#include <stddef.h>
typedef enum { RR_RECORD_OGG = 0, RR_RECORD_FLAC = 1, RR_RECORD_BOTH = 2 } rr_recording_format;
typedef struct {
   const char *title, *user, *start_time, *site, *server, *rig, *vfo;
   const char *frequency, *mode, *grid, *latitude, *longitude, *location_source, *sources;
} rr_recording_tags;
#define RR_RECORDING_WAVEFORM_READY "client.recordings.waveform-ready"
#define RR_RECORDING_PLAYBACK_POSITION "client.recordings.playback-position"
#define RR_RECORDING_WAVE_BINS 4096
typedef struct {
   gint16 left_low, left_high, right_low, right_high;
} rr_recording_wave_bin;
typedef struct {
   char path[2048];
   double duration;
   guint count;
   gboolean success;
   rr_recording_wave_bin bins[RR_RECORDING_WAVE_BINS];
} rr_recording_waveform;
void rr_recordings_waveform_request(const char *path);
typedef void (*rr_recording_playback_fn)(const int16_t *stereo, size_t frames);
typedef void (*rr_recording_playback_dual_fn)(const int16_t *stereo, size_t frames, unsigned rate);
char *rr_recordings_directory(void);
gboolean rr_recordings_start(rr_recording_format format, const rr_recording_tags *tags);
/* Source is auto (primary HQ), local.mix.rx.16 or a stable playback endpoint ID.
 * Channel mode S/L/R/M selects stereo, left, right or downmix. */
gboolean rr_recordings_start_source(rr_recording_format format, const rr_recording_tags *tags, const char *source, unsigned rate, char channel);
void rr_recordings_push_source(const char *source, unsigned rate, const int16_t *stereo, size_t frames);
void rr_recordings_push(const int16_t *stereo, size_t frames);
void rr_recordings_stop(void);
/* Finalize the current file when its routing or audio device is reconfigured. */
void rr_recordings_stop_reason(const char *reason);
gboolean rr_recordings_active(void);
typedef struct {
   gboolean recording, finalizing, paused, failed, rate_mismatch;
   gint64 elapsed_us;
   guint64 frames, dropped;
   unsigned rate, queued_ms;
   char source[64], channel;
} rr_recording_status;
void rr_recordings_status(rr_recording_status *status);
/* Channel zero preserves the existing monitor recorder. Graph recorders
 * use channels 1..16; each has independent encoder/queue and timebase. */
#define RR_RECORDING_CHANNEL_MAX 16
#define RR_RECORDING_LIVE_BINS 512
gboolean rr_recordings_channel_start(unsigned id, rr_recording_format format,
   const rr_recording_tags *tags, const char *source, unsigned rate, char channel,
   gboolean pause_silence, unsigned tail_ms);
void rr_recordings_channel_stop(unsigned id, const char *reason);
void rr_recordings_channel_status(unsigned id, rr_recording_status *status);
void rr_recordings_channel_push(unsigned id, const char *source, unsigned rate,
   const int16_t *pcm, size_t frames, unsigned channels);
unsigned rr_recordings_channel_wave(unsigned id, rr_recording_wave_bin *bins, unsigned capacity);
void rr_recordings_channel_collect(unsigned id);
/* Call on finished event, not on the audio callback. */
void rr_recordings_collect(void);
gboolean rr_recordings_play(const char *path, rr_recording_playback_fn output);
gboolean rr_recordings_play_at(const char *path, double seconds, gboolean reverse, rr_recording_playback_fn output);
/* Decode once at the file rate, independently convert to 16 kHz and HQ. */
gboolean rr_recordings_play_at_dual(const char *path, double seconds, gboolean reverse, unsigned hq_rate, rr_recording_playback_dual_fn output);
gboolean rr_recordings_play_busy(void);
gboolean rr_recordings_play_reposition(const char *path, double seconds, gboolean reverse);
void rr_recordings_play_pause(gboolean pause);
void rr_recordings_play_stop(void);
void rr_recordings_play_collect(void);
void rr_recordings_shutdown(void);
#endif
