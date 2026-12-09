// SPDX-License-Identifier: GPL-2.0-only
/* Headless producer fan-out test: no GTK, hardware or server required. */
#include <rrclient/audio.engine.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

static rr_audio_engine_t *make_sink(unsigned output_rate) {
   rr_audio_engine_t *engine = rr_audio_engine_new_rate(output_rate, NULL, NULL);
   assert(engine);
   const rr_pcm_stream_format_t source = {16000, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_add_stream_format(engine, "test.source", &source));
   assert(rr_audio_engine_route(engine, "test.source", 'S'));
   return engine;
}

int main(void) {
   rr_audio_engine_t *a = make_sink(48000);
   rr_audio_engine_t *b = make_sink(48000);
   rr_audio_engine_t *c = make_sink(44100);
   rr_audio_engine_t *targets[] = {a, b, c};
   int16_t block[320];
   for (unsigned i = 0; i < 320; i++)
      block[i] = (int16_t)(8000 * sin(2. * 3.141592653589793 * i / 37.));
   assert(rr_audio_engine_input_gain(a, "test.source", 0, -6.));
   assert(rr_audio_engine_input_gain(b, "test.source", 0, 3.));
   assert(fabs(rr_audio_engine_input_gain_get(a, "test.source", 0) -
               rr_audio_engine_input_gain_get(b, "test.source", 0)) > 5.);
   for (unsigned iteration = 0; iteration < 5; iteration++)
      assert(rr_audio_engine_push_pcm_fanout(targets, 3, "test.source", block, 320) == 3);
   size_t ap = rr_audio_engine_pending(a, "test.source");
   size_t bp = rr_audio_engine_pending(b, "test.source");
   size_t cp = rr_audio_engine_pending(c, "test.source");
   assert(ap > 0 && ap == bp && cp > 0);
   rr_audio_stream_status_t as = {0}, bs = {0};
   assert(rr_audio_engine_stream_status(a, "test.source", &as));
   assert(rr_audio_engine_stream_status(b, "test.source", &bs));
   assert(as.resampling && bs.resampling);
   assert(as.mixer_rate_hz == 48000 && bs.mixer_rate_hz == 48000);
   rr_audio_engine_stats_t a_stats = {0}, b_stats = {0}, c_stats = {0};
   rr_audio_engine_stats(a, &a_stats, false);
   rr_audio_engine_stats(b, &b_stats, false);
   rr_audio_engine_stats(c, &c_stats, false);
   /* Five source pushes need five FIR conversions for the two 48k
    * consumers, rather than ten. The 44.1k consumer has its own clock. */
   assert(a_stats.shared_fir_batches == 5);
   assert(b_stats.shared_fir_reuses == 5);
   assert(c_stats.shared_fir_reuses == 0);
   /* A burst beyond the 240ms queue ceiling resets every subscriber,
    * not just the FIR leader, and still performs only one 48k conversion. */
   int16_t burst[6000];
   for (size_t i = 0; i < 6000; i++)
      burst[i] = (int16_t)(4000 * sin(2. * 3.141592653589793 * i / 61.));
   assert(rr_audio_engine_push_pcm_fanout(targets, 3, "test.source", burst, 6000) == 3);
   assert(rr_audio_engine_pending(a, "test.source") ==
          rr_audio_engine_pending(b, "test.source"));
   rr_audio_engine_stats(a, &a_stats, false);
   rr_audio_engine_stats(b, &b_stats, false);
   assert(a_stats.shared_fir_batches == 6 && b_stats.shared_fir_reuses == 6);
   /* Removing one consumer must not delete or change the other. */
   rr_audio_engine_remove_stream(a, "test.source");
   rr_audio_engine_t *remaining[] = {b, c};
   assert(rr_audio_engine_push_pcm_fanout(remaining, 2, "test.source", block, 320) == 2);
   assert(rr_audio_engine_pending(b, "test.source") > bp);
   assert(rr_audio_engine_pending(c, "test.source") > cp);
   rr_audio_engine_free(a);
   rr_audio_engine_free(b);
   rr_audio_engine_free(c);
   puts("PCM shared FIR fan-out: PASS");
   return 0;
}
