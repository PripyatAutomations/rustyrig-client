//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
/* Local AF spectrum snapshots; receiver-independent and GTK-free. */
#ifndef RRCLIENT_SPECTRUM_AF_H
#define RRCLIENT_SPECTRUM_AF_H
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define RR_AF_SAMPLE_RATE 16000u
#define RR_AF_FFT_N 4096u
/* Full real FFT 0-8 kHz at 16 kHz PCM, 3.90625 Hz/bin (including Nyquist). */
#define RR_AF_MAX_HZ (RR_AF_SAMPLE_RATE / 2u)
#define RR_AF_BINS (RR_AF_FFT_N / 2u + 1u)
/* Source-rate metadata refers to the upstream capture clock, not the resampled 16 kHz analyzer buffer. A missing/unknown rate retains the FFT's full Nyquist; a
 * faster source cannot exceed its resolution. */
static inline uint32_t rr_af_source_nyquist(uint32_t source_rate_hz) {
   return source_rate_hz ? (source_rate_hz / 2u < RR_AF_MAX_HZ ? source_rate_hz / 2u : RR_AF_MAX_HZ) : RR_AF_MAX_HZ;
}

void rr_af_spectrum_listen(bool enabled);
void rr_af_spectrum_push(const char *stream, const int16_t *pcm, size_t frames);
void rr_af_spectrum_push_rate(const char *stream, const int16_t *pcm, size_t frames, unsigned rate, unsigned channels);
bool rr_af_spectrum_read_rate(const char *stream, float bins[RR_AF_BINS], unsigned *rate);
bool rr_af_spectrum_read(const char *stream, float bins[RR_AF_BINS]);

/* A graph viewer has two independent mono subscribers, with potentially
 * different clocks or availability. Keep a usable lane visible when its
 * sibling is unwired or stalled. Stereo presentation requires a common
 * frequency axis; never combine bins from incompatible clocks. */
typedef struct {
   bool left_ready, right_ready, stereo;
   unsigned left_rate, right_rate, display_rate;
} rr_af_pair_status_t;
static inline bool rr_af_spectrum_read_pair(
   const char *left_id, const char *right_id, float bins[RR_AF_BINS],
   float left[RR_AF_BINS], float right[RR_AF_BINS], rr_af_pair_status_t *status) {
   *status = (rr_af_pair_status_t){0};
   if (left_id) {
      status->left_ready = rr_af_spectrum_read_rate(left_id, left, &status->left_rate);
   }
   if (right_id) {
      status->right_ready = rr_af_spectrum_read_rate(right_id, right, &status->right_rate);
   }
   if (status->left_ready) {
      status->display_rate = status->left_rate;
      memcpy(bins, left, RR_AF_BINS * sizeof(*bins));
      if (status->right_ready && status->right_rate == status->left_rate) {
         status->stereo = true;
         for (unsigned i = 0; i < RR_AF_BINS; i++) {
            if (right[i] > bins[i]) {
               bins[i] = right[i];
            }
         }
      }
      return true;
   }
   if (status->right_ready) {
      status->display_rate = status->right_rate;
      memcpy(bins, right, RR_AF_BINS * sizeof(*bins));
      return true;
   }
   return false;
}
void rr_af_spectrum_shutdown(void);
void rr_af_spectrum_forget(const char *stream);
#endif
