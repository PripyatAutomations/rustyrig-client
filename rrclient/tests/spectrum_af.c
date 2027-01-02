// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* Standalone asynchronous AF FFT regression test. Compile with rrclient/spectrum.af.c, GLib threads and -lm. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <glib.h>
#include <rrclient/spectrum.af.h>
#include <rrclient/waterfall.palette.h>

static void inject(const char *name, double frequency) {
   int16_t pcm[RR_AF_FFT_N];

   for (unsigned i = 0; i < RR_AF_FFT_N; i++) {
      pcm[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * frequency * i / RR_AF_SAMPLE_RATE));
   }

   rr_af_spectrum_push(name, pcm, RR_AF_FFT_N);
}

static unsigned strongest(const float bins[RR_AF_BINS]) {
   unsigned peak = 0;

   for (unsigned i = 1; i < RR_AF_BINS; i++) {
      if (bins[i] > bins[peak]) {
         peak = i;
      }
   }

   return peak;
}

/* Visualizer ingress is deliberately nonblocking. A trylock miss is
 * normal, so keep a source live until the worker has published its FFT. */
static bool await_pcm_rate(const char *name, const int16_t *pcm, unsigned rate,
                           float bins[RR_AF_BINS]) {
   for (unsigned retry = 0; retry < 50; retry++) {
      rr_af_spectrum_push_rate(name, pcm, RR_AF_FFT_N, rate, 1);
      unsigned observed = 0;
      if (rr_af_spectrum_read_rate(name, bins, &observed) && observed == rate) {
         return true;
      }
      g_usleep(20000);
   }
   return false;
}

static bool await_tone(const char *name, double frequency, float bins[RR_AF_BINS]) {
   int16_t pcm[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++) {
      pcm[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * frequency * i / RR_AF_SAMPLE_RATE));
   }
   return await_pcm_rate(name, pcm, RR_AF_SAMPLE_RATE, bins);
}

static void shared_palette_test(void) {
   /* GTK and TUI must agree on the persisted indexes and RGB mapping. */
   assert(RR_WATERFALL_PALETTE_COUNT == 20);
   assert(!strcmp(palettes[0].name,"Classic"));
   assert(!strcmp(palettes[8].name,"Amber phosphor"));
   assert(!strcmp(palettes[19].name,"Classic black-blue"));
   assert(rr_waterfall_palette_rgb(-1.,0) ==
          rr_waterfall_palette_rgb(0.,0));
   assert(rr_waterfall_palette_rgb(2.,0) ==
          rr_waterfall_palette_rgb(1.,0));
   assert(rr_waterfall_palette_rgb(.5,RR_WATERFALL_PALETTE_COUNT) ==
          rr_waterfall_palette_rgb(.5,0));
   assert(rr_waterfall_palette_rgb(0.,8) != rr_waterfall_palette_rgb(1.,8));
}
int main(void) {
   shared_palette_test();
   /* A resampled 12 kHz Kiwi only contains 0..6 kHz of real audio. The AF FFT still processes 16 kHz without inventing extra range. */
   assert(rr_af_source_nyquist(0) == 8000);
   assert(rr_af_source_nyquist(8000) == 4000);
   assert(rr_af_source_nyquist(11998) == 5999);
   assert(rr_af_source_nyquist(12000) == 6000);
   assert(rr_af_source_nyquist(16000) == 8000);
   assert(rr_af_source_nyquist(48000) == 8000);
   float bins[RR_AF_BINS];
   rr_af_spectrum_listen(true);
   assert(await_tone("tone-1000", 1000.0, bins));
   assert(strongest(bins) == 256);
   /* Wide AM upper-audio spectrum must be calculated rather than discarded. */
   assert(await_tone("wide-am-6500", 6500.0, bins));
   assert(strongest(bins) == 1664);
   assert(await_tone("tone-1006", 1006.25, bins));
   assert(strongest(bins) >= 257 && strongest(bins) <= 258);
   int16_t wide[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++) {
      wide[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * 12000.0 * i / 48000.0));
   }
   unsigned rate = 0;
   assert(await_pcm_rate("tone-1000", wide, 48000, bins));
   assert(rr_af_spectrum_read_rate("tone-1000", bins, &rate) && rate == 48000);
   assert(strongest(bins) == 1024);
   /* Keep the same graph sink and switch clocks in both directions. */
   assert(await_tone("tone-1000", 1000.0, bins));
   assert(rr_af_spectrum_read_rate("tone-1000", bins, &rate) && rate == 16000);
   assert(strongest(bins) == 256);
   int16_t mid[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++)
      mid[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * 11025.0 * i / 44100.0));
   assert(await_pcm_rate("tone-1000", mid, 44100, bins));
   assert(strongest(bins) == 1024);
   assert(await_pcm_rate("tone-1000", wide, 48000, bins));
   assert(strongest(bins) == 1024);
   /* Interleaved stereo must never be silently averaged into an AF sink.
    * L and R are independent source pins; choose one upstream. */
   int16_t stereo[RR_AF_FFT_N * 2];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++) {
      stereo[i * 2] = wide[i];
      stereo[i * 2 + 1] = -wide[i];
   }
   rr_af_spectrum_push_rate("stereo-not-a-mono-pin", stereo, RR_AF_FFT_N, 48000, 2);
   assert(!rr_af_spectrum_read("stereo-not-a-mono-pin", bins));
   assert(await_pcm_rate("explicit-left", wide, 48000, bins));
   assert(strongest(bins) == 1024);
   /* Stereo waterfalls are two independent mono FFT subscriptions.
    * Their opposing test tones must remain distinct, never averaged. */
   int16_t right_lane[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++)
      right_lane[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * 3000.0 * i / 48000.0));
   assert(await_pcm_rate("af-stereo", wide, 48000, bins));
   assert(strongest(bins) == 1024);
   assert(await_pcm_rate("af-stereo:right", right_lane, 48000, bins));
   assert(strongest(bins) == 256);

   float left_bins[RR_AF_BINS], right_bins[RR_AF_BINS];
   rr_af_pair_status_t pair;
   /* Exercise the actual paired reader used by the graph viewer, not a
    * textual check of the packet-rate election. Retry bounded input in
    * case the demand-driven analyzer skipped a nonblocking push. */
   bool both_ready = false;
   for (unsigned retry = 0; retry < 50; retry++) {
      rr_af_spectrum_push_rate("af-stereo", wide, RR_AF_FFT_N, 48000, 1);
      rr_af_spectrum_push_rate("af-stereo:right", right_lane, RR_AF_FFT_N, 48000, 1);
      if (rr_af_spectrum_read_pair("af-stereo", "af-stereo:right",
                                   bins, left_bins, right_bins, &pair) && pair.stereo) {
         both_ready = true;
         break;
      }
      g_usleep(20000);
   }
   assert(both_ready && pair.left_ready && pair.right_ready);
   assert(pair.display_rate == 48000 && strongest(left_bins) == 1024);
   assert(strongest(right_bins) == 256);
   assert(bins[1024] == left_bins[1024] && bins[256] == right_bins[256]);

   /* A right-only graph and a wired but unavailable left sibling both
    * display the live right lane as mono, with its own frequency axis. */
   assert(rr_af_spectrum_read_pair(NULL, "af-stereo:right",
                                  bins, left_bins, right_bins, &pair));
   assert(!pair.stereo && !pair.left_ready && pair.right_ready);
   assert(pair.display_rate == 48000 && strongest(bins) == 256);
   assert(rr_af_spectrum_read_pair("missing-left", "af-stereo:right",
                                  bins, left_bins, right_bins, &pair));
   assert(!pair.stereo && !pair.left_ready && pair.right_ready);
   assert(pair.display_rate == 48000 && strongest(bins) == 256);

   /* Different clocks must not combine bins. A valid left-only view
    * remains usable at 16 kHz while a right lane runs at 48 kHz. */
   bool mixed_ready = false;
   for (unsigned retry = 0; retry < 50; retry++) {
      inject("af-mixed-left", 1000.0);
      rr_af_spectrum_push_rate("af-stereo:right", right_lane, RR_AF_FFT_N, 48000, 1);
      if (rr_af_spectrum_read_pair("af-mixed-left", "af-stereo:right",
                                   bins, left_bins, right_bins, &pair) &&
          pair.left_ready && pair.right_ready) {
         mixed_ready = true;
         break;
      }
      g_usleep(20000);
   }
   assert(mixed_ready && !pair.stereo);
   assert(pair.left_rate == 16000 && pair.right_rate == 48000);
   assert(pair.display_rate == 16000 && strongest(bins) == 256);
   rr_af_spectrum_forget("af-mixed-left");
   assert(rr_af_spectrum_read_pair("af-mixed-left", "af-stereo:right",
                                  bins, left_bins, right_bins, &pair));
   assert(!pair.left_ready && pair.right_ready && pair.display_rate == 48000);
   assert(!rr_af_spectrum_read_pair(NULL, NULL,
                                   bins, left_bins, right_bins, &pair));
   assert(!pair.left_ready && !pair.right_ready && !pair.display_rate);
   rr_af_spectrum_forget("af-stereo");
   rr_af_spectrum_forget("af-stereo:right");
   rr_af_spectrum_forget("tone-1000");
   assert(!rr_af_spectrum_read("tone-1000", bins));
   rr_af_spectrum_listen(false);
   rr_af_spectrum_shutdown();
   puts("PASS: off-thread AF FFT resolves adjacent FT8 6.25 Hz tones");

   return 0;
}
