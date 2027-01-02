#include <librustyrig/audio.graph.h>
#include <librustyrig/block.registry.h>
// SPDX-License-Identifier: GPL-2.0-only
/* Persistent utility DSP blocks, single core-thread owner. No GTK or TX.
 * Each block has an independently routable, initially muted PCM output. */
#include <rrclient/audio.blocks.h>
#include <rrclient/recordings.h>
#include <rrclient/spectrum.af.h>
#include <rrclient/audio.processors.h>
#include <rrclient/audio.h>
#include <rrclient/roomtx.h>
#include <rrclient/roomvoice.h>
#include <rrclient/local.modem.h>
#include <rrclient/audio.engine.h>
#include <rrclient/logic.model.h>
#include <rrclient/rrclient.h>
#include <rrclient/database.h>
#include <librustyaxe/event-bus.h>
#include <librustyui/action.h>
#include <glib.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <rrpb/handoff.h>
#include <rrpb/watch.h>

typedef struct {
   rr_audio_utility_info_t info;
   /* DSP history belongs exclusively to loaded module instances. */
   /* Resolved CV values; tone spectrum and detection history live in DSO. */
   float tone_effective_hz, tone_effective_tolerance;
   float tone_effective_minimum_dbfs, tone_effective_purity;
   /* One prepared, clock-continuous FIR for each explicitly wired inline
    * input. Never construct or destroy a converter from PCM dispatch. */
   rr_ag_rate_transition_t *input_src[2];
   unsigned input_src_rate[2];
   GMutex input_src_lock; /* Protect FIR lifetime/history against core edits. */
   gint64 filter_updated_us;
   gint64 tone_updated_us;
   /* Standalone noise source is module-owned when the SDK is present. */
   rr_audio_engine_t *mixer;
   bool mixer_running;
   gint mix_rate_swapping; /* Suppress old/new callbacks during retune. */
   gint64 last_mix_input_us;
   GMutex mix_lock;
   int16_t mix_pcm[2][960];
   size_t mix_frames;
   char mix_sources[RR_AUDIO_MIX_INPUT_MAX][64];
   unsigned char mix_masks[RR_AUDIO_MIX_INPUT_MAX];
   bool mix_checked[RR_AUDIO_MIX_INPUT_MAX];
   gint active_switch_input; /* Atomic current J route, 0=Off. */
   bool mix_ready;
   float other[320];
   bool other_valid;
   bool control_missing_reported;
   gint64 other_updated_us;
   gint64 speech_updated_us;
   gint64 notch_updated_us;
   gint64 notch_pcm_status_us;
   gint64 notch_input_us;
   bool notch_input_stalled;
   gint notch_module_bypass_synced; /* atomic: PCM ingress versus reload */
   gint notch_fast_bypass_active; /* atomic */
   /* PCM producer cadence diagnostics; atomic so core's watchdog can
    * sample a live SDR/fwdsp producer without locking the audio callback. */
   gint notch_last_input_ms;
   gint notch_gap_events;
   gint notch_slow_calls;
   gint notch_max_work_us;
   gint64 notch_diag_report_us;
   /* AF Auto selects one observed PCM packet clock per lane. The
    * stream registry can describe a compatibility copy rather than the
    * native producer, so it must not be an exclusion filter. Atomics keep
    * these hints safe across independent producer dispatch threads. */
   gint af_auto_packet_rate[2];
   gint auto_input_packet_rate;
   gint64 auto_retry_at;
} utility_t;
static utility_t utilities[RR_AUDIO_UTILITY_MAX];
static rr_event_token_t utility_token;
static GSource *noise_timer;
/* Recursive graph dispatch must be counted per producer thread, not
 * globally across independent SDR, audio and DSP ingress threads. */
static GPrivate utility_recursion_depth = G_PRIVATE_INIT(NULL);
static bool utility_restoring;
/* Missing or stalled detector modules must not publish valid LOW values. */
static bool util_detector_fresh(gint64 updated_us, gint64 timeout_us) {
   return updated_us > 0 &&
      g_get_monotonic_time() - updated_us <= timeout_us;
}
static bool util_bypass(const utility_t *u) {
   double value = 0.;
   if (!u->info.bypass_source[0]) {
      return false;
   }
   bool valid = false;
   if (rr_logic_output_voltage(u->info.bypass_source, &valid, &value)) {
      return valid && isfinite(value) && value >= 5.;
   }
   return audio_numeric_source_value(u->info.bypass_source, &value) &&
      isfinite(value) && value >= .5;
}
/* Use the same effective reduction for DSP and runtime status. */
static float util_notch_reduction(const utility_t *u) {
   double value = 0.;
   if (u->info.control[0] &&
       audio_numeric_source_value(u->info.control, &value) && isfinite(value)) {
      return CLAMP(value, 0., 120.);
   }
   return u->info.reduction_db;
}
static void util_notch_clear_telemetry(rr_audio_utility_info_t *info) {
   info->notch_count = 0;
   info->notch_active = false;
   info->notch_hz = info->notch_width_hz = 0.f;
   memset(info->notch_tracks, 0, sizeof(info->notch_tracks));
}
guint8 rr_audio_utility_native_rate_mask(char kind) {
   if (rr_audio_utility_testgen(kind)) {
      return RR_AG_RATE_16K | RR_AG_RATE_441K | RR_AG_RATE_48K;
   }
   /* The module-owned Beep Buster detector and notch coefficients now
    * operate natively at all three supported PCM clock domains. */
   switch (kind) {
      case 'F': case 'G': case 'S': case 'L': case 'V': case 'C': case 'N':
      case 'W': case 'D': case 'M': case 'T': case 'E': case 'Z': case 'J':
      case 'P': case 'Y': case 'l': case 'b': case 'h':
         return RR_AG_RATE_16K | RR_AG_RATE_441K | RR_AG_RATE_48K;
      default:
         return 0; /* No proof of safe native multi-rate processing. */
   }
}
unsigned rr_audio_utility_port_mask(char kind) {
   if (rr_audio_utility_testgen(kind)) {
      return RR_UTILITY_OUT_A | rr_audio_utility_generator_mask(kind);
   }
   switch (kind) {
      case RR_UTILITY_AF_VIEW:
         return RR_UTILITY_IN_A | RR_UTILITY_IN_B;
      case RR_UTILITY_RECORDER:
         return RR_UTILITY_IN_A;
      case RR_UTILITY_VFO_VIEW:
      case RR_UTILITY_RF_VIEW:
         return 0;
      case 'G':
      case 'S':
      case 'C':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_CONTROL;
      case 'L':
      case 'R':
      case 'M':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A;
      case 'P':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A;
      case 'J':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_CONTROL;
      case 'F':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_CONTROL | RR_UTILITY_COS | RR_UTILITY_BYPASS | RR_UTILITY_SENSITIVITY;
      case 'E':
         return RR_UTILITY_IN_A | RR_UTILITY_IN_B | RR_UTILITY_OUT_A | RR_UTILITY_OUT_B;
      case 'l':
      case 'b':
      case 'h':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_FILTER_FREQ | RR_UTILITY_FILTER_Q;
      case 'Y':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_COS |
                RR_UTILITY_TONE_FREQ | RR_UTILITY_TONE_THRESH | RR_UTILITY_TONE_TOL;
      case 'V':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_THRESHOLD | RR_UTILITY_COS | RR_UTILITY_VALUE;
      case 'N':
         return RR_UTILITY_OUT_A | RR_UTILITY_CONTROL;
      case 'W':
         return RR_UTILITY_IN_A | RR_UTILITY_IN_B | RR_UTILITY_OUT_A | RR_UTILITY_CONTROL;
      case 'D':
         return RR_UTILITY_IN_A | RR_UTILITY_OUT_A | RR_UTILITY_OUT_B | RR_UTILITY_CONTROL;
      case 'Z':
         return RR_UTILITY_IN_A | RR_UTILITY_CONTROL;
      case 'T':
         return RR_UTILITY_IN_A | RR_UTILITY_IN_B | RR_UTILITY_OUT_A | RR_UTILITY_OUT_B;
      default:
         return 0;
   }
}
/* Only parameter controls, not mandatory PCM/PTT pins, may be hidden.
 * The preference is core-owned and persisted independently of the block
 * value, allowing the same property to be edited locally or by graph CV. */
bool rr_audio_utility_pin_exposed(unsigned slot, unsigned port_id) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX ||
       !utilities[slot - 1].info.active ||
       !(rr_audio_utility_port_mask(utilities[slot - 1].info.kind) &
         port_id)) {
      return false;
   }
   if (utilities[slot - 1].info.kind != 'Y' ||
       (port_id != RR_UTILITY_TONE_FREQ &&
        port_id != RR_UTILITY_TONE_THRESH &&
        port_id != RR_UTILITY_TONE_TOL)) {
      return true;
   }
   char key[96];
   g_snprintf(key, sizeof(key), "audio.utility.%u.pin.%u.visible",
              slot, port_id);
   char *saved = rrclient_database_setting_get(key);
   const bool visible = !saved || strcmp(saved, "false");
   g_free(saved);
   return visible;
}
/* Descriptors are built from the same kind masks used to validate
 * connection requests; the UI must not guess a block's pin semantics. */
size_t rr_audio_utility_describe(unsigned slot, rr_audio_utility_port_t *out, size_t capacity) {
   if (!out || !capacity || !slot || slot > RR_AUDIO_UTILITY_MAX || !utilities[slot - 1].info.active) {
      return 0;
   }
   const utility_t *u = &utilities[slot - 1];
   unsigned mask = rr_audio_utility_port_mask(u->info.kind);
   static const struct {
      unsigned bit;
      const char *name;
      rr_utility_signal_t signal;
      bool output;
      const char *unit;
      bool range;
      double low, high;
   } pins[] = {{RR_UTILITY_IN_A, "IN_L", RR_UTILITY_PCM, false, "PCM", false, 0, 0},
               {RR_UTILITY_IN_B, "IN_R", RR_UTILITY_PCM, false, "PCM", false, 0, 0},
               {RR_UTILITY_OUT_A, "OUT_L", RR_UTILITY_PCM, true, "PCM", false, 0, 0},
               {RR_UTILITY_OUT_B, "OUT_R", RR_UTILITY_PCM, true, "PCM", false, 0, 0},
               {RR_UTILITY_CONTROL, "CONTROL", RR_UTILITY_NUMBER, false, "normalized", true, 0, 1},
               {RR_UTILITY_THRESHOLD, "THRESHOLD", RR_UTILITY_NUMBER, false, "normalized", true, 0, 1},
               {RR_UTILITY_COS, "COS", RR_UTILITY_BOOLEAN, true, "bool", true, 0, 1},
               {RR_UTILITY_VALUE, "VALUE", RR_UTILITY_NUMBER, true, "normalized", true, 0, 1},
               {RR_UTILITY_TONE_FREQ, "FREQ", RR_UTILITY_NUMBER, false, "Hz", true, 100, 7000},
               {RR_UTILITY_TONE_THRESH, "THRESH", RR_UTILITY_NUMBER, false, "dBFS", true, -100, 0},
               {RR_UTILITY_TONE_TOL, "TOL", RR_UTILITY_NUMBER, false, "%", true, .1, 100},
               {RR_UTILITY_FILTER_FREQ, "FREQ", RR_UTILITY_NUMBER, false, "Hz", true, 10, 22800},
               {RR_UTILITY_FILTER_Q, "Q", RR_UTILITY_NUMBER, false, "", true, .1, 30},
               {RR_UTILITY_BYPASS, "BYPASS", RR_UTILITY_BOOLEAN, false, "bool", true, 0, 1},
               {RR_UTILITY_SENSITIVITY, "SENSITIVITY", RR_UTILITY_NUMBER, false, "", true, 0, 10},
               {RR_UTILITY_GENERATOR_LEVEL, "LEVEL", RR_UTILITY_NUMBER, false, "%", true, 0, 100},
               {RR_UTILITY_GENERATOR_FREQ, "FREQ", RR_UTILITY_NUMBER, false, "Hz", true, 1, 22800},
               {RR_UTILITY_GENERATOR_SECOND, "FREQ_2", RR_UTILITY_NUMBER, false, "Hz", true, 1, 22800},
               {RR_UTILITY_GENERATOR_END, "FREQ_MAX", RR_UTILITY_NUMBER, false, "Hz", true, 1, 22800},
               {RR_UTILITY_GENERATOR_SECONDS, "DURATION", RR_UTILITY_NUMBER, false, "s", true, .1, 600}};
   size_t total = 0;
   for (size_t i = 0; i < G_N_ELEMENTS(pins); i++) {
      if (!(mask & pins[i].bit) ||
          !rr_audio_utility_pin_exposed(slot, pins[i].bit)) {
         continue;
      }
      if (total < capacity) {
         rr_audio_utility_port_t *p = &out[total];
         *p = (rr_audio_utility_port_t){0};
         g_strlcpy(p->name, (u->info.kind == 'J' || u->info.kind == 'Z') &&
                            pins[i].bit == RR_UTILITY_CONTROL ? "SELECT" :
                            u->info.kind == 'F' && pins[i].bit == RR_UTILITY_CONTROL ? "REDUCTION_DB" :
                            u->info.kind == 'F' && pins[i].bit == RR_UTILITY_COS ? "NOTCH ACTIVE" :
                            u->info.kind == 'Y' && pins[i].bit == RR_UTILITY_COS ? "DETECT" :
                            pins[i].name, sizeof(p->name));
         p->port_id = pins[i].bit;
         p->signal = pins[i].signal;
         p->output = pins[i].output;
         p->multiplicity = pins[i].bit == RR_UTILITY_IN_A || pins[i].bit == RR_UTILITY_IN_B
                              ? ((u->info.kind == 'M' || u->info.kind == 'T' || u->info.kind == 'E' || u->info.kind == 'P') ? RR_AUDIO_MIX_INPUT_MAX : u->info.kind == 'J' ? RR_AUDIO_SWITCH_INPUT_MAX : 1u)
                              : 1u;
         g_strlcpy(p->unit, (u->info.kind == 'J' || u->info.kind == 'Z') &&
                            pins[i].bit == RR_UTILITY_CONTROL ? "V" :
                            u->info.kind == 'F' && pins[i].bit == RR_UTILITY_CONTROL ? "dB" :
                            pins[i].unit, sizeof(p->unit));
         p->has_range = pins[i].range;
         p->minimum = pins[i].low;
         p->maximum = u->info.kind == 'F' && pins[i].bit == RR_UTILITY_CONTROL ? 120. :
                       (u->info.kind == 'J' || u->info.kind == 'Z') &&
                       pins[i].bit == RR_UTILITY_CONTROL ? 10. : pins[i].high;
         p->step = pins[i].bit == RR_UTILITY_SENSITIVITY ? .1 :
                   (((pins[i].bit == RR_UTILITY_CONTROL && u->info.kind != 'F') ||
                     pins[i].bit == RR_UTILITY_THRESHOLD) ? .05 : 1.);
         /* A mixer or explicit resampler accepts producer-native PCM and
          * converts once at its own output boundary. Declaring its input
          * at the output clock would force editors to invent an upstream
          * converter, often creating unnecessary 16k->HQ->16k loops.
          * Zero means negotiate from the source, not an unknown output. */
         p->rate_hz = p->signal == RR_UTILITY_PCM
                        ? (!p->output && (u->mixer || u->info.kind == RR_UTILITY_RECORDER ||
                                          (u->info.kind == RR_UTILITY_AF_VIEW && u->info.rate_auto))
                             ? 0 : u->info.rate_hz)
                        : 0;
         if (rr_audio_utility_testgen(u->info.kind) && pins[i].bit >= RR_UTILITY_GENERATOR_LEVEL) {
            unsigned k = 0;
            while (k < 5 && (RR_UTILITY_GENERATOR_LEVEL << k) != pins[i].bit) {
               k++;
            }
            if (k < 5) {
               const rr_testgen_kind_t kind = rr_audio_utility_testgen_kind(u->info.kind);
               if (k == 1 && kind == RR_TESTGEN_SWEEP) {
                  g_strlcpy(p->name, "FREQ_MIN", sizeof(p->name));
               } else if (k == 1 && kind == RR_TESTGEN_TWO_TONE) {
                  g_strlcpy(p->name, "FREQ_1", sizeof(p->name));
               }
               if (k >= 1 && k <= 3) {
                  p->maximum = floor(u->info.rate_hz * .45) - 1.;
               }
               p->step = k == 0 || k == 4 ? .1 : 1.;
               p->current = u->info.generator_params[k] * (k == 0 ? 100. : 1.);
               p->valid = !u->info.generator_sources[k][0] ||
                  (audio_numeric_source_value(u->info.generator_sources[k], &p->current) &&
                   isfinite(p->current) && p->current >= p->minimum && p->current <= p->maximum);
            }
         } else if (rr_audio_utility_filter(u->info.kind) && (pins[i].bit == RR_UTILITY_FILTER_FREQ || pins[i].bit == RR_UTILITY_FILTER_Q)) {
            unsigned k = pins[i].bit == RR_UTILITY_FILTER_FREQ ? 0 : 1;
            if (!k) {
               p->maximum = .475 * u->info.rate_hz;
            }
            p->step = k ? .01 : 1.;
            p->current = k ? u->info.filter_q : u->info.filter_hz;
            p->valid = !u->info.filter_sources[k][0] ||
               (audio_numeric_source_value(u->info.filter_sources[k], &p->current) &&
                isfinite(p->current) && p->current >= p->minimum && p->current <= p->maximum);
         } else if (u->info.kind == 'Y' && pins[i].bit >= RR_UTILITY_TONE_FREQ) {
            unsigned k = pins[i].bit == RR_UTILITY_TONE_FREQ ? 0 : pins[i].bit == RR_UTILITY_TONE_THRESH ? 1 : 2;
            const double saved[] = {u->info.tone_hz, u->info.tone_minimum_dbfs, u->info.tone_tolerance_hz};
            p->current = k == 2 ?
               100. * saved[k] / MAX(1., u->info.tone_hz) : saved[k];
            p->valid = !u->info.tone_sources[k][0] ||
                       (audio_numeric_source_value(u->info.tone_sources[k], &p->current) &&
                        isfinite(p->current) && p->current >= p->minimum && p->current <= p->maximum);
         } else if (pins[i].bit == RR_UTILITY_COS || pins[i].bit == RR_UTILITY_VALUE) {
            p->valid = u->info.kind == 'Y' ?
               u->info.tone_valid && util_detector_fresh(u->tone_updated_us,100000) :
               u->info.kind == 'F' ? util_detector_fresh(u->notch_updated_us,200000) :
               util_detector_fresh(u->speech_updated_us,200000);
            p->current = u->info.kind == 'Y' ? (u->info.tone_detected ? 1. : 0.) : u->info.kind == 'F' ? (u->info.notch_active ? 1. : 0.) : pins[i].bit == RR_UTILITY_COS ? (u->info.speech_detected ? 1. : 0.) : u->info.score;
         } else if (pins[i].bit == RR_UTILITY_THRESHOLD) {
            p->current = u->info.threshold;
            p->valid = !u->info.control[0] ||
               (audio_numeric_source_value(u->info.control, &p->current) && isfinite(p->current));
            if (p->valid) {
               p->current = CLAMP(p->current, 0., 1.);
            }
         } else if (pins[i].bit == RR_UTILITY_SENSITIVITY) {
            p->current = u->info.sensitivity;
            p->valid = !u->info.sensitivity_source[0] ||
               (audio_numeric_source_value(u->info.sensitivity_source, &p->current) &&
                isfinite(p->current) && p->current >= 0. && p->current <= 10.);
         } else if (pins[i].bit == RR_UTILITY_BYPASS) {
            p->valid = true;
            p->current = util_bypass(u);
         } else if (pins[i].bit == RR_UTILITY_CONTROL) {
            /* Read the incoming number or the unbound configured value.
             * A missing wired source remains explicitly unavailable. */
            double number = 0.;
            if (u->info.control[0] && audio_numeric_source_value(u->info.control, &number) && isfinite(number)) {
               p->valid = true;
               p->current = CLAMP(number, 0., u->info.kind == 'F' ? 120. :
                                               (u->info.kind == 'J' || u->info.kind == 'Z') ? 10. : 1.);
            } else if (!u->info.control[0]) {
               p->valid = true;
               p->current = u->info.kind == 'F' ? u->info.reduction_db :
                            (u->info.kind == 'J' || u->info.kind == 'Z') ?
                               10. * u->info.value / RR_AUDIO_SWITCH_OUTPUT_MAX :
                               u->info.value;
            }
         }
      }
      total++;
   }
   return MIN(total, capacity);
}
/* Property schema is shared by every front end. Invalid or disconnected
 * block IDs cannot leak stale settings from a reused utility slot. */
size_t rr_audio_utility_properties(unsigned slot, rr_audio_utility_property_t *out, size_t capacity) {
   rr_audio_utility_info_t info;
   if (!rr_audio_utility_get(slot, &info)) return 0;
   if (!out) capacity=0;
   size_t count = 0;
#define PROP(key, title, units, val, lo, hi, increment, editable, check) do { \
   if (count < capacity) out[count] = (rr_audio_utility_property_t){ \
      .name=(key), .label=(title), .unit=(units), .value=(val), \
      .minimum=(lo), .maximum=(hi), .step=(increment), \
      .writable=(editable), .boolean=(check) }; \
   count++; \
} while (0)
   if (info.kind == RR_UTILITY_RECORDER) {
      rr_recording_status st;
      rr_recordings_channel_status(info.recorder_channel, &st);
      const bool busy = st.recording || st.finalizing;
      PROP("recorder_channel", "Recording channel ID", "", info.recorder_channel, 1, RR_RECORDING_CHANNEL_MAX, 1, !busy, false);
      PROP("recorder_format", "Format (0=Ogg, 1=FLAC, 2=Both)", "", info.recorder_format, 0, 2, 1, !busy, false);
      PROP("recorder_pause_silence", "Pause on digital silence", "", info.recorder_pause_silence, 0, 1, 1, !busy, true);
      PROP("recorder_tail_ms", "Silence tail", "ms", info.recorder_tail_ms, 0, 5000, 50, !busy, false);
      PROP("recorder_record", "Record / arm", "", st.recording, 0, 1, 1, !st.finalizing, true);
      PROP("recorder_paused", "Waiting for PCM", "", st.paused, 0, 1, 1, false, true);
      PROP("recorder_seconds", "Recorded audio", "s", st.rate ? (double)st.frames / st.rate : 0., 0, G_MAXDOUBLE, .1, false, false);
      PROP("recorder_dropped", "Dropped frames", "", st.dropped, 0, G_MAXDOUBLE, 1, false, false);
      return out ? MIN(count, capacity) : count;
   }
   PROP("rate_hz", "PCM sample rate (0=Auto)", "Hz", info.rate_auto?0:info.rate_hz, (info.kind==RR_UTILITY_AF_VIEW || strchr("MTEPJFGSLVCYlbhZ",info.kind))?0:16000, 48000, 1,
        info.kind==RR_UTILITY_AF_VIEW ||
        rr_audio_utility_testgen(info.kind) || info.kind=='N' ||
        info.kind=='Z' || strchr("MTEPJ",info.kind) ||
        strchr("FGSLVCYlbh",info.kind), false);
   PROP("muted_pcm", "Output muted", "", info.muted_pcm, 0, 1, 1, true, true);
   if (rr_audio_utility_testgen(info.kind)) {
      const rr_testgen_kind_t kind = rr_audio_utility_testgen_kind(info.kind);
      const double max_hz = floor(info.rate_hz * .45) - 1.;
      if (kind != RR_TESTGEN_SILENCE) {
         PROP("generator_level", "Level (% amplitude)", "%", info.generator_params[0] * 100., 0, 100, .1, true, false);
      }
      if (kind == RR_TESTGEN_SINE || kind == RR_TESTGEN_TWO_TONE || kind == RR_TESTGEN_SWEEP) {
         PROP("generator_frequency", "Frequency / start", "Hz", info.generator_params[1], 1, max_hz, 1, true, false);
      }
      if (kind == RR_TESTGEN_TWO_TONE) {
         PROP("generator_second", "Second tone", "Hz", info.generator_params[2], 1, max_hz, 1, true, false);
      }
      if (kind == RR_TESTGEN_SWEEP) {
         PROP("generator_end", "Sweep end", "Hz", info.generator_params[3], 1, max_hz, 1, true, false);
         PROP("generator_seconds", "Sweep duration", "s", info.generator_params[4], .1, 600, .1, true, false);
      }
   }
   switch (info.kind) {
      case 'l':
      case 'b':
      case 'h':
         PROP("filter_hz", info.kind == 'b' ? "Center frequency" : "Cutoff frequency", "Hz", info.filter_hz, 10, .475 * info.rate_hz, 1, true, false);
         PROP("filter_q", "Resonance / Q", "", info.filter_q, .1, 30, .01, true, false);
         break;
      case 'Y':
         PROP("tone_hz", "Tone frequency", "Hz", info.tone_hz, 100, 7000, 1, true, false);
         PROP("tone_tolerance_pct", "Frequency tolerance (+/-)", "%",
              100. * info.tone_tolerance_hz / MAX(1., info.tone_hz),
              .1, 100., .1, true, false);
         PROP("tone_minimum_dbfs", "Minimum tone level", "dBFS", info.tone_minimum_dbfs, -100, 0, 1, true, false);
         PROP("tone_minimum_purity", "Minimum spectral purity", "", info.tone_minimum_purity, 0, 1, .05, true, false);
         PROP("tone_detected_hz", "Measured frequency", "Hz", info.tone_detected_hz, 0, 24000, 1, false, false);
         PROP("tone_level_dbfs", "Measured level", "dBFS", info.tone_level_dbfs, -120, 0, 1, false, false);
         PROP("tone_detected", "DETECT", "", info.tone_detected, 0, 1, 1, false, true);
         break;
      case 'F':
         PROP("reduction_db", "Tone suppression", "dB", info.reduction_db, 0, 120, 1, true, false);
         PROP("sensitivity", "Detection sensitivity", "", info.sensitivity, 0, 10, 1, true, false);
         PROP("notch_cw_enabled", "Suppress CW", "", info.notch_cw_enabled, 0, 1, 1, true, true);
         PROP("notch_carrier_enabled", "Suppress steady carriers", "", info.notch_carrier_enabled, 0, 1, 1, true, true);
         PROP("notch_cw_detect_ms", "CW detection window", "ms", info.notch_cw_detect_ms, 40, 2000, 20, true, false);
         PROP("notch_carrier_detect_ms", "Carrier detection window", "ms", info.notch_carrier_detect_ms, 100, 10000, 100, true, false);
         PROP("notch_max_cw", "Maximum CW notches", "", info.notch_max_cw, 0, 4, 1, true, false);
         PROP("notch_max_carriers", "Maximum carrier notches", "", info.notch_max_carriers, 0, 2, 1, true, false);
         PROP("notch_cw_tail_ms", "CW decay / hold", "ms", info.notch_cw_tail_ms, 100, 30000, 500, true, false);
         PROP("notch_carrier_tail_ms", "Carrier decay / hold", "ms", info.notch_carrier_tail_ms, 1000, 120000, 1000, true, false);
         PROP("notch_count", "Active notches", "", info.notch_count, 0, RR_AUDIO_AUTONOTCH_TRACKS, 1, false, false);
         PROP("notch_hz", "Detected carrier", "Hz", info.notch_hz, 0, 8000, 1, false, false);
         PROP("notch_width_hz", "Notch width (-3 dB)", "Hz", info.notch_width_hz, 0, 8000, .1, false, false);
         PROP("notch_active", "Notch active", "", info.notch_active, 0, 1, 1, false, true);
         /* Live read-only bank status, also available to the GTK inspector. */
         static const char *hz_keys[RR_AUDIO_AUTONOTCH_TRACKS] =
            {"notch_1_hz","notch_2_hz","notch_3_hz","notch_4_hz","notch_5_hz","notch_6_hz"};
         static const char *hz_labels[RR_AUDIO_AUTONOTCH_TRACKS] =
            {"Notch 1 frequency","Notch 2 frequency","Notch 3 frequency","Notch 4 frequency","Notch 5 frequency","Notch 6 frequency"};
         static const char *mode_keys[RR_AUDIO_AUTONOTCH_TRACKS] =
            {"notch_1_mode","notch_2_mode","notch_3_mode","notch_4_mode","notch_5_mode","notch_6_mode"};
         static const char *hold_keys[RR_AUDIO_AUTONOTCH_TRACKS] =
            {"notch_1_hold_ms","notch_2_hold_ms","notch_3_hold_ms","notch_4_hold_ms","notch_5_hold_ms","notch_6_hold_ms"};
         static const char *active_keys[RR_AUDIO_AUTONOTCH_TRACKS] =
            {"notch_1_active","notch_2_active","notch_3_active","notch_4_active","notch_5_active","notch_6_active"};
         for (unsigned i = 0; i < RR_AUDIO_AUTONOTCH_TRACKS; i++) {
            PROP(hz_keys[i], hz_labels[i], "Hz", info.notch_tracks[i].hz, 0, 8000, 1, false, false);
            PROP(mode_keys[i], "Track mode (1=CW 2=carrier)", "", info.notch_tracks[i].mode, 0, 2, 1, false, false);
            PROP(hold_keys[i], "Track hold remaining", "ms", info.notch_tracks[i].hold_ms, 0, 120000, 1, false, false);
            PROP(active_keys[i], "Track active", "", info.notch_tracks[i].active, 0, 1, 1, false, true);
         }
         break;
      case 'G':
      case 'S':
      case 'V':
         PROP("threshold", "Threshold", info.kind == 'G' ? "dBFS" : "normalized",
              info.threshold, info.kind == 'G' ? -80 : info.kind == 'S' ? .05 : 0, info.kind == 'G' ? 0 : 1, .05, true, false);
         if (info.kind == 'V') break;
         PROP("offset", "Adaptive margin", "dB", info.offset, 3, 36, 1, true, false);
         PROP("adaptive", "Adaptive tracking", "", info.adaptive, 0, 1, 1, true, true);
         PROP("comfort", "Comfort noise", "", info.comfort, 0, 1, 1, true, true);
         break;
      case 'L':
         PROP("ceiling", "Peak ceiling", "dBFS", info.threshold, -40, 0, 1, true, false);
         PROP("mode", "Limiter mode", "", info.limiter_mode, 0, 2, 1, true, false);
         break;
      case 'N':
      case 'C':
         PROP("level", "Noise level", "dBFS", info.value, -100, -18, 1, true, false);
         break;
      case 'W':
      case 'D':
         PROP("select", "Selected path", "normalized", info.value, 0, 1, .05, true, false);
         break;
      case 'Z':
         PROP("select", "Selected output (0=Off)", "", info.value,
              0, RR_AUDIO_SWITCH_OUTPUT_MAX, 1, true, false);
         break;
      case 'J':
         PROP("select", "Selected input (0=Off)", "", info.value,
              0, RR_AUDIO_SWITCH_INPUT_MAX, 1, true, false);
         break;
      default:
         break;
   }
#undef PROP
   return out ? MIN(count, capacity) : count;
}
rr_audio_utility_property_t *rr_audio_utility_properties_alloc(unsigned slot,size_t *count) {
   if (!count) return NULL;
   *count=rr_audio_utility_properties(slot,NULL,0);
   if (!*count) return NULL;
   rr_audio_utility_property_t *props=g_new(rr_audio_utility_property_t,*count);
   *count=rr_audio_utility_properties(slot,props,*count);
   return props;
}
static unsigned utility_property_slot(const char *id) {
   unsigned slot=0; char tail=0;
   return id && sscanf(id,"proc.utility.%u%c",&slot,&tail)==1 &&
      slot>0 && slot<=RR_AUDIO_UTILITY_MAX ? slot : 0;
}
static rr_property_descriptor_t utility_descriptor(const rr_audio_utility_property_t *p) {
   rr_property_descriptor_t d={.name=p->name,.label=p->label,.unit=p->unit,
      .type=p->boolean?VAL_BOOL:VAL_DOUBLE,.readable=true,.writable=p->writable,
      .has_min=!p->boolean,.has_max=!p->boolean,.has_step=!p->boolean,
      .minimum={.d=p->minimum},.maximum={.d=p->maximum},.step={.d=p->step}};
   return d;
}
static bool utility_property_foreach(void *owner,const char *id,rr_property_iter_fn visit,void *user) {
   (void)owner;
   size_t count=0;
   g_autofree rr_audio_utility_property_t *props=rr_audio_utility_properties_alloc(utility_property_slot(id),&count);
   if(!props || !visit) return false;
   for(size_t i=0;i<count;i++) {
      rr_property_descriptor_t d=utility_descriptor(&props[i]);
      if(!visit(&d,user)) return false;
   }
   return true;
}
static bool utility_property_lookup(const char *id,const char *name,rr_audio_utility_property_t *out) {
   size_t count=0;
   g_autofree rr_audio_utility_property_t *props=rr_audio_utility_properties_alloc(utility_property_slot(id),&count);
   for(size_t i=0;name && i<count;i++) if (!strcmp(name,props[i].name)) {
      *out=props[i];
      return true;
   }
   return false;
}
static bool utility_property_describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   (void)owner;
   rr_audio_utility_property_t p;
   if(!out || !utility_property_lookup(id,name,&p)) return false;
   *out=utility_descriptor(&p);return true;
}
static bool utility_property_read(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   (void)owner;
   rr_audio_utility_property_t p;
   if(!out || !utility_property_lookup(id,name,&p)) return false;
   *out=(rr_property_snapshot_t){.value_type=p.boolean?VAL_BOOL:VAL_DOUBLE,.known=true,.available=true,.observed=true};
   if(p.boolean) out->value.i=p.value!=0.; else out->value.d=p.value;
   return true;
}
static rr_control_result_t utility_property_write(void *owner,const char *id,const char *name,val_type_t type,
   const dict_value_t *value,rr_block_property_complete_fn complete,void *user) {
   (void)owner;(void)user;
   /* Existing event API has no per-request completion. Do not promise one. */
   if(complete) return RR_CONTROL_UNSUPPORTED;
   rr_property_descriptor_t d;
   if(!utility_property_describe(NULL,id,name,&d)) return RR_CONTROL_NOT_FOUND;
   rr_control_result_t result=rr_block_property_validate(&d,type,value);
   if(result!=RR_CONTROL_OK) return result;
   rr_audio_utility_request_t req={.slot=utility_property_slot(id),.action=!strcmp(name,"muted_pcm")?'U':'P',
      .value=(float)(type==VAL_BOOL?value->i:value->d)};
   g_strlcpy(req.property,name,sizeof(req.property));
   rr_audio_utility_request(&req);
   return RR_CONTROL_PENDING;
}
const rr_block_property_provider_t rr_audio_utility_property_provider={
   .foreach=utility_property_foreach,.describe=utility_property_describe,
   .read=utility_property_read,.write=utility_property_write
};
bool rr_audio_utility_property_set(unsigned slot,const char *name,double value) {
   char id[64];g_snprintf(id,sizeof(id),"proc.utility.%u",slot);
   rr_property_descriptor_t d;
   if(!utility_property_describe(NULL,id,name,&d) || !isfinite(value)) return false;
   dict_value_t v={0};
   if (d.type==VAL_BOOL) {
      if(value!=0. && value!=1.) return false;
      v.i=value!=0.;
   }
   else v.d=value;
   rr_control_result_t result=rr_block_property_set(&rr_audio_utility_property_provider,NULL,id,name,d.type,&v,NULL,NULL);
   return result==RR_CONTROL_OK || result==RR_CONTROL_PENDING;
}
static gboolean valid_kind(char kind) {
   return kind != 0 && strchr("GSLVNWCDMTREPFHUXYKlbh123456ZJ", kind) != NULL;
}
static void util_key(char *out, size_t size, unsigned slot, const char *name) {
   g_snprintf(out, size, "audio.utility.%u.%s", slot, name);
}
static void util_collect_setting(const char *key, const char *value, void *user) {
   (void)value;
   g_ptr_array_add(user, g_strdup(key));
}
static void util_delete_settings(unsigned slot) {
   char prefix[96];
   util_key(prefix, sizeof(prefix), slot, "");
   GPtrArray *keys = g_ptr_array_new_with_free_func(g_free);
   /* Collect first: do not mutate SQLite while stepping its SELECT. */
   rrclient_database_setting_foreach_prefix(prefix, util_collect_setting, keys);
   for (guint i = 0; i < keys->len; i++) {
      rrclient_database_setting_delete(g_ptr_array_index(keys, i));
   }
   g_ptr_array_unref(keys);
}
static void util_save(unsigned slot, const char *name, const char *value) {
   char key[96];
   util_key(key, sizeof(key), slot, name);
   rrclient_database_setting_set(key, value);
}
static void util_save_num(unsigned slot, const char *name, float value) {
   char number[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_formatd(number, sizeof(number), "%.4f", value);
   util_save(slot, name, number);
}
static void util_id(unsigned slot, char *id, size_t size) {
   g_snprintf(id, size, "proc.utility.%u", slot);
}
/* Plugin-owned VAD state. This lock is the quiescence barrier for ALL
 * native speech callbacks and instances; the rest of the routing graph and
 * its persisted wires remain untouched.
 */
static rrpb_registry *pb_registry;
static rrpb_lease *pb_meter_lease;
static rrpb_watch *pb_watcher;
static rrpb_live_block pb_slots[RR_AUDIO_UTILITY_MAX];
static rrpb_lease *pb_switch_lease[RR_AUDIO_UTILITY_MAX];
static rrpb_lease *pb_gen_lease[RR_AUDIO_UTILITY_MAX];
static void *pb_gen_instance[RR_AUDIO_UTILITY_MAX];
static void *pb_switch_instance[RR_AUDIO_UTILITY_MAX];
static char pb_ids[RR_AUDIO_UTILITY_MAX][64];
/* Authoritative mapping for executable utility module families. */
typedef enum {
   PB_UTILITY_MODULE_PCM,
   PB_UTILITY_MODULE_MULTIPORT
} pb_utility_module_family_t;
typedef struct {
   char kind;
   const char *type_id;
   pb_utility_module_family_t family;
} pb_utility_module_desc_t;
static const pb_utility_module_desc_t pb_utility_modules[] = {
   {'F',"rr-core:dsp/beep-buster",PB_UTILITY_MODULE_PCM},
   {'V',"rr-core:dsp/speech-detector",PB_UTILITY_MODULE_PCM},
   {'Y',"rr-core:dsp/tone-detector",PB_UTILITY_MODULE_PCM},
   {'S',"rr-core:audio/squelch",PB_UTILITY_MODULE_PCM},
   {'G',"rr-core:audio/noise-gate",PB_UTILITY_MODULE_PCM},
   {'L',"rr-core:audio/limiter",PB_UTILITY_MODULE_PCM},
   {'C',"rr-core:audio/cng",PB_UTILITY_MODULE_PCM},
   {'N',"rr-core:audio/noise-source",PB_UTILITY_MODULE_PCM},
   {'l',"rr-core:filter/low-pass",PB_UTILITY_MODULE_PCM},
   {'b',"rr-core:filter/band-pass",PB_UTILITY_MODULE_PCM},
   {'h',"rr-core:filter/high-pass",PB_UTILITY_MODULE_PCM},
   {'Z',"rr-core:audio/output-switch-1x8",PB_UTILITY_MODULE_MULTIPORT},
   {'J',"rr-core:audio/input-switch-8x1",PB_UTILITY_MODULE_MULTIPORT},
   {'W',"rr-core:audio/a-b-in",PB_UTILITY_MODULE_MULTIPORT},
   {'D',"rr-core:audio/a-b-out",PB_UTILITY_MODULE_MULTIPORT}
};
static const pb_utility_module_desc_t *pb_utility_module(char kind) {
   for (unsigned i = 0; i < G_N_ELEMENTS(pb_utility_modules); i++) {
      if (pb_utility_modules[i].kind == kind)
         return &pb_utility_modules[i];
   }
   return NULL;
}
static GMutex pb_mutex;
static GSource *pb_deferred_source;
static bool pb_deferred_reload;
static unsigned pb_busy_retries;
static bool pb_busy_on_suspend;
enum { PB_MAX_BUSY_RETRIES = 8 };
extern bool ptt_active;
static bool pb_tx_ongoing(void) {
   return ptt_active || rr_local_modem_tx_in_progress() ||
          rr_roomtx_any_ptt_asserted() || rrclient_roomvoice_ptt_requested();
}
bool rr_audio_utility_reload_tx_busy(void) { return pb_tx_ongoing(); }
static void pb_init_slot(unsigned slot,char kind,unsigned rate);
static void pb_gen_attach(unsigned slot);
static gboolean pb_deferred_tick(gpointer unused);
static void pb_schedule_deferred(void) {
   pb_deferred_reload=true;
   if(pb_deferred_source)return;
   GMainContext *context=rrclient_core_context();
   if(!context)return;
   pb_deferred_source=g_timeout_source_new(200);
   g_source_set_callback(pb_deferred_source,pb_deferred_tick,NULL,NULL);
   g_source_attach(pb_deferred_source,context);
}
static bool pb_suspend(void *user) {
   (void)user;
   pb_busy_on_suspend = false;
   /* Reserve a temporary TX inhibit before checking key state. This must
    * not alter an existing operator inhibit, and PTT OFF remains legal. */
   rrclient_ptt_reload_inhibit(true);
   if(pb_tx_ongoing()) {
      rrclient_ptt_reload_inhibit(false);
      return false;
   }
   /* Never stall the core context indefinitely behind a DSP callback.
    * Retry shortly instead, leaving the existing instance untouched. */
   if(!g_mutex_trylock(&pb_mutex)) {
      pb_busy_on_suspend = true;
      rrclient_ptt_reload_inhibit(false);
      return false;
   }
   /* An earlier PTT assertion could have become visible while acquiring
    * the callback lock. Refuse rather than pausing an active transmission. */
   if(pb_tx_ongoing()) {
      g_mutex_unlock(&pb_mutex);
      rrclient_ptt_reload_inhibit(false);
      return false;
   }
   return true;
}
static void pb_resume(void *user) {
   (void)user;
   g_mutex_unlock(&pb_mutex);
   rrclient_ptt_reload_inhibit(false); /* Preserve other TX inhibits. */
}
/* Multiport state migration belongs to librustyrig-patchbay core.
 * The host supplies the same safe PTT/callback barrier as single-PCM
 * processors, then retains its stable utility IDs and socket mappings. */
static int pb_switch_handoff(void) {
   if(!pb_registry)return 0;
   rrpb_live_multiport live[RR_AUDIO_UTILITY_MAX]={0};
   for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++) {
      if(!pb_switch_lease[i] || !pb_switch_instance[i])continue;
      const pb_utility_module_desc_t *desc =
         pb_utility_module(utilities[i].info.kind);
      if (!desc || desc->family != PB_UTILITY_MODULE_MULTIPORT)
         continue;
      live[i].type_id=desc->type_id;
      live[i].config=(rr_block_plugin_instance_v1_t){
         pb_ids[i],utilities[i].info.rate_hz,1
      };
      live[i].lease=pb_switch_lease[i];
      live[i].instance=pb_switch_instance[i];
   }
   const rrpb_graph_barrier barrier={pb_suspend,pb_resume,NULL};
   char *error=NULL;
   const int swapped=rrpb_multiport_handoff(pb_registry,live,
                                  RR_AUDIO_UTILITY_MAX,&barrier,&error);
   if(swapped>=0) {
      for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++) {
         if(!live[i].type_id)continue;
         pb_switch_lease[i]=live[i].lease;
         pb_switch_instance[i]=live[i].instance;
      }
   } else if(pb_tx_ongoing() || pb_busy_on_suspend) {
      pb_schedule_deferred();
   } else {
      Log(LOG_WARN,"module.patchbay",
          "Multiport handoff declined: %s",error?error:"invalid state");
   }
   g_free(error);
   return swapped;
}
/* Meter callbacks are stateless. Swap their pinned provider while the
 * callback mutex is held; old code cannot be unmapped during execution. */
static bool pb_refresh_meter(void) {
   if(!pb_registry)return false;
   if(!pb_meter_lease) {
      /* First activation is not a handoff. A missing module leaves the
       * existing graph/source intact until a new generation is installed. */
      if(!g_mutex_trylock(&pb_mutex))return false;
      rrpb_lease *fresh=rrpb_registry_acquire(pb_registry,"meter:voltage");
      if(fresh && rrpb_lease_meter(fresh))pb_meter_lease=fresh;
      else rrpb_lease_release(fresh);
      const bool activated=pb_meter_lease!=NULL;
      g_mutex_unlock(&pb_mutex);
      return activated;
   }
   rrpb_live_meter live={"meter:voltage",pb_meter_lease};
   const rrpb_graph_barrier barrier={pb_suspend,pb_resume,NULL};
   char *error=NULL;
   const int swapped=rrpb_meter_handoff(pb_registry,&live,1,&barrier,&error);
   if(swapped>0)pb_meter_lease=live.lease;
   else if(swapped<0) {
      if(pb_tx_ongoing() || pb_busy_on_suspend)pb_schedule_deferred();
      else Log(LOG_WARN,"module.patchbay","Meter module handoff declined: %s",
               error?error:"incompatible generation");
   }
   g_free(error);
   return swapped>0;
}
/* Shared native generator leases: core/TUI/server own clocks and routes.
 * All runtime calls hold pb_mutex; no reload can retire a live callback. */
static const char *pb_gen_type(char kind) {
   static const char *const types[]={
      "rr-core:generator/sine","rr-core:generator/two-tone",
      "rr-core:generator/sweep","rr-core:generator/white",
      "rr-core:generator/pink","rr-core:generator/silence"
   };
   return rr_audio_utility_testgen(kind) ? types[(unsigned)(kind-'1')] : NULL;
}
const char *rr_audio_utility_module_type(char kind) {
   if (!kind) return NULL;
   const pb_utility_module_desc_t *desc=pb_utility_module(kind);
   return desc ? desc->type_id : pb_gen_type(kind);
}
static void pb_gen_attach(unsigned slot) {
   if(!pb_registry || !slot || slot>RR_AUDIO_UTILITY_MAX)return;
   utility_t *u=&utilities[slot-1];
   const char *type=pb_gen_type(u->info.kind);
   if(!type || !u->info.active || pb_gen_lease[slot-1])return;
   g_mutex_lock(&pb_mutex);
   rrpb_lease *lease=rrpb_registry_acquire(pb_registry,type);
   const rrpb_generator_api_v1 *api=rrpb_lease_generator(lease);
   void *instance=api && api->supports(type) ?
       api->create(type,u->info.rate_hz,1,slot*UINT32_C(2654435761)) : NULL;
   if(instance) {
      pb_gen_lease[slot-1]=lease;
      pb_gen_instance[slot-1]=instance;
   } else rrpb_lease_release(lease);
   g_mutex_unlock(&pb_mutex);
}
static int pb_gen_handoff(void) {
   if(!pb_registry)return 0;
   rrpb_live_generator nodes[RR_AUDIO_UTILITY_MAX]={0};
   for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++) {
      if(!pb_gen_lease[i] || !pb_gen_instance[i])continue;
      nodes[i]=(rrpb_live_generator){
         .type_id=pb_gen_type(utilities[i].info.kind),
         .rate=utilities[i].info.rate_hz,.channels=1,
         .seed=(i+1)*UINT32_C(2654435761),
         .lease=pb_gen_lease[i],.instance=pb_gen_instance[i]
      };
   }
   const rrpb_graph_barrier barrier={pb_suspend,pb_resume,NULL};
   char *error=NULL;
   const int swaps=rrpb_generator_handoff(pb_registry,nodes,
                              RR_AUDIO_UTILITY_MAX,&barrier,&error);
   if(swaps>=0) {
      for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++) {
         if(!nodes[i].type_id)continue;
         pb_gen_lease[i]=nodes[i].lease;
         pb_gen_instance[i]=nodes[i].instance;
      }
   } else if(pb_tx_ongoing() || pb_busy_on_suspend)pb_schedule_deferred();
   else Log(LOG_WARN,"module.patchbay","Generator handoff declined: %s",
            error?error:"incompatible state");
   g_free(error);
   return swaps;
}
static bool pb_gen_render(unsigned slot,const double p[5],
                          int16_t *out,unsigned frames) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !out || !p ||
      !g_mutex_trylock(&pb_mutex))return false;
   const rrpb_generator_api_v1 *api=rrpb_lease_generator(pb_gen_lease[slot-1]);
   void *instance=pb_gen_instance[slot-1];
   const bool ok=api && instance &&
      api->configure(instance,p[0],p[1],p[2],p[3],p[4]) &&
      api->render(instance,out,frames);
   g_mutex_unlock(&pb_mutex);
   return ok;
}

static void pb_on_modules(unsigned added, unsigned rejected, void *user) {
   (void)user;
   if (!pb_registry) return;
   /* The same installed-directory watch covers logic module generations.
    * Each family has its own registry and independent graph barrier. */
   if(added) rr_logic_module_reload_request();
   if(pb_tx_ongoing()) {
      pb_busy_retries = 0; /* PTT has no artificial retry limit. */
      pb_schedule_deferred();
      Log(LOG_INFO,"module.patchbay",
          "Native module reload queued until PTT and remote TX release");
      return;
   }
   const rrpb_graph_barrier barrier={pb_suspend,pb_resume,NULL};
   char *error=NULL;
   int n=rrpb_registry_handoff(pb_registry,pb_slots,RR_AUDIO_UTILITY_MAX,
                               &barrier,&error);
   if(n < 0) {
      if(pb_tx_ongoing()) {
         pb_busy_retries = 0;
         pb_schedule_deferred();
      } else if(pb_busy_on_suspend && pb_busy_retries < PB_MAX_BUSY_RETRIES) {
         ++pb_busy_retries;
         pb_schedule_deferred();
         Log(LOG_INFO,"module.patchbay","Native block handoff busy; retry %u/%u",
             pb_busy_retries,(unsigned)PB_MAX_BUSY_RETRIES);
      } else {
         /* Incompatible ABI/state will not heal by spinning the scheduler.
          * Retain old instances; another package change or manual Reload
          * can attempt migration again. */
         Log(LOG_WARN,"module.patchbay","Native module reload declined: %s",
             error?error:"migration incompatible or retry limit reached");
      }
   } else {
      pb_busy_retries=0;
      if(n || rejected)
         Log(LOG_INFO,"module.patchbay",
             "Native modules added=%u rejected=%u swapped=%d",
             added,rejected,n);
   }
   g_free(error);
   /* A freshly mapped processor generation owns different notch history.
    * Invalidate the bypass synchronization even when the saved graph and
    * control values are unchanged. Atomic flags cover PCM ingress threads. */
   if(n>0)
      for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++)
         if(utilities[i].info.active && utilities[i].info.kind=='F')
            g_atomic_int_set(&utilities[i].notch_module_bypass_synced,0);
   const int switch_swaps=n>=0 ? pb_switch_handoff() : 0;
   const int gen_swaps=n>=0 ? pb_gen_handoff() : 0;
   const bool meter_swapped=n>=0 && !pb_tx_ongoing() && pb_refresh_meter();
   /* Installing a previously missing package must wake existing
    * fail-closed graph nodes, without asking the operator to recreate
    * their blocks or losing their saved wiring. */
   if(n>=0 && !pb_tx_ongoing()) {
      rrclient_ptt_reload_inhibit(true);
      if(!pb_tx_ongoing()) {
         unsigned activated=0;
         for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++) {
            const rr_audio_utility_info_t *info=&utilities[i].info;
            if(!info->active || pb_slots[i].lease || pb_switch_lease[i])continue;
            const char kind=info->kind;
            if(pb_utility_module(kind)) {
               pb_init_slot(i+1,kind,info->rate_hz);
               if(pb_slots[i].lease || pb_switch_lease[i])++activated;
            }
         }
         for(unsigned i=0;i<RR_AUDIO_UTILITY_MAX;i++)
            if(utilities[i].info.active && rr_audio_utility_testgen(utilities[i].info.kind) &&
               !pb_gen_lease[i]) {
               pb_gen_attach(i+1);
               if(pb_gen_lease[i])activated++;
            }
         if(activated) {
            Log(LOG_INFO,"module.patchbay",
                "Activated %u previously unavailable graph module instances",
                activated);
            /* Missing nodes keep their IDs and saved wires. Publish the
             * recovered health as soon as their modules become executable. */
            event_emit("client.audio.route.changed",NULL,NULL);
         }
      } else {
         pb_schedule_deferred();
      }
      rrclient_ptt_reload_inhibit(false);
   }
   /* A recovered module changes graph health even when no authored wire
    * has changed. Wake GTK/TUI subscribers without touching graph identity. */
   if(n > 0 || switch_swaps > 0 || gen_swaps > 0 || meter_swapped)
      event_emit("client.audio.route.changed",NULL,NULL);
   /* Old code is retired only after its callbacks are drained and no
    * graph-owned lease remains. */
   if(n > 0 || switch_swaps > 0 || gen_swaps > 0 || meter_swapped)
      rrpb_registry_collect(pb_registry);
}
static gboolean pb_deferred_tick(gpointer unused) {
   (void)unused;
   if(!pb_deferred_reload || !pb_registry) {
      if(pb_deferred_source) {
         g_source_unref(pb_deferred_source);
         pb_deferred_source=NULL;
      }
      return G_SOURCE_REMOVE;
   }
   if(pb_tx_ongoing())return G_SOURCE_CONTINUE;
   pb_deferred_reload=false;
   /* Keep the source valid during nested reload; do not remove it twice. */
   pb_on_modules(0,0,NULL);
   if(!pb_deferred_reload) {
      g_source_unref(pb_deferred_source);
      pb_deferred_source=NULL;
      return G_SOURCE_REMOVE;
   }
   return G_SOURCE_CONTINUE;
}
static void pb_start(void) {
   if(pb_registry) return;
   pb_registry=rrpb_registry_new(NULL);
   if(!pb_registry)return;
   unsigned rejected=0;
   rrpb_registry_scan(pb_registry,RRPB_MODULE_DIR,&rejected);
   pb_meter_lease=rrpb_registry_acquire(pb_registry,"meter:voltage");
   if(pb_meter_lease && !rrpb_lease_meter(pb_meter_lease)) {
      rrpb_lease_release(pb_meter_lease);
      pb_meter_lease=NULL;
   }
   GError *error=NULL;
   pb_watcher=rrpb_watch_new(pb_registry,RRPB_MODULE_DIR,pb_on_modules,NULL,&error);
   if(error) { Log(LOG_INFO,"module.patchbay","Patchbay watch: %s",error->message);
               g_error_free(error); }
}
static void pb_clear_slot(unsigned slot) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX)return;
   g_mutex_lock(&pb_mutex);
   rrpb_live_block *p=&pb_slots[slot-1];
   if(p->lease && p->instance)
      rrpb_lease_runtime(p->lease)->destroy(p->instance);
   rrpb_lease_release(p->lease);
   memset(p,0,sizeof(*p));
   if(pb_gen_lease[slot-1]) {
      const rrpb_generator_api_v1 *api=rrpb_lease_generator(pb_gen_lease[slot-1]);
      if(api && pb_gen_instance[slot-1])api->destroy(pb_gen_instance[slot-1]);
      rrpb_lease_release(pb_gen_lease[slot-1]);
      pb_gen_lease[slot-1]=NULL;
      pb_gen_instance[slot-1]=NULL;
   }
   if(pb_switch_lease[slot-1]) {
      const rrpb_pcm_multiport_api_v1_t *multi=
          rrpb_lease_multiport(pb_switch_lease[slot-1]);
      if(multi && pb_switch_instance[slot-1])
         multi->destroy(pb_switch_instance[slot-1]);
      rrpb_lease_release(pb_switch_lease[slot-1]);
      pb_switch_lease[slot-1]=NULL;
      pb_switch_instance[slot-1]=NULL;
   }
   g_mutex_unlock(&pb_mutex);
}
static void pb_init_slot(unsigned slot,char kind,unsigned rate) {
   pb_clear_slot(slot);
   const pb_utility_module_desc_t *desc=pb_utility_module(kind);
   if(desc && desc->family==PB_UTILITY_MODULE_MULTIPORT) {
      const char *type=desc->type_id;
      if(!pb_registry)return;
      g_mutex_lock(&pb_mutex);
      rrpb_lease *lease=rrpb_registry_acquire(pb_registry,type);
      const rrpb_pcm_multiport_api_v1_t *multi=rrpb_lease_multiport(lease);
      util_id(slot,pb_ids[slot-1],sizeof(pb_ids[slot-1]));
      rr_block_plugin_instance_v1_t cfg={pb_ids[slot-1],rate,1};
      void *instance=multi ? multi->create(type,&cfg) : NULL;
      if(instance) {
         pb_switch_lease[slot-1]=lease;
         pb_switch_instance[slot-1]=instance;
      } else {
         rrpb_lease_release(lease);
         Log(LOG_WARN,"module.patchbay",
             "No multiport module for %s at %u Hz (%s); output stays inactive",
             type,rate,pb_ids[slot-1]);
      }
      g_mutex_unlock(&pb_mutex);
      return;
   }
   if(!pb_registry || !desc || desc->family!=PB_UTILITY_MODULE_PCM)return;
   const char *type=desc->type_id;
   g_mutex_lock(&pb_mutex);
   rrpb_live_block *p=&pb_slots[slot-1];
   util_id(slot,pb_ids[slot-1],sizeof(pb_ids[slot-1]));
   p->type_id=type;
   p->config=(rr_block_plugin_instance_v1_t){pb_ids[slot-1],rate,1};
   p->lease=rrpb_registry_acquire(pb_registry,p->type_id);
   const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(p->lease);
   if(api)p->instance=api->create(p->type_id,&p->config);
   if(!p->instance) {
      rrpb_lease_release(p->lease);
      memset(p,0,sizeof(*p));
      Log(LOG_WARN,"module.patchbay",
          "No executable module for %s at %u Hz (block %s); output will fail closed",
          type,rate,pb_ids[slot-1]);
   }
   g_mutex_unlock(&pb_mutex);
}
/* The caller retains pb_mutex across an entire logical frame, including
 * chunked input conversion. Shared dispatch lives in librrpb-core. */
static bool pb_multiport_process_locked(unsigned slot,const float **inputs,
                                        unsigned input_count,float **outputs,
                                        unsigned output_count,size_t frames,
                                        unsigned selected,uint32_t *active) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX) {
      if(active)*active=0;
      return false;
   }
   return rrpb_multiport_process(pb_switch_lease[slot-1],
               pb_switch_instance[slot-1],inputs,input_count,outputs,
               output_count,frames,selected,active);
}
/* A/B routing remains graph-owned. Module owns hysteresis, crossfade,
 * and its saved generation state. Normalized CV uses 0..1000 encoding. */
static bool pb_process_ab_switch(unsigned slot,bool splitter,
                                 const float *a,const float *b,
                                 float *out_a,float *out_b,
                                 size_t frames,float select) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !a || !out_a ||
      !frames || !isfinite(select) || (splitter && !out_b))return false;
   const unsigned selected=(unsigned)lrintf(CLAMP(select,0.f,1.f)*1000.f);
   const float *inputs[2]={a,b};
   float *outputs[2]={out_a,out_b};
   uint32_t active=0;
   g_mutex_lock(&pb_mutex);
   const bool ok=pb_multiport_process_locked(slot,inputs,splitter?1u:2u,
                     outputs,splitter?2u:1u,frames,selected,&active) &&
                 active==(splitter?3u:1u);
   g_mutex_unlock(&pb_mutex);
   return ok;
}
static bool pb_process_output_switch(unsigned slot,const float *in,float *out,
                                      size_t frames,unsigned selected,
                                      uint32_t *active) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !in || !out || !active ||
      !frames || selected>RR_AUDIO_SWITCH_OUTPUT_MAX)return false;
   const float *inputs[1]={in};
   float *outputs[RR_AUDIO_SWITCH_OUTPUT_MAX]={0};
   if(selected)outputs[selected-1]=out;
   g_mutex_lock(&pb_mutex);
   const bool ok=pb_multiport_process_locked(slot,inputs,1,outputs,
                     RR_AUDIO_SWITCH_OUTPUT_MAX,frames,selected,active);
   g_mutex_unlock(&pb_mutex);
   return ok;
}
/* The Input Switch's mixer is a per-source clock/SRC boundary. Feed
 * its already-selected mono PCM into the module's matching numbered input,
 * and publish the module's output only when its live bit is asserted. */
/* Shared finite-safe clamp is defined below the module adapters. */
static float constrain(float x, float lo, float hi);
static bool pb_process_input_switch(unsigned slot,const int16_t *in,
                                     int16_t *out,size_t frames,
                                     unsigned selected) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !in || !out ||
      !frames || !selected || selected>RR_AUDIO_SWITCH_INPUT_MAX)
      return false;
   bool ok=true;
   g_mutex_lock(&pb_mutex);
   for(size_t offset=0;ok && offset<frames;offset+=320) {
      const size_t n=MIN((size_t)320,frames-offset);
      float samples[320],processed[320];
      for(size_t i=0;i<n;i++)
         samples[i]=(float)in[offset+i]/32768.f;
      const float *inputs[RR_AUDIO_SWITCH_INPUT_MAX]={0};
      float *outputs[1]={processed};
      inputs[selected-1]=samples;
      uint32_t active=0;
      if(!pb_multiport_process_locked(slot,inputs,
                         RR_AUDIO_SWITCH_INPUT_MAX,outputs,1,n,selected,
                         &active) || !(active&1u)) {
         ok=false;
         break;
      }
      for(size_t i=0;i<n;i++)
         out[offset+i]=(int16_t)lrintf(constrain(processed[i],-1.f,
                                    32767.f/32768.f)*32768.f);
   }
   g_mutex_unlock(&pb_mutex);
   return ok;
}
/* Host lock covers shared dispatch and any subsequent telemetry reads. */
static bool pb_pcm_process_locked(const rrpb_live_block *p,
                                  const float *in,float *out,size_t frames,
                                  float control,const rrpb_pcm_property *props,
                                  size_t count) {
   return rrpb_pcm_process(p->lease,p->instance,in,out,frames,control,
                            props,count);
}
static bool pb_pcm_process_slot(unsigned slot,const float *in,float *out,
                                size_t frames,float control,
                                const rrpb_pcm_property *props,size_t count) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX)return false;
   g_mutex_lock(&pb_mutex);
   const bool ok=pb_pcm_process_locked(&pb_slots[slot-1],in,out,frames,
                                       control,props,count);
   g_mutex_unlock(&pb_mutex);
   return ok;
}
static bool pb_process_speech(unsigned slot,const float *in,float *out,
                              size_t frames,float *score) {
   bool processed=false;
   if(!slot || slot>RR_AUDIO_UTILITY_MAX)return false;
   g_mutex_lock(&pb_mutex);
   const rrpb_live_block *p=&pb_slots[slot-1];
   if(p->lease && p->instance) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(p->lease);
      double value=0.;
      if(api && pb_pcm_process_locked(p,in,out,frames,0.f,NULL,0) &&
         api->get_number && api->get_number(p->instance,"score",&value) &&
         isfinite(value)) {*score=(float)value;processed=true;}
   }
   g_mutex_unlock(&pb_mutex);
   return processed;
}
static bool pb_process_audio_gate(unsigned slot,const float *in,float *out,
                                   size_t frames,float control,bool is_cng,
                                   bool is_gate,double level_db,double threshold,
                                   bool adaptive,double offset_db,bool comfort) {
   if(!isfinite(threshold) || !isfinite(offset_db) ||
      (is_cng && !isfinite(level_db)))return false;
   const rrpb_pcm_property props[]={
      {is_cng?"level_db":is_gate?"gate_threshold_db":"squelch_threshold",
       is_cng?level_db:threshold},
      {"adaptive",adaptive?1.:0.},
      {"offset_db",offset_db},
      {"comfort",comfort?1.:0.}
   };
   return pb_pcm_process_slot(slot,in,out,frames,control,props,G_N_ELEMENTS(props));
}
/* A direct PCM bypass skips the ordinary module processor. Reset the
 * current leased notch history once, before the next active frame. Never
 * re-enter the audio graph or allocate while holding the callback lock. */
static bool pb_notch_fast_bypass(unsigned slot) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !g_mutex_trylock(&pb_mutex))
      return false;
   const rrpb_live_block *p=&pb_slots[slot-1];
   float zero=0.f, discarded=0.f;
   const rrpb_pcm_property props[]={{"bypass",1.}};
   const bool ok=pb_pcm_process_locked(p,&zero,&discarded,1,0.f,
                                       props,G_N_ELEMENTS(props));
   g_mutex_unlock(&pb_mutex);
   return ok;
}
/* Beep Buster's DSP and track history are exclusively module-owned.
 * Read all six track rows under the same lease/callback mutex so the
 * meter/inspector sees a coherent frame and no stale host-side detector. */
static bool pb_process_notch(unsigned slot,const float *in,float *out,
                             size_t frames,double reduction,
                             double sensitivity,bool bypass,
                             rr_audio_utility_info_t *info) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !in || !out ||
      !frames || !info || !isfinite(reduction) || !isfinite(sensitivity))
      return false;
   bool done=false;
   g_mutex_lock(&pb_mutex);
   const rrpb_live_block *p=&pb_slots[slot-1];
   if(p->lease && p->instance) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(p->lease);
      void *instance=p->instance;
      const rrpb_pcm_property props[]={
         {"reduction_db",CLAMP(reduction,0.,120.)},
         {"sensitivity",CLAMP(sensitivity,0.,10.)},
         {"bypass",bypass?1.:0.},
         {"cw_enabled",info->notch_cw_enabled?1.:0.},
         {"carrier_enabled",info->notch_carrier_enabled?1.:0.},
         {"cw_tail_ms",info->notch_cw_tail_ms},
         {"carrier_tail_ms",info->notch_carrier_tail_ms},
         {"cw_detect_ms",info->notch_cw_detect_ms},
         {"carrier_detect_ms",info->notch_carrier_detect_ms},
         {"max_cw",info->notch_max_cw},
         {"max_carriers",info->notch_max_carriers}
      };
      bool valid=api && api->get_number;
      if(valid && pb_pcm_process_locked(p,in,out,frames,0.f,
                                       props,G_N_ELEMENTS(props))) {
         double n=0.,hz=0.;
         valid=api->get_number(instance,"notch_count",&n) &&
               api->get_number(instance,"notch_hz",&hz) &&
               isfinite(n) && isfinite(hz) &&
               n>=0. && n<=RR_AUDIO_AUTONOTCH_TRACKS;
         if(valid) {
            info->notch_count=(unsigned)n;
            info->notch_active=n>0.;
            info->notch_hz=info->notch_active?(float)hz:0.f;
            info->notch_width_hz=info->notch_active?(float)(hz/45.):0.f;
         }
         for(guint i=0;valid && i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
            double hz_track=0.,blend=0.,hold=0.,mode=0.,seen=0.;
            char key[64];
#define PB_NOTCH_GET(field,value) do { \
   g_snprintf(key,sizeof(key),"track.%u." field,i); \
   valid=valid && api->get_number(instance,key,&(value)); \
} while(0)
            PB_NOTCH_GET("hz",hz_track);
            PB_NOTCH_GET("blend",blend);
            PB_NOTCH_GET("hold_frames",hold);
            PB_NOTCH_GET("mode",mode);
            PB_NOTCH_GET("observed",seen);
#undef PB_NOTCH_GET
            if(!valid)break;
            info->notch_tracks[i].hz=(float)hz_track;
            info->notch_tracks[i].width_hz=hz_track>0.?(float)(hz_track/45.):0.f;
            info->notch_tracks[i].reduction_db=(float)reduction;
            info->notch_tracks[i].mode=(unsigned)mode;
            info->notch_tracks[i].hold_ms=(unsigned)
               (hold*1000. / MAX(1u,info->rate_hz));
            info->notch_tracks[i].observed=seen!=0.;
            info->notch_tracks[i].active=reduction>0. && hold>0. &&
               blend>.01 && ((mode==1. && info->notch_cw_enabled) ||
                             (mode==2. && info->notch_carrier_enabled));
         }
         done=valid;
      }
   }
   g_mutex_unlock(&pb_mutex);
   if(!done)util_notch_clear_telemetry(info);
   return done;
}
/* One self-clocked 16 kHz noise-source frame. All DSP and RNG state
 * remain in the leased module; graph routing and mute remain host-owned. */
static bool pb_render_noise_source(unsigned slot,float *out,size_t frames,
                                   bool enabled,double level) {
   if(!out || !frames ||
      frames>RR_BLOCK_PLUGIN_MAX_PROCESS_FRAMES || !isfinite(level))
      return false;
   const rrpb_pcm_property props[]={{"level_db",level}};
   const float zero[RR_BLOCK_PLUGIN_MAX_PROCESS_FRAMES]={0};
   return pb_pcm_process_slot(slot,zero,out,frames,enabled?1.f:0.f,
                               props,G_N_ELEMENTS(props));
}
static bool pb_process_limiter(unsigned slot,const float *in,float *out,
                               size_t frames,unsigned mode,double ceiling_db) {
   if(mode>2 || !isfinite(ceiling_db))return false;
   const rrpb_pcm_property props[]={
      {"limiter_mode",(double)mode},
      {"ceiling_db",ceiling_db}
   };
   return pb_pcm_process_slot(slot,in,out,frames,0.f,props,G_N_ELEMENTS(props));
}
static bool pb_process_filter(unsigned slot,const float *in,float *out,
                              size_t frames,double hz,double q,bool reset) {
   if(!isfinite(hz) || !isfinite(q))return false;
   const rrpb_pcm_property props[]={
      {"reset",1.},
      {"frequency_hz",hz},
      {"q",q}
   };
   const size_t skip=reset?0u:1u;
   return pb_pcm_process_slot(slot,in,out,frames,0.f,
                               props+skip,G_N_ELEMENTS(props)-skip);
}
/* The owner resolves CV and COS policy. Spectral processing belongs to
 * the leased, independently replaceable detector generation. */
static bool pb_process_tone(unsigned slot,const float *in,float *out,
                            size_t frames,const utility_t *u,
                            rr_audio_utility_info_t *observed) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !in || !out ||
      !frames || !u || !observed)return false;
   bool valid=false;
   g_mutex_lock(&pb_mutex);
   const rrpb_live_block *p=&pb_slots[slot-1];
   if(p->lease && p->instance) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(p->lease);
      const rrpb_pcm_property props[]={
         {"frequency_hz",u->tone_effective_hz},
         {"tolerance_hz",u->tone_effective_tolerance},
         {"minimum_dbfs",u->tone_effective_minimum_dbfs},
         {"minimum_purity",u->tone_effective_purity}
      };
      if(api && api->get_number &&
         pb_pcm_process_locked(p,in,out,frames,0.f,props,G_N_ELEMENTS(props))) {
         double is_valid=0.,detected=0.,hz=0.,level=0.,purity=0.;
         valid=api->get_number(p->instance,"valid",&is_valid) &&
               api->get_number(p->instance,"detected",&detected) &&
               api->get_number(p->instance,"detected_hz",&hz) &&
               api->get_number(p->instance,"level_dbfs",&level) &&
               api->get_number(p->instance,"purity",&purity) &&
               isfinite(hz) && isfinite(level) && isfinite(purity);
         if(valid) {
            observed->tone_valid=is_valid!=0.;
            observed->tone_detected=observed->tone_valid && detected!=0.;
            observed->tone_detected_hz=(float)hz;
            observed->tone_level_dbfs=(float)level;
            observed->tone_purity=(float)purity;
         }
      }
   }
   g_mutex_unlock(&pb_mutex);
   if(!valid) {
      observed->tone_valid=observed->tone_detected=false;
      observed->tone_detected_hz=observed->tone_purity=0.f;
      observed->tone_level_dbfs=-120.f;
      memcpy(out,in,frames*sizeof(*out)); /* Missing module: invalid COS. */
   }
   return valid;
}
static void pb_reset_tone(unsigned slot) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX)return;
   g_mutex_lock(&pb_mutex);
   const rrpb_live_block *p=&pb_slots[slot-1];
   if(p->lease && p->instance) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(p->lease);
      if(api && api->set_number)
         (void)api->set_number(p->instance,"reset",1.);
   }
   g_mutex_unlock(&pb_mutex);
}
static gboolean pb_manual_reload_on_core(gpointer unused) {
   (void)unused;
   pb_busy_retries=0;
   if(pb_registry) {
      unsigned rejected=0;
      unsigned loaded=rrpb_registry_scan(pb_registry,RRPB_MODULE_DIR,&rejected);
      Log(rejected ? LOG_WARN : LOG_INFO,"module.patchbay",
          "Manual module scan: added=%u rejected=%u; checking saved instances",
          loaded,rejected);
      pb_on_modules(loaded,rejected,NULL);
   }
   return G_SOURCE_REMOVE;
}
static void pb_stop(void) {
   pb_deferred_reload=false;
   pb_busy_retries=0;
   if(pb_deferred_source) {
      g_source_destroy(pb_deferred_source);
      g_source_unref(pb_deferred_source);
      pb_deferred_source=NULL;
   }
   if(pb_watcher){rrpb_watch_free(pb_watcher);pb_watcher=NULL;}
   for(unsigned i=1;i<=RR_AUDIO_UTILITY_MAX;i++)pb_clear_slot(i);
   g_mutex_lock(&pb_mutex);
   rrpb_lease_release(pb_meter_lease);
   pb_meter_lease=NULL;
   g_mutex_unlock(&pb_mutex);
   if(pb_registry){rrpb_registry_free(pb_registry);pb_registry=NULL;}
}
/* Meter callbacks run on the PCM capture thread. A leased provider is
 * the only PCM meter executor; missing modules never use shadow DSP. */
bool rr_audio_utility_meter_available(void) {
   g_mutex_lock(&pb_mutex);
   const rrpb_meter_api_v1 *api=rrpb_lease_meter(pb_meter_lease);
   const bool ready=api && api->pcm_s16;
   g_mutex_unlock(&pb_mutex);
   return ready;
}
bool rr_audio_utility_meter_pcm_peak(const int16_t *samples, size_t frames,
                                      unsigned channels, unsigned channel,
                                      double *volts) {
   if(!volts || !samples || !frames || !channels || channel>=channels ||
      !g_mutex_trylock(&pb_mutex))return false;
   const rrpb_meter_api_v1 *api=rrpb_lease_meter(pb_meter_lease);
   rrpb_meter_sample_v1 result={.size=sizeof(result)};
   const bool ok=api && api->pcm_s16 &&
      api->pcm_s16(samples,frames,channels,channel,true,&result) &&
      result.valid;
   if(ok)*volts=result.volts;
   g_mutex_unlock(&pb_mutex);
   return ok;
}
bool rr_audio_utility_plugins_reload(void) {
   /* Even a GTK caller must let the graph-owner context perform the swap. */
   GMainContext *context=rrclient_core_context();
   if(context && pb_registry) {
      g_main_context_invoke(context,pb_manual_reload_on_core,NULL);
      /* Manual Config > Plugins reload covers all currently integrated
       * executable families, not only Speech Detector DSP. */
      rr_logic_module_reload_request();
      return true;
   }
   return false;
}
/* One registered PCM producer per outlet. Selection affects delivery, never
 * persisted graph wiring or the identity of downstream modem inputs. */
bool rr_audio_utility_switch_output_id(unsigned slot, unsigned output,
                                       char *buffer, size_t capacity) {
   if (!buffer || !capacity || !slot || slot > RR_AUDIO_UTILITY_MAX ||
       !output || output > RR_AUDIO_SWITCH_OUTPUT_MAX) {
      return false;
   }
   int len = g_snprintf(buffer, capacity, "proc.utility.%u.N%u", slot, output);
   return len > 0 && (size_t)len < capacity;
}
static float constrain(float x, float lo, float hi) {
   return isfinite(x) ? CLAMP(x, lo, hi) : lo;
}
static const char *const generator_binding_keys[] = {
   "generator_level_source", "generator_freq_source", "generator_second_source",
   "generator_end_source", "generator_duration_source"
};
static const char *const filter_binding_keys[] = {"filter_freq_source", "filter_q_source"};
/* Stage a replacement rate boundary before changing a PCM wire. Existing
 * FIR state stays live if allocation fails, so no half-configured effect
 * can be published. Called on the routing/core side, not from util_process. */
/* A control-thread candidate owns its own SRC state. Publishing is the
 * only operation that makes it reachable by live PCM. The current graph
 * and FIR history remain untouched if any preparation step fails. */
typedef struct {
   utility_t *block;
   unsigned input;
   rr_ag_rate_transition_t *old;
} util_rate_publish_t;
static bool util_input_rate_publish(const rr_audio_graph_snapshot_t *graph,
                                    const rr_ag_rate_transition_t *transition,
                                    gpointer context) {
   util_rate_publish_t *ctx = context;
   if (!ctx || !ctx->block || ctx->input > 1 || !graph ||
       graph != rr_audio_graph_rate_transition_graph(transition) ||
       graph->node_count != 3 || graph->link_count != 2 ||
       !rr_audio_graph_rate_transition_converter(transition, 2))
      return false;
   /* The caller owns input_src_lock, so no PCM callback can observe
    * a half-published converter or retain a pointer after retirement. */
   ctx->old = ctx->block->input_src[ctx->input];
   ctx->block->input_src[ctx->input] = (rr_ag_rate_transition_t *)transition;
   return true;
}

/* A reused local SDR is often 16 kHz, but FM-DX delivers native HQ.
 * Retain the user's 16k processor binding for the next receiver without
 * generating a 48->16 converter in the currently executing path. */
static bool util_sdr_hq_deferred(const char *source,unsigned source_rate,
                                 unsigned destination_rate) {
   return source && g_str_has_prefix(source,"local.sdr.") &&
      (source_rate==44100 || source_rate==48000) &&
      destination_rate==16000;
}
/* Build a converter without touching the executing input or its FIR history. */
static rr_ag_rate_transition_t *util_input_src_prepare(utility_t *u, unsigned source_rate) {
   rr_ag_rate_transition_t *next = NULL;
   if (source_rate && source_rate != u->info.rate_hz) {
      /* The single physical edge is intentionally fixed-rate. The shared
       * planner must insert exactly one real converter at its boundary. */
      rr_audio_graph_snapshot_t *topology = g_new0(rr_audio_graph_snapshot_t, 1);
      topology->node_count = 2;
      topology->link_count = 1;
      g_strlcpy(topology->nodes[0].id, "inline.src", sizeof(topology->nodes[0].id));
      g_strlcpy(topology->nodes[1].id, "inline.dst", sizeof(topology->nodes[1].id));
      topology->nodes[0].type = RR_AG_SOURCE;
      topology->nodes[0].rate_hz = source_rate;
      topology->nodes[0].channels = 1;
      topology->nodes[0].sample_format = RR_PCM_S16LE;
      topology->nodes[1].type = RR_AG_PROCESSOR;
      topology->nodes[1].rate_hz = u->info.rate_hz;
      topology->links[0] = (rr_ag_view_link_t){
         .src = 0, .dst = 1, .kind = RR_AG_NORMAL,
         .src_channels = RR_AG_CHANNEL_LEFT,
         .dst_channels = RR_AG_CHANNEL_LEFT
      };
      const guint8 capabilities[RR_AUDIO_GRAPH_MAX_NODES] = {0};
      next = rr_audio_graph_rate_transition_prepare(topology, capabilities,
                                                      NULL, NULL, NULL);
      g_free(topology);
      if (!next) return NULL;
   }
   return next;
}

static bool util_input_src_stage(utility_t *u, unsigned input, unsigned source_rate) {
   if (!u || input > 1) return false;
   if (source_rate && source_rate != u->info.rate_hz &&
       ((source_rate != 16000 && source_rate != 44100 && source_rate != 48000) ||
        (u->info.rate_hz != 16000 && u->info.rate_hz != 44100 &&
         u->info.rate_hz != 48000)))
      return false;
   g_mutex_lock(&u->input_src_lock);
   if (!pb_utility_module(u->info.kind) &&
       source_rate && source_rate != u->info.rate_hz &&
       u->input_src[input] && u->input_src_rate[input] == source_rate) {
      g_mutex_unlock(&u->input_src_lock);
      return true;
   }
   g_mutex_unlock(&u->input_src_lock);
   const char *source=input ? u->info.source_b : u->info.source_a;
   /* Every executable PCM module owns its native clock, including
    * multiport A/B and output-switch modules. Never create a hidden SRC.
    * Keep incompatible saved wires visible but inactive until retuned. */
   const bool deferred=pb_utility_module(u->info.kind)!=NULL ||
      util_sdr_hq_deferred(source,source_rate,u->info.rate_hz);
   rr_ag_rate_transition_t *next=deferred ? NULL : util_input_src_prepare(u,source_rate);
   if (source_rate && source_rate != u->info.rate_hz && !next && !deferred) return false;
   util_rate_publish_t ctx = {.block = u, .input = input};
   g_mutex_lock(&u->input_src_lock);
   bool committed = true;
   if (next) {
      committed = rr_audio_graph_rate_transition_publish(
         next, util_input_rate_publish, &ctx);
   } else {
      ctx.old = u->input_src[input];
      u->input_src[input] = NULL;
   }
   if (committed)
      u->input_src_rate[input] = next ? source_rate : 0;
   g_mutex_unlock(&u->input_src_lock);
   if (!committed) {
      rr_audio_graph_rate_transition_free(next);
      return false;
   }
   rr_audio_graph_rate_transition_free(ctx.old);
   return true;
}

/* A source epoch must stage ALL dependent inline converters before the
 * corresponding mixer stream changes clock. The producer gate in audio.c
 * prevents this source's PCM dispatch during commit. */
typedef struct {
   utility_t *block;
   unsigned input;
   unsigned rate;
   rr_ag_rate_transition_t *prepared;
} util_rate_entry_t;
struct rr_audio_utility_rate_plan {
   unsigned count;
   util_rate_entry_t entries[RR_AUDIO_UTILITY_MAX * 2];
};
void rr_audio_utility_rate_plan_free(rr_audio_utility_rate_plan_t *plan) {
   if (!plan) return;
   for (unsigned i = 0; i < plan->count; i++)
      rr_audio_graph_rate_transition_free(plan->entries[i].prepared);
   g_free(plan);
}
rr_audio_utility_rate_plan_t *rr_audio_utility_rate_plan_prepare(
   const char *source, const rr_pcm_stream_format_t *format) {
   if (!source || !*source || (format && !rr_pcm_stream_format_valid(format)))
      return NULL;
   rr_audio_utility_rate_plan_t *plan = g_new0(rr_audio_utility_rate_plan_t, 1);
   const unsigned source_rate = format && format->format == RR_PCM_S16LE ?
                                format->sample_rate_hz : 0;
   for (unsigned i = 0; i < RR_AUDIO_UTILITY_MAX; i++) {
      utility_t *u = &utilities[i];
      if (!u->info.active || u->mixer || u->info.kind == 'N' ||
          (u->info.kind == RR_UTILITY_AF_VIEW || u->info.kind == RR_UTILITY_RECORDER)) continue;
      if(pb_utility_module(u->info.kind))continue; /* Native modules never inherit hidden SRC. */
      for (unsigned input = 0; input < 2; input++) {
         const char *wanted = input ? u->info.source_b : u->info.source_a;
         if (strcmp(source, wanted)) continue;
         if (source_rate && source_rate != u->info.rate_hz &&
             ((source_rate != 16000 && source_rate != 44100 && source_rate != 48000) ||
              (u->info.rate_hz != 16000 && u->info.rate_hz != 44100 &&
               u->info.rate_hz != 48000))) goto failed;
         g_mutex_lock(&u->input_src_lock);
         const bool unchanged =
            u->input_src_rate[input] == source_rate &&
            (!!u->input_src[input] == !!(source_rate && source_rate != u->info.rate_hz));
         g_mutex_unlock(&u->input_src_lock);
         if (unchanged) continue;
         util_rate_entry_t *entry = &plan->entries[plan->count++];
         entry->block = u;
         entry->input = input;
         entry->rate = source_rate;
         const bool deferred=util_sdr_hq_deferred(wanted,source_rate,u->info.rate_hz);
         entry->prepared=deferred ? NULL : util_input_src_prepare(u,source_rate);
         if (source_rate && source_rate != u->info.rate_hz && !entry->prepared && !deferred)
            goto failed;
         if (entry->prepared) {
            const rr_audio_graph_snapshot_t *graph =
               rr_audio_graph_rate_transition_graph(entry->prepared);
            if (!graph || graph->node_count != 3 || graph->link_count != 2 ||
                !rr_audio_graph_rate_transition_converter(entry->prepared, 2))
               goto failed;
         }
      }
   }
   return plan;
failed:
   rr_audio_utility_rate_plan_free(plan);
   return NULL;
}
/* No fallible allocation after mixer migration. Each input lock drains any
 * in-flight converter callback before retiring its prior execution state. */
void rr_audio_utility_rate_plan_commit(rr_audio_utility_rate_plan_t *plan) {
   if (!plan) return;
   for (unsigned i = 0; i < plan->count; i++) {
      util_rate_entry_t *entry = &plan->entries[i];
      utility_t *u = entry->block;
      g_mutex_lock(&u->input_src_lock);
      rr_ag_rate_transition_t *old = u->input_src[entry->input];
      u->input_src[entry->input] = entry->prepared;
      u->input_src_rate[entry->input] = entry->prepared ? entry->rate : 0;
      entry->prepared = NULL; /* ownership transferred to the live input */
      g_mutex_unlock(&u->input_src_lock);
      rr_audio_graph_rate_transition_free(old);
   }
}

void rr_audio_utility_source_format_changed(const char *source,
                                             const rr_pcm_stream_format_t *format) {
   if (!source || !*source) return;
   for (unsigned i = 0; i < RR_AUDIO_UTILITY_MAX; i++) {
      utility_t *u = &utilities[i];
      if (u->info.active && u->mixer && u->info.rate_auto &&
          strchr("MTEPJ",u->info.kind) && format &&
          format->format==RR_PCM_S16LE &&
          (format->sample_rate_hz==16000 ||
           format->sample_rate_hz==44100 ||
           format->sample_rate_hz==48000)) {
         for (unsigned j=0;j<RR_AUDIO_MIX_INPUT_MAX;j++) {
            if (u->mix_masks[j] && !strcmp(u->mix_sources[j],source) &&
                format->sample_rate_hz!=u->info.rate_hz) {
               rr_audio_utility_request_t change={
                  .action='P',.slot=i+1,.value=0.f
               };
               g_strlcpy(change.property,"rate_hz",sizeof(change.property));
               rr_audio_utility_request(&change);
               break;
            }
         }
      }
      if (!u->info.active || u->mixer || u->info.kind == 'N' ||
          (u->info.kind == RR_UTILITY_AF_VIEW || u->info.kind == RR_UTILITY_RECORDER)) continue;
      for (unsigned input = 0; input < 2; input++) {
         const char *wanted = input ? u->info.source_b : u->info.source_a;
         if (strcmp(wanted, source)) continue;
         unsigned rate = format && format->format == RR_PCM_S16LE ?
                         format->sample_rate_hz : 0;
         if (u->info.rate_auto &&
             (strchr("FGSLVCYlbh",u->info.kind) || u->info.kind=='Z') &&
             input==0) {
            g_atomic_int_set(&u->auto_input_packet_rate, (gint)rate);
            /* Core reconciliation retries safely outside this source epoch.
             * No synchronous retune from a producer or module barrier. */
         } else if (!util_input_src_stage(u, input, rate))
            Log(LOG_WARN, "audio.graph.rate",
                "Cannot prepare native PCM rate boundary for utility %u input %u: %u -> %u Hz; retaining prior state",
                i + 1, input, rate, u->info.rate_hz);
      }
   }
}
/* A native stereo producer may expose two logical PCM pins while publishing
 * one interleaved buffer. The stored lane suffix is part of the graph wire. */
static bool recorder_source_match(const char *binding, const char *source, unsigned *lane) {
   if (!strcmp(binding, source)) {
      *lane = 0;
      return true;
   }
   size_t length = strlen(source);
   if (strlen(binding) == length + 2 && !strncmp(binding, source, length) &&
       binding[length] == ':' && (binding[length + 1] == 'L' || binding[length + 1] == 'R')) {
      *lane = binding[length + 1] == 'R';
      return true;
   }
   return false;
}
static unsigned recorder_source_rate(const char *binding) {
   char source[64];
   g_strlcpy(source, binding, sizeof(source));
   size_t len = strlen(source);
   if (len > 2 && source[len - 2] == ':' && strchr("LR", source[len - 1])) {
      source[len - 2] = 0;
   }
   if (!strcmp(source, "local.mix.rx.lq")) return 16000;
   if (!strcmp(source, "local.mix.rx.hq")) return audio_hq_rate_hz();
   if (!strcmp(source, "local.chat.mix")) return 48000;
   unsigned rate = audio_modem_capture_source_rate(source);
   rr_audio_stream_status_t status = {0};
   if (!rate && audio_local_rx_status(source, &status)) {
      rate = status.source.sample_rate_hz;
   }
   return rate;
}
static bool recorder_channel_available(unsigned slot, unsigned channel) {
   if (!channel || channel > RR_RECORDING_CHANNEL_MAX) {
      return false;
   }
   for (unsigned i = 1; i <= RR_AUDIO_UTILITY_MAX; i++) {
      const rr_audio_utility_info_t *info = &utilities[i - 1].info;
      if (i != slot && info->active && info->kind == RR_UTILITY_RECORDER &&
          info->recorder_channel == channel) {
         return false;
      }
   }
   rr_recording_status st;
   rr_recordings_channel_status(channel, &st);
   return !st.recording && !st.finalizing;
}
static unsigned recorder_channel_choose(unsigned slot, unsigned preferred) {
   if (recorder_channel_available(slot, preferred)) {
      return preferred;
   }
   for (unsigned channel = 1; channel <= RR_RECORDING_CHANNEL_MAX; channel++) {
      if (recorder_channel_available(slot, channel)) {
         return channel;
      }
   }
   return 0;
}
/* Preserve the old host-side argument validation without keeping a second
 * oscillator instance alive. The leased module remains the only renderer. */
static bool util_generator_params_valid(const double p[5],unsigned rate) {
   if(!p || (rate!=16000 && rate!=44100 && rate!=48000))
      return false;
   if(!isfinite(p[0]) || p[0]<0. || p[0]>1. ||
      !isfinite(p[4]) || p[4]<.1 || p[4]>600.)
      return false;
   for(unsigned i=1;i<=3;i++)
      if(!isfinite(p[i]) || p[i]<1. || p[i]>=rate*.45)
         return false;
   return true;
}
static void util_init_slot(unsigned slot, char kind, unsigned rate) {
   pb_init_slot(slot,kind,rate);
   utility_t *u = &utilities[slot - 1];
   memset(u, 0, sizeof(*u));
   g_mutex_init(&u->input_src_lock);
   u->info.active = true;
   u->info.kind = kind;
   u->info.rate_hz = rate;
   if (rr_audio_utility_testgen(kind)) {
      /* The module creates its independent oscillator/noise history.
       * Host defaults mirror the public generator configuration contract. */
      const double defaults[] = {
         .10, kind=='2' ? 700. : 1000., 1900., 3000., 5.
      };
      memcpy(u->info.generator_params,defaults,sizeof(defaults));
      pb_gen_attach(slot);
   }
   u->info.route = 'M';
   u->info.route_b = 'M';
   u->info.threshold = kind == 'V' ? .5f : kind == 'S' ? .6f : kind == 'L' ? -1.f : -36.f;
   u->info.offset = 15.f;
   u->info.value = (kind == 'W' || kind == 'D' || kind == 'Z' || kind == 'J') ? 0.f : -48.f;
   u->info.adaptive = true;
   u->info.reduction_db = 30.f;
   u->info.sensitivity = 5.f;
   /* Same published defaults as rrpb.dsp; module owns all filter memory. */
   u->info.notch_hold_ms = u->info.notch_cw_tail_ms = 8000.f;
   u->info.notch_carrier_tail_ms = 45000.f;
   u->info.notch_cw_detect_ms = 60.f;
   u->info.notch_carrier_detect_ms = 400.f;
   u->info.notch_max_cw = 4;
   u->info.notch_max_carriers = 2;
   u->info.notch_cw_enabled = true;
   u->info.notch_carrier_enabled = true;
   u->info.auto_follow = (kind == 'E');
   /* The provider initializes its DSP state in pb_init_slot(); no shadow
    * gate, limiter or VAD is allocated by the host. */
   if (kind == 'C') {
      u->info.comfort = true;
      u->info.adaptive = false;
   }
   if (rr_audio_utility_filter(kind)) {
      u->info.filter_hz = 1000.f;
      u->info.filter_q = .70710678f;
   }
   if (kind == 'Y') {
      u->info.tone_hz = 2600.f;
      u->info.tone_tolerance_hz = 50.f;
      u->info.tone_minimum_dbfs = -40.f;
      u->info.tone_minimum_purity = .65f;
      u->info.tone_level_dbfs = -120.f;
      u->tone_effective_hz=2600.f;
      u->tone_effective_tolerance=50.f;
      u->tone_effective_minimum_dbfs=-40.f;
      u->tone_effective_purity=.65f;
   }
}
static void util_tone_reset(utility_t *u, const char *id) {
   pb_reset_tone((unsigned)(u-utilities)+1u);
   u->tone_updated_us = 0;
   u->info.tone_valid = u->info.tone_detected = false;
   u->info.tone_detected_hz = u->info.tone_purity = 0.f;
   u->info.tone_level_dbfs = -120.f;
   rr_logic_signal(id, false, false);
}
static const char *const tone_binding_keys[] = {"tone_freq_source", "tone_thresh_source", "tone_tol_source"};
/* Connected controls use their native numeric units. An invalid connected
 * control invalidates detection instead of silently falling back to a saved
 * frequency. The PCM passthrough remains available. */
static bool util_tone_controls(utility_t *u, const char *id) {
   double values[]={u->info.tone_hz,u->info.tone_minimum_dbfs,
                    u->info.tone_tolerance_hz};
   for(unsigned i=0;i<3;i++) {
      if(u->info.tone_sources[i][0] &&
         (!audio_numeric_source_value(u->info.tone_sources[i],&values[i]) ||
          !isfinite(values[i]))) {
         util_tone_reset(u,id);
         return false;
      }
   }
   /* Wired tolerance is percent of frequency; saved property is in Hz. */
   if(u->info.tone_sources[2][0])
      values[2]=values[0]*values[2]/100.;
   if(!isfinite(values[0]) || !isfinite(values[1]) || !isfinite(values[2]) ||
      values[0]<100. || values[0]>7000. ||
      values[1]<-100. || values[1]>0. ||
      values[2]<5. || values[2]>500. ||
      values[0]+values[2]>=.5*u->info.rate_hz ||
      !isfinite(u->info.tone_minimum_purity) ||
      u->info.tone_minimum_purity<0.f || u->info.tone_minimum_purity>1.f) {
      util_tone_reset(u,id);
      return false;
   }
   /* Module set_number handles level-only changes without clearing
    * accumulated spectrum; frequency/tolerance changes rebuild internally. */
   u->tone_effective_hz=(float)values[0];
   u->tone_effective_minimum_dbfs=(float)values[1];
   u->tone_effective_tolerance=(float)values[2];
   u->tone_effective_purity=u->info.tone_minimum_purity;
   return true;
}
static bool util_reaches(unsigned current, unsigned target, unsigned depth) {
   if (current == target) {
      return true;
   }
   if (depth > RR_AUDIO_UTILITY_MAX) {
      return true;
   }
   char id[64], second[64];
   util_id(current, id, sizeof(id));
   g_snprintf(second, sizeof(second), "proc.utility.%u.B", current);
   for (unsigned s = 1; s <= RR_AUDIO_UTILITY_MAX; s++) {
      const utility_t *u = &utilities[s - 1];
      if (!u->info.active) {
         continue;
      }
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (u->mix_masks[j] && (!strcmp(u->mix_sources[j], id) || !strcmp(u->mix_sources[j], second))) {
            if (util_reaches(s, target, depth + 1)) {
               return true;
            }
         }
      }
      if (!strcmp(u->info.source_a, id) || !strcmp(u->info.source_b, id) || !strcmp(u->info.source_a, second) || !strcmp(u->info.source_b, second)) {
         if (util_reaches(s, target, depth + 1)) {
            return true;
         }
      }
   }
   return false;
}
/* The engine callback runs on its own clock. Hand off bounded PCM to
 * the core timer; never enter graph routing from the mixer thread. */
static void util_mix_output(const int16_t *pcm, size_t frames, void *user) {
   utility_t *u = user;
   if (g_atomic_int_get(&u->mix_rate_swapping))
      return;
   g_mutex_lock(&u->mix_lock);
   if (g_atomic_int_get(&u->mix_rate_swapping)) {
      g_mutex_unlock(&u->mix_lock);
      return;
   }
   size_t n = MIN(frames, (size_t)960);
   for (size_t i = 0; i < n; i++) {
      u->mix_pcm[0][i] = pcm[2 * i];
      u->mix_pcm[1][i] = pcm[2 * i + 1];
   }
   u->mix_frames = n;
   u->mix_ready = true;
   g_mutex_unlock(&u->mix_lock);
}
static void util_mix_close(utility_t *u) {
   if (!u->mixer) {
      return;
   }
   rr_audio_engine_free(u->mixer);
   u->mixer = NULL;
   g_mutex_clear(&u->mix_lock);
}
static int util_listener_index(const utility_t *u, const char *id) {
   if (!u || !id || !*id) {
      return -1;
   }
   for (unsigned i = 0; i < RR_AUDIO_MIX_INPUT_MAX; i++) {
      if (u->mix_masks[i] && !strcmp(u->mix_sources[i], id)) {
         return (int)i;
      }
   }
   return -1;
}
static bool util_listener_has(const utility_t *u, const char *id) {
   return id && (!*id || util_listener_index(u, id) >= 0);
}
static void util_listener_flush(utility_t *u) {
   if (!u || !u->mixer) {
      return;
   }
   for (unsigned i = 0; i < RR_AUDIO_MIX_INPUT_MAX; i++) {
      if (u->mix_masks[i]) {
         rr_audio_engine_remove_stream(u->mixer, u->mix_sources[i]);
      }
   }
}
static bool util_listener_choose(utility_t *u, const char *id) {
   if (!u || (u->info.kind != 'E' && u->info.kind != 'P') || !util_listener_has(u, id)) {
      return false;
   }
   if (!strcmp(u->info.selected_source, id)) {
      return false;
   }
   util_listener_flush(u);
   g_strlcpy(u->info.selected_source, id, sizeof(u->info.selected_source));
   event_emit("client.audio.route.changed", NULL, NULL);
   return true;
}
static void util_listener_save_checked(unsigned slot, utility_t *u, unsigned index) {
   if (utility_restoring || !u || index >= RR_AUDIO_MIX_INPUT_MAX) {
      return;
   }
   char name[32], value[80];
   g_snprintf(name, sizeof(name), "enabled.%u", index);
   if (!u->mix_masks[index]) {
      util_save(slot, name, "");
   } else {
      g_snprintf(value, sizeof(value), "%u:%s", u->mix_checked[index] ? 1u : 0u, u->mix_sources[index]);
      util_save(slot, name, value);
   }
}
static void util_listener_autofollow(void) {
   static gint64 last_scan_us;
   gint64 now = g_get_monotonic_time();
   if (now - last_scan_us < 200000) {
      return;
   }
   last_scan_us = now;
   bool enabled = false;
   for (unsigned i = 0; i < RR_AUDIO_UTILITY_MAX; i++) {
      const utility_t *u = &utilities[i];
      if (!u->info.active || u->info.kind != 'E' || !u->info.auto_follow) {
         continue;
      }
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (u->mix_masks[j]) {
            enabled = true;
            break;
         }
      }
      if (enabled) {
         break;
      }
   }
   /* An autoloaded but unconnected listener must not inventory every
    * receiver continuously. There is no selection to update yet. */
   if (!enabled) {
      return;
   }
   struct rrclient_rx_stream streams[128] = {0};
   size_t count = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));
   const char *active = "";
   for (size_t i = 0; i < count; i++) {
      if (streams[i].active_rx) {
         active = streams[i].id;
         break;
      }
   }
   for (unsigned i = 0; i < RR_AUDIO_UTILITY_MAX; i++) {
      utility_t *u = &utilities[i];
      if (!u->info.active || u->info.kind != 'E' || !u->info.auto_follow) {
         continue;
      }
      util_listener_choose(u, util_listener_has(u, active) ? active : "");
   }
}
static guint64 utility_applied_serial;
#define UTILITY_PROPERTY_ACTION "routing.utility.property.set"
#define UTILITY_PROPERTY_SIGNATURE "(usd)"
static rr_event_token_t utility_macro_token;

static void utility_confirmed_emit(const rr_audio_utility_request_t *r) {
   ++utility_applied_serial;
   event_emit_message(&(rr_event_message_t){.name = RR_AUDIO_UTILITY_APPLIED_EVENT,
      .payload = r, .length = sizeof(*r)});
}
static guint64 utility_graph_edit_revision;
static float util_control(utility_t *u);
static unsigned util_auto_input_rate(utility_t *u) {
   if (!u->info.source_a[0]) return 0;
   const gint observed = g_atomic_int_get(&u->auto_input_packet_rate);
   return observed > 0 ? (unsigned)observed : recorder_source_rate(u->info.source_a);
}
/* Changing a live native Beep Buster clock is a transactional graph edit:
 * keep its ID, saved wires, controls and stream route. Quiesce producer PCM
 * before replacing its output format and module generation/instance. */
static bool util_native_rate_set(unsigned slot,float requested) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !isfinite(requested))
      return false;
   utility_t *u=&utilities[slot-1];
   if(!u->info.active || !strchr("FGSLVCYlbh",u->info.kind))return false;
   const bool automatic=requested==0.f;
   unsigned rate=automatic ?
      util_auto_input_rate(u) : (unsigned)requested;
   if(automatic && !rate)
      rate=u->info.rate_hz; /* Offline Auto retains last configured clock. */
   if(rate!=16000 && rate!=44100 && rate!=48000)return false;
   if(!automatic && (float)rate!=requested)return false;
   if(rate==u->info.rate_hz) {
      u->info.rate_auto=automatic;
      if(automatic)util_save(slot,"rate","auto");
      else util_save_num(slot,"rate",(float)rate);
      return true;
   }
   char id[64];
   util_id(slot,id,sizeof(id));
   audio_pcm_source_epoch_begin();
   if(!pb_suspend(NULL)) {
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s rate change deferred: active TX or PCM module callback",id);
      return false;
   }
   rrpb_lease *new_lease=NULL;
   void *new_instance=NULL;
   if(pb_registry) {
      const char *type=pb_slots[slot-1].type_id;
      if(type) {
         new_lease=rrpb_registry_acquire(pb_registry,type);
         const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(new_lease);
         const rr_block_plugin_instance_v1_t cfg={id,rate,1};
         if(api && api->create)new_instance=api->create(type,&cfg);
      }
   }
   if(!new_instance) {
      rrpb_lease_release(new_lease);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s cannot change to %u Hz: no compatible native DSP module",id,rate);
      return false;
   }
   const unsigned old_rate=u->info.rate_hz;
   /* Source clock mismatches remain inactive cables; no hidden resampler.
    * The stream and module clocks change inside the PCM epoch barrier. */
   u->info.rate_hz=rate;
   const rr_pcm_stream_format_t fmt={rate,1,RR_PCM_S16LE};
   if(!audio_local_rx_start_format(id,&fmt)) {
      u->info.rate_hz=old_rate;
      rrpb_lease_runtime(new_lease)->destroy(new_instance);
      rrpb_lease_release(new_lease);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s could not publish %u Hz output; retaining original clock",id,rate);
      return false;
   }
   g_mutex_lock(&u->input_src_lock);
   rr_ag_rate_transition_t *old_converter=u->input_src[0];
   u->input_src[0]=NULL;
   u->input_src_rate[0]=0;
   g_mutex_unlock(&u->input_src_lock);
   rr_audio_graph_rate_transition_free(old_converter);
   rrpb_live_block *live=&pb_slots[slot-1];
   if(live->lease && live->instance) {
      const rr_block_plugin_api_v1_t *old=rrpb_lease_runtime(live->lease);
      if(old)old->destroy(live->instance);
   }
   rrpb_lease_release(live->lease);
   live->lease=new_lease;
   live->instance=new_instance;
   live->config=(rr_block_plugin_instance_v1_t){pb_ids[slot-1],rate,1};
   pb_resume(NULL);
   if(u->info.kind=='F') {
      util_notch_clear_telemetry(&u->info);
      u->notch_input_us=u->notch_updated_us=0;
   }
   if(rr_audio_utility_filter(u->info.kind))u->filter_updated_us=0;
   u->info.rate_auto=automatic;
   if(automatic)util_save(slot,"rate","auto");
   else util_save_num(slot,"rate",(float)rate);
   audio_pcm_source_epoch_end();
   Log(LOG_INFO,"audio.graph.rate",
       "%s native DSP PCM clock %u -> %u Hz (%s), saved graph identity unchanged",
       id,old_rate,rate,automatic?"Auto":"fixed");
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
/* Stage a replacement oscillator before changing the registered PCM clock.
 * Retain the utility ID, control bindings and authored graph wires. */
static bool util_generator_rate_set(unsigned slot, float requested) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || !isfinite(requested) ||
       (requested != 16000.f && requested != 44100.f && requested != 48000.f))
      return false;
   utility_t *u = &utilities[slot - 1];
   if (!u->info.active || !rr_audio_utility_testgen(u->info.kind))
      return false;
   const unsigned rate = (unsigned)requested;
   if (rate == u->info.rate_hz)
      return true;
   if (!util_generator_params_valid(u->info.generator_params, rate))
      return false;
   const char *type = pb_gen_type(u->info.kind);
   if (!pb_registry || !type)
      return false;
   char id[64];
   util_id(slot, id, sizeof(id));
   audio_pcm_source_epoch_begin();
   if (!pb_suspend(NULL)) {
      audio_pcm_source_epoch_end();
      Log(LOG_WARN, "audio.graph.rate",
          "%s generator rate change deferred: TX or PCM callback", id);
      return false;
   }
   rrpb_lease *new_lease = rrpb_registry_acquire(pb_registry, type);
   const rrpb_generator_api_v1 *api = rrpb_lease_generator(new_lease);
   void *new_instance = api && api->supports(type) ?
      api->create(type,rate,1,slot*UINT32_C(2654435761)) : NULL;
   const double *p = u->info.generator_params;
   if (new_instance && !api->configure(new_instance,p[0],p[1],p[2],p[3],p[4])) {
      api->destroy(new_instance);
      new_instance = NULL;
   }
   if (!new_instance) {
      rrpb_lease_release(new_lease);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN, "audio.graph.rate",
          "%s no compatible generator at %u Hz; retaining old instance", id, rate);
      return false;
   }
   const rr_pcm_stream_format_t format={rate,1,RR_PCM_S16LE};
   if (!audio_local_rx_start_format(id,&format)) {
      api->destroy(new_instance);
      rrpb_lease_release(new_lease);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN, "audio.graph.rate",
          "%s generator stream rejected %u Hz; retaining original clock", id, rate);
      return false;
   }
   const unsigned old_rate=u->info.rate_hz;
   rrpb_lease *old_lease=pb_gen_lease[slot-1];
   void *old_instance=pb_gen_instance[slot-1];
   pb_gen_lease[slot-1]=new_lease;
   pb_gen_instance[slot-1]=new_instance;
   u->info.rate_hz=rate;
   const rrpb_generator_api_v1 *old_api=rrpb_lease_generator(old_lease);
   if(old_api && old_instance)
      old_api->destroy(old_instance);
   rrpb_lease_release(old_lease);
   pb_resume(NULL);
   u->info.rate_auto=false;
   util_save_num(slot,"rate",(float)rate);
   audio_pcm_source_epoch_end();
   Log(LOG_INFO,"audio.graph.rate",
       "%s generator clock %u -> %u Hz; ID and wires retained",
       id,old_rate,rate);
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
/* Re-clock the main output and all eight outlet identities as one
 * transaction; no partial rate changes or hidden DSP fallbacks. */
static bool util_output_switch_rate_set(unsigned slot,float requested) {
   if (!slot || slot>RR_AUDIO_UTILITY_MAX || !isfinite(requested))
      return false;
   utility_t *u=&utilities[slot-1];
   if (!u->info.active || u->info.kind!='Z')
      return false;
   const bool automatic=requested==0.f;
   unsigned rate=automatic ? util_auto_input_rate(u) :
                             (unsigned)requested;
   if (automatic && !rate) rate=u->info.rate_hz;
   if ((rate!=16000 && rate!=44100 && rate!=48000) ||
       (!automatic && (float)rate!=requested))
      return false;
   if (rate==u->info.rate_hz) {
      u->info.rate_auto=automatic;
      if (automatic) util_save(slot,"rate","auto");
      else util_save_num(slot,"rate",(float)rate);
      return true;
   }
   if (!pb_registry || u->info.tx_mask)
      return false;
   const pb_utility_module_desc_t *desc=pb_utility_module('Z');
   if (!desc || desc->family!=PB_UTILITY_MODULE_MULTIPORT)
      return false;
   char names[RR_AUDIO_SWITCH_OUTPUT_MAX+1][64]={{0}};
   const char *ids[RR_AUDIO_SWITCH_OUTPUT_MAX+1]={0};
   util_id(slot,names[0],sizeof(names[0]));
   ids[0]=names[0];
   for (unsigned i=1;i<=RR_AUDIO_SWITCH_OUTPUT_MAX;i++) {
      if (!rr_audio_utility_switch_output_id(slot,i,names[i],sizeof(names[i])))
         return false;
      ids[i]=names[i];
   }
   audio_pcm_source_epoch_begin();
   if (!pb_suspend(NULL)) {
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s switch retune deferred: active TX/PTT or PCM callback",ids[0]);
      return false;
   }
   rrpb_lease *candidate=rrpb_registry_acquire(pb_registry,desc->type_id);
   const rrpb_pcm_multiport_api_v1_t *api=rrpb_lease_multiport(candidate);
   const rr_block_plugin_instance_v1_t cfg={ids[0],rate,1};
   void *instance=api && api->create ? api->create(desc->type_id,&cfg) : NULL;
   if (!instance) {
      rrpb_lease_release(candidate);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s no multiport provider at %u Hz; old clock retained",ids[0],rate);
      return false;
   }
   if (!audio_local_rx_reclock_group(ids,RR_AUDIO_SWITCH_OUTPUT_MAX+1,rate)) {
      api->destroy(instance);
      rrpb_lease_release(candidate);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s outlet group refused %u Hz; no partial clock update",ids[0],rate);
      return false;
   }
   const unsigned previous=u->info.rate_hz;
   rrpb_lease *old_lease=pb_switch_lease[slot-1];
   void *old_instance=pb_switch_instance[slot-1];
   pb_switch_lease[slot-1]=candidate;
   pb_switch_instance[slot-1]=instance;
   u->info.rate_hz=rate;
   /* Auto's old input converter was staged for the former clock.
    * Once the group publishes its native producer rate, retire that
    * converter and its synthetic graph node without touching saved wires. */
   g_mutex_lock(&u->input_src_lock);
   rr_ag_rate_transition_t *old_converter=u->input_src[0];
   u->input_src[0]=NULL;
   u->input_src_rate[0]=0;
   g_mutex_unlock(&u->input_src_lock);
   rr_audio_graph_rate_transition_free(old_converter);
   const rrpb_pcm_multiport_api_v1_t *old_api=rrpb_lease_multiport(old_lease);
   if (old_api && old_instance) old_api->destroy(old_instance);
   rrpb_lease_release(old_lease);
   pb_resume(NULL);
   u->info.rate_auto=automatic;
   if (automatic) util_save(slot,"rate","auto");
   else util_save_num(slot,"rate",(float)rate);
   audio_pcm_source_epoch_end();
   const rr_pcm_stream_format_t output_format={rate,1,RR_PCM_S16LE};
   for (unsigned i=0;i<RR_AUDIO_SWITCH_OUTPUT_MAX+1;i++)
      rr_audio_utility_source_format_changed(ids[i],&output_format);
   Log(LOG_INFO,"audio.graph.rate",
       "%s switch %u -> %u Hz (%u outlets); graph wiring retained",
       ids[0],previous,rate,(unsigned)RR_AUDIO_SWITCH_OUTPUT_MAX);
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
/* A mixer's native output clock is unambiguous even with multiple
 * inputs: follow the highest supported connected producer rate so an HQ
 * source is not silently reduced to LQ by the mixer. Lower-rate inputs
 * remain legal, explicit mixer inputs. Offline Auto retains its clock. */
static unsigned util_mixer_auto_rate(const utility_t *u) {
   unsigned rate=0;
   if (!u) return 0;
   const unsigned selected = u->info.kind=='J' ?
      (unsigned)constrain(roundf(util_control((utility_t *)u)),0.f,RR_AUDIO_SWITCH_INPUT_MAX) : 0;
   for (unsigned i=0;i<RR_AUDIO_MIX_INPUT_MAX;i++) {
      if (!u->mix_masks[i] || !u->mix_sources[i][0] ||
          (u->info.kind=='J' && selected!=i+1) ||
          ((u->info.kind=='E' || u->info.kind=='P') &&
           (u->info.auto_follow ? strcmp(u->info.selected_source,u->mix_sources[i])!=0 :
                                  !u->mix_checked[i])))
         continue;
      const unsigned offered=recorder_source_rate(u->mix_sources[i]);
      if (offered==16000 || offered==44100 || offered==48000)
         rate=MAX(rate,offered);
   }
   return rate ? rate : u->info.rate_hz;
}
/* A live mixer changes clocks without losing its saved input sockets.
 * Stage all currently registered inputs on a new worker before touching
 * the public PCM outputs. The group migration handles M/P (one outlet)
 * and T/E (two independent L/R outlet streams) atomically. */
static bool util_mixer_rate_set(unsigned slot,float requested) {
   if (!slot || slot>RR_AUDIO_UTILITY_MAX || !isfinite(requested))
      return false;
   utility_t *u=&utilities[slot-1];
   if (!u->info.active || !strchr("MTEPJ",u->info.kind) || !u->mixer ||
       u->info.tx_mask || u->info.generator_mic_src)
      return false;
   const bool automatic=requested==0.f;
   const unsigned rate=automatic ? util_mixer_auto_rate(u) :
                                  (unsigned)requested;
   if ((rate!=16000 && rate!=44100 && rate!=48000) ||
       (!automatic && (float)rate!=requested))
      return false;
   if (rate==u->info.rate_hz) {
      u->info.rate_auto=automatic;
      if (automatic) util_save(slot,"rate","auto");
      else util_save_num(slot,"rate",(float)rate);
      return true;
   }
   char id[64],second[64];
   util_id(slot,id,sizeof(id));
   g_snprintf(second,sizeof(second),"%s.B",id);
   const char *outputs[2]={id,second};
   const unsigned count=(u->info.kind=='T'||u->info.kind=='E') ? 2u : 1u;
   audio_pcm_source_epoch_begin();
   if (!pb_suspend(NULL)) {
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s mixer rate deferred: TX/PTT or PCM callback",id);
      return false;
   }
   rr_audio_engine_t *old=u->mixer;
   rr_audio_engine_t *next=rr_audio_engine_new_rate(rate,util_mix_output,u);
   bool ok=next!=NULL;
   rrpb_lease *module_lease=NULL;
   void *module_instance=NULL;
   const rrpb_pcm_multiport_api_v1_t *module_api=NULL;
   if (ok && u->info.kind=='J') {
      const pb_utility_module_desc_t *desc=pb_utility_module('J');
      if (desc && pb_registry) {
         module_lease=rrpb_registry_acquire(pb_registry,desc->type_id);
         module_api=rrpb_lease_multiport(module_lease);
         const rr_block_plugin_instance_v1_t cfg={id,rate,1};
         if (module_api && module_api->create)
            module_instance=module_api->create(desc->type_id,&cfg);
      }
      ok=module_instance!=NULL;
   }
   for (unsigned i=0;ok && i<RR_AUDIO_MIX_INPUT_MAX;i++) {
      if (!u->mix_masks[i] || !u->mix_sources[i][0])
         continue;
      rr_pcm_stream_format_t fmt={0};
      if (!rr_audio_engine_stream_format(old,u->mix_sources[i],&fmt))
         continue; /* Preserve a disconnected cable without activating it. */
      const unsigned mask=u->mix_masks[i];
      ok=rr_audio_engine_add_stream_format(next,u->mix_sources[i],&fmt) &&
         rr_audio_engine_route(next,u->mix_sources[i],
                               mask==3 ? 'S' : mask==2 ? 'R' : 'L');
   }
   /* Starting a candidate is fallible: do it before changing any published
    * stream. Both workers' callbacks remain suppressed until commit. */
   if (ok && u->mixer_running) {
      g_atomic_int_set(&u->mix_rate_swapping,1);
      ok=rr_audio_engine_start(next);
   }
   if (ok)
      ok=audio_local_rx_reclock_group(outputs,count,rate);
   if (!ok) {
      if (next) rr_audio_engine_free(next);
      if (module_instance && module_api) module_api->destroy(module_instance);
      rrpb_lease_release(module_lease);
      g_atomic_int_set(&u->mix_rate_swapping,0);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s mixer %u Hz rejected; old worker and graph unchanged",id,rate);
      return false;
   }
   const unsigned previous=u->info.rate_hz;
   u->mixer=next;
   u->info.rate_hz=rate;
   if (u->info.kind=='J') {
      rrpb_lease *old_lease=pb_switch_lease[slot-1];
      void *old_instance=pb_switch_instance[slot-1];
      pb_switch_lease[slot-1]=module_lease;
      pb_switch_instance[slot-1]=module_instance;
      const rrpb_pcm_multiport_api_v1_t *old_api=rrpb_lease_multiport(old_lease);
      if (old_api && old_instance) old_api->destroy(old_instance);
      rrpb_lease_release(old_lease);
   }
   rr_audio_engine_free(old);
   g_mutex_lock(&u->mix_lock);
   u->mix_ready=false;
   u->mix_frames=0;
   g_mutex_unlock(&u->mix_lock);
   g_atomic_int_set(&u->mix_rate_swapping,0);
   pb_resume(NULL);
   u->info.rate_auto=automatic;
   if (automatic) util_save(slot,"rate","auto");
   else util_save_num(slot,"rate",(float)rate);
   audio_pcm_source_epoch_end();
   const rr_pcm_stream_format_t output_format={rate,1,RR_PCM_S16LE};
   for (unsigned i=0;i<count;i++)
      rr_audio_utility_source_format_changed(outputs[i],&output_format);
   Log(LOG_INFO,"audio.graph.rate",
       "%s mixer clock %u -> %u Hz (%u PCM outlets), saved wires retained",
       id,previous,rate,count);
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
/* Change a standalone CNG output clock without replacing its graph node.
 * Stage the native replacement before touching the live PCM stream. */
static bool util_noise_rate_set(unsigned slot,float requested) {
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !isfinite(requested) ||
      (requested!=16000.f && requested!=44100.f && requested!=48000.f))
      return false;
   utility_t *u=&utilities[slot-1];
   if(!u->info.active || u->info.kind!='N')return false;
   const unsigned rate=(unsigned)requested;
   if(rate==u->info.rate_hz)return true;
   char id[64];
   util_id(slot,id,sizeof(id));
   audio_pcm_source_epoch_begin();
   if(!pb_suspend(NULL)) {
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s CNG clock change deferred: TX or PCM module callback",id);
      return false;
   }
   rrpb_lease *replacement=NULL;
   void *instance=NULL;
   if(pb_registry) {
      replacement=rrpb_registry_acquire(pb_registry,
                                        "rr-core:audio/noise-source");
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(replacement);
      const rr_block_plugin_instance_v1_t cfg={id,rate,1};
      if(api && api->create && api->set_number) {
         instance=api->create("rr-core:audio/noise-source",&cfg);
         if(instance && !api->set_number(instance,"level_db",u->info.value)) {
            api->destroy(instance);
            instance=NULL;
         }
      }
   }
   if(!instance) {
      rrpb_lease_release(replacement);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s CNG %u Hz not installed; retaining old clock",id,rate);
      return false;
   }
   const rr_pcm_stream_format_t format={rate,1,RR_PCM_S16LE};
   if(!audio_local_rx_start_format(id,&format)) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(replacement);
      if(api)api->destroy(instance);
      rrpb_lease_release(replacement);
      pb_resume(NULL);
      audio_pcm_source_epoch_end();
      Log(LOG_WARN,"audio.graph.rate",
          "%s CNG output refused %u Hz; old clock retained",id,rate);
      return false;
   }
   const unsigned old=u->info.rate_hz;
   rrpb_live_block *live=&pb_slots[slot-1];
   if(live->lease && live->instance) {
      const rr_block_plugin_api_v1_t *api=rrpb_lease_runtime(live->lease);
      if(api)api->destroy(live->instance);
   }
   rrpb_lease_release(live->lease);
   live->lease=replacement;
   live->instance=instance;
   live->type_id="rr-core:audio/noise-source";
   live->config=(rr_block_plugin_instance_v1_t){pb_ids[slot-1],rate,1};
   pb_resume(NULL);
   u->info.rate_hz=rate;
   u->info.rate_auto=false;
   util_save_num(slot,"rate",(float)rate);
   audio_pcm_source_epoch_end();
   Log(LOG_INFO,"audio.graph.rate",
       "%s CNG clock %u -> %u Hz; graph identity and cables preserved",
       id,old,rate);
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
static void util_apply(const rr_audio_utility_request_t *r) {
   if (!r) {
      return;
   }
   /* a = insert an explicit rate converter and connect its two cables.
    * Only the core creates the worker and binds its registered output.
    * A failed create/input must never replace a destination's old cable. */
   if (r->action == 'a') {
      if (!r->slot || r->slot > RR_AUDIO_UTILITY_MAX ||
          utilities[r->slot - 1].info.active ||
          !memchr(r->source, 0, sizeof(r->source)) ||
          !memchr(r->destination, 0, sizeof(r->destination)) ||
          (r->value != 16000.f && r->value != 44100.f && r->value != 48000.f) ||
          (r->route != 't' && r->route != 'o' && r->route != 'x' &&
           r->route != 'i' && r->route != 'j') ||
          r->port_id > 2 || (r->route == 'x' && r->port_id > 1)) {
         return;
      }
      const unsigned rate = (unsigned)r->value;
      const unsigned input = audio_modem_capture_source_rate(r->source);
      if (!input || input == rate) {
         return;
      }
      const bool tx = !strcmp(r->destination, rate == 16000 ? "local.mix.tx.lq" : "local.mix.tx.hq");
      const bool rx = !strcmp(r->destination, rate == 16000 ? "local.mix.rx.lq" : "local.mix.rx.hq");
      const bool room = g_str_has_prefix(r->destination, "room.audio.") &&
         g_str_has_suffix(r->destination, rate == 16000 ? ".transport.lq" : ".transport.hq");
      unsigned target_slot = 0;
      char tail = 0;
      const bool to_utility = r->route == 'i' || r->route == 'j';
      if (to_utility) {
         if (sscanf(r->destination, "proc.utility.%u%c", &target_slot, &tail) != 1 ||
             !target_slot || target_slot > RR_AUDIO_UTILITY_MAX ||
             target_slot == r->slot) {
            return;
         }
         const utility_t *target = &utilities[target_slot - 1];
         if (!target->info.active || target->info.rate_hz != rate ||
             target->info.kind == 'R' ||
             !(rr_audio_utility_port_mask(target->info.kind) &
               (r->route == 'i' ? RR_UTILITY_IN_A : RR_UTILITY_IN_B))) {
            return;
         }
         unsigned parent = 0;
         if (sscanf(r->source, "proc.utility.%u", &parent) == 1 &&
             parent && parent <= RR_AUDIO_UTILITY_MAX &&
             util_reaches(target_slot, parent, 0)) {
            Log(LOG_WARN, "audio.graph.rate",
                "Cannot insert resampler from %s to %s: PCM feedback loop",
                r->source, r->destination);
            return;
         }
      }
      if ((r->route == 't' && !tx) || (r->route == 'o' && !rx) ||
          (r->route == 'x' && !room)) {
         return;
      }
      utility_t *fresh = &utilities[r->slot - 1];
      rr_audio_utility_request_t add = {.action = 'A', .slot = r->slot, .kind = 'R', .value = (float)rate};
      util_apply(&add);
      if (!fresh->info.active || fresh->info.kind != 'R' || fresh->info.rate_hz != rate) {
         Log(LOG_WARN, "audio.graph.rate", "Could not create explicit %u -> %u Hz resampler for %s", input, rate, r->destination);
         return;
      }
      rr_audio_utility_request_t wire = {.action = 'I', .slot = r->slot};
      g_strlcpy(wire.source, r->source, sizeof(wire.source));
      util_apply(&wire);
      bool ok = fresh->mix_masks[0] && !strcmp(fresh->mix_sources[0], r->source);
      if (ok && r->route == 'x') {
         char id[64];
         util_id(r->slot, id, sizeof(id));
         rr_roomtx_request_bind_port(r->destination, id, 0, r->port_id);
      } else if (ok && to_utility) {
         char id[64];
         util_id(r->slot, id, sizeof(id));
         wire = (rr_audio_utility_request_t){
            .action = r->route == 'i' ? 'I' : 'J', .slot = target_slot};
         g_strlcpy(wire.source, id, sizeof(wire.source));
         util_apply(&wire);
         const utility_t *target = &utilities[target_slot - 1];
         ok = false;
         if (target->mixer) {
            const unsigned bit = r->route == 'j' && target->info.kind == 'T' ? 2u : 1u;
            for (unsigned i = 0; i < RR_AUDIO_MIX_INPUT_MAX; i++) {
               if ((target->mix_masks[i] & bit) && !strcmp(target->mix_sources[i], id)) {
                  ok = true;
                  break;
               }
            }
         } else {
            ok = !strcmp(r->route == 'i' ? target->info.source_a : target->info.source_b, id);
         }
      } else if (ok) {
         wire = (rr_audio_utility_request_t){.action = r->route, .slot = r->slot, .value = 1.f, .port_id = r->port_id};
         if (r->port_id == 2) {
            wire.port_id = 0;
            util_apply(&wire);
            wire.port_id = 1;
         }
         util_apply(&wire);
         const unsigned want = r->port_id == 2 ? 3u : 1u << r->port_id;
         const unsigned actual = r->route == 't' ? fresh->info.tx_mask :
            fresh->info.route == 'S' ? 3u : fresh->info.route == 'L' ? 1u :
            fresh->info.route == 'R' ? 2u : 0u;
         ok = (actual & want) == want;
      }
      if (!ok) {
         util_apply(&(rr_audio_utility_request_t){.action = 'D', .slot = r->slot});
         Log(LOG_WARN, "audio.graph.rate", "Could not connect explicit %u -> %u Hz resampler: %s -> %s",
             input, rate, r->source, r->destination);
      }
      return;
   }
   /* B = clone a utility's CONFIGURATION as an independent instance.
    * The core thread validates and allocates it atomically. Never copy
    * source_a/source_b/control, mixer memberships, output routes or timers. */
   if (r->action == 'B') {
      unsigned source_slot = 0;
      char tail = 0;
      if (sscanf(r->source, "proc.utility.%u%c", &source_slot, &tail) != 1 || !source_slot || source_slot > RR_AUDIO_UTILITY_MAX ||
          !utilities[source_slot - 1].info.active) {
         return;
      }
      unsigned destination = r->slot;
      if (!destination) {
         for (unsigned i = 1; i <= RR_AUDIO_UTILITY_MAX; i++) {
            if (!utilities[i - 1].info.active) {
               destination = i;
               break;
            }
         }
      }
      if (!destination || destination > RR_AUDIO_UTILITY_MAX || utilities[destination - 1].info.active) {
         return;
      }
      rr_audio_utility_info_t original = utilities[source_slot - 1].info;
      rr_audio_utility_request_t child = {
         .action = 'A', .slot = destination, .kind = original.kind, .value = original.rate_auto ? 0.f : (float)original.rate_hz};
      util_apply(&child);
      if (!utilities[destination - 1].info.active) {
         return;
      }
      /* Parameter updates all go through the normal validated setter so
       * DSP state and persistence match; none can create a connection. */
      rr_audio_utility_request_t prop = {.action = 'P', .slot = destination};
#define CLONE_PROP(name, val)                                                                                                                                  \
   do {                                                                                                                                                        \
      g_strlcpy(prop.property, (name), sizeof(prop.property));                                                                                                 \
      prop.value = (float)(val);                                                                                                                               \
      util_apply(&prop);                                                                                                                                       \
   } while (0)
      if (rr_audio_utility_testgen(original.kind)) {
         CLONE_PROP("generator_level", original.generator_params[0] * 100.);
         CLONE_PROP("generator_frequency", original.generator_params[1]);
         CLONE_PROP("generator_second", original.generator_params[2]);
         CLONE_PROP("generator_end", original.generator_params[3]);
         CLONE_PROP("generator_seconds", original.generator_params[4]);
      } else if (rr_audio_utility_filter(original.kind)) {
         CLONE_PROP("filter_hz", original.filter_hz);
         CLONE_PROP("filter_q", original.filter_q);
      } else if (original.kind == 'Y') {
         CLONE_PROP("tone_hz", original.tone_hz);
         CLONE_PROP("tone_tolerance_hz", original.tone_tolerance_hz);
         CLONE_PROP("tone_minimum_dbfs", original.tone_minimum_dbfs);
         CLONE_PROP("tone_minimum_purity", original.tone_minimum_purity);
      } else if (original.kind == 'F') {
         CLONE_PROP("reduction_db", original.reduction_db);
         CLONE_PROP("sensitivity", original.sensitivity);
         CLONE_PROP("notch_cw_enabled", original.notch_cw_enabled);
         CLONE_PROP("notch_carrier_enabled", original.notch_carrier_enabled);
         CLONE_PROP("notch_cw_detect_ms", original.notch_cw_detect_ms);
         CLONE_PROP("notch_carrier_detect_ms", original.notch_carrier_detect_ms);
         CLONE_PROP("notch_max_cw", original.notch_max_cw);
         CLONE_PROP("notch_max_carriers", original.notch_max_carriers);
         CLONE_PROP("notch_cw_tail_ms", original.notch_cw_tail_ms);
         CLONE_PROP("notch_carrier_tail_ms", original.notch_carrier_tail_ms);
      } else if (original.kind == 'L') {
         CLONE_PROP("ceiling", original.threshold);
         CLONE_PROP("mode", original.limiter_mode);
      } else if (original.kind == 'N' || original.kind == 'C') {
         CLONE_PROP("level", original.value);
      } else if (original.kind == 'W' || original.kind == 'D' || original.kind == 'Z' || original.kind == 'J') {
         CLONE_PROP("select", original.value);
      } else {
         CLONE_PROP("threshold", original.threshold);
      }
      CLONE_PROP("offset", original.offset);
      CLONE_PROP("adaptive", original.adaptive);
      CLONE_PROP("comfort", original.comfort);
#undef CLONE_PROP
      if (original.muted_pcm) {
         util_apply(&(rr_audio_utility_request_t){.action = 'U', .slot = destination, .value = 1.f});
      }
      if (original.kind == 'E' && !original.auto_follow) {
         util_apply(&(rr_audio_utility_request_t){.action = 'F', .slot = destination, .value = 0.f});
      }
      return;
   }
   gint64 edit_started = g_get_monotonic_time();
   unsigned slot = r->slot;
   if (r->action == 'A' && slot == 0) {
      for (unsigned i = 1; i <= RR_AUDIO_UTILITY_MAX; i++) {
         if (!utilities[i - 1].info.active) {
            slot = i;
            break;
         }
      }
   }
   if (!slot || slot > RR_AUDIO_UTILITY_MAX) {
      return;
   }
   utility_t *u = &utilities[slot - 1];
   /* The core owns endpoint resolution, including queued create->wire.
    * No display string is involved. Adapt to existing DSP wiring actions
    * until all source endpoints have their own typed socket IDs. */
   rr_audio_utility_request_t resolved;
   if (r->action == 'H') {
      if (!u->info.active || u->info.kind != 'Y' ||
          (r->value != 0.f && r->value != 1.f)) {
         return;
      }
      const unsigned k = r->port_id == RR_UTILITY_TONE_FREQ ? 0 :
                         r->port_id == RR_UTILITY_TONE_THRESH ? 1 :
                         r->port_id == RR_UTILITY_TONE_TOL ? 2 : 3;
      if (k >= 3) {
         return;
      }
      /* Never make a connected cable invisible. The user must remove
       * that wire explicitly before hiding its endpoint. */
      if (!r->value && u->info.tone_sources[k][0]) {
         Log(LOG_WARN, "audio.graph.edit",
             "Cannot hide Tone Detector pin %u: disconnect its control cable first",
             r->port_id);
         return;
      }
      char key[96];
      g_snprintf(key, sizeof(key), "audio.utility.%u.pin.%u.visible",
                 slot, r->port_id);
      if (rrclient_database_setting_set(key,
                                        r->value ? "true" : "false")) {
         if (!utility_restoring) {
            utility_confirmed_emit(r);
         }
         event_emit("client.audio.route.changed", NULL, NULL);
      }
      return;
   }
   if (r->action == 'W') {
      if (!u->info.active || !memchr(r->source, 0, sizeof(r->source)) ||
          !(rr_audio_utility_port_mask(u->info.kind) & r->port_id) ||
          (r->value != 0.f && r->value != 1.f) ||
          (r->value == 1.f &&
           !rr_audio_utility_pin_exposed(slot, r->port_id))) {
         return;
      }
      if (rr_audio_utility_testgen(u->info.kind) && r->port_id >= RR_UTILITY_GENERATOR_LEVEL) {
         unsigned k = 0;
         while (k < 5 && (RR_UTILITY_GENERATOR_LEVEL << k) != r->port_id) {
            k++;
         }
         if (k == 5 || (r->value == 1.f && (!g_str_has_prefix(r->source, "control.") || !r->source[8])) ||
             (r->value == 0.f && r->source[0] && strcmp(r->source, u->info.generator_sources[k]))) {
            return;
         }
         g_strlcpy(u->info.generator_sources[k], r->value == 1.f ? r->source : "", 64);
         util_save(slot, generator_binding_keys[k], u->info.generator_sources[k]);
         if (!utility_restoring) {
            utility_confirmed_emit(r);
         }
         event_emit("client.audio.route.changed", NULL, NULL);
         return;
      }
      if (rr_audio_utility_filter(u->info.kind) && (r->port_id == RR_UTILITY_FILTER_FREQ || r->port_id == RR_UTILITY_FILTER_Q)) {
         unsigned k = r->port_id == RR_UTILITY_FILTER_FREQ ? 0 : 1;
         if ((r->value == 1.f && (!g_str_has_prefix(r->source, "control.") || !r->source[8])) ||
             (r->value == 0.f && r->source[0] && strcmp(r->source, u->info.filter_sources[k]))) {
            return;
         }
         g_strlcpy(u->info.filter_sources[k], r->value == 1.f ? r->source : "", 64);
         util_save(slot, filter_binding_keys[k], u->info.filter_sources[k]);
         if (!utility_restoring) {
            utility_confirmed_emit(r);
         }
         event_emit("client.audio.route.changed", NULL, NULL);
         return;
      }
      if (u->info.kind == 'Y' && (r->port_id == RR_UTILITY_TONE_FREQ ||
          r->port_id == RR_UTILITY_TONE_THRESH || r->port_id == RR_UTILITY_TONE_TOL)) {
         const unsigned k = r->port_id == RR_UTILITY_TONE_FREQ ? 0 : r->port_id == RR_UTILITY_TONE_THRESH ? 1 : 2;
         if (r->value == 1.f && (!g_str_has_prefix(r->source, "control.") || !r->source[8])) {
            return;
         }
         if (r->value == 0.f && r->source[0] && strcmp(r->source, u->info.tone_sources[k])) {
            return;
         }
         g_strlcpy(u->info.tone_sources[k], r->value == 1.f ? r->source : "", 64);
         util_save(slot, tone_binding_keys[k], u->info.tone_sources[k]);
         char id[64];
         util_id(slot, id, sizeof(id));
         util_tone_reset(u, id);
         if (!utility_restoring) {
            utility_confirmed_emit(r);
         }
         event_emit("client.audio.route.changed", NULL, NULL);
         return;
      }
      if (u->info.kind == 'F' && r->port_id == RR_UTILITY_SENSITIVITY) {
         if ((r->value == 1.f && !g_str_has_prefix(r->source, "control.")) ||
             (r->value == 0.f && r->source[0] && strcmp(r->source,u->info.sensitivity_source))) return;
         g_strlcpy(u->info.sensitivity_source,r->value == 1.f ? r->source : "",sizeof(u->info.sensitivity_source));
         util_save(slot,"sensitivity_source",u->info.sensitivity_source);
         if (!utility_restoring) utility_confirmed_emit(r);
         event_emit("client.audio.route.changed",NULL,NULL);
         return;
      }
      if (u->info.kind == 'F' && r->port_id == RR_UTILITY_BYPASS) {
         if ((r->value == 1.f && !r->source[0]) ||
             (r->value == 0.f && r->source[0] && strcmp(r->source,u->info.bypass_source))) return;
         g_strlcpy(u->info.bypass_source,r->value == 1.f ? r->source : "",sizeof(u->info.bypass_source));
         util_save(slot,"bypass_source",u->info.bypass_source);
         if (!utility_restoring) utility_confirmed_emit(r);
         event_emit("client.audio.route.changed",NULL,NULL);
         return;
      }
      resolved = *r;
      switch (r->port_id) {
         case RR_UTILITY_IN_A: resolved.action = 'I'; break;
         case RR_UTILITY_IN_B: resolved.action = 'J'; break;
         case RR_UTILITY_CONTROL:
         case RR_UTILITY_THRESHOLD: resolved.action = 'C'; break;
         default: return;
      }
      if (r->value == 1.f) {
         if (!r->source[0]) {
            return;
         }
      } else if (u->mixer && resolved.action != 'C') {
         if (!r->source[0]) {
            return;
         }
         resolved.action = resolved.action == 'I' ? 'X' : 'Y';
      } else {
         const char *current = resolved.action == 'I' ? u->info.source_a :
                               resolved.action == 'J' ? u->info.source_b : u->info.control;
         if (r->source[0] && strcmp(current, r->source)) {
            return;
         }
         resolved.source[0] = 0;
      }
      r = &resolved;
   }
   char id[64];
   util_id(slot, id, sizeof(id));
   if (r->action == 'A') {
      if (!valid_kind(r->kind) || u->info.active) {
         return;
      }
      unsigned rate = 16000;
      bool auto_rate = (r->kind == RR_UTILITY_AF_VIEW ||
                        r->kind == 'R' || r->kind == 'Z' ||
                        strchr("MTEPJ",r->kind) ||
                        strchr("FGSLVCYlbh",r->kind)) &&
                       r->value == 0.f;
      if (auto_rate) {
         rate = r->kind != 'R' ?
            (r->source[0] ? recorder_source_rate(r->source) : 16000u) :
            audio_hq_rate_hz();
         if(!rate)rate=16000;
      } else if (r->value == 0.f && r->source[0] && r->kind != 'R') {
         /* Native-rate effect at creation: select the producer clock
          * only if this DSP has a real implementation for that rate.
          * The resulting rate is persisted, not silently retuned while
          * the effect is executing. A later clock change uses staged FIR. */
         const unsigned offered = audio_modem_capture_source_rate(r->source);
         const guint8 offered_mask = offered == 48000 ? RR_AG_RATE_48K :
                                     offered == 44100 ? RR_AG_RATE_441K :
                                     offered == 16000 ? RR_AG_RATE_16K : 0;
         if (rr_audio_utility_native_rate_mask(r->kind) & offered_mask)
            rate = offered;
      } else if ((r->kind == RR_UTILITY_AF_VIEW || strchr("FGSLVCWDMTREPYlbh123456ZJN", r->kind)) &&
                 (r->value == 44100.f || r->value == 48000.f)) {
         rate = (unsigned)r->value;
      }
      if (rate != 16000 && rate != 44100 && rate != 48000) {
         return;
      }
      unsigned recorder_channel = 0;
      if (r->kind == RR_UTILITY_RECORDER) {
         unsigned preferred = slot;
         if (utility_restoring) {
            char key[96];
            util_key(key, sizeof(key), slot, "recorder_channel");
            char *saved = rrclient_database_setting_get(key);
            if (saved) {
               preferred = (unsigned)g_ascii_strtoull(saved, NULL, 10);
               g_free(saved);
            }
         }
         recorder_channel = recorder_channel_choose(slot, preferred);
         if (!recorder_channel) {
            Log(LOG_WARN, "audio.recording", "No free recording channel for %s", id);
            return;
         }
         if (recorder_channel != preferred) {
            Log(LOG_WARN, "audio.recording", "%s channel %u occupied; assigned channel %u", id, preferred, recorder_channel);
         }
      }
      const rr_pcm_stream_format_t fmt = {rate, 1, RR_PCM_S16LE};
      if (!rr_audio_utility_radio_view(r->kind) && r->kind != RR_UTILITY_RECORDER) {
         if (!audio_local_rx_start_format(id, &fmt)) {
            return;
         }
         /* A new processor must remain silent until explicitly routed. */
         if (!audio_utility_set_pcm_route(id, 'M')) {
            audio_local_rx_stop(id);
            return;
         }
      } else if (r->kind == RR_UTILITY_AF_VIEW) {
         rr_af_spectrum_forget(id);
      }
      if (r->kind == 'D' || r->kind == 'T' || r->kind == 'E') {
         char second[64];
         g_snprintf(second, sizeof(second), "%s.B", id);
         if (!audio_local_rx_start_format(second, &fmt) || !audio_utility_set_pcm_route(second, 'M')) {
            audio_local_rx_stop(second);
            audio_local_rx_stop(id);
            return;
         }
      }
      if (r->kind == 'Z') {
         /* Fresh switch instances must not inherit routes from a
          * previously deleted switch which reused this slot. A restored
          * instance keeps its saved per-outlet cables. */
         if (!utility_restoring) {
            for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
               char lane[64];
               rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
               char *key = g_strdup_printf("audio.graph.%s.route", lane);
               (void)rrclient_database_setting_set(key, "M");
               g_free(key);
            }
         }
         unsigned ready = 0;
         for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
            char lane[64];
            rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
            if (!audio_local_rx_start_format(lane, &fmt) ||
                !audio_utility_set_pcm_route(lane, 'M')) {
               audio_local_rx_stop(lane);
               break;
            }
            ready++;
         }
         if (ready != RR_AUDIO_SWITCH_OUTPUT_MAX) {
            for (unsigned output = 1; output <= ready; output++) {
               char lane[64];
               rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
               audio_local_rx_stop(lane);
            }
            audio_local_rx_stop(id);
            return;
         }
      }
      util_init_slot(slot, r->kind, rate);
      if (r->kind == 'Z' && utility_restoring) {
         /* The output lanes are instantiated before their owning switch.
          * Apply their saved routes after registration; do not touch
          * modems or other subscribers bound to the same stream IDs. */
         for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
            char lane[64];
            rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
            char *key = g_strdup_printf("audio.graph.%s.route", lane);
            char *saved = rrclient_database_setting_get(key);
            if (saved && saved[0] && !saved[1] && strchr("LRS", saved[0]))
               (void)audio_utility_set_pcm_route(lane, saved[0]);
            g_free(saved);
            g_free(key);
         }
      }
      if (r->kind == RR_UTILITY_RECORDER) {
         u->info.recorder_channel = recorder_channel;
         u->info.recorder_format = RR_RECORD_FLAC;
         u->info.recorder_tail_ms = 250;
         u->info.recorder_pause_silence = true;
         util_save_num(slot, "recorder_channel", recorder_channel);
      }
      u->info.rate_hz = rate;
      u->info.rate_auto = auto_rate;
      if (r->kind == 'M' || r->kind == 'T' || r->kind == 'R' || r->kind == 'E' || r->kind == 'P' || r->kind == 'J') {
         g_mutex_init(&u->mix_lock);
         u->mixer = rr_audio_engine_new_rate(rate, util_mix_output, u);
         /* The autoloaded listener starts disconnected. Do not spawn a
          * 50Hz mixer thread until selected PCM actually arrives. */
         if (!u->mixer || (r->kind != 'E' && r->kind != 'P' && r->kind != 'J' && !rr_audio_engine_start(u->mixer))) {
            rr_audio_engine_free(u->mixer);
            g_mutex_clear(&u->mix_lock);
            audio_local_rx_stop(id);
            if (r->kind == 'T' || r->kind == 'E') {
               char second[64];
               g_snprintf(second, sizeof(second), "%s.B", id);
               audio_local_rx_stop(second);
            }
            g_mutex_clear(&u->input_src_lock);
            /* An unsuccessful block creation must also retire the module
             * lease acquired by util_init_slot. Do not strand an executable
             * provider in an inactive slot or reuse it for another block. */
            pb_clear_slot(slot);
            memset(u, 0, sizeof(*u));
            return;
         }
         u->mixer_running = r->kind != 'E' && r->kind != 'P' && r->kind != 'J';
      }
      /* Register known zero for actual PCM consumers before the first
       * accepted input. Mixers report their own engine observations.
       * RF/VFO viewers and free-running generators have no PCM input. */
      if (!u->mixer && (r->kind == RR_UTILITY_AF_VIEW ||
          r->kind == RR_UTILITY_RECORDER ||
          (!rr_audio_utility_radio_view(r->kind) &&
           !rr_audio_utility_testgen(r->kind) && r->kind != 'N')))
         rr_audio_graph_pcm_account(id, FALSE, 0);
      if (r->slot == 0 || !r->property[0]) {
         util_save(slot, "kind", (char[]){r->kind, 0});
         if (auto_rate) {
            util_save(slot, "rate", "auto");
         } else {
            util_save_num(slot, "rate", (float)rate);
         }
         util_save(slot, "route", "M");
      }
      /* AF viewers are graph sinks. Never fabricate an implicit microphone
       * edge: only an explicit user-created AUDIO IN connection may deliver
       * PCM (including during restore). */
   } else if (!u->info.active ||
              (rr_audio_utility_radio_view(u->info.kind) && r->action != 'D' &&
               !(u->info.kind == RR_UTILITY_AF_VIEW &&
                 (r->action == 'I' || r->action == 'J' || r->action == 'P')))) {
      return;
   } else if (r->action == 'D') {
      unsigned incoming = 0;
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (u->mix_masks[j]) {
            incoming++;
         }
      }
      if (!utility_restoring) {
         Log(LOG_INFO, "audio.graph.edit",
             "revision=%" G_GUINT64_FORMAT " action=delete"
             " block=%s kind=%c connected-inputs=%u route=%c"
             " scoped-output=utility (other streams are not explicitly reset)",
             ++utility_graph_edit_revision, id, u->info.kind, incoming, u->info.route);
      }
      if (u->info.tx_mask) {
         audio_utility_set_tx_route(id, u->info.rate_hz, 0);
      }
      if (u->info.generator_mic_src) {
         audio_utility_mic_src_bind(id, u->info.rate_hz, false);
      }
      util_save(slot, "tx_mask", "");
      util_save(slot, "mic_src", "");
      util_mix_close(u);
      g_mutex_lock(&u->input_src_lock);
      for (unsigned in = 0; in < 2; in++) {
         rr_audio_graph_rate_transition_free(u->input_src[in]);
         u->input_src[in] = NULL;
      }
      g_mutex_unlock(&u->input_src_lock);
      g_mutex_clear(&u->input_src_lock);
      rr_logic_signal(id, false, false);
      if (u->info.kind == RR_UTILITY_AF_VIEW) {
         char right_id[80];
         g_snprintf(right_id, sizeof(right_id), "%s:right", id);
         rr_af_spectrum_forget(id);
         rr_af_spectrum_forget(right_id);
      }
      if (u->info.kind == RR_UTILITY_RECORDER) {
         rr_recordings_channel_stop(u->info.recorder_channel, "Recorder block deleted");
      } else if (!rr_audio_utility_radio_view(u->info.kind)) {
         audio_local_rx_stop(id);
      }
      if (u->info.kind == 'D' || u->info.kind == 'T' || u->info.kind == 'E') {
         char second[64];
         g_snprintf(second, sizeof(second), "%s.B", id);
         audio_local_rx_stop(second);
      }
      if (u->info.kind == 'Z') {
         for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
            char lane[64];
            rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
            audio_local_rx_stop(lane);
            rr_audio_graph_pcm_account_reset(lane);
         }
      }
      /* Permanent deletion owns the entire slot namespace, including
       * future block properties; stopping a worker does not reach here. */
      /* Retire the module before reusing the deleted slot. */
      pb_clear_slot(slot);
      util_delete_settings(slot);
      rr_audio_graph_pcm_account_reset(id);
      char lane_id[80];
      g_snprintf(lane_id, sizeof(lane_id), "%s.B", id);
      rr_audio_graph_pcm_account_reset(lane_id);
      memset(u, 0, sizeof(*u));
   } else if ((u->info.kind == 'P' || u->info.kind == 'E') && r->action == 'H') {
      /* Explicitly silence the selector without destroying its cables. */
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (!u->mix_masks[j]) {
            continue;
         }
         if (u->mix_checked[j]) {
            rr_audio_engine_remove_stream(u->mixer, u->mix_sources[j]);
         }
         u->mix_checked[j] = false;
         util_listener_save_checked(slot, u, j);
      }
      u->info.selected_source[0] = 0;
      u->info.manual_source[0] = 0;
      u->info.auto_follow = false;
      util_save(slot, "auto", "0");
      util_save(slot, "manual", "");
      event_emit("client.audio.route.changed", NULL, NULL);
   } else if ((u->info.kind == 'E' || u->info.kind == 'P') && (r->action == 'Z' || r->action == 'K')) {
      /* Z solo (long press), K checks a stream without removing cables.
       * Manual state remains intact while Auto follows the active tab. */
      if (!memchr(r->source, 0, sizeof(r->source)) || !r->source[0] || !isfinite(r->value)) {
         return;
      }
      int picked = util_listener_index(u, r->source);
      if (picked < 0) {
         return;
      }
      if (u->info.auto_follow) {
         util_listener_flush(u);
      }
      u->info.auto_follow = false;
      util_save(slot, "auto", "0");
      if (r->action == 'Z' || u->info.kind == 'P') {
         for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
            if (!u->mix_masks[j]) {
               continue;
            }
            bool enabled = j == (unsigned)picked;
            if (u->mix_checked[j] && !enabled && u->mixer) {
               rr_audio_engine_remove_stream(u->mixer, u->mix_sources[j]);
            }
            u->mix_checked[j] = enabled;
            util_listener_save_checked(slot, u, j);
         }
         g_strlcpy(u->info.manual_source, r->source, sizeof(u->info.manual_source));
         util_save(slot, "manual", u->info.manual_source);
      } else {
         bool enabled = r->value >= .5f;
         if (u->mix_checked[picked] && !enabled && u->mixer) {
            rr_audio_engine_remove_stream(u->mixer, r->source);
         }
         u->mix_checked[picked] = enabled;
         util_listener_save_checked(slot, u, (unsigned)picked);
      }
      u->info.selected_source[0] = 0;
      event_emit("client.audio.route.changed", NULL, NULL);
   } else if (u->info.kind == 'E' && r->action == 'F') {
      if (!isfinite(r->value)) {
         return;
      }
      bool enabled = r->value >= .5f;
      if (u->info.auto_follow != enabled) {
         util_listener_flush(u);
      }
      u->info.auto_follow = enabled;
      util_save(slot, "auto", enabled ? "1" : "0");
      u->info.selected_source[0] = 0;
      event_emit("client.audio.route.changed", NULL, NULL);
   } else if (u->mixer && strchr("IJXY", r->action)) {
      if (!memchr(r->source, 0, sizeof(r->source)) || !r->source[0]) {
         return;
      }
      if (u->info.kind == 'R') {
         if (r->action == 'J' || r->action == 'Y') {
            return;
         }
         /* Resampler has exactly one input; replacing it disconnects
          * the previous cable, never silently mixes two producers. */
         if (r->action == 'I' && u->mix_masks[0] && strcmp(u->mix_sources[0], r->source)) {
            rr_audio_engine_remove_stream(u->mixer, u->mix_sources[0]);
            u->mix_masks[0] = 0;
            u->mix_sources[0][0] = 0;
            util_save(slot, "mix.0", "");
         }
      }
      unsigned bit = (r->action == 'J' || r->action == 'Y') && (u->info.kind == 'T' || u->info.kind == 'E') ? 2u : 1u;
      bool add = r->action == 'I' || r->action == 'J';
      unsigned parent = 0;
      if (add && sscanf(r->source, "proc.utility.%u", &parent) == 1 && parent && parent <= RR_AUDIO_UTILITY_MAX && util_reaches(slot, parent, 0)) {
         return;
      }
      unsigned index = RR_AUDIO_MIX_INPUT_MAX, free_index = RR_AUDIO_MIX_INPUT_MAX;
      for (unsigned i = 0; i < RR_AUDIO_MIX_INPUT_MAX; i++) {
         if (u->mix_masks[i] && !strcmp(u->mix_sources[i], r->source)) {
            index = i;
            break;
         }
         if (!u->mix_masks[i] && free_index == RR_AUDIO_MIX_INPUT_MAX) {
            free_index = i;
         }
      }
      if (index == RR_AUDIO_MIX_INPUT_MAX) {
         if (u->info.kind == 'J' && add && r->port_id) {
            /* The input ordinal is stable even after deleting an
             * intervening cable or restoring a saved graph profile. */
            const unsigned desired = r->port_id - 1u;
            if (desired >= RR_AUDIO_SWITCH_INPUT_MAX ||
                u->mix_masks[desired]) {
               return;
            }
            index = desired;
         } else {
            index = free_index;
         }
      }
      if ((u->info.kind == 'R' && index != 0) ||
          (u->info.kind == 'J' && index >= RR_AUDIO_SWITCH_INPUT_MAX)) {
         return;
      }
      if (index == RR_AUDIO_MIX_INPUT_MAX || (!add && !u->mix_masks[index])) {
         return;
      }
      unsigned mask = add ? u->mix_masks[index] | bit : u->mix_masks[index] & ~bit;
      if (mask) {
         rr_pcm_stream_format_t registered;
         if (rr_audio_engine_stream_format(u->mixer, r->source, &registered)) {
            if (!rr_audio_engine_route_preserve(u->mixer, r->source, mask == 3 ? 'S' : mask == 2 ? 'R' : 'L')) {
               return;
            }
         }
         g_strlcpy(u->mix_sources[index], r->source, 64);
      } else {
         rr_audio_engine_remove_stream(u->mixer, r->source);
         u->mix_sources[index][0] = 0;
      }
      bool was_empty = !u->mix_masks[index];
      u->mix_masks[index] = mask;
      if ((u->info.kind == 'E' || u->info.kind == 'P')) {
         if (!mask) {
            u->mix_checked[index] = false;
         } else if (was_empty) {
            u->mix_checked[index] = u->info.kind == 'E';
         }
         util_listener_save_checked(slot, u, index);
         if (!mask && !strcmp(u->info.selected_source, r->source)) {
            util_listener_choose(u, "");
         }
      }
      char key[32], value[80];
      g_snprintf(key, sizeof(key), "mix.%u", index);
      g_snprintf(value, sizeof(value), "%u:%s", mask, u->mix_sources[index]);
      util_save(slot, key, value);
      if (u->info.rate_auto && strchr("MTEPJ",u->info.kind))
         (void)util_mixer_rate_set(slot,0.f);
   } else if (r->action == 'I' || r->action == 'J') {
      if (rr_audio_utility_testgen(u->info.kind) ||
          !memchr(r->source, 0, sizeof(r->source))) {
         return;
      }
      if (r->action == 'J' && u->info.kind != 'W' && u->info.kind != 'M' &&
          u->info.kind != RR_UTILITY_AF_VIEW) {
         return;
      }
      /* Source identity is validated against a registered upstream PCM
       * stream when packets arrive; never allow self-links or graph cycles. */
      unsigned parent = 0;
      char extra = 0;
      if (sscanf(r->source, "proc.utility.%u%c", &parent, &extra) >= 1 && parent >= 1 && parent <= RR_AUDIO_UTILITY_MAX && util_reaches(slot, parent, 0)) {
         return;
      }
      if (r->source[0] && (!g_utf8_validate(r->source, -1, NULL) || strlen(r->source) >= 64)) {
         return;
      }
      char *dest = r->action == 'I' ? u->info.source_a : u->info.source_b;
      if (u->mixer && strcmp(dest, r->source)) {
         if (r->source[0] && (!rr_audio_engine_add_stream(u->mixer, r->source) || !rr_audio_engine_route(u->mixer, r->source, 'S'))) {
            return;
         }
         const char *other = r->action == 'I' ? u->info.source_b : u->info.source_a;
         if (dest[0] && strcmp(dest, other)) {
            rr_audio_engine_remove_stream(u->mixer, dest);
         }
      }
      if (!u->mixer && strcmp(dest, r->source) && u->info.kind != RR_UTILITY_RECORDER) {
         /* A waterfall is a passive tap at the producer's real PCM rate,
          * not an inline processor requesting a hidden SRC. Each mono
          * input preserves its source clock independently. */
         const unsigned new_rate = u->info.kind == RR_UTILITY_AF_VIEW ? 0u :
            r->source[0] ? audio_modem_capture_source_rate(r->source) : 0u;
         if (!util_input_src_stage(u, r->action == 'J', new_rate)) {
            Log(LOG_WARN, "audio.graph.rate",
                "Cannot prepare converter for %s input %c from %s (%u Hz)",
                id, r->action, r->source, new_rate);
            return;
         }
      }
      /* Reset DSP history only after staging succeeds. A failed rate
       * change must preserve the previous effect configuration. */
      if (u->info.kind == RR_UTILITY_AF_VIEW && strcmp(dest, r->source)) {
         if (r->action == 'J') {
            char right_id[80];
            g_snprintf(right_id, sizeof(right_id), "%s:right", id);
            rr_af_spectrum_forget(right_id);
         } else {
            rr_af_spectrum_forget(id);
         }
      }
      if (rr_audio_utility_filter(u->info.kind) && strcmp(dest, r->source)) {
         u->filter_updated_us = 0;
      }
      if (u->info.kind == 'Y' && strcmp(dest, r->source)) {
         util_tone_reset(u, id);
      }
      if(u->info.kind==RR_UTILITY_AF_VIEW && strcmp(dest,r->source)) {
         const guint lane=r->action=='J'?1u:0u;
         g_atomic_int_set(&u->af_auto_packet_rate[lane],0);
      }
      if (r->action == 'I' && strcmp(dest, r->source)) {
         g_atomic_int_set(&u->auto_input_packet_rate, 0);
         u->auto_retry_at = 0;
      }
      g_strlcpy(dest, r->source, 64);
      if (r->action == 'J') {
         u->other_valid = false;
         u->other_updated_us = 0;
      }
      util_save(slot, r->action == 'I' ? "input" : "input_b", dest);
      if (u->info.rate_auto && r->action=='I' && dest[0]) {
         if (u->info.kind=='Z')
            (void)util_output_switch_rate_set(slot,0.f);
         else if (strchr("FGSLVCYlbh",u->info.kind))
            (void)util_native_rate_set(slot,0.f);
      }
   } else if (r->action == 'C') {
      if ((u->info.kind != 'G' && u->info.kind != 'S' && u->info.kind != 'W' && u->info.kind != 'D' && u->info.kind != 'N' && u->info.kind != 'C' &&
           u->info.kind != 'V' && u->info.kind != 'F' &&
           u->info.kind != 'Z' && u->info.kind != 'J') ||
          !memchr(r->source, 0, sizeof(r->source)) ||
          (r->source[0] && !g_str_has_prefix(r->source, "control.") && !g_str_has_prefix(r->source, "proc.utility."))) {
         return;
      }
      if (g_str_has_prefix(r->source, "proc.utility.")) {
         unsigned parent = 0;
         char extra = 0;
         if (sscanf(r->source, "proc.utility.%u%c", &parent, &extra) != 1 || !parent || parent > RR_AUDIO_UTILITY_MAX || !utilities[parent - 1].info.active ||
             (utilities[parent - 1].info.kind != 'V' && utilities[parent - 1].info.kind != 'Y' && utilities[parent - 1].info.kind != 'F')) {
            Log(LOG_WARN, "audio.graph.edit", "Cannot bind %s CONTROL to %s: source is not a detector Boolean output", id, r->source);
            return;
         }
         if (util_reaches(slot, parent, 0)) {
            Log(LOG_WARN, "audio.graph.edit",
                "Cannot bind %s CONTROL to %s COS: feedback loop. "
                "Feed Speech Detector and Squelch from the same pre-squelch RX source.",
                id, r->source);
            return;
         }
      }
      g_strlcpy(u->info.control, r->source, 64);
      u->control_missing_reported = false;
      util_save(slot, "control", u->info.control);
      if (!utility_restoring && u->info.control[0]) {
         Log(LOG_INFO, "audio.graph.edit", "Bound %s CONTROL <- %s COS/numeric", id, u->info.control);
      }
   } else if (r->action == 'o') {
      /* Per-ear editing for mono PCM outputs, in either drag direction.
       * Preserve the other connection even if two requests arrive before
       * GTK has received the refreshed graph snapshot. */
      const unsigned ports = rr_audio_utility_port_mask(u->info.kind);
      if (!(ports & RR_UTILITY_OUT_A) || (ports & RR_UTILITY_OUT_B) ||
          r->port_id > 1 || (r->value != 0.f && r->value != 1.f)) {
         return;
      }
      unsigned mask = u->info.route == 'S' ? 3u : u->info.route == 'L' ? 1u :
                      u->info.route == 'R' ? 2u : 0u;
      const unsigned bit = 1u << r->port_id;
      mask = r->value == 1.f ? mask | bit : mask & ~bit;
      const char route = mask == 3 ? 'S' : mask == 1 ? 'L' : mask == 2 ? 'R' : 'M';
      if (!audio_utility_set_pcm_route(id, route)) {
         return;
      }
      u->info.route = route;
      util_save(slot, "route", (char[]){route, 0});
   } else if (r->action == 't') {
      const unsigned ports = rr_audio_utility_port_mask(u->info.kind);
      if (!(ports & RR_UTILITY_OUT_A) || (ports & RR_UTILITY_OUT_B) ||
          r->port_id > 1 || (r->value != 0.f && r->value != 1.f)) {
         return;
      }
      const unsigned bit = 1u << r->port_id;
      const unsigned mask = r->value == 1.f ? u->info.tx_mask | bit : u->info.tx_mask & ~bit;
      if (!audio_utility_set_tx_route(id, u->info.rate_hz, mask)) {
         return;
      }
      u->info.tx_mask = mask;
      util_save_num(slot, "tx_mask", (float)mask);
   } else if (r->action == 'r') {
      if (!rr_audio_utility_testgen(u->info.kind) ||
          (r->value != 0.f && r->value != 1.f) ||
          !audio_utility_mic_src_bind(id, u->info.rate_hz, r->value == 1.f)) {
         return;
      }
      u->info.generator_mic_src = r->value == 1.f;
      util_save(slot, "mic_src", u->info.generator_mic_src ? "1" : "0");
   } else if (r->action == 'O' || r->action == 'Q') {
      if (!r->route || !strchr("LRSM", r->route)) {
         return;
      }
      /* Z has no parent PCM output: only its N1..N8 streams may
       * feed consumers. Permit removing a previously saved bogus
       * parent route, but never allow adding to it. */
      if (u->info.kind == 'Z') {
         const unsigned old_mask = u->info.route == 'S' ? 3u :
            u->info.route == 'L' ? 1u : u->info.route == 'R' ? 2u : 0u;
         const unsigned new_mask = r->route == 'S' ? 3u :
            r->route == 'L' ? 1u : r->route == 'R' ? 2u : 0u;
         if (new_mask & ~old_mask) return;
      }
      /* Generic source registration uses this same PCM hub. */
      if (r->action == 'Q') {
         if (u->info.kind != 'D' && u->info.kind != 'T' && u->info.kind != 'E') {
            return;
         }
         char second[64];
         g_snprintf(second, sizeof(second), "%s.B", id);
         if (!audio_utility_set_pcm_route(second, r->route)) {
            return;
         }
         u->info.route_b = r->route;
         util_save(slot, "route_b", (char[]){r->route, 0});
      } else {
         if (!audio_utility_set_pcm_route(id, r->route)) {
            return;
         }
         u->info.route = r->route;
         util_save(slot, "route", (char[]){r->route, 0});
      }
   } else if (r->action == 'U') {
      if (!isfinite(r->value)) {
         return;
      }
      u->info.muted_pcm = r->value >= .5f;
      util_save(slot, "muted_pcm", u->info.muted_pcm ? "1" : "0");
   } else if (r->action == 'P') {
      if(u->info.kind==RR_UTILITY_AF_VIEW &&
         !strcmp(r->property,"rate_hz")) {
         /* A passive tap never changes the upstream clock. Auto accepts
          * each producer's native PCM rate; fixed clocks only observe
          * matching input frames. Do not create an implicit resampler. */
         if(!isfinite(r->value) ||
            (r->value!=0.f && r->value!=16000.f &&
             r->value!=44100.f && r->value!=48000.f))return;
         const bool automatic=r->value==0.f;
         const unsigned fixed=automatic?u->info.rate_hz:(unsigned)r->value;
         if(automatic!=u->info.rate_auto || fixed!=u->info.rate_hz) {
            u->info.rate_auto=automatic;
            u->info.rate_hz=fixed;
            for(unsigned lane=0;lane<2;lane++) {
               g_atomic_int_set(&u->af_auto_packet_rate[lane],0);
            }
            if(automatic)util_save(slot,"rate","auto");
            else util_save_num(slot,"rate",(float)fixed);
            rr_af_spectrum_forget(id);
            char right_id[80];
            g_snprintf(right_id,sizeof(right_id),"%s:right",id);
            rr_af_spectrum_forget(right_id);
            event_emit("client.audio.route.changed",NULL,NULL);
         }
         if(!utility_restoring)utility_confirmed_emit(r);
         return;
      }
      if(!strcmp(r->property,"rate_hz") &&
         (strchr("FGSLVCYlbh",u->info.kind) || u->info.kind=='N' ||
          u->info.kind=='Z' || strchr("MTEPJ",u->info.kind) ||
          rr_audio_utility_testgen(u->info.kind))) {
         const bool changed=strchr("MTEPJ",u->info.kind) ?
            util_mixer_rate_set(slot,r->value) :
            u->info.kind=='Z' ?
            util_output_switch_rate_set(slot,r->value) :
            rr_audio_utility_testgen(u->info.kind) ?
            util_generator_rate_set(slot,r->value) :
            u->info.kind=='N' ? util_noise_rate_set(slot,r->value) :
            util_native_rate_set(slot,r->value);
         if(changed && !utility_restoring)
            utility_confirmed_emit(r);
         return;
      }
      if (!memchr(r->property, 0, sizeof(r->property)) || !isfinite(r->value)) {
         return;
      }
      if (u->info.kind == RR_UTILITY_RECORDER) {
         rr_recording_status st;
         rr_recordings_channel_status(u->info.recorder_channel, &st);
         if (!strcmp(r->property, "recorder_record")) {
            if (utility_restoring) {
               return;
            }
            if (r->value < .5f) {
               rr_recordings_channel_stop(u->info.recorder_channel, NULL);
            } else if (!st.recording && !st.finalizing) {
               unsigned rate = recorder_source_rate(u->info.source_a);
               if (!u->info.source_a[0] || (rate != 16000 && rate != 44100 && rate != 48000)) {
                  Log(LOG_WARN, "audio.recording", "%s: connect a 16/44.1/48 kHz PCM source before arming", id);
                  return;
               }
               GDateTime *now = g_date_time_new_now_local();
               char *stamp = g_date_time_format_iso8601(now);
               char *title = g_strdup_printf("Recorder channel %u", u->info.recorder_channel);
               rr_recording_tags tags = {.title = title, .user = g_get_user_name(),
                  .start_time = stamp, .sources = u->info.source_a};
               const bool ok = rr_recordings_channel_start(u->info.recorder_channel,
                  (rr_recording_format)u->info.recorder_format, &tags, id, rate, 'L',
                  u->info.recorder_pause_silence, u->info.recorder_tail_ms);
               g_free(title);
               g_free(stamp);
               g_date_time_unref(now);
               if (!ok) {
                  Log(LOG_WARN, "audio.recording", "%s: unable to arm recording channel %u", id, u->info.recorder_channel);
                  return;
               }
            }
         } else {
            if (st.recording || st.finalizing) {
               Log(LOG_WARN, "audio.recording", "%s: stop recording before changing channel or format", id);
               return;
            }
            if (!strcmp(r->property, "recorder_channel")) {
               unsigned channel = r->value >= 1.f && r->value <= RR_RECORDING_CHANNEL_MAX ?
                  (unsigned)r->value : 0u;
               if (!channel || r->value != (float)channel || !recorder_channel_available(slot, channel)) {
                  Log(LOG_WARN, "audio.recording", "%s: recording channel %.0f is unavailable", id, r->value);
                  return;
               }
               u->info.recorder_channel = channel;
            } else if (!strcmp(r->property, "recorder_format")) {
               if (r->value < 0 || r->value > RR_RECORD_BOTH || floorf(r->value) != r->value) return;
               u->info.recorder_format = (unsigned)r->value;
            } else if (!strcmp(r->property, "recorder_tail_ms")) {
               if (r->value < 0 || r->value > 5000) return;
               u->info.recorder_tail_ms = (unsigned)r->value;
            } else if (!strcmp(r->property, "recorder_pause_silence")) {
               u->info.recorder_pause_silence = r->value >= .5f;
            } else {
               return;
            }
            util_save_num(slot, r->property, r->value);
         }
      } else if (rr_audio_utility_testgen(u->info.kind)) {
         static const char *const names[] = {"generator_level", "generator_frequency",
            "generator_second", "generator_end", "generator_seconds"};
         double params[5];
         memcpy(params, u->info.generator_params, sizeof(params));
         unsigned i = 0;
         for (; i < G_N_ELEMENTS(names); i++) {
            if (!strcmp(r->property, names[i])) {
               break;
            }
         }
         if (i == G_N_ELEMENTS(names)) {
            return;
         }
         params[i] = i == 0 ? r->value / 100. : r->value;
         if(!util_generator_params_valid(params,u->info.rate_hz))return;
         memcpy(u->info.generator_params, params, sizeof(params));
         util_save_num(slot, r->property, r->value);
      } else if (rr_audio_utility_filter(u->info.kind) && g_str_has_prefix(r->property, "filter_")) {
         double hz = u->info.filter_hz, q = u->info.filter_q;
         if (!strcmp(r->property, "filter_hz")) {
            hz = r->value;
         } else if (!strcmp(r->property, "filter_q")) {
            q = r->value;
         } else {
            return;
         }
         /* Match the native biquad's input contract, but keep the DSP
          * coefficients/history exclusively in the leased module. */
         if(!isfinite(hz) || hz<10. || hz>.475*u->info.rate_hz ||
            !isfinite(q) || q<.1 || q>30.)return;
         u->info.filter_hz = (float)hz;
         u->info.filter_q = (float)q;
         util_save_num(slot, r->property, r->value);
      } else if (u->info.kind == 'Y' && g_str_has_prefix(r->property, "tone_")) {
         float hz = u->info.tone_hz, tolerance = u->info.tone_tolerance_hz;
         float level = u->info.tone_minimum_dbfs, purity = u->info.tone_minimum_purity;
         if (!strcmp(r->property, "tone_hz")) {
            hz = r->value;
         } else if (!strcmp(r->property, "tone_tolerance_hz")) {
            tolerance = r->value;
         } else if (!strcmp(r->property, "tone_tolerance_pct")) {
            tolerance = hz * r->value / 100.;
         } else if (!strcmp(r->property, "tone_minimum_dbfs")) {
            level = r->value;
         } else if (!strcmp(r->property, "tone_minimum_purity")) {
            purity = r->value;
         } else {
            return;
         }
         if(!isfinite(hz) || !isfinite(tolerance) || !isfinite(level) ||
            !isfinite(purity) || hz<100.f || hz>7000.f ||
            tolerance<5.f || tolerance>500.f ||
            hz+tolerance>=.5f*u->info.rate_hz ||
            level<-100.f || level>0.f || purity<0.f || purity>1.f) {
            Log(LOG_WARN,"audio.tone","Invalid tone detector setting %s=%.3f",
                r->property,r->value);
            return;
         }
         u->info.tone_hz = hz;
         u->info.tone_tolerance_hz = tolerance;
         u->info.tone_minimum_dbfs = level;
         u->info.tone_minimum_purity = purity;
         util_tone_reset(u, id);
         util_save_num(slot,
            !strcmp(r->property, "tone_tolerance_pct") ?
               "tone_tolerance_hz" : r->property,
            !strcmp(r->property, "tone_tolerance_pct") ?
               tolerance : r->value);
      } else if (!strcmp(r->property, "threshold")) {
         if (u->info.kind == 'V') {
            u->info.threshold = constrain(r->value, 0.f, 1.f);
         } else if (u->info.kind == 'S') {
            u->info.threshold = constrain(r->value, .05f, 1.f);
         } else {
            u->info.threshold = constrain(r->value, -80.f, 0.f);
         }
         util_save_num(slot, "threshold", u->info.threshold);
      } else if (!strcmp(r->property, "sensitivity") && u->info.kind == 'F') {
         u->info.sensitivity = constrain(r->value, 0.f, 10.f);
         util_save_num(slot, "sensitivity", u->info.sensitivity);
      } else if (!strcmp(r->property, "reduction_db") && u->info.kind == 'F') {
         u->info.reduction_db = constrain(r->value, 0.f, 120.f);
         util_save_num(slot, "reduction_db", u->info.reduction_db);
      } else if ((!strcmp(r->property, "notch_cw_tail_ms") || !strcmp(r->property, "notch_hold_ms")) && u->info.kind == 'F') {
         u->info.notch_cw_tail_ms = constrain(r->value, 100.f, 30000.f);
         u->info.notch_hold_ms = u->info.notch_cw_tail_ms;
         util_save_num(slot, "notch_cw_tail_ms", u->info.notch_cw_tail_ms);
      } else if (!strcmp(r->property, "notch_cw_detect_ms") && u->info.kind == 'F') {
         u->info.notch_cw_detect_ms = constrain(r->value, 40.f, 2000.f);
         util_save_num(slot, "notch_cw_detect_ms", u->info.notch_cw_detect_ms);
      } else if (!strcmp(r->property, "notch_carrier_detect_ms") && u->info.kind == 'F') {
         u->info.notch_carrier_detect_ms = constrain(r->value, 100.f, 10000.f);
         util_save_num(slot, "notch_carrier_detect_ms", u->info.notch_carrier_detect_ms);
      } else if (!strcmp(r->property, "notch_max_cw") && u->info.kind == 'F') {
         u->info.notch_max_cw = (unsigned)constrain(r->value, 0.f, 4.f);
         util_save_num(slot, "notch_max_cw", u->info.notch_max_cw);
      } else if (!strcmp(r->property, "notch_max_carriers") && u->info.kind == 'F') {
         u->info.notch_max_carriers = (unsigned)constrain(r->value, 0.f, 2.f);
         util_save_num(slot, "notch_max_carriers", u->info.notch_max_carriers);
      } else if (!strcmp(r->property, "notch_carrier_tail_ms") && u->info.kind == 'F') {
         u->info.notch_carrier_tail_ms = constrain(r->value, 1000.f, 120000.f);
         util_save_num(slot, "notch_carrier_tail_ms", u->info.notch_carrier_tail_ms);
      } else if (!strcmp(r->property, "notch_cw_enabled") && u->info.kind == 'F') {
         u->info.notch_cw_enabled = r->value >= .5f;
         util_save(slot, "notch_cw_enabled", u->info.notch_cw_enabled ? "1" : "0");
      } else if (!strcmp(r->property, "notch_carrier_enabled") && u->info.kind == 'F') {
         u->info.notch_carrier_enabled = r->value >= .5f;
         util_save(slot, "notch_carrier_enabled", u->info.notch_carrier_enabled ? "1" : "0");
      } else if (!strcmp(r->property, "offset")) {
         u->info.offset = constrain(r->value, 3.f, 36.f);
         util_save_num(slot, "offset", u->info.offset);
      } else if (!strcmp(r->property, "level")) {
         u->info.value = constrain(r->value, -100.f, -18.f);
         util_save_num(slot, "level", u->info.value);
      } else if (!strcmp(r->property, "ceiling")) {
         u->info.threshold = constrain(r->value, -40.f, 0.f);
         util_save_num(slot, "ceiling", u->info.threshold);
      } else if (!strcmp(r->property, "mode")) {
         u->info.limiter_mode = (unsigned)constrain(r->value, 0.f, 2.f);
         util_save_num(slot, "mode", (float)u->info.limiter_mode);
      } else if (!strcmp(r->property, "adaptive")) {
         u->info.adaptive = r->value >= .5f;
         util_save(slot, "adaptive", u->info.adaptive ? "1" : "0");
      } else if (!strcmp(r->property, "comfort")) {
         u->info.comfort = r->value >= .5f;
         util_save(slot, "comfort", u->info.comfort ? "1" : "0");
      } else if (!strcmp(r->property, "select")) {
         if (u->info.kind == 'Z' || u->info.kind == 'J') {
            if (r->value < 0.f || r->value > RR_AUDIO_SWITCH_INPUT_MAX ||
                floorf(r->value) != r->value) {
               return;
            }
            if (u->info.kind == 'J' && u->info.value != r->value) {
               /* Break before make: remove buffered PCM from the old
                * source before allowing a new selected stream. */
               util_listener_flush(u);
               g_atomic_int_set(&u->active_switch_input, (gint)r->value);
            }
            u->info.value = r->value;
         } else {
            u->info.value = constrain(r->value, 0.f, 1.f);
         }
         util_save_num(slot, "select", u->info.value);
      } else {
         return;
      }
   } else {
      return;
   }
   if (!utility_restoring) {
      if (r->action == 'A' || r->action == 'I' || r->action == 'J' || r->action == 'X' || r->action == 'Y' || r->action == 'O' || r->action == 'Q') {
         Log(LOG_INFO, "audio.graph.edit", "revision=%" G_GUINT64_FORMAT " action=%c block=%s kind=%c source=%s route=%c", ++utility_graph_edit_revision,
             r->action, id, u->info.kind, r->source[0] ? r->source : "(none)", u->info.route);
      }
      gint64 elapsed = g_get_monotonic_time() - edit_started;
      if (elapsed > 20000) {
         Log(LOG_WARN, "audio.graph.edit", "slow graph operation action=%c block=%s elapsed_us=%" G_GINT64_FORMAT, r->action, id, elapsed);
      }
      utility_confirmed_emit(r);
   }
   event_emit("client.audio.route.changed", NULL, NULL);
}
/* All confirmed UI edits and RustyScript actions converge on the core.
 * Recording observes the applied event, not the request submission.
 * Never turn signal samples or PTT state into replayable UI macros. */
static gboolean utility_macro_apply(GVariant *args, char **inverse_id,
   GVariant **inverse_args, GError **error, void *user) {
   (void)inverse_id;
   (void)inverse_args;
   (void)user;
   guint32 slot=0;
   const char *property=NULL;
   double value=0.;
   g_variant_get(args,"(u&sd)",&slot,&property,&value);
   if(!slot || slot>RR_AUDIO_UTILITY_MAX || !property || !*property ||
      strlen(property)>=sizeof(((rr_audio_utility_request_t *)0)->property) ||
      !isfinite(value) || value>G_MAXFLOAT || value< -G_MAXFLOAT ||
      !g_main_context_is_owner(rrclient_core_context()) || utility_restoring) {
      g_set_error_literal(error,g_quark_from_static_string("rrclient-utility-action"),1,
         "Invalid utility property or execution context");
      return FALSE;
   }
   rr_audio_utility_request_t request={.action='P',.slot=slot,
      .value=(float)value,.macro_origin=1};
   g_strlcpy(request.property,property,sizeof(request.property));
   guint64 prior=utility_applied_serial;
   util_apply(&request);
   if(utility_applied_serial==prior) {
      g_set_error_literal(error,g_quark_from_static_string("rrclient-utility-action"),2,
         "Utility property change was rejected by the core");
      return FALSE;
   }
   return TRUE;
}
static void utility_macro_confirmed(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if(!msg || !msg->payload || msg->length!=sizeof(rr_audio_utility_request_t))
      return;
   const rr_audio_utility_request_t *r=msg->payload;
   if(r->macro_origin==1)return; /* Action invocation records itself. */
   rrui_actions_t *actions=rr_logic_actions();
   if(!actions)return;
   if(r->action!='P' || !r->slot || r->slot>RR_AUDIO_UTILITY_MAX ||
      !r->property[0] || !memchr(r->property,0,sizeof(r->property)) ||
      !isfinite(r->value)) {
      rrui_actions_invalidate_history(actions);
      return;
   }
   GVariant *args=g_variant_ref_sink(g_variant_new(UTILITY_PROPERTY_SIGNATURE,
      (guint32)r->slot,r->property,(double)r->value));
   if(!rrui_actions_observe_applied(actions,UTILITY_PROPERTY_ACTION,args,NULL))
      rrui_actions_invalidate_history(actions);
   g_variant_unref(args);
}
static void utility_macro_register(void) {
   rrui_actions_t *actions=rr_logic_actions();
   if(!actions)return;
   if(!rrui_actions_find(actions,UTILITY_PROPERTY_ACTION)) {
      const rrui_action_desc_t desc={
         .id=UTILITY_PROPERTY_ACTION,
         .description="Set a validated audio utility property",
         .signature=UTILITY_PROPERTY_SIGNATURE,
         .flags=RRUI_ACTION_RECORD,
         .apply=utility_macro_apply
      };
      if(!rrui_actions_register(actions,&desc,NULL))return;
   }
   if(!utility_macro_token)
      utility_macro_token=event_on_message_domain_token(
         RR_AUDIO_UTILITY_APPLIED_EVENT,utility_macro_confirmed,NULL,"core");
}
static void utility_restore_slot(unsigned slot);
static void util_request_core(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if (!msg || !msg->payload || msg->length != sizeof(rr_audio_utility_request_t))
      return;
   const rr_audio_utility_request_t *req=msg->payload;
   if (req->action == 'z') {
      if (!req->slot || req->slot > RR_AUDIO_UTILITY_MAX ||
          utilities[req->slot - 1].info.active || utility_restoring)
         return;
      rrclient_ptt_reload_inhibit(true);
      if (pb_tx_ongoing()) {
         Log(LOG_WARN,"module.patchbay","Restore Block refused during TX; retry after release");
      } else {
         utility_restoring=true;
         utility_restore_slot(req->slot);
         utility_restoring=false;
         Log(utilities[req->slot-1].info.active ? LOG_INFO : LOG_WARN,
             "module.patchbay","Restore Block slot %u: %s",req->slot,
             utilities[req->slot-1].info.active ? "saved configuration replayed; inspect graph health and bindings" :
             "no usable saved configuration; block retained");
         event_emit("client.audio.route.changed",NULL,NULL);
      }
      rrclient_ptt_reload_inhibit(false);
      return;
   }
   util_apply(req);
}
void rr_audio_utility_request(const rr_audio_utility_request_t *r) {
   if (!r) {
      return;
   }
   event_emit_message(&(rr_event_message_t){.name = RR_AUDIO_UTILITY_EVENT, .payload = r, .length = sizeof(*r)});
}
bool rr_audio_utility_mixer_observation(unsigned slot, rr_audio_mixer_observation_t *out) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || !out) return false;
   utility_t *u = &utilities[slot - 1];
   return u->info.active && u->mixer && rr_audio_engine_mixer_observation(u->mixer, out);
}
bool rr_audio_utility_get(unsigned slot, rr_audio_utility_info_t *out) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || !out || !utilities[slot - 1].info.active) {
      return false;
   }
   utility_t *u = &utilities[slot - 1];
   *out = u->info;
   out->mixer_running = u->mixer_running;
   if (out->kind == RR_UTILITY_AF_VIEW && out->rate_auto) {
      const gint left = g_atomic_int_get(&u->af_auto_packet_rate[0]);
      const gint right = g_atomic_int_get(&u->af_auto_packet_rate[1]);
      out->rate_hz = left > 0 ? (unsigned)left : right > 0 ? (unsigned)right : 0;
   }
   if ((out->kind == 'J' || out->kind == 'Z') && out->control[0]) {
      /* Show the effective CV-selected route in GTK/TUI, not the saved
       * manual fallback. An unavailable wired CV always selects Off. */
      double cv = 0.;
      out->value = audio_numeric_source_value(out->control, &cv) &&
                   isfinite(cv) ?
                   roundf(CLAMP(cv, 0., 10.) * RR_AUDIO_SWITCH_OUTPUT_MAX / 10.) :
                   0.f;
   }
   if (out->kind == 'F') {
      out->notch_effective_db = util_notch_reduction(u);
      out->notch_bypassed = util_bypass(u) || out->notch_effective_db <= 0.f;
      if (out->notch_bypassed) {
         util_notch_clear_telemetry(out);
      }
   }
   return true;
}
bool rr_audio_utility_input(unsigned slot, char *out, size_t size) {
   if (!out || !size || !slot || slot > RR_AUDIO_UTILITY_MAX || !utilities[slot - 1].info.active) {
      return false;
   }
   utility_t *u = &utilities[slot - 1];
   if (!u->mixer) {
      return false;
   }
   g_strlcpy(out, u->mix_sources[0], size);
   return true;
}
bool rr_audio_utility_listener_checked(unsigned slot, unsigned index) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || index >= RR_AUDIO_MIX_INPUT_MAX) {
      return false;
   }
   utility_t *u = &utilities[slot - 1];
   return u->info.active && (u->info.kind == 'E' || u->info.kind == 'P') && u->mix_masks[index] && u->mix_checked[index];
}
bool rr_audio_utility_mix_input(unsigned slot, unsigned index, char *source, size_t size, unsigned *mask) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || index >= RR_AUDIO_MIX_INPUT_MAX || !source || !size || !mask || !utilities[slot - 1].mixer) {
      return false;
   }
   utility_t *u = &utilities[slot - 1];
   g_strlcpy(source, u->mix_sources[index], size);
   *mask = u->mix_masks[index];
   return true;
}
bool rr_audio_utility_score(const char *id, double *out) {
   unsigned slot = 0;
   char extra = 0;
   if (!id || !out) {
      return false;
   }
   if (sscanf(id, "proc.utility.%u%c", &slot, &extra) != 1) {
      return false;
   }
   if (!slot || slot > RR_AUDIO_UTILITY_MAX) {
      return false;
   }
   utility_t *u = &utilities[slot - 1];
   if (!u->info.active) {
      return false;
   }
   if (u->info.kind == 'F') {
      if (!util_detector_fresh(u->notch_updated_us,200000)) return false;
      *out = u->info.notch_active ? 1.0 : 0.0;
      return true;
   }
   if (u->info.kind == 'Y') {
      if (!u->info.tone_valid || !util_detector_fresh(u->tone_updated_us,100000)) {
         return false;
      }
      *out = u->info.tone_detected ? 1. : 0.;
      return true;
   }
   if (u->info.kind != 'V') return false;
   /* A stale VAD score isn't a live COS. In particular, don't leave a
    * downstream squelch open after the detector's PCM source disappears. */
   if (!util_detector_fresh(u->speech_updated_us,200000)) {
      return false;
   }
   /* Expose only the current graph block's thresholded speech decision. */
   *out = u->info.speech_detected ? 1.0 : 0.0;
   return true;
}
static float util_control(utility_t *u) {
   double value = 0.;
   if (u->info.control[0]) {
      if (audio_numeric_source_value(u->info.control, &value) && isfinite(value)) {
         u->control_missing_reported = false;
         if (u->info.kind == 'Z' || u->info.kind == 'J') {
            /* 0..10 V CV selects Off or one of eight paths. */
            return roundf(constrain((float)value, 0.f, 10.f) *
                          RR_AUDIO_SWITCH_OUTPUT_MAX / 10.f);
         }
         return constrain((float)value, 0.f, u->info.kind == 'F' ? 120.f : 1.f);
      }
      if (u->info.kind == 'Z' || u->info.kind == 'J') {
         /* A missing wired selector is fail-closed, not a stale route. */
         return 0.f;
      }
      /* A wired squelch must never silently fall back to audio-level
       * detection when its COS source stops publishing valid data. */
      if (u->info.kind == 'S') {
         if (!u->control_missing_reported && !utility_restoring) {
            Log(LOG_WARN, "audio.squelch", "Squelch CONTROL source %s has no valid COS value; holding closed", u->info.control);
         }
         u->control_missing_reported = true;
         return 0.f;
      }
   }
   return u->info.kind == 'S' ? -1.f : u->info.kind == 'V' ? u->info.threshold : u->info.kind == 'F' ? u->info.reduction_db : u->info.value;
}
static void util_process(utility_t *u, const char *id, const int16_t *in, size_t frames) {
   if (!frames) {
      return;
   }
   const bool beep = u->info.kind == 'F';
   const gint64 started_us = beep ? g_get_monotonic_time() : 0;
   if (beep) {
      /* Count gaps between actual producer callbacks, not the downstream
       * mixer starvation time. A >60ms pause in a 20ms PCM stream indicates
       * ingress jitter, even if the DSP itself is inexpensive. */
      const gint now_ms = (gint)(started_us / 1000);
      const gint previous = g_atomic_int_exchange(&u->notch_last_input_ms, now_ms);
      if (previous && (guint32)(now_ms - previous) > 60u)
         g_atomic_int_inc(&u->notch_gap_events);
   }
   if (u->info.kind == RR_UTILITY_AF_VIEW) {
      rr_af_spectrum_push(id, in, frames);
      return;
   }
   float samples[320], other[320], out[320];
   for (size_t offset = 0; offset < frames; offset += 320) {
      size_t n = MIN((size_t)320, frames - offset);
      for (size_t i = 0; i < n; i++) {
         samples[i] = (float)in[offset + i] / 32768.f;
      }
      float control = util_control(u);
      switch (u->info.kind) {
         case 'Z': {
            /* The module selects one output; only the active socket clocks
             * downstream graph consumers. No phantom silent branches. */
            const unsigned selected=(unsigned)constrain(roundf(control),0.f,
                                                         RR_AUDIO_SWITCH_OUTPUT_MAX);
            if(selected && !u->info.muted_pcm) {
               const unsigned slot=(unsigned)(u-utilities)+1u;
               uint32_t active=0;
               if(!pb_process_output_switch(slot,samples,out,n,selected,&active) ||
                  !(active&(UINT32_C(1)<<(selected-1))))
                  continue; /* Fail closed; never run the built-in selector. */
               int16_t pcm[320];
               for(size_t k=0;k<n;k++)
                  pcm[k]=(int16_t)lrintf(constrain(out[k],-1.f,
                             32767.f/32768.f)*32768.f);
               const int16_t *selected_pcm=pcm;
               char lane[64];
               if(rr_audio_utility_switch_output_id(slot,selected,lane,
                                                    sizeof(lane)))
                  audio_local_rx_push_pcm(lane,selected_pcm,n);
            }
            continue;
         }
         case 'l':
         case 'b':
         case 'h': {
            double values[] = {u->info.filter_hz, u->info.filter_q};
            bool valid = true;
            for (unsigned k = 0; k < 2; k++) {
               if (u->info.filter_sources[k][0] &&
                   !audio_numeric_source_value(u->info.filter_sources[k], &values[k])) {
                  valid = false;
               }
            }
            const gint64 now=g_get_monotonic_time();
            const bool reset=!u->filter_updated_us ||
               now-u->filter_updated_us>100000;
            u->filter_updated_us=now;
            if(!valid || !pb_process_filter(
               (unsigned)(u-utilities)+1u,samples,out,n,values[0],values[1],
               reset)) {
               /* A missing/invalid module must not silently execute the
                * legacy filter. PCM remains clocked but outputs silence. */
               memset(out,0,n*sizeof(float));
            }
            break;
         }
         case 'G':
         case 'S':
         case 'C': {
            float level=u->info.value;
            if(u->info.kind=='C') {
               /* Volume pin is normalized, with a -18 dBFS ceiling. */
               if(u->info.control[0])
                  level=-100.f+82.f*control;
               control=-1.f;
            }
            /* All three families are now module-owned. Never execute the
             * old inline gate on a missing, failed or retired generation. */
            if(!pb_process_audio_gate((unsigned)(u-utilities)+1u,
                  samples,out,n,control,u->info.kind=='C',
                  u->info.kind=='G',level,
                  u->info.threshold,u->info.adaptive,u->info.offset,
                  u->info.comfort))
               memset(out,0,n*sizeof(float));
            break;
         }
         case 'L':
            if(!pb_process_limiter((unsigned)(u-utilities)+1u,
                 samples,out,n,u->info.limiter_mode,u->info.threshold))
               memset(out,0,n*sizeof(float));
            break;
         case 'F': {
            const float db = u->info.control[0] ? control : u->info.reduction_db;
            /* Zero suppression is a true PCM bypass. Keep this processor's
             * graph input/output and stream clock alive, but do not run any
             * notch detector or IIR history at all. */
            if (db <= 0.f || util_bypass(u)) {
               memcpy(out, samples, n * sizeof(*out));
               /* The module owns its detector history; deliver a bypass
                * frame to clear it before the next active window. */
               const bool processed=pb_process_notch((unsigned)(u-utilities)+1u,
                      samples,out,n,db,u->info.sensitivity,true,&u->info);
                if(!processed) {
                   util_notch_clear_telemetry(&u->info);
                   memcpy(out,samples,n*sizeof(*out));
                }
                g_atomic_int_set(&u->notch_module_bypass_synced,processed);
                g_atomic_int_set(&u->notch_fast_bypass_active,1);
                u->notch_updated_us=processed ? g_get_monotonic_time() : 0;
                rr_logic_signal(id,processed,false);
               break;
            }
            /* A newer active module must not reuse detector state from
             * before the fast-bypass period. */
            if(g_atomic_int_get(&u->notch_fast_bypass_active) &&
               !g_atomic_int_get(&u->notch_module_bypass_synced))
               (void)pb_notch_fast_bypass((unsigned)(u-utilities)+1u);
            g_atomic_int_set(&u->notch_fast_bypass_active,0);
            g_atomic_int_set(&u->notch_module_bypass_synced,0);
            double sensitivity=u->info.sensitivity;
            if (u->info.sensitivity_source[0] &&
                audio_numeric_source_value(u->info.sensitivity_source,&sensitivity) && isfinite(sensitivity))
               sensitivity=CLAMP(sensitivity,0.,10.);
            if(!pb_process_notch((unsigned)(u-utilities)+1u,
                   samples,out,n,db,sensitivity,false,&u->info)) {
               memset(out,0,n*sizeof(float));
               util_notch_clear_telemetry(&u->info);
               u->notch_updated_us=0;
               rr_logic_signal(id,false,false);
               break;
            }
            u->notch_updated_us=g_get_monotonic_time();
            rr_logic_signal(id,true,u->info.notch_active);
            break;
         }
         case 'Y': {
            if (!util_tone_controls(u, id)) {
               memcpy(out, samples, n * sizeof(float));
               break;
            }
            const gint64 now = g_get_monotonic_time();
            if (u->tone_updated_us && now - u->tone_updated_us > 100000) {
               util_tone_reset(u, id);
            }
            if(!pb_process_tone((unsigned)(u-utilities)+1u,
                                samples,out,n,u,&u->info)) {
               u->tone_updated_us=now;
               u->info.tone_valid=u->info.tone_detected=false;
               u->info.tone_detected_hz=u->info.tone_purity=0.f;
               u->info.tone_level_dbfs=-120.f;
               rr_logic_signal(id,false,false);
               break;
            }
            u->tone_updated_us = now;
            rr_logic_signal(id,u->info.tone_valid,u->info.tone_detected);
            memcpy(out, samples, n * sizeof(float));
            break;
         }
         case 'V': {
            float plugin_score=0.f;
            const bool processed=pb_process_speech(
               (unsigned)(u-utilities)+1u,samples,out,n,&plugin_score);
            if(processed) {
               u->info.score=plugin_score;
            } else {
               /* Missing module is an invalid detector, never a silently
                * restarted builtin implementation or a valid LOW signal.
                * Keep the PCM passthrough so unrelated audio still flows. */
               u->info.score=0.f;
               memcpy(out,samples,n*sizeof(float));
            }
            u->info.speech_detected=processed && plugin_score>=control;
            u->speech_updated_us=processed ? g_get_monotonic_time() : 0;
            rr_logic_signal(id,processed,u->info.speech_detected);
            break;
         }
         case 'D': {
            int16_t a[320], b[320];
            float branch_b[320];
            if(!pb_process_ab_switch((unsigned)(u-utilities)+1u,true,
                    samples,NULL,out,branch_b,n,control)) {
               memset(out,0,n*sizeof(float));
               memset(branch_b,0,n*sizeof(float));
            }
            for(size_t i=0;i<n;i++) {
               a[i]=(int16_t)lrintf(constrain(out[i],-1.f,
                                  32767.f/32768.f)*32768.f);
               b[i]=(int16_t)lrintf(constrain(branch_b[i],-1.f,
                                  32767.f/32768.f)*32768.f);
            }
            char second[64];
            g_snprintf(second,sizeof(second),"%s.B",id);
            if(!u->info.muted_pcm) {
               audio_local_rx_push_pcm(id,a,n);
               audio_local_rx_push_pcm(second,b,n);
            }
            continue;
         }
         case 'W':
            for(size_t i=0;i<n;i++)
               other[i]=u->other_valid?u->other[i]:0.f;
            if(!pb_process_ab_switch((unsigned)(u-utilities)+1u,false,
                  samples,other,out,NULL,n,control))
               memset(out,0,n*sizeof(float));
            break;
         default:
            return;
      }
      int16_t pcm[320];
      for (size_t i = 0; i < n; i++) {
         pcm[i] = (int16_t)lrintf(constrain(out[i], -1.f, 32767.f / 32768.f) * 32768.f);
      }
      /* An auto-notch cannot legally disconnect the stream feeding it.
       * Report the actual downstream output route and signal continuity:
       * a direct source route of M does not describe this processed cable. */
      if (u->info.kind == 'F') {
         const gint64 now = g_get_monotonic_time();
         u->notch_input_us = now;
         if (u->notch_input_stalled) {
            Log(LOG_WARN, "audio.autonotch", "%s input PCM resumed from %s",
                id, u->info.source_a);
            u->notch_input_stalled = false;
         }
         if (!u->notch_pcm_status_us || now - u->notch_pcm_status_us >= 10 * G_USEC_PER_SEC) {
            const float db = u->info.control[0] ? control : u->info.reduction_db;
            double input_power = 0., output_power = 0.;
            for (size_t i = 0; i < n; ++i) {
               input_power += (double)in[offset+i] * in[offset+i];
               output_power += (double)pcm[i] * pcm[i];
            }
            rr_audio_stream_status_t status = {0};
            const bool live = audio_local_rx_status(id, &status);
            const bool pcm_fault = u->info.muted_pcm || !live || status.route == 'M' ||
                (input_power > 100000. && output_power < 1.);
            /* Diagnostic power/attenuation summaries belong to the
             * opt-in profiling recipe, not the normal operational log.
             * Keep broken graph routes and missing output as warnings. */
            Log(pcm_fault ? LOG_WARN : LOG_DEBUG,
                pcm_fault ? "audio.autonotch" : "profile.autonotch",
                "%s PCM db=%.1f input_rms=%.0f output_rms=%.0f attenuation=%.1f dB rx_mix_route=%c output_muted=%s registered=%s notches=%u",
                id, db, sqrt(input_power / (double)n), sqrt(output_power / (double)n),
                10. * log10((input_power + 1.) / (output_power + 1.)),
                live && strchr("LRSM", status.route) ? status.route : '?',
                u->info.muted_pcm ? "yes" : "no",
                live ? "yes" : "no", u->info.notch_count);
            u->notch_pcm_status_us = now;
         }
      }
      if (!u->info.muted_pcm) {
         if (!audio_local_rx_push_pcm(id, pcm, n) && u->info.kind == 'F')
            Log(LOG_WARN, "audio.autonotch", "%s PCM output rejected by graph engine", id);
      }
   }
   if (beep) {
      const gint64 elapsed_us = g_get_monotonic_time() - started_us;
      if (elapsed_us > 20000)
         g_atomic_int_inc(&u->notch_slow_calls);
      gint old_max = g_atomic_int_get(&u->notch_max_work_us);
      const gint work_us = (gint)MIN(elapsed_us, (gint64)G_MAXINT);
      while (work_us > old_max &&
             !g_atomic_int_compare_and_exchange(&u->notch_max_work_us,
                                                old_max, work_us))
         old_max = g_atomic_int_get(&u->notch_max_work_us);
   }
}
bool rr_audio_utility_wants(const char *source) {
   if (!source || !*source) {
      return false;
   }
   for (unsigned s = 0; s < RR_AUDIO_UTILITY_MAX; s++) {
      utility_t *u = &utilities[s];
      if (!u->info.active) {
         continue;
      }
      unsigned lane = 0;
      if (!strcmp(u->info.source_a, source) || !strcmp(u->info.source_b, source) ||
          (u->info.kind == RR_UTILITY_RECORDER && recorder_source_match(u->info.source_a, source, &lane))) {
         return true;
      }
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (u->mix_masks[j] && !strcmp(u->mix_sources[j], source)) {
            return true;
         }
      }
   }
   return false;
}
static unsigned util_feed_mixer(const char *source, const void *pcm, size_t frames,
                                const rr_pcm_stream_format_t *format, GPtrArray *shared) {
   /* Collect all utility mixer subscribers for this producer chunk.
    * The shared batch dispatcher converts each (source, output clock)
    * only once, rather than running one FIR per utility block. */
   GPtrArray *destinations = shared ? shared : g_ptr_array_new();
   size_t initial = destinations->len;
   for (unsigned s = 0; s < RR_AUDIO_UTILITY_MAX; s++) {
      utility_t *u = &utilities[s];
      if (!u->mixer) {
         continue;
      }
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         unsigned mask = u->mix_masks[j];
         if (!mask || strcmp(u->mix_sources[j], source)) {
            continue;
         }
         if (u->info.kind == 'J') {
            const unsigned selected = (unsigned)constrain(roundf(util_control(u)),
                                                          0.f, RR_AUDIO_SWITCH_INPUT_MAX);
            /* CV can change independently of GUI/script property events.
             * Exactly one publisher flushes the old route per transition. */
            if (g_atomic_int_exchange(&u->active_switch_input,
                                      (gint)selected) != (gint)selected) {
               util_listener_flush(u);
            }
            if (selected != j + 1) {
               break;
            }
         }
         if ((u->info.kind == 'E' || u->info.kind == 'P') && (u->info.auto_follow ? strcmp(u->info.selected_source, source) != 0 : !u->mix_checked[j])) {
            break; /* Auto solos active RX; manual mode mixes checked pairs. */
         }
         if (u->info.kind == 'J' &&
             u->info.rate_hz != format->sample_rate_hz) {
            /* The input switch selects a lane; it is not a rate
             * converter. Keep the saved cable intact but never let the
             * mixer engine synthesize an implicit SRC on that lane.
             * Auto clock negotiation occurs on the control thread. */
            break;
         }
         if (u->info.kind != 'R' && u->info.rate_hz == 16000 &&
             format->sample_rate_hz > 16000 && g_str_has_prefix(source,"local.sdr.")) {
            /* This saved LQ input is dormant during an HQ SDR session.
             * Never create an implicit HQ->LQ mixer converter merely
             * because the same local.sdr.A slot held a 16k receiver. */
            break;
         }
         /* R is an explicitly wired rate converter. HQ -> LQ is a
          * legitimate requested conversion, not an implicit mixer path. */
         rr_pcm_stream_format_t old = {0};
         if (rr_audio_engine_stream_format(u->mixer, source, &old) &&
             (old.sample_rate_hz != format->sample_rate_hz || old.channels != format->channels || old.format != format->format)) {
            rr_audio_engine_remove_stream(u->mixer, source);
            old.sample_rate_hz = 0;
         }
         if (!old.sample_rate_hz) {
            if (!rr_audio_engine_add_stream_format(u->mixer, source, format)) {
               break;
            }
            rr_audio_engine_route(u->mixer, source, mask == 3 ? 'S' : mask == 2 ? 'R' : 'L');
         }
         if ((u->info.kind == 'E' || u->info.kind == 'P' || u->info.kind == 'J') && !u->mixer_running) {
            if (!rr_audio_engine_start(u->mixer)) {
               break;
            }
            u->mixer_running = true;
         }
         g_ptr_array_add(destinations, u->mixer);
         if (u->info.kind == 'E' || u->info.kind == 'P' || u->info.kind == 'J')
            u->last_mix_input_us = g_get_monotonic_time();
         break;
      }
   }
   if (shared)
      return (unsigned)(destinations->len - initial);
   unsigned count = (unsigned)rr_audio_engine_push_pcm_fanout(
      (rr_audio_engine_t *const *)destinations->pdata,
      destinations->len, source, pcm, frames);
   g_ptr_array_free(destinations, TRUE);
   return count;
}
/* Passive AF tap: preserve the producer clock; no decimation. */
/* Feed a mono view of one explicitly chosen source lane. A dual-channel
 * hardware/transport buffer is a storage format, not a stereo graph wire. */
static void util_af_push_lane(const char *id, const int16_t *pcm, size_t frames,
                              unsigned rate, unsigned channels, unsigned lane) {
   if (channels == 1) {
      rr_af_spectrum_push_rate(id, pcm, frames, rate, 1);
      return;
   }
   int16_t mono[512];
   for (size_t offset = 0; offset < frames; offset += G_N_ELEMENTS(mono)) {
      const size_t n = MIN(frames - offset, G_N_ELEMENTS(mono));
      for (size_t i = 0; i < n; i++)
         mono[i] = pcm[(offset + i) * 2 + lane];
      rr_af_spectrum_push_rate(id, mono, n, rate, 1);
   }
}
static unsigned util_feed_af(const char *source, const int16_t *pcm, size_t frames,
                             const rr_pcm_stream_format_t *format) {
   if (format->format != RR_PCM_S16LE ||
       (format->channels != 1 && format->channels != 2))
      return 0;
   unsigned count = 0;
   /* The bound input's packet clock is authoritative. Do not prefer an
    * earlier high-rate session or wait for a timeout to accept a new rate. */
   const gint packet_rate=(gint)format->sample_rate_hz;
   for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
      utility_t *u = &utilities[slot - 1];
      if (!u->info.active || u->info.kind != RR_UTILITY_AF_VIEW)
         continue;
      const gboolean left = !strcmp(u->info.source_a, source);
      const gboolean right = !strcmp(u->info.source_b, source);
      if (!left && !right) continue;
      gboolean feed_left=left,feed_right=right;
      if (u->info.rate_auto) {
         for (unsigned lane=0; lane<2; lane++) {
            if (!(lane ? right : left)) continue;
            const gint previous = g_atomic_int_exchange(&u->af_auto_packet_rate[lane], packet_rate);
            if (previous != packet_rate)
               Log(LOG_INFO,"audio.graph.rate",
                   "AF Waterfall %u %s Auto: %d -> %d Hz (%s)",
                   slot,lane?"R":"L",previous,packet_rate,source);
         }
      } else if (format->sample_rate_hz!=u->info.rate_hz)
         continue; /* Fixed-rate AF view must not imply upstream SRC. */
      char id[64];
      util_id(slot, id, sizeof(id));
      /* L-only is mono. An interleaved producer contributes L and R only
       * to the independently connected destination pins. */
      if (feed_left) {
         rr_audio_graph_pcm_account(id, FALSE, frames);
         util_af_push_lane(id, pcm, frames, format->sample_rate_hz,
                           format->channels, 0);
         count++;
      }
      if (feed_right) {
         char right_id[80];
         g_snprintf(right_id, sizeof(right_id), "%s:right", id);
         /* A stereo buffer is one frame per time step, not two samples.
          * Separate right-only sources still contribute real input frames. */
         if (!feed_left) {
            rr_audio_graph_pcm_account(id, FALSE, frames);
         }
         util_af_push_lane(right_id, pcm, frames, format->sample_rate_hz,
                           format->channels, format->channels == 2 ? 1 : 0);
         count++;
      }
   }
   return count;
}
unsigned rr_audio_utility_feed_format_collect(const char *source, const void *pcm, size_t frames,
                                              const rr_pcm_stream_format_t *format, GPtrArray *destinations) {
   if (!source || !pcm || !frames || !format || !rr_pcm_stream_format_valid(format) ||
       audio_source_graph_muted(source)) {
      return 0;
   }
   /* Count recursion on this producer thread only: unrelated receivers
    * must not make each other hit the graph loop guard. */
   const unsigned depth = GPOINTER_TO_UINT(g_private_get(&utility_recursion_depth));
   if (depth >= RR_AUDIO_UTILITY_MAX) return 0;
   /* A producer can enter the utility mixer directly, without the usual
    * registered audio.c ingress. Protect its engine pointer/stream set
    * against core-thread live rate replacement. Recursive source epochs
    * are allowed for nested graph dispatch. Callers collecting shared
    * fanout destinations must retain their outer epoch through dispatch. */
   audio_pcm_source_epoch_begin();
   g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth + 1));
   unsigned count = util_feed_mixer(source, pcm, frames, format, destinations);
   count += util_feed_af(source, pcm, frames, format);
   if (format->format == RR_PCM_S16LE &&
       (format->channels == 1 || format->channels == 2)) {
      for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
         utility_t *u = &utilities[slot - 1];
         unsigned lane = 0;
         if (!u->info.active || u->info.kind != RR_UTILITY_RECORDER ||
             !recorder_source_match(u->info.source_a, source, &lane) ||
             lane >= format->channels) {
            continue;
         }
         char id[64];
         util_id(slot, id, sizeof(id));
         rr_audio_graph_pcm_account(id, FALSE, frames);
         if (format->channels == 1 || lane == 0) {
            rr_recordings_channel_push(u->info.recorder_channel, id, format->sample_rate_hz,
                                        pcm, frames, format->channels);
         } else {
            const int16_t *samples = pcm;
            int16_t mono[512];
            for (size_t offset = 0; offset < frames; offset += G_N_ELEMENTS(mono)) {
               const size_t n = MIN(frames - offset, G_N_ELEMENTS(mono));
               for (size_t j = 0; j < n; j++) {
                  mono[j] = samples[(offset + j) * 2 + 1];
               }
               rr_recordings_channel_push(u->info.recorder_channel, id, format->sample_rate_hz,
                                           mono, n, 1);
            }
         }
         count++;
      }
   }
   /* Inline processors run at their chosen clock (16/HQ).
    * A stereo producer is folded down explicitly
    * for mono utility sockets, never silently accepted by a stereo output.
    * Each chunk is bounded by util_process's existing 320-frame window.
    * Existing 16 kHz mono streams retain the original path below. */
   if (format->format == RR_PCM_S16LE &&
       (format->sample_rate_hz == 16000 || format->sample_rate_hz == 44100 ||
        format->sample_rate_hz == 48000) &&
       (format->channels == 1 || format->channels == 2)) {
      const int16_t *samples = pcm;
      for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
         utility_t *u = &utilities[slot - 1];
         if (!u->info.active || u->mixer ||
             u->info.kind == RR_UTILITY_AF_VIEW || u->info.kind == RR_UTILITY_RECORDER || u->info.kind == 'N') continue;
         gboolean primary = !strcmp(u->info.source_a, source);
         gboolean secondary = u->info.kind == 'W' && !strcmp(u->info.source_b, source);
         /* Stereo HQ bus -> two independent mono A/B Out switches.
          * Channel-qualified connections are persisted as source IDs,
          * but dispatch on the actual stereo bus, with no L+R fold-down.
          * This is an explicit channel tap, not an implicit converter. */
         const bool hq_switch = u->info.kind == 'D' &&
            !strcmp(source, "local.mix.rx.hq") && format->channels == 2;
         const bool hq_left = hq_switch &&
            !strcmp(u->info.source_a, "local.mix.rx.hq.L");
         const bool hq_right = hq_switch &&
            !strcmp(u->info.source_a, "local.mix.rx.hq.R");
         primary |= hq_left || hq_right;
         if (!primary && !secondary) continue;
         char id[64];
         util_id(slot, id, sizeof(id));
         const unsigned input = primary ? 0 : 1;
         if (primary && u->info.rate_auto &&
             (strchr("FGSLVCYlbh",u->info.kind) || u->info.kind=='Z'))
            g_atomic_int_set(&u->auto_input_packet_rate, (gint)format->sample_rate_hz);
         /* At zero reduction Beep Buster is a transparent graph path at
          * the currently negotiated native LQ/HQ clock. Keep the original
          * samples and frame count; never add an invisible SRC or funnel
          * HQ audio through a 16 kHz processing loop. Stereo needs its
          * explicit mono lane selection and does not qualify. */
         if (primary && u->info.kind == 'F' &&
             format->channels == 1 &&
             format->sample_rate_hz == u->info.rate_hz &&
             (util_bypass(u) || util_notch_reduction(u) <= 0.f)) {
            g_atomic_int_set(&u->notch_fast_bypass_active,1);
            if(!g_atomic_int_get(&u->notch_module_bypass_synced) &&
               pb_notch_fast_bypass(slot))
               g_atomic_int_set(&u->notch_module_bypass_synced,1);
            util_notch_clear_telemetry(&u->info);
            u->notch_input_us = g_get_monotonic_time();
            const bool detector_valid=g_atomic_int_get(&u->notch_module_bypass_synced)!=0;
             u->notch_updated_us = detector_valid ? u->notch_input_us : 0;
            if (u->notch_input_stalled) {
               Log(LOG_INFO, "audio.autonotch", "%s input PCM resumed from %s",
                   id, u->info.source_a);
               u->notch_input_stalled = false;
            }
            rr_logic_signal(id,detector_valid,false);
             rr_audio_graph_pcm_account(id, FALSE, frames);
            if (!u->info.muted_pcm && !audio_local_rx_push_pcm(id, samples, frames))
               Log(LOG_WARN, "audio.autonotch", "%s bypass output rejected by graph engine", id);
            count++;
            continue;
         }
         const bool needs_src = u->info.rate_hz != format->sample_rate_hz;
         if(pb_utility_module(u->info.kind) && needs_src) {
            /* Clock-invalid native DSP wire is retained but cannot execute. */
            continue;
         }
         /* Lifetime and FIR history are serialized with connection edits.
          * Never allocate a new converter while dispatching PCM. */
         for (size_t offset = 0; offset < frames; offset += 320) {
            size_t n = MIN(frames - offset, (size_t)320);
            int16_t mono[320], output_mono[1024];
            for (size_t i = 0; i < n; i++) {
               size_t index = (offset + i) * format->channels;
               int32_t value = samples[index];
               if (format->channels == 2) {
                  if (hq_right)
                     value = samples[index + 1];
                  else if (!hq_left)
                     value = (value + samples[index + 1]) / 2;
               }
               mono[i] = (int16_t)value;
            }
            const int16_t *processed = mono;
            size_t output_frames = n;
            if (needs_src) {
               /* The shared FIR operates on interleaved stereo; duplicate
                * mono only within a bounded stack buffer. The stage was
                * allocated when the source format/wire was registered. */
               g_mutex_lock(&u->input_src_lock);
               rr_ag_rate_transition_t *tx = u->input_src[input];
               const bool staged = tx &&
                  u->input_src_rate[input] == format->sample_rate_hz;
               /* The transition was published only after its FIR and
                * bounded scratch buffers were prepared successfully.
                * The PCM path holds the lock through the conversion,
                * then releases it before invoking downstream effects. */
               const bool converted_ok = staged &&
                  rr_audio_graph_rate_transition_convert(
                     tx, 2, mono, n, 1, output_mono,
                     G_N_ELEMENTS(output_mono), &output_frames);
               g_mutex_unlock(&u->input_src_lock);
               if (!converted_ok)
                  continue;
               processed = output_mono;
            }
            for (size_t begin = 0; begin < output_frames; begin += 320) {
               const size_t part = MIN((size_t)320, output_frames - begin);
               if (secondary) {
                  for (size_t i = 0; i < part; i++)
                     u->other[i] = (float)processed[begin + i] / 32768.f;
                  u->other_valid = true;
                  u->other_updated_us = g_get_monotonic_time();
               }
               if (primary) {
                  rr_audio_graph_pcm_account(id, FALSE, part);
                  util_process(u, id, processed + begin, part);
               }
            }
         }
         count++;
      }
   }
   g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth));
   audio_pcm_source_epoch_end();
   return count;
}
unsigned rr_audio_utility_feed_format(const char *source, const void *pcm, size_t frames,
                                       const rr_pcm_stream_format_t *format) {
   return rr_audio_utility_feed_format_collect(source, pcm, frames, format, NULL);
}
unsigned rr_audio_utility_feed(const char *source, const int16_t *pcm, size_t frames) {
   const rr_pcm_stream_format_t format = {16000, 1, RR_PCM_S16LE};
   return rr_audio_utility_feed_format(source, pcm, frames, &format);
}
/* One bounded core-side retune per scan. Retry after a busy TX/module
 * barrier or late registration; a producer never allocates DSP state.
 * Round-robin traversal prevents one failing block starving its peers. */
static void util_auto_reconcile(void) {
   static gint64 next_scan;
   static unsigned cursor;
   const gint64 now = g_get_monotonic_time();
   if (now < next_scan || pb_tx_ongoing()) return;
   next_scan = now + 250000;
   for (unsigned n=0; n<RR_AUDIO_UTILITY_MAX; n++) {
      const unsigned i = cursor++ % RR_AUDIO_UTILITY_MAX;
      utility_t *u=&utilities[i];
      if (!u->info.active || !u->info.rate_auto || now < u->auto_retry_at)
         continue;
      const bool mixer=u->mixer && strchr("MTEPJ",u->info.kind);
      const bool native=strchr("FGSLVCYlbhZ",u->info.kind)!=NULL;
      if (!mixer && !native) continue;
      const unsigned wanted=mixer ? util_mixer_auto_rate(u) : util_auto_input_rate(u);
      if ((wanted!=16000 && wanted!=44100 && wanted!=48000) || wanted==u->info.rate_hz)
         continue;
      u->auto_retry_at=now+G_USEC_PER_SEC;
      if (mixer) (void)util_mixer_rate_set(i+1,0.f);
      else if (u->info.kind=='Z') (void)util_output_switch_rate_set(i+1,0.f);
      else (void)util_native_rate_set(i+1,0.f);
      break;
   }
}
static gboolean noise_tick(gpointer unused) {
   (void)unused;
   if (!audio_enabled) {
      for (unsigned s = 1; s <= RR_AUDIO_UTILITY_MAX; s++) {
         utility_t *u = &utilities[s - 1];
         if (u->info.active && u->info.kind == 'Y' && u->tone_updated_us) {
            char id[64];
            util_id(s, id, sizeof(id));
            util_tone_reset(u, id);
         }
      }
      return G_SOURCE_CONTINUE;
   }
   util_listener_autofollow();
   util_auto_reconcile();
   for (unsigned s = 1; s <= RR_AUDIO_UTILITY_MAX; s++) {
      utility_t *u = &utilities[s - 1];
      if (!u->info.active) {
         continue;
      }
      /* Report upstream cadence separately from DSP processing cost.
       * A starving proc.utility output can otherwise be misdiagnosed as
       * excessive CPU when Kiwi/fwdsp simply stopped delivering frames. */
      if (u->info.kind == 'F' &&
          (!u->notch_diag_report_us ||
           g_get_monotonic_time() - u->notch_diag_report_us >= 60 * G_USEC_PER_SEC)) {
         const gint gaps = g_atomic_int_exchange(&u->notch_gap_events, 0);
         const gint slow = g_atomic_int_exchange(&u->notch_slow_calls, 0);
         const gint max_us = g_atomic_int_exchange(&u->notch_max_work_us, 0);
         u->notch_diag_report_us = g_get_monotonic_time();
         if (gaps || slow) {
            char name[64];
            util_id(s, name, sizeof(name));
            Log(LOG_WARN, "audio.autonotch",
                "%s upstream/60s source=%s gaps-over-60ms=%d "
                "DSP-calls-over-20ms=%d max-DSP-us=%d",
                name, u->info.source_a, gaps, slow, max_us);
         }
      }
      /* The PCM-driven diagnostics cannot log if PCM stops arriving.
       * Watch for a stall in the core timer instead, including at 0 dB. */
      if (u->info.kind == 'F' && u->info.source_a[0] &&
          u->notch_input_us && !u->notch_input_stalled &&
          g_get_monotonic_time() - u->notch_input_us > G_USEC_PER_SEC) {
         char id[64];
         util_id(s, id, sizeof(id));
         rr_audio_stream_status_t status = {0};
         const bool registered = audio_local_rx_status(id, &status);
         Log(LOG_WARN, "audio.autonotch",
             "%s input PCM stalled source=%s output_route=%c output_registered=%s output_muted=%s",
             id, u->info.source_a,
             registered && strchr("LRSM", status.route) ? status.route : '?',
             registered ? "yes" : "no", u->info.muted_pcm ? "yes" : "no");
         u->notch_input_stalled = true;
      }
      if (u->info.kind == 'F' && u->notch_updated_us &&
          !util_detector_fresh(u->notch_updated_us,200000)) {
         u->notch_updated_us=0;
         util_notch_clear_telemetry(&u->info);
         char id[64];
         util_id(s, id, sizeof(id));
         rr_logic_signal(id,false,false);
      }
      if (u->info.kind == 'Y' && u->tone_updated_us && g_get_monotonic_time() - u->tone_updated_us > 100000) {
         char id[64];
         util_id(s, id, sizeof(id));
         util_tone_reset(u, id);
      }
      if (u->info.kind == 'V' && u->speech_updated_us && g_get_monotonic_time() - u->speech_updated_us > 200000) {
         u->info.speech_detected = false;
         u->speech_updated_us = 0;
         char id[64];
         util_id(s, id, sizeof(id));
         rr_logic_signal(id, false, false);
      }
      if (u->mixer) {
         /* Inactive listeners have no live PCM clock. An abandoned or
          * disconnected input must not leave its thread burning CPU. */
         if ((u->info.kind == 'E' || u->info.kind == 'P' || u->info.kind == 'J') && u->mixer_running && g_get_monotonic_time() - u->last_mix_input_us > 2000000) {
            rr_audio_engine_stop(u->mixer);
            u->mixer_running = false;
         }
         int16_t pcm[2][960];
         size_t frames = 0;
         g_mutex_lock(&u->mix_lock);
         bool ready = u->mix_ready;
         if (ready) {
            frames = u->mix_frames;
            memcpy(pcm, u->mix_pcm, sizeof(pcm));
            u->mix_ready = false;
         }
         g_mutex_unlock(&u->mix_lock);
         if (ready && !u->info.muted_pcm) {
            char id[64];
            util_id(s, id, sizeof(id));
            if(u->info.kind=='J') {
               const unsigned selected=(unsigned)constrain(
                  roundf(util_control(u)),0.f,RR_AUDIO_SWITCH_INPUT_MAX);
               int16_t processed[960];
               if(!pb_process_input_switch(s,pcm[0],processed,frames,selected))
                  continue; /* Missing/Off/invalid multiport provider. */
               audio_local_rx_push_pcm(id,processed,frames);
            } else
            audio_local_rx_push_pcm(id, pcm[0], frames);
            if (u->info.kind == 'T' || u->info.kind == 'E') {
               char second[64];
               g_snprintf(second, sizeof(second), "%s.B", id);
               audio_local_rx_push_pcm(second, pcm[1], frames);
            }
         }
         continue;
      }
      if (rr_audio_utility_testgen(u->info.kind)) {
         if (!u->info.muted_pcm) {
            double params[5];
            memcpy(params, u->info.generator_params, sizeof(params));
            bool valid = true;
            for (unsigned k = 0; k < 5; k++) {
               if (!u->info.generator_sources[k][0]) {
                  continue;
               }
               double value = 0.;
               if (!audio_numeric_source_value(u->info.generator_sources[k], &value) || !isfinite(value)) {
                  valid = false;
                  break;
               }
               params[k] = k == 0 ? value / 100. : value;
            }
            /* Invalid wired controls fail silent, not to a saved tone. */
            char id[64];
            int16_t pcm[960];
            const unsigned frames = u->info.rate_hz / 50u;
            util_id(s, id, sizeof(id));
            if (frames && frames <= G_N_ELEMENTS(pcm)) {
               if (!valid || !pb_gen_render(s,params,pcm,frames))
                  memset(pcm,0,frames*sizeof(*pcm));
               audio_local_rx_push_pcm(id, pcm, frames);
               if (u->info.generator_mic_src) {
                  audio_utility_mic_src_feed(id, pcm, frames, u->info.rate_hz);
               }
            }
         }
         continue;
      }
      if (u->info.kind != 'N' || u->info.muted_pcm) {
         continue;
      }
      /* A 20 ms source tick follows its actual LQ/HQ output clock.
       * 16k=320, 44.1k=882, 48k=960 PCM frames; never publish a
       * 16k-sized buffer with an HQ format declaration. */
      const unsigned frames=u->info.rate_hz/50u;
      if(!frames || frames>960 || frames*50u!=u->info.rate_hz)
         continue;
      float out[960];
      int16_t pcm[960];
      bool enabled = !u->info.control[0] || util_control(u) >= .5f;
      if(!pb_render_noise_source(s,out,frames,enabled,u->info.value))
         memset(out,0,frames*sizeof(*out)); /* Missing module: silence. */
      for (unsigned i = 0; i < frames; i++) {
         pcm[i] = (int16_t)lrintf(constrain(out[i], -1.f, 32767.f / 32768.f) * 32768.f);
      }
      char id[64];
      util_id(s, id, sizeof(id));
      audio_local_rx_push_pcm(id, pcm, frames);
   }
   return G_SOURCE_CONTINUE;
}
/* Persisted graph nodes remain visible when their executable module is
 * absent. Their audio must fail closed until a compatible module loads. */
static bool util_module_ready(unsigned slot, const utility_t *u) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || !u || !u->info.active)
      return false;
   const unsigned index = slot - 1;
   if (rr_audio_utility_testgen(u->info.kind))
      return pb_gen_lease[index] && pb_gen_instance[index];
   const pb_utility_module_desc_t *desc=pb_utility_module(u->info.kind);
   if (desc && desc->family == PB_UTILITY_MODULE_MULTIPORT)
      return pb_switch_lease[index] && pb_switch_instance[index];
   if (desc && desc->family == PB_UTILITY_MODULE_PCM)
      return pb_slots[index].lease && pb_slots[index].instance;
   return true; /* Routing/recording/visualization orchestration. */
}
void rr_audio_utility_publish(rr_audio_graph_t *graph) {
   if (!graph) {
      return;
   }
   /* First register every processor in its actual kind. Registering
    * external source references before all processors exist could create
    * a fake SOURCE node for a downstream processor connected to an
    * upstream utility whose slot happens to appear later. */
   for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
      utility_t *u = &utilities[slot - 1];
      if (!u->info.active) {
         continue;
      }
      char id[64];
      util_id(slot, id, sizeof(id));
      if (!rr_audio_graph_add_node(graph, id, (rr_audio_utility_radio_view(u->info.kind) ||
                                               u->info.kind == RR_UTILITY_RECORDER) ? RR_AG_SINK : RR_AG_PROCESSOR)) {
         continue;
      }
      rr_audio_graph_set_input_policy(graph, id, u->info.kind == 'R' || (rr_audio_utility_radio_view(u->info.kind) && u->info.kind != RR_UTILITY_AF_VIEW) ?
                                      RR_AG_INPUT_SINGLE : u->mixer ? RR_AG_INPUT_MIX : RR_AG_INPUT_PER_CHANNEL);
      /* Mixers and the explicit resampler accept source-native PCM;
       * only their outputs are fixed to the block clock. Inline DSP has
       * matching input/output clocks and must not silently resample. */
      if (u->info.kind == RR_UTILITY_AF_VIEW) {
         /* Auto is a rate-agnostic passive PCM sink, not the 16 kHz
          * default inherited from graph node creation. Fixed mode
          * advertises its actual input constraint. Never synthesize an
          * output clock for a visualization-only block. */
         rr_audio_graph_set_pcm_rates(graph, id,
                                      u->info.rate_auto ? 0u : u->info.rate_hz, 0u);
      } else if (u->info.kind != RR_UTILITY_RECORDER) {
         guint32 input_rate = u->mixer || u->info.kind == 'N' ||
                              rr_audio_utility_testgen(u->info.kind) ? 0 : u->info.rate_hz;
         rr_audio_graph_set_pcm_rates(graph, id, input_rate, u->info.rate_hz);
      }
      const bool executable = util_module_ready(slot, u);
      rr_audio_graph_set_health(graph, id, executable ? RR_AG_HEALTHY : RR_AG_FAILED);
      rr_audio_graph_set_route(graph, id, u->info.route);
      if (u->info.kind == 'Z') {
         for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
            char lane[64];
            rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
            if (rr_audio_graph_add_node(graph, lane, RR_AG_SOURCE)) {
               rr_audio_graph_set_pcm_rates(graph, lane, 0, u->info.rate_hz);
               rr_audio_graph_set_health(graph, lane,
                                         executable ? RR_AG_HEALTHY : RR_AG_FAILED);
               char *key = g_strdup_printf("audio.graph.%s.route", lane);
               char *saved = rrclient_database_setting_get(key);
               const char route = saved && saved[0] && !saved[1] &&
                                  strchr("LRSM", saved[0]) ? saved[0] : 'M';
               rr_audio_graph_set_route(graph, lane, route);
               if (route != 'M') {
                  const unsigned mask = route == 'L' ? RR_AG_CHANNEL_LEFT :
                     route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO;
                  rr_audio_graph_add_port_link(graph, lane,
                     u->info.rate_hz > 16000 ? "local.mix.rx.hq" : "local.mix.rx.lq",
                     RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, mask);
               }
               g_free(saved);
               g_free(key);
            }
         }
      }
      for (unsigned k = 0; k < 2; k++) {
         if (!u->input_src[k] || !u->input_src_rate[k]) continue;
         char converter[64];
         g_snprintf(converter, sizeof(converter), "auto.resample.utility%u.%c",
                    slot, k ? 'B' : 'A');
         if (rr_audio_graph_add_node(graph, converter, RR_AG_PROCESSOR) &&
             rr_audio_graph_set_pcm_rates(graph, converter,
                                          u->input_src_rate[k], u->info.rate_hz)) {
            rr_audio_graph_set_health(graph, converter, RR_AG_HEALTHY);
         }
      }
   }
   for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
      utility_t *u = &utilities[slot - 1];
      if (!u->info.active) {
         continue;
      }
      char id[64];
      util_id(slot, id, sizeof(id));
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         if (!u->mix_masks[j]) {
            continue;
         }
         const char *source = u->mix_sources[j];
         char parent[64];
         unsigned index = 0;
         char side = 0, tail = 0;
         unsigned channel = RR_AG_CHANNEL_LEFT;
         if (sscanf(source, "proc.utility.%u.%c%c", &index, &side, &tail) == 2 && side == 'B') {
            util_id(index, parent, sizeof(parent));
            source = parent;
            channel = RR_AG_CHANNEL_RIGHT;
         } else if (sscanf(source, "osc.%u.%c%c", &index, &side, &tail) == 2 && (side == 'I' || side == 'Q')) {
            g_snprintf(parent, sizeof(parent), "osc.%u", index);
            source = parent;
            channel = side == 'Q' ? 2 : 1;
         } else if (sscanf(source, "proc.lv2.%u.%c%c", &index, &side, &tail) == 2 && (side == 'L' || side == 'R')) {
            g_snprintf(parent, sizeof(parent), "proc.lv2.%u", index);
            source = parent;
            channel = side == 'R' ? 2 : 1;
         } else if (sscanf(source, "soundboard.%u.%c%c", &index, &side, &tail) == 2 && side == 'R') {
            g_snprintf(parent, sizeof(parent), "soundboard.%u", index);
            source = parent;
            channel = 2;
         }
         rr_audio_graph_add_port_link(graph, source, id, RR_AG_NORMAL, channel, u->mix_masks[j]);
      }
      for (unsigned input = 0; input < 2; input++) {
         const char *source = input ? u->info.source_b : u->info.source_a;
         if (!source[0]) continue;
         unsigned source_pin = RR_AG_CHANNEL_LEFT;
         char recorder_source[64];
         if (u->info.kind == RR_UTILITY_RECORDER) {
            g_strlcpy(recorder_source, source, sizeof(recorder_source));
            size_t len = strlen(recorder_source);
            if (len > 2 && recorder_source[len - 2] == ':' && strchr("LR", recorder_source[len - 1])) {
               source_pin = recorder_source[len - 1] == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
               recorder_source[len - 2] = 0;
               source = recorder_source;
            }
         }
         /* Preserve the selected output socket of the HQ stereo mixer.
          * The PCM subscription still uses local.mix.rx.hq itself. */
         if (u->info.kind == 'D' && !strcmp(source, "local.mix.rx.hq.L"))
            source = "local.mix.rx.hq";
         else if (u->info.kind == 'D' &&
                  !strcmp(source, "local.mix.rx.hq.R")) {
            source = "local.mix.rx.hq";
            source_pin = RR_AG_CHANNEL_RIGHT;
         }
         const unsigned destination_pin = input ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
         if (!u->input_src[input]) {
            rr_audio_graph_add_port_link(graph, source, id, RR_AG_NORMAL,
                                         source_pin, destination_pin);
            continue;
         }
         /* This converter really exists in the receiving inline FX worker.
          * It belongs to the input boundary, never to an editable effect
          * block; hiding it collapses only the visual through-wire. */
         char converter[64];
         g_snprintf(converter, sizeof(converter), "auto.resample.utility%u.%c",
                    slot, input ? 'B' : 'A');
         if (rr_audio_graph_add_port_link(graph, source, converter, RR_AG_NORMAL,
                                          source_pin, RR_AG_CHANNEL_LEFT))
            rr_audio_graph_add_port_link(graph, converter, id, RR_AG_NORMAL,
                                         RR_AG_CHANNEL_LEFT, destination_pin);
      }
      if (rr_audio_utility_testgen(u->info.kind)) {
         unsigned ordinal = 0;
         const unsigned mask = rr_audio_utility_generator_mask(u->info.kind);
         for (unsigned k = 0; k < 5; k++) {
            if (!(mask & (RR_UTILITY_GENERATOR_LEVEL << k))) {
               continue;
            }
            if (u->info.generator_sources[k][0]) {
               rr_audio_graph_add_numeric_link(graph, u->info.generator_sources[k], id, ordinal);
            }
            ordinal++;
         }
      }
      if (rr_audio_utility_filter(u->info.kind)) {
         for (unsigned k = 0; k < 2; k++) {
            if (u->info.filter_sources[k][0]) {
               rr_audio_graph_add_numeric_link(graph, u->info.filter_sources[k], id, k);
            }
         }
      }
      if (u->info.kind == 'Y') {
         for (unsigned k = 0; k < 3; k++) {
            if (u->info.tone_sources[k][0]) {
               rr_audio_graph_add_numeric_link(graph, u->info.tone_sources[k], id, k);
            }
         }
      }
      if (u->info.kind == 'F' && u->info.sensitivity_source[0])
         rr_audio_graph_add_numeric_link(graph,u->info.sensitivity_source,id,2);
      if (u->info.kind == 'F' && u->info.bypass_source[0])
         rr_audio_graph_add_numeric_link(graph,u->info.bypass_source,id,1);
      if (u->info.control[0]) {
         char source[64];
         g_strlcpy(source, u->info.control, sizeof(source));
         unsigned speech_slot = 0;
         char extra = 0;
         if (sscanf(source, "control.speech.%u%c", &speech_slot, &extra) == 1 && speech_slot >= 1 && speech_slot <= RR_AUDIO_UTILITY_MAX &&
             utilities[speech_slot - 1].info.active && utilities[speech_slot - 1].info.kind == 'V') {
            util_id(speech_slot, source, sizeof(source));
         }
         rr_audio_graph_add_numeric_link(graph, source, id, 0);
      }
      if (u->info.tx_mask) {
         const char *target = u->info.rate_hz == 16000 ? "local.mix.tx.lq" : "local.mix.tx.hq";
         rr_audio_graph_add_port_link(graph, id, target, RR_AG_NORMAL,
                                      RR_AG_CHANNEL_LEFT, u->info.tx_mask);
      }
      if (u->info.generator_mic_src) {
         rr_audio_graph_add_port_link(graph, id, "local.dsp0.mic.resample.lq",
                                      RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT);
      }
      if (u->info.route != 'M') {
         rr_audio_graph_add_port_link(graph, id, u->info.rate_hz > 16000 ? "local.mix.rx.hq" : "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT,
                                      u->info.route == 'L'   ? RR_AG_CHANNEL_LEFT
                                      : u->info.route == 'R' ? RR_AG_CHANNEL_RIGHT
                                                             : RR_AG_CHANNEL_STEREO);
      }
      if ((u->info.kind == 'D' || u->info.kind == 'T' || u->info.kind == 'E') && u->info.route_b != 'M') {
         rr_audio_graph_add_port_link(graph, id, u->info.rate_hz > 16000 ? "local.mix.rx.hq" : "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_RIGHT,
                                      u->info.route_b == 'L'   ? RR_AG_CHANNEL_LEFT
                                      : u->info.route_b == 'R' ? RR_AG_CHANNEL_RIGHT
                                                               : RR_AG_CHANNEL_STEREO);
      }
   }
}
/* The DSP utility implementation registers its own live-instance resolver.
 * No script or GTK dispatcher needs to recognize the utility family. */
static rr_block_property_registration_t *utility_property_registration;
static bool utility_property_resolve(const char *id,void *user,rr_block_property_binding_t *out) {
   (void)user;
   unsigned slot=utility_property_slot(id);
   if(!slot || !rr_audio_utility_properties(slot,NULL,0)) return false;
   *out=(rr_block_property_binding_t){.provider=&rr_audio_utility_property_provider};
   return true;
}
/* The startup and explicit Restore Block paths use the same saved
 * configuration. Never reconstruct a block from a display-only snapshot. */
static void utility_restore_slot(unsigned slot) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || utilities[slot - 1].info.active)
      return;
   char key[96];
   util_key(key, sizeof(key), slot, "kind");
   char *kind = rrclient_database_setting_get(key);
   if (!kind || !kind[0] || !valid_kind(kind[0])) {
      g_free(kind);
      return;
   }
   util_key(key, sizeof(key), slot, "rate");
   char *saved_rate = rrclient_database_setting_get(key);
   float rate = saved_rate ? (float)g_ascii_strtod(saved_rate, NULL) : 16000.f;
   if ((kind[0] == 'R' && (!saved_rate || !strcmp(saved_rate, "auto"))) ||
        ((strchr("FGSLVCYlbh",kind[0]) || kind[0]=='Z' ||
           kind[0]==RR_UTILITY_AF_VIEW || strchr("MTEPJ",kind[0])) &&
          saved_rate && !strcmp(saved_rate,"auto"))) {
      rate = 0.f;
   }
   g_free(saved_rate);
   util_apply(&(rr_audio_utility_request_t){.action = 'A', .slot = slot, .kind = kind[0], .value = rate, .property = "restore"});
   g_free(kind);
   if (!utilities[slot - 1].info.active)
      return; /* Do not apply properties to a failed or occupied slot. */
   const struct {
      const char *key;
      char action;
   } binds[] = {{"input", 'I'}, {"input_b", 'J'}, {"control", 'C'}};
   for (unsigned i = 0; i < G_N_ELEMENTS(binds); i++) {
      util_key(key, sizeof(key), slot, binds[i].key);
      char *value = rrclient_database_setting_get(key);
      if (value && *value) {
         rr_audio_utility_request_t req = {.slot = slot, .action = binds[i].action};
         g_strlcpy(req.source, value, sizeof(req.source));
         util_apply(&req);
      }
      g_free(value);
   }
   if (utilities[slot - 1].info.kind == 'F') {
      util_key(key,sizeof(key),slot,"sensitivity_source");
      char *sensitivity_wire=rrclient_database_setting_get(key);
      if (sensitivity_wire && *sensitivity_wire) {
         rr_audio_utility_request_t req={.slot=slot,.action='W',.port_id=RR_UTILITY_SENSITIVITY,.value=1.f};
         g_strlcpy(req.source,sensitivity_wire,sizeof(req.source));
         util_apply(&req);
      }
      g_free(sensitivity_wire);
      util_key(key,sizeof(key),slot,"bypass_source");
      char *value=rrclient_database_setting_get(key);
      if (value && *value) {
         rr_audio_utility_request_t req={.slot=slot,.action='W',.port_id=RR_UTILITY_BYPASS,.value=1.f};
         g_strlcpy(req.source,value,sizeof(req.source));
         util_apply(&req);
      }
      g_free(value);
   }
   if (rr_audio_utility_testgen(utilities[slot - 1].info.kind)) {
      for (unsigned k = 0; k < 5; k++) {
         util_key(key, sizeof(key), slot, generator_binding_keys[k]);
         char *value = rrclient_database_setting_get(key);
         if (value && *value) {
            rr_audio_utility_request_t req = {.slot = slot, .action = 'W',
               .port_id = RR_UTILITY_GENERATOR_LEVEL << k, .value = 1.f};
            g_strlcpy(req.source, value, sizeof(req.source));
            util_apply(&req);
         }
         g_free(value);
      }
   }
   if (rr_audio_utility_filter(utilities[slot - 1].info.kind)) {
      for (unsigned k = 0; k < 2; k++) {
         util_key(key, sizeof(key), slot, filter_binding_keys[k]);
         char *value = rrclient_database_setting_get(key);
         if (value && *value) {
            rr_audio_utility_request_t req = {.slot = slot, .action = 'W',
               .port_id = rr_audio_utility_numeric_port(utilities[slot - 1].info.kind, k), .value = 1.f};
            g_strlcpy(req.source, value, sizeof(req.source));
            util_apply(&req);
         }
         g_free(value);
      }
   }
   if (utilities[slot - 1].info.kind == 'Y') {
      for (unsigned k = 0; k < 3; k++) {
         util_key(key, sizeof(key), slot, tone_binding_keys[k]);
         char *value = rrclient_database_setting_get(key);
         if (value && *value) {
            rr_audio_utility_request_t req = {.slot = slot, .action = 'W', .port_id = rr_audio_tone_port_id(k), .value = 1.f};
            g_strlcpy(req.source, value, sizeof(req.source));
            util_apply(&req);
         }
         g_free(value);
      }
   }
   util_key(key, sizeof(key), slot, "tx_mask");
   char *tx_mask = rrclient_database_setting_get(key);
   const unsigned mask = tx_mask ? (unsigned)g_ascii_strtoull(tx_mask, NULL, 10) : 0;
   g_free(tx_mask);
   if (mask && mask <= 3) {
      /* Restore in one operation so a failed second ear cannot lose
       * the originally saved mask. */
      char id[64];
      util_id(slot, id, sizeof(id));
      utility_t *u = &utilities[slot - 1];
      if (u->info.active && audio_utility_set_tx_route(id, u->info.rate_hz, mask)) {
         u->info.tx_mask = mask;
      }
   }
   util_key(key, sizeof(key), slot, "mic_src");
   char *mic_src = rrclient_database_setting_get(key);
   if (mic_src && !strcmp(mic_src, "1")) {
      util_apply(&(rr_audio_utility_request_t){.slot = slot, .action = 'r', .value = 1.f});
   }
   g_free(mic_src);
   util_key(key, sizeof(key), slot, "route");
   char *route = rrclient_database_setting_get(key);
   if (route && route[0] && strchr("LRSM", route[0])) {
      util_apply(&(rr_audio_utility_request_t){.slot = slot, .action = 'O', .route = route[0]});
   }
   g_free(route);
   util_key(key, sizeof(key), slot, "route_b");
   route = rrclient_database_setting_get(key);
   if (route && route[0] && strchr("LRSM", route[0])) {
      util_apply(&(rr_audio_utility_request_t){.slot = slot, .action = 'Q', .route = route[0]});
   }
   g_free(route);
   util_key(key, sizeof(key), slot, "muted_pcm");
   char *muted = rrclient_database_setting_get(key);
   if (muted && !strcmp(muted, "1")) {
      util_apply(&(rr_audio_utility_request_t){.action = 'U', .slot = slot, .value = 1.f});
   }
   g_free(muted);
   if (utilities[slot - 1].mixer) {
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         char name[32];
         g_snprintf(name, sizeof(name), "mix.%u", j);
         util_key(key, sizeof(key), slot, name);
         char *value = rrclient_database_setting_get(key);
         if (value && value[0] >= '1' && value[0] <= '3' && value[1] == ':' && value[2]) {
            rr_audio_utility_request_t req = {
               .slot = slot,
               .port_id = utilities[slot - 1].info.kind == 'J' ? j + 1u : 0u
            };
            g_strlcpy(req.source, value + 2, sizeof(req.source));
            unsigned mask = value[0] - '0';
            if (mask & 1) {
               req.action = 'I';
               util_apply(&req);
            }
            if (mask & 2) {
               req.action = 'J';
               util_apply(&req);
            }
         }
         g_free(value);
      }
   }
   if (utilities[slot - 1].info.kind == 'E' || utilities[slot - 1].info.kind == 'P') {
      for (unsigned j = 0; j < RR_AUDIO_MIX_INPUT_MAX; j++) {
         utility_t *listener = &utilities[slot - 1];
         if (!listener->mix_masks[j]) {
            continue;
         }
         char name[32];
         g_snprintf(name, sizeof(name), "enabled.%u", j);
         util_key(key, sizeof(key), slot, name);
         char *saved = rrclient_database_setting_get(key);
         if (saved && (saved[0] == '0' || saved[0] == '1') && saved[1] == ':' && !strcmp(saved + 2, listener->mix_sources[j])) {
            listener->mix_checked[j] = saved[0] == '1';
         }
         g_free(saved);
      }
      util_key(key, sizeof(key), slot, "manual");
      char *manual = rrclient_database_setting_get(key);
      if (!manual) {
         util_key(key, sizeof(key), slot, "selected");
         manual = rrclient_database_setting_get(key);
      }
      if (manual) {
         g_strlcpy(utilities[slot - 1].info.manual_source, manual, sizeof(utilities[slot - 1].info.manual_source));
         g_free(manual);
      }
      util_key(key, sizeof(key), slot, "auto");
      char *auto_setting = rrclient_database_setting_get(key);
      bool enabled = !auto_setting || strcmp(auto_setting, "0");
      g_free(auto_setting);
      utilities[slot - 1].info.auto_follow = enabled;
      /* Manual checked inputs are tracked in mix_checked[], never by
       * the Auto-only selected_source field. */
   }
   const char *props[] = {"recorder_format", "recorder_tail_ms", "recorder_pause_silence", "generator_level", "generator_frequency", "generator_second", "generator_end", "generator_seconds", "filter_hz", "filter_q", "tone_hz", "tone_tolerance_hz", "tone_minimum_dbfs", "tone_minimum_purity", "threshold", "offset", "level", "ceiling", "mode", "adaptive", "comfort", "select", "reduction_db", "sensitivity", "notch_hold_ms", "notch_cw_tail_ms", "notch_carrier_tail_ms", "notch_cw_detect_ms", "notch_carrier_detect_ms", "notch_max_cw", "notch_max_carriers", "notch_cw_enabled", "notch_carrier_enabled"};
   for (unsigned i = 0; i < G_N_ELEMENTS(props); i++) {
      util_key(key, sizeof(key), slot, props[i]);
      char *value = rrclient_database_setting_get(key);
      if (value && *value) {
         char *end = NULL;
         double v = g_ascii_strtod(value, &end);
         if (end != value && !*end && isfinite(v)) {
            rr_audio_utility_request_t req = {.action = 'P', .slot = slot, .value = (float)v};
            g_strlcpy(req.property, props[i], sizeof(req.property));
            util_apply(&req);
         }
      }
      g_free(value);
   }
}

void rr_audio_utility_init(void) {
   pb_start();
   if(!utility_property_registration)
      utility_property_registration=rr_block_property_register(utility_property_resolve,NULL);
   utility_restoring = true;
   if (!utility_token) {
      utility_token = event_on_message_domain_token(RR_AUDIO_UTILITY_EVENT, util_request_core, NULL, "core");
   }
   for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++)
      utility_restore_slot(slot);
   utility_restoring = false;
   utility_macro_register();
   if (!noise_timer) {
      noise_timer = g_timeout_source_new(20);
      g_source_set_callback(noise_timer, noise_tick, NULL, NULL);
      g_source_attach(noise_timer, rrclient_core_context());
   }
}
void rr_audio_utility_stop(void) {
   pb_stop();
   if (noise_timer) {
      g_source_destroy(noise_timer);
      g_source_unref(noise_timer);
      noise_timer = NULL;
   }
   for (unsigned slot = 1; slot <= RR_AUDIO_UTILITY_MAX; slot++) {
      if (utilities[slot - 1].info.active) {
         char id[64];
         util_id(slot, id, sizeof(id));
         if (utilities[slot - 1].info.tx_mask) {
            audio_utility_set_tx_route(id, utilities[slot - 1].info.rate_hz, 0);
         }
         if (utilities[slot - 1].info.generator_mic_src) {
            audio_utility_mic_src_bind(id, utilities[slot - 1].info.rate_hz, false);
         }
         util_mix_close(&utilities[slot - 1]);
         g_mutex_lock(&utilities[slot - 1].input_src_lock);
         for (unsigned in = 0; in < 2; in++) {
            rr_audio_graph_rate_transition_free(utilities[slot - 1].input_src[in]);
            utilities[slot - 1].input_src[in] = NULL;
         }
         g_mutex_unlock(&utilities[slot - 1].input_src_lock);
         g_mutex_clear(&utilities[slot - 1].input_src_lock);
         rr_logic_signal(id, false, false);
         if (utilities[slot - 1].info.kind == RR_UTILITY_AF_VIEW) rr_af_spectrum_forget(id);
         if (utilities[slot - 1].info.kind == RR_UTILITY_RECORDER) {
            rr_recordings_channel_stop(utilities[slot - 1].info.recorder_channel, NULL);
         } else if (!rr_audio_utility_radio_view(utilities[slot - 1].info.kind)) {
            audio_local_rx_stop(id);
         }
         if (utilities[slot - 1].info.kind == 'D' || utilities[slot - 1].info.kind == 'T' || utilities[slot - 1].info.kind == 'E') {
            char second[64];
            g_snprintf(second, sizeof(second), "%s.B", id);
            audio_local_rx_stop(second);
         }
         if (utilities[slot - 1].info.kind == 'Z') {
            for (unsigned output = 1; output <= RR_AUDIO_SWITCH_OUTPUT_MAX; output++) {
               char lane[64];
               rr_audio_utility_switch_output_id(slot, output, lane, sizeof(lane));
               audio_local_rx_stop(lane);
            }
         }
      }
   }
   memset(utilities, 0, sizeof(utilities));
}
