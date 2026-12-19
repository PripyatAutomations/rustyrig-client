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

static bool await_spectrum(const char *name, float bins[RR_AF_BINS]) {
   for (unsigned retry = 0; retry < 50; retry++) {
      if (rr_af_spectrum_read(name, bins)) {
         return true;
      }
      g_usleep(20000);
   }

   return false;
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
   inject("tone-1000", 1000.0);
   inject("tone-1006", 1006.25);
   assert(await_spectrum("tone-1000", bins));
   assert(strongest(bins) == 256);
   /* Wide AM upper-audio spectrum must be calculated rather than discarded. */
   inject("wide-am-6500", 6500.0);
   assert(await_spectrum("wide-am-6500", bins));
   assert(strongest(bins) == 1664);
   assert(await_spectrum("tone-1006", bins));
   assert(strongest(bins) >= 257 && strongest(bins) <= 258);
   int16_t wide[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++) {
      wide[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * 12000.0 * i / 48000.0));
   }
   rr_af_spectrum_push_rate("tone-1000", wide, RR_AF_FFT_N, 48000, 1);
   unsigned rate = 0;
   assert(await_spectrum("tone-1000", bins));
   assert(rr_af_spectrum_read_rate("tone-1000", bins, &rate) && rate == 48000);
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
   rr_af_spectrum_push_rate("explicit-left", wide, RR_AF_FFT_N, 48000, 1);
   assert(await_spectrum("explicit-left", bins));
   assert(strongest(bins) == 1024);
   /* Stereo waterfalls are two independent mono FFT subscriptions.
    * Their opposing test tones must remain distinct, never averaged. */
   int16_t right_lane[RR_AF_FFT_N];
   for (unsigned i = 0; i < RR_AF_FFT_N; i++)
      right_lane[i] = (int16_t)(14000.0 * sin(2.0 * G_PI * 3000.0 * i / 48000.0));
   rr_af_spectrum_push_rate("af-stereo", wide, RR_AF_FFT_N, 48000, 1);
   rr_af_spectrum_push_rate("af-stereo:right", right_lane, RR_AF_FFT_N, 48000, 1);
   assert(await_spectrum("af-stereo", bins));
   assert(strongest(bins) == 1024);
   assert(await_spectrum("af-stereo:right", bins));
   assert(strongest(bins) == 256);
   rr_af_spectrum_forget("af-stereo");
   rr_af_spectrum_forget("af-stereo:right");
   rr_af_spectrum_forget("tone-1000");
   assert(!rr_af_spectrum_read("tone-1000", bins));
   rr_af_spectrum_listen(false);
   rr_af_spectrum_shutdown();
   puts("PASS: off-thread AF FFT resolves adjacent FT8 6.25 Hz tones");

   return 0;
}
