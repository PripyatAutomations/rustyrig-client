// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_AUDIO_BLOCKS_H
#define RRCLIENT_AUDIO_BLOCKS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <librustyrig/block.registry.h>
#include <librustyrig/audio.test-generators.h>
#include <rrclient/audio.graph.h>
#include <rrclient/audio.processors.h>
#include <rrclient/audio.engine.h>
/* Zero-copy native meter measurement when the optional module is leased.
 * Returns false when unavailable; caller may retain compatibility behavior. */
/* A missing meter module is visible as failed graph health, not a
 * second SDK-less host-side measurement implementation. */
bool rr_audio_utility_meter_available(void);
bool rr_audio_utility_meter_pcm_peak(const int16_t *samples, size_t frames,
                                      unsigned channels, unsigned channel,
                                      double *volts);
#define RR_AUDIO_UTILITY_MAX 16
#define RR_AUDIO_MIX_INPUT_MAX 64
#define RR_AUDIO_SWITCH_OUTPUT_MAX 8 /* One-of-eight PCM destinations, plus Off. */
#define RR_AUDIO_SWITCH_INPUT_MAX 8 /* One-of-eight PCM sources, plus Off. */
#define RR_AUDIO_UTILITY_EVENT "client.audio.utility.request"
/* Emitted only after successful core application. Future macro recorders can
 * subscribe here instead of guessing from GUI click/key events. Payload is
 * rr_audio_utility_request_t, including stable slot and source identity. */
#define RR_AUDIO_UTILITY_APPLIED_EVENT "client.audio.utility.applied"
/* All requests are value-copied across the GTK/TUI -> core event boundary.
 * A: add (slot=0 next free), B: clone properties to slot from source block ID (no wires),
 * D: delete, I/J: input A/B, C: control, W: wire by stable socket ID
 * O: output route L/R/S/M, P: property name/value.
 * H: expose/hide a supported parameter pin (port_id, value=1/0);
 *     hiding a pin with a live connection is refused, never implicit disconnect.
 * o/t: native RX/TX mixer cable (port_id=channel, value=0/1).
 * r: generator -> primary mono mic SRC input (value=0/1).
 * Kinds: G noise gate, S squelch, L limiter, V speech analyzer,
 * N comfort noise generator, C inline silence replacement, W A/B input switch, D A/B output switch.
 * J: expandable 8-in/1-out selector, Z: expandable 1-in/8-out selector;
 * select property 0=Off, 1..8=stable outlet/input slot, or 0..10 V SELECT CV.
 * Q: output B mixer route. M: mono mixer, T: stereo mixer.
 * F: mono Beep Buster Auto-notch/CW filter (REDUCTION_DB 0..120; at 120, the tracked narrow notch is fully wet with zero dry contribution; broadband PCM is preserved).
 * E: listener mixer, 64 named stereo RX sources, L/R input pairs and L/R outputs.
 * K: checkbox source (source ID, value 0/1); Z: solo source (long press).

 * * F: Auto-follow active RX (value 0/1), preserving manual checks.
 * R: explicit mono resampler (one input, 16 kHz or the active HQ clock). R with value=0
 * follows the active HQ sink rate automatically. For mixers I/J add a source to L/R; X/Y remove that exact source. U: mute/unmute PCM output (value >= 0.5
 * means muted); control/PTT logic remains live. Mute does not delete cables or modify routes.
 */
/* The same block pin capabilities are consumed by every front end. The
 * renderer chooses socket coordinates, never signal identity or direction. */
enum {
   RR_UTILITY_IN_A = 1u << 0,
   RR_UTILITY_IN_B = 1u << 1,
   RR_UTILITY_OUT_A = 1u << 2,
   RR_UTILITY_OUT_B = 1u << 3,
   RR_UTILITY_CONTROL = 1u << 4,
   RR_UTILITY_COS = 1u << 5,
   RR_UTILITY_THRESHOLD = 1u << 6,
   RR_UTILITY_VALUE = 1u << 7,
   RR_UTILITY_TONE_FREQ = 1u << 8,
   RR_UTILITY_TONE_THRESH = 1u << 9,
   RR_UTILITY_TONE_TOL = 1u << 10,
   RR_UTILITY_FILTER_FREQ = 1u << 11,
   RR_UTILITY_FILTER_Q = 1u << 12,
   RR_UTILITY_BYPASS = 1u << 13,
   RR_UTILITY_SENSITIVITY = 1u << 14,
   RR_UTILITY_GENERATOR_LEVEL = 1u << 15,
   RR_UTILITY_GENERATOR_FREQ = 1u << 16,
   RR_UTILITY_GENERATOR_SECOND = 1u << 17,
   RR_UTILITY_GENERATOR_END = 1u << 18,
   RR_UTILITY_GENERATOR_SECONDS = 1u << 19
};
unsigned rr_audio_utility_port_mask(char kind);
/* Independently configured pin visibility. Hidden utility parameter pins
 * cannot accept new cables; an already wired pin cannot be hidden. */
bool rr_audio_utility_pin_exposed(unsigned slot, unsigned port_id);
/* Supported native PCM operating clocks for a utility kind. These describe
 * actual DSP variants, not implicit SRC and not permission to retune a live
 * block in place. The graph planner uses this as an input constraint. */
guint8 rr_audio_utility_native_rate_mask(char kind);
/* Prepare/retire inline PCM rate boundaries when a producer is registered.
 * No allocations are permitted in the source audio callback. */
typedef struct rr_audio_utility_rate_plan rr_audio_utility_rate_plan_t;
/* Stage all inline consumers of a source without changing live effects.
 * Commit after the mixer source has migrated, while producer dispatch is
 * quiesced. Destroying an uncommitted plan rolls back preparations. */
rr_audio_utility_rate_plan_t *rr_audio_utility_rate_plan_prepare(
   const char *source, const rr_pcm_stream_format_t *format);
void rr_audio_utility_rate_plan_commit(rr_audio_utility_rate_plan_t *plan);
void rr_audio_utility_rate_plan_free(rr_audio_utility_rate_plan_t *plan);
void rr_audio_utility_source_format_changed(const char *source,
                                             const rr_pcm_stream_format_t *format);

static inline unsigned rr_audio_tone_port_id(unsigned ordinal) {
   return ordinal < 3 ? RR_UTILITY_TONE_FREQ << ordinal : 0;
}
/* Six PCM test sources share the same utility lifecycle and output pin.
 * Keep the I/Q oscillator separate: these are mono audio generators. */
static inline bool rr_audio_utility_testgen(char kind) {
   return kind >= '1' && kind <= '6';
}
static inline rr_testgen_kind_t rr_audio_utility_testgen_kind(char kind) {
   return (rr_testgen_kind_t)(kind - '1');
}
static inline bool rr_audio_utility_filter(char kind) {
   return kind == 'l' || kind == 'b' || kind == 'h';
}
static inline unsigned rr_audio_utility_generator_mask(char kind) {
   if (!rr_audio_utility_testgen(kind)) {
      return 0;
   }
   switch (rr_audio_utility_testgen_kind(kind)) {
      case RR_TESTGEN_SINE: return RR_UTILITY_GENERATOR_LEVEL | RR_UTILITY_GENERATOR_FREQ;
      case RR_TESTGEN_TWO_TONE: return RR_UTILITY_GENERATOR_LEVEL | RR_UTILITY_GENERATOR_FREQ | RR_UTILITY_GENERATOR_SECOND;
      case RR_TESTGEN_SWEEP: return RR_UTILITY_GENERATOR_LEVEL | RR_UTILITY_GENERATOR_FREQ | RR_UTILITY_GENERATOR_END | RR_UTILITY_GENERATOR_SECONDS;
      case RR_TESTGEN_WHITE:
      case RR_TESTGEN_PINK: return RR_UTILITY_GENERATOR_LEVEL;
      default: return 0;
   }
}
static inline unsigned rr_audio_utility_numeric_port(char kind, unsigned ordinal) {
   if (rr_audio_utility_testgen(kind)) {
      const unsigned mask = rr_audio_utility_generator_mask(kind);
      for (unsigned k = 0; k < 5; k++) {
         const unsigned bit = RR_UTILITY_GENERATOR_LEVEL << k;
         if (!(mask & bit)) {
            continue;
         }
         if (!ordinal) {
            return bit;
         }
         ordinal--;
      }
      return 0;
   }
   if (rr_audio_utility_filter(kind)) {
      return ordinal < 2 ? RR_UTILITY_FILTER_FREQ << ordinal : 0;
   }
   return kind == 'Y' ? rr_audio_tone_port_id(ordinal) : 0;
}
/* Graph-owned radio display endpoints: only AF accepts PCM.
 * VFO and RF use receiver identity; neither exposes a fake audio output. */
#define RR_UTILITY_AF_VIEW 'H'
#define RR_UTILITY_VFO_VIEW 'U'
#define RR_UTILITY_RF_VIEW 'X'
#define RR_UTILITY_RECORDER 'K'
static inline bool rr_audio_utility_radio_view(char kind) {
   return kind == RR_UTILITY_AF_VIEW || kind == RR_UTILITY_VFO_VIEW || kind == RR_UTILITY_RF_VIEW;
}
/* Backend-neutral immutable per-port descriptors. GTK, TUI, RustyScript and
 * future macro capture all use these stable names and capabilities.
 * PCM multiplicity is 64 on mixers, one on resamplers and switches.
 * State comes from the same utility instance that owns the DSP. */
typedef enum { RR_UTILITY_PCM = 1, RR_UTILITY_NUMBER, RR_UTILITY_BOOLEAN } rr_utility_signal_t;
typedef struct {
   unsigned port_id; /* Stable module-local ID; RR_UTILITY_* bit values. */
   char name[16]; /* Display label only. */
   rr_utility_signal_t signal;
   bool output;
   unsigned multiplicity;
   char unit[16];
   bool has_range;
   double minimum, maximum, step; /* CV editor hints, not DSP gain. */
   bool valid;
   double current;
   unsigned rate_hz;
} rr_audio_utility_port_t;
#define RR_AUDIO_UTILITY_PORT_MAX 132
size_t rr_audio_utility_describe(unsigned slot, rr_audio_utility_port_t *out, size_t capacity);
typedef struct {
   char action, kind, route;
   unsigned slot;
   unsigned port_id; /* W: destination socket ID, value: connect/disconnect. */
   char source[64], property[32];
   char destination[64]; /* 'a': visible SRC insertion destination */
   float value;
   /* Internal origin marker, never an authorization capability. */
   unsigned char macro_origin; /* 1 = semantic action replay; 0 = ordinary UI/core */
} rr_audio_utility_request_t;
typedef struct {
   bool active;
   char kind, route, route_b;
   char source_a[64], source_b[64], control[64];
   char bypass_source[64];
   char sensitivity_source[64]; /* F: separate 0..10 numeric CV */
   char selected_source[64]; /* E: effective stable source ID */
   char manual_source[64];   /* E: remembered manual selection */
   bool auto_follow;         /* E: follow core active_rx, never PTT */
   bool mixer_running;       /* Core PCM clock currently active; useful for tests. */
   unsigned rate_hz;
   bool rate_auto; /* Follow input PCM; explicit resampler Auto selects HQ output. */
   bool muted_pcm; /* Mutes PCM only; Boolean/COS controls remain active. */
   float value, threshold, offset, score;
   /* J/Z: one-of-eight source/destination switching.
    * value=0 is Off; 1..8 selects the stable input/output ordinal. */
   double generator_params[5]; /* level, frequency, second, end, seconds */
   char generator_sources[5][64];
   unsigned tx_mask; /* Independent native TX mixer destination ears. */
   bool generator_mic_src; /* Explicit alternate mono mic SRC input. */
   float reduction_db; /* F: persisted 0..60 dB narrowband carrier suppression */
   float sensitivity; /* F: persisted 0..10, 5 is baseline */
   float notch_hold_ms; /* F: legacy alias of CW tail */
   float notch_cw_tail_ms, notch_carrier_tail_ms;
   float notch_cw_detect_ms, notch_carrier_detect_ms;
   unsigned notch_max_cw, notch_max_carriers;
   bool notch_cw_enabled, notch_carrier_enabled;
   unsigned notch_count; /* simultaneously active filters */
   /* Live per-slot telemetry: mode 0=idle/history, 1=CW, 2=carrier. */
   struct { float hz, width_hz, reduction_db; unsigned mode, hold_ms; bool active, observed; } notch_tracks[RR_AUDIO_AUTONOTCH_TRACKS];
   float notch_hz;     /* F: detected sustained tone center; zero if none */
   float notch_width_hz; /* F: nominal -3dB width of the current IIR notch */
   bool notch_active;  /* F: DSP actually engaged, not merely detected */
   bool notch_bypassed; /* F: effective BYPASS or zero reduction */
   float notch_effective_db; /* F: live reduction before BYPASS */
   bool speech_detected;
   float tone_hz, tone_tolerance_hz, tone_minimum_dbfs, tone_minimum_purity;
   float tone_detected_hz, tone_level_dbfs, tone_purity;
   bool tone_valid, tone_detected;
   char tone_sources[3][64]; /* FREQ, THRESH, TOL; native Hz/dBFS/Hz */
   float filter_hz, filter_q;
   char filter_sources[2][64];
   unsigned limiter_mode;
   bool comfort, adaptive;
   unsigned recorder_channel, recorder_format, recorder_tail_ms;
   bool recorder_pause_silence;
} rr_audio_utility_info_t;
/* One typed property catalog for GTK, TUI and RustyScript inspectors.
 * Writable properties use the existing validated action='P' request; live
 * measurement fields remain read-only. Names are stable API keys. */
typedef struct {
   const char *name, *label, *unit;
   double value, minimum, maximum, step;
   bool writable, boolean;
} rr_audio_utility_property_t;
/* Count query: out=NULL, capacity=0. Otherwise returns descriptors written.
 * Allocating variant returns a complete snapshot, owned by caller (g_free). */
size_t rr_audio_utility_properties(unsigned slot, rr_audio_utility_property_t *out, size_t capacity);
rr_audio_utility_property_t *rr_audio_utility_properties_alloc(unsigned slot, size_t *count);
/* Validate against the same descriptors used by inspectors; success means queued. */
bool rr_audio_utility_property_set(unsigned slot, const char *name, double value);
extern const rr_block_property_provider_t rr_audio_utility_property_provider;
void rr_audio_utility_request(const rr_audio_utility_request_t *request);
void rr_audio_utility_init(void);
void rr_audio_utility_stop(void);
void rr_audio_utility_publish(rr_audio_graph_t *graph);
/* Static provider type ID, or NULL for host-owned orchestration. */
const char *rr_audio_utility_module_type(char kind);
/* Core-owned mixer telemetry; never returns a borrowed engine pointer. */
bool rr_audio_utility_mixer_observation(unsigned slot, rr_audio_mixer_observation_t *out);
bool rr_audio_utility_get(unsigned slot, rr_audio_utility_info_t *out);
/* Read the first exact input source of a mixer/resampler for editor controls. */
bool rr_audio_utility_input(unsigned slot, char *out, size_t size);
/* Inspect all physical mixer/resampler input cables by stable slot. */
bool rr_audio_utility_mix_input(unsigned slot, unsigned index, char *source, size_t size, unsigned *mask);
/* Per-source manual checkbox; Auto follow does not mutate these choices. */
bool rr_audio_utility_listener_checked(unsigned slot, unsigned index);
bool rr_audio_utility_score(const char *id, double *out);
/* Core-only, accepts 16 kHz mono S16LE; returns number of processors fed. */
unsigned rr_audio_utility_feed(const char *source, const int16_t *pcm, size_t frames);
unsigned rr_audio_utility_feed_format(const char *source, const void *pcm, size_t frames, const rr_pcm_stream_format_t *format);
/* Add utility mixer subscribers to an existing producer batch; process
 * inline DSP/analysis as usual. Caller dispatches the collected engines
 * once with rr_audio_engine_push_pcm_fanout(). NULL dispatches immediately. */
unsigned rr_audio_utility_feed_format_collect(const char *source, const void *pcm, size_t frames,
                                              const rr_pcm_stream_format_t *format, GPtrArray *destinations);
bool rr_audio_utility_wants(const char *source);
/* Request an in-process native module rescan and quiescent handoff on the
 * owning core context. Never closes the editor or restarts the client. */
bool rr_audio_utility_plugins_reload(void);
/* Same core-context active-TX guard used by native DSP hot replacement. */
bool rr_audio_utility_reload_tx_busy(void);
/* Stable graph source for a multiway switch output (1..8). */
bool rr_audio_utility_switch_output_id(unsigned slot, unsigned output,
                                       char *buffer, size_t capacity);
#endif
