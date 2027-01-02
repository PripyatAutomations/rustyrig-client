#include <librustyrig/block.registry.h>
#include <librustyrig/iq.h>
#include <librustyrig/tci.graph.h>
#include <librustyrig/tci.iq.h>
#include <librustyrig/midi.graph.h>
#include <librrprotocol/bridge.iq.h>
//
// rrclient/audio.c: client-side audio transport through fwdsp.
//      This belongs to rustyrig-client.
//    https://github.com/PripyatAutomations/rustyrig-client
//
// SPDX-License-Identifier: GPL-2.0-only
//
//
// Here we handle moving audio between the server and fwdsp.
//
// This needs split out into ws.audio.c ws.tx-audio.c for the parts not-relevant
// to gstreamer.
// We should keep TX and RX here to make sure things stay in sync
//
#include <stddef.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <rrclient/audio.engine.h>
#include <libfwdspmgr/pipeline.recipe.h>
#include <rrclient/recordings.h>
#include <rrclient/audio.graph.h>
#include <rrclient/logic.model.h>
#include <rrclient/audio.route.model.h>
#include <rrclient/audio.pulse-profiles.h>
#include <rrclient/database.h>
#include <rrclient/audio.graph-devices.h>
#include <rrclient/rrclient.h>
#include <glib.h>
#include <gio/gio.h>
#include <stdint.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include <librustyaxe/core.h>
#include <librustyaxe/audio.host.h>
#include <rustyrig/audio-device-uri.h>
#include <librustyaxe/event-bus.h>
#include <librrprotocol/rrprotocol.h>
#include <librrprotocol/codecneg.h>
#include <rrclient/irc.audio.session.h>
#include <librrprotocol/media.health.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <libfwdspmgr/fwdsp-ctl.h>
#include <librrprotocol/connman.h>
#include <rrclient/dcc.h>
#include <rrclient/audio.h>
#include <rrclient/audio.ids.h>
#include <rrclient/roomvoice.h>
#include <rrclient/roomtx.h>
#include <rrclient/ic.runtime.h>
#include <rrclient/voice.h>
#include <librustyscript/signal.gate.h>
#include <rrscript/audio.h>
#include <rrclient/soundboard.h>
#include <rrclient/audio.blocks.h>
#include <rrclient/audio.processors.h>
#include <rrclient/vrig.audio.h>
#include <rrclient/vrig.mix.h>
#include <rrclient/sercom.h>
#include <rrclient/connection.state.h>
#include <rrclient/local.bridge.h>
#include <rrclient/sdr.local.h>
#include <rrclient/spectrum.af.h>
#include <rrclient/local.modem.h>
#include <rrclient/media.h>
#include <rrclient/cmd.h>
#include <rrclient/connman.h>
#include <rrclient/receiver.connect.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/vfo.h>

extern bool ptt_active;
extern time_t now;
bool audio_enabled = false;
bool gst_active = false;
static char rx_codec[5] = {0};

static char tx_codec[5] = {0};

/* Capture and core can access the TX patch concurrently. */
/* Mono mic may independently feed either or both legs of local.mix.tx.lq. The final
 * negotiated TX encoder remains mono and downsamples only at its boundary.
 * This route is core-domain owned, not accessed by the microphone callback. */
static char mic_tx_channels = 'M';
typedef struct {
   char id[64];
   char device[256];
   bool capture, started, modem_hq_started, modem_hq_shared;
   bool capture_failed; /* Latched until explicit Routing > Enable. */
   bool native_capture;
   bool custom_pipeline;  /* explicit per-device fwdsp recipe bypasses native host worker */
   volatile gint rate16_input_connected, rate16_output_connected;
   rr_pcm_resampler_t *src16;
   unsigned modem_hq_rate_hz;
   unsigned native_rate_hz;
   unsigned capture_channels;
   gint route_mask;          /* atomic L/R patch bits; zero means disconnected */
   volatile gint speaker_muted; /* final physical output gate, updated on core */
   char speaker_mute_controller[64]; /* core-owned binding cache */
   rr_audio_engine_t *mixer; /* created ONLY by an explicit operator patch */
   unsigned mixer_rate_hz;   /* selected clock, persisted per speaker */
   GHashTable *sources;      /* decoder stream ID -> 'L'/'R'/'S' */
   int sink_fd;
   GMutex sink_lock;
   bool sink_lock_ready;
   char *pipeline;
   rr_audio_host_endpoint_t *native_endpoint;
   gint64 retry_at;
} rr_client_audio_device_t;
/* Primary endpoints now use the same state layout as additional devices.
 * Their existing callbacks remain until the worker lifecycle is unified. */
static rr_client_audio_device_t primary_capture_device = {
   .id = "local.dsp0.mic.lq", .capture = true, .sink_fd = -1
};
static rr_client_audio_device_t primary_playback_device = {
   .id = "local.dsp0.speaker.hq", .sink_fd = -1
};
static volatile gint native_speaker_volume = 30;
static rr_audio_host_endpoint_t *primary_native_hq;
static GSource *native_pcm_source;
/* Only generated physical devices use native RustyAxe I/O. Explicit custom
 * processing pipelines and synthetic test signals remain fwdsp effects. */
static bool audio_synthetic_source(const char *device) {
   return device && (!strcmp(device, "src.pink") || !strcmp(device, "src.tone") || !strcmp(device, "src.tone660"));
}
/* Only genuine sound devices go through RustyAxe. Synthetic endpoints keep
 * their fwdsp/GStreamer recipes, even when pipeline-mode=generated. */
static rr_pipeline_backend_t audio_fwdsp_backend(const char *device) {
#ifdef __APPLE__
   (void)device;
   return RR_PIPELINE_BACKEND_COREAUDIO;
#else
   return device && (!strncmp(device, "alsa:", 5) || !strncmp(device, "alsa://", 7)) ? RR_PIPELINE_BACKEND_ALSA : RR_PIPELINE_BACKEND_PULSE;
#endif
}
static const char *audio_fwdsp_device(const char *device) {
   if (!device) {
      return NULL;
   }
   if (g_str_has_prefix(device, "alsa://")) {
      return device + 7;
   }
   if (g_str_has_prefix(device, "pulse://")) {
      return device + 8;
   }
   if (g_str_has_prefix(device, "alsa:")) {
      return device + 5;
   }
   if (g_str_has_prefix(device, "pulse:")) {
      return device + 6;
   }
   if (g_str_has_prefix(device, "coreaudio:")) {
      return device + 10;
   }
   return device;
}
/* Device-owned native worker factory. The graph identity, direction,
 * and negotiated boundary format belong to the instance, not the UI. */
static rr_audio_host_endpoint_t *audio_device_native_open(
      rr_client_audio_device_t *ep, const char *backend, const char *name,
      unsigned rate, unsigned channels) {
   if (!ep || !backend || !name || !rate || !channels ||
       !rr_audio_host_available(backend)) return NULL;
   const rr_audio_host_pcm_format_t format = {
      .sample_rate = rate, .channels = channels
   };
   /* Include the direction and format in the worker identity.
    * "rrclient-dsp0" collides between dsp0.mic and dsp0.speaker. */
   const char *root = ep->id + strlen("local.");
   char worker[96];
   g_snprintf(worker, sizeof(worker), "rrclient-%s", root);
   for (char *p = worker; *p; p++)
      if (*p == '.') *p = '-';
   if (ep->capture) ep->capture_channels = channels;
   return rr_audio_host_endpoint_new_named(backend, name,
      ep->capture ? RR_AUDIO_HOST_CAPTURE : RR_AUDIO_HOST_PLAYBACK,
      &format, worker);
}
/* Detach under the same lock used by playback submission; close outside
 * the lock because the backend may join its worker thread. Capture is
 * drained on the core context and does not require a sink lock. */
static void audio_device_native_close(rr_client_audio_device_t *ep, GMutex *lock) {
   if (!ep) return;
   if (lock) g_mutex_lock(lock);
   rr_audio_host_endpoint_t *endpoint = ep->native_endpoint;
   ep->native_endpoint = NULL;
   if (lock) g_mutex_unlock(lock);
   if (endpoint) rr_audio_host_endpoint_close(endpoint);
}
static bool audio_native_device(const char *device, const char **backend, const char **name) {
#ifdef __APPLE__
   /* Until a native CoreAudio module exists, hardware I/O stays with fwdsp.
    * This also preserves existing custom GStreamer pipelines. */
   (void)device;
   (void)backend;
   (void)name;
   return false;
#endif
   if (!device || !*device || !strcmp(device, "none") || audio_synthetic_source(device) || g_str_has_prefix(device, "src.") ||
       g_str_has_prefix(device, "fwdsp:") || g_str_has_prefix(device, "gst:")) {
      return false;
   }
   const bool windows_native = g_str_has_prefix(device, "wasapi:") || g_str_has_prefix(device, "wasapi://");
   const bool explicit_native = windows_native || g_str_has_prefix(device, "alsa://") || g_str_has_prefix(device, "pulse://");
   if ((strstr(device, "://") && !explicit_native) ||
       (!explicit_native && g_strcmp0(cfg_get("audio.pipeline-mode"), "generated"))) {
      return false;
   }
   /* A physical sound-card block with an explicit native URL opts into the
    * RustyAxe backend regardless of legacy pipeline-mode. Match SrvRouting
    * semantics, without overriding existing custom fwdsp pipelines. */
   if (windows_native) {
      *backend = "wasapi";
      *name = device + (g_str_has_prefix(device, "wasapi://") ? 9 : 7);
   } else {
      *backend = rr_audio_device_uri_backend(device, name);
   }
   return true;
}
static void audio_native_capture_feed(const int16_t *pcm, size_t frames, void *unused);
static void audio_native_hq_feed(const int16_t *pcm, size_t frames, void *unused);
static void audio_primary_modem_hq_pcm(const char *name, const void *pcm, size_t bytes, void *unused);
static void rrclient_mic_capture_native(const char *name, const void *samples, size_t length, void *user);
static gboolean audio_native_pcm_tick(gpointer unused);
static void audio_cv_tick(void);
static void audio_cv_restore(void);
static void audio_cv_binding_request(const rr_event_message_t *message, void *unused);
static void audio_primary_capture_reconcile(void);
static void audio_modem_hq_capture_reconcile(void);
static void audio_primary_native_capture_stop(void);
static void audio_primary_native_playback_stop(void);
/* Native-rate primary mic capture owns one prepared, streaming FIR conversion
 * for legacy 16 kHz consumers. This state is never created by a PCM callback. */
G_LOCK_DEFINE_STATIC(primary_mic_src);
/* Alternate graph input owns its own FIR lifetime independently of opening
 * the hardware. Both inputs are mutually exclusive on the mono socket. */
static char primary_mic_generator[64];
static rr_pcm_resampler_t *primary_mic_generator_src;
static unsigned primary_mic_generator_rate;
/* Independent PCM edges. No audio crosses the SRC without BOTH cables. */
static unsigned audio_primary_mic_width(void);
static bool audio_mic_rate_graph_connected(void) {
   const gint valid = audio_primary_mic_width() == 2 ? 3 : 1;
   return (g_atomic_int_get(&primary_capture_device.rate16_input_connected) &
           g_atomic_int_get(&primary_capture_device.rate16_output_connected) & valid) != 0;
}
void audio_request_mic_rate_edge_channel(bool input_edge, unsigned channel, bool connected) {
   if (channel > 1) return;
   const rr_audio_mic_rate_edge_request_t req = {
      .input_edge = input_edge, .connected = connected, .channel = (uint8_t)channel
   };
   rr_event_message_t event = {
      .name = RRCLIENT_AUDIO_MIC_RATE_BIND, .payload = &req, .length = sizeof(req)
   };
   event_emit_message(&event);
}
void audio_request_mic_rate_edge(bool input_edge, bool connected) {
   audio_request_mic_rate_edge_channel(input_edge, 0, connected);
}
static rr_audio_engine_t *tx_engine;  /* Independent 16 kHz TX PCM mixer */
static void audio_mic_rate_bind_core(const rr_event_message_t *event, void *user) {
   (void)user;
   if (!event || !event->payload ||
       event->length != sizeof(rr_audio_mic_rate_edge_request_t))
      return;
   const rr_audio_mic_rate_edge_request_t *req = event->payload;
   if (req->channel > 1) return;
   if (req->input_edge && req->connected && primary_mic_generator[0]) {
      Log(LOG_WARN, "audio.graph.rate",
          "Disconnect %s from the microphone resampler before connecting hardware capture", primary_mic_generator);
      return;
   }
   const char *key = req->input_edge ?
      (req->channel ? "audio.graph.mic.rate16.input.right" :
                      "audio.graph.mic.rate16.input") :
      (req->channel ? "audio.graph.mic.rate16.output.right" :
                      "audio.graph.mic.rate16.output");
   if (!rrclient_database_setting_set(key, req->connected ? "true" : "false"))
      return;
   /* A new cable cannot replay FIR samples from a previous generation. */
   if (primary_mic_generator_src) {
      rr_pcm_resampler_reset(primary_mic_generator_src);
      if (tx_engine) {
         rr_audio_engine_reset_stream(tx_engine, "local.dsp0.mic.lq");
      }
   }
   G_LOCK(primary_mic_src);
   if (primary_capture_device.src16)
      rr_pcm_resampler_reset(primary_capture_device.src16);
   G_UNLOCK(primary_mic_src);
   volatile gint *mask = req->input_edge ? &primary_capture_device.rate16_input_connected :
                                             &primary_capture_device.rate16_output_connected;
   const gint bit = 1 << req->channel;
   gint old = g_atomic_int_get(mask);
   g_atomic_int_set(mask, req->connected ? old | bit : old & ~bit);
   if (audio_enabled)
      audio_primary_capture_reconcile();
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_mic_rate_binding_restore(void) {
   char *input = rrclient_database_setting_get("audio.graph.mic.rate16.input");
   char *output = rrclient_database_setting_get("audio.graph.mic.rate16.output");
   char *input_r = rrclient_database_setting_get("audio.graph.mic.rate16.input.right");
   char *output_r = rrclient_database_setting_get("audio.graph.mic.rate16.output.right");
   /* Existing persisted mono cables migrate exclusively to LEFT; the
    * RIGHT channel must always be patched intentionally. */
   gint input_mask = input && (!g_ascii_strcasecmp(input, "true") || !strcmp(input, "1")) ? 1 : 0;
   gint output_mask = output && (!g_ascii_strcasecmp(output, "true") || !strcmp(output, "1")) ? 1 : 0;
   if (input_r && (!g_ascii_strcasecmp(input_r, "true") || !strcmp(input_r, "1")))
      input_mask |= 2;
   if (output_r && (!g_ascii_strcasecmp(output_r, "true") || !strcmp(output_r, "1")))
      output_mask |= 2;
   g_atomic_int_set(&primary_capture_device.rate16_input_connected, input_mask);
   g_atomic_int_set(&primary_capture_device.rate16_output_connected, output_mask);
   g_free(input);
   g_free(output);
   g_free(input_r);
   g_free(output_r);
}
static unsigned audio_hq_capture_rate(void);
static const char *audio_graph_default_capture(void);
static bool audio_primary_capture_selected(void);
/* A real native capture opens in exactly the requested width; legacy
 * fwdsp/GStreamer pipelines remain mono until their own format negotiation
 * is exposed. No implicit channel duplication or downmix is allowed. */
static unsigned audio_primary_mic_width(void) {
   /* Custom fwdsp capture feeds mono 16 kHz PCM, not native stereo. */
   if (primary_capture_device.custom_pipeline) return 1u;
   /* The system-default Pulse endpoint is currently a mono fwdsp
    * capture recipe. Explicitly selected native hardware owns separate
    * blocks with its own channel width. */
   return 1u;
}
static bool audio_mic_src16_prepare(unsigned rate) {
   rr_pcm_resampler_t *fresh = rr_pcm_resampler_new(rate, 16000);
   if (!fresh) return false;
   G_LOCK(primary_mic_src);
   rr_pcm_resampler_t *old = primary_capture_device.src16;
   primary_capture_device.src16 = fresh;
   primary_capture_device.native_rate_hz = rate;
   primary_capture_device.native_capture = true;
   primary_capture_device.modem_hq_rate_hz = rate;
   G_UNLOCK(primary_mic_src);
   rr_pcm_resampler_free(old);
   return true;
}
static void audio_mic_src16_release(void) {
   G_LOCK(primary_mic_src);
   rr_pcm_resampler_t *old = primary_capture_device.src16;
   primary_capture_device.src16 = NULL;
   primary_capture_device.native_rate_hz = 0;
   primary_capture_device.native_capture = false;
   if (primary_capture_device.modem_hq_shared) {
      primary_capture_device.modem_hq_shared = false;
      primary_capture_device.modem_hq_started = false;
   }
   G_UNLOCK(primary_mic_src);
   rr_pcm_resampler_free(old);
}

static bool voice_capture_active;
static bool roomvoice_capture_active;
/* The HQ output mixer keeps the same clock while fwdsp hardware changes. */
static uint32_t active_hq_output_rate;
/* Secondary physical/synthetic endpoints use stable IDs derived from the
 * PulseAudio device name. A checklist reorder must not renumber graph wires.
 * Additional endpoints remain disconnected until an explicit audio patch
 * supplies a destination; merely selecting a sound card is not a TX grant. */

/* Allocate a new stable array on each device reconciliation. fwdsp callback
 * userdata points into it, so never relocate while endpoints are active. */
static rr_client_audio_device_t *extra_audio;
static unsigned extra_audio_count;
static unsigned extra_audio_capacity;
static void audio_extra_maintenance(void);
/* Secondary SRCs are owned by two independent PCM cables. */
static bool audio_extra_rate16_wired(const rr_client_audio_device_t *ep) {
   return ep && g_atomic_int_get(&ep->rate16_input_connected) &&
          g_atomic_int_get(&ep->rate16_output_connected);
}
static void audio_modem_capture_changed(const rr_event_message_t *message, void *unused);
typedef struct {
   char source[64];
   bool input_edge, connected;
} rr_audio_device_rate_request_t;
void audio_request_device_rate_edge(const char *source, bool input_edge, bool connected) {
   if (!source || !g_str_has_prefix(source, "local.dsp") || strlen(source) >= 64) return;
   rr_audio_device_rate_request_t request = {.input_edge = input_edge,
                                              .connected = connected};
   g_strlcpy(request.source, source, sizeof(request.source));
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_AUDIO_DEVICE_RATE_BIND,
                                            .payload = &request, .length = sizeof(request)});
}
static void audio_device_rate_bind_core(const rr_event_message_t *event, void *unused) {
   (void)unused;
   if (!event || !event->payload || event->length != sizeof(rr_audio_device_rate_request_t))
      return;
   const rr_audio_device_rate_request_t *request = event->payload;
   if (!memchr(request->source, 0, sizeof(request->source))) return;
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture || strcmp(ep->id, request->source)) continue;
      char *key = g_strdup_printf("audio.graph.device.%s.rate16.%s",
         ep->id, request->input_edge ? "input" : "output");
      const bool saved = rrclient_database_setting_set(
         key, request->connected ? "true" : "false");
      g_free(key);
      if (!saved) return;
      if (ep->src16)
         rr_pcm_resampler_reset(ep->src16);
      g_atomic_int_set(request->input_edge ? &ep->rate16_input_connected :
                       &ep->rate16_output_connected, request->connected);
      if (audio_enabled)
         audio_modem_capture_changed(NULL, NULL);
      event_emit("client.audio.route.changed", NULL, NULL);
      return;
   }
}

static unsigned mic_route_mask(char route) {
   return route == 'S' ? 3u : route == 'L' ? 1u : route == 'R' ? 2u : 0u;
}
static char mic_route_from_mask(unsigned mask) {
   return (mask & 3u) == 3u ? 'S' : (mask & 3u) == 1u ? 'L' : (mask & 3u) == 2u ? 'R' : 'M';
}


static GSource *rx_maintenance_source;
static rr_audio_engine_t *rx_engine;  /* 16 kHz graph-owned radio/AF mixer */
static rr_audio_engine_t *hq_engine;  /* 44.1/48 kHz final playback bus */
static rr_audio_engine_t *osc_engine; /* Independent 16 kHz DSP source bank (not started as a mixer) */
static rr_audio_engine_t *tx_hq_engine; /* Independent native-rate TX PCM mixer */
static rr_audio_engine_t *chat_engine; /* Independent native 48k chat speaker mixer */
static GHashTable *chat_pcm_streams; /* Registered speaker-source IDs, core-owned */
static char chat_mix_route = 'M';
/* Explicit native microphone -> HQ mixer edge; M means disconnected.
 * The audio engine owns the actual route, so the graph never fakes PCM. */
static void audio_extra_hq_name(const char *id, char *out, size_t size);
static void audio_extra_resampler_name(const char *id, char *out, size_t size);
static volatile gint primary_mic_hq_route = 'M';
#define PRIMARY_MIC_HQ_ROUTE_KEY "audio.graph.local.dsp0.mic.hq.route"
static volatile gint chat_mix_output_connected; /* Published graph edge, audio-thread safe */

static rr_audio_osc_config_t oscillator_configs[RR_AUDIO_OSC_MAX];
/* Independent destination bitmask per I/Q output: RX=1, HQ=2, TX=4. */
static unsigned char osc_bus[RR_AUDIO_OSC_MAX][2];

/* Numeric signal registry. Values are live; only bindings are persisted.
 * Missing/stale controls never overwrite the configured fallback. */
static gboolean audio_osc_has_low_consumer(unsigned slot);
static bool audio_midi_source_online(const char *source);
#define RR_OSC_CONTROL_SOURCES 128
typedef struct {
   char id[64];
   double value;
   gboolean valid, persistent;
} rr_osc_numeric_t;
static rr_osc_numeric_t osc_numeric[RR_OSC_CONTROL_SOURCES];
static char osc_control_bindings[RR_AUDIO_OSC_MAX][3][64];
static gboolean audio_osc_control_property(const char *name, unsigned *property) {
   if (!name) {
      return FALSE;
   }
   const char *names[] = {"frequency", "level", "waveform"};
   for (unsigned i = 0; i < 3; i++) {
      if (!strcmp(name, names[i])) {
         if (property) {
            *property = i;
         }
         return TRUE;
      }
   }
   return FALSE;
}
static gboolean audio_osc_control_source(const char *source) {
   if (!source || !g_str_has_prefix(source, "control.") || strlen(source) >= 64 || strlen(source) < 9) {
      return FALSE;
   }
   for (const unsigned char *p = (const unsigned char *)source; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-' && *p != '.') {
         return FALSE;
      }
   }
   return TRUE;
}
static rr_osc_numeric_t *audio_osc_numeric_slot(const char *source, gboolean create) {
   rr_osc_numeric_t *free_slot = NULL;
   for (unsigned i = 0; i < RR_OSC_CONTROL_SOURCES; i++) {
      if (!strcmp(osc_numeric[i].id, source)) {
         return &osc_numeric[i];
      }
      if (create && !osc_numeric[i].id[0] && !free_slot) {
         free_slot = &osc_numeric[i];
      }
   }
   if (free_slot) {
      g_strlcpy(free_slot->id, source, sizeof(free_slot->id));
   }
   return free_slot;
}
bool audio_numeric_source_value(const char *name, double *value) {
   if (rr_audio_utility_score(name, value)) {
      return true;
   }
   if (!name || !value) {
      return false;
   }
   if (!audio_osc_control_source(name)) {
      bool valid = false;
      return rr_logic_output_voltage(name, &valid, value) && valid;
   }
   rr_osc_numeric_t *source = audio_osc_numeric_slot(name, FALSE);
   if (!source || !source->valid || !isfinite(source->value)) {
      return false;
   }
   *value = source->value;
   return true;
}

/* Voltmeter sinks live in the core routing namespace. The face is supplied
 * by scripts; this registry only owns a bounded persistent voltage tap. */
typedef struct {
   bool active, pcm;
   unsigned channel;
   char source[64];
   double peak;
   gint64 sampled_at;
} rr_voltage_meter_t;
G_LOCK_DEFINE_STATIC(voltage_meter);
static gint voltage_pcm_count;
static rr_voltage_meter_t voltage_meters[RR_AUDIO_VOLT_METER_MAX];
static gboolean voltage_meters_loaded;
static void audio_voltage_meter_load(void) {
   G_LOCK(voltage_meter);
   if (voltage_meters_loaded) {
      G_UNLOCK(voltage_meter);
      return;
   }
   voltage_meters_loaded = TRUE;
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      char key[80];
      g_snprintf(key, sizeof(key), "audio.voltmeter.%u.enabled", i + 1);
      char *enabled = rrclient_database_setting_get(key);
      voltage_meters[i].active = enabled && !strcmp(enabled, "1");
      g_free(enabled);
      g_snprintf(key, sizeof(key), "audio.voltmeter.%u.source", i + 1);
      char *source = rrclient_database_setting_get(key);
      if (voltage_meters[i].active && source && strlen(source) < sizeof(voltage_meters[i].source)) {
         g_strlcpy(voltage_meters[i].source, source, sizeof(voltage_meters[i].source));
      }
      g_free(source);
      g_snprintf(key, sizeof(key), "audio.voltmeter.%u.input", i + 1);
      char *input = rrclient_database_setting_get(key);
      if (voltage_meters[i].source[0] && input &&
          (!strcmp(input, "pcm-l") || !strcmp(input, "pcm-r"))) {
         voltage_meters[i].pcm = true;
         voltage_meters[i].channel = !strcmp(input, "pcm-r");
         g_atomic_int_inc(&voltage_pcm_count);
      }
      g_free(input);
   }
   G_UNLOCK(voltage_meter);
}
static bool audio_voltage_source_ok(const char *source) {
   if (!source || !*source) {
      return true; /* disconnected */
   }
   bool valid = false;
   double volts = 0.;
   if (rr_logic_output_voltage(source, &valid, &volts) ||
       audio_osc_control_source(source)) {
      return true;
   }
   unsigned slot = 0;
   int consumed = 0;
   if (sscanf(source, "proc.utility.%u%n", &slot, &consumed) == 1 &&
       consumed > 0 && !source[consumed] &&
       slot >= 1 && slot <= RR_AUDIO_UTILITY_MAX) {
      return true;
   }
   /* PCM sources are validated by audio_voltage_meter_bind_pcm(), not
    * interpreted as scalar/CV values. */
   return false;
}
static void audio_voltage_meter_changed(unsigned slot) {
   char key[80];
   G_LOCK(voltage_meter);
   rr_voltage_meter_t meter = voltage_meters[slot - 1];
   G_UNLOCK(voltage_meter);
   g_snprintf(key, sizeof(key), "audio.voltmeter.%u.enabled", slot);
   rrclient_database_setting_set(key, meter.active ? "1" : "0");
   g_snprintf(key, sizeof(key), "audio.voltmeter.%u.source", slot);
   rrclient_database_setting_set(key, meter.source);
   g_snprintf(key, sizeof(key), "audio.voltmeter.%u.input", slot);
   rrclient_database_setting_set(key, meter.pcm ? (meter.channel ? "pcm-r" : "pcm-l") : "cv");
   Log(LOG_DEBUG, "audio.voltmeter", "Meter %u: %s (%s)", slot,
       meter.source[0] ? meter.source : "disconnected", meter.pcm ? "PCM peak" : "CV");
   event_emit("client.audio.route.changed", NULL, NULL);
   event_emit("client.voltmeter.changed", NULL, NULL);
}
bool audio_voltage_meter_create(unsigned slot) {
   if (!slot || slot > RR_AUDIO_VOLT_METER_MAX) {
      return false;
   }
   audio_voltage_meter_load();
   G_LOCK(voltage_meter);
   rr_voltage_meter_t *m = &voltage_meters[slot - 1];
   bool ok = !m->active;
   if (ok) {
      *m = (rr_voltage_meter_t){.active = true};
   }
   G_UNLOCK(voltage_meter);
   if (ok) {
      audio_voltage_meter_changed(slot);
   }
   return ok;
}
bool audio_voltage_meter_remove(unsigned slot) {
   if (!slot || slot > RR_AUDIO_VOLT_METER_MAX) {
      return false;
   }
   audio_voltage_meter_load();
   G_LOCK(voltage_meter);
   rr_voltage_meter_t *m = &voltage_meters[slot - 1];
   bool ok = m->active;
   if (ok) {
      if (m->pcm) {
         g_atomic_int_add(&voltage_pcm_count, -1);
      }
      *m = (rr_voltage_meter_t){0};
   }
   G_UNLOCK(voltage_meter);
   if (ok) {
      audio_voltage_meter_changed(slot);
   }
   return ok;
}
static bool audio_voltage_meter_bind_input(unsigned slot, const char *source, bool pcm, unsigned channel) {
   if (!slot || slot > RR_AUDIO_VOLT_METER_MAX || channel > 1 ||
       (source && strlen(source) >= 64) ||
       (pcm ? !source || !*source : !audio_voltage_source_ok(source))) {
      return false;
   }
   audio_voltage_meter_load();
   G_LOCK(voltage_meter);
   rr_voltage_meter_t *m = &voltage_meters[slot - 1];
   bool ok = m->active;
   if (ok) {
      if (m->pcm != pcm) {
         g_atomic_int_add(&voltage_pcm_count, pcm ? 1 : -1);
      }
      m->pcm = pcm;
      m->channel = channel;
      m->peak = 0.;
      m->sampled_at = 0;
      g_strlcpy(m->source, source ? source : "", sizeof(m->source));
   }
   G_UNLOCK(voltage_meter);
   if (ok) {
      audio_voltage_meter_changed(slot);
   }
   return ok;
}
bool audio_voltage_meter_bind(unsigned slot, const char *source) {
   return audio_voltage_meter_bind_input(slot, source, false, 0);
}
bool audio_voltage_meter_bind_pcm(unsigned slot, const char *source, unsigned channel) {
   return audio_voltage_meter_bind_input(slot, source, true, channel);
}
bool audio_voltage_meter_pcm(unsigned slot, unsigned *channel);
/* Compatibility with the earlier v1.2-pre physical-channel interface.
 * Both spellings now use one synchronized PCM voltmeter implementation. */
bool audio_voltage_meter_bind_channel(unsigned slot, const char *source, char channel) {
   if (channel != 'L' && channel != 'R') {
      return false;
   }
   return audio_voltage_meter_bind_pcm(slot, source, channel == 'R');
}
bool audio_voltage_meter_is_pcm(unsigned slot, char *channel) {
   unsigned pcm_channel = 0;
   bool pcm = audio_voltage_meter_pcm(slot, &pcm_channel);
   if (channel) {
      *channel = pcm_channel ? 'R' : 'L';
   }
   return pcm;
}
bool audio_voltage_meter_pcm(unsigned slot, unsigned *channel) {
   if (!slot || slot > RR_AUDIO_VOLT_METER_MAX) {
      return false;
   }
   audio_voltage_meter_load();
   G_LOCK(voltage_meter);
   rr_voltage_meter_t m = voltage_meters[slot - 1];
   G_UNLOCK(voltage_meter);
   if (channel) {
      *channel = m.channel;
   }
   return m.active && m.pcm;
}
static bool audio_voltage_meter_matches_pcm(const rr_voltage_meter_t *m, const char *id, unsigned *channel) {
   if (!m->active || !m->pcm || !m->source[0]) {
      return false;
   }
   *channel = m->channel;
   if (!strcmp(m->source, id)) {
      return true;
   }
   if (g_str_has_prefix(m->source, "osc.") && strlen(m->source) + 2 < 64) {
      char pin[64];
      g_snprintf(pin, sizeof(pin), "%s.%c", m->source, m->channel ? 'Q' : 'I');
      if (!strcmp(pin, id)) {
         *channel = 0;
         return true;
      }
   }
   return false;
}
static bool audio_voltage_meter_wants(const char *id) {
   if (!g_atomic_int_get(&voltage_pcm_count)) {
      return false;
   }
   bool wanted = false;
   G_LOCK(voltage_meter);
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      unsigned channel;
      if (audio_voltage_meter_matches_pcm(&voltage_meters[i], id, &channel)) {
         wanted = true;
         break;
      }
   }
   G_UNLOCK(voltage_meter);
   return wanted;
}
static void audio_voltage_meter_feed(const char *id, const void *pcm, size_t frames,
                                     const rr_pcm_stream_format_t *format) {
   if (!g_atomic_int_get(&voltage_pcm_count) || format->format != RR_PCM_S16LE ||
       !G_TRYLOCK(voltage_meter)) {
      return;
   }
   gint64 now = g_get_monotonic_time();
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      rr_voltage_meter_t *m = &voltage_meters[i];
      unsigned channel;
      if (!audio_voltage_meter_matches_pcm(m, id, &channel) || channel >= format->channels) {
         continue;
      }
      const int16_t *samples = pcm;
      double volts=0.;
      /* Meter execution belongs exclusively to its loadable provider.
       * Missing/busy modules yield no sample, never a shadow host DSP. */
      if (!rr_audio_utility_meter_pcm_peak(samples,frames,format->channels,
                                           channel,&volts))
         continue;
      double decay = m->sampled_at ? exp(-(now - m->sampled_at) / 200000.) : 0.;
      m->peak = MAX(volts, m->peak * decay);
      m->sampled_at = now;
   }
   G_UNLOCK(voltage_meter);
}
bool audio_voltage_meter_info(unsigned slot, char source[64], bool *connected, bool *valid, double *volts) {
   if (source) {
      source[0] = 0;
   }
   if (connected) {
      *connected = false;
   }
   if (valid) {
      *valid = false;
   }
   if (volts) {
      *volts = 0.;
   }
   if (!slot || slot > RR_AUDIO_VOLT_METER_MAX) {
      return false;
   }
   audio_voltage_meter_load();
   G_LOCK(voltage_meter);
   rr_voltage_meter_t m = voltage_meters[slot - 1];
   G_UNLOCK(voltage_meter);
   if (!m.active) {
      return false;
   }
   if (!m.source[0]) {
      return true;
   }
   if (source) {
      g_strlcpy(source, m.source, 64);
   }
   if (connected) {
      *connected = true;
   }
   double value = 0.;
   bool present = false;
   if (m.pcm) {
      present = m.sampled_at > 0 && g_get_monotonic_time() - m.sampled_at < 500000;
      value = m.peak;
   } else if (audio_osc_control_source(m.source)) {
      present = audio_numeric_source_value(m.source, &value);
   } else if (!rr_logic_output_voltage(m.source, &present, &value)) {
      present = audio_numeric_source_value(m.source, &value);
   }
   present = present && isfinite(value);
   if (valid) {
      *valid = present;
   }
   if (volts) {
      *volts = present ? value : 0.;
   }
   return true;
}
static void audio_osc_control_save_list(void) {
   GString *list = g_string_new(NULL);
   for (unsigned i = 0; i < RR_OSC_CONTROL_SOURCES; i++) {
      const rr_osc_numeric_t *control = &osc_numeric[i];
      if (!control->id[0] || !control->persistent) {
         continue;
      }
      if (list->len) {
         g_string_append_c(list, ',');
      }
      g_string_append(list, control->id);
   }
   rrclient_database_setting_set("audio.control.list", list->str);
   g_string_free(list, TRUE);
}
static void audio_osc_control_restore(void) {
   char *list = rrclient_database_setting_get("audio.control.list");
   if (!list) {
      return;
   }
   char **names = g_strsplit(list, ",", RR_OSC_CONTROL_SOURCES + 1);
   for (unsigned i = 0; names[i]; i++) {
      if (!audio_osc_control_source(names[i])) {
         continue;
      }
      char key[96];
      g_snprintf(key, sizeof(key), "audio.control.%s", names[i]);
      char *saved = rrclient_database_setting_get(key);
      if (saved) {
         char *end = NULL;
         double value = g_ascii_strtod(saved, &end);
         if (end != saved && !*end && isfinite(value)) {
            rr_osc_numeric_t *control = audio_osc_numeric_slot(names[i], TRUE);
            if (control) {
               control->value = value;
               control->valid = TRUE;
               control->persistent = TRUE;
               rr_logic_signal_voltage(control->id, true, control->value);
            }
         }
      }
      g_free(saved);
   }
   g_strfreev(names);
   g_free(list);
}
static void audio_osc_apply_controls(unsigned slot) {
   if (!osc_engine || slot < 1 || slot > RR_AUDIO_OSC_MAX || !oscillator_configs[slot - 1].active) {
      return;
   }
   rr_audio_osc_config_t effective = oscillator_configs[slot - 1];
   for (unsigned p = 0; p < 3; p++) {
      const char *binding = osc_control_bindings[slot - 1][p];
      if (!*binding) {
         continue;
      }
      rr_osc_numeric_t *source = audio_osc_numeric_slot(binding, FALSE);
      if (!source || !source->valid) {
         continue;
      }
      const double value = source->value;
      if (p == 0) {
         if (value >= 0 && value < 21600. && !(value >= 7200. && audio_osc_has_low_consumer(slot))) {
            effective.frequency_hz = value;
         }
      } else if (p == 1) {
         if (value >= -90. && value <= 0.) {
            effective.level_db = value;
         }
      } else if (isfinite(value) && value >= 0. && value <= 3. && floor(value) == value) {
         effective.waveform = (unsigned)value;
      }
   }
   rr_audio_engine_osc_set(osc_engine, slot, &effective);
}
static void audio_osc_control_request(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length != sizeof(rr_audio_osc_control_request_t)) {
      return;
   }
   rr_audio_osc_control_request_t request;
   memcpy(&request, message->payload, sizeof(request));
   if (!memchr(request.source, 0, sizeof(request.source)) || !memchr(request.property, 0, sizeof(request.property)) ||
       !audio_osc_control_source(request.source)) {
      return;
   }
   if (request.action == 'V' || request.action == 'S') {
      /* Physical MIDI outputs are live sources; never save a held note
       * or controller position as a persistent fallback. */
      if (request.action == 'S' && g_str_has_prefix(request.source, "control.midi.")) {
         return;
      }
      if (!isfinite(request.value)) {
         return;
      }
      rr_osc_numeric_t *source = audio_osc_numeric_slot(request.source, TRUE);
      if (!source) {
         return;
      }
      const gboolean new_source = !source->valid;
      source->value = request.value;
      source->valid = TRUE;
      rr_logic_signal_voltage(source->id, true, source->value);
      if (request.action == 'S') {
         source->persistent = TRUE;
         char key[96], number[G_ASCII_DTOSTR_BUF_SIZE];
         g_snprintf(key, sizeof(key), "audio.control.%s", source->id);
         g_ascii_dtostr(number, sizeof(number), source->value);
         rrclient_database_setting_set(key, number);
         audio_osc_control_save_list();
      }
      for (unsigned slot = 1; slot <= RR_AUDIO_OSC_MAX; slot++) {
         audio_osc_apply_controls(slot);
      }
      rr_soundboard_numeric_source_changed(source->id, source->value);
      if (new_source || request.action == 'S') {
         event_emit("client.audio.route.changed", NULL, NULL);
      }
      return;
   }
   if (request.action == 'D') {
      rr_osc_numeric_t *source = audio_osc_numeric_slot(request.source, FALSE);
      if (!source) {
         return;
      }
      for (unsigned slot = 0; slot < RR_AUDIO_OSC_MAX; slot++) {
         for (unsigned p = 0; p < 3; p++) {
            if (!strcmp(osc_control_bindings[slot][p], source->id)) {
               char key[96];
               g_snprintf(key, sizeof(key), "audio.osc.%u.control.%s", slot + 1, p == 0 ? "frequency" : p == 1 ? "level" : "waveform");
               osc_control_bindings[slot][p][0] = 0;
               rrclient_database_setting_set(key, "");
               audio_osc_apply_controls(slot + 1);
            }
         }
      }
      char key[96];
      g_snprintf(key, sizeof(key), "audio.control.%s", source->id);
      rrclient_database_setting_set(key, "");
      rr_logic_signal_voltage(source->id, false, 0.);
      memset(source, 0, sizeof(*source));
      audio_osc_control_save_list();
      event_emit("client.audio.route.changed", NULL, NULL);
      return;
   }
   unsigned p = 0;
   if (request.slot < 1 || request.slot > RR_AUDIO_OSC_MAX || !audio_osc_control_property(request.property, &p) ||
       !oscillator_configs[request.slot - 1].active || (request.action != 'B' && request.action != 'U')) {
      return;
   }
   char *binding = osc_control_bindings[request.slot - 1][p];
   if (request.action == 'B') {
      g_strlcpy(binding, request.source, 64);
   } else if (!strcmp(binding, request.source)) {
      binding[0] = 0;
   } else {
      return;
   }
   char key[96];
   g_snprintf(key, sizeof(key), "audio.osc.%u.control.%s", request.slot, request.property);
   rrclient_database_setting_set(key, binding);
   audio_osc_apply_controls(request.slot);
   event_emit("client.audio.route.changed", NULL, NULL);
}
void audio_request_oscillator_control(const rr_audio_osc_control_request_t *request) {
   if (!request) {
      return;
   }
   rr_event_message_t message = {.name = RRCLIENT_AUDIO_OSC_CONTROL_REQUEST, .payload = request, .length = sizeof(*request)};
   event_emit_message(&message);
}

static GSource *osc_pump_source;
static gboolean audio_osc_patch(const rr_audio_osc_request_t *req);
static gboolean audio_osc_has_low_consumer(unsigned slot);
static gboolean audio_osc_pump(gpointer unused);
static gboolean audio_osc_source_port(const char *name, unsigned *slot, unsigned *port) {
   unsigned index = 0;
   char side = 0, extra = 0;
   if (!name || sscanf(name, "osc.%u.%c%c", &index, &side, &extra) != 2 || index < 1 || index > RR_AUDIO_OSC_MAX || (side != 'I' && side != 'Q')) {
      return FALSE;
   }
   if (slot) {
      *slot = index;
   }
   if (port) {
      *port = side == 'Q';
   }
   return TRUE;
}
bool audio_oscillator_source_present(const char *name) {
   unsigned slot = 0;
   return audio_osc_source_port(name, &slot, NULL) && oscillator_configs[slot - 1].active;
}

/* The saved oscillator settings are the property state. Live wired control
 * inputs may override these settings without changing their persisted values. */
static const char *const osc_property_waveforms[]={"sine","square","triangle","saw"};
static unsigned osc_property_slot(const char *id) {
   unsigned slot=0;char tail=0;
   return id && sscanf(id,"osc.%u%c",&slot,&tail)==1 && slot && slot<=RR_AUDIO_OSC_MAX &&
      oscillator_configs[slot-1].active?slot:0;
}
static const rr_property_descriptor_t osc_properties[]={
   {.name="frequency",.label="Frequency",.type=VAL_DOUBLE,.unit="Hz",.readable=true,.writable=true,
      .has_min=true,.minimum={.d=0},.has_max=true,.maximum={.d=21000},.has_step=true,.step={.d=1},
      .has_default=true,.default_value={.d=1200}},
   {.name="level",.label="Level",.type=VAL_DOUBLE,.unit="dBFS",.readable=true,.writable=true,
      .has_min=true,.minimum={.d=-90},.has_max=true,.maximum={.d=0},.has_step=true,.step={.d=.5},
      .has_default=true,.default_value={.d=-18}},
   {.name="waveform",.label="Waveform",.type=VAL_STR,.readable=true,.writable=true,
      .enum_values="sine square triangle saw",.has_default=true,.default_value={.s="sine"}}
};
static bool osc_property_foreach(void *owner,const char *id,rr_property_iter_fn visit,void *user) {
   (void)owner;
   if(!osc_property_slot(id)||!visit) return false;
   for(unsigned i=0;i<G_N_ELEMENTS(osc_properties);i++) {
      rr_property_descriptor_t d=osc_properties[i];
      if(i==0 && audio_osc_has_low_consumer(osc_property_slot(id))) d.maximum.d=7199.999;
      if(!visit(&d,user)) return false;
   }
   return true;
}
static bool osc_property_describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   (void)owner;
   unsigned slot=osc_property_slot(id);
   if(!slot||!name||!out) return false;
   for(unsigned i=0;i<G_N_ELEMENTS(osc_properties);i++) if(!strcmp(name,osc_properties[i].name)) {
      *out=osc_properties[i];
      if(i==0 && audio_osc_has_low_consumer(slot)) out->maximum.d=7199.999;
      return true;
   }
   return false;
}
static bool osc_property_read(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   (void)owner;
   unsigned slot=osc_property_slot(id);rr_property_descriptor_t d;
   if(!slot||!out||!osc_property_describe(NULL,id,name,&d)) return false;
   const rr_audio_osc_config_t *cfg=&oscillator_configs[slot-1];
   *out=(rr_property_snapshot_t){.value_type=d.type,.known=true,.available=true,.observed=true};
   if(!strcmp(name,"frequency")) out->value.d=cfg->frequency_hz;
   else if(!strcmp(name,"level")) out->value.d=cfg->level_db;
   else {
      if(cfg->waveform>=G_N_ELEMENTS(osc_property_waveforms)) return false;
      out->value.s=osc_property_waveforms[cfg->waveform];
   }
   return true;
}
static rr_control_result_t osc_property_write(void *owner,const char *id,const char *name,val_type_t type,
   const dict_value_t *v,rr_block_property_complete_fn complete,void *user) {
   (void)owner;(void)user;
   if(complete) return RR_CONTROL_UNSUPPORTED;
   unsigned slot=osc_property_slot(id);rr_property_descriptor_t d;
   if(!slot||!osc_property_describe(NULL,id,name,&d)) return RR_CONTROL_NOT_FOUND;
   rr_control_result_t result=rr_block_property_validate(&d,type,v);
   if(result!=RR_CONTROL_OK) return result;
   rr_audio_osc_request_t req={.action='P',.slot=slot};
   g_strlcpy(req.property,name,sizeof(req.property));
   if(type==VAL_STR) {
      unsigned i=0;
      for(;i<G_N_ELEMENTS(osc_property_waveforms);i++) if(!strcmp(v->s,osc_property_waveforms[i])) break;
      if(i==G_N_ELEMENTS(osc_property_waveforms)) return RR_CONTROL_INVALID;
      req.number=i;
   } else req.number=v->d;
   audio_request_oscillator(&req);
   return RR_CONTROL_PENDING;
}
const rr_block_property_provider_t rr_audio_oscillator_property_provider={
   .foreach=osc_property_foreach,.describe=osc_property_describe,
   .read=osc_property_read,.write=osc_property_write
};

/* Core-domain control of a disconnected, pull-driven native DSP source. */
static void audio_osc_request(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length != sizeof(rr_audio_osc_request_t)) {
      return;
   }
   const rr_audio_osc_request_t *req = message->payload;
   /* Duplicate a native oscillator on the engine-owning core thread.
    * B uses port as source slot, slot as fresh destination. No PCM buses,
    * LV2/modem consumers, or numeric control bindings are copied. */
   if (req->action == 'B') {
      unsigned original = req->port, dest = req->slot;
      if (original < 1 || original > RR_AUDIO_OSC_MAX || dest < 1 || dest > RR_AUDIO_OSC_MAX || original == dest || !oscillator_configs[original - 1].active ||
          oscillator_configs[dest - 1].active) {
         return;
      }
      rr_audio_osc_request_t clone = {.action = 'A', .slot = dest, .config = oscillator_configs[original - 1]};
      clone.config.route = 'M';
      rr_event_message_t clone_msg = {.name = RRCLIENT_AUDIO_OSC_REQUEST, .payload = &clone, .length = sizeof(clone)};
      audio_osc_request(&clone_msg, NULL);
      return;
   }
   unsigned slot = req->slot;
   if (req->action == 'A' && !slot) {
      for (unsigned i = 0; i < RR_AUDIO_OSC_MAX; i++) {
         if (!oscillator_configs[i].active) {
            slot = i + 1;
            break;
         }
      }
   }
   if (slot < 1 || slot > RR_AUDIO_OSC_MAX || (req->action != 'A' && req->action != 'D' && req->action != 'P' && req->action != 'C' && req->action != 'U')) {
      return;
   }
   if (req->action == 'C' || req->action == 'U') {
      if (!audio_osc_patch(req)) {
         Log(LOG_WARN, "audio.osc", "Rejected oscillator %u pin %u link to %.*s", slot, req->port, (int)sizeof(req->target), req->target);
      }
      return;
   }
   rr_audio_osc_config_t cfg = req->action == 'P' ? oscillator_configs[slot - 1] : req->config;
   if (req->action == 'P') {
      if (!cfg.active || !memchr(req->property, 0, sizeof(req->property))) {
         return;
      }
      if (!strcmp(req->property, "frequency")) {
         cfg.frequency_hz = req->number;
      } else if (!strcmp(req->property, "level")) {
         cfg.level_db = req->number;
      } else if (!strcmp(req->property, "waveform")) {
         if (!isfinite(req->number) || req->number < 0. || req->number > 3. || req->number != floor(req->number)) {
            return;
         }
         cfg.waveform = (unsigned)req->number;
      } else {
         return;
      }
   }
   if (req->action == 'D') {
      cfg = (rr_audio_osc_config_t){0};
   } else {
      cfg.active = true;
   }
   if (cfg.active && cfg.frequency_hz >= 7200. && audio_osc_has_low_consumer(slot)) {
      Log(LOG_WARN, "audio.osc", "Frequency %.1f Hz exceeds the connected 16k source bandwidth", cfg.frequency_hz);
      return;
   }
   /* Ports are unconnected until the routing system explicitly patches them. */
   cfg.route = 'M';
   if (!osc_engine || !rr_audio_engine_osc_set(osc_engine, slot, &cfg)) {
      Log(LOG_WARN, "audio.osc", "Oscillator %u rejected: invalid parameters or source bank unavailable", slot);
      return;
   }
   oscillator_configs[slot - 1] = cfg;
   if (req->action == 'D') {
      for (unsigned p = 0; p < 3; p++) {
         osc_control_bindings[slot - 1][p][0] = 0;
         char k[96];
         g_snprintf(k, sizeof(k), "audio.osc.%u.control.%s", slot, p == 0 ? "frequency" : p == 1 ? "level" : "waveform");
         rrclient_database_setting_set(k, "");
      }
   } else {
      audio_osc_apply_controls(slot);
   }
   if (req->action == 'D') {
      for (unsigned port = 0; port < 2; port++) {
         rr_audio_osc_request_t disconnect = {.action = 'U', .slot = slot, .port = port};
         g_strlcpy(disconnect.target, "all", sizeof(disconnect.target));
         audio_osc_patch(&disconnect);
      }
   }
   char key[80], value[128];
   g_snprintf(key, sizeof(key), "audio.osc.%u", slot);
   g_snprintf(value, sizeof(value), "%.8f,%.2f,%u,%c", cfg.frequency_hz, cfg.level_db, cfg.waveform, cfg.route);
   rrclient_database_setting_set(key, cfg.active ? value : "");
   event_emit("client.audio.route.changed", NULL, NULL);
}
void audio_request_oscillator(const rr_audio_osc_request_t *req) {
   if (!req) {
      return;
   }
   rr_event_message_t message = {.name = RRCLIENT_AUDIO_OSC_REQUEST, .payload = req, .length = sizeof(*req)};
   event_emit_message(&message);
}

void audio_request_tx_transport_binding_channel_rate(bool connected, bool hq, unsigned channel) {
   (void)hq;
   (void)channel;
   if (connected) Log(LOG_WARN, "audio.tx", "Obsolete global TX transport rejected");
}
/* Lock-free batch counters at real PCM boundaries. Only the core emits
 * diagnostics; never format log messages on the mixer worker. */
static volatile gint tx_diag_capture_native, tx_diag_capture_lq, tx_diag_capture_hq;
static unsigned tx_diag_capture_ticks, tx_diag_capture_drained;
static volatile gint tx_diag_lq_push, tx_diag_hq_push, tx_diag_lq_reject, tx_diag_hq_reject;
static volatile gint tx_diag_lq_out, tx_diag_hq_out, tx_diag_src_blocked;
static volatile gint tx_hq_mic_connected;
static guint tx_hq_rate;
void audio_request_tx_transport_binding(bool connected) {
   const bool selected = connected;
   const rr_event_message_t event = {
      .name = RRCLIENT_AUDIO_TX_TRANSPORT_BIND,
      .payload = &selected, .length = sizeof(selected)
   };
   event_emit_message(&event);
}
void audio_request_tx_transport_binding_rate(bool connected, bool hq) {
   if (!hq) {
      audio_request_tx_transport_binding(connected);
      return;
   }
   const bool selected = connected;
   const rr_event_message_t event = {
      .name = RRCLIENT_AUDIO_TX_HQ_TRANSPORT_BIND,
      .payload = &selected, .length = sizeof(selected)
   };
   event_emit_message(&event);
}
typedef struct {
   guint8 channel;
   gboolean connected;
} rr_tx_hq_mic_channel_request_t;
void audio_request_tx_hq_mic_binding_channel(unsigned channel, bool connected) {
   if (channel > 1) return;
   const rr_tx_hq_mic_channel_request_t req = {
      .channel = (guint8)channel, .connected = connected
   };
   event_emit_message(&(rr_event_message_t){
      .name = RRCLIENT_AUDIO_TX_HQ_MIC_BIND, .payload = &req, .length = sizeof(req)
   });
}
void audio_request_tx_hq_mic_binding(bool connected) {
   audio_request_tx_hq_mic_binding_channel(0, connected);
}
static void audio_tx_hq_mic_bind_core(const rr_event_message_t *event, void *user) {
   (void)user;
   if (!event || !event->payload || event->length != sizeof(rr_tx_hq_mic_channel_request_t)) return;
   const rr_tx_hq_mic_channel_request_t *req = event->payload;
   if (req->channel > 1) return;
   const char *key = req->channel ?
      "audio.graph.tx.hq.mic.connected.right" : "audio.graph.tx.hq.mic.connected";
   if (!rrclient_database_setting_set(key, req->connected ? "true" : "false")) return;
   const unsigned bit = 1u << req->channel;
   const unsigned current = (unsigned)g_atomic_int_get(&tx_hq_mic_connected);
   const unsigned next = req->connected ? current | bit : current & ~bit;
   g_atomic_int_set(&tx_hq_mic_connected, (gint)next);
   if (tx_hq_engine)
      rr_audio_engine_route(tx_hq_engine, "local.dsp0.mic.hq",
                            mic_route_from_mask(next));
   if (audio_enabled) {
      audio_primary_capture_reconcile();
      audio_modem_hq_capture_reconcile();
   }
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_tx_transport_bind_restore(void) {
   char *mic = rrclient_database_setting_get("audio.graph.tx.hq.mic.connected");
   char *right = rrclient_database_setting_get("audio.graph.tx.hq.mic.connected.right");
   const unsigned left = mic && (!g_ascii_strcasecmp(mic, "true") || !strcmp(mic, "1")) ? 1u : 0u;
   const unsigned right_mask = right && (!g_ascii_strcasecmp(right, "true") || !strcmp(right, "1")) ? 2u : 0u;
   g_atomic_int_set(&tx_hq_mic_connected, (gint)(left | right_mask));
   g_free(mic);
   g_free(right);
}

/* Explicit IC outputs are producers on the existing local RX mixer.
 * The IC host invokes this only for an actual saved public-pin cable.
 * No connection to a speaker, codec or PTT is manufactured here; the
 * RX mixer still requires its own ordinary visible output cable. */
bool rrclient_ic_pcm_mixer_sink(const char *instance, const char *sink,
                               const void *samples, size_t frames,
                               unsigned rate_hz) {
   if(!audio_enabled || !instance || !*instance || !samples || !frames)
      return false;
   rr_audio_engine_t *engine=NULL;
   if(rate_hz==16000 && !strcmp(sink,"local.mix.rx.lq"))
      engine=rx_engine;
   else if(rate_hz==16000 && !strcmp(sink,"local.mix.tx.lq"))
      engine=tx_engine;
   else if((rate_hz==44100 || rate_hz==48000) &&
           !strcmp(sink,"local.mix.rx.hq") && hq_engine &&
           rr_audio_engine_sample_rate(hq_engine)==rate_hz)
      engine=hq_engine;
   else if((rate_hz==44100 || rate_hz==48000) &&
           !strcmp(sink,"local.mix.tx.hq") && tx_hq_engine &&
           rr_audio_engine_sample_rate(tx_hq_engine)==rate_hz)
      engine=tx_hq_engine;
   if(!engine) return false;
   rr_pcm_stream_format_t current={0};
   if(!rr_audio_engine_stream_format(engine,instance,&current)) {
      const rr_pcm_stream_format_t format={rate_hz,1,RR_PCM_S16LE};
      if(!rr_audio_engine_add_stream_format(engine,instance,&format) ||
         !rr_audio_engine_route(engine,instance,'S'))
         return false;
   } else if(current.sample_rate_hz!=rate_hz || current.channels!=1 ||
             current.format!=RR_PCM_S16LE) return false;
   /* After removing and later restoring a visible IC cable, the stream
    * still exists but is intentionally muted. Re-arm only when the live
    * graph again invokes this explicit sink adapter. */
   rr_audio_stream_status_t status={0};
   if(!rr_audio_engine_stream_status(engine,instance,&status)) return false;
   if(status.route!='S' && !rr_audio_engine_route(engine,instance,'S'))
      return false;
   return rr_audio_engine_push_pcm(engine,instance,samples,frames);
}
void rrclient_ic_pcm_mixer_disconnect(const char *instance,
                                      const char *sink,unsigned rate_hz) {
   if(!audio_enabled || !instance || !*instance || !sink) return;
   rr_audio_engine_t *engine=NULL;
   if(rate_hz==16000 && !strcmp(sink,"local.mix.rx.lq"))
      engine=rx_engine;
   else if(rate_hz==16000 && !strcmp(sink,"local.mix.tx.lq"))
      engine=tx_engine;
   else if((rate_hz==44100 || rate_hz==48000) &&
           !strcmp(sink,"local.mix.rx.hq") && hq_engine &&
           rr_audio_engine_sample_rate(hq_engine)==rate_hz)
      engine=hq_engine;
   else if((rate_hz==44100 || rate_hz==48000) &&
           !strcmp(sink,"local.mix.tx.hq") && tx_hq_engine &&
           rr_audio_engine_sample_rate(tx_hq_engine)==rate_hz)
      engine=tx_hq_engine;
   /* A removed wire immediately mutes the existing mixer input.
    * Leaving it routed while merely stopping worker samples can replay
    * queued PCM after the operator disconnects its visible cable. */
   if(engine) (void)rr_audio_engine_route(engine,instance,'M');
}
static void tx_mix_output(const int16_t *stereo, size_t frames, unsigned mask, void *unused) {
   (void)unused;
   if (stereo && frames && mask) {
      g_atomic_int_inc(&tx_diag_lq_out);
      rr_audio_graph_pcm_account("local.mix.tx.lq", TRUE, frames);
      const rr_pcm_stream_format_t format = {16000, 2, RR_PCM_S16LE};
      audio_voltage_meter_feed("local.mix.tx.lq", stereo, frames, &format);
      rr_roomtx_feed_channels("local.mix.tx.lq", stereo, frames, &format, mask);
   }
}

bool audio_tx_source_register(const char *id, const rr_pcm_stream_format_t *format) {
   if (!tx_engine || !id || !*id || !format || !rr_pcm_stream_format_valid(format)) {
      return false;
   }

   if (!rr_audio_engine_add_stream_format(tx_engine, id, format)) {
      return false;
   }

   return rr_audio_engine_route(tx_engine, id, 'M');
}

bool audio_tx_source_route(const char *id, bool connected) {
   return tx_engine && id && *id && rr_audio_engine_route(tx_engine, id, connected ? 'S' : 'M');
}

bool audio_tx_source_push(const char *id, const void *pcm, size_t frames) {
   return tx_engine && id && *id && pcm && frames && rr_audio_engine_push_pcm(tx_engine, id, pcm, frames);
}

static void tx_hq_mix_output(const int16_t *stereo, size_t frames, unsigned mask, void *unused) {
   (void)unused;
   if (stereo && frames && mask) {
      g_atomic_int_inc(&tx_diag_hq_out);
      const rr_pcm_stream_format_t format = {tx_hq_rate, 2, RR_PCM_S16LE};
      audio_voltage_meter_feed("local.mix.tx.hq", stereo, frames, &format);
      rr_roomtx_feed_channels("local.mix.tx.hq", stereo, frames, &format, mask);
   }
}

/* The named converter's input is a real, graph-controlled PCM edge. */
#define HQ_BUS_LEGACY_ID "bus.rx16"
#define RX16_HQ_EDGE_KEY "audio.graph.local.resample.rx.hq.connected"
static volatile gint rx16_hq_edge_connected;
static char recording_playback_route = 'M';
static struct {
   char attachment[64];
   char id[32];
} dcc_sinks[IRC_AUDIO_MAX_SESSIONS];
/* Independent PCM sources; neither is connected by default. */
#define DECODER_RX_ID "decoder.rx"
#define UI_SOUNDS_ID "local.ui.sounds"
#define UI_SOUNDS_HQ_ID "local.ui.sounds.hq"
static char decoder_rx_route = 'M';
static char ui_sounds_route = 'M', ui_sounds_hq_route = 'M';
static char ui_sounds_tx_route = 'M';
/* One reusable prepared FIR generates native-clock UI sound PCM once,
 * then fans that converted buffer out to every attached HQ consumer. */
G_LOCK_DEFINE_STATIC(ui_sounds_hq_src);
static rr_pcm_resampler_t *ui_sounds_hq_src;
static char recording_playback_hq_route = 'S';
#define RECORDING_PLAYBACK_ID "local.playback"
#define RECORDING_PLAYBACK_HQ "local.playback.hq"
#define RECORDING_PLAYBACK_L "local.playback.L"
#define RECORDING_PLAYBACK_R "local.playback.R"
static GMutex rx_sink_lock;
static int rx_sink_fd = -1;
static unsigned rx_sink_channels = 2, rx_sink_left_channel = 0, rx_sink_right_channel = 1;
/* The graph's speaker MUTE input gates only the physical sink. PCM
 * analysis, waterfalls, secondary consumers and recordings remain live. */
static volatile gint audio_primary_speaker_muted;
/* Independent HQ speaker fan-out: primary dsp0 and each secondary sink
 * have separate connection and gain state. */
#define HQ_PRIMARY_ROUTE_KEY "audio.graph.hq.primary-connected"
#define HQ_PRIMARY_AUTO_KEY "audio.graph.auto-wire.primary-hq"
/* Selected host endpoints are persisted with the graph, not duplicated in
 * legacy config-file device fields. A blank inventory selects the system
 * Pulse/PipeWire endpoint, whose physical sink/source is user-controlled. */
static char *audio_graph_capture_inventory;
static char *audio_graph_playback_inventory;
static bool audio_graph_devices_loaded;
static bool audio_graph_capture_selected;
static bool audio_graph_playback_selected;
static void audio_graph_devices_reload(void) {
   g_free(audio_graph_capture_inventory);
   g_free(audio_graph_playback_inventory);
   char *document = rrclient_database_setting_get(RR_AUDIO_GRAPH_DEVICES_KEY);
   if (!document) {
      /* One-time upgrade. Legacy config keys are never consulted after
       * the graph document exists, including an intentionally empty one. */
      const char *captures = cfg_get("audio.capture-devices");
      const char *playbacks = cfg_get("audio.playback-devices");
      const char *capture = cfg_get("audio.capture-device");
      const char *playback = cfg_get("audio.playback-device");
      if ((!captures || !*captures) && capture && *capture &&
          strcmp(capture, "none") && strcmp(capture, "default"))
         captures = capture;
      if ((!playbacks || !*playbacks) && playback && *playback &&
          strcmp(playback, "none") && strcmp(playback, "default"))
         playbacks = playback;
      document = rr_audio_graph_devices_document(captures, playbacks);
      if (document && rrclient_database_setting_set(
             RR_AUDIO_GRAPH_DEVICES_KEY, document)) {
         Log(LOG_INFO, "audio.device",
             "Imported legacy capture/playback choices into graph device records");
      } else {
         Log(LOG_WARN, "audio.device",
             "Could not persist graph device inventory; legacy choices not applied");
      }
   }
   audio_graph_capture_inventory = rr_audio_graph_devices_list(document, TRUE);
   audio_graph_playback_inventory = rr_audio_graph_devices_list(document, FALSE);
   audio_graph_capture_selected = audio_graph_capture_inventory &&
                                  *audio_graph_capture_inventory;
   audio_graph_playback_selected = audio_graph_playback_inventory &&
                                   *audio_graph_playback_inventory;
   g_free(document);
   audio_graph_devices_loaded = true;
}
static const char *audio_graph_devices_list(bool capture) {
   if (!audio_graph_devices_loaded)
      audio_graph_devices_reload();
   return capture ? audio_graph_capture_inventory : audio_graph_playback_inventory;
}
static bool audio_graph_devices_selected(bool capture) {
   if (!audio_graph_devices_loaded)
      audio_graph_devices_reload();
   return capture ? audio_graph_capture_selected : audio_graph_playback_selected;
}
static const char *audio_graph_default_capture(void) {
   return audio_graph_devices_selected(true) ? NULL : "pulse:default";
}

/* An unset route can be initialized by Auto-plumb once. A saved "0"
 * remains a deliberate disconnect, even when Auto-plumb stays enabled. */
static gint hq_primary_connected = FALSE;
/* Explicit graph persistence only. A missing key is not an implicit cable. */
static bool audio_primary_speaker_saved_wire(const char *value) {
   return value && (!strcmp(value, "1") || !g_ascii_strcasecmp(value, "true"));
}
/* The primary dsp0 speaker exists in exactly two cases: an explicitly
 * selected primary playback card, or zero selected playback cards (the
 * Pulse/PipeWire default stream). A list-only configuration uses only its
 * selected secondary device blocks; never create a surprise default sink. */
static bool audio_primary_playback_enabled(void) {
   return !audio_graph_devices_selected(false);
}
/* Keep the persisted primary cable across device-mode transitions. Seed it
 * only when a primary endpoint is actually in use, and only if no user
 * preference was ever stored. Re-entering default mode needs no restart. */
static bool audio_primary_playback_restore(void) {
   char *saved = rrclient_database_setting_get(HQ_PRIMARY_ROUTE_KEY);
   if (!saved && audio_primary_playback_enabled()) {
      char *auto_plumb = rrclient_database_setting_get("audio.graph.auto-plumb");
      const bool enabled = !auto_plumb ||
         g_ascii_strcasecmp(auto_plumb, "false");
      if (enabled && rrclient_database_setting_set(HQ_PRIMARY_ROUTE_KEY, "1")) {
         rrclient_database_setting_set(HQ_PRIMARY_AUTO_KEY, "true");
         saved = g_strdup("1");
         Log(LOG_INFO, "audio.routing",
             "Auto-plumb: HQ RX bus -> Pulse/PipeWire default playback");
      }
      g_free(auto_plumb);
   }
   const bool wired = audio_primary_speaker_saved_wire(saved);
   g_atomic_int_set(&hq_primary_connected, wired);
   g_free(saved);
   return wired;
}


static double hq_primary_gain_db[2] = {0., 0.};
static double hq_primary_gain_linear[2] = {1., 1.};
/* Counters incremented on audio threads, inspected/reset on the core timer. No logging or formatting is allowed in a real-time PCM callback. */
static volatile gint rx_legacy_pcm_blocks, rx_muted_pcm_blocks;
static volatile gint rx_bridge_pcm_blocks, rx_hq_pcm_blocks;
static volatile gint rx_sink_written_blocks, rx_sink_failed_blocks;
static gboolean rx_pcm_audible(const int16_t *pcm, size_t count) {
   /* A single useful frame suffices for indicating that a bus has signal;
    * do not confuse active stream registrations with non-silent PCM. */
   for (size_t i = 0; i < count; i++) {
      if (pcm[i] >= 32 || pcm[i] <= -32) {
         return TRUE;
      }
   }

   return FALSE;
}

/* Mixer outputs use the same subscriber publisher as ingress sources. */
static void audio_pcm_publish_bus(const char *id, const int16_t *pcm,
                                  size_t frames, unsigned rate);
/* Pre-fader routed stereo: stable for recording and AF measurements regardless of user RX gain/volume. Source-specific modem taps run even on muted routes. */
static void rx_analysis_output(const int16_t *pcm, size_t frames, void *user) {
   (void)user;

   /* Graph-owned AF Waterfall sinks subscribe through their AUDIO IN
    * graph edge; never publish a second implicit FFT stream. */
   /* Mixer outputs are independent PCM fan-out sources, not exclusive
    * destinations. Passive AF viewers can tap the same bus without
    * stealing the existing resampler, recorder or speaker connection. */
   audio_pcm_publish_bus("local.mix.rx.lq", pcm, frames, 16000);
}

/* The low-rate bus is upsampled once at the boundary of the final HQ bus. In particular, no network codec, modem or narrowband AF analyzer should inherit the
 * sound-card playback clock. This is a producer-side push: the destination's resampler runs here, outside either engine's mixer lock. */
static void rx_low_bus_output(const int16_t *pcm, size_t frames, void *user) {
   (void)user;

   if (frames && g_atomic_int_get(&rx16_hq_edge_connected) &&
       rx_pcm_audible(pcm, frames * 2))
      g_atomic_int_inc(&rx_bridge_pcm_blocks);

   /* The prepared graph connection is authoritative. This callback only
    * delivers samples across a connected boundary; it cannot create one. */
   if (frames && g_atomic_int_get(&rx16_hq_edge_connected) && hq_engine &&
       rr_audio_engine_push_pcm(hq_engine, HQ_BUS_LEGACY_ID, pcm, frames)) {
      rr_audio_graph_pcm_account("local.resample.rx.hq", FALSE, frames);
   }
}

/* Voice speaker PCM is mixed independently from every radio bus and is
 * published under one graph-owned output port. No implicit speaker route. */
static void audio_chat_mix_output(const int16_t *pcm, size_t frames, void *unused) {
   (void)unused;
   if (!pcm || !frames) return;
   /* All subscribers, including recording, are selected by their
    * graph input ports, not dispatched independently by this callback. */
   audio_pcm_publish_bus("local.chat.mix", pcm, frames, 48000);
   /* Never push disconnected chat audio to the HQ playback executor. */
   if (g_atomic_int_get(&chat_mix_output_connected) && hq_engine)
      (void)rr_audio_engine_push_pcm(hq_engine, "local.chat.mix", pcm, frames);
}
/* Post-fader HQ PCM goes exclusively to the speaker's fwdsp sink. */
static void rx_sink_output(const int16_t *pcm, size_t frames, void *user) {
   (void)user;
   /* HQ mixer taps retain their actual 44.1/48 kHz sample clock. */
   audio_pcm_publish_bus("local.mix.rx.hq", pcm, frames, active_hq_output_rate);

   if (frames && rx_pcm_audible(pcm, frames * 2)) {
      g_atomic_int_inc(&rx_hq_pcm_blocks);
   }
   int16_t interleaved[960u * RR_AUDIO_MAX_DEVICE_CHANNELS];
   const int16_t *device_pcm = pcm;
   /* The publish step already distributes HQ PCM to every separately
    * wired secondary speaker mixer; no exclusive or duplicate feed. */
   g_mutex_lock(&rx_sink_lock);
   if (!g_atomic_int_get(&hq_primary_connected)) {
      g_mutex_unlock(&rx_sink_lock);
      return;
   }
   const unsigned channels = rx_sink_channels;
   if (channels != 2 || rx_sink_left_channel != 0 || rx_sink_right_channel != 1) {
      const rr_audio_channel_edge_t edges[] = {
         {.pcm = pcm, .source_channels = 2, .source_channel = 0, .sink_channel = rx_sink_left_channel, .gain_percent = 100},
         {.pcm = pcm, .source_channels = 2, .source_channel = 1, .sink_channel = rx_sink_right_channel, .gain_percent = 100}};
      if (frames > 960 || !rr_audio_channels_mix_s16(interleaved, frames, channels, edges, G_N_ELEMENTS(edges))) {
         g_mutex_unlock(&rx_sink_lock);
         return;
      }
      device_pcm = interleaved;
   }
   /* Mute at the physical endpoint, AFTER the bus was published for
    * waterfalls, recorders and other consumers. Feed silence to keep the
    * sound-card clock running throughout PTT. */
   if (g_atomic_int_get(&audio_primary_speaker_muted)) {
      if (frames > 960 || channels > RR_AUDIO_MAX_DEVICE_CHANNELS) {
         g_mutex_unlock(&rx_sink_lock);
         return;
      }
      memset(interleaved, 0, frames * channels * sizeof(interleaved[0]));
      device_pcm = interleaved;
   }
   /* Apply only dsp0's hardware trim, not the HQ bus master fader.
    * Factors are prepared on control changes, never in the audio callback. */
   const double master = primary_playback_device.native_endpoint ?
      CLAMP(g_atomic_int_get(&native_speaker_volume), 0, 100) / 100. : 1.;
   const double gain_l = hq_primary_gain_linear[0] * master;
   const double gain_r = hq_primary_gain_linear[1] * master;
   if ((gain_l != 1. || gain_r != 1.) &&
       frames <= 960 && channels <= RR_AUDIO_MAX_DEVICE_CHANNELS) {
      if (device_pcm != interleaved)
         memcpy(interleaved, device_pcm, frames * channels * sizeof(int16_t));
      for (size_t i = 0; i < frames; i++)
         for (unsigned ch = 0; ch < channels; ch++) {
            double value = interleaved[i * channels + ch] *
                           (ch == 0 ? gain_l : gain_r);
            interleaved[i * channels + ch] =
               (int16_t)lrint(fmax(-32768., fmin(32767., value)));
         }
      device_pcm = interleaved;
   }
   if (primary_playback_device.native_endpoint) {
      if (rr_audio_host_endpoint_submit(primary_playback_device.native_endpoint, device_pcm, frames)) {
         rr_audio_graph_pcm_account("local.dsp0.speaker.hq", FALSE, frames);
         g_atomic_int_inc(&rx_sink_written_blocks);
      } else {
         g_atomic_int_inc(&rx_sink_failed_blocks);
      }
   } else if (rx_sink_fd >= 0) {
      if (fwdsp_pcm_write_fd(rx_sink_fd, device_pcm, frames * channels * sizeof(int16_t))) {
         rr_audio_graph_pcm_account("local.dsp0.speaker.hq", FALSE, frames);
         g_atomic_int_inc(&rx_sink_written_blocks);
      } else {
         g_atomic_int_inc(&rx_sink_failed_blocks);
         close(rx_sink_fd);
         rx_sink_fd = -1;
      }
   }
   g_mutex_unlock(&rx_sink_lock);
}

static void rx_sink_set_fd(int new_fd) {
   g_mutex_lock(&rx_sink_lock);

   if (rx_sink_fd >= 0) {
      close(rx_sink_fd);
   }
   rx_sink_fd = new_fd;
   g_mutex_unlock(&rx_sink_lock);
   /* The fwdsp/Pulse/PipeWire playback appsrc needs a steady native HQ
    * clock only while an actual sink descriptor is attached. Keep the
    * 16 kHz radio/codec buses activity-driven. No PTT is implied. */
   rr_audio_engine_set_idle_output(hq_engine, new_fd >= 0 || primary_playback_device.native_endpoint != NULL);
}

static void audio_primary_native_playback_stop(void) {
   audio_device_native_close(&primary_playback_device, &rx_sink_lock);
   rr_audio_engine_set_idle_output(hq_engine, rx_sink_fd >= 0);
}
/* Used by local SDR setup before its definition below. */
static void audio_input_gain_load(rr_audio_engine_t *engine, const char *id);
static gboolean audio_lv2_feed(const char *source, const void *samples, size_t bytes);
static gboolean audio_lv2_feed_format(const char *source, const void *samples,
                                      size_t bytes, unsigned sample_rate);
static gboolean audio_lv2_wants(const char *source);
static gboolean audio_lv2_property_target(const char *worker, const char *element, char *host, size_t host_size, char *stage, size_t stage_size);
static void audio_lv2_reconcile_chains(void);
static void audio_lv2_stop(unsigned slot, gboolean forget);
static void audio_lv2_restore(void);
static void audio_lv2_route_source(const char *id, char output);
/* Serialize registration, producer fanout and release across a PCM source
 * rate epoch. A recursive gate accommodates the existing audio callback
 * fanout hierarchy; neither mixer worker takes this gate. */
static GRecMutex rx_source_epoch_lock;
static rr_audio_engine_t *audio_stream_engine(const char *id) {
   rr_pcm_stream_format_t format;
   if (chat_engine && rr_audio_engine_stream_format(chat_engine, id, &format))
      return chat_engine;

   if (hq_engine && rr_audio_engine_stream_format(hq_engine, id, &format)) {
      return hq_engine;
   }

   if (rx_engine && rr_audio_engine_stream_format(rx_engine, id, &format)) {
      return rx_engine;
   }

   return NULL;
}

/* Saved BOOLEAN controller -> SOURCE/MUTE connections. The source
 * continues running for other consumers; the listening mixer gates just
 * its output, independently from L/R routing and rig PTT. */
/* The control plane owns the binding registry. PCM callbacks read only the
 * prepared membership set; never query SQLite or allocate under audio load. */
static GMutex audio_graph_mute_lock;
static GHashTable *audio_graph_muted_sources;
/* A separate listener-only gate: never add this set to the producer
 * suppression path in audio_source_graph_muted or decoder fanout. */
static GHashTable *audio_graph_talkback_muted_sources;
static volatile gint audio_talkback_opt_out;
static bool audio_talkback_monitor_muted(const char *source) {
   if (!source || !*source) {
      return false;
   }
   g_mutex_lock(&audio_graph_mute_lock);
   const bool muted = audio_graph_talkback_muted_sources &&
      g_hash_table_contains(audio_graph_talkback_muted_sources, source);
   g_mutex_unlock(&audio_graph_mute_lock);
   return muted;
}
bool audio_source_graph_muted(const char *source) {
   if (!source || !*source) {
      return false;
   }
   g_mutex_lock(&audio_graph_mute_lock);
   bool muted = audio_graph_muted_sources &&
                g_hash_table_contains(audio_graph_muted_sources, source);
   g_mutex_unlock(&audio_graph_mute_lock);
   return muted;
}
static bool audio_chat_controller_matches(const char *controller) {
   return controller && (!strcmp(controller, RR_AUDIO_CHAT_CONTROL_SOURCE) ||
                         !strcmp(controller, RR_AUDIO_CHAT_LEGACY_CONTROL_SOURCE));
}
/* Retain the v1.2-pre primary speaker sink gate separately from the
 * shared producer mute set, so other PCM consumers remain unaffected. */
static char audio_primary_speaker_mute_source[64];
static bool audio_mute_control_active(const char *controller);
/* Read the cached binding on the core thread; no database access or
 * control-graph queries are performed inside the PCM callback. */
void audio_speaker_mute_poll(void) {
   /* Each physical speaker owns its own CV gate; evaluating on the core
    * thread keeps the real-time callbacks free of graph/database calls. */
   g_atomic_int_set(&audio_primary_speaker_muted,
                    audio_mute_control_active(audio_primary_speaker_mute_source));
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture) {
         continue;
      }
      g_atomic_int_set(&ep->speaker_muted,
                       audio_mute_control_active(ep->speaker_mute_controller));
   }
}
static bool audio_mute_controller_valid(const char *controller) {
   if (!controller || !*controller || audio_chat_controller_matches(controller)) {
      return true;
   }
   bool valid = false, high = false;
   return strlen(controller) < 64 &&
          rr_roomtx_control_registered(controller) &&
          rr_logic_output(controller, &valid, &high);
}
static char audio_mute_nodes[RR_AUDIO_GRAPH_MAX_NODES][64];
static char audio_mute_controllers[RR_AUDIO_GRAPH_MAX_NODES][64];
static gint8 audio_mute_last[RR_AUDIO_GRAPH_MAX_NODES];
static unsigned audio_mute_node_count;
/* Core-owned map of persisted destination bindings; no SQLite on PCM ticks. */
static GHashTable *audio_mute_bindings;
static bool audio_mute_source_id_valid(const char *id) {
   return id && *id && strlen(id) < 64 &&
          g_utf8_validate(id, -1, NULL) &&
          strcmp(id, RR_AUDIO_CHAT_CONTROL_SOURCE) &&
          strcmp(id, RR_AUDIO_CHAT_PTT_SOURCE) &&
          !g_str_has_prefix(id, "control.");
}
static char *audio_mute_key(const char *source) {
   return g_strdup_printf("audio.source.%s.mute", source);
}
static bool audio_mute_control_active(const char *controller) {
   bool active = false;
   if (audio_chat_controller_matches(controller)) {
      active = rrclient_roomvoice_talking();
   } else if (controller && *controller) {
      double volts = 0.;
      bool valid = false;
      active = rr_logic_output_voltage(controller, &valid, &volts) && valid && volts >= 5.;
   }
   return active;
}
static void audio_mute_binding_cache(const char *source, const char *controller) {
   if (!audio_mute_bindings) {
      audio_mute_bindings = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   }
   if (controller && *controller) {
      g_hash_table_replace(audio_mute_bindings, g_strdup(source), g_strdup(controller));
   } else {
      g_hash_table_remove(audio_mute_bindings, source);
   }
}
static void audio_source_mute_apply_value(const char *source, const char *binding) {
   if (!audio_mute_source_id_valid(source)) return;
   const bool source_mute = audio_mute_control_active(binding);
   const bool listener_mute = source_mute ||
                              audio_talkback_monitor_muted(source);
   /* Store the actual active state, not merely whether a cable exists. */
   bool bound = binding && *binding && source_mute;
   g_mutex_lock(&audio_graph_mute_lock);
   if (audio_graph_muted_sources) {
      if (bound) g_hash_table_add(audio_graph_muted_sources, g_strdup(source));
      else g_hash_table_remove(audio_graph_muted_sources, source);
   }
   g_mutex_unlock(&audio_graph_mute_lock);
   /* The talkback gate is limited to the listening mixers. TX, chat,
    * modem, recorder and raw PCM publisher never consult this state. */
   if (rx_engine) {
      rr_audio_engine_stream_mute(rx_engine, source, listener_mute);
   }
   if (hq_engine) {
      rr_audio_engine_stream_mute(hq_engine, source, listener_mute);
   }
   if (tx_engine) {
      rr_audio_engine_stream_mute(tx_engine, source, source_mute);
   }
   if (chat_engine) {
      rr_audio_engine_stream_mute(chat_engine, source, source_mute);
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      if (extra_audio[i].mixer) {
         rr_audio_engine_stream_mute(extra_audio[i].mixer, source, listener_mute);
      }
   }
}
static void audio_source_mute_apply_one(const char *source) {
   char *key = audio_mute_key(source);
   char *binding = rrclient_database_setting_get(key);
   if (!strcmp(source, "local.dsp0.speaker.hq")) {
      g_strlcpy(audio_primary_speaker_mute_source, binding ? binding : "",
                sizeof(audio_primary_speaker_mute_source));
      g_atomic_int_set(&audio_primary_speaker_muted,
                       audio_mute_control_active(binding));
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture && !strcmp(ep->id, source)) {
         g_strlcpy(ep->speaker_mute_controller, binding ? binding : "",
                   sizeof(ep->speaker_mute_controller));
         g_atomic_int_set(&ep->speaker_muted, audio_mute_control_active(binding));
         break;
      }
   }
   /* Speaker MUTE gates the destination only. Never mute the same
    * identifier in upstream or independent per-source PCM mixers. */
   if (!g_str_has_prefix(source, "local.dsp") ||
       !g_str_has_suffix(source, ".speaker.hq")) {
      audio_mute_binding_cache(source, binding);
      audio_source_mute_apply_value(source, binding);
   }
   g_free(binding);
   g_free(key);
}
static void audio_source_mute_refresh_cv(void) {
   if (!audio_mute_bindings) {
      return;
   }
   GHashTableIter iter;
   gpointer key, value;
   g_hash_table_iter_init(&iter, audio_mute_bindings);
   while (g_hash_table_iter_next(&iter, &key, &value)) {
      if (audio_chat_controller_matches(value)) {
         continue;
      }
      if (audio_mute_control_active(value) != audio_source_graph_muted(key)) {
         audio_source_mute_apply_value(key, value);
      }
   }
}
static void audio_source_mute_apply_all(void) {
   for (unsigned i = 0; i < audio_mute_node_count; i++) {
      audio_source_mute_apply_one(audio_mute_nodes[i]);
   }
}
static void audio_logic_gate_poll(void);
void audio_mute_controls_poll(void) {
   audio_source_mute_apply_all();
   audio_speaker_mute_poll();
   audio_logic_gate_poll();
}
#define RRCLIENT_AUDIO_GATE_PCM_BIND "client.audio.logic-gate.pcm-bind"
typedef struct { char gate[64], source[64]; } rr_logic_pcm_bind_request_t;
void audio_request_logic_gate_pcm_binding(const char *gate_id, const char *source) {
   if (!gate_id || !g_str_has_prefix(gate_id,"gate.") ||
       strlen(gate_id)>=64 || !source || strlen(source)>=64) return;
   rr_logic_pcm_bind_request_t req={0};
   g_strlcpy(req.gate,gate_id,sizeof(req.gate));
   g_strlcpy(req.source,source,sizeof(req.source));
   event_emit_message(&(rr_event_message_t){
      .name=RRCLIENT_AUDIO_GATE_PCM_BIND,.payload=&req,.length=sizeof(req)});
}
static void audio_logic_gate_bind_core(const rr_event_message_t *message,
                                      void *unused) {
   (void)unused;
   if(!message || !message->payload ||
      message->length!=sizeof(rr_logic_pcm_bind_request_t))return;
   const rr_logic_pcm_bind_request_t *req=message->payload;
   if(!memchr(req->gate,0,sizeof(req->gate)) ||
      !memchr(req->source,0,sizeof(req->source)))return;
   if(!rr_logic_gate_pcm_bind(req->gate,req->source)) {
      Log(LOG_WARN,"audio.routing","Logic gate DATA IN refused: %s <- %s",
          req->gate,req->source);
      return;
   }
   event_emit("client.audio.route.changed",NULL,NULL);
}
void audio_request_source_mute_binding(const char *source, const char *controller) {
   if (!audio_mute_source_id_valid(source) ||
       (controller && strlen(controller) >= 64)) return;
   rr_audio_source_mute_bind_t req = {0};
   g_strlcpy(req.source, source, sizeof(req.source));
   if (controller) g_strlcpy(req.controller, controller, sizeof(req.controller));
   rr_event_message_t message = {
      .name = RRCLIENT_AUDIO_SOURCE_MUTE_BIND,
      .payload = &req, .length = sizeof(req)
   };
   event_emit_message(&message);
}
static void audio_source_mute_bind_core(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload ||
       message->length != sizeof(rr_audio_source_mute_bind_t)) return;
   const rr_audio_source_mute_bind_t *req = message->payload;
   if (!memchr(req->source, 0, sizeof(req->source)) ||
       !memchr(req->controller, 0, sizeof(req->controller)) ||
       !audio_mute_source_id_valid(req->source) ||
       !g_utf8_validate(req->controller, -1, NULL)) return;
   char *key = audio_mute_key(req->source);
   if (!rrclient_database_setting_set(key, req->controller)) {
      g_free(key);
      Log(LOG_WARN, "audio.graph", "MUTE cable not saved for %s: settings write failed",
          req->source);
      return;
   }
   g_free(key);
   for (unsigned i = 0; i < audio_mute_node_count; i++) {
      if (!strcmp(audio_mute_nodes[i], req->source)) {
         g_strlcpy(audio_mute_controllers[i], req->controller,
                   sizeof(audio_mute_controllers[i]));
         audio_mute_last[i] = -1;
         break;
      }
   }
   audio_source_mute_apply_one(req->source);
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_source_mute_talking_changed(const char *event, const char *value,
                                               rrconn_t *connection, void *unused) {
   (void)event; (void)value; (void)connection; (void)unused;
   audio_mute_controls_poll();
   event_emit("client.audio.route.changed", NULL, NULL);
}

/* Chat PTT is a typed Boolean graph connection. The built-in momentary
 * UI/keyboard key is chat.ptt; the room endpoint accepts it only when the
 * saved control cable exists. The server still authorizes actual TALKING. */
static volatile gint chat_ptt_link;
bool audio_chat_room_ptt_connected(void) {
   return g_atomic_int_get(&chat_ptt_link) != 0;
}
static void audio_chat_ptt_restore(void) {
   char *source = rrclient_database_setting_get("audio.chat.room.ptt.source");
   /* Existing installations retain their momentary room PTT. This
    * default is an explicit visible control cable, not an audio bypass. */
   g_atomic_int_set(&chat_ptt_link,
      !source || !strcmp(source, RR_AUDIO_CHAT_PTT_SOURCE));
   g_free(source);
}
void audio_request_chat_ptt_binding(bool connected) {
   rr_event_message_t msg = {
      .name = RRCLIENT_AUDIO_CHAT_PTT_BIND,
      .payload = &connected, .length = sizeof(connected)
   };
   event_emit_message(&msg);
}
static void audio_chat_ptt_bind_core(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if (!msg || !msg->payload || msg->length != sizeof(bool)) return;
   bool connected = *(const bool *)msg->payload;
   if (!rrclient_database_setting_set("audio.chat.room.ptt.source",
         connected ? RR_AUDIO_CHAT_PTT_SOURCE : ""))
      return;
   g_atomic_int_set(&chat_ptt_link, connected ? 1 : 0);
   if (!connected) rrclient_roomvoice_set_ptt_requested(false);
   event_emit("client.audio.route.changed", NULL, NULL);
}

/* The room-voice encoder is a graph sink, never an implicit microphone tap.
 * This atomic selector is an executable binding for chat.capture/AUDIO IN.
 * A disconnected input never initiates capture or asserts TALKING. */
static volatile gint chat_capture_input; /* 0 none, 1 = 16k mono, 2 = 48k mono */
static gpointer chat_capture_source; /* Atomically published interned ID. */
static int audio_chat_capture_mode(const char *source) {
   if (!source || !*source) return 0;
   /* Never loop received room speech or the aggregate playback bus back
    * into the same room encoder. */
   if (g_str_has_prefix(source, "roomvoice.") ||
       !strcmp(source, "local.chat.mix") || !strcmp(source, "local.mix.rx.hq"))
      return -1;
   /* The two local microphone endpoints may exist before initialization. */
   if (!strcmp(source, "local.dsp0.mic.lq")) return 1;
   if (!strcmp(source, "local.dsp0.mic.hq")) return 2;
   /* Additional graph producers are accepted only when their *real*
    * registered stream format can be consumed by the voice encoder. */
   rr_audio_engine_t *owner = audio_stream_engine(source);
   rr_pcm_stream_format_t format = {0};
   if (!owner || !rr_audio_engine_stream_format(owner, source, &format) ||
       format.channels != 1 || format.format != RR_PCM_S16LE)
      return -1;
   return format.sample_rate_hz == 16000 ? 1 :
          format.sample_rate_hz == 48000 ? 2 : -1;
}
bool audio_chat_capture_source_connected(unsigned rate) {
   /* This helper controls the *primary microphone* capture clock, not
    * all possible graph sources. Other producers publish independently. */
   const char *id = g_atomic_pointer_get(&chat_capture_source);
   const int mode = g_atomic_int_get(&chat_capture_input);
   return (rate == 16000 && mode == 1 && id && !strcmp(id, "local.dsp0.mic.lq")) ||
          (rate == 48000 && mode == 2 && id && !strcmp(id, "local.dsp0.mic.hq"));
}
void audio_request_chat_capture_source(const char *source) {
   if (audio_chat_capture_mode(source) < 0) return;
   rr_audio_chat_source_bind_t request = {0};
   if (source) g_strlcpy(request.source, source, sizeof(request.source));
   rr_event_message_t event = {.name = RRCLIENT_AUDIO_CHAT_SOURCE_BIND,
      .payload = &request, .length = sizeof(request)};
   event_emit_message(&event);
}
static void audio_chat_capture_source_bind_core(const rr_event_message_t *event,
                                                 void *unused) {
   (void)unused;
   if (!event || !event->payload || event->length != sizeof(rr_audio_chat_source_bind_t))
      return;
   const rr_audio_chat_source_bind_t *request = event->payload;
   if (!memchr(request->source, 0, sizeof(request->source))) return;
   int mode = audio_chat_capture_mode(request->source);
   if (mode < 0) return;
   /* The saved source ID and executable permission change together on core. */
   if (!rrclient_database_setting_set("audio.chat.capture.source", request->source))
      return;
   g_atomic_pointer_set(&chat_capture_source,
                        request->source[0] ? (gpointer)g_intern_string(request->source) : NULL);
   g_atomic_int_set(&chat_capture_input, mode);
   if (audio_enabled) audio_primary_capture_reconcile();
   rrclient_roomvoice_capture_routing_changed();
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_chat_capture_restore(void) {
   char *source = rrclient_database_setting_get("audio.chat.capture.source");
   int mode = audio_chat_capture_mode(source);
   g_atomic_pointer_set(&chat_capture_source,
                        mode > 0 && source ? (gpointer)g_intern_string(source) : NULL);
   g_atomic_int_set(&chat_capture_input, mode > 0 ? mode : 0);
   g_free(source);
}
/* The private-call transport is a 16 kHz mono PCM sink. Its source is
 * selected by a visible graph cable, never an implicit microphone tap.
 * Interned IDs remain valid across real-time callbacks; no audio-thread lock
 * or per-buffer allocation is needed to read the selected source. */
static gpointer mic_call_capture_source;
static volatile gint mic_call_capture_input; /* Require local mic only if selected. */
static void audio_mic_call_select_source(const char *source) {
   const char *selected = source && *source ? g_intern_string(source) : NULL;
   g_atomic_pointer_set(&mic_call_capture_source, (gpointer)selected);
   g_atomic_int_set(&mic_call_capture_input,
                    selected && !strcmp(selected, "local.dsp0.mic.lq"));
}
void audio_request_mic_call_capture_source(const char *source) {
   if (source && strlen(source) >= sizeof(((rr_audio_chat_source_bind_t *)0)->source))
      return;
   rr_audio_chat_source_bind_t request = {0};
   if (source) g_strlcpy(request.source, source, sizeof(request.source));
   rr_event_message_t msg = {
      .name = RRCLIENT_AUDIO_MIC_CALL_SOURCE_BIND,
      .payload = &request, .length = sizeof(request)
   };
   event_emit_message(&msg);
}
static void audio_mic_call_capture_source_bind_core(const rr_event_message_t *msg, void *user) {
   (void)user;
   if (!msg || !msg->payload || msg->length != sizeof(rr_audio_chat_source_bind_t)) return;
   const rr_audio_chat_source_bind_t *request = msg->payload;
   if (!memchr(request->source, 0, sizeof(request->source))) return;
   if (!rrclient_database_setting_set("audio.mic.calls.source", request->source)) return;
   audio_mic_call_select_source(request->source);
   if (audio_enabled) audio_primary_capture_reconcile();
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_mic_call_capture_restore(void) {
   char *source = rrclient_database_setting_get("audio.mic.calls.source");
   audio_mic_call_select_source(source);
   g_free(source);
}
unsigned audio_hq_rate_hz(void) {
   return hq_engine ? rr_audio_engine_sample_rate(hq_engine) : 0;
}
/* Room TX uses the actual configured native capture/TX mixer clock.
 * Codec PCM rates are independent and handled at the encoder boundary. */
unsigned audio_tx_hq_rate_hz(void) {
   return tx_hq_rate == 44100 || tx_hq_rate == 48000 ?
          tx_hq_rate : audio_hq_capture_rate();
}
/* SDR slots are identified by their graph block IDs, never by
 * separate source-to-mixer route preferences. */
bool audio_local_sdr_source_id(const char *id) {
   if (!id || !g_str_has_prefix(id, "local.sdr.")) {
      return false;
   }
   const char *name = id + 10;
   return *name && strlen(name) < 32 &&
          strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == strlen(name);
}
/* Generic native IQ stream graph. Its typed patch model persists separately
 * from PCM speaker routes: I/Q never aliases L/R audio or a 16 kHz bus.
 * All mutations and execution run on the core domain. */
#define RR_IQ_WIRE_MAX 64u
typedef struct {
   char source[64], destination[64];
   uint32_t output, input;
} rr_iq_patch_t;
static char iq_kinds[RRCLIENT_IQ_BLOCK_MAX + 1]; /* S=split, C=combine */
static rr_iq_patch_t iq_wires[RR_IQ_WIRE_MAX];
static unsigned iq_wire_count;
static rr_audio_graph_t *iq_execution_graph;
typedef struct {
   bool present[2];
   rr_iq_real_frame_t parts[2];
   float samples[2][RRP_BRIDGE_IQ_SAMPLES];
} rr_iq_combiner_t;
static rr_iq_combiner_t iq_combiners[RRCLIENT_IQ_BLOCK_MAX + 1];

static bool audio_iq_block_id(const char *id, unsigned *slot, char *kind) {
   unsigned n = 0; char extra = 0;
   if (!id || !slot || !kind) return false;
   if (sscanf(id,"local.iq.split.%u%c",&n,&extra)==1)
      *kind = 'S';
   else if (sscanf(id,"local.iq.combine.%u%c",&n,&extra)==1)
      *kind = 'C';
   else return false;
   *slot = n;
   return n >= 1 && n <= RRCLIENT_IQ_BLOCK_MAX && iq_kinds[n]==*kind;
}
static void audio_iq_id(char *id, size_t size, unsigned slot, char kind) {
   g_snprintf(id,size,"local.iq.%s.%u",kind=='S'?"split":"combine",slot);
}
static uint32_t audio_iq_port(const char *id, unsigned socket, bool output) {
   unsigned slot=0;char kind=0;
   if(id && g_str_has_prefix(id,"tci.vrig")) {
      char exact[64],extra=0;
      unsigned n=0;
      if(sscanf(id,"tci.vrig%u.iq%c",&n,&extra)==1 &&
         n<RR_SERCOM_VRIG_MAX) {
         g_snprintf(exact,sizeof(exact),"tci.vrig%u.iq",n);
         if(!strcmp(exact,id))
            return output && socket==RR_TCI_IQ ? RR_SIGNAL_IQ : 0;
      }
   }
   if (audio_local_sdr_source_id(id) && id[10]>='A' &&
       id[10]<='Z' && !id[11])
      return output && socket==RRCLIENT_IQ_SOURCE_SOCKET ? RR_SIGNAL_IQ : 0;
   if (!audio_iq_block_id(id,&slot,&kind)) return 0;
   if (kind=='S')
      return output ? (socket==2 || socket==3 ? RR_SIGNAL_REAL : 0) :
                      (socket==1 ? RR_SIGNAL_IQ : 0);
   return output ? (socket==3 ? RR_SIGNAL_IQ : 0) :
                   (socket==1 || socket==2 ? RR_SIGNAL_REAL : 0);
}
static void audio_iq_publish_blocks(rr_audio_graph_t *graph) {
   for (unsigned slot=1; slot<=RRCLIENT_IQ_BLOCK_MAX; slot++) {
      char kind=iq_kinds[slot], id[64];
      if (kind!='S' && kind!='C') continue;
      audio_iq_id(id,sizeof(id),slot,kind);
      if (!rr_audio_graph_add_node(graph,id,RR_AG_PROCESSOR)) continue;
      rr_audio_graph_set_health(graph,id,RR_AG_HEALTHY);
      if (kind=='S') {
         rr_audio_graph_port_register_named(graph,id,1,RR_SIGNAL_IQ,FALSE,0,FALSE,"IQ IN");
         rr_audio_graph_port_register_named(graph,id,2,RR_SIGNAL_REAL,TRUE,0,FALSE,"I OUT");
         rr_audio_graph_port_register_named(graph,id,3,RR_SIGNAL_REAL,TRUE,0,FALSE,"Q OUT");
      } else {
         rr_audio_graph_port_register_named(graph,id,1,RR_SIGNAL_REAL,FALSE,0,FALSE,"I IN");
         rr_audio_graph_port_register_named(graph,id,2,RR_SIGNAL_REAL,FALSE,0,FALSE,"Q IN");
         rr_audio_graph_port_register_named(graph,id,3,RR_SIGNAL_IQ,TRUE,0,FALSE,"IQ OUT");
      }
   }
}
static void audio_iq_publish_wires(rr_audio_graph_t *graph) {
   for (unsigned n=0; n<iq_wire_count; n++) {
      rr_iq_patch_t *w=&iq_wires[n];
      rr_audio_graph_port_connect(graph,w->source,w->output,
                                   w->destination,w->input,NULL);
   }
}
static void audio_iq_rebuild(void) {
   rr_audio_graph_free(iq_execution_graph);
   iq_execution_graph=rr_audio_graph_new();
   if (!iq_execution_graph) return;
   /* Standalone receiver slots are stable across reconnect/provider changes.
    * A stale producer simply emits no buffers. */
   for (char vfo='A';vfo<='Z';vfo++) {
      char id[32];g_snprintf(id,sizeof(id),"local.sdr.%c",vfo);
      rr_audio_graph_add_node(iq_execution_graph,id,RR_AG_SOURCE);
      rr_audio_graph_port_register_named(iq_execution_graph,id,
         RRCLIENT_IQ_SOURCE_SOCKET,RR_SIGNAL_IQ,TRUE,0,FALSE,"IQ OUT");
   }
   /* TCI source identity belongs to a VRig, never to the focused CAT
    * connection. Register even when dormant so saved IQ cables survive
    * disconnect and temporary removal of the virtual-rig instance. */
   for(unsigned slot=0;slot<RR_SERCOM_VRIG_MAX;slot++) {
      char id[64];
      g_snprintf(id,sizeof(id),"tci.vrig%u.iq",slot);
      rr_audio_graph_add_node(iq_execution_graph,id,RR_AG_SOURCE);
      rr_audio_graph_port_register_named(iq_execution_graph,id,
         RR_TCI_IQ,RR_SIGNAL_IQ,TRUE,0,FALSE,"IQ OUT");
   }
   audio_iq_publish_blocks(iq_execution_graph);
   audio_iq_publish_wires(iq_execution_graph);
   memset(iq_combiners,0,sizeof(iq_combiners));
}
static void audio_iq_wire_save(unsigned n) {
   char key[64],value[256]={0};
   g_snprintf(key,sizeof(key),"audio.iq.wire.%u",n);
   if (n<iq_wire_count) {
      const rr_iq_patch_t *w=&iq_wires[n];
      g_snprintf(value,sizeof(value),"%s,%u,%s,%u",
                 w->source,w->output,w->destination,w->input);
   }
   rrclient_database_setting_set(key,value);
}
static void audio_iq_restore(void) {
   memset(iq_kinds,0,sizeof(iq_kinds));
   iq_wire_count=0;
   for (unsigned n=1;n<=RRCLIENT_IQ_BLOCK_MAX;n++) {
      char key[64];g_snprintf(key,sizeof(key),"audio.iq.block.%u",n);
      char *value=rrclient_database_setting_get(key);
      if (value && (!strcmp(value,"S") || !strcmp(value,"C")))
         iq_kinds[n]=*value;
      g_free(value);
   }
   for (unsigned n=0;n<RR_IQ_WIRE_MAX;n++) {
      char key[64];g_snprintf(key,sizeof(key),"audio.iq.wire.%u",n);
      char *value=rrclient_database_setting_get(key);
      rr_iq_patch_t wire={0};char extra=0;
      if (value && sscanf(value,"%63[^,],%u,%63[^,],%u%c",
                          wire.source,&wire.output,wire.destination,
                          &wire.input,&extra)==4 &&
          audio_iq_port(wire.source,wire.output,true) &&
          audio_iq_port(wire.source,wire.output,true)==
             audio_iq_port(wire.destination,wire.input,false) &&
          iq_wire_count<RR_IQ_WIRE_MAX)
         iq_wires[iq_wire_count++]=wire;
      g_free(value);
   }
   audio_iq_rebuild();
}
bool audio_request_iq_block(const rr_audio_iq_request_t *request) {
   if (!request || !strchr("ADCX",request->action) ||
       !memchr(request->source,0,sizeof(request->source)) ||
       !memchr(request->destination,0,sizeof(request->destination)))
      return false;
   rr_event_message_t message={
      .name=RRCLIENT_AUDIO_IQ_REQUEST,.payload=request,.length=sizeof(*request)
   };
   event_emit_message(&message);
   return true;
}
static void audio_iq_request_core(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload ||
       message->length!=sizeof(rr_audio_iq_request_t)) return;
   const rr_audio_iq_request_t *r=message->payload;
   bool changed=false;
   if (r->action=='A' && (r->kind=='S' || r->kind=='C') &&
       r->slot>=1 && r->slot<=RRCLIENT_IQ_BLOCK_MAX && !iq_kinds[r->slot]) {
      char key[64],value[2]={r->kind,0};
      g_snprintf(key,sizeof(key),"audio.iq.block.%u",r->slot);
      if (rrclient_database_setting_set(key,value)) {
         iq_kinds[r->slot]=r->kind;
         changed=true;
      }
   } else if (r->action=='D' && r->slot>=1 &&
              r->slot<=RRCLIENT_IQ_BLOCK_MAX && iq_kinds[r->slot]) {
      char id[64],key[64];
      audio_iq_id(id,sizeof(id),r->slot,iq_kinds[r->slot]);
      g_snprintf(key,sizeof(key),"audio.iq.block.%u",r->slot);
      if (rrclient_database_setting_set(key,"")) {
         iq_kinds[r->slot]=0;
         for (unsigned n=0;n<iq_wire_count;) {
            if (!strcmp(iq_wires[n].source,id) ||
                !strcmp(iq_wires[n].destination,id)) {
               memmove(&iq_wires[n],&iq_wires[n+1],
                       (iq_wire_count-n-1)*sizeof(iq_wires[0]));
               iq_wire_count--;
            } else n++;
         }
         for (unsigned n=0;n<RR_IQ_WIRE_MAX;n++) audio_iq_wire_save(n);
         changed=true;
      }
   } else if ((r->action=='C' || r->action=='X') &&
              *r->source && *r->destination) {
      uint32_t signal=audio_iq_port(r->source,r->source_socket,true);
      if (!signal || signal!=audio_iq_port(r->destination,r->destination_socket,false) ||
          !strcmp(r->source,r->destination)) return;
      for (unsigned n=0;n<iq_wire_count;n++) {
         rr_iq_patch_t *w=&iq_wires[n];
         if (r->action=='X' && !strcmp(w->source,r->source) &&
             w->output==r->source_socket &&
             !strcmp(w->destination,r->destination) &&
             w->input==r->destination_socket) {
            memmove(w,w+1,(iq_wire_count-n-1)*sizeof(*w));
            iq_wire_count--;
            for (unsigned j=0;j<RR_IQ_WIRE_MAX;j++) audio_iq_wire_save(j);
            changed=true;
            break;
         }
         if (r->action=='C' && !strcmp(w->destination,r->destination) &&
             w->input==r->destination_socket) {
            if (!strcmp(w->source,r->source) && w->output==r->source_socket)
               return; /* Already connected. */
            Log(LOG_WARN,"audio.iq","IQ input already connected: %s:%u",
                r->destination,r->destination_socket);
            return;
         }
      }
      if (r->action=='C' && iq_wire_count<RR_IQ_WIRE_MAX) {
         rr_iq_patch_t *w=&iq_wires[iq_wire_count];
         g_strlcpy(w->source,r->source,sizeof(w->source));
         g_strlcpy(w->destination,r->destination,sizeof(w->destination));
         w->output=r->source_socket;
         w->input=r->destination_socket;
         audio_iq_wire_save(iq_wire_count++);
         changed=true;
      }
   }
   if (changed) {
      audio_iq_rebuild();
      event_emit("client.audio.route.changed",NULL,NULL);
   }
}
/* Per-frame synchronous graph execution; no sample clock conversion. */
typedef struct {rr_audio_graph_t *graph;unsigned depth;} rr_iq_exec_ctx_t;
static gboolean audio_iq_dispatch(const char *destination, guint32 socket,
                                  guint32 type, const void *payload,
                                  gsize bytes, void *user) {
   rr_iq_exec_ctx_t *ctx=user;
   unsigned slot=0;char kind=0;
   if (!ctx || ctx->depth>=12 ||
       !audio_iq_block_id(destination,&slot,&kind)) return FALSE;
   if (kind=='S' && socket==1 && type==RR_SIGNAL_IQ &&
       bytes==sizeof(rr_iq_buffer_t)) {
      const rr_iq_buffer_t *input=payload;
      float re[RRP_BRIDGE_IQ_SAMPLES],im[RRP_BRIDGE_IQ_SAMPLES];
      rr_iq_real_frame_t i={0},q={0};
      if (rr_iq_split(input,re,im,RRP_BRIDGE_IQ_SAMPLES,&i,&q)) {
         ctx->depth++;
         rr_audio_graph_port_emit(ctx->graph,destination,2,RR_SIGNAL_REAL,
                                  &i,sizeof(i),audio_iq_dispatch,ctx);
         rr_audio_graph_port_emit(ctx->graph,destination,3,RR_SIGNAL_REAL,
                                  &q,sizeof(q),audio_iq_dispatch,ctx);
         ctx->depth--;
         return TRUE;
      }
   } else if (kind=='C' && (socket==1 || socket==2) &&
              type==RR_SIGNAL_REAL && bytes==sizeof(rr_iq_real_frame_t)) {
      const rr_iq_real_frame_t *part=payload;
      rr_iq_combiner_t *comb=&iq_combiners[slot];
      const unsigned ch=socket-1;
      if (!part->frames || part->frames>RRP_BRIDGE_IQ_SAMPLES) return FALSE;
      memcpy(comb->samples[ch],part->samples,part->frames*sizeof(float));
      comb->parts[ch]=*part;
      comb->parts[ch].samples=comb->samples[ch];
      comb->present[ch]=true;
      if (comb->present[0] && comb->present[1]) {
         int16_t packed[2*RRP_BRIDGE_IQ_SAMPLES];
         rr_iq_buffer_t output={0};
         size_t frames=rr_iq_combine(&comb->parts[0],&comb->parts[1],
                                    packed,RRP_BRIDGE_IQ_SAMPLES,&output);
         if (frames) {
            comb->present[0]=comb->present[1]=false;
            ctx->depth++;
            rr_audio_graph_port_emit(ctx->graph,destination,3,RR_SIGNAL_IQ,
                                     &output,sizeof(output),audio_iq_dispatch,ctx);
            ctx->depth--;
            return TRUE;
         }
      }
   }
   return FALSE;
}
void audio_iq_receive(const char *source, const struct rrp_bridge_iq_frame *frame) {
   if (!source || !frame || !iq_execution_graph ||
       !audio_local_sdr_source_id(source) || !frame->count ||
       frame->count>RRP_BRIDGE_IQ_SAMPLES) return;
   rr_iq_buffer_t iq={
      .samples=frame->samples,.frames=frame->count,
      .first_sample=(uint64_t)frame->sequence*RRP_BRIDGE_IQ_SAMPLES,
      .stream={.sample_rate_hz=frame->rate,.center_hz=frame->center_hz,
               .bandwidth_hz=frame->rate,
               .format=(rr_iq_format_t)frame->format,.channels=1}
   };
   if (!rr_iq_stream_valid(&iq.stream)) return;
   rr_iq_exec_ctx_t ctx={.graph=iq_execution_graph};
   rr_audio_graph_port_emit(ctx.graph,source,RRCLIENT_IQ_SOURCE_SOCKET,
                            RR_SIGNAL_IQ,&iq,sizeof(iq),audio_iq_dispatch,&ctx);
}

/* Invoked only on the client core context. TCI transport callbacks run
 * elsewhere and deliver owned, bounded packets through that context.
 * Native IQ never passes through the microphone/16k PCM engine. */
/* A TCI RX stream is an ordinary graph PCM producer. No client listening
 * route, soundcard, modem or encoder is silently connected. Format changes
 * are prepared by the shared engine on this core context, not the socket
 * callback. Stereo channels remain independent at L/R pins. */
void audio_tci_pcm_receive(unsigned slot,unsigned receiver,
                           const uint8_t *packet,size_t length) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) || !packet)return;
   rr_tci_stream_t stream={0};
   if(!rr_tci_stream_parse(packet,length,&stream) ||
      stream.type!=RR_TCI_RX_AUDIO_STREAM ||
      stream.receiver!=receiver || !stream.payload_samples ||
      (stream.channels!=1u && stream.channels!=2u) ||
      stream.sample_rate>192000u)return;
   const size_t frames=stream.payload_samples/stream.channels;
   if(!frames)return;
   float *samples=g_new(float,stream.payload_samples);
   if(!samples)return;
   if(rr_tci_samples_to_float(&stream,samples,stream.payload_samples)!=
      stream.payload_samples) {
      g_free(samples);
      return;
   }
   char source[64];
   g_snprintf(source,sizeof(source),"tci.vrig%u.rx",slot);
   const rr_pcm_stream_format_t format={
      .sample_rate_hz=stream.sample_rate,.channels=stream.channels,
      .format=RR_PCM_F32LE
   };
   rr_pcm_stream_format_t previous={0};
   rr_audio_engine_t *engine=audio_stream_engine(source);
   if((!engine || !rr_audio_engine_stream_format(engine,source,&previous) ||
       previous.sample_rate_hz!=format.sample_rate_hz ||
       previous.channels!=format.channels ||
       previous.format!=format.format) &&
      !audio_local_rx_start_format(source,&format)) {
      g_free(samples);
      return;
   }
   (void)audio_local_rx_push_pcm(source,samples,frames);
   g_free(samples);
}
void audio_tci_iq_receive(unsigned slot,unsigned receiver,unsigned epoch,
                          uint64_t center_hz,bool gap,
                          const uint8_t *packet,size_t length) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) ||
      !packet || !iq_execution_graph)return;
   rr_tci_stream_t stream={0};
   if(!rr_tci_stream_parse(packet,length,&stream) ||
      stream.type!=RR_TCI_IQ_STREAM || stream.receiver!=receiver ||
      stream.channels!=2u || !stream.payload_samples)return;
   static unsigned last_epoch[RR_SERCOM_VRIG_MAX];
   static uint64_t sequence[RR_SERCOM_VRIG_MAX];
   if(last_epoch[slot]!=epoch) {
      sequence[slot]=0;
      last_epoch[slot]=epoch;
      gap=true;
   }
   float *samples=g_new(float,stream.payload_samples);
   if(!samples)return;
   rr_iq_buffer_t frame={0};
   const size_t count=rr_tci_iq_to_graph(&stream,center_hz,sequence[slot],
      samples,stream.payload_samples/2u,&frame);
   if(count) {
      char source[64];
      g_snprintf(source,sizeof(source),"tci.vrig%u.iq",slot);
      rr_iq_exec_ctx_t ctx={.graph=iq_execution_graph};
      for(size_t offset=0;offset<count;offset+=RRP_BRIDGE_IQ_SAMPLES) {
         rr_iq_buffer_t chunk=frame;
         chunk.samples=samples+offset*2u;
         chunk.frames=MIN((size_t)RRP_BRIDGE_IQ_SAMPLES,count-offset);
         chunk.first_sample=sequence[slot]+offset;
         chunk.discontinuity=gap && !offset;
         (void)rr_audio_graph_port_emit(ctx.graph,source,RR_TCI_IQ,
                   RR_SIGNAL_IQ,&chunk,sizeof(chunk),audio_iq_dispatch,&ctx);
      }
      sequence[slot]+=count; /* IQ frames are not PCM telemetry. */
   }
   g_free(samples);
}

/* Defined with the graph topology reader below; this executes only
 * subscriptions derived from persisted PCM wires. */
static char audio_graph_monitor_route(const char *source, unsigned rate);
static bool audio_local_rx_start_format_locked(const char *id, const rr_pcm_stream_format_t *format) {
   /* 16 kHz and lower sources share one narrowband mixer; wider sources feed the HQ bus directly, retaining their original bandwidth. */
   if (!id || !format || !rr_pcm_stream_format_valid(format)) {
      return false;
   }
   rr_audio_utility_rate_plan_t *rate_plan =
      rr_audio_utility_rate_plan_prepare(id, format);
   if (!rate_plan) return false;
   /* Voice tracks are decoded into their own 48 kHz mixer; nothing may
    * inject individual speakers directly into radio RX or the HQ sink. */
   rr_audio_engine_t *target = g_str_has_prefix(id, "roomvoice.") ? chat_engine :
      format->sample_rate_hz <= 16000 ? rx_engine : hq_engine;
   rr_audio_engine_t *existing = audio_stream_engine(id);

   if (!target) goto failed;
   if (existing && existing != target) {
      /* Source-clock and mixer-bus changes share one publication boundary.
       * If FIR preparation or validation fails, neither engine changes. */
      const char *ids[] = {id};
      if (!rr_audio_engine_migrate_streams_formats(existing, target, ids, format, 1))
         goto failed;
      existing = target;
      /* The correct SDR mixer link is derived from the graph wires
       * after migration, below. No old LQ subscription is inherited. */
   }
   rr_pcm_stream_format_t previous = {0};
   const bool previously_registered = existing &&
      rr_audio_engine_stream_format(existing, id, &previous);
   const bool same_format = previously_registered &&
      previous.sample_rate_hz == format->sample_rate_hz &&
      previous.channels == format->channels &&
      previous.format == format->format;
   if (!same_format &&
       !(previously_registered ?
         rr_audio_engine_replace_stream_format(target, id, format) :
         rr_audio_engine_add_stream_format(target, id, format)))
      goto failed;
   /* Only the explicit room RX boundary gets adaptive buffering. Never
    * compound it across the downstream graph or TX chain. */
   if (g_str_has_prefix(id, "room.audio.") && g_str_has_suffix(id, ".rx") &&
       !g_str_has_prefix(id, "room.audio.v")) {
      /* RX packet-arrival gaps have reached ~190ms with healthy codec
       * sequence counters. The old 200ms ceiling could not recover once
       * jitter reached that limit. Allow an adaptive 300ms target only on
       * explicitly wired room RX streams; start at 80ms as before. */
      (void)rr_audio_engine_jitter_policy(target, id, 2, 4, 15);
   }
   if (!existing && g_str_has_prefix(id, "roomvoice.")) {
      /* Each active speaker is a graph-visible source connected to local.chat.mix.
       * Its own L/R route can still be changed independently. */
      if (!chat_pcm_streams)
         chat_pcm_streams = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      g_hash_table_add(chat_pcm_streams, g_strdup(id));
      rr_audio_engine_route(target, id, 'S');
   } else if (!existing && !audio_local_sdr_source_id(id)) {
      rr_audio_engine_route(target, id, 'M');
   }
   if (!previously_registered)
      audio_input_gain_load(target, id);
   if (audio_local_sdr_source_id(id)) {
      /* The SDR's PCM output is always published. Its optional speaker
       * mixer subscription is restored from actual persisted graph wires,
       * not from a separate listening-route setting or GTK opening. */
      const char route=audio_graph_monitor_route(id,format->sample_rate_hz);
      if (!rr_audio_engine_route(target,id,route)) goto failed;
   }
   audio_source_mute_apply_one(id);
   /* Stage inline FX rate boundaries before this stream publishes its
    * first PCM. Never allocate FIR history from an audio callback. */
   rr_audio_utility_rate_plan_commit(rate_plan);
   rr_audio_utility_rate_plan_free(rate_plan);
   /* A source that changes clock (e.g. SDR mode/bandwidth) invalidates
    * only consumers with incompatible PCM links. Auto-clock processors
    * retune via a core-thread request; other destinations remain live. */
   rr_audio_utility_source_format_changed(id,format);
   return true;
failed:
   rr_audio_utility_rate_plan_free(rate_plan);
   return false;
}

/* Replace a group of mono source clocks as one engine transaction.
 * Multi-outlet patchbay blocks must never expose mixed old/new rates when
 * one outlet refuses migration. Caller has quiesced its PCM producer and
 * holds the source epoch through module publication. */
bool audio_local_rx_reclock_group(const char *const *ids, unsigned count,
                                  unsigned rate) {
   if (!ids || !count || count > RR_AUDIO_SWITCH_OUTPUT_MAX + 1 ||
       (rate != 16000 && rate != 44100 && rate != 48000))
      return false;
   rr_pcm_stream_format_t formats[RR_AUDIO_SWITCH_OUTPUT_MAX + 1] = {{0}};
   rr_audio_utility_rate_plan_t *plans[RR_AUDIO_SWITCH_OUTPUT_MAX + 1] = {0};
   bool ok = false;
   g_rec_mutex_lock(&rx_source_epoch_lock);
   rr_audio_engine_t *source = audio_stream_engine(ids[0]);
   rr_audio_engine_t *target = rate == 16000 ? rx_engine : hq_engine;
   if (!source || !target) goto done;
   for (unsigned i = 0; i < count; i++) {
      if (!ids[i] || !*ids[i] || audio_stream_engine(ids[i]) != source)
         goto done;
      for (unsigned j = 0; j < i; j++) {
         if (!strcmp(ids[i], ids[j]))
            goto done;
      }
      formats[i] = (rr_pcm_stream_format_t){rate,1,RR_PCM_S16LE};
      plans[i] = rr_audio_utility_rate_plan_prepare(ids[i], &formats[i]);
      if (!plans[i]) goto done;
   }
   ok = rr_audio_engine_migrate_streams_formats(source, target, ids,
                                                formats, count);
   if (ok) {
      for (unsigned i = 0; i < count; i++)
         rr_audio_utility_rate_plan_commit(plans[i]);
   }
done:
   for (unsigned i = 0; i < count; i++)
      rr_audio_utility_rate_plan_free(plans[i]);
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   /* The producer owns notification after it has published the replacement
    * module/engine and released its graph barrier. Notifying here could
    * synchronously reenter an Auto consumer while the caller holds pb_mutex. */
   return ok;
}
void audio_pcm_source_epoch_begin(void) {
   g_rec_mutex_lock(&rx_source_epoch_lock);
}
void audio_pcm_source_epoch_end(void) {
   g_rec_mutex_unlock(&rx_source_epoch_lock);
}
bool audio_local_rx_start_format(const char *id, const rr_pcm_stream_format_t *format) {
   const bool chat = id && g_str_has_prefix(id, "roomvoice.");
   g_rec_mutex_lock(&rx_source_epoch_lock);
   const bool existed = chat && chat_pcm_streams && g_hash_table_contains(chat_pcm_streams, id);
   const bool ok = audio_local_rx_start_format_locked(id, format);
   if (ok) {
      rr_audio_graph_pcm_account(id, TRUE, 0);
   }
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   if (ok && id && !chat) {
      /* A saved source may come online after initial settings restore.
       * Rebind only that exact stream, once its format is registered. */
      char *saved = rrclient_database_setting_get("audio.chat.capture.source");
      if (saved && !strcmp(saved, id) &&
          g_atomic_pointer_get(&chat_capture_source) != g_intern_string(id)) {
         audio_chat_capture_restore();
         event_emit("client.audio.route.changed", NULL, NULL);
      }
      g_free(saved);
   }
   if (ok && chat && !existed)
      event_emit("client.audio.route.changed", NULL, NULL);
   return ok;
}

/* Board channels are mono streams, L keeps the legacy ID, R has a suffix.
 * HQ uses a distinct internal stream ID so RX source format lookup remains
 * stable even when the same output fans out to three buses. */
static bool soundboard_port(const char *id, unsigned *slot, unsigned *port) {
   unsigned n = 0;
   char side = 0, tail = 0;
   if (!id) {
      return false;
   }
   int fields = sscanf(id, "soundboard.%u.%c%c", &n, &side, &tail);
   char expected[64];
   if (fields == 1) {
      g_snprintf(expected, sizeof(expected), "soundboard.%u", n);
   } else if (fields == 2 && side == 'R') {
      g_snprintf(expected, sizeof(expected), "soundboard.%u.R", n);
   } else {
      return false;
   }
   if (n < 1 || n > RR_SOUNDBOARD_MAX || strcmp(id, expected)) {
      return false;
   }
   if (slot) {
      *slot = n;
   }
   if (port) {
      *port = fields == 2;
   }
   return true;
}
/* Script outputs behave like ordinary muted PCM producers. A source is
 * inert until a user connects at least one mixer destination in the graph.
 * Its independent RX/HQ/TX masks support true fanout and survive reloads. */
typedef struct {
   char id[RR_SCRIPT_AUDIO_PORT_ID];
   unsigned rate;
   unsigned masks[3];
} rr_script_pcm_source_t;
static GHashTable *script_pcm_sources;
static rr_script_pcm_source_t *script_pcm_find(const char *id) {
   return script_pcm_sources && id ? g_hash_table_lookup(script_pcm_sources, id) : NULL;
}
static rr_audio_engine_t *script_pcm_engine(unsigned bus) {
   return bus == 0 ? rx_engine : bus == 1 ? hq_engine : bus == 2 ? tx_engine : NULL;
}
static const char *script_pcm_bus(unsigned bus) {
   return bus == 0 ? "local.mix.rx.lq" : bus == 1 ? "local.mix.rx.hq" : "local.mix.tx.lq";
}
static unsigned script_pcm_load_mask(const char *id, unsigned bus) {
   char *key = g_strdup_printf("audio.script.%s.%s", id, script_pcm_bus(bus));
   char *saved = rrclient_database_setting_get(key);
   unsigned mask = saved ? (unsigned)atoi(saved) : 0;
   g_free(key);
   g_free(saved);
   return mask <= 3 ? mask : 0;
}
static bool script_pcm_apply(rr_script_pcm_source_t *source, unsigned bus, unsigned mask) {
   rr_audio_engine_t *engine = script_pcm_engine(bus);
   if (!engine || !source || bus >= 3 || mask > 3) {
      return false;
   }
   rr_pcm_stream_format_t fmt = {source->rate, 1, RR_PCM_S16LE};
   if (!rr_audio_engine_add_stream_format(engine, source->id, &fmt)) {
      return false;
   }
   char route = mask == 3 ? 'S' : mask == 1 ? 'L' : mask == 2 ? 'R' : 'M';
   if (!rr_audio_engine_route(engine, source->id, route)) {
      return false;
   }
   source->masks[bus] = mask;
   return true;
}
static void script_pcm_register(const rrscript_audio_port_message_t *port) {
   if (!port || port->direction != 'O' || !g_str_has_prefix(port->id, "rrs.") || !memchr(port->id, 0, sizeof(port->id)) ||
       (port->rate != 16000 && port->rate != 44100 && port->rate != 48000)) {
      return;
   }
   if (!script_pcm_sources) {
      script_pcm_sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   }
   rr_script_pcm_source_t *source = script_pcm_find(port->id);
   if (source) {
      if (source->rate != port->rate) {
         return;
      }
   } else {
      source = g_new0(rr_script_pcm_source_t, 1);
      g_strlcpy(source->id, port->id, sizeof(source->id));
      source->rate = port->rate;
      g_hash_table_insert(script_pcm_sources, g_strdup(source->id), source);
   }
   for (unsigned bus = 0; bus < 3; bus++) {
      unsigned mask = script_pcm_load_mask(source->id, bus);
      script_pcm_apply(source, bus, mask);
   }
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void script_pcm_unregister(const char *id) {
   rr_script_pcm_source_t *source = script_pcm_find(id);
   if (!source) {
      return;
   }
   for (unsigned bus = 0; bus < 3; bus++) {
      rr_audio_engine_t *engine = script_pcm_engine(bus);
      if (engine) {
         rr_audio_engine_remove_stream(engine, id);
      }
   }
   g_hash_table_remove(script_pcm_sources, id);
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void script_pcm_port_event(const rr_event_message_t *message, void *user) {
   (void)user;
   if (!message || !message->payload || message->length != sizeof(rrscript_audio_port_message_t)) {
      return;
   }
   const rrscript_audio_port_message_t *port = message->payload;
   if (port->action == 'A') {
      script_pcm_register(port);
   } else if (port->action == 'D') {
      script_pcm_unregister(port->id);
   }
}
/* Common source-native PCM publisher: consumer selection comes from saved
 * graph subscriptions, never from the producer callback. */
static void audio_voice_tx_capture_publish(const char *id, const void *pcm,
                                           size_t frames,
                                           const rr_pcm_stream_format_t *format);
static void audio_pcm_publish_subscribers(const char *id, const void *pcm,
                                          size_t frames, const rr_pcm_stream_format_t *format);
#include "audio.logic-gates.inc"
static void script_pcm_sample_event(const rr_event_message_t *message, void *user) {
   (void)user;
   if (!message || !message->payload || message->length != sizeof(rrscript_audio_pcm_message_t)) {
      return;
   }
   const rrscript_audio_pcm_message_t *packet = message->payload;
   rr_script_pcm_source_t *source = script_pcm_find(packet->id);
   if (!source || source->rate != packet->rate || !packet->frames || packet->frames > RR_SCRIPT_AUDIO_MAX_FRAMES || packet->frames != packet->rate / 50) {
      return;
   }
   /* Mixers perform their own format conversion at the producer boundary.
    * A muted source can still be tapped by explicitly connected DSP blocks.
    * No callback or file I/O runs on any mixer thread. */
   for (unsigned bus = 0; bus < 3; bus++) {
      rr_audio_engine_t *engine = script_pcm_engine(bus);
      if (engine) {
         rr_audio_engine_push_pcm(engine, packet->id, packet->samples, packet->frames);
      }
   }
   const rr_pcm_stream_format_t format = {packet->rate, 1, RR_PCM_S16LE};
   audio_pcm_publish_subscribers(packet->id, packet->samples, packet->frames, &format);
}
typedef struct {
   char id[RR_SCRIPT_AUDIO_PORT_ID];
   unsigned bus, mask;
} rr_script_pcm_route_t;
#define RR_SCRIPT_AUDIO_ROUTE_EVENT "client.audio.script.route"
void audio_request_script_route(const char *id, unsigned bus, unsigned mask) {
   if (!id || strlen(id) >= RR_SCRIPT_AUDIO_PORT_ID || !g_str_has_prefix(id, "rrs.") || bus > 2 || mask > 3) {
      return;
   }
   rr_script_pcm_route_t req = {.bus = bus, .mask = mask};
   g_strlcpy(req.id, id, sizeof(req.id));
   rr_event_message_t event = {.name = RR_SCRIPT_AUDIO_ROUTE_EVENT, .payload = &req, .length = sizeof(req)};
   event_emit_message(&event);
}
static void script_pcm_route_event(const rr_event_message_t *message, void *user) {
   (void)user;
   if (!message || !message->payload || message->length != sizeof(rr_script_pcm_route_t)) {
      return;
   }
   const rr_script_pcm_route_t *req = message->payload;
   if (!memchr(req->id, 0, sizeof(req->id)) || req->bus > 2 || req->mask > 3) {
      return;
   }
   rr_script_pcm_source_t *source = script_pcm_find(req->id);
   if (!source || !script_pcm_apply(source, req->bus, req->mask)) {
      return;
   }
   char *key = g_strdup_printf("audio.script.%s.%s", req->id, script_pcm_bus(req->bus));
   char val[4];
   g_snprintf(val, sizeof(val), "%u", req->mask);
   rrclient_database_setting_set(key, val);
   g_free(key);
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void script_pcm_restore(const rrscript_audio_port_message_t *port, void *user) {
   (void)user;
   script_pcm_register(port);
}
bool audio_soundboard_source_present(const char *id) {
   unsigned slot = 0;
   rr_soundboard_info_t board;
   return soundboard_port(id, &slot, NULL) && rr_soundboard_get(slot, &board);
}
bool audio_soundboard_patch(const char *id, unsigned bus, unsigned mask) {
   if (!soundboard_port(id, NULL, NULL) || bus > 2 || mask > 3) {
      return false;
   }
   rr_audio_engine_t *engine = bus == 0 ? rx_engine : bus == 1 ? hq_engine : tx_engine;
   if (!engine) {
      return false;
   }
   char key[64];
   g_snprintf(key, sizeof(key), "%s%s", id, bus == 1 ? ".hq" : "");
   if (bus == 1 && !mask) {
      rr_audio_engine_remove_stream(engine, key);
      return true;
   }
   const rr_pcm_stream_format_t format = {16000, 1, RR_PCM_S16LE};
   if (!rr_audio_engine_add_stream_format(engine, key, &format)) {
      return false;
   }
   return rr_audio_engine_route(engine, key, mask == 3 ? 'S' : mask == 1 ? 'L' : mask == 2 ? 'R' : 'M');
}
void audio_soundboard_feed(const char *id, const int16_t *pcm, size_t frames) {
   if (!id || !pcm || !frames) {
      return;
   }
   audio_local_rx_push_pcm(id, pcm, frames);
   audio_tx_source_push(id, pcm, frames);
   if (hq_engine) {
      char key[64];
      g_snprintf(key, sizeof(key), "%s.hq", id);
      rr_audio_engine_push_pcm(hq_engine, key, pcm, frames);
   }
}
 
void audio_soundboard_unregister(const char *id) {
   if (!id) {
      return;
   }
   if (tx_engine) {
      rr_audio_engine_remove_stream(tx_engine, id);
   }
   if (hq_engine) {
      char key[64];
      g_snprintf(key, sizeof(key), "%s.hq", id);
      rr_audio_engine_remove_stream(hq_engine, key);
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->mixer) {
         rr_audio_engine_remove_stream(ep->mixer, id);
      }
   }
}
bool audio_soundboard_set_route(const char *id, char route) {
   if (!id || !g_str_has_prefix(id, "soundboard.") || !strchr("LRSMT", route)) {
      return false;
   }
   rr_audio_engine_t *owner = audio_stream_engine(id);
   if (!owner) {
      return false;
   }
   if (!rr_audio_engine_route(owner, id, route == 'T' ? 'M' : route)) {
      return false;
   }
   audio_tx_source_route(id, route == 'T');
   event_emit("client.audio.route.changed", NULL, NULL);
   return true;
}
/* Utility processors have a standard muted PCM source. They cannot
 * request TX or PTT; a valid output route only enters the RX listening hub. */
bool audio_utility_set_pcm_route(const char *id, char route) {
   if (!id || !g_str_has_prefix(id, "proc.utility.") || !route || !strchr("LRSM", route)) {
      return false;
   }
   rr_audio_engine_t *owner = audio_stream_engine(id);
   return owner && rr_audio_engine_route(owner, id, route);
}
bool audio_utility_set_tx_route(const char *id, unsigned rate, unsigned mask) {
   if (!id || !g_str_has_prefix(id, "proc.utility.") || mask > 3) {
      return false;
   }
   rr_audio_engine_t *engine = rate == 16000 ? tx_engine :
      rate == 44100 || rate == 48000 ? tx_hq_engine : NULL;
   if (!engine) {
      return false;
   }
   if (!mask) {
      rr_audio_engine_remove_stream(engine, id);
      return true;
   }
   if (rr_audio_engine_sample_rate(engine) != rate) {
      Log(LOG_WARN, "audio.graph.rate",
          "%s produces %u Hz but the TX mixer runs at %u Hz; use a visible resampler",
          id, rate, rr_audio_engine_sample_rate(engine));
      return false;
   }
   const rr_pcm_stream_format_t format = {rate, 1, RR_PCM_S16LE};
   rr_pcm_stream_format_t current = {0};
   if (!rr_audio_engine_stream_format(engine, id, &current)) {
      if (!rr_audio_engine_add_stream_format(engine, id, &format)) {
         return false;
      }
   } else if (current.channels != 1 || current.sample_rate_hz != rate ||
              current.format != RR_PCM_S16LE) {
      return false;
   }
   return rr_audio_engine_route(engine, id, mask == 3 ? 'S' : mask == 2 ? 'R' : 'L');
}
bool audio_local_rx_start(const char *id) {
   const rr_pcm_stream_format_t legacy = {16000, 1, RR_PCM_S16LE};

   return audio_local_rx_start_format(id, &legacy);
}

static bool audio_is_active_rig_source(const char *id);
static void audio_secondary_collect(const char *id, const void *interleaved, size_t frames,
                                    const rr_pcm_stream_format_t *format, GPtrArray *destinations) {
   if (!id || !interleaved || !frames || !format || !destinations) {
      return;
   }
   const rr_pcm_stream_format_t source_format = *format;
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture || !ep->mixer || !ep->sources || !g_hash_table_contains(ep->sources, id)) {
         continue;
      }
      rr_pcm_stream_format_t registered = {0};
      if (rr_audio_engine_stream_format(ep->mixer, id, &registered) &&
          (registered.sample_rate_hz != source_format.sample_rate_hz || registered.channels != source_format.channels ||
           registered.format != source_format.format)) {
         rr_audio_engine_remove_stream(ep->mixer, id);
         memset(&registered, 0, sizeof(registered));
      }
      if (!registered.sample_rate_hz) {
         if (!rr_audio_engine_add_stream_format(ep->mixer, id, &source_format)) {
            continue;
         }
         rr_audio_engine_route(ep->mixer, id, (char)GPOINTER_TO_INT(g_hash_table_lookup(ep->sources, id)));
         /* Speaker mixers are created lazily: a new subscriber must
          * inherit the current TALKING/MUTE gate before receiving PCM. */
         rr_audio_engine_stream_mute(ep->mixer, id,
            audio_mute_control_active(id) || audio_talkback_monitor_muted(id));
      }
      g_ptr_array_add(destinations, ep->mixer);
   }
}

/* Publish source-native PCM to explicitly subscribed graph consumers.
 * The producer does not know individual modem/LV2/VRIG/utility destinations.
 * Every subscriber resolves its own saved input connection; unpatched
 * destinations receive no PCM. This is the only per-source consumer fanout
 * for radio, soundcard, soundboard, and HQ capture ingress.
 *
 * Physical TX/PTT is deliberately NOT handled here: its authorization and
 * mixer route are independent control paths. */
static void audio_pcm_publish_subscribers(const char *id, const void *pcm,
                                          size_t frames, const rr_pcm_stream_format_t *format) {
   if (!id || !pcm || !frames || !format || !rr_pcm_stream_format_valid(format) ||
       audio_source_graph_muted(id))
      return;
   rr_audio_graph_pcm_account(id, TRUE, frames);
   audio_voltage_meter_feed(id, pcm, frames, format);
   /* Keep every collected utility mixer lease/pointer alive until the
    * batched PCM push completes. The utility collector alone cannot pin
    * these pointers after it returns to this caller. */
   g_rec_mutex_lock(&rx_source_epoch_lock);
   GPtrArray *destinations = g_ptr_array_new();
   rr_audio_utility_feed_format_collect(id, pcm, frames, format, destinations);
   audio_secondary_collect(id, pcm, frames, format, destinations);
   if (!strcmp(id, "local.dsp0.mic.hq") && hq_engine &&
       g_atomic_int_get(&primary_mic_hq_route) != 'M' &&
       format->channels == audio_primary_mic_width() && format->format == RR_PCM_S16LE)
      g_ptr_array_add(destinations, hq_engine);
   rr_audio_engine_push_pcm_fanout((rr_audio_engine_t *const *)destinations->pdata,
                                   destinations->len, id, pcm, frames);
   g_ptr_array_free(destinations, TRUE);
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   rr_vrig_rx_feed(id, pcm, frames, format);
   rrclient_ic_pcm_publish(id, pcm, frames, format);
   /* Graph-selected HQ room capture is a subscriber, not a second tap
    * buried in native/fwdsp hardware callbacks. */
   /* The selected graph edge, not a particular microphone ID, governs
    * the encoder. Format checks prevent stereo or 44.1k misdelivery. */
   /* Only visible producer -> room.audio.*.tx cables feed voice encoders.
    * The old global chat.capture selector is not a second microphone tap. */
   audio_voice_tx_capture_publish(id, pcm, frames, format);
   rr_roomtx_feed(id, pcm, frames, format);
   /* Only explicit utility TX mixer registrations admit these samples.
    * RX listening routes and transmitter authorization are independent. */
   if (g_str_has_prefix(id, "proc.utility.") && format->channels == 1 &&
       format->format == RR_PCM_S16LE) {
      rr_audio_engine_t *tx = format->sample_rate_hz == 16000 ? tx_engine : tx_hq_engine;
      rr_audio_stream_status_t status = {0};
      if (tx && rr_audio_engine_sample_rate(tx) == format->sample_rate_hz &&
          rr_audio_engine_stream_status(tx, id, &status) &&
          mic_route_mask(status.route) && !status.muted) {
         (void)rr_audio_engine_push_pcm(tx, id, pcm, frames);
      }
   }
   /* A private call can consume any explicitly wired 16k/mono producer,
    * not just the primary microphone. Stereo/HQ paths require a visible
    * converter before this sink. */
   const char *call_source = g_atomic_pointer_get(&mic_call_capture_source);
   if (call_source && !strcmp(call_source, id) &&
       format->sample_rate_hz == 16000 && format->channels == 1 &&
       format->format == RR_PCM_S16LE)
      rrclient_private_call_capture(pcm, frames * sizeof(int16_t));
   /* HQ microphone -> independent HQ TX mixer: explicitly patched and
    * PTT-gated, never downsampled merely because a microphone exists. */
   if (!strcmp(id, "local.dsp0.mic.hq") && tx_hq_engine &&
       format->channels == audio_primary_mic_width() &&
       format->format == RR_PCM_S16LE &&
       format->sample_rate_hz == tx_hq_rate) {
      rr_audio_stream_status_t live = {0};
      if (rr_audio_engine_stream_status(tx_hq_engine, id, &live) &&
          mic_route_mask(live.route) && !live.muted) {
         if (rr_audio_engine_push_pcm(tx_hq_engine, id, pcm, frames)) {
            g_atomic_int_inc(&tx_diag_hq_push);
         } else {
            g_atomic_int_inc(&tx_diag_hq_reject);
         }
      }
   }
   audio_logic_gate_feed(id,pcm,frames,format);
   if (format->channels != 1 || format->format != RR_PCM_S16LE)
      return;
   const int16_t *samples = pcm;
   for (size_t offset = 0; offset < frames; offset += 2048u) {
      size_t count = MIN(frames - offset, (size_t)2048u);
      rr_local_modem_feed_rate(id, samples + offset, count, format->sample_rate_hz);
      audio_lv2_feed_format(id, samples + offset, count * sizeof(*samples),
                            format->sample_rate_hz);
   }
}

/* Mixer outputs publish one graph source identity, including recorder
 * subscriptions. The audio callback does not enumerate destinations. */
static void audio_pcm_publish_bus(const char *id, const int16_t *pcm,
                                  size_t frames, unsigned rate) {
   if (!id || !pcm || !frames || (rate != 16000 && rate != 44100 && rate != 48000))
      return;
   const rr_pcm_stream_format_t format = {rate, 2, RR_PCM_S16LE};
   audio_pcm_publish_subscribers(id, pcm, frames, &format);
   if (!audio_source_graph_muted(id))
      rr_recordings_push_source(id, rate, pcm, frames);
}

/* Deliver source-native PCM through the live mixer/consumer subscriptions. */
static bool audio_local_rx_push_pcm_locked(const char *id, const void *interleaved, size_t frames) {
   if (audio_source_graph_muted(id)) return true;
   /* Each producer emits source-native PCM. Utility and secondary
    * speaker mixers share one FIR conversion per source/output clock,
    * while retaining independent queues and trims. Never route HQ input
    * through the legacy 16 kHz bus just to feed an HQ consumer. */
   rr_audio_engine_t *source_engine = id ? audio_stream_engine(id) : NULL;
   /* Voice speakers are graph-owned inputs to the ordinary local.chat.mix
    * executor. They must NOT enter RX mixer, RF/AF taps, utility/modem
    * dispatchers, VRIG, or secondary playback via legacy callbacks. */
   if (id && g_str_has_prefix(id, "roomvoice.")) {
      if (!chat_engine || source_engine != chat_engine) return false;
      const bool accepted = rr_audio_engine_push_pcm(chat_engine, id, interleaved, frames);
      if (accepted) {
         rr_audio_graph_pcm_account(id, TRUE, frames);
      }
      if (!accepted) {
         rr_audio_stream_status_t status = {0};
         return rr_audio_engine_stream_status(chat_engine, id, &status) &&
                status.route == 'M';
      }
      return true;
   }
   rr_pcm_stream_format_t source_format = {0};
   if (id && interleaved && frames && source_engine &&
       rr_audio_engine_stream_format(source_engine, id, &source_format)) {
      audio_pcm_publish_subscribers(id, interleaved, frames, &source_format);
      /* rig.src is an alias of the selected source, not a second speaker
       * feed. Dispatch with its own subscriber key, never the original ID. */
      if (audio_is_active_rig_source(id))
         audio_pcm_publish_subscribers("rig.src", interleaved, frames, &source_format);
   }
   rr_audio_engine_t *engine = id ? audio_stream_engine(id) : NULL;
   if (!engine)
      return false;
   /* A graph source is accepted even when it has no direct connection to
    * the legacy speaker mix. Modem, LV2, utility, vrig and secondary-sink
    * pins were fed above; a muted primary output is not dropped PCM.
    * Keep reporting genuine push failures when a live speaker route exists. */
   bool accepted = rr_audio_engine_push_pcm(engine, id, interleaved, frames);
   if (!accepted) {
      rr_audio_stream_status_t status = {0};
      if (rr_audio_engine_stream_status(engine, id, &status) && status.route == 'M')
         return true;
   }
   return accepted;
}

bool audio_local_rx_push_pcm(const char *id, const void *interleaved, size_t frames) {
   g_rec_mutex_lock(&rx_source_epoch_lock);
   const bool ok = audio_local_rx_push_pcm_locked(id, interleaved, frames);
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   return ok;
}
bool audio_local_rx_push(const char *id, const int16_t *pcm, size_t frames) {
   if (!id || !pcm || !frames) {
      return false;
   }
   /* The common PCM path handles 16 kHz mono FFT/modem taps once.
    * Never feed the decoder twice for legacy callers. */
   /* Effects are explicit additional consumers, not an automatic
    * replacement for an independently configured direct mixer route. */
   return audio_local_rx_push_pcm(id, pcm, frames);
}

bool audio_local_rx_status(const char *id, rr_audio_stream_status_t *status) {
   rr_audio_engine_t *engine = id ? audio_stream_engine(id) : NULL;
   return engine && rr_audio_engine_stream_status(engine, id, status);
}

void audio_local_rx_stop(const char *id) {
   g_rec_mutex_lock(&rx_source_epoch_lock);
   const bool was_chat = id && chat_pcm_streams &&
      g_hash_table_remove(chat_pcm_streams, id);
   rr_audio_engine_t *engine = id ? audio_stream_engine(id) : NULL;
   if (engine) {
      rr_audio_utility_source_format_changed(id, NULL);
      rr_audio_engine_remove_stream(engine, id);
   }
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   if (was_chat)
      event_emit("client.audio.route.changed", NULL, NULL);
}

/* Recorded files enter the existing PCM hub as individually routed ear streams. */
static void recording_playback_apply_route(bool active) {
   if (!rx_engine) {
      return;
   }
   if (hq_engine) {
      if (active) {
         rr_audio_engine_route_preserve(hq_engine, RECORDING_PLAYBACK_HQ, recording_playback_hq_route);
      } else {
         rr_audio_engine_route(hq_engine, RECORDING_PLAYBACK_HQ, 'M');
      }
   }
   const char left = recording_playback_route == 'S' ? 'L' : recording_playback_route;
   const char right = recording_playback_route == 'S' ? 'R' : recording_playback_route;

   if (!active) {
      rr_audio_engine_route(rx_engine, RECORDING_PLAYBACK_L, 'M');
      rr_audio_engine_route(rx_engine, RECORDING_PLAYBACK_R, 'M');

      return;
   }
   rr_audio_engine_route_preserve(rx_engine, RECORDING_PLAYBACK_L, left);
   rr_audio_engine_route_preserve(rx_engine, RECORDING_PLAYBACK_R, right);
}

static void audio_input_gain_load(rr_audio_engine_t *engine, const char *id) {
   if (!id || !engine) {
      return;
   }
   char *key_prefix = g_compute_checksum_for_string(G_CHECKSUM_SHA256, id, -1);

   for (unsigned ch = 0; ch < 2; ch++) {
      char *key = g_strdup_printf("audio.graph.input.%s.%c", key_prefix, ch ? 'R' : 'L');
      char *saved = rrclient_database_setting_get(key);

      if (saved && *saved) {
         char *end = NULL;
         double db = g_ascii_strtod(saved, &end);

         if (end != saved && !*end) {
            rr_audio_engine_input_gain(engine, id, ch, db);
         }
      }
      g_free(saved);
      g_free(key);
   }

   g_free(key_prefix);
}

static void recording_playback_pcm(const int16_t *pcm, size_t frames) {
   if (!rx_engine || !pcm || !frames || frames > 1024) {
      return;
   }
   int16_t left[1024], right[1024];

   int16_t mono[1024];
   for (size_t i = 0; i < frames; i++) {
      left[i] = pcm[i * 2];
      right[i] = pcm[i * 2 + 1];
      /* Sum in 32-bit before division to avoid stereo overflow. This tap
       * is pre-speaker-fader and independent of the listening route. */
      mono[i] = (int16_t)(((int32_t)left[i] + (int32_t)right[i]) / 2);
   }

   /* The graph exposes one local.playback source with two output
    * channels. Feed both explicit ear taps and its canonical mono modem
    * source; no decoded sample is gated by output mute or gain. */
   /* The historic mono fold-down remains an explicit modem input until
    * its converter becomes a separately executable graph node. */
   rr_local_modem_feed(RECORDING_PLAYBACK_ID, mono, frames);
   const rr_pcm_stream_format_t stereo = {16000, 2, RR_PCM_S16LE};
   const rr_pcm_stream_format_t single = {16000, 1, RR_PCM_S16LE};
   audio_pcm_publish_subscribers(RECORDING_PLAYBACK_ID, pcm, frames, &stereo);
   audio_pcm_publish_subscribers(RECORDING_PLAYBACK_L, left, frames, &single);
   audio_pcm_publish_subscribers(RECORDING_PLAYBACK_R, right, frames, &single);
   rr_audio_engine_push(rx_engine, RECORDING_PLAYBACK_L, left, frames);
   rr_audio_engine_push(rx_engine, RECORDING_PLAYBACK_R, right, frames);
}

static void recording_playback_dual_pcm(const int16_t *pcm, size_t frames, unsigned rate) {
   if (rate == 16000) {
      recording_playback_pcm(pcm, frames);
   } else {
      audio_local_rx_push_pcm(RECORDING_PLAYBACK_HQ, pcm, frames);
   }
}

bool audio_recording_play_at(const char *path, double seconds, bool reverse) {
   if (!rx_engine || !path) {
      Log(LOG_WARN,"audio.recording","Playback rejected: %s",!rx_engine ? "RX PCM engine unavailable" : "recording path missing");
      return false;
   }

   if (rr_recordings_play_reposition(path, seconds, reverse)) {
      return true;
   }

   if (rr_recordings_play_busy()) {
      Log(LOG_INFO,"audio.recording","Playback request rejected: another recording is playing");
      return false;
   }
   /* These source ports exist for the entire lifetime of the audio engine, even when the recorder/player is idle. Do not reset graph routing. */
   rr_audio_engine_reset_stream(rx_engine, RECORDING_PLAYBACK_L);
   rr_audio_engine_reset_stream(rx_engine, RECORDING_PLAYBACK_R);
   if (hq_engine) {
      rr_audio_engine_reset_stream(hq_engine, RECORDING_PLAYBACK_HQ);
   }
   recording_playback_apply_route(true);

   unsigned hq_rate = audio_hq_rate_hz();
   bool started = hq_rate ? rr_recordings_play_at_dual(path, seconds, reverse, hq_rate, recording_playback_dual_pcm)
                          : rr_recordings_play_at(path, seconds, reverse, recording_playback_pcm);
   if (!started) {
      recording_playback_apply_route(false);
      Log(LOG_WARN,"audio.recording","Playback start failed for '%s': decoder, file access, or PCM source unavailable",path);
      return false;
   }

   Log(LOG_INFO,"audio.recording","Playback started: file='%s' offset=%.3fs reverse=%s",path,seconds,reverse ? "yes" : "no");
   return true;
}

bool audio_recording_play(const char *path) {
   return audio_recording_play_at(path, 0.0, false);
}

void audio_recording_play_stop(void) {
   rr_recordings_play_stop();
}

void audio_recording_play_collect(void) {
   rr_recordings_play_collect();
   recording_playback_apply_route(false);
   /* The permanent mixer inputs remain for the next playback session. */
}

void audio_recording_control_core(const char *event, const void *data, size_t size, rrconn_t *conn, void *user) {
   (void)event;
   (void)conn;
   (void)user;

   if (!data || size != sizeof(rr_audio_recording_control_t)) {
      Log(LOG_WARN,"audio.recording","Recording playback control rejected: invalid payload size=%zu expected=%zu",size,sizeof(rr_audio_recording_control_t));
      return;
   }
   const rr_audio_recording_control_t *request = data;

   if (!memchr(request->path, 0, sizeof(request->path))) {
      Log(LOG_WARN,"audio.recording","Recording playback control rejected: unterminated path");
      return;
   }

   switch (request->operation) {
      case 'P': {
         if (!audio_recording_play_at(request->path, request->seconds, request->reverse)) {
            Log(LOG_WARN,"audio.recording","Playback control failed: operation=play file='%s' offset=%.3fs",request->path,request->seconds);
            event_emit("client.recordings.playback-error", NULL, "Playback is already active or the PCM hub is unavailable.");
         }
         break;
      }
      case 'S': {
         audio_recording_play_stop();
         break;
      }
      case 'H': {
         rr_recordings_play_pause(TRUE);
         break;
      }
      case 'R': {
         rr_recordings_play_pause(FALSE);
         break;
      }
      default: {
         Log(LOG_DEBUG,"audio.recording","Unsupported playback control operation=%u",(unsigned char)request->operation);
         break;
      }
   }
}

/* The decoder is finished, but up to 240 ms of decoded samples can still be queued in the RX mixer. Do not remove streams (or tell the player it is finished)
 * until BOTH channels drain. Finite streams bypass prefill at EOF. */
static gboolean recording_playback_drain(gpointer unused) {
   (void)unused;

   if (rr_audio_engine_pending(rx_engine, RECORDING_PLAYBACK_L) || rr_audio_engine_pending(rx_engine, RECORDING_PLAYBACK_R) ||
       (hq_engine && rr_audio_engine_pending(hq_engine, RECORDING_PLAYBACK_HQ))) {
      return G_SOURCE_CONTINUE;
   }
   audio_recording_play_collect();
   event_emit("client.recordings.playback-finished", NULL, NULL);

   return G_SOURCE_REMOVE;
}

static void audio_recording_decoded_core(const char *event, const char *data, rrconn_t *conn, void *user) {
   (void)event;
   (void)conn;
   (void)user;

   if (data && !strcmp(data, "stopped")) {
      audio_recording_play_collect();
      event_emit("client.recordings.playback-finished", NULL, NULL);

      return;
   }
   rr_audio_engine_finish_stream(rx_engine, RECORDING_PLAYBACK_L);
   rr_audio_engine_finish_stream(rx_engine, RECORDING_PLAYBACK_R);
   if (hq_engine) {
      rr_audio_engine_finish_stream(hq_engine, RECORDING_PLAYBACK_HQ);
   }
   GSource *timer = g_timeout_source_new(20);
   g_source_set_callback(timer, recording_playback_drain, NULL, NULL);
   g_source_attach(timer, rrclient_core_context());
   g_source_unref(timer);
}

void audio_recording_events_init(void) {
   event_on_binary_domain_token(RR_AUDIO_RECORDING_CONTROL_REQUEST, audio_recording_control_core, NULL, "core");
   event_on_domain_token("client.recordings.playback-decoded", audio_recording_decoded_core, NULL, "core");
}


static int rx_channel_volume[2] = {100, 100};

/* Audio diagnostics: collect ten-second buckets, log at most once/minute.
 * Each tuple is [10s,30s,60s,300s]. Counters are averaged per 10 seconds
 * (normalizing partial startup history); peak fields retain true maxima. */
#define AUDIO_DIAG_BUCKETS 30u
#define AUDIO_DIAG_FIELDS 16u
enum {
   AD_BLOCKS,
   AD_LATE,
   AD_MAX_LATE,
   AD_SKIPPED,
   AD_UNDERRUN,
   AD_REBUFFER,
   AD_STARVE,
   AD_OVERFLOW,
   AD_PUSHES,
   AD_SAMPLES,
   AD_MAX_PUSH,
   AD_MAX_QUEUE,
   AD_EXTRA_A,
   AD_EXTRA_B,
   AD_EXTRA_C,
   AD_EXTRA_D
};
typedef struct {
   uint64_t values[AUDIO_DIAG_FIELDS];
} audio_diag_bucket_t;
typedef struct {
   audio_diag_bucket_t buckets[AUDIO_DIAG_BUCKETS];
   unsigned next, count;
} audio_diag_history_t;
static audio_diag_history_t audio_diag_hq, audio_diag_rx, audio_diag_play, audio_diag_legacy;
static unsigned audio_diag_elapsed;
static void audio_diag_record(audio_diag_history_t *history, const audio_diag_bucket_t *bucket) {
   history->buckets[history->next] = *bucket;
   history->next = (history->next + 1) % AUDIO_DIAG_BUCKETS;
   if (history->count < AUDIO_DIAG_BUCKETS) {
      history->count++;
   }
}
static char *audio_diag_values(const audio_diag_history_t *history, unsigned metric, bool peak) {
   const unsigned windows[] = {1, 3, 6, 30};
   uint64_t values[4] = {0};
   for (unsigned w = 0; w < 4; w++) {
      unsigned n = MIN(windows[w], history->count);
      for (unsigned i = 0; i < n; i++) {
         const audio_diag_bucket_t *b = &history->buckets[(history->next + AUDIO_DIAG_BUCKETS - 1 - i) % AUDIO_DIAG_BUCKETS];
         uint64_t v = b->values[metric];
         if (peak) {
            values[w] = MAX(values[w], v);
         } else {
            values[w] += v;
         }
      }
      if (!peak && n) {
         values[w] = (values[w] + n / 2) / n;
      }
   }
   return g_strdup_printf("(%llu,%llu,%llu,%llu)", (unsigned long long)values[0], (unsigned long long)values[1], (unsigned long long)values[2],
                          (unsigned long long)values[3]);
}
static void audio_diag_summary(const char *label, const audio_diag_history_t *history, const char *const names[], const unsigned indices[], unsigned fields,
                               unsigned peak_mask) {
   if (!history->count) {
      return;
   }
   GString *line = g_string_new(NULL);
   for (unsigned i = 0; i < fields; i++) {
      char *values = audio_diag_values(history, indices[i], (peak_mask & (1u << i)) != 0);
      g_string_append_printf(line, "%s%s=%s", i ? " " : "", names[i], values);
      g_free(values);
   }
   Log(LOG_DEBUG, "profiling.audio", "%s/60s windows=(10,30,60,300)s avg-counts/10s peaks=max %s", label, line->str);
   g_string_free(line, TRUE);
}
static void audio_diag_publish(void) {
   static const char *const timing_names[] = {"blocks", "late",     "max-late-us", "skipped", "underrun", "rebuffer",
                                              "starve", "overflow", "pushes",      "samples", "max-push", "max-queue"};
   static const unsigned timing_indices[] = {AD_BLOCKS, AD_LATE,     AD_MAX_LATE, AD_SKIPPED, AD_UNDERRUN, AD_REBUFFER,
                                             AD_STARVE, AD_OVERFLOW, AD_PUSHES,   AD_SAMPLES, AD_MAX_PUSH, AD_MAX_QUEUE};
   static const char *const play_names[] = {"decoded", "muted", "non-silent-16k", "non-silent-HQ", "speaker-writes", "write-failures"};
   static const unsigned play_indices[] = {AD_BLOCKS, AD_LATE, AD_SKIPPED, AD_UNDERRUN, AD_REBUFFER, AD_STARVE};
   static const char *const legacy_names[] = {"mixed",           "late",     "max-late-us",  "skipped",     "underrun",
                                              "missing-samples", "overflow", "decoder-fail", "speaker-fail"};
   static const unsigned legacy_indices[] = {AD_BLOCKS, AD_LATE, AD_MAX_LATE, AD_SKIPPED, AD_UNDERRUN, AD_REBUFFER, AD_OVERFLOW, AD_EXTRA_A, AD_EXTRA_B};
   audio_diag_summary("HQ", &audio_diag_hq, timing_names, timing_indices, G_N_ELEMENTS(timing_indices), (1u << 2) | (1u << 11));
   audio_diag_summary("RX worker", &audio_diag_rx, timing_names, timing_indices, G_N_ELEMENTS(timing_indices), (1u << 2) | (1u << 10) | (1u << 11));
   audio_diag_summary("RX mixer", &audio_diag_legacy, legacy_names, legacy_indices, G_N_ELEMENTS(legacy_indices), 1u << 2);
   audio_diag_summary("Playback", &audio_diag_play, play_names, play_indices, G_N_ELEMENTS(play_indices), 0);
}
static bool audio_client_playback_start(void);
static uint64_t rx_diag_at, rx_late_ticks, rx_late_max_us, rx_skipped_blocks;
static uint64_t rx_underrun_blocks, rx_underrun_samples, rx_overflow_samples;
static uint64_t rx_decoder_write_fail, rx_speaker_write_fail, rx_mixed_blocks;
/* Executor-side diagnostics use its own counters, independent of packet
 * arrival timing. Stats are sampled/reset during maintenance, so accumulate
 * the complete 60s window rather than logging only the last sample. */
static uint64_t rx_health_engine_at_us;
static uint64_t rx_health_engine_underruns, rx_health_engine_rebuffers;
static uint64_t rx_health_engine_starves, rx_health_engine_late;
static uint64_t rx_health_engine_overflow, rx_health_engine_max_late_us;
static uint64_t rx_health_engine_peak_queue, rx_health_engine_max_queue;
static void rx_diag_report(uint64_t current) {
   if (!rx_diag_at) {
      rx_diag_at = current;
   }
   if (current - rx_diag_at < 10000000) {
      return;
   }
   audio_diag_bucket_t b = {0};
   b.values[AD_BLOCKS] = rx_mixed_blocks;
   b.values[AD_LATE] = rx_late_ticks;
   b.values[AD_MAX_LATE] = rx_late_max_us;
   b.values[AD_SKIPPED] = rx_skipped_blocks;
   b.values[AD_UNDERRUN] = rx_underrun_blocks;
   b.values[AD_REBUFFER] = rx_underrun_samples;
   b.values[AD_OVERFLOW] = rx_overflow_samples;
   b.values[AD_EXTRA_A] = rx_decoder_write_fail;
   b.values[AD_EXTRA_B] = rx_speaker_write_fail;
   audio_diag_record(&audio_diag_legacy, &b);
   rx_late_ticks = rx_late_max_us = rx_skipped_blocks = 0;
   rx_underrun_blocks = rx_underrun_samples = rx_overflow_samples = 0;
   rx_decoder_write_fail = rx_speaker_write_fail = rx_mixed_blocks = 0;
   rx_diag_at = current;
}

static gboolean rx_engine_maintenance(gpointer unused) {
   (void)unused;
   /* Retain the long-window diagnostics on the actual executor maintenance
    * cadence rather than the deleted 20 ms software-mixer timer. */
   rx_diag_report(mono_us());
   gint64 maintenance_started = g_get_monotonic_time();

   if (!rx_engine) {
      return G_SOURCE_REMOVE;
   }
   rr_audio_engine_stats_t stats = {0};
   rr_audio_engine_stats(rx_engine, &stats, true);

   audio_diag_bucket_t rx_bucket = {0}, hq_bucket = {0}, play_bucket = {0};
   rx_bucket.values[AD_BLOCKS] = stats.blocks;
   rx_bucket.values[AD_LATE] = stats.late_ticks;
   rx_bucket.values[AD_MAX_LATE] = stats.max_late_us;
   rx_bucket.values[AD_SKIPPED] = stats.skipped_blocks;
   rx_bucket.values[AD_UNDERRUN] = stats.underrun_blocks;
   rx_bucket.values[AD_REBUFFER] = stats.rebuffer_blocks;
   rx_bucket.values[AD_STARVE] = stats.starvation_events;
   rx_bucket.values[AD_OVERFLOW] = stats.overflow_samples;
   rx_bucket.values[AD_PUSHES] = stats.push_calls;
   rx_bucket.values[AD_SAMPLES] = stats.pushed_samples;
   rx_bucket.values[AD_MAX_PUSH] = stats.max_push_samples;
   rx_bucket.values[AD_MAX_QUEUE] = stats.max_queued_samples;
   audio_diag_record(&audio_diag_rx, &rx_bucket);
   const uint64_t health_now=mono_us();
   if (!rx_health_engine_at_us) rx_health_engine_at_us=health_now;
   rx_health_engine_underruns+=stats.underrun_blocks;
   rx_health_engine_rebuffers+=stats.rebuffer_blocks;
   rx_health_engine_starves+=stats.starvation_events;
   rx_health_engine_late+=stats.late_ticks;
   rx_health_engine_overflow+=stats.overflow_samples;
   rx_health_engine_max_late_us=MAX(rx_health_engine_max_late_us,stats.max_late_us);
   rx_health_engine_peak_queue=MAX(rx_health_engine_peak_queue,stats.max_queued_samples);
   rx_health_engine_max_queue=MAX(rx_health_engine_max_queue,stats.max_push_samples);
   if (health_now-rx_health_engine_at_us >= 60 * G_USEC_PER_SEC) {
      Log((rx_health_engine_underruns || rx_health_engine_starves ||
           rx_health_engine_overflow) ? LOG_WARN : LOG_INFO,
          "audio.rx.health",
          "RX executor/60s underrun-blocks=%" G_GUINT64_FORMAT
          " rebuffer-blocks=%" G_GUINT64_FORMAT
          " starvation-events=%" G_GUINT64_FORMAT
          " late-ticks=%" G_GUINT64_FORMAT
          " max-late-us=%" G_GUINT64_FORMAT
          " overflow-samples=%" G_GUINT64_FORMAT
          " peak-queued-samples=%" G_GUINT64_FORMAT
          " max-push-samples=%" G_GUINT64_FORMAT,
          (guint64)rx_health_engine_underruns,(guint64)rx_health_engine_rebuffers,
          (guint64)rx_health_engine_starves,(guint64)rx_health_engine_late,
          (guint64)rx_health_engine_max_late_us,(guint64)rx_health_engine_overflow,
          (guint64)rx_health_engine_peak_queue,(guint64)rx_health_engine_max_queue);
      /* The aggregate counter alone cannot identify a stalled KiwiSDR,
       * room decoder or local source. Sample individual queues over this
       * SAME 60-second window, while leaving their PCM state untouched. */
      rr_audio_source_health_t sources[4] = {0};
      const size_t affected = rr_audio_engine_source_health(
         rx_engine, sources, G_N_ELEMENTS(sources), TRUE);
      if (rx_health_engine_underruns || rx_health_engine_starves ||
          rx_health_engine_rebuffers || rx_health_engine_overflow) {
         const size_t reported = MIN(affected, G_N_ELEMENTS(sources));
         for (size_t source = 0; source < reported; source++)
            Log(LOG_WARN, "audio.rx.source",
                "RX input/60s source=%s route=%c underrun-blocks=%" G_GUINT64_FORMAT
                " rebuffer-blocks=%" G_GUINT64_FORMAT
                " starvation-events=%" G_GUINT64_FORMAT
                " overflow-frames=%" G_GUINT64_FORMAT
                " queued-frames=%zu prefill-target-ms=%u",
                sources[source].source, sources[source].route,
                (guint64)sources[source].underrun_blocks,
                (guint64)sources[source].rebuffer_blocks,
                (guint64)sources[source].starvation_events,
                (guint64)sources[source].overflow_frames,
                sources[source].queued_frames,
                rr_audio_engine_jitter_target_ms(rx_engine, sources[source].source));
         if (!affected)
            Log(LOG_INFO, "audio.rx.source",
                "RX inputs that generated underruns are no longer registered");
      }
      rx_health_engine_at_us=health_now;
      rx_health_engine_underruns=rx_health_engine_rebuffers=0;
      rx_health_engine_starves=rx_health_engine_late=0;
      rx_health_engine_overflow=rx_health_engine_max_late_us=0;
      rx_health_engine_peak_queue=rx_health_engine_max_queue=0;
   }
   if (hq_engine) {
      rr_audio_engine_stats_t hq_stats = {0};
      rr_audio_engine_stats(hq_engine, &hq_stats, true);
      hq_bucket.values[AD_BLOCKS] = hq_stats.blocks;
      hq_bucket.values[AD_LATE] = hq_stats.late_ticks;
      hq_bucket.values[AD_MAX_LATE] = hq_stats.max_late_us;
      hq_bucket.values[AD_SKIPPED] = hq_stats.skipped_blocks;
      hq_bucket.values[AD_UNDERRUN] = hq_stats.underrun_blocks;
      hq_bucket.values[AD_REBUFFER] = hq_stats.rebuffer_blocks;
      hq_bucket.values[AD_STARVE] = hq_stats.starvation_events;
      hq_bucket.values[AD_OVERFLOW] = hq_stats.overflow_samples;
      hq_bucket.values[AD_MAX_QUEUE] = hq_stats.max_queued_samples;
      audio_diag_record(&audio_diag_hq, &hq_bucket);
   }
   g_mutex_lock(&rx_sink_lock);
   bool failed = rx_sink_fd < 0 && !primary_playback_device.native_endpoint;
   g_mutex_unlock(&rx_sink_lock);
   const gint decoded = g_atomic_int_get(&rx_legacy_pcm_blocks);
   const gint muted = g_atomic_int_get(&rx_muted_pcm_blocks);
   const gint narrow = g_atomic_int_get(&rx_bridge_pcm_blocks);
   const gint hq = g_atomic_int_get(&rx_hq_pcm_blocks);
   const gint written = g_atomic_int_get(&rx_sink_written_blocks);
   const gint errors = g_atomic_int_get(&rx_sink_failed_blocks);
   play_bucket.values[AD_BLOCKS] = MAX(0, decoded);
   play_bucket.values[AD_LATE] = MAX(0, muted);
   play_bucket.values[AD_SKIPPED] = MAX(0, narrow);
   play_bucket.values[AD_UNDERRUN] = MAX(0, hq);
   play_bucket.values[AD_REBUFFER] = MAX(0, written);
   play_bucket.values[AD_STARVE] = MAX(0, errors);
   audio_diag_record(&audio_diag_play, &play_bucket);
   g_atomic_int_set(&rx_legacy_pcm_blocks, 0);
   g_atomic_int_set(&rx_muted_pcm_blocks, 0);
   g_atomic_int_set(&rx_bridge_pcm_blocks, 0);
   g_atomic_int_set(&rx_hq_pcm_blocks, 0);
   g_atomic_int_set(&rx_sink_written_blocks, 0);
   g_atomic_int_set(&rx_sink_failed_blocks, 0);
   if (++audio_diag_elapsed >= 6) {
      audio_diag_elapsed = 0;
      audio_diag_publish();
      Log(LOG_DEBUG, "profiling.audio", "RX endpoint speaker-fd=%s ear-volumes=%d/%d fwdsp-gain=%d%%", failed ? "missing" : "attached", rx_channel_volume[0],
          rx_channel_volume[1], cfg_get_int("audio.volume.rx", 30));
   }

   /* Recover stalled/died effect children outside the realtime callback;
    * when unavailable, their source automatically falls back to dry PCM. */
   gint64 phase_started = g_get_monotonic_time();
   audio_lv2_restore();
   gint64 lv2_us = g_get_monotonic_time() - phase_started;
   phase_started = g_get_monotonic_time();
   audio_extra_maintenance();
   gint64 extra_us = g_get_monotonic_time() - phase_started;
   /* Endpoint creation is asynchronous; do not call a physical mic
    * "available" just because the worker thread was allocated. */
   if (primary_capture_device.native_endpoint && !rr_audio_host_endpoint_ready(primary_capture_device.native_endpoint)) {
      Log(LOG_WARN, "audio.capture", "Selected microphone %s is not open; RustyAxe will retry without changing TX/PTT",
          audio_graph_default_capture() ? audio_graph_default_capture() : "(unset)");
   }
   if (primary_playback_device.native_endpoint && !rr_audio_host_endpoint_ready(primary_playback_device.native_endpoint)) {
      Log(LOG_WARN, "audio.playback", "Selected speaker %s is not open; RustyAxe retrying independently of RX mixer",
          "Pulse/PipeWire default");
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->native_endpoint && !rr_audio_host_endpoint_ready(ep->native_endpoint)) {
         Log(LOG_WARN, "audio.device", "%s %s not open; retrying", ep->capture ? "Microphone" : "Speaker", ep->device);
      }
   }

   if (failed && g_atomic_int_get(&hq_primary_connected) &&
       audio_primary_playback_enabled()) {
      fwdsp_processor_stop("local.dsp0.speaker.hq");
      if (audio_client_playback_start()) {
         if (!primary_playback_device.native_endpoint) {
            fwdsp_processor_setvol("local.dsp0.speaker.hq", cfg_get_int("audio.volume.rx", 30));
            rx_sink_set_fd(fwdsp_processor_dup_input("local.dsp0.speaker.hq"));
         } else {
            rr_audio_engine_set_idle_output(hq_engine, true);
         }
         Log(LOG_INFO, "audio", "RX hardware playback endpoint restored");
      }
   }

   gint64 elapsed = g_get_monotonic_time() - maintenance_started;
   if (elapsed > 20000) {
      Log(LOG_WARN, "audio.maintenance",
          "Slow audio maintenance total_us=%" G_GINT64_FORMAT " lv2_us=%" G_GINT64_FORMAT " extra_devices_us=%" G_GINT64_FORMAT " playback_missing=%s", elapsed,
          lv2_us, extra_us, failed ? "yes" : "no");
   }
   return G_SOURCE_CONTINUE;
}

/* UI PCM has one 16 kHz source. Its visible HQ resampler produces
 * one native-clock mono stream for the mixer AND any other graph subscribers;
 * no second FIR is hidden inside the HQ mixing engine. */
bool audio_ui_sounds_push(const int16_t *samples, size_t frames) {
   if (!samples || !frames || !rx_engine) return false;
   bool low=audio_local_rx_push_pcm(UI_SOUNDS_ID,samples,frames);
   bool high=true;
   G_LOCK(ui_sounds_hq_src);
   if (ui_sounds_hq_src && hq_engine) {
      const rr_pcm_stream_format_t fmt={audio_hq_rate_hz(),1,RR_PCM_S16LE};
      for (size_t offset=0;offset<frames;offset+=320) {
         const size_t n=MIN(frames-offset,(size_t)320);
         int16_t input[640],converted[2048],mono[1024];
         for (size_t i=0;i<n;i++)
            input[i*2]=input[i*2+1]=samples[offset+i];
         size_t output=0;
         if (!rr_pcm_resampler_process(ui_sounds_hq_src,input,n,
                                       converted,1024,&output)) {
            high=false;
            break;
         }
         for (size_t i=0;i<output;i++)
            mono[i]=converted[i*2];
         if (output) {
            audio_pcm_publish_subscribers(UI_SOUNDS_HQ_ID,mono,output,&fmt);
            if (ui_sounds_hq_route!='M' &&
                !rr_audio_engine_push_pcm(hq_engine,UI_SOUNDS_HQ_ID,mono,output))
               high=false;
         }
      }
   }
   G_UNLOCK(ui_sounds_hq_src);
   bool tx=true;
   if (tx_engine && ui_sounds_tx_route!='M')
      tx=rr_audio_engine_push_pcm(tx_engine,UI_SOUNDS_ID,samples,frames);
   return low && high && tx;
}

/* Sound assets are decoded into the graph's 16 kHz UI source. Nothing
 * opens a sound card or invokes a desktop notification sound player here. */
static guint16 ui_wav_u16(const guint8 *p) {
   return (guint16)p[0] | ((guint16)p[1] << 8);
}
static guint32 ui_wav_u32(const guint8 *p) {
   return (guint32)ui_wav_u16(p) | ((guint32)ui_wav_u16(p + 2) << 16);
}
static bool audio_ui_wav_bytes(const guint8 *data, gsize length) {
   if (length < 44 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4))
      return false;
   unsigned channels = 0, rate = 0, bits = 0;
   const guint8 *pcm = NULL;
   gsize pcm_length = 0;
   for (gsize pos = 12; pos + 8 <= length;) {
      guint32 size = ui_wav_u32(data + pos + 4);
      pos += 8;
      if (size > length - pos) return false;
      if (!memcmp(data + pos - 8, "fmt ", 4) && size >= 16) {
         if (ui_wav_u16(data + pos) != 1) return false; /* integer PCM */
         channels = ui_wav_u16(data + pos + 2);
         rate = ui_wav_u32(data + pos + 4);
         bits = ui_wav_u16(data + pos + 14);
      } else if (!memcmp(data + pos - 8, "data", 4) && !pcm) {
         pcm = data + pos;
         pcm_length = size;
      }
      pos += size + (size & 1u);
   }
   if (!pcm || (channels != 1 && channels != 2) || bits != 16 ||
       (rate != 16000 && rate != 44100 && rate != 48000) ||
       !pcm_length || pcm_length > (gsize)rate * channels * 2 * 15)
      return false;
   const size_t count = pcm_length / (channels * 2);
   rr_pcm_resampler_t *src = rate == 16000 ? NULL : rr_pcm_resampler_new(rate, 16000);
   if (rate != 16000 && !src) return false;
   bool ok = true;
   for (size_t base = 0; base < count && ok; base += 320) {
      const size_t n = MIN((size_t)320, count - base);
      int16_t stereo[640], converted[2048], mono[1024];
      for (size_t i = 0; i < n; i++) {
         const guint8 *p = pcm + (base + i) * channels * 2;
         stereo[2*i] = (int16_t)ui_wav_u16(p);
         stereo[2*i+1] = channels == 2 ? (int16_t)ui_wav_u16(p+2) : stereo[2*i];
      }
      size_t produced = n;
      const int16_t *out = stereo;
      if (src) {
         if (!rr_pcm_resampler_process(src, stereo, n, converted, 1024, &produced)) {
            ok = false;
            break;
         }
         out = converted;
      }
      for (size_t i = 0; i < produced; i++)
         mono[i] = (int16_t)(((int32_t)out[2*i] + out[2*i+1]) / 2);
      if (produced) ok = audio_ui_sounds_push(mono, produced);
   }
   rr_pcm_resampler_free(src);
   return ok;
}
static bool audio_ui_named_sound(const char *name) {
   if (!name || !*name || strlen(name) > 80) return false;
   /* Names, never paths: prevent scripts from using ui.sound as an arbitrary
    * local-file decoder. rustyrig-* assets may explicitly include .wav. */
   for (const char *p = name; *p; p++)
      if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_' && *p != '.')
         return false;
   const bool suffix = g_str_has_suffix(name, ".wav");
   if (strchr(name, '.') && !suffix) return false;
   if (suffix && !g_str_has_prefix(name, "rustyrig-")) return false;
   char *filename = suffix ? g_strdup(name) : g_strconcat(name, ".wav", NULL);
   const char *user = g_get_user_data_dir();
   const char *const *system = g_get_system_data_dirs();
   bool ok = false;
   for (unsigned i = 0; !ok; i++) {
      const char *root = i == 0 ? user : system[i-1];
      if (!root) break;
      const char *layouts[][3] = {
         {"sounds", "rustyrig", NULL},
         {"sounds", "freedesktop", "stereo"},
         {"sounds", "default", "stereo"}
      };
      for (unsigned j = 0; j < G_N_ELEMENTS(layouts) && !ok; j++) {
         char *path = layouts[j][2] ?
            g_build_filename(root, layouts[j][0], layouts[j][1], layouts[j][2], filename, NULL) :
            g_build_filename(root, layouts[j][0], layouts[j][1], filename, NULL);
         gchar *bytes = NULL;
         gsize length = 0;
         if (g_file_get_contents(path, &bytes, &length, NULL) && length <= 2 * 1024 * 1024)
            ok = audio_ui_wav_bytes((const guint8 *)bytes, length);
         g_free(bytes);
         g_free(path);
      }
   }
   g_free(filename);
   return ok;
}
static void audio_ui_named_event(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length < 2 || message->length > 81 ||
       !memchr(message->payload, 0, message->length)) return;
   const char *name = message->payload;
   if (!audio_ui_named_sound(name))
      Log(LOG_DEBUG, "audio.ui", "UI sound unavailable or disconnected: %s", name);
}
/* UI-originated bell requests are delivered on the client core context,
 * never straight from GTK and never via the terminal/desktop beep API. */
static void audio_ui_bell_event(const rr_event_message_t *message, void *unused) {
   (void)message;(void)unused;
   enum { RATE=16000, FRAMES=1600 };
   int16_t pcm[FRAMES];
   for (int i=0;i<FRAMES;i++) {
      const int phase=(i*800)%RATE;
      const int triangle=phase<8000 ? phase-4000 : 12000-phase;
      int sample=triangle*3000/4000;
      const int attack=i<80 ? i : 80;
      const int release=FRAMES-i<240 ? FRAMES-i : 240;
      sample=sample*attack/80;
      sample=sample*release/240;
      pcm[i]=(int16_t)sample;
   }
   (void)audio_ui_sounds_push(pcm,FRAMES);
}

/* fwdsp's encoded TX output is shared by microphone and modem. Forward it on the *negotiated* media channel, not the input source's stream identifier. This
 * sends the identical wire frames for both. */
/* Core-owned independent TX encoders. Each slot is bound to an exact
 * connection, channel UUID, negotiated stream and codec, never UI focus. */
typedef struct {
   char identity[32], codec[5], channel[64];
   rrconn_t *connection;
   uint8_t stream;
   uint32_t sequence;
} vrig_encoder_t;
static vrig_encoder_t vrig_encoders[RR_SERCOM_VRIG_MAX];
void audio_vrig_tx_reset(unsigned slot) {
   if (slot >= RR_SERCOM_VRIG_MAX) {
      return;
   }
   vrig_encoder_t *e = &vrig_encoders[slot];
   if (e->codec[0]) {
      fwdsp_codec_stop_channel_immediate(e->codec, true, e->identity);
   }
   memset(e, 0, sizeof(*e));
}
typedef struct {
   unsigned slot;
   rr_vrig_tx_destination_t dest;
   const int16_t *pcm;
   size_t frames;
   const char *codec;
   const void *data;
   size_t len;
   bool setup;
} vrig_tx_work_t;
static const struct rr_client_media_chan *vrig_tx_ready(const vrig_tx_work_t *w) {
   rrconn_t *conn = rrclient_connection_context();
   if (!audio_enabled || !rrclient_connection_is_connected(conn)) {
      return NULL;
   }
   const struct rr_client_media_chan *tx = rrclient_media_tx_for_rx(w->dest.rx_uuid);
   if (!tx || !rrclient_media_local_tx(tx->uuid)) {
      return NULL;
   }
   /* One encoder owns each negotiated stream; competing slot wires fail closed. */
   for (unsigned i = 0; i < w->slot; i++) {
      rr_vrig_tx_destination_t other;
      if (!rr_vrig_tx_destination(i, &other) || strcmp(other.profile, w->dest.profile)) {
         continue;
      }
      const struct rr_client_media_chan *channel = rrclient_media_tx_for_rx(other.rx_uuid);
      if (channel && !strcmp(channel->uuid, tx->uuid)) {
         return NULL;
      }
   }
   return tx;
}
static void vrig_tx_tick_connection(void *data) {
   vrig_tx_work_t *w = data;
   vrig_encoder_t *e = &vrig_encoders[w->slot];
   const struct rr_client_media_chan *tx = vrig_tx_ready(w);
   rrconn_t *conn = rrclient_connection_context();
   if (!tx) {
      audio_vrig_tx_reset(w->slot);
      return;
   }
   if (e->connection != conn || strcmp(e->channel, tx->uuid) || strcmp(e->codec, tx->codec) || e->stream != tx->stream) {
      audio_vrig_tx_reset(w->slot);
   }
   if (!w->pcm || w->frames != 320) {
      return;
   }
   if (!e->codec[0]) {
      g_snprintf(e->identity, sizeof(e->identity), "vrig-tx-%u", w->slot);
      g_strlcpy(e->codec, tx->codec, sizeof(e->codec));
      g_strlcpy(e->channel, tx->uuid, sizeof(e->channel));
      e->connection = conn;
      e->stream = tx->stream;
      if (fwdsp_codec_start_local(e->codec, true, e->identity) < 0) {
         audio_vrig_tx_reset(w->slot);
         return;
      }
   }
   if (!fwdsp_write_channel_samples(e->codec, true, e->identity, w->pcm, w->frames * sizeof(int16_t))) {
      audio_vrig_tx_reset(w->slot);
   }
}
void audio_vrig_tx_tick(unsigned slot, const int16_t *mono, size_t frames) {
   if (slot >= RR_SERCOM_VRIG_MAX) {
      return;
   }
   vrig_tx_work_t work = {.slot = slot, .pcm = mono, .frames = frames};
   if (!rr_vrig_tx_destination(slot, &work.dest)) {
      audio_vrig_tx_reset(slot);
      return;
   }
   rrconn_t *conn = rrclient_connection_find(work.dest.profile);
   if (!rrclient_connection_is_connected(conn)) {
      audio_vrig_tx_reset(slot);
      return;
   }
   rrclient_connection_dispatch(conn, vrig_tx_tick_connection, &work);
}
static void vrig_tx_encoded_connection(void *data) {
   vrig_tx_work_t *w = data;
   vrig_encoder_t *e = &vrig_encoders[w->slot];
   const struct rr_client_media_chan *tx = vrig_tx_ready(w);
   rrconn_t *conn = rrclient_connection_context();
   if (!tx || conn != e->connection || strcmp(tx->uuid, e->channel) || tx->stream != e->stream || strcmp(tx->codec, e->codec) || strcmp(w->codec, e->codec)) {
      return;
   }
   uint8_t *frame = NULL;
   int n = rr_binframe_frame(&frame, RR_BINFRAME_SUBSYS_AUDIO, w->codec, RR_BINFRAME_DIR_TX, tx->vfo, tx->rig, tx->stream, ++e->sequence, mono_us(), w->data,
                             w->len);
   if (n > 0) {
      rrclient_send_tx_audio_frame(conn, frame, (size_t)n, w->setup);
   }
   free(frame);
}
static void audio_vrig_encoded(const char *identity, const char codec[5], const void *data, size_t len, bool setup, void *unused) {
   (void)unused;
   bool room_handled = false;
   rr_roomtx_encoded(identity, codec, data, len, setup, &room_handled);
   if (room_handled) return;
   if (!identity || !data || !len || len > RR_BINFRAME_MAX_PAYLOAD) {
      return;
   }
   for (unsigned slot = 0; slot < RR_SERCOM_VRIG_MAX; slot++) {
      vrig_encoder_t *e = &vrig_encoders[slot];
      if (!e->identity[0] || strcmp(identity, e->identity) || strcmp(codec, e->codec)) {
         continue;
      }
      vrig_tx_work_t work = {.slot = slot, .codec = codec, .data = data, .len = len, .setup = setup};
      if (!rr_vrig_tx_destination(slot, &work.dest)) {
         return;
      }
      rrconn_t *conn = rrclient_connection_find(work.dest.profile);
      if (conn == e->connection && rrclient_connection_is_connected(conn)) {
         rrclient_connection_dispatch(conn, vrig_tx_encoded_connection, &work);
      }
      return;
   }
}
/* Core/media callbacks increment on successful transport queue acceptance.
 * GTK reads the total under the same lock; never count setup packets. */
G_LOCK_DEFINE_STATIC(tx_network_frame_stats);
static guint64 tx_network_frames_sent;
guint64 audio_tx_network_frames_sent(void) {
   G_LOCK(tx_network_frame_stats);
   guint64 frames = tx_network_frames_sent;
   G_UNLOCK(tx_network_frame_stats);
   return frames;
}

/* Modems share the existing encoder but not the microphone selection. TX audio is accepted only for the real selected TX radio while PTT is already asserted;
 * this function never requests or raises PTT. */
bool audio_modem_tx_allowed(const char *target) {
   if (!target || !*target || !tx_codec[0]) {
      return false;
   }
   const char *selected = rrclient_media_current_codec(true);

   if (!selected || strncmp(selected, tx_codec, 4)) {
      return false;
   }
   char vfo[2] = {vfo_state_get_active(), 0};

   /* A locally requested key is not enough; wait for the rig echo before feeding modem PCM to the encoder. */
   if (!vfo_state_get_bool(vfo, "cat.state.ptt", false)) {
      return false;
   }
   struct rrclient_rx_stream streams[64] = {0};
   size_t count = audio_rx_streams(streams, G_N_ELEMENTS(streams));

   for (size_t i = 0; i < count && i < G_N_ELEMENTS(streams); i++) {
      if (strcmp(streams[i].id, target) || !streams[i].active_tx || !rrclient_media_rx_is_active_tx(streams[i].uuid)) {
         continue;
      }

      return true;
   }

   return false;
}

bool audio_modem_tx_pcm(unsigned slot, const char *target, const int16_t *pcm, size_t frames) {
   if (!slot || slot > RR_LOCAL_MODEM_MAX || !pcm || !frames || frames > 4096 || !audio_modem_tx_allowed(target)) {
      return false;
   }
   char id[32];
   g_snprintf(id, sizeof(id), "modem%u.tx", slot);

   return tx_engine && rr_audio_engine_push(tx_engine, id, pcm, frames);
}

/* Common 16 kHz ingress for every configured microphone. The source ID,
 * channel width, and TX mixer are properties of the device, not the active
 * rig or focused chat room. */
static void audio_device_capture_lq_publish(rr_client_audio_device_t *ep,
                                            const void *samples, size_t bytes,
                                            unsigned channels) {
   if (!ep || !ep->capture || !samples || !bytes ||
       (channels != 1 && channels != 2) ||
       bytes % (channels * sizeof(int16_t)) ||
       audio_source_graph_muted(ep->id)) return;
   const size_t frames = bytes / (channels * sizeof(int16_t));
   const rr_pcm_stream_format_t format = {16000, channels, RR_PCM_S16LE};
   audio_pcm_publish_subscribers(ep->id, samples, frames, &format);
   if (ep == &primary_capture_device) {
      g_atomic_int_inc(&tx_diag_capture_lq);
   }
   /* The explicit graph controls mixing. A modem in another room must
    * not silently suppress this microphone's TX mixer cable. */
   if (!tx_engine) {
      return;
   }
   rr_audio_stream_status_t live = {0};
   if (!rr_audio_engine_stream_status(tx_engine, ep->id, &live) ||
       !mic_route_mask(live.route) || live.muted) {
      return;
   }
   const bool pushed = rr_audio_engine_push_pcm(tx_engine, ep->id, samples, frames);
   if (ep == &primary_capture_device) {
      g_atomic_int_inc(pushed ? &tx_diag_lq_push : &tx_diag_lq_reject);
   }
}
bool audio_utility_mic_src_bind(const char *id, unsigned rate, bool connected) {
   if (!id || !g_str_has_prefix(id, "proc.utility.") || strlen(id) >= sizeof(primary_mic_generator)) {
      return false;
   }
   if (!connected) {
      if (!strcmp(primary_mic_generator, id)) {
         rr_pcm_resampler_free(primary_mic_generator_src);
         primary_mic_generator_src = NULL;
         primary_mic_generator_rate = 0;
         primary_mic_generator[0] = 0;
         if (tx_engine) {
            rr_audio_engine_reset_stream(tx_engine, "local.dsp0.mic.lq");
         }
      }
      return true;
   }
   if (audio_primary_mic_width() != 1 || rate != audio_hq_capture_rate() ||
       (rate != 44100 && rate != 48000)) {
      Log(LOG_WARN, "audio.graph.rate",
          "The primary microphone resampler needs a mono source at its configured HQ clock");
      return false;
   }
   if (g_atomic_int_get(&primary_capture_device.rate16_input_connected) ||
       (primary_mic_generator[0] && strcmp(primary_mic_generator, id))) {
      Log(LOG_WARN, "audio.graph.rate",
          "Disconnect the existing microphone resampler input before patching %s", id);
      return false;
   }
   if (!strcmp(primary_mic_generator, id) && primary_mic_generator_src &&
       primary_mic_generator_rate == rate) {
      return true;
   }
   rr_pcm_resampler_t *fresh = rr_pcm_resampler_new(rate, 16000);
   if (!fresh) {
      return false;
   }
   rr_pcm_resampler_free(primary_mic_generator_src);
   primary_mic_generator_src = fresh;
   primary_mic_generator_rate = rate;
   g_strlcpy(primary_mic_generator, id, sizeof(primary_mic_generator));
   if (tx_engine) {
      rr_audio_engine_reset_stream(tx_engine, "local.dsp0.mic.lq");
   }
   return true;
}
void audio_utility_mic_src_feed(const char *id, const int16_t *pcm, size_t frames, unsigned rate) {
   if (!id || !pcm || !frames || strcmp(primary_mic_generator, id) ||
       !primary_mic_generator_src || rate != primary_mic_generator_rate ||
       rate != audio_hq_capture_rate() || audio_primary_mic_width() != 1 ||
       g_atomic_int_get(&primary_capture_device.rate16_input_connected) ||
       !(g_atomic_int_get(&primary_capture_device.rate16_output_connected) & 1) ||
       audio_source_graph_muted(id) ||
       audio_source_graph_muted("local.dsp0.mic.resample.lq")) {
      return;
   }
   for (size_t offset = 0; offset < frames; offset += 1024) {
      const size_t take = MIN(frames - offset, (size_t)1024);
      int16_t input[2048], output[2048], mono[1024];
      for (size_t i = 0; i < take; i++) {
         input[2 * i] = pcm[offset + i];
         input[2 * i + 1] = 0;
      }
      size_t produced = 0;
      if (!rr_pcm_resampler_process(primary_mic_generator_src, input, take,
                                    output, 1024, &produced) || produced > G_N_ELEMENTS(mono)) {
         return;
      }
      for (size_t i = 0; i < produced; i++) {
         mono[i] = output[2 * i];
      }
      if (produced) {
         audio_device_capture_lq_publish(&primary_capture_device, mono,
                                         produced * sizeof(*mono), 1);
      }
   }
}
static void rrclient_mic_capture(const char *name, const void *samples, size_t len, void *user_data) {
   (void)name;
   (void)user_data;
   audio_device_capture_lq_publish(&primary_capture_device, samples, len,
                                   audio_primary_mic_width());
}

/* Native device workers own only PCM. Capture is drained on core, where
 * mixer routes, modem policy and PTT state are already serialized. */
static void audio_extra_capture_native_pcm(const char *name, const void *pcm, size_t bytes, void *user);
/* Shared HQ publication for every physical microphone. A muted HQ pin
 * does not disable the independent LQ resampler branch. */
static void audio_device_capture_hq_publish(rr_client_audio_device_t *ep,
                                            const void *pcm, size_t bytes,
                                            unsigned channels) {
   if (!ep || !ep->capture || !pcm || !bytes ||
       (channels != 1 && channels != 2) ||
       bytes % (channels * sizeof(int16_t))) return;
   char hq[64];
   audio_extra_hq_name(ep->id, hq, sizeof(hq));
   if (ep == &primary_capture_device) {
      g_atomic_int_inc(&tx_diag_capture_hq);
   }
   if (audio_source_graph_muted(hq)) return;
   unsigned rate = ep->modem_hq_rate_hz;
   if (!rate) rate = audio_hq_capture_rate();
   const rr_pcm_stream_format_t format = {rate, channels, RR_PCM_S16LE};
   audio_pcm_publish_subscribers(hq, pcm,
                                 bytes / (channels * sizeof(int16_t)), &format);
}
/* One device-owned converter for native-rate capture -> 16 kHz PCM.
 * Both SRC edges must be present. The mono hardware channel maps to L only;
 * stereo hardware preserves distinct L/R channels and unwired channels are
 * zeroed before conversion, never borrowed from their sibling. */
static void audio_device_capture_native_pcm(rr_client_audio_device_t *ep,
                                            const void *samples, size_t bytes,
                                            unsigned channels) {
   if (!ep || !ep->capture || !samples || !bytes ||
       (channels != 1 && channels != 2) ||
       bytes % (channels * sizeof(int16_t))) return;
   if (ep == &primary_capture_device) {
      g_atomic_int_inc(&tx_diag_capture_native);
   }
   audio_device_capture_hq_publish(ep, samples, bytes, channels);
   const unsigned mask = (unsigned)(
      g_atomic_int_get(&ep->rate16_input_connected) &
      g_atomic_int_get(&ep->rate16_output_connected)) &
      (channels == 2 ? 3u : 1u);
   if (!mask || audio_source_graph_muted(ep->id)) {
      if (ep == &primary_capture_device) {
         g_atomic_int_inc(&tx_diag_src_blocked);
      }
      return;
   }
   const int16_t *pcm = samples;
   const size_t frames = bytes / (channels * sizeof(int16_t));
   for (size_t offset = 0; offset < frames; offset += 1024) {
      const size_t take = MIN(frames - offset, (size_t)1024);
      int16_t input[2048], output[2048], mono[1024];
      for (size_t i = 0; i < take; i++) {
         input[2 * i] = (mask & 1u) ? pcm[(offset + i) * channels] : 0;
         input[2 * i + 1] = (channels == 2 && (mask & 2u)) ?
                            pcm[(offset + i) * channels + 1] : 0;
      }
      size_t produced = 0;
      if (ep == &primary_capture_device) G_LOCK(primary_mic_src);
      const bool ok = ep->src16 &&
         rr_pcm_resampler_process(ep->src16, input, take, output, 1024,
                                  &produced);
      if (ep == &primary_capture_device) G_UNLOCK(primary_mic_src);
      if (!ok || produced > G_N_ELEMENTS(mono)) {
         Log(LOG_WARN, "audio.graph.rate", "Capture SRC failed for %s", ep->id);
         return;
      }
      if (!produced) continue;
      if (channels == 2) {
         audio_device_capture_lq_publish(ep, output,
                                         produced * 2 * sizeof(int16_t), 2);
      } else {
         for (size_t i = 0; i < produced; i++) mono[i] = output[2 * i];
         audio_device_capture_lq_publish(ep, mono,
                                         produced * sizeof(int16_t), 1);
      }
   }
}
static void rrclient_mic_capture_native(const char *name, const void *samples,
                                        size_t length, void *user) {
   (void)name;
   rr_client_audio_device_t *ep = user ? user : &primary_capture_device;
   /* Width belongs to the opened endpoint, never to a global mic
    * selection. The same native callback serves dsp0 and every dspN. */
   unsigned width = ep->capture_channels;
   if (!width) width = ep == &primary_capture_device ? audio_primary_mic_width() : 1u;
   audio_device_capture_native_pcm(ep, samples, length, width);
}
static void audio_native_capture_feed(const int16_t *pcm, size_t frames, void *user) {
   rr_client_audio_device_t *ep = user;
   if (!ep || !ep->capture || !ep->capture_channels) return;
   rrclient_mic_capture_native(ep->id, pcm,
                               frames * ep->capture_channels * sizeof(*pcm), ep);
}
static void audio_native_hq_feed(const int16_t *pcm, size_t frames, void *unused) {
   (void)unused;
   audio_device_capture_hq_publish(&primary_capture_device, pcm, frames * sizeof(*pcm), 1);
}
static gboolean audio_native_pcm_tick(gpointer unused) {
   (void)unused;
   audio_source_mute_refresh_cv();
   audio_cv_tick();
   rrclient_ic_runtime_cv_tick(); /* same core reactor; only saved NUMBER wires */
   /* Keep every physical sink gate current as compact/logic CV changes.
    * This is the core timer, never the real-time device callback. */
   audio_speaker_mute_poll();
   if (primary_capture_device.native_endpoint) {
      tx_diag_capture_ticks++;
      tx_diag_capture_drained += (unsigned)rr_audio_host_endpoint_drain(
         primary_capture_device.native_endpoint, audio_native_capture_feed,
         &primary_capture_device, 8);
   }
   if (primary_native_hq) {
      rr_audio_host_endpoint_drain(primary_native_hq, audio_native_hq_feed, NULL, 8);
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture && ep->native_endpoint) {
         rr_audio_host_endpoint_drain(ep->native_endpoint, audio_native_capture_feed, ep, 8);
      }
   }
   return G_SOURCE_CONTINUE;
}
static void audio_primary_native_capture_stop(void) {
   audio_device_native_close(&primary_capture_device, NULL);
}
/* Native playback uses the selected device clock where possible:
 * 16k sources then need one SRC directly to 44.1 or 48k, not a redundant
 * 16->48->44.1 chain. An already-running mixer keeps its immutable rate
 * until recreated, even if the device preference is changed live. */
static uint32_t audio_hq_device_rate(void);
static uint32_t audio_hq_output_rate(void) {
   return hq_engine ? rr_audio_engine_sample_rate(hq_engine) : audio_hq_device_rate();
}
static uint32_t audio_hq_device_rate(void) {
   const char *rate = cfg_get("audio.playback-rate");
   if (!rate || !strcmp(rate, "auto") || !strcmp(rate, "48000")) {
      return 48000;
   }
   if (!strcmp(rate, "44100")) {
      return 44100;
   }
   Log(LOG_WARN, "audio", "Invalid audio.playback-rate=%s (using 48000)", rate);
   return 48000;
}

static unsigned audio_hq_capture_rate(void) {
   const char *setting = cfg_get("audio.capture-rate");

   if (!setting || !strcmp(setting, "auto") || !strcmp(setting, "48000")) {
      return 48000;
   }

   if (!strcmp(setting, "44100")) {
      return 44100;
   }
   Log(LOG_WARN, "audio", "Invalid audio.capture-rate=%s (using 48000)", setting);

   return 48000;
}

/* Legacy config-file pipelines stay authoritative unless the operator explicitly enables recipe generation. Both use identical fwdsp workers. */
static char *audio_client_pipeline_recipe(bool capture) {
   const char *mode = cfg_get("audio.pipeline-mode");
   const bool pulse_default = capture && audio_primary_capture_selected();
   if (!pulse_default && (!mode || g_ascii_strcasecmp(mode, "generated"))) {
      if (!capture) {
         g_mutex_lock(&rx_sink_lock);
         rx_sink_channels = 2;
         rx_sink_left_channel = 0;
         rx_sink_right_channel = 1;
         g_mutex_unlock(&rx_sink_lock);
      }
      return NULL;
   }
   unsigned channels = 2, left = 0, right = 1;
   if (!capture) {
      int width = cfg_get_int("audio.playback-channels", 2);
      int pin_left = cfg_get_int("audio.playback-left-channel", 0);
      int pin_right = cfg_get_int("audio.playback-right-channel", 1);
      if ((width != 2 && width != 4 && width != 6 && width != 8) || pin_left < 0 || pin_right < 0 || pin_left >= width || pin_right >= width) {
         Log(LOG_WARN, "audio.device", "Invalid client speaker channels %d, L=%d R=%d; using stereo", width, pin_left, pin_right);
      } else {
         channels = (unsigned)width;
         left = (unsigned)pin_left;
         right = (unsigned)pin_right;
      }
   }
   /* The device picker stores ALSA sources as alsa:<id>, avoiding
    * collisions with Pulse names. Strip that UI prefix when invoking the
    * ALSA GStreamer backend rather than passing it to pulsesrc. */
   const char *configured_device = capture ? audio_graph_default_capture() : "pulse:default";
   const char *host_device = audio_fwdsp_device(configured_device);
   rr_pipeline_recipe_t recipe = {.backend = audio_fwdsp_backend(configured_device),
                                  .endpoint = capture         ? RR_PIPELINE_CAPTURE_NATIVE_MONO
                                              : channels == 2 ? RR_PIPELINE_PLAYBACK_STEREO
                                                              : RR_PIPELINE_PLAYBACK_MULTICHANNEL,
                                  .pcm_rate_hz = capture ? audio_hq_capture_rate() : audio_hq_output_rate(),
                                  .device_rate_hz = capture ? audio_hq_capture_rate() : audio_hq_device_rate(),
                                  .channels = channels,
                                  .device = pulse_default ? NULL : host_device};
   char *description = rr_pipeline_recipe_compile(&recipe);
   if (!capture) {
      g_mutex_lock(&rx_sink_lock);
      rx_sink_channels = description ? channels : 2;
      rx_sink_left_channel = description ? left : 0;
      rx_sink_right_channel = description ? right : 1;
      g_mutex_unlock(&rx_sink_lock);
   }

   if (!description) {
      Log(LOG_WARN, "audio.pipeline", "Invalid generated %s recipe; using configured pipeline instead", capture ? "capture" : "playback");
   }

   return description;
}

/* Restored control-widget values belong to the processor that owns the effect. Replay them whenever an endpoint is spawned, including after crashes/retries.
 * This does not change the configured launch pipeline. */
static void audio_restore_effect_parameters(const char *worker) {
   char *ids = rrclient_database_setting_get("audio.controls.ids");

   if (!ids || !*ids) {
      g_free(ids);

      return;
   }
   gchar **list = g_strsplit(ids, ",", 128);

   for (guint i = 0; list[i]; i++) {
      if (!g_uuid_string_is_valid(list[i])) {
         continue;
      }
      char *prefix = g_strdup_printf("audio.control.%s.", list[i]);
      char *key = g_strconcat(prefix, "worker", NULL);
      char *target = rrclient_database_setting_get(key);
      g_free(key);

      key = g_strconcat(prefix, "element", NULL);
      char *element = rrclient_database_setting_get(key);
      g_free(key);
      key = g_strconcat(prefix, "property", NULL);
      char *property = rrclient_database_setting_get(key);
      g_free(key);
      key = g_strconcat(prefix, "value", NULL);
      char *value = rrclient_database_setting_get(key);
      g_free(key);
      key = g_strconcat(prefix, "kind", NULL);
      char *kind = rrclient_database_setting_get(key);
      g_free(key);
      key = g_strconcat(prefix, "selected-string", NULL);
      char *selected_string = rrclient_database_setting_get(key);
      g_free(key);
      char host[64] = {0}, stage[128] = {0};
      audio_lv2_property_target(target, element, host, sizeof(host), stage, sizeof(stage));
      if (g_strcmp0(host, worker)) {
         g_free(element);
         g_free(property);
         g_free(value);
         g_free(kind);
         g_free(selected_string);
         g_free(target);
         g_free(prefix);
         continue;
      }

      if (element && *element && property && *property && !g_strcmp0(kind, "enum") && selected_string && *selected_string) {
         fwdsp_processor_set_property_string(worker, stage, property, selected_string);
      } else if (element && *element && property && *property && value && *value) {
         char *end = NULL;
         double setting = g_ascii_strtod(value, &end);

         if (end != value && !*end && isfinite(setting)) {
            fwdsp_processor_set_property(worker, stage, property, setting);
         }
      }
      g_free(element);
      g_free(property);
      g_free(value);
      g_free(kind);
      g_free(selected_string);
      g_free(target);
      g_free(prefix);
   }

   g_strfreev(list);
   g_free(ids);
}

/* A pre-picker configuration with "default" did not explicitly select a
 * microphone. Respect that on upgrade even when custom pipeline mode was saved. */
static bool audio_primary_capture_selected(void) {
   /* No explicit capture cards: expose the Pulse default capture source,
    * but never auto-wire it to a TX mixer or PTT. */
   return !audio_graph_devices_selected(true);
}
/* Soundcards advertise distinct 16 kHz compatibility and native-rate
 * RX-only capture pins; these are actual different PCM clocks. */
unsigned audio_modem_capture_source_rate(const char *source) {
   if (!source || !*source) {
      return 0;
   }
   /* A switch SPARE is an already registered, stable mono PCM outlet,
    * even when no frames have arrived. Do not require the generic stream
    * inspector to observe audio before letting a modem patch its input.
    * Only active Z switches with valid outlet identities are providers. */
   unsigned switch_slot = 0, switch_output = 0;
   char trailing = 0;
   rr_audio_utility_info_t switch_info = {0};
   if (sscanf(source, "proc.utility.%u.N%u%c",
              &switch_slot, &switch_output, &trailing) == 2 &&
       switch_output >= 1 && switch_output <= RR_AUDIO_SWITCH_OUTPUT_MAX &&
       rr_audio_utility_get(switch_slot, &switch_info) &&
       switch_info.kind == 'Z')
      return switch_info.rate_hz;
   /* Two mono A/B switches can tap the separate channels of the HQ
    * stereo mixer without resampling or collapsing L/R together. */
   if (!strcmp(source, "local.mix.rx.hq.L") ||
       !strcmp(source, "local.mix.rx.hq.R"))
      return audio_hq_output_rate();
   if (audio_primary_capture_selected()) {
      if (!strcmp(source, "local.dsp0.mic.lq")) {
         return 16000;
      }
      if (!strcmp(source, "local.dsp0.mic.hq")) {
         return audio_hq_capture_rate();
      }
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      const rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) {
         continue;
      }
      if (!strcmp(source, ep->id)) {
         return 16000;
      }
      char hq[64];
      audio_extra_hq_name(ep->id, hq, sizeof(hq));
      if (!strcmp(source, hq)) {
         return audio_hq_capture_rate();
      }
   }
   /* Remote SDR and processed PCM streams have their own source clocks.
    * A worker's native-rate capability applies equally to those sources. */
   rr_audio_engine_t *engine = audio_stream_engine(source);
   rr_pcm_stream_format_t fmt = {0};
   if (engine && rr_audio_engine_stream_format(engine, source, &fmt) &&
       fmt.channels == 1 && fmt.format == RR_PCM_S16LE)
      return fmt.sample_rate_hz;
   return 0;
}
size_t audio_modem_capture_sources(char out[][64], size_t capacity) {
   if (!out || !capacity) {
      return 0;
   }
   size_t n = 0;
   if (audio_primary_capture_selected()) {
      if (n < capacity) {
         g_strlcpy(out[n++], "local.dsp0.mic.lq", 64);
      }
      if (n < capacity) {
         g_strlcpy(out[n++], "local.dsp0.mic.hq", 64);
      }
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      const rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) {
         continue;
      }
      if (n < capacity) {
         g_strlcpy(out[n++], ep->id, 64);
      }
      if (n < capacity) {
         audio_extra_hq_name(ep->id, out[n++], 64);
      }
   }
   return n;
}
/* The existing 16 kHz voice path is left untouched. Native modem capture is
 * a separate on-demand RX worker because the fwdsp capture ABI currently
 * exposes just one PCM format per endpoint. Never run it without a modem. */
static char *audio_modem_hq_capture_recipe(const char *device) {
   if (!device || !*device || !strcmp(device, "none")) {
      return NULL;
   }
   unsigned rate = audio_hq_capture_rate();
   if (audio_synthetic_source(device)) {
      return g_strdup_printf("audiotestsrc is-live=true do-timestamp=true wave=%s %s ! "
                             "audioconvert ! audioresample ! "
                             "audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "
                             "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
                             "appsink name=processor-sink emit-signals=false sync=false max-buffers=5 drop=true",
                             !strcmp(device, "src.pink") ? "pink-noise" : "sine",
                             !strcmp(device, "src.tone660") ? "freq=660"
                             : !strcmp(device, "src.tone")  ? "freq=600"
                                                            : "",
                             rate);
   }
   const rr_pipeline_recipe_t spec = {.endpoint = RR_PIPELINE_CAPTURE_MONO,
                                      .pcm_rate_hz = rate,
                                      .device_rate_hz = rate,
                                      .backend = audio_fwdsp_backend(device),
                                      .device = audio_fwdsp_device(device)};
   return rr_pipeline_recipe_compile(&spec);
}

static bool audio_client_playback_start(void) {
   /* This is a hardware sink, not a harmless mixer tap. Never open it for
    * an unwired route, including at startup or during retry/reconfigure. */
   if (!g_atomic_int_get(&hq_primary_connected) ||
       !audio_primary_playback_enabled()) return false;
   /* The dsp0 path is exclusively the system-default Pulse/PipeWire
    * stream. Explicit selections have independent physical device blocks. */
   const char *device = "pulse:default";
   g_strlcpy(primary_playback_device.device, device,
             sizeof(primary_playback_device.device));
   char *generated = rr_pipeline_recipe_compile(&(rr_pipeline_recipe_t){
      .backend = RR_PIPELINE_BACKEND_PULSE,
      .endpoint = RR_PIPELINE_PLAYBACK_STEREO,
      .pcm_rate_hz = audio_hq_output_rate(),
      .device_rate_hz = audio_hq_device_rate(),
      .channels = 2,
      .device = NULL
   });
   char *custom = rrclient_database_setting_get(
      "audio.graph.device.local.dsp0.speaker.hq.pipeline");
   const char *pipeline = custom && *custom ? custom : generated;
   if (!pipeline) {
      Log(LOG_WARN, "audio.playback", "Cannot prepare Pulse/PipeWire default playback");
      g_free(generated);
      g_free(custom);
      return false;
   }
   bool ok = fwdsp_audio_playback_start_rate("local.dsp0.speaker.hq", pipeline, audio_hq_output_rate());

   if (ok) {
      audio_restore_effect_parameters("local.dsp0.speaker.hq");
   }
   g_free(generated);
   g_free(custom);

   return ok;
}

/* Additional microphones use the same device-owned native PCM executor. */
static void audio_extra_capture_native_pcm(const char *name, const void *pcm,
                                           size_t bytes, void *user) {
   (void)name;
   audio_device_capture_native_pcm(user, pcm, bytes, 1);
}
static char *audio_device_mixer_id(const rr_client_audio_device_t *ep) {
   return rr_client_speaker_mixer_id(ep->id);
}
static char *audio_device_mixer_key(const rr_client_audio_device_t *ep) {
   return g_strdup_printf("audio.graph.device.%s.mixer", ep->id);
}
static char *audio_device_mixer_rate_key(const rr_client_audio_device_t *ep) {
   return g_strdup_printf("audio.graph.device.%s.mixer-rate", ep->id);
}
static unsigned audio_device_mixer_rate(rr_client_audio_device_t *ep) {
   if (ep->mixer_rate_hz == 16000 || ep->mixer_rate_hz == 44100 || ep->mixer_rate_hz == 48000) {
      return ep->mixer_rate_hz;
   }
   char *key = audio_device_mixer_rate_key(ep);
   char *saved = rrclient_database_setting_get(key);
   unsigned rate = saved ? (unsigned)g_ascii_strtoull(saved, NULL, 10) : 0;
   g_free(saved);
   g_free(key);
   if (rate != 16000 && rate != 44100 && rate != 48000) {
      rate = audio_hq_output_rate();
   }
   ep->mixer_rate_hz = rate;
   return rate;
}

static char *audio_device_route_key(const rr_client_audio_device_t *ep, const char *source) {
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, source, -1);
   char *key = g_strdup_printf("audio.graph.device.%s.source.%.24s", ep->id, hash);
   g_free(hash);
   return key;
}
static void audio_extra_route_restore(const char *key, const char *value, void *user) {
   (void)key;
   rr_client_audio_device_t *ep = user;
   if (!ep || !value || !value[0] || value[1] != ':' || !strchr("LRS", value[0]) || !value[2] || strlen(value + 2) >= 64) {
      return;
   }
   if (!ep->sources) {
      ep->sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   }
   g_hash_table_replace(ep->sources, g_strdup(value + 2), GINT_TO_POINTER((gint)value[0]));
}
static void audio_extra_mixer_pcm(const int16_t *pcm, size_t frames, void *user) {
   rr_client_audio_device_t *ep = user;
   if (!ep || !ep->sink_lock_ready || !pcm || !frames) {
      return;
   }
   rr_recordings_push_source(ep->id, ep->mixer_rate_hz, pcm, frames);
   /* Silence only the physical endpoint, after recording/fanout.
    * Keep the device clock advancing even for unusually large buffers.
    * The silence buffer is immutable and never allocated on the audio path. */
   static const int16_t silence[960u * 2u] = {0};
   const bool muted = g_atomic_int_get(&ep->speaker_muted) != 0;
   g_mutex_lock(&ep->sink_lock);
   size_t offset = 0;
   while (offset < frames) {
      const size_t chunk = muted ? MIN(frames - offset, 960u) : frames;
      const int16_t *samples = muted ? silence : pcm;
      if (ep->native_endpoint) {
         (void)rr_audio_host_endpoint_submit(ep->native_endpoint, samples, chunk);
      } else if (ep->sink_fd >= 0 &&
                 !fwdsp_pcm_write_fd(ep->sink_fd, samples, chunk * 2u * sizeof(int16_t))) {
         close(ep->sink_fd);
         ep->sink_fd = -1;
         break;
      }
      offset += chunk;
      if (!muted) {
         break;
      }
   }
   g_mutex_unlock(&ep->sink_lock);
}
/* Every capture consumer contributes demand, but no consumer may bypass
 * the explicit native-to-LQ converter cables. */
static bool audio_device_capture_wanted(const rr_client_audio_device_t *ep) {
   if (!ep || !ep->capture) return false;
   char hq[64];
   audio_extra_hq_name(ep->id, hq, sizeof(hq));
   return (audio_extra_rate16_wired(ep) &&
           (g_atomic_int_get(&ep->route_mask) != 0 ||
            rr_local_modem_source_wants(ep->id) ||
            rr_audio_utility_wants(ep->id) ||
            audio_lv2_wants(ep->id) ||
            rr_roomtx_wants_source(ep->id))) ||
          rr_local_modem_source_wants(hq) ||
          rr_audio_utility_wants(hq) ||
          audio_lv2_wants(hq) ||
          rr_roomtx_wants_source(hq);
}
static bool audio_extra_activate(rr_client_audio_device_t *ep) {
   if (!ep || (ep->capture && ep->capture_failed)) {
      return false;
   }
   bool connected = ep->capture ? audio_device_capture_wanted(ep)
                                 : (ep->mixer && ep->sources && g_hash_table_size(ep->sources) > 0);
   if (!connected) {
      return false;
   }
   if (ep->started) {
      return true;
   }
   const char *backend = NULL, *name = NULL;
   if (ep->capture) {
      ep->src16 = rr_pcm_resampler_new(audio_hq_capture_rate(), 16000);
      if (!ep->src16) return false;
      ep->modem_hq_rate_hz = audio_hq_capture_rate();
      ep->native_capture = true;
   }
   if (!ep->custom_pipeline && audio_native_device(ep->device, &backend, &name)) {
      if (!rr_audio_host_available(backend)) {
         Log(LOG_WARN, "audio.device", "Missing %s device backend for %s", backend, ep->device);
         if (ep->capture) {
            ep->capture_failed = true;
         }
         rr_pcm_resampler_free(ep->src16);
         ep->src16 = NULL;
         ep->native_capture = false;
         return false;
      }
      ep->native_endpoint = audio_device_native_open(ep, backend, name,
         ep->capture ? audio_hq_capture_rate() : audio_device_mixer_rate(ep),
         ep->capture ? 1u : 2u);
      ep->started = ep->native_endpoint != NULL;
      if (!ep->started && ep->capture) {
         ep->capture_failed = true;
      }
      if (!ep->started) {
         rr_pcm_resampler_free(ep->src16);
         ep->src16 = NULL;
         ep->native_capture = false;
      }
      return ep->started;
   }
   if (!ep->pipeline || !*ep->pipeline) {
      rr_pcm_resampler_free(ep->src16);
      ep->src16 = NULL;
      ep->native_capture = false;
      return false;
   }
   ep->started = ep->capture ? fwdsp_audio_capture_start_rate(ep->id, ep->pipeline, audio_hq_capture_rate(), audio_extra_capture_native_pcm, ep)
                             : fwdsp_audio_playback_start_rate(ep->id, ep->pipeline, audio_device_mixer_rate(ep));
   if (ep->started && !ep->capture && ep->sink_lock_ready) {
      int fd = fwdsp_processor_dup_input(ep->id);
      g_mutex_lock(&ep->sink_lock);
      if (ep->sink_fd < 0) {
         ep->sink_fd = fd;
      } else if (fd >= 0) {
         close(fd);
      }
      g_mutex_unlock(&ep->sink_lock);
   }
   if (!ep->started && ep->capture) {
      ep->capture_failed = true;
      rr_pcm_resampler_free(ep->src16);
      ep->src16 = NULL;
      ep->native_capture = false;
   }
   return ep->started;
}
static void audio_extra_deactivate(rr_client_audio_device_t *ep) {
   if (!ep || !ep->started) {
      return;
   }
   if (ep->native_endpoint) {
      audio_device_native_close(ep, ep->sink_lock_ready ? &ep->sink_lock : NULL);
      ep->started = false;
      rr_pcm_resampler_free(ep->src16);
      ep->src16 = NULL;
      ep->native_capture = false;
      ep->modem_hq_shared = false;
      ep->modem_hq_started = false;
      return;
   }
   if (ep->sink_lock_ready) {
      g_mutex_lock(&ep->sink_lock);
      if (ep->sink_fd >= 0) {
         close(ep->sink_fd);
         ep->sink_fd = -1;
      }
      g_mutex_unlock(&ep->sink_lock);
   }
   fwdsp_processor_stop(ep->id);
   ep->started = false;
   rr_pcm_resampler_free(ep->src16);
   ep->src16 = NULL;
   ep->native_capture = false;
   ep->modem_hq_shared = false;
   ep->modem_hq_started = false;
}
static bool audio_extra_mixer_enable(rr_client_audio_device_t *ep) {
   if (!ep || ep->capture) {
      return false;
   }
   if (ep->mixer) {
      return true;
   }
   if (!ep->sink_lock_ready) {
      g_mutex_init(&ep->sink_lock);
      ep->sink_lock_ready = true;
      ep->sink_fd = -1;
   }
   rr_audio_engine_t *engine = rr_audio_engine_new_rate(audio_device_mixer_rate(ep), audio_extra_mixer_pcm, ep);
   if (!engine) {
      return false;
   }
   if (ep->sources) {
      GHashTableIter iter;
      gpointer key, value;
      const rr_pcm_stream_format_t legacy = {16000, 1, RR_PCM_S16LE};
      g_hash_table_iter_init(&iter, ep->sources);
      while (g_hash_table_iter_next(&iter, &key, &value)) {
         rr_pcm_stream_format_t format = legacy;
         rr_audio_engine_t *owner = audio_stream_engine((const char *)key);
         if (!strcmp((const char *)key,"local.mix.rx.hq"))
            format=(rr_pcm_stream_format_t){audio_hq_output_rate(),2,RR_PCM_S16LE};
         else if (!strcmp((const char *)key, RECORDING_PLAYBACK_ID))
            format.channels = 2;
         else if (owner)
            rr_audio_engine_stream_format(owner, (const char *)key, &format);
         if (rr_audio_engine_add_stream_format(engine, key, &format)) {
            rr_audio_engine_route(engine, key, (char)GPOINTER_TO_INT(value));
         }
      }
   }
   char *mix_id = audio_device_mixer_id(ep);
   for (unsigned ch = 0; ch < 2; ch++) {
      char *key = g_strdup_printf("audio.graph.port.%s.%c", mix_id, ch ? 'R' : 'L');
      char *saved = rrclient_database_setting_get(key);
      if (saved) {
         char *end = NULL;
         double gain = g_ascii_strtod(saved, &end);
         if (end != saved && !*end && isfinite(gain) && gain >= -60. && gain <= 12.) {
            rr_audio_engine_port_gain(engine, false, ch, gain);
         }
      }
      g_free(saved);
      g_free(key);
      /* Speaker sink faders are separate from the per-mixer port trims. */
      key = g_strdup_printf("audio.graph.port.%s.%c", ep->id,
                            ch ? 'R' : 'L');
      saved = rrclient_database_setting_get(key);
      if (saved) {
         char *end = NULL;
         double gain = g_ascii_strtod(saved, &end);
         if (end != saved && !*end && isfinite(gain) &&
             gain >= -60. && gain <= 12.)
            rr_audio_engine_port_gain(engine, true, ch, gain);
      }
      g_free(saved);
      g_free(key);
   }
   g_free(mix_id);
   if (!rr_audio_engine_start(engine)) {
      rr_audio_engine_free(engine);
      return false;
   }
   ep->mixer = engine;
   /* A newly created mixer has no input and must not open a sound card.
    * Restored, connected mixers activate their endpoint on demand. */
   audio_extra_activate(ep);
   return true;
}
static void audio_extra_mixer_disable(rr_client_audio_device_t *ep) {
   if (!ep || !ep->mixer) {
      return;
   }
   audio_extra_deactivate(ep);
   g_mutex_lock(&rx_sink_lock);
   rr_audio_engine_free(ep->mixer);
   ep->mixer = NULL;
   g_mutex_unlock(&rx_sink_lock);
   if (ep->sink_lock_ready) {
      g_mutex_lock(&ep->sink_lock);
      if (ep->sink_fd >= 0) {
         close(ep->sink_fd);
         ep->sink_fd = -1;
      }
      g_mutex_unlock(&ep->sink_lock);
   }
}
/* Canonical IDs for each secondary device: the 16k capture endpoint and
 * native-rate input have sibling IDs, never a .lq.hq suffix. */
static void audio_extra_hq_name(const char *id, char *out, size_t size) {
   g_strlcpy(out, id, size);
   char *suffix = g_strrstr(out, ".lq");
   if (suffix && !strcmp(suffix, ".lq"))
      g_strlcpy(suffix, ".hq", size - (size_t)(suffix - out));
   else
      g_strlcat(out, ".hq", size);
}
static void audio_extra_resampler_name(const char *id, char *out, size_t size) {
   g_strlcpy(out, id, size);
   char *suffix = g_strrstr(out, ".lq");
   if (suffix && !strcmp(suffix, ".lq"))
      g_strlcpy(suffix, ".resample.lq", size - (size_t)(suffix - out));
   else
      g_strlcat(out, ".resample.lq", size);
}
/* Reserve IDs by configured endpoint identity, not enumeration position.
 * Never recycle a reservation: disconnected hardware may return later. */
static unsigned audio_device_stable_slot(const char *device, bool capture,
                                         unsigned preferred) {
   char *identity = g_strdup_printf("%s:%s", capture ? "capture" : "playback", device);
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
   char *key = g_strdup_printf("audio.device.identity.%s.slot", hash);
   char *saved = rrclient_database_setting_get(key);
   unsigned slot = 0;
   if (saved && *saved) {
      char *end = NULL;
      guint64 value = g_ascii_strtoull(saved, &end, 10);
      if (end && !*end && value > 0 && value < G_MAXUINT)
         slot = (unsigned)value;
      /* Invalid or inconsistent persisted identity must fail closed. */
      if (slot) {
         char *owner_key = g_strdup_printf("audio.device.slot.%u.owner", slot);
         char *owner = rrclient_database_setting_get(owner_key);
         if (g_strcmp0(owner, identity)) slot = 0;
         g_free(owner);
         g_free(owner_key);
      }
   }
   if (!slot) {
      /* A stale identity -> slot setting can survive a failed migration or
       * partially written reservation. Do not make its selected sound card
       * disappear from the graph forever. Never steal a different owner's
       * slot; assign a new stable slot and persist both halves of the map. */
      if (saved && *saved) {
         Log(LOG_WARN, "audio.device",
             "Saved sound-card slot is inconsistent; rebuilding reservation for %s",
             identity);
      }
      for (unsigned candidate = preferred; candidate && candidate < G_MAXUINT; candidate++) {
         char *owner_key = g_strdup_printf("audio.device.slot.%u.owner", candidate);
         char *owner = rrclient_database_setting_get(owner_key);
         bool available = !owner || !*owner;
         bool ours = owner && !strcmp(owner, identity);
         g_free(owner);
         if (available || ours) {
            char number[32];
            g_snprintf(number, sizeof(number), "%u", candidate);
            if ((ours || rrclient_database_setting_set(owner_key, identity)) &&
                rrclient_database_setting_set(key, number)) {
               slot = candidate;
               g_free(owner_key);
               break;
            }
         }
         g_free(owner_key);
      }
   }
   g_free(saved);
   g_free(key);
   g_free(hash);
   g_free(identity);
   return slot;
}
static void audio_extra_start(void) {
   /* Shared with rrserver: exactly the same parsing, deduplication,
    * stable device ordering and primary/secondary rules. Only the runtime
    * endpoint factory differs. Never move the active callback userdata. */
   GPtrArray *selected = rr_audio_route_devices_collect(audio_graph_devices_list(true), audio_graph_devices_list(false), audio_graph_default_capture(),
                                                        NULL);
   if (!selected) {
      return;
   }
   extra_audio_capacity = selected->len;
   extra_audio = extra_audio_capacity ? g_new0(rr_client_audio_device_t, extra_audio_capacity) : NULL;
   for (guint i = 0; i < selected->len; i++) {
      const rr_audio_route_device_selection_t *choice = g_ptr_array_index(selected, i);
      if (choice->primary) {
         continue;
      }
      const char *device = choice->name;
      const gboolean capture = choice->capture;
      if (strlen(device) >= sizeof(extra_audio[0].device)) {
         continue;
      }
      const unsigned slot = audio_device_stable_slot(device, capture, i + 1u);
      if (!slot) {
         Log(LOG_WARN, "audio.device", "Cannot reserve stable graph identity for %s", device);
         continue;
      }
      char id[64];
      g_snprintf(id, sizeof(id), "local.dsp%u.%s.%s",
                 slot, capture ? "mic" : "speaker", capture ? "lq" : "hq");
      bool duplicate = false;
      for (unsigned j = 0; j < extra_audio_count; j++) {
         if (!strcmp(extra_audio[j].id, id)) {
            duplicate = true;
            break;
         }
      }
      if (duplicate) {
         continue;
      }
      if (extra_audio_count >= extra_audio_capacity) {
         continue;
      }
      rr_client_audio_device_t *ep = &extra_audio[extra_audio_count++];
      g_strlcpy(ep->id, id, sizeof(ep->id));
      g_strlcpy(ep->device, device, sizeof(ep->device));
      ep->capture = capture;
      ep->sink_fd = -1;
      if (!ep->capture) {
         char *key = audio_mute_key(ep->id);
         char *controller = rrclient_database_setting_get(key);
         g_strlcpy(ep->speaker_mute_controller, controller ? controller : "",
                   sizeof(ep->speaker_mute_controller));
         g_atomic_int_set(&ep->speaker_muted,
                          audio_mute_control_active(ep->speaker_mute_controller));
         g_free(controller);
         g_free(key);
      }
      if (ep->capture) {
         /* A newly selected card starts with both SRC edges disconnected. */
         char *input_key = g_strdup_printf("audio.graph.device.%s.rate16.input", ep->id);
         char *output_key = g_strdup_printf("audio.graph.device.%s.rate16.output", ep->id);
         char *input_saved = rrclient_database_setting_get(input_key);
         char *output_saved = rrclient_database_setting_get(output_key);
         g_atomic_int_set(&ep->rate16_input_connected,
            input_saved && (!g_ascii_strcasecmp(input_saved, "true") || !strcmp(input_saved, "1")));
         g_atomic_int_set(&ep->rate16_output_connected,
            output_saved && (!g_ascii_strcasecmp(output_saved, "true") || !strcmp(output_saved, "1")));
         g_free(input_key);
         g_free(output_key);
         g_free(input_saved);
         g_free(output_saved);
         char *key = g_strdup_printf("audio.graph.device.%s.route", ep->id);
         char *saved = rrclient_database_setting_get(key);
         gint mask = saved && saved[0] ? mic_route_mask(saved[0]) : 0;
         g_atomic_int_set(&ep->route_mask, mask);
         g_free(saved);
         g_free(key);
      }
      char *recipe = NULL;
      if (ep->capture && audio_synthetic_source(device)) {
         recipe = g_strdup_printf("audiotestsrc is-live=true do-timestamp=true wave=%s %s ! "
                                  "audioconvert ! audioresample ! "
                                  "audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "
                                  "queue max-size-buffers=8 leaky=downstream ! "
                                  "appsink name=processor-sink emit-signals=false sync=false max-buffers=5 drop=true",
                                  !strcmp(device, "src.pink") ? "pink-noise" : "sine",
                                  !strcmp(device, "src.tone660") ? "freq=660"
                                  : !strcmp(device, "src.tone")  ? "freq=600"
                                                                 : "",
                                  audio_hq_capture_rate());
      } else {
         rr_pipeline_recipe_t spec = {.endpoint = ep->capture ? RR_PIPELINE_CAPTURE_NATIVE_MONO : RR_PIPELINE_PLAYBACK_STEREO,
                                      .device_rate_hz = ep->capture ? audio_hq_capture_rate() : audio_hq_device_rate(),
                                      .pcm_rate_hz = ep->capture ? audio_hq_capture_rate() : audio_hq_output_rate(),
                                      .backend = audio_fwdsp_backend(device),
                                      .device = audio_fwdsp_device(device)};
         recipe = rr_pipeline_recipe_compile(&spec);
      }
      /* The selected physical endpoint owns its pipeline, independent of
       * dsp0 or any other capture/playback device. A custom recipe never
       * changes physical graph cables or generates TX connections. */
      char *pipeline_key = g_strdup_printf("audio.graph.device.%s.pipeline", ep->id);
      char *custom = rrclient_database_setting_get(pipeline_key);
      ep->custom_pipeline = custom && *custom;
      ep->pipeline = ep->custom_pipeline ? g_strdup(custom) :
                     recipe ? g_strdup(recipe) : NULL;
      if (custom && *custom)
         Log(LOG_INFO, "audio.device", "Using device-scoped pipeline for %s", ep->id);
      if (!ep->pipeline)
         Log(LOG_WARN, "audio.device", "Unable to construct pipeline for %s", ep->device);
      g_free(custom);
      g_free(pipeline_key);
      if (!ep->capture) {
         char *prefix = g_strdup_printf("audio.graph.device.%s.source.", ep->id);
         rrclient_database_setting_foreach_prefix(prefix, audio_extra_route_restore, ep);
         g_free(prefix);
         char *key = audio_device_mixer_key(ep);
         char *saved = rrclient_database_setting_get(key);
         /* Selected speakers own their DSP mixer even when idle. No PCM
          * source is connected automatically, and a persisted explicit
          * disabled setting remains authoritative. */
         if ((!saved || !strcmp(saved, "true")) &&
             !audio_extra_mixer_enable(ep)) {
            Log(LOG_WARN, "audio.device", "Unable to prepare disconnected speaker mixer for %s", ep->device);
         }
         /* First-run fanout for additional selected speakers. Keep existing
          * wiring authoritative and avoid resampling incompatible clocks. */
         char *auto_key = g_strdup_printf("audio.graph.auto-wire.secondary.%s", ep->id);
         char *auto_state = rrclient_database_setting_get(auto_key);
         char *auto_setting = rrclient_database_setting_get("audio.graph.auto-plumb");
         bool auto_enabled = !auto_setting || g_ascii_strcasecmp(auto_setting, "false");
         if (!auto_state && ((saved && strcmp(saved, "true")) ||
                             (ep->sources && g_hash_table_size(ep->sources)))) {
            /* Existing disabled mixer or user-authored sources always win. */
            rrclient_database_setting_set(auto_key, "manual");
         } else if (!auto_state && auto_enabled && ep->mixer &&
                    audio_device_mixer_rate(ep) == audio_hq_output_rate()) {
            const rr_pcm_stream_format_t format = {audio_hq_output_rate(), 2, RR_PCM_S16LE};
            rr_pcm_stream_format_t current = {0};
            bool registered = rr_audio_engine_stream_format(ep->mixer,
                                                              "local.mix.rx.hq", &current);
            if ((registered || rr_audio_engine_add_stream_format(ep->mixer,
                                      "local.mix.rx.hq", &format)) &&
                rr_audio_engine_route(ep->mixer, "local.mix.rx.hq", 'S')) {
               if (!ep->sources)
                  ep->sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
               g_hash_table_replace(ep->sources, g_strdup("local.mix.rx.hq"),
                                    GINT_TO_POINTER((gint)'S'));
               char *route_key = audio_device_route_key(ep, "local.mix.rx.hq");
               rrclient_database_setting_set(route_key, "S:local.mix.rx.hq");
               rrclient_database_setting_set(auto_key, "auto");
               audio_extra_activate(ep);
               Log(LOG_INFO, "audio.routing", "Auto-plumb HQ RX mixer -> %s", ep->id);
               g_free(route_key);
            }
         }
         g_free(auto_setting);
         g_free(auto_state);
         g_free(auto_key);
         g_free(saved);
         g_free(key);
      } else {
         audio_extra_activate(ep);
      }
      Log(LOG_INFO, "audio.device", "Registered %s %s (%s), fwdsp %s", ep->capture ? "microphone" : "speaker", ep->id, ep->device,
          ep->started ? "active" : "on-demand");
      g_free(recipe);
   }
   unsigned total = selected->len;
   g_ptr_array_unref(selected);
   Log(LOG_INFO, "audio.device",
       "Selected %u distinct audio endpoints; registered %u secondary "
       "(plus primary capture/playback as selected)",
       total, extra_audio_count);
}
static void audio_extra_maintenance(void) {
   gint64 now_us = g_get_monotonic_time();
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture || !ep->mixer || !ep->sink_lock_ready || !ep->sources || !g_hash_table_size(ep->sources)) {
         continue;
      }
      if (ep->native_endpoint) {
         continue; /* worker owns reopen */
      }
      g_mutex_lock(&ep->sink_lock);
      bool missing = ep->sink_fd < 0;
      g_mutex_unlock(&ep->sink_lock);
      if (!missing) {
         continue;
      }
      int fd = fwdsp_processor_dup_input(ep->id);
      if (fd < 0 && ep->pipeline && now_us >= ep->retry_at) {
         ep->retry_at = now_us + 30000000;
         fwdsp_processor_stop(ep->id);
         ep->started = fwdsp_audio_playback_start_rate(ep->id, ep->pipeline, audio_hq_output_rate());
         if (ep->started) {
            fd = fwdsp_processor_dup_input(ep->id);
         }
         Log(ep->started ? LOG_INFO : LOG_WARN, "audio.device", "Reopening secondary speaker %s: %s", ep->device, ep->started ? "started" : "unavailable");
      }
      if (fd >= 0) {
         g_mutex_lock(&ep->sink_lock);
         if (ep->sink_fd < 0) {
            ep->sink_fd = fd;
         } else {
            close(fd);
         }
         g_mutex_unlock(&ep->sink_lock);
      }
   }
}
static void audio_extra_stop(void) {
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      audio_extra_mixer_disable(ep);
      if (ep->sink_lock_ready) {
         g_mutex_clear(&ep->sink_lock);
         ep->sink_lock_ready = false;
      }
      if (ep->sources) {
         g_hash_table_unref(ep->sources);
         ep->sources = NULL;
      }
      audio_extra_deactivate(ep);
      fwdsp_processor_stop(ep->id);
      g_free(ep->pipeline);
      ep->pipeline = NULL;
   }
   g_free(extra_audio);
   extra_audio = NULL;
   extra_audio_count = 0;
   extra_audio_capacity = 0;
}

/* Room TX inputs activate capture through the same Config > Audio Devices
 * lifecycle as ordinary mic patches; no hidden second microphone reader. */
void audio_roomtx_capture_reconcile(void) {
   if (!audio_enabled) return;
   audio_modem_capture_changed(NULL, NULL);
}
static bool audio_primary_capture_connected(void) {
   /* Voice capture is independent of rig TX graph/PTT. A user-selected
    * disabled microphone is still respected. */
   return audio_primary_capture_selected() &&
          (rr_audio_utility_wants("local.dsp0.mic.lq") || rr_local_modem_source_wants("local.dsp0.mic.lq") ||
           rr_audio_utility_wants("local.dsp0.mic.hq") ||
           rr_local_modem_source_wants("local.dsp0.mic.hq") ||
           g_atomic_int_get(&primary_mic_hq_route) != 'M' ||
           audio_lv2_wants("local.dsp0.mic.hq") ||
           rrclient_roomvoice_hq_capture_needed() ||
           rr_roomtx_wants_source("local.dsp0.mic.lq") ||
           rr_roomtx_wants_source("local.dsp0.mic.hq") ||
           g_atomic_int_get(&mic_call_capture_input) ||
           (roomvoice_capture_active && audio_chat_capture_source_connected(16000)) ||
           audio_mic_rate_graph_connected() ||
           mic_route_mask(mic_tx_channels) ||
           g_atomic_int_get(&tx_hq_mic_connected));
}
static bool audio_client_capture_start(void) {
   const char *device = audio_graph_default_capture();
   if (!device) return true; /* Explicit capture blocks replace dsp0. */
   if (strlen(device) >= sizeof(primary_capture_device.device)) return false;
   g_strlcpy(primary_capture_device.device, device ? device : "", sizeof(primary_capture_device.device));
   /* Capture format belongs to the configured worker, even while idle. */
   char *custom = rrclient_database_setting_get(
      "audio.graph.device.local.dsp0.mic.lq.pipeline");
   primary_capture_device.custom_pipeline = custom && *custom;
   gboolean generated_mode = !g_strcmp0(cfg_get("audio.pipeline-mode"), "generated");
   if (!audio_primary_capture_connected()) {
      Log(LOG_INFO, "audio.capture", "Microphone idle (disabled or no TX mixer wire)");
      g_free(custom);
      return true;
   }
   if (primary_capture_device.started) {
      g_free(custom);
      return true;
   }
   /* The default has no fixed physical name: use the generated Pulse
    * pipeline so pavucontrol owns the source choice. Native host device
    * workers require a named endpoint and would reject Pulse's NULL
    * default identifier. */
   const bool native_backend = false;
   const bool configured_pipeline = primary_capture_device.custom_pipeline;
   /* A device-scoped custom pipeline is an explicit 16 kHz fwdsp input,
    * not a native-rate hardware reader. Do not resample or reinterpret it
    * using the selected host-device URI's native clock. */
   const bool generated_capture = !configured_pipeline &&
                                  (generated_mode || native_backend ||
                                   audio_primary_capture_selected());
   const unsigned native_rate = audio_hq_capture_rate();
   /* Custom legacy pipelines remain 16k until imported as native graph
    * resources. The generated/native device path must prepare SRC first. */
   if (generated_capture && !audio_mic_src16_prepare(native_rate)) {
      g_free(custom);
      Log(LOG_WARN, "audio.graph.rate", "Cannot prepare native microphone rate converter");
      return false;
   }
   /* The fwdsp capture recipe currently negotiates mono S16LE.
    * Never inherit the channel width of an earlier native stereo endpoint
    * after the user switches pipelines in Config > Audio Devices. */
   primary_capture_device.capture_channels = 1;
   char *generated = NULL;
   if (generated_capture && audio_synthetic_source(device)) {
      generated = g_strdup_printf("audiotestsrc is-live=true do-timestamp=true wave=%s %s ! "
                                  "audioconvert ! capsfilter name=processor-device-caps caps=audio/x-raw ! "
                                  "audioresample ! "
                                  "audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "
                                  "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
                                  "appsink name=processor-sink emit-signals=false sync=false max-buffers=5 drop=true",
                                  !strcmp(device, "src.pink") ? "pink-noise" : "sine",
                                  !strcmp(device, "src.tone660") ? "freq=660"
                                  : !strcmp(device, "src.tone")  ? "freq=600"
                                                                 : "",
                                  native_rate);
   } else {
      generated = audio_client_pipeline_recipe(true);
   }
   /* A failed generated native recipe cannot fall back to an old 16k custom
    * pipeline: the callback would treat those samples as device-rate PCM. */
   if (generated_capture && !generated && !configured_pipeline) {
      g_free(custom);
      Log(LOG_WARN, "audio.capture", "Native capture recipe unavailable; refusing legacy 16k fallback");
      audio_mic_src16_release();
      return false;
   }
   const char *pipeline = configured_pipeline ? custom :
                          generated ? generated : cfg_get("pipeline:local.dsp0.mic.lq");
   /* The callback's PCM contract and worker clock must agree. Native
    * capture feeds the explicit HQ->16k SRC; custom legacy capture is
    * already 16 kHz and enters its LQ graph endpoint directly. */
   bool ok = fwdsp_audio_capture_start_rate("local.dsp0.mic.lq", pipeline,
                                            generated_capture ? native_rate : 16000u,
                                            generated_capture ? rrclient_mic_capture_native : rrclient_mic_capture, NULL);
   if (!ok) {
      Log(LOG_WARN, "audio.capture",
          "Microphone worker failed to start: device=%.96s mode=%s rate=%u pipeline=%s; "
          "verify Audio Device Setup input and fwdsp worker logs",
          device ? device : "(unset)", generated_mode ? "generated" : "custom", audio_hq_capture_rate(), pipeline && *pipeline ? "configured" : "missing");
   }

   if (ok) {
      primary_capture_device.started = true;
      audio_restore_effect_parameters("local.dsp0.mic.lq");
   }
   g_free(generated);
   g_free(custom);
   if (!ok) audio_mic_src16_release();
   return ok;
}
/* Called on core when a granted room reports missing upstream PCM. */
void audio_tx_path_diagnostics(void) {
   rr_audio_stream_status_t lq = {0}, hq = {0};
   const bool lq_registered = tx_engine &&
      rr_audio_engine_stream_status(tx_engine, "local.dsp0.mic.lq", &lq);
   const bool hq_registered = tx_hq_engine &&
      rr_audio_engine_stream_status(tx_hq_engine, "local.dsp0.mic.hq", &hq);
   rr_audio_host_endpoint_t *ep = primary_capture_device.native_endpoint;
   rr_audio_host_capture_stats_t capture = {0};
   const bool have_capture_stats = rr_audio_host_endpoint_capture_stats(ep, &capture);
   const char *state = ep ? (rr_audio_host_endpoint_ready(ep) ?
      (capture.received_since_open ? "open-with-pcm" : "open-no-pcm") :
      rr_audio_host_endpoint_failed(ep) ? "failed" : "opening") :
      primary_capture_device.started ? "fwdsp-started" : "stopped";
   Log(LOG_DEBUG, "audio.tx.path",
       "Primary mic: device=%s state=%s native=%d custom=%d rate=%u channels=%u "
       "src16-in=%x src16-out=%x graph-muted=%d/%d modem-active=%d "
       "batches-total native=%u hq=%u lq=%u src-blocked=%u",
       primary_capture_device.device, state, primary_capture_device.native_capture,
       primary_capture_device.custom_pipeline, primary_capture_device.native_rate_hz,
       primary_capture_device.capture_channels,
       (unsigned)g_atomic_int_get(&primary_capture_device.rate16_input_connected),
       (unsigned)g_atomic_int_get(&primary_capture_device.rate16_output_connected),
       audio_source_graph_muted("local.dsp0.mic.lq"),
       audio_source_graph_muted("local.dsp0.mic.hq"), rr_local_modem_tx_in_progress(),
       (unsigned)g_atomic_int_get(&tx_diag_capture_native),
       (unsigned)g_atomic_int_get(&tx_diag_capture_hq),
       (unsigned)g_atomic_int_get(&tx_diag_capture_lq),
       (unsigned)g_atomic_int_get(&tx_diag_src_blocked));
   if (have_capture_stats) {
      Log(LOG_DEBUG, "audio.tx.path",
          "Native capture queue: backend-received=%u backend-drained=%u "
          "backend-dropped=%u queued=%u received-since-open=%d; "
          "core-drain-ticks=%u core-drained=%u (cumulative blocks)",
          capture.received_blocks, capture.drained_blocks, capture.dropped_blocks,
          capture.queued_blocks, capture.received_since_open,
          tx_diag_capture_ticks, tx_diag_capture_drained);
   }
   Log(LOG_DEBUG, "audio.tx.path",
       "TX mixers: LQ registered=%d route=%c muted=%d queued-frames=%zu "
       "push=%u reject=%u out=%u; HQ registered=%d route=%c muted=%d "
       "queued-frames=%zu push=%u reject=%u out=%u rate=%u Hz (batches-total)",
       lq_registered, lq.route ? lq.route : '-', lq.muted, lq.queued_frames,
       (unsigned)g_atomic_int_get(&tx_diag_lq_push),
       (unsigned)g_atomic_int_get(&tx_diag_lq_reject),
       (unsigned)g_atomic_int_get(&tx_diag_lq_out),
       hq_registered, hq.route ? hq.route : '-', hq.muted, hq.queued_frames,
       (unsigned)g_atomic_int_get(&tx_diag_hq_push),
       (unsigned)g_atomic_int_get(&tx_diag_hq_reject),
       (unsigned)g_atomic_int_get(&tx_diag_hq_out), tx_hq_rate);
}

static void audio_primary_capture_reconcile(void) {
   if (!audio_primary_capture_connected()) {
      if (primary_capture_device.started) {
         audio_primary_native_capture_stop();
         fwdsp_processor_stop("local.dsp0.mic.lq");
         primary_capture_device.started = false;
         audio_mic_src16_release();
      }
   } else if (!primary_capture_device.started &&
              !primary_capture_device.capture_failed) {
      if (!audio_client_capture_start()) {
         primary_capture_device.capture_failed = true;
         Log(LOG_WARN, "audio.capture",
             "Microphone open failed; disabled until right-click Enable");
      }
   }
}
/* These callbacks receive the actual native 44.1/48k mono capture
 * pipeline, before the 16k voice processing boundary. No TX/PTT side. */
static void audio_primary_modem_hq_pcm(const char *name, const void *pcm, size_t bytes, void *unused) {
   (void)name;
   (void)unused;
   audio_device_capture_hq_publish(&primary_capture_device, pcm, bytes, 1);
}
static void audio_modem_hq_capture_reconcile(void) {
   if (!audio_enabled) {
      return;
   }
   unsigned rate = audio_hq_capture_rate();
   bool need_primary = audio_primary_capture_selected() &&
                       !primary_capture_device.capture_failed &&
                       (rr_audio_utility_wants("local.dsp0.mic.hq") ||
                        rr_local_modem_source_wants("local.dsp0.mic.hq") ||
                        g_atomic_int_get(&primary_mic_hq_route) != 'M' ||
                        audio_lv2_wants("local.dsp0.mic.hq") ||
                        rrclient_roomvoice_hq_capture_needed() ||
                        rr_roomtx_wants_source("local.dsp0.mic.hq") ||
                        g_atomic_int_get(&tx_hq_mic_connected));
   const char *mic_backend = NULL, *mic_name = NULL;
   /* A custom 16 kHz LQ instance does not occupy the HQ instance.
    * Only a running native-rate capture can publish both formats through
    * its two explicitly patched output paths. */
   const bool primary_native_graph = !primary_capture_device.custom_pipeline &&
      (!g_strcmp0(cfg_get("audio.pipeline-mode"), "generated") ||
       audio_native_device(audio_graph_default_capture(), &mic_backend, &mic_name));
   if (primary_capture_device.modem_hq_started &&
       (!need_primary || primary_capture_device.modem_hq_rate_hz != rate ||
        (primary_native_graph && !primary_capture_device.modem_hq_shared) ||
        (primary_capture_device.modem_hq_shared && !primary_capture_device.started))) {
      /* Retire any old independent HQ device when the native primary takes
       * ownership. A shared HQ endpoint has no second worker to stop. */
      if (!primary_capture_device.modem_hq_shared) {
         if (primary_native_hq) {
            rr_audio_host_endpoint_close(primary_native_hq);
            primary_native_hq = NULL;
         } else {
            fwdsp_processor_stop("local.dsp0.mic.hq");
         }
      }
      primary_capture_device.modem_hq_shared = false;
      primary_capture_device.modem_hq_started = false;
   }
   /* One physical microphone clock feeds both native and 16k subscribers. */
   if (need_primary && primary_capture_device.started && primary_capture_device.native_capture &&
       primary_capture_device.native_rate_hz == rate) {
      primary_capture_device.modem_hq_rate_hz = rate;
      primary_capture_device.modem_hq_shared = true;
      primary_capture_device.modem_hq_started = true;
   }
   /* Generated/native capture is exclusively owned by the primary endpoint.
    * If it has not started, HQ consumers stay stopped instead of opening
    * a second reader. Legacy custom 16k pipelines retain their HQ worker
    * until their capture topology is migrated. */
   if (need_primary && !primary_capture_device.modem_hq_started && !primary_native_graph) {
      /* HQ is its own fwdsp instance with an independent 44.1/48 kHz
       * contract. A 16 kHz LQ custom pipeline cannot override or resample
       * this worker implicitly. */
      char *key = g_strdup_printf("audio.graph.device.%s.pipeline",
                                  "local.dsp0.mic.hq");
      char *custom_hq = rrclient_database_setting_get(key);
      char *generated_hq = NULL;
      if (!custom_hq || !*custom_hq)
         generated_hq = audio_modem_hq_capture_recipe(audio_graph_default_capture());
      const char *pipeline = custom_hq && *custom_hq ? custom_hq : generated_hq;
      if (pipeline && *pipeline) {
         primary_capture_device.modem_hq_rate_hz = rate;
         primary_capture_device.modem_hq_started =
            fwdsp_audio_capture_start_rate("local.dsp0.mic.hq", pipeline,
                                           rate, audio_primary_modem_hq_pcm, NULL);
         if (!primary_capture_device.modem_hq_started)
            Log(LOG_WARN, "audio.modem", "Cannot start independent HQ capture for primary device");
      }
      g_free(generated_hq);
      g_free(custom_hq);
      g_free(key);
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) {
         continue;
      }
      char name[64];
      audio_extra_hq_name(ep->id, name, sizeof(name));
      bool wanted = rr_local_modem_source_wants(name) ||
                    rr_audio_utility_wants(name) || audio_lv2_wants(name) ||
                    rr_roomtx_wants_source(name);
      /* Primary and secondary physical sources must have identical owner
       * semantics: a single native-rate capture feeds all HQ subscribers. */
      if (wanted && !ep->started)
         audio_extra_activate(ep);
      ep->modem_hq_shared = ep->started && ep->native_capture && wanted;
      ep->modem_hq_started = ep->modem_hq_shared;
      ep->modem_hq_rate_hz = rate;
   }
}
/* Reconcile capture demand after every explicit modem RX patch change.
 * Unpatched soundcards do not activate an extra high-rate pipeline. */
static void audio_modem_capture_changed(const rr_event_message_t *message, void *unused) {
   (void)message;
   (void)unused;
   if (!audio_enabled) {
      return;
   }
   audio_primary_capture_reconcile();
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) {
         continue;
      }
      bool wanted = audio_device_capture_wanted(ep);
      if (wanted) audio_extra_activate(ep);
      else audio_extra_deactivate(ep);
   }
   audio_modem_hq_capture_reconcile();
}

static void audio_voice_demand(const char *event, const char *value, rrconn_t *conn, void *unused) {
   (void)event;
   (void)conn;
   (void)unused;
   bool active = value && !strcmp(value, "on");
   if (voice_capture_active == active) {
      return;
   }
   voice_capture_active = active;
   if (audio_enabled) {
      audio_primary_capture_reconcile();
   }
}

static void audio_roomvoice_hq_demand(const char *event, const char *value,
                                      rrconn_t *conn, void *user) {
   (void)event; (void)value; (void)conn; (void)user;
   /* Reuse the single native-rate capture endpoint shared with modem HQ.
    * It runs only while explicitly needed and never touches radio PTT. */
   if (audio_enabled) {
      audio_primary_capture_reconcile();
      audio_modem_hq_capture_reconcile();
   }
}
static void audio_roomvoice_demand(const char *event, const char *value,
                                   rrconn_t *conn, void *user) {
   (void)event; (void)conn; (void)user;
   bool active = value && !strcmp(value, "on");
   if (roomvoice_capture_active == active) {
      return;
   }
   roomvoice_capture_active = active;
   if (audio_enabled) {
      audio_primary_capture_reconcile();
   }
}

typedef struct rx_route {
   struct rx_route *next;
   rrconn_t *connection;
   char uuid[64], identity[64], codec[5], room[128];
   char output;
   uint32_t source_rate_hz;
   uint64_t diag_encoded_frames, diag_decoded_callbacks, diag_decoded_samples;
   /* Per-attachment transport health. These timing gaps indicate delayed
    * delivery, NOT necessarily packets lost or an audible underrun. */
   uint64_t rx_health_since_us, rx_last_packet_us;
   uint64_t rx_window_packets, rx_window_discontinuities;
   uint64_t rx_window_gaps_40ms, rx_window_gaps_100ms, rx_window_max_gap_us;
   uint64_t rx_last_decoded_callbacks;
   bool diag_muted_warned;
   bool seen;
   volatile gint monitor_ptt_active; /* Server-confirmed own TX for this exact RX channel. */
   volatile gint paused;
   uint64_t paused_since_us;
} rx_route_t;
static rx_route_t *rx_routes;
static void rx_pcm_clear(rx_route_t *route);

/* Room transport identities are owned by the media catalog, not the server
 * profile through which the user happens to reach the room. The same media
 * UUID is advertised on direct and relayed paths. The audio decoder remains
 * connection-private; exactly one attached decoder is patched into a room's
 * executable RX bus at a time. */
static void audio_room_transport_id(const char *uuid, bool tx, char out[64]) {
   g_snprintf(out, 64, "room.audio.%.36s.%s", uuid ? uuid : "", tx ? "tx" : "rx");
}
/* Graph wiring is the single persistent authority for room monitor PCM.
 * The headless core reads the same stable block/pin intents as the editor,
 * so reconnects work without constructing or opening a GTK Routing page.
 * Other PCM consumers (modems, waterfalls, ICs) are independent of this
 * direct listening-mixer subscription. */
#define AUDIO_GRAPH_TOPOLOGY_KEY "audio.graph.saved-topology.v1"
static char audio_graph_monitor_route(const char *source, unsigned rate) {
   if (!source || !*source) return 'M';
   char *text = rrclient_database_setting_get(AUDIO_GRAPH_TOPOLOGY_KEY);
   if (!text || !*text || strlen(text) > 512 * 1024) {
      g_free(text);
      return 'M';
   }
   GKeyFile *graph = g_key_file_new();
   if (!g_key_file_load_from_data(graph,text,-1,G_KEY_FILE_NONE,NULL)) {
      g_key_file_unref(graph);
      g_free(text);
      return 'M';
   }
   g_free(text);
   const char *bus = rate > 16000 ? "local.mix.rx.hq" : "local.mix.rx.lq";
   const int count = g_key_file_get_integer(graph,"intents","count",NULL);
   unsigned mask=0;
   if (count >= 0 && count <= RR_AUDIO_GRAPH_MAX_LINKS)
      for (int i=0;i<count;i++) {
         char section[32];
         g_snprintf(section,sizeof(section),"intent.%d",i);
         if (g_key_file_get_integer(graph,section,"kind",NULL)!=RR_AG_NORMAL ||
             g_key_file_get_integer(graph,section,"signal_type",NULL)!=RR_SIGNAL_PCM)
            continue;
         char *from=g_key_file_get_string(graph,section,"from",NULL);
         char *to=g_key_file_get_string(graph,section,"to",NULL);
         if (from && to && !strcmp(from,source) && !strcmp(to,bus)) {
            const int channels=g_key_file_get_integer(graph,section,"dst_channels",NULL);
            if (channels > 0 && channels <= RR_AG_CHANNEL_STEREO)
               mask |= (unsigned)channels;
         }
         g_free(from);
         g_free(to);
      }
   g_key_file_unref(graph);
   return mask==RR_AG_CHANNEL_STEREO ? 'S' :
          mask==RR_AG_CHANNEL_LEFT ? 'L' :
          mask==RR_AG_CHANNEL_RIGHT ? 'R' : 'M';
}
/* Shared graph-edit API for GTK/TUI/headless callers. Its persistent
 * record is a typed PCM cable, not a per-source listening route. Mutate
 * only this source/bus pair; retain all unrelated graph wire intents. */
bool audio_graph_monitor_wire_set(const char *source, const char *bus,
                                  unsigned mask) {
   if (!source || !*source || strlen(source)>=64 || !bus ||
       (strcmp(bus,"local.mix.rx.lq") && strcmp(bus,"local.mix.rx.hq")) ||
       (mask & ~RR_AG_CHANNEL_STEREO)) return false;
   if (!audio_local_sdr_source_id(source) &&
       !(g_str_has_prefix(source,"room.audio.") &&
         g_str_has_suffix(source,".rx"))) return false;
   char *saved=rrclient_database_setting_get(AUDIO_GRAPH_TOPOLOGY_KEY);
   GKeyFile *file=g_key_file_new();
   if (saved && *saved && strlen(saved)<=512*1024 &&
       !g_key_file_load_from_data(file,saved,-1,G_KEY_FILE_NONE,NULL)) {
      g_key_file_unref(file);
      g_free(saved);
      return false; /* Never overwrite a malformed existing graph. */
   }
   g_free(saved);
   int old_count=g_key_file_get_integer(file,"intents","count",NULL);
   if (old_count<0 || old_count>RR_AUDIO_GRAPH_MAX_LINKS) {
      /* New graph without intents starts empty; a pre-intent blueprint
       * needs explicit upgrade by the editor, not silent replacement. */
      if (g_key_file_has_group(file,"intents") ||
          g_key_file_has_group(file,"graph")) {
         g_key_file_unref(file);
         return false;
      }
      old_count=0;
   }
   int kept=0;
   for (int i=0;i<old_count;i++) {
      char section[32];
      g_snprintf(section,sizeof(section),"intent.%d",i);
      char *from=g_key_file_get_string(file,section,"from",NULL);
      char *to=g_key_file_get_string(file,section,"to",NULL);
      const gboolean match=from && to && !strcmp(from,source) &&
                             !strcmp(to,bus) &&
          g_key_file_get_integer(file,section,"kind",NULL)==RR_AG_NORMAL;
      g_free(from);
      g_free(to);
      if (match) {
         g_key_file_remove_group(file,section,NULL);
         continue;
      }
      if (kept!=i) {
         char next[32];
         g_snprintf(next,sizeof(next),"intent.%d",kept);
         gsize size=0;
         gchar **keys=g_key_file_get_keys(file,section,&size,NULL);
         if (keys) {
            for (gsize j=0;j<size;j++) {
               char *value=g_key_file_get_value(file,section,keys[j],NULL);
               if (value) {
                  g_key_file_set_value(file,next,keys[j],value);
                  g_free(value);
               }
            }
            g_strfreev(keys);
         }
         g_key_file_remove_group(file,section,NULL);
      }
      kept++;
   }
   if (mask) {
      if (kept>=RR_AUDIO_GRAPH_MAX_LINKS) {
         g_key_file_unref(file);
         return false;
      }
      char section[32];
      g_snprintf(section,sizeof(section),"intent.%d",kept++);
      char *id=g_uuid_string_random();
      g_key_file_set_string(file,section,"id",id);
      g_free(id);
      g_key_file_set_string(file,section,"from",source);
      g_key_file_set_string(file,section,"to",bus);
      g_key_file_set_integer(file,section,"kind",RR_AG_NORMAL);
      g_key_file_set_integer(file,section,"src_channels",mask);
      g_key_file_set_integer(file,section,"dst_channels",mask);
      g_key_file_set_integer(file,section,"control_pin",0);
      g_key_file_set_integer(file,section,"source_port",0);
      g_key_file_set_integer(file,section,"destination_port",0);
      g_key_file_set_integer(file,section,"signal_type",RR_SIGNAL_PCM);
   }
   g_key_file_set_integer(file,"intents","count",kept);
   char *encoded=g_key_file_to_data(file,NULL,NULL);
   const bool stored=encoded &&
       rrclient_database_setting_set(AUDIO_GRAPH_TOPOLOGY_KEY,encoded);
   g_free(encoded);
   g_key_file_unref(file);
   if (!stored) return false;
   rr_audio_engine_t *owner=audio_stream_engine(source);
   if (owner) {
      const unsigned rate=rr_audio_engine_sample_rate(owner);
      if ((rate>16000) == (!strcmp(bus,"local.mix.rx.hq"))) {
         const char route=audio_graph_monitor_route(source,rate);
         (void)rr_audio_engine_route(owner,source,route);
      }
   }
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}
static char audio_room_transport_graph_route(const char *uuid, unsigned rate) {
   if (!uuid || !*uuid || strlen(uuid)>36) return 'M';
   char id[64];
   audio_room_transport_id(uuid,false,id);
   return audio_graph_monitor_route(id,rate);
}
static rx_route_t *audio_room_transport_selected(const char *uuid) {
   if (!uuid || !*uuid || strlen(uuid) > 36) return NULL;
   char *key = g_strdup_printf("audio.graph.room-transport.%s.attachment", uuid);
   char *preferred = rrclient_database_setting_get(key);
   rx_route_t *fallback = NULL;
   rx_route_t *selected = NULL;
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      if (strcmp(r->uuid, uuid)) continue;
      if (!fallback) fallback = r;
      const char *profile = rrclient_connection_name(r->connection);
      if (preferred && *preferred && profile && !strcmp(profile, preferred)) {
         selected = r;
         break;
      }
   }
   if (!selected) selected = fallback;
   /* Choose once on initial discovery. UI focus and server-tab changes may
    * not steal a room's PCM attachment. If its route disappears, a live
    * fallback can temporarily supply the same stable source ID. */
   if (!preferred && selected) {
      const char *profile = rrclient_connection_name(selected->connection);
      if (profile && *profile) rrclient_database_setting_set(key, profile);
   }
   g_free(preferred);
   g_free(key);
   return selected;
}
/* A local talkback preference gates only the selected listener mixer
 * stream. Every original PCM frame is still published to explicitly wired
 * modem, decoder, recorder, IC and waterfall consumers before this gate. */
static void audio_room_monitor_refresh(const char *uuid) {
   if (!uuid || !*uuid || strlen(uuid) > 36) {
      return;
   }
   bool own_ptt = false;
   for (rx_route_t *route = rx_routes; route; route = route->next) {
      if (!strcmp(route->uuid, uuid) &&
          g_atomic_int_get(&route->monitor_ptt_active)) {
         own_ptt = true;
         break;
      }
   }
   const bool muted = g_atomic_int_get(&audio_talkback_opt_out) && own_ptt;
   char logical[64];
   audio_room_transport_id(uuid, false, logical);
   g_mutex_lock(&audio_graph_mute_lock);
   const bool previous = audio_graph_talkback_muted_sources &&
      g_hash_table_contains(audio_graph_talkback_muted_sources, logical);
   if (audio_graph_talkback_muted_sources) {
      if (muted) {
         g_hash_table_add(audio_graph_talkback_muted_sources, g_strdup(logical));
      } else {
         g_hash_table_remove(audio_graph_talkback_muted_sources, logical);
      }
   }
   g_mutex_unlock(&audio_graph_mute_lock);
   audio_source_mute_apply_one(logical);
   if (previous != muted) {
      Log(LOG_DEBUG, "audio.talkback",
          "Own-transmission local monitor %s: source=%s; raw PCM and other "
          "graph consumers remain available",
          muted ? "muted" : "audible", logical);
      event_emit("client.audio.route.changed", NULL, NULL);
   }
}

/* Called only from the owning connection context on an authoritative PTT
 * transition; other rigs and operators never enter this monitor gate. */
void audio_room_monitor_ptt_changed(rrconn_t *connection, const char *room,
                                    char vfo, bool active) {
   if (!audio_enabled || !connection || !room || !*room) {
      return;
   }
   for (rx_route_t *route = rx_routes; route; route = route->next) {
      if (route->connection != connection ||
          !rrclient_media_rx_ptt_matches(route->uuid, room, vfo)) {
         continue;
      }
      if (!!g_atomic_int_get(&route->monitor_ptt_active) != active) {
         g_atomic_int_set(&route->monitor_ptt_active, active);
         audio_room_monitor_refresh(route->uuid);
      }
   }
}

static void audio_talkback_preference_apply(const rr_event_message_t *message,
                                            void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length != sizeof(uint8_t)) {
      return;
   }
   const bool opt_out = *(const uint8_t *)message->payload != 0;
   if (!!g_atomic_int_get(&audio_talkback_opt_out) == opt_out) {
      return;
   }
   g_atomic_int_set(&audio_talkback_opt_out, opt_out);
   for (rx_route_t *route = rx_routes; route; route = route->next) {
      audio_room_monitor_refresh(route->uuid);
   }
   /* The editor's preference-managed Boolean wire is live, not a hidden
    * runtime setting that contradicts the saved graph display. */
   event_emit("client.audio.route.changed", NULL, NULL);
}

/* Intentional producer suspension is runtime state, not a graph edit.
 * Keep the negotiated codec, subscription, saved cable and jitter policy. */
void audio_rx_set_paused(rrconn_t *connection, const char *uuid, bool paused,
                         const char *reason) {
   if (!audio_enabled || !connection || !uuid || !*uuid) {
      return;
   }
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      if (r->connection != connection || strcmp(r->uuid, uuid)) {
         continue;
      }
      g_rec_mutex_lock(&rx_source_epoch_lock);
      if ((bool)g_atomic_int_get(&r->paused) == paused) {
         g_rec_mutex_unlock(&rx_source_epoch_lock);
         return;
      }
      const uint64_t at = mono_us();
      const uint64_t duration = !paused && r->paused_since_us &&
         at >= r->paused_since_us ? at - r->paused_since_us : 0;
      g_atomic_int_set(&r->paused, paused);
      r->paused_since_us = paused ? at : 0;
      /* A deliberate gap is not network jitter. Retain earlier counters. */
      r->rx_last_packet_us = 0;
      if (audio_room_transport_selected(r->uuid) == r) {
         char logical[64];
         audio_room_transport_id(r->uuid, false, logical);
         rr_audio_engine_t *owner = audio_stream_engine(logical);
         if (owner) {
            /* Reset queue/priming, not the learned jitter target or route.
             * An unprimed stream with no input is not a starvation event. */
            rr_audio_engine_reset_stream(owner, logical);
         }
      }
      g_rec_mutex_unlock(&rx_source_epoch_lock);
      Log(LOG_DEBUG, "audio.rx.health",
          "RX media %s: profile=%s room=%s channel=%s reason=%s paused-ms=%" G_GUINT64_FORMAT,
          paused ? "paused" : "resumed", rrclient_connection_name(connection),
          r->room, r->uuid, reason && *reason ? reason : "(unspecified)",
          (guint64)(duration / 1000u));
      return;
   }
}
static void audio_room_transport_reconcile(void) {
   /* Decoder workers remain private to each connection. Only the one
    * stable, mixer-registered room transport receives PCM. A competing
    * relay is never mixed into that room or allowed a second speaker path. */
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      rr_audio_engine_t *private_engine = audio_stream_engine(r->identity);
      if (r->output != 'M') {
         r->output = 'M';
         if (private_engine) rr_audio_engine_route(private_engine, r->identity, 'M');
         rx_pcm_clear(r);
      }
      if (audio_room_transport_selected(r->uuid) != r) continue;
      char logical[64];
      audio_room_transport_id(r->uuid, false, logical);
      rr_audio_engine_t *owner = audio_stream_engine(logical);
      rr_pcm_stream_format_t native = {0}, actual = {0};
      rr_audio_engine_t *decoder = audio_stream_engine(r->identity);
      if (!decoder || !rr_audio_engine_stream_format(decoder, r->identity, &native))
         continue;
      if (!owner || !rr_audio_engine_stream_format(owner, logical, &actual) ||
          actual.sample_rate_hz != native.sample_rate_hz ||
          actual.channels != native.channels || actual.format != native.format) {
         /* A different path may have negotiated a different PCM clock.
          * Change the room stream at a registered rate boundary instead of
          * interpreting the replacement decoder's samples at the old rate. */
         if (!audio_local_rx_start_format(logical, &native)) {
            Log(LOG_WARN, "audio.routing",
                "Room transport %.36s cannot switch to %u Hz/%u channels",
                r->uuid, native.sample_rate_hz, native.channels);
            continue;
         }
         owner = audio_stream_engine(logical);
      }
      rr_audio_stream_status_t status = {0};
      if (!owner || !rr_audio_engine_stream_status(owner, logical, &status))
         continue;
      if (g_atomic_int_get(&r->paused)) {
         /* A paused alternate path can become the selected attachment. */
         rr_audio_engine_reset_stream(owner, logical);
      }
      const char next = audio_room_transport_graph_route(
          r->uuid, rr_audio_engine_sample_rate(owner));
      if (status.route != next) {
         rr_audio_engine_route(owner, logical, next);
         if (next == 'M') rr_audio_engine_reset_stream(owner, logical);
         Log(LOG_INFO, "audio.routing",
             "Room RX transport %.36s source=%s profile=%s route=%c",
             r->uuid, r->identity, rrclient_connection_name(r->connection), next);
      }
      audio_room_monitor_refresh(r->uuid);
   }
}
static bool audio_room_transport_set_route(const char *uuid, char output) {
   if (!uuid || !*uuid || strlen(uuid)>36 ||
       !output || !strchr("LRSM",output)) return false;
   /* This request executes a graph wire edit. It is not a second saved
    * route preference; the topology's typed wires are persisted separately. */
   char id[64];
   audio_room_transport_id(uuid,false,id);
   rr_audio_engine_t *owner=audio_stream_engine(id);
   if (owner && !rr_audio_engine_route(owner,id,output)) return false;
   if (owner && output=='M') rr_audio_engine_reset_stream(owner,id);
   event_emit("client.audio.route.changed",NULL,NULL);
   return true;
}

/* Ordinary voice rooms are independent PCM producers. Each room has its own
 * speaker mixer and a stable graph-facing RX source, so voices from different
 * rooms cannot be summed before they reach explicit user wiring. */
typedef struct {
   char room[128], token[37], id[64], tx_id[64], tx_source[64];
   rr_audio_engine_t *mixer;
   GMutex mutex; /* Protects mixer lifetime and current TX binding. */
   volatile gint active;
} rr_voice_room_mix_t;
static GHashTable *voice_room_mixers;
G_LOCK_DEFINE_STATIC(voice_room_registry);
static rr_voice_room_mix_t *audio_voice_room_lookup(const char *room, bool create) {
   if (!room || !*room || strlen(room) >= sizeof(((rr_voice_room_mix_t *)0)->room))
      return NULL;
   char *folded = g_ascii_strdown(room, -1);
   G_LOCK(voice_room_registry);
   rr_voice_room_mix_t *m = voice_room_mixers ?
      g_hash_table_lookup(voice_room_mixers, folded) : NULL;
   G_UNLOCK(voice_room_registry);
   if (m || !create) {
      g_free(folded);
      return m;
   }

   /* Slow DB/default setup occurs outside the PCM callback's registry lock. */
   rr_voice_room_mix_t *fresh = g_new0(rr_voice_room_mix_t, 1);
   g_mutex_init(&fresh->mutex);
   char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, folded, -1);
   g_strlcpy(fresh->room, room, sizeof(fresh->room));
   g_snprintf(fresh->token, sizeof(fresh->token), "v%.32s", digest);
   g_snprintf(fresh->id, sizeof(fresh->id), "room.audio.%s.rx", fresh->token);
   g_snprintf(fresh->tx_id, sizeof(fresh->tx_id), "room.audio.%s.tx", fresh->token);
   char *tx_key = g_strdup_printf("audio.graph.room-transport.%s.tx.source", fresh->token);
   char *saved_tx = rrclient_database_setting_get(tx_key);
   if (!saved_tx) {
      /* No voice-room microphone is selected until an explicit wire exists. */
      rrclient_database_setting_set(tx_key, "");
      saved_tx = g_strdup("");
   }
   if (saved_tx && strlen(saved_tx) < sizeof(fresh->tx_source) &&
       (!*saved_tx || audio_chat_capture_mode(saved_tx) > 0))
      g_strlcpy(fresh->tx_source, saved_tx, sizeof(fresh->tx_source));
   g_free(saved_tx);
   g_free(tx_key);
   g_free(digest);

   G_LOCK(voice_room_registry);
   if (!voice_room_mixers)
      voice_room_mixers = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   m = g_hash_table_lookup(voice_room_mixers, folded);
   if (!m) {
      g_hash_table_insert(voice_room_mixers, folded, fresh);
      folded = NULL;
      m = fresh;
      fresh = NULL;
   }
   G_UNLOCK(voice_room_registry);
   if (fresh) {
      g_mutex_clear(&fresh->mutex);
      g_free(fresh);
   }
   g_free(folded);
   return m;
}
static void audio_voice_room_output(const int16_t *pcm, size_t frames, void *user) {
   rr_voice_room_mix_t *m = user;
   if (!m || !g_atomic_int_get(&m->active) || !pcm || !frames) return;
   /* The ordinary subscriber publisher and saved room route own playback.
    * No voice packet goes directly to a hardware speaker or radio mixer. */
   (void)audio_local_rx_push_pcm(m->id, pcm, frames);
}
bool audio_roomvoice_room_open(const char *room) {
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, true);
   if (!m) return false;
   g_mutex_lock(&m->mutex);
   if (m->mixer) {
      g_mutex_unlock(&m->mutex);
      return true;
   }
   if (!hq_engine) {
      g_mutex_unlock(&m->mutex);
      return false;
   }
   const rr_pcm_stream_format_t output = {48000, 2, RR_PCM_S16LE};
   if (!audio_local_rx_start_format(m->id, &output)) {
      g_mutex_unlock(&m->mutex);
      return false;
   }
   const char route = audio_room_transport_graph_route(m->token,48000);
   rr_audio_engine_route(hq_engine, m->id, route);
   rr_audio_engine_t *mixer = rr_audio_engine_new_rate(48000, audio_voice_room_output, m);
   if (!mixer) {
      audio_local_rx_stop(m->id);
      g_mutex_unlock(&m->mutex);
      return false;
   }
   if (!rr_audio_engine_start(mixer)) {
      rr_audio_engine_free(mixer);
      audio_local_rx_stop(m->id);
      g_mutex_unlock(&m->mutex);
      return false;
   }
   m->mixer = mixer;
   g_atomic_int_set(&m->active, 1);
   g_mutex_unlock(&m->mutex);
   event_emit("client.audio.route.changed", NULL, NULL);
   return true;
}
void audio_roomvoice_room_close(const char *room) {
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, false);
   if (!m) return;
   g_mutex_lock(&m->mutex);
   if (!m->mixer) {
      g_mutex_unlock(&m->mutex);
      return;
   }
   g_atomic_int_set(&m->active, 0);
   rr_audio_engine_free(m->mixer);
   m->mixer = NULL;
   audio_local_rx_stop(m->id);
   g_mutex_unlock(&m->mutex);
   /* Keep the stable room block and its saved cables visible but inactive. */
   event_emit("client.audio.route.changed", NULL, NULL);
}
static void audio_voice_track_id(unsigned speaker, char out[24]) {
   g_snprintf(out, 24, "speaker.%u", speaker);
}
bool audio_roomvoice_speaker_start(const char *room, unsigned speaker, unsigned rate) {
   if (!speaker || speaker > 128 || (rate != 16000 && rate != 48000) ||
       !audio_roomvoice_room_open(room)) return false;
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, false);
   if (!m) return false;
   char track[24];
   audio_voice_track_id(speaker, track);
   const rr_pcm_stream_format_t format = {rate, 1, RR_PCM_S16LE};
   g_mutex_lock(&m->mutex);
   bool ok = m->mixer && rr_audio_engine_add_stream_format(m->mixer, track, &format);
   if (ok && !rr_audio_engine_route(m->mixer, track, 'S')) {
      rr_audio_engine_remove_stream(m->mixer, track);
      ok = false;
   }
   g_mutex_unlock(&m->mutex);
   return ok;
}
bool audio_roomvoice_speaker_push(const char *room, unsigned speaker,
                                 const int16_t *pcm, size_t frames) {
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, false);
   if (!m || !speaker || speaker > 128 || !pcm || !frames) return false;
   char track[24];
   audio_voice_track_id(speaker, track);
   g_mutex_lock(&m->mutex);
   const bool ok = m->mixer && rr_audio_engine_push_pcm(m->mixer, track, pcm, frames);
   g_mutex_unlock(&m->mutex);
   return ok;
}
void audio_roomvoice_speaker_stop(const char *room, unsigned speaker) {
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, false);
   if (!m || !speaker || speaker > 128) return;
   char track[24];
   audio_voice_track_id(speaker, track);
   g_mutex_lock(&m->mutex);
   if (m->mixer) rr_audio_engine_remove_stream(m->mixer, track);
   g_mutex_unlock(&m->mutex);
}
#define RR_ROOMVOICE_TX_BIND_EVENT "client.audio.roomvoice.tx.bind"
typedef struct {
   char sink[64], source[64];
} rr_voice_tx_bind_t;
void audio_request_roomvoice_tx_source(const char *room_tx_id, const char *source) {
   if (!room_tx_id || strlen(room_tx_id) >= 64 ||
       (source && strlen(source) >= 64)) return;
   rr_voice_tx_bind_t binding = {0};
   g_strlcpy(binding.sink, room_tx_id, sizeof(binding.sink));
   if (source) g_strlcpy(binding.source, source, sizeof(binding.source));
   event_emit_message(&(rr_event_message_t){
      .name = RR_ROOMVOICE_TX_BIND_EVENT, .sender = "routing",
      .payload = &binding, .length = sizeof(binding)
   });
}
static void audio_voice_tx_bind_core(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if (!msg || msg->length != sizeof(rr_voice_tx_bind_t) || !msg->payload) return;
   const rr_voice_tx_bind_t *binding = msg->payload;
   if (!memchr(binding->sink, 0, sizeof(binding->sink)) ||
       !memchr(binding->source, 0, sizeof(binding->source)) ||
       (binding->source[0] && audio_chat_capture_mode(binding->source) <= 0))
      return;
   if (!voice_room_mixers) return;
   GHashTableIter it;
   gpointer value;
   g_hash_table_iter_init(&it, voice_room_mixers);
   while (g_hash_table_iter_next(&it, NULL, &value)) {
      rr_voice_room_mix_t *m = value;
      if (strcmp(m->tx_id, binding->sink)) continue;
      if (!strcmp(binding->source, m->id) ||
          !strcmp(binding->source, m->tx_id)) return;
      char *key = g_strdup_printf("audio.graph.room-transport.%s.tx.source", m->token);
      const bool stored = rrclient_database_setting_set(key, binding->source);
      g_free(key);
      if (!stored) return;
      g_mutex_lock(&m->mutex);
      g_strlcpy(m->tx_source, binding->source, sizeof(m->tx_source));
      g_mutex_unlock(&m->mutex);
      rrclient_roomvoice_capture_routing_changed();
      event_emit("client.audio.route.changed", NULL, NULL);
      return;
   }
}
bool audio_roomvoice_tx_source_connected(const char *room, unsigned sample_rate) {
   rr_voice_room_mix_t *m = audio_voice_room_lookup(room, false);
   if (!m) return false;
   char source[64];
   g_mutex_lock(&m->mutex);
   g_strlcpy(source, m->tx_source, sizeof(source));
   g_mutex_unlock(&m->mutex);
   const int mode = audio_chat_capture_mode(source);
   return source[0] &&
          ((mode == 1 && sample_rate == 16000) ||
           (mode == 2 && sample_rate == 48000));
}
static void audio_voice_tx_capture_publish(const char *id, const void *pcm,
                                           size_t frames,
                                           const rr_pcm_stream_format_t *format) {
   if (!id || !pcm || !frames || !format ||
       format->channels != 1 || format->format != RR_PCM_S16LE ||
       (format->sample_rate_hz != 16000 && format->sample_rate_hz != 48000))
      return;
   /* Never traverse a mutable GLib hash table from the PCM callback.
    * Copy stable pointers under the registry lock, release it before any
    * core-domain event dispatch, then examine each binding briefly. */
   rr_voice_room_mix_t *rooms[128];
   unsigned count = 0;
   G_LOCK(voice_room_registry);
   if (voice_room_mixers) {
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, voice_room_mixers);
      while (g_hash_table_iter_next(&it, NULL, &value) &&
             count < G_N_ELEMENTS(rooms))
         rooms[count++] = value;
   }
   G_UNLOCK(voice_room_registry);
   for (unsigned i = 0; i < count; i++) {
      rr_voice_room_mix_t *m = rooms[i];
      char name[128] = "";
      g_mutex_lock(&m->mutex);
      if (m->tx_source[0] && !strcmp(m->tx_source, id))
         g_strlcpy(name, m->room, sizeof(name));
      g_mutex_unlock(&m->mutex);
      if (name[0])
         rrclient_roomvoice_capture_room(name, pcm,
                     frames * sizeof(int16_t), format->sample_rate_hz);
   }
}
static void audio_voice_mixers_shutdown(void) {
   GPtrArray *rooms = g_ptr_array_new();
   G_LOCK(voice_room_registry);
   if (voice_room_mixers) {
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, voice_room_mixers);
      while (g_hash_table_iter_next(&it, NULL, &value))
         g_ptr_array_add(rooms, value);
   }
   G_UNLOCK(voice_room_registry);
   for (guint i = 0; i < rooms->len; i++) {
      rr_voice_room_mix_t *m = g_ptr_array_index(rooms, i);
      g_mutex_lock(&m->mutex);
      g_atomic_int_set(&m->active, 0);
      if (m->mixer) rr_audio_engine_free(m->mixer);
      m->mixer = NULL;
      g_mutex_unlock(&m->mutex);
   }
   g_ptr_array_free(rooms, TRUE);
   /* Keep registry objects alive until process exit: an in-flight PCM
    * callback can still hold a stable room pointer during audio teardown. */
}

/* RX inventory lives on the core domain; the GTK renderer reads counters
 * under this small lock without traversing mutable rx_routes pointers. */
G_LOCK_DEFINE_STATIC(rx_frame_stats);
static GHashTable *rx_frame_totals;
gboolean audio_rx_network_frames_received(const char *identity, guint64 *frames) {
   if (!identity || !frames) return FALSE;
   gboolean known = FALSE;
   G_LOCK(rx_frame_stats);
   guint64 *value = rx_frame_totals ? g_hash_table_lookup(rx_frame_totals, identity) : NULL;
   if (value) {
      *frames = *value;
      known = TRUE;
   }
   G_UNLOCK(rx_frame_stats);
   return known;
}
static void audio_rx_network_frame_count(const char *identity) {
   if (!identity || !*identity) return;
   G_LOCK(rx_frame_stats);
   if (!rx_frame_totals)
      rx_frame_totals = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   guint64 *value = g_hash_table_lookup(rx_frame_totals, identity);
   if (!value) {
      value = g_new0(guint64, 1);
      g_hash_table_insert(rx_frame_totals, g_strdup(identity), value);
   }
   ++*value;
   G_UNLOCK(rx_frame_stats);
}
/* Drop queued executor PCM when a room is unpatched or changes source.
 * The old per-room software mixer and duplicate PCM ring are gone. */
static void rx_pcm_clear(rx_route_t *route) {
   if (route) {
      rr_audio_engine_t *engine = audio_stream_engine(route->identity);
      if (engine) rr_audio_engine_reset_stream(engine, route->identity);
   }
}
/* Audio routes belong to stable room transport UUID graph edges.
 * Server/room-name mixer preferences were a duplicate routing authority. */
size_t audio_rx_streams(struct rrclient_rx_stream *streams, size_t capacity) {
   /* Re-evaluate selection when the focused connection changes. A room's
    * cables remain anchored to its UUID while its chosen decoder changes. */
   audio_room_transport_reconcile();
   size_t count = 0;

   for (rx_route_t *r = rx_routes; r; r = r->next) {
      if (streams && count < capacity) {
         struct rrclient_rx_stream *stream = &streams[count];
         const char *server = rrclient_connection_name(r->connection);
         snprintf(stream->id, sizeof(stream->id), "%s", r->identity);
         snprintf(stream->server, sizeof(stream->server), "%s", server ? server : "");
         snprintf(stream->room, sizeof(stream->room), "%s", r->room);
         snprintf(stream->uuid, sizeof(stream->uuid), "%s", r->uuid);
         snprintf(stream->codec, sizeof(stream->codec), "%s", r->codec);
         char logical[64];
         audio_room_transport_id(r->uuid, false, logical);
         rr_audio_engine_t *room_engine = audio_stream_engine(logical);
         rr_audio_stream_status_t room_status = {0};
         stream->output = room_engine &&
            rr_audio_engine_stream_status(room_engine, logical, &room_status)
            ? room_status.route : 'M';
         stream->source_rate_hz = r->source_rate_hz;
         stream->active_rx = r->connection == rrclient_active_connection() && rrclient_media_rx_is_active_rx(r->uuid);
         stream->active_tx = rrclient_media_rx_has_tx(r->uuid);
      }
      count++;
   }

   char local_ids[26][64], vfos[26];
   size_t local_count = rrclient_local_bridge_streams(local_ids, vfos, 26);

   for (size_t i = 0; i < local_count && i < 26; i++) {
      if (streams && count < capacity) {
         struct rrclient_rx_stream *stream = &streams[count];
         memset(stream, 0, sizeof(*stream));
         snprintf(stream->id, sizeof(stream->id), "%s", local_ids[i]);
         snprintf(stream->server, sizeof(stream->server), "%s", "Local");
         snprintf(stream->room, sizeof(stream->room), "%s", "&local-sdr");
         snprintf(stream->uuid, sizeof(stream->uuid), "local.sdr.vfo_%c", (char)('a' + vfos[i] - 'A'));
         snprintf(stream->codec, sizeof(stream->codec), "%s", "pc16");
         /* This field only describes legacy monitoring selectors.
          * For graph-only SDRs it reports the actual MUTE control state. */
         stream->output = audio_source_graph_muted(stream->id) ? 'M' : 'S';
         stream->source_rate_hz = rrclient_local_bridge_stream_sample_rate(stream->id);
      }
      count++;
   }

   return count;
}

static const char *audio_resolve_rig_source(const char *id) {
   if (!id || strcmp(id, "rig.src")) return id;
   static char logical[64];
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      if (r->connection == rrclient_active_connection() &&
          rrclient_media_rx_is_active_rx(r->uuid)) {
         audio_room_transport_id(r->uuid, false, logical);
         return logical;
      }
   }
   return NULL;
}

/* Used by the common PCM publisher to resolve a selected-rig alias
 * without allowing individual decoder callbacks to dispatch consumers. */
static bool audio_is_active_rig_source(const char *id) {
   const char *active = audio_resolve_rig_source("rig.src");
   return id && active && !strcmp(active, id);
}

bool audio_set_rx_stream_route(const char *id, char output) {
   if (id && !strcmp(id, "local.dsp0.mic.hq")) {
      if (!strchr("LRSM", output) || !hq_engine) return false;
      /* Do not introduce an invisible sample-rate conversion. A 44.1k mic
       * feeding a 48k mixer requires an explicit resampler block. */
      if (output != 'M' &&
          audio_hq_capture_rate() != rr_audio_engine_sample_rate(hq_engine)) {
         Log(LOG_WARN, "audio.routing",
             "HQ mic connection refused: capture=%u Hz mixer=%u Hz; insert a visible resampler",
             audio_hq_capture_rate(), rr_audio_engine_sample_rate(hq_engine));
         return false;
      }
      const rr_pcm_stream_format_t fmt = {audio_hq_capture_rate(), audio_primary_mic_width(), RR_PCM_S16LE};
      rr_pcm_stream_format_t current = {0};
      if (rr_audio_engine_stream_format(hq_engine, id, &current) &&
          (current.sample_rate_hz != fmt.sample_rate_hz ||
           current.channels != fmt.channels || current.format != fmt.format)) {
         rr_audio_engine_remove_stream(hq_engine, id);
         memset(&current, 0, sizeof(current));
      }
      if ((!current.sample_rate_hz &&
           !rr_audio_engine_add_stream_format(hq_engine, id, &fmt)) ||
          !rr_audio_engine_route(hq_engine, id, output))
         return false;
      const char value[] = {output, 0};
      if (!rrclient_database_setting_set(PRIMARY_MIC_HQ_ROUTE_KEY, value)) {
         (void)rr_audio_engine_route(hq_engine, id, (char)g_atomic_int_get(&primary_mic_hq_route));
         return false;
      }
      g_atomic_int_set(&primary_mic_hq_route, output);
      /* A wired HQ capture is a real consumer: start/reconcile the one
       * physical microphone reader, then retire it when fully unwired. */
      if (audio_enabled) {
         audio_primary_capture_reconcile();
         audio_modem_hq_capture_reconcile();
      }
      event_emit("client.audio.route.changed", NULL, NULL);
      Log(LOG_INFO, "audio.routing", "HQ microphone MONO OUT -> local.mix.rx.hq: %c", output);
      return true;
   }
   if (id && !strcmp(id, "local.resample.rx.hq")) {
      /* A converter edge either carries stereo PCM or carries nothing.
       * Rewire/persist before publishing its state to the audio callback. */
      if (output != 'S' && output != 'M') return false;
      if (!hq_engine ||
          !rr_audio_engine_route(hq_engine, HQ_BUS_LEGACY_ID, output))
         return false;
      const bool connected = output == 'S';
      if (!rrclient_database_setting_set(RX16_HQ_EDGE_KEY,
                                         connected ? "true" : "false")) {
         /* Persistence failure must not change the executable graph. */
         (void)rr_audio_engine_route(hq_engine, HQ_BUS_LEGACY_ID,
                                    g_atomic_int_get(&rx16_hq_edge_connected) ? 'S' : 'M');
         return false;
      }
      g_atomic_int_set(&rx16_hq_edge_connected, connected);
      if (!connected) rr_audio_engine_reset_stream(hq_engine, HQ_BUS_LEGACY_ID);
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }

   if (!id || !output || !strchr("LRSM", output)) {
      return false;
   }
   /* Same gate.N identity for Boolean logic and routable PCM output. */
   if (g_str_has_prefix(id,"gate.") && rr_logic_find(id)) {
      rr_audio_engine_t *engine=audio_stream_engine(id);
      if(!engine || !rr_audio_engine_route(engine,id,output))return false;
      char *key=g_strdup_printf("audio.graph.%s.route",id);
      const char value[2]={output,0};
      const bool saved=rrclient_database_setting_set(key,value);
      g_free(key);
      if(!saved){(void)rr_audio_engine_route(engine,id,'M');return false;}
      event_emit("client.audio.route.changed",NULL,NULL);
      return true;
   }
   /* A 1->8 switch has eight real RX stream identities. They are not
    * generic room/SDR routes, and must not fall through to the decoder
    * lookup. A routed Nn stream can feed the mixer AND independent taps
    * (e.g. modems) without touching the parent SELECT state. */
   unsigned switch_slot = 0, switch_output = 0;
   char switch_tail = 0;
   if (sscanf(id, "proc.utility.%u.N%u%c",
              &switch_slot, &switch_output, &switch_tail) == 2 &&
       switch_slot && switch_output >= 1 &&
       switch_output <= RR_AUDIO_SWITCH_OUTPUT_MAX) {
      rr_audio_utility_info_t info = {0};
      rr_audio_engine_t *owner = audio_stream_engine(id);
      rr_pcm_stream_format_t fmt = {0};
      if (!rr_audio_utility_get(switch_slot, &info) || info.kind != 'Z' ||
          !owner || !rr_audio_engine_stream_format(owner, id, &fmt) ||
          fmt.channels != 1 || fmt.format != RR_PCM_S16LE ||
          fmt.sample_rate_hz != info.rate_hz) {
         Log(LOG_WARN, "audio.routing",
             "Output switch %s route %c refused: missing stream or mismatched clock",
             id, output);
         return false;
      }
      /* The destination is the RX bus selected by the actual stream
       * clock, never the switch parent's route. */
      const char *key_prefix = "audio.graph.";
      char *key = g_strdup_printf("%s%s.route", key_prefix, id);
      char *previous = rrclient_database_setting_get(key);
      const char prior = previous && strchr("LRSM", previous[0]) &&
                         !previous[1] ? previous[0] : 'M';
      g_free(previous);
      if (!rr_audio_engine_route(owner, id, output)) {
         g_free(key);
         return false;
      }
      const char saved[2] = {output, 0};
      if (!rrclient_database_setting_set(key, saved)) {
         (void)rr_audio_engine_route(owner, id, prior);
         g_free(key);
         return false;
      }
      g_free(key);
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }
   if (!strcmp(id, "local.ui.sounds.tx")) {
      if (!tx_engine) return false;
      const char value[2]={output,0};
      if (!rrclient_database_setting_set("audio.graph.local.ui.sounds.tx.route",value) ||
          !rr_audio_engine_route(tx_engine,UI_SOUNDS_ID,output))
         return false;
      ui_sounds_tx_route=output;
      event_emit("client.audio.route.changed",NULL,NULL);
      return true;
   }
   if (!strcmp(id, DECODER_RX_ID) || !strcmp(id, UI_SOUNDS_ID) ||
       !strcmp(id, UI_SOUNDS_HQ_ID)) {
      rr_audio_engine_t *target=!strcmp(id,UI_SOUNDS_HQ_ID) ? hq_engine : rx_engine;
      if (!target) return false;
      const char value[2]={output,0};
      char *key=g_strdup_printf("audio.graph.%s.route",id);
      bool persisted=rrclient_database_setting_set(key,value);
      g_free(key);
      if (!persisted || !rr_audio_engine_route(target,id,output)) return false;
      if (!strcmp(id,DECODER_RX_ID)) decoder_rx_route=output;
      else if (!strcmp(id,UI_SOUNDS_ID)) ui_sounds_route=output;
      else ui_sounds_hq_route=output;
      event_emit("client.audio.route.changed",NULL,NULL);
      return true;
   }
   if (g_str_has_prefix(id, "roomvoice.")) {
      if (!chat_engine || !chat_pcm_streams ||
          !g_hash_table_contains(chat_pcm_streams, id) ||
          !rr_audio_engine_route(chat_engine, id, output))
         return false;
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }
   if (!strcmp(id, "local.chat.mix")) {
      const char value[2] = {output, 0};
      if (!rrclient_database_setting_set("audio.graph.local.chat.mix.route", value))
         return false;
      chat_mix_route = output;
      if (hq_engine) rr_audio_engine_route(hq_engine, "local.chat.mix", output);
      g_atomic_int_set(&chat_mix_output_connected, output != 'M');
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture || strcmp(id, ep->id)) {
         continue;
      }
      unsigned mask = mic_route_mask(output);
      char *key = g_strdup_printf("audio.graph.device.%s.route", ep->id);
      bool saved = rrclient_database_setting_set(key, output == 'L' ? "L" : output == 'R' ? "R" : output == 'S' ? "S" : "M");
      g_free(key);
      if (!saved) {
         return false;
      }
      g_atomic_int_set(&ep->route_mask, (gint)mask);
      if (mask || rr_local_modem_source_wants(ep->id)) {
         audio_extra_activate(ep);
      } else {
         audio_extra_deactivate(ep);
      }
      if (tx_engine) {
         rr_audio_engine_route(tx_engine, ep->id, output);
      }
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }
   if (g_str_has_prefix(id, "soundboard.")) {
      unsigned slot = 0;
      char extra = 0;
      if (sscanf(id, "soundboard.%u%c", &slot, &extra) != 1 || slot < 1 || slot > RR_SOUNDBOARD_MAX) {
         return false;
      }
      rr_soundboard_request(&(rr_soundboard_request_t){.action = 'R', .board = (uint8_t)slot, .route = output});
      return true;
   }
   if (g_str_has_prefix(id, "dcc.voice.")) {
      for (unsigned i=0; i<IRC_AUDIO_MAX_SESSIONS; ++i) {
         if (dcc_sinks[i].attachment[0] && !strcmp(dcc_sinks[i].id,id)) {
            if (!rx_engine || !rr_audio_engine_route(rx_engine,id,output))
               return false;
            if (output=='M')rr_audio_engine_reset_stream(rx_engine,id);
            event_emit("client.audio.route.changed",NULL,NULL);
            return true;
         }
      }
      return false;
   }
   id = audio_resolve_rig_source(id);

   if (!id) {
      return false;
   }

   if (!strcmp(id, RECORDING_PLAYBACK_ID) || !strcmp(id, RECORDING_PLAYBACK_HQ)) {
      bool hq = !strcmp(id, RECORDING_PLAYBACK_HQ);
      const char value[2] = {output, 0};
      if (!rrclient_database_setting_set(hq ? "audio.graph.playback.hq.route" : "audio.graph.playback.route", value)) {
         return false;
      }
      if (hq) {
         recording_playback_hq_route = output;
      } else {
         recording_playback_route = output;
      }
      recording_playback_apply_route(rr_recordings_play_busy());
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }

   /* An SDR mixer subscription is an execution detail of a patchbay
    * connection. The GTK wire-intent reconciler submits the channel mask
    * from actual saved graph edges; never save a parallel route preference. */
   if (audio_local_sdr_source_id(id)) {
      rr_audio_engine_t *owner = audio_stream_engine(id);
      if (!owner) return false; /* Offline graph intent remains persisted. */
      if (!rr_audio_engine_route(owner, id, output)) return false;
      event_emit("client.audio.route.changed", NULL, NULL);
      return true;
   }

   /* The room's saved RX patch remains editable when nobody is speaking,
    * or when the voice session is offline. Never recreate a removed edge. */
   if (id && voice_room_mixers && strchr("LRSM", output)) {
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, voice_room_mixers);
      while (g_hash_table_iter_next(&it, NULL, &value)) {
         rr_voice_room_mix_t *room = value;
         if (strcmp(room->id, id)) continue;
         if (!audio_room_transport_set_route(room->token, output)) return false;
         if (hq_engine && g_atomic_int_get(&room->active))
            rr_audio_engine_route(hq_engine, room->id, output);
         event_emit("client.audio.route.changed", NULL, NULL);
         return true;
      }
   }

   /* Resolve one stable room RX transport to its current attachment.
    * The source has the same graph ID through direct or relayed connections. */
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      char room_id[64];
      audio_room_transport_id(r->uuid, false, room_id);
      if (!strcmp(room_id, id))
         return audio_room_transport_set_route(r->uuid, output);
   }
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      if (strcmp(r->identity, id)) continue;
      /* Connection-private decoder IDs must never be routable to a mixer
       * outside the selected, graph-visible room UUID transport. */
      if (output != 'M') {
         Log(LOG_WARN, "audio.routing",
             "Rejecting direct room decoder route %.64s; patch the room RX graph block instead",
             id);
         return false;
      }
      r->output = 'M';
      rr_audio_engine_t *private_owner = audio_stream_engine(id);
      if (private_owner) rr_audio_engine_route(private_owner, id, 'M');
      return true;
   }

   return false;
}

char audio_room_route(const char *server, const char *room) {
   /* Report effective playback to existing room controls after stream routing. */
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      const char *profile = rrclient_connection_name(r->connection);

      if (server && room && profile && !strcmp(server, profile) &&
          !strcasecmp(room, r->room)) {
         /* UI room controls query the logical transport, never the
          * deliberately muted connection-private decoder input. */
         char logical[64];
         audio_room_transport_id(r->uuid, false, logical);
         rr_audio_engine_t *engine = audio_stream_engine(logical);
         rr_audio_stream_status_t status = {0};
         return engine && rr_audio_engine_stream_status(engine, logical, &status)
                ? status.route : 'M';
      }
   }

   /* An offline room has no executable route. Graph wire intents survive
    * disconnection and are reactivated for its stable UUID. */
   return 'M';
}

bool audio_set_room_route(const char *server, const char *room, char output) {
   if (!server || !*server || !room || !*room ||
       !output || !strchr("LRSM", output)) return false;
   for (rx_route_t *r = rx_routes; r; r = r->next) {
      const char *profile = rrclient_connection_name(r->connection);
      if (profile && !strcmp(profile, server) &&
          !g_ascii_strcasecmp(r->room, room))
         return audio_room_transport_set_route(r->uuid, output);
   }
   /* Do not create an orphaned profile/room route preference. An offline
    * endpoint is governed by its persisted UUID graph wire intents. */
   return false;
}

/* Standalone Routing LV2 blocks. Each slot owns an independent fwdsp bidirectional worker; PCM is copied to a bounded queue so neither the network decode
 * callback nor the mixer thread waits for a child process. Source isolation is fail-open: when the worker cannot accept PCM, the original source reaches the
 * mixer unchanged. */
typedef struct {
   uint16_t bytes;
   uint8_t pcm[4096];
} rr_lv2_pcm_packet_t;
typedef struct rr_lv2_shadow rr_lv2_shadow_t;
typedef struct rr_lv2_effect {
   char name[32], source[2][64], factory[96];
   char output[2]; /* Explicit per-channel mixer routes, M disconnected */
   char output_stream[2][48];
   guint channels;
   unsigned rate_hz; /* Immutable per worker; never interpret HQ PCM as 16k. */
   int16_t pending[2][2048];
   guint pending_frames[2];
   GAsyncQueue *queue, *available;
   rr_lv2_pcm_packet_t packets[8], stop_packet;
   GThread *writer;
   int input_fd;
   rr_lv2_shadow_t *shadow; /* Current heap-owned worker after a live promotion. */
   rr_lv2_shadow_t *preparing; /* Staged, unadvertised worker waiting for READY. */
   gint active, failed;
   guint chain_host, chain_tail; /* 1-based worker owner / final stage, zero for legacy solo */
   guint chain_count; /* Root's ordered virtual stages; zero for a solo worker. */
   guint chain_slots[RR_AUDIO_EFFECT_MAX];
   guint64 dropped;
} rr_lv2_effect_t;
/* A prepared subprocess owns its own packet buffers, descriptor and writer.
 * Its output callback remains silent until it is atomically published as
 * the slot's current generation. Never memcpy an embedded live packet
 * queue, since those queues contain addresses of the owner allocation. */
struct rr_lv2_shadow {
   rr_lv2_effect_t *owner;
   char name[32];
   int input_fd;
   GAsyncQueue *queue, *available;
   rr_lv2_pcm_packet_t packets[8], stop_packet;
   GThread *writer;
   guint target_rate;
   gint64 staged_us;
   gint failed;
};
static rr_lv2_effect_t lv2_effects[RR_AUDIO_EFFECT_MAX];
static GMutex lv2_effect_lock;
static GMutex lv2_output_lock; /* Retire only after old fwdsp callbacks drain. */
static gboolean lv2_effect_ready;
static gboolean lv2_chain_rebuild_blocked; /* Avoid restarting solo fallbacks on every watchdog tick. */
static guint32 lv2_worker_generation; /* Core-thread monotonic runtime name. */
/* Preserve public slot/element addresses even when multiple LV2 stages share
 * one fwdsp worker. Controls continue to persist against their original slots. */
static gboolean audio_lv2_property_target(const char *worker, const char *element, char *host, size_t host_size, char *stage, size_t stage_size) {
   if (!worker || !element || !host_size || !stage_size) {
      return FALSE;
   }
   g_strlcpy(host, worker, host_size);
   g_strlcpy(stage, element, stage_size);
   guint slot = 0;
   char extra = 0;
   if (sscanf(worker, "proc.lv2.%u%c", &slot, &extra) != 1 || slot < 1 || slot > RR_AUDIO_EFFECT_MAX || strcmp(element, "effect")) {
      return TRUE;
   }
   rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
   if (!g_atomic_int_get(&fx->active) || !fx->chain_host || fx->chain_host > RR_AUDIO_EFFECT_MAX) {
      return TRUE;
   }
   rr_lv2_effect_t *root = &lv2_effects[fx->chain_host - 1];
   /* Public block names stay stable; actual worker IDs are generation-
    * qualified so a retired process cannot impersonate the new worker. */
   g_strlcpy(host, root->name, host_size);
   if (fx->chain_host != slot || root->chain_tail != slot)
      g_snprintf(stage, stage_size, "effect_%u", slot);
   return TRUE;
}
/* A virtual stage shares the health of its actual subprocess owner. */
static gboolean audio_lv2_stage_failed(const rr_lv2_effect_t *fx) {
   if (g_atomic_int_get(&fx->failed)) {
      return TRUE;
   }
   if (!fx->chain_host || fx->chain_host > RR_AUDIO_EFFECT_MAX) {
      return FALSE;
   }
   const rr_lv2_effect_t *host = &lv2_effects[fx->chain_host - 1];
   return host != fx && (!g_atomic_int_get(&host->active) || g_atomic_int_get(&host->failed));
}
/* Resolve real, active effect outputs rather than treating a processor node ID
 * as an arbitrary decoded stream. */
static gint audio_lv2_output_owner(const char *id) {
   if (!id || !*id) {
      return -1;
   }
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      rr_lv2_effect_t *fx = &lv2_effects[i];
      if (!g_atomic_int_get(&fx->active) || audio_lv2_stage_failed(fx)) {
         continue;
      }
      for (guint ch = 0; ch < fx->channels; ch++) {
         if (fx->output_stream[ch][0] && !strcmp(id, fx->output_stream[ch])) {
            return (gint)i;
         }
      }
   }
   return -1;
}

/* Bounded upstream traversal: a new link must not form a DSP feedback loop. */
static gboolean audio_lv2_would_cycle(guint destination, const char *source) {
   gint root = audio_lv2_output_owner(source);
   gboolean seen[RR_AUDIO_EFFECT_MAX] = {FALSE};
   gint queue[RR_AUDIO_EFFECT_MAX];
   guint head = 0, tail = 0;
   if (root < 0) {
      return FALSE;
   }
   seen[root] = TRUE;
   queue[tail++] = root;
   while (head < tail) {
      gint slot = queue[head++];
      if ((guint)slot + 1 == destination) {
         return TRUE;
      }
      rr_lv2_effect_t *fx = &lv2_effects[slot];
      for (guint ch = 0; ch < 2; ch++) {
         gint upstream = audio_lv2_output_owner(fx->source[ch]);
         if (upstream >= 0 && !seen[upstream]) {
            seen[upstream] = TRUE;
            queue[tail++] = upstream;
         }
      }
   }
   return FALSE;
}

static gboolean audio_lv2_source_present(const char *id) {
   if (audio_local_sdr_source_id(id)) {
      return TRUE; /* The saved RX tap is silent until a producer connects. */
   }
   if (audio_oscillator_source_present(id)) {
      return TRUE;
   }
   if (id && g_str_has_prefix(id, "soundboard.")) {
      unsigned slot = 0;
      rr_soundboard_info_t board;
      return soundboard_port(id, &slot, NULL) && rr_soundboard_get(slot, &board);
   }
   /* Capture endpoints do not appear in the network RX stream directory. */
   if (id && (!strcmp(id, "local.dsp0.mic.lq") ||
              (!strcmp(id, "local.dsp0.mic.hq") && audio_primary_capture_selected())))
      return TRUE;
   for (unsigned i = 0; id && i < extra_audio_count; i++) {
      const rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) continue;
      char hq[64];
      audio_extra_hq_name(ep->id, hq, sizeof(hq));
      if (!strcmp(id, ep->id) || !strcmp(id, hq))
         return TRUE;
   }
   if (audio_lv2_output_owner(id) >= 0) {
      return TRUE;
   }
   /* The common PCM registry includes generated and processed sources,
    * which are intentionally absent from the network RX catalog. */
   if (audio_modem_capture_source_rate(id)) {
      return TRUE;
   }
   struct rrclient_rx_stream streams[128] = {0};
   size_t count = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));

   /* The server's RF/source rate is metadata, not the PCM rate delivered by the client decoder. RX callbacks feed LV2 with 16k mono S16 PCM. */
   for (size_t i = 0; i < count; i++) {
      if (!strcmp(streams[i].id, id)) {
         return TRUE;
      }
   }

   return FALSE;
}

/* The oscillator and soundboard effect taps currently supply legacy 16k
 * PCM. A separate HQ speaker subscription must not promote the worker's
 * input caps when its producer actually sends 16k frames. */
static unsigned audio_lv2_source_rate(const char *source) {
   if (!source || !*source || audio_oscillator_source_present(source) ||
       g_str_has_prefix(source, "soundboard."))
      return 16000;
   const unsigned rate = audio_modem_capture_source_rate(source);
   return rate ? rate : 16000;
}
static gboolean audio_lv2_wants(const char *source) {
   if (!source || !*source) return FALSE;
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      const rr_lv2_effect_t *fx = &lv2_effects[i];
      if (g_atomic_int_get(&fx->active) &&
          (!strcmp(fx->source[0], source) || !strcmp(fx->source[1], source)))
         return TRUE;
   }
   return FALSE;
}
static gboolean audio_lv2_factory_safe(const char *factory) {
   if (!factory || !*factory || strlen(factory) > 90) {
      return FALSE;
   }

   for (const unsigned char *c = (const unsigned char *)factory; *c; ++c) {
      if (!g_ascii_isalnum(*c) && *c != '-' && *c != '_') {
         return FALSE;
      }
   }

   return TRUE;
}

static gboolean audio_lv2_feed(const char *source, const void *samples, size_t bytes);

/* X/Y/Z are TX left/right/both. RX routes retain their legacy L/R/S encoding. */
static gboolean audio_lv2_tx_route(char route) {
   return route == 'X' || route == 'Y' || route == 'Z';
}
static gboolean audio_lv2_apply_output(const char *id, char route) {
   const gboolean tx = audio_lv2_tx_route(route);
   rr_audio_engine_t *owner = id ? audio_stream_engine(id) : NULL;
   rr_pcm_stream_format_t format = {0};
   if (!owner || !rr_audio_engine_stream_format(owner, id, &format))
      return FALSE;
   if (tx && (!tx_engine || format.sample_rate_hz != 16000)) {
      /* A native-rate RX effect cannot feed the 16k encoder without an
       * explicit converter. Never let an invalid TX route fall through to
       * the default loudspeaker route. */
      rr_audio_engine_route(owner, id, 'M');
      return FALSE;
   }
   if (tx) {
      if (!rr_audio_engine_add_stream(tx_engine, id))
         return FALSE;
      if (!rr_audio_engine_route(tx_engine, id, route == 'X' ? 'L' : route == 'Y' ? 'R' : 'S'))
         return FALSE;
   } else if (tx_engine) {
      rr_audio_engine_remove_stream(tx_engine, id);
   }
   return rr_audio_engine_route(owner, id, tx ? 'M' : route);
}
static void audio_lv2_push_output(const char *id, char route,
                                  const int16_t *pcm, size_t frames) {
   /* The common source entrypoint guarantees the same epoch gate, native
    * clock, utility taps and mixer registration as other processed sources.
    * It also fans out to other explicitly connected LV2 stages once. */
   audio_local_rx_push_pcm(id, pcm, frames);
   rr_audio_stream_status_t output_status = {0};
   if (audio_lv2_tx_route(route) &&
       audio_local_rx_status(id, &output_status) &&
       output_status.source.sample_rate_hz == 16000) {
      /* The explicit mixer route determines PCM delivery. The room
       * transport independently enforces PTT and authenticated grants. */
      if (!rr_local_modem_tx_in_progress() && tx_engine)
         rr_audio_engine_push(tx_engine, id, pcm, frames);
   }
}
static void audio_lv2_result_active(const char *name, const void *samples, size_t bytes, void *user) {
   rr_lv2_effect_t *fx = user;

   if (!fx || !name || !rx_engine || !samples || !bytes || (bytes & 1) ||
       !g_atomic_int_get(&fx->active) || g_atomic_int_get(&fx->failed)) {
      return;
   }
   /* fwdsp supplies its unqualified processor name to callbacks. An old
    * generation may still have a queued frame after the new worker starts.
    * Do not deliver PCM under the replacement worker's slot/configuration. */
   const char *current = g_str_has_prefix(fx->name, "proc.") ? fx->name + 5 : fx->name;
   if (strcmp(current, name)) {
      return;
   }

   /* A consolidated subprocess produces only the final stage's PCM. */
   rr_lv2_effect_t *last = fx->chain_tail && fx->chain_tail <= RR_AUDIO_EFFECT_MAX ? &lv2_effects[fx->chain_tail - 1] : fx;
   if (!g_atomic_int_get(&last->active) || !last->output_stream[0][0]) {
      return;
   }
   if (fx->channels == 1) {
      audio_lv2_push_output(last->output_stream[0], last->output[0], samples, bytes / sizeof(int16_t));
   } else {
      if (!last->output_stream[1][0] || (bytes % (2 * sizeof(int16_t)))) {
         return;
      }
      const int16_t *pcm = samples;
      size_t frames = bytes / (2 * sizeof(int16_t));
      int16_t left[1024], right[1024];

      for (size_t offset = 0; offset < frames; offset += G_N_ELEMENTS(left)) {
         size_t n = MIN(frames - offset, G_N_ELEMENTS(left));

         for (size_t i = 0; i < n; i++) {
            left[i] = pcm[2 * (offset + i)];
            right[i] = pcm[2 * (offset + i) + 1];
         }

         audio_lv2_push_output(last->output_stream[0], last->output[0], left, n);
         audio_lv2_push_output(last->output_stream[1], last->output[1], right, n);
      }
   }
}

/* The callback can synchronously fan out into native/hq mixers and utility
 * effects. Old workers must not have any output callback in flight when
 * their stream/slot ownership is retired. Keep the lock outside the body
 * so every early return also releases it. */
static void audio_lv2_result(const char *name, const void *samples, size_t bytes, void *user) {
   g_mutex_lock(&lv2_output_lock);
   audio_lv2_result_active(name, samples, bytes, user);
   g_mutex_unlock(&lv2_output_lock);
}

/* Candidate worker callbacks are discarded until publication. During
 * retirement an old generation can never be mistaken for the new owner. */
static void audio_lv2_shadow_result(const char *name, const void *samples,
                                    size_t bytes, void *user) {
   rr_lv2_shadow_t *worker = user;
   if (!worker || !worker->owner) return;
   g_mutex_lock(&lv2_output_lock);
   if (worker->owner->shadow == worker && !g_atomic_int_get(&worker->failed))
      audio_lv2_result_active(name, samples, bytes, worker->owner);
   g_mutex_unlock(&lv2_output_lock);
}
static gpointer audio_lv2_shadow_writer(gpointer user) {
   rr_lv2_shadow_t *worker = user;
   for (;;) {
      rr_lv2_pcm_packet_t *packet = g_async_queue_pop(worker->queue);
      if (packet == &worker->stop_packet) break;
      if (!packet) continue;
      if (!fwdsp_pcm_write_fd(worker->input_fd, packet->pcm, packet->bytes)) {
         g_atomic_int_set(&worker->failed, TRUE);
         g_mutex_lock(&lv2_effect_lock);
         if (worker->owner && worker->owner->shadow == worker)
            g_atomic_int_set(&worker->owner->failed, TRUE);
         g_mutex_unlock(&lv2_effect_lock);
      }
      g_async_queue_push(worker->available, packet);
      if (g_atomic_int_get(&worker->failed)) break;
   }
   return NULL;
}

static gpointer audio_lv2_writer(gpointer user) {
   rr_lv2_effect_t *fx = user;

   for (;;) {
      rr_lv2_pcm_packet_t *packet = g_async_queue_pop(fx->queue);

      if (!packet) {
         continue;
      }

      if (packet == &fx->stop_packet) {
         break;
      }

      if (!fwdsp_pcm_write_fd(fx->input_fd, packet->pcm, packet->bytes)) {
         g_atomic_int_set(&fx->failed, TRUE);
      }
      g_async_queue_push(fx->available, packet);

      if (g_atomic_int_get(&fx->failed)) {
         break;
      }
   }

   return NULL;
}

static gboolean audio_lv2_feed_format(const char *source, const void *samples,
                                      size_t bytes, unsigned sample_rate) {
   if (sample_rate != 16000 && sample_rate != 44100 && sample_rate != 48000)
      return FALSE;
   if (!lv2_effect_ready || !source || !*source || !samples || !bytes || bytes > sizeof(((rr_lv2_pcm_packet_t *)0)->pcm) || (bytes & 1)) {
      return FALSE;
   }

   if (!g_mutex_trylock(&lv2_effect_lock)) {
      return FALSE;
   }
   gboolean accepted = FALSE;

   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      rr_lv2_effect_t *fx = &lv2_effects[i];

      rr_lv2_shadow_t *shadow = fx->shadow;
      GAsyncQueue *queue = shadow ? shadow->queue : fx->queue;
      GAsyncQueue *available = shadow ? shadow->available : fx->available;
      if (!g_atomic_int_get(&fx->active) || g_atomic_int_get(&fx->failed) ||
          (shadow && g_atomic_int_get(&shadow->failed)) ||
          fx->rate_hz != sample_rate || !queue || !available) {
         continue;
      }
      const gboolean left = !strcmp(fx->source[0], source);
      const gboolean right = fx->source[1][0] && !strcmp(fx->source[1], source);
      if (!left && !right) {
         continue;
      }

      if (fx->channels == 1 && fx->source[0][0] && fx->source[1][0]) {
         /* Explicit stereo-to-mono patch: align the two streams by sample
          * arrival order and average with headroom, never auto-connect.
          * One selected channel alone goes through the ordinary mono path. */
         const guint frames = (guint)(bytes / sizeof(int16_t));
         const int16_t *pcm = samples;
         for (guint ch = 0; ch < 2; ch++) {
            if (!(ch ? right : left)) {
               continue;
            }
            guint held = fx->pending_frames[ch];
            if (held + frames > G_N_ELEMENTS(fx->pending[ch])) {
               guint drop = held + frames - G_N_ELEMENTS(fx->pending[ch]);
               memmove(fx->pending[ch], fx->pending[ch] + drop, (held - drop) * sizeof(int16_t));
               held -= drop;
               fx->dropped += drop;
            }
            memcpy(fx->pending[ch] + held, pcm, bytes);
            fx->pending_frames[ch] = held + frames;
         }
         guint ready = MIN(fx->pending_frames[0], fx->pending_frames[1]);
         while (ready) {
            rr_lv2_pcm_packet_t *packet = g_async_queue_try_pop(available);
            if (!packet) {
               fx->dropped += ready;
               break;
            }
            guint n = MIN(ready, (guint)(sizeof(packet->pcm) / sizeof(int16_t)));
            int16_t *out = (int16_t *)packet->pcm;
            for (guint j = 0; j < n; j++) {
               out[j] = (int16_t)(((int)fx->pending[0][j] + (int)fx->pending[1][j]) / 2);
            }
            packet->bytes = (uint16_t)(n * sizeof(int16_t));
            g_async_queue_push(queue, packet);
            char id[64];
            g_snprintf(id, sizeof(id), "proc.lv2.%u", i+1);
            rr_audio_graph_pcm_account(id, FALSE, n);
            for (guint ch = 0; ch < 2; ch++) {
               fx->pending_frames[ch] -= n;
               memmove(fx->pending[ch], fx->pending[ch] + n, fx->pending_frames[ch] * sizeof(int16_t));
            }
            ready = MIN(fx->pending_frames[0], fx->pending_frames[1]);
         }
      } else if (fx->channels == 1) {
         rr_lv2_pcm_packet_t *packet = g_async_queue_try_pop(available);
         if (!packet) {
            fx->dropped++;
            accepted = TRUE;
            continue;
         }
         packet->bytes = (uint16_t)bytes;
         memcpy(packet->pcm, samples, bytes);
         g_async_queue_push(queue, packet);
         char id[64];
         g_snprintf(id, sizeof(id), "proc.lv2.%u", i+1);
         rr_audio_graph_pcm_account(id, FALSE, bytes / sizeof(int16_t));
      } else {
         guint frames = (guint)(bytes / sizeof(int16_t));
         /* One mono source can feed both explicitly wired stereo sockets.
          * Separate sources remain independently queued per channel. */
         for (guint channel = 0; channel < 2; channel++) {
            if (!(channel ? right : left)) {
               continue;
            }
            guint held = fx->pending_frames[channel];
            if (held + frames > G_N_ELEMENTS(fx->pending[channel])) {
               guint discard = held + frames - G_N_ELEMENTS(fx->pending[channel]);
               memmove(fx->pending[channel], fx->pending[channel] + discard, (held - discard) * sizeof(int16_t));
               held -= discard;
               fx->dropped += discard;
            }
            memcpy(fx->pending[channel] + held, samples, bytes);
            fx->pending_frames[channel] = held + frames;
         }
         guint ready = MIN(fx->pending_frames[0], fx->pending_frames[1]);
         while (ready) {
            rr_lv2_pcm_packet_t *packet = g_async_queue_try_pop(available);

            if (!packet) {
               fx->dropped += ready;
               break;
            }
            guint n = MIN(ready, (guint)(sizeof(packet->pcm) / (2 * sizeof(int16_t))));
            int16_t *out = (int16_t *)packet->pcm;

            for (guint j = 0; j < n; j++) {
               out[2 * j] = fx->pending[0][j];
               out[2 * j + 1] = fx->pending[1][j];
            }

            packet->bytes = (uint16_t)(n * 2 * sizeof(int16_t));
            g_async_queue_push(queue, packet);
            char id[64];
            g_snprintf(id, sizeof(id), "proc.lv2.%u", i+1);
            rr_audio_graph_pcm_account(id, FALSE, n);

            for (guint ch = 0; ch < 2; ch++) {
               fx->pending_frames[ch] -= n;
               memmove(fx->pending[ch], fx->pending[ch] + n, fx->pending_frames[ch] * sizeof(int16_t));
            }

            ready = MIN(fx->pending_frames[0], fx->pending_frames[1]);
         }
      }
      accepted = TRUE;
   }

   g_mutex_unlock(&lv2_effect_lock);

   return accepted;
}

static gboolean audio_lv2_feed(const char *source, const void *samples, size_t bytes) {
   return audio_lv2_feed_format(source, samples, bytes, 16000);
}

/* A shadow process is independently owned until its final output callback
 * has returned and its input writer is joined. No slot/stream cleanup here:
 * the replacement and retired process refer to the same public graph pin. */
static void audio_lv2_shadow_destroy(rr_lv2_shadow_t *worker) {
   if (!worker) return;
   if (worker->queue && worker->writer)
      g_async_queue_push(worker->queue, &worker->stop_packet);
   if (worker->input_fd >= 0 && worker->writer) {
#ifdef _WIN32
      shutdown((SOCKET)worker->input_fd, SD_SEND);
#else
      shutdown(worker->input_fd, SHUT_WR);
#endif
   }
   if (worker->writer) g_thread_join(worker->writer);
   if (worker->input_fd >= 0) close(worker->input_fd);
   if (worker->name[0]) fwdsp_processor_stop(worker->name);
   if (worker->queue) g_async_queue_unref(worker->queue);
   if (worker->available) g_async_queue_unref(worker->available);
   g_free(worker);
}
/* Prepare while the current effect continues to run. This is a PCM process
 * preflight, not publication: all callbacks from the candidate are ignored
 * until its generation becomes the slot's current owner. */
static rr_lv2_shadow_t *audio_lv2_shadow_prepare(rr_lv2_effect_t *owner, guint slot,
                                                 unsigned rate,
                                                 const char *candidate_pipeline) {
   rr_lv2_shadow_t *worker = g_try_new0(rr_lv2_shadow_t, 1);
   if (!worker) return NULL;
   worker->owner = owner;
   worker->input_fd = -1;
   g_snprintf(worker->name, sizeof(worker->name), "proc.lv2.%u.g%u",
              slot, ++lv2_worker_generation);
   gchar *pipeline = g_strdup_printf(
      "appsrc name=processor-src is-live=true format=time do-timestamp=true "
      "caps=audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
      "queue max-size-buffers=8 leaky=downstream ! audioconvert ! audioresample ! "
      "%s name=effect ! audioconvert ! audioresample ! "
      "audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
      "appsink name=processor-sink sync=false max-buffers=8 drop=true",
      rate, owner->channels, owner->factory, rate, owner->channels);
   gboolean started = fwdsp_audio_native_processor_start(
      worker->name, candidate_pipeline ? candidate_pipeline : pipeline,
      audio_lv2_shadow_result, worker);
   g_free(pipeline);
   if (!started) {
      worker->name[0] = 0;
      audio_lv2_shadow_destroy(worker);
      return NULL;
   }
   worker->input_fd = fwdsp_processor_dup_input(worker->name);
   if (worker->input_fd < 0) {
      audio_lv2_shadow_destroy(worker);
      return NULL;
   }
#ifdef _WIN32
   u_long nonblocking = 1;
   if (ioctlsocket((SOCKET)worker->input_fd, FIONBIO, &nonblocking) != 0) {
      audio_lv2_shadow_destroy(worker);
      return NULL;
   }
#else
   int flags = fcntl(worker->input_fd, F_GETFL, 0);
   if (flags >= 0) fcntl(worker->input_fd, F_SETFL, flags | O_NONBLOCK);
#endif
   worker->queue = g_async_queue_new();
   worker->available = g_async_queue_new();
   for (guint i = 0; i < G_N_ELEMENTS(worker->packets); i++)
      g_async_queue_push(worker->available, &worker->packets[i]);
   worker->writer = g_thread_new("lv2-shadow-input", audio_lv2_shadow_writer, worker);
   worker->target_rate = rate;
   worker->staged_us = g_get_monotonic_time();
   /* For live appsrc effects, the PLAYING transition may await preroll.
    * Warm the unpublished candidate with silence; all of its output is
    * discarded until ownership publication, never sent to the mixer. */
   /* One 20ms packet is sufficient to unblock live appsrc preroll,
    * without filling a small nonblocking Windows child pipe. */
   rr_lv2_pcm_packet_t *warm = g_async_queue_try_pop(worker->available);
   if (warm) {
      const guint bytes = MIN((guint)sizeof(warm->pcm),
                             (rate / 50u) * owner->channels * sizeof(int16_t));
      memset(warm->pcm, 0, bytes);
      warm->bytes = (uint16_t)bytes;
      g_async_queue_push(worker->queue, warm);
   }
   return worker;
}
/* Never block the core while a new LV2 pipeline is transitioning to
 * PLAYING. Poll the explicit child acknowledgment on subsequent core
 * maintenance passes, leaving the old generation fully operational. */
static rr_lv2_shadow_t *audio_lv2_shadow_wait_ready(
      rr_lv2_effect_t *owner, guint slot, unsigned rate,
      const char *pipeline, gboolean *waiting) {
   *waiting = FALSE;
   if (owner->preparing && owner->preparing->target_rate != rate) {
      rr_lv2_shadow_t *obsolete = owner->preparing;
      owner->preparing = NULL;
      audio_lv2_shadow_destroy(obsolete);
   }
   if (!owner->preparing) {
      owner->preparing = audio_lv2_shadow_prepare(owner, slot, rate, pipeline);
      if (!owner->preparing) return NULL;
      *waiting = TRUE;
      return NULL;
   }
   if (!g_atomic_int_get(&owner->preparing->failed) &&
       fwdsp_audio_native_processor_ready(owner->preparing->name))
      return owner->preparing;
   if (!g_atomic_int_get(&owner->preparing->failed) &&
       g_get_monotonic_time() - owner->preparing->staged_us < 5000000) {
      *waiting = TRUE;
      return NULL;
   }
   Log(LOG_WARN, "audio.lv2",
       "Replacement LV2 worker %s did not acknowledge GStreamer PLAYING; active generation unchanged",
       owner->preparing->name);
   rr_lv2_shadow_t *bad = owner->preparing;
   owner->preparing = NULL;
   audio_lv2_shadow_destroy(bad);
   return NULL;
}
/* Retire the original slot-embedded writer without deleting its graph pins.
 * New PCM dispatch already targets the prepared shadow's independent queue. */
static void audio_lv2_retire_embedded_worker(rr_lv2_effect_t *fx,
                                             const char *old_name) {
   if (fx->queue && fx->writer) g_async_queue_push(fx->queue, &fx->stop_packet);
   if (fx->input_fd >= 0 && fx->writer) {
#ifdef _WIN32
      shutdown((SOCKET)fx->input_fd, SD_SEND);
#else
      shutdown(fx->input_fd, SHUT_WR);
#endif
   }
   if (fx->writer) g_thread_join(fx->writer);
   if (fx->input_fd >= 0) close(fx->input_fd);
   if (old_name && *old_name) fwdsp_processor_stop(old_name);
   if (fx->queue) g_async_queue_unref(fx->queue);
   if (fx->available) g_async_queue_unref(fx->available);
   fx->writer = NULL;
   fx->queue = fx->available = NULL;
   fx->input_fd = -1;
}

static void audio_lv2_stop(unsigned slot, gboolean forget) {
   if (!slot || slot > RR_AUDIO_EFFECT_MAX) {
      return;
   }
   rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
   g_mutex_lock(&lv2_effect_lock);
   g_atomic_int_set(&fx->active, FALSE);
   rr_lv2_shadow_t *shadow = fx->shadow;
   rr_lv2_shadow_t *preparing = fx->preparing;
   fx->preparing = NULL;
   GAsyncQueue *queue = fx->queue, *available = fx->available;
   GThread *writer = fx->writer;
   fx->writer = NULL;

   if (queue && writer) {
      g_async_queue_push(queue, &fx->stop_packet);
   }
   g_mutex_unlock(&lv2_effect_lock);

   /* A callback that already passed the active test may still be feeding a
    * downstream consumer. Drain it before stopping the process, replacing
    * stream aliases or clearing the slot's metadata. */
   g_mutex_lock(&lv2_output_lock);
   g_mutex_lock(&lv2_effect_lock);
   fx->shadow = NULL; /* Neither old nor new callback can publish now. */
   g_mutex_unlock(&lv2_effect_lock);
   g_mutex_unlock(&lv2_output_lock);

   /* The input descriptor belongs to this worker thread, not to the fwdsp registry. Shutdown unblocks any in-flight framed write before joining, so a wedged
    * LV2 plugin cannot freeze the core on removal. */
   if (fx->name[0] && fx->input_fd >= 0 && writer) {
#ifdef _WIN32
      shutdown((SOCKET)fx->input_fd, SD_SEND);
#else
      shutdown(fx->input_fd, SHUT_WR);
#endif
   }

   if (writer) {
      g_thread_join(writer);
   }

   if (fx->name[0] && fx->input_fd >= 0) {
      close(fx->input_fd);
   }
   fx->input_fd = -1;

   if (preparing) audio_lv2_shadow_destroy(preparing);
   if (shadow) audio_lv2_shadow_destroy(shadow);
   if (fx->name[0]) {
      if (!shadow) fwdsp_processor_stop(fx->name);

      if (rx_engine) {
         for (guint ch = 0; ch < (fx->channels ? fx->channels : 1); ch++) {
            if (fx->output_stream[ch][0]) {
               audio_local_rx_stop(fx->output_stream[ch]);
               if (tx_engine) {
                  rr_audio_engine_remove_stream(tx_engine, fx->output_stream[ch]);
               }
            }
         }
      }
   }

   if (queue) {
      g_async_queue_unref(queue);
   }

   if (available) {
      g_async_queue_unref(available);
   }
   g_mutex_lock(&lv2_effect_lock);
   fx->queue = fx->available = NULL;
   memset(fx->source, 0, sizeof(fx->source));
   memset(fx->output_stream, 0, sizeof(fx->output_stream));
   fx->factory[0] = fx->name[0] = 0;
   fx->output[0] = fx->output[1] = 'M';
   fx->channels = 0;
   fx->rate_hz = 0;
   fx->chain_host = fx->chain_tail = 0;
   fx->chain_count = 0;
   fx->pending_frames[0] = fx->pending_frames[1] = 0;
   g_atomic_int_set(&fx->failed, FALSE);
   g_mutex_unlock(&lv2_effect_lock);

   if (forget) {
      char *key = g_strdup_printf("audio.lv2.%u.factory", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.source", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.server", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.uuid", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.output", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.source-right", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.output-right", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.channels", slot);
      rrclient_database_setting_set(key, "");
      g_free(key);
   }
}

/* A stereo effect has two independently routed mono output identities.
 * Stage all their downstream SRCs before moving either stream. A single
 * rr_audio_engine mixer critical section changes both clock domains
 * together, even when the change stays within 44.1/48 kHz HQ playback. */
/* Stage and commit every advertised PCM output of a worker group.
 * Each output is a mono source, even for a stereo effect. The batch may
 * cross mixers or change its rate without moving between mixers. */
static gboolean audio_lv2_migrate_stage_outputs(const guint *slots,
                                                 guint stages, unsigned rate) {
   rr_audio_utility_rate_plan_t *plans[RR_AUDIO_EFFECT_MAX * 2] = {0};
   const char *ids[RR_AUDIO_EFFECT_MAX * 2] = {0};
   rr_pcm_stream_format_t formats[RR_AUDIO_EFFECT_MAX * 2] = {0};
   unsigned count = 0;
   if (!slots || !stages || stages > RR_AUDIO_EFFECT_MAX) return FALSE;
   for (guint i = 0; i < stages; i++) {
      if (!slots[i] || slots[i] > RR_AUDIO_EFFECT_MAX) return FALSE;
      rr_lv2_effect_t *stage = &lv2_effects[slots[i] - 1];
      if (!stage->channels || stage->channels > 2) return FALSE;
      for (guint ch = 0; ch < stage->channels; ch++) {
         if (!stage->output_stream[ch][0]) return FALSE;
         ids[count] = stage->output_stream[ch];
         formats[count++] = (rr_pcm_stream_format_t){rate, 1, RR_PCM_S16LE};
      }
   }
   gboolean ok = FALSE;
   g_rec_mutex_lock(&rx_source_epoch_lock);
   rr_audio_engine_t *from = audio_stream_engine(ids[0]);
   rr_audio_engine_t *to = rate <= 16000 ? rx_engine : hq_engine;
   if (!from || !to) goto done;
   for (guint i = 0; i < count; i++) {
      if (audio_stream_engine(ids[i]) != from) goto done;
      plans[i] = rr_audio_utility_rate_plan_prepare(ids[i], &formats[i]);
      if (!plans[i]) goto done;
   }
   ok = rr_audio_engine_migrate_streams_formats(from, to, ids, formats, count);
   if (ok) {
      for (guint i = 0; i < count; i++)
         rr_audio_utility_rate_plan_commit(plans[i]);
   }
done:
   for (guint i = 0; i < count; i++)
      rr_audio_utility_rate_plan_free(plans[i]);
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   return ok;
}
/* A standalone mono/stereo stage prepares its replacement before
 * quiescing any output callback. Publication replaces the worker owner
 * only after every public output has accepted the new PCM clock. */
static gboolean audio_lv2_retune_standalone(rr_lv2_effect_t *fx, guint slot,
                                            unsigned new_rate) {
   if (!fx || slot < 1 || slot > RR_AUDIO_EFFECT_MAX ||
       (fx->channels != 1 && fx->channels != 2) ||
       fx->chain_host != slot || fx->chain_tail != slot ||
       !g_atomic_int_get(&fx->active) || !fx->output_stream[0][0] ||
       (fx->channels == 2 && !fx->output_stream[1][0]) ||
       (new_rate != 16000 && new_rate != 44100 && new_rate != 48000) ||
       audio_lv2_tx_route(fx->output[0]) ||
       (fx->channels == 2 && audio_lv2_tx_route(fx->output[1])))
      return FALSE;
   if (fx->rate_hz == new_rate) return TRUE;
   if (fx->source[1][0] &&
       audio_lv2_source_present(fx->source[1]) &&
       audio_lv2_source_rate(fx->source[1]) != new_rate)
      return FALSE;

   gboolean waiting = FALSE;
   rr_lv2_shadow_t *candidate =
      audio_lv2_shadow_wait_ready(fx, slot, new_rate, NULL, &waiting);
   if (!candidate) return waiting; /* An in-progress worker never interrupts FX. */

   /* Stop producer enrollment, then wait for any callback already using
    * the old stream clock. Do not hold source-epoch or effect locks while
    * draining: the callback needs those locks for downstream fanout. */
   g_mutex_lock(&lv2_effect_lock);
   g_atomic_int_set(&fx->active, FALSE);
   g_mutex_unlock(&lv2_effect_lock);
   g_mutex_lock(&lv2_output_lock);
   g_mutex_unlock(&lv2_output_lock);

   const rr_pcm_stream_format_t format = {new_rate, 1, RR_PCM_S16LE};
   gboolean migrated = fx->channels == 1 ?
      audio_local_rx_start_format(fx->output_stream[0], &format) :
      audio_lv2_migrate_stage_outputs(&slot, 1, new_rate);
   if (!migrated) {
      g_atomic_int_set(&fx->active, TRUE);
      fx->preparing = NULL;
      audio_lv2_shadow_destroy(candidate);
      Log(LOG_WARN, "audio.lv2", "Rejected effect %u bus migration to %u Hz; preserving old process",
          slot, new_rate);
      return FALSE;
   }

   /* Publication changes the generation and the input dispatch target
    * together. The mutex also prevents output callbacks from observing
    * a generation with the wrong public stream format. */
   g_mutex_lock(&lv2_output_lock);
   g_mutex_lock(&lv2_effect_lock);
   rr_lv2_shadow_t *old_shadow = fx->shadow;
   char old_name[sizeof(fx->name)];
   g_strlcpy(old_name, fx->name, sizeof(old_name));
   fx->preparing = NULL;
   fx->shadow = candidate;
   fx->rate_hz = new_rate;
   g_strlcpy(fx->name, candidate->name, sizeof(fx->name));
   fx->pending_frames[0] = fx->pending_frames[1] = 0;
   g_atomic_int_set(&fx->failed, FALSE);
   g_atomic_int_set(&fx->active, TRUE);
   g_mutex_unlock(&lv2_effect_lock);
   g_mutex_unlock(&lv2_output_lock);

   /* The old callback identity is invalid now, even if it delivers
    * queued frames while its writer and subprocess drain. */
   if (old_shadow)
      audio_lv2_shadow_destroy(old_shadow);
   else
      audio_lv2_retire_embedded_worker(fx, old_name);
   /* The retired embedded writer can set fx->failed while it drains.
    * Only the new worker is authoritative for health after publication. */
   g_atomic_int_set(&fx->failed, g_atomic_int_get(&candidate->failed));
   char public_id[32];
   g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", slot);
   audio_restore_effect_parameters(public_id);
   Log(LOG_INFO, "audio.lv2", "Live effect %u switched to %u Hz; retired %s",
       slot, new_rate, old_name);
   return TRUE;
}

static gboolean audio_lv2_start(const rr_audio_effect_request_t *req) {
   if (!req || !audio_enabled || !rx_engine || !audio_lv2_factory_safe(req->factory) || (req->source[0] && !audio_lv2_source_present(req->source))) {
      return FALSE;
   }
   guint slot = req->slot;

   if (!slot) {
      for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
         if (!g_atomic_int_get(&lv2_effects[i].active) && !lv2_effects[i].name[0]) {
            slot = i + 1;
            break;
         }
      }
   }

   if (!slot || slot > RR_AUDIO_EFFECT_MAX) {
      return FALSE;
   }

   if (audio_lv2_would_cycle(slot, req->source)) {
      Log(LOG_WARN, "audio.lv2", "Rejected cyclic LV2 input on slot %u", slot);
      return FALSE;
   }
   /* Source-native clock, negotiated before changing the live worker. */
   const unsigned rate = audio_lv2_source_rate(req->source);
   if (rate != 16000 && rate != 44100 && rate != 48000)
      return FALSE;
   /* Do not tear down a healthy worker if the requested second source has
    * another clock or a saved TX route cannot consume native-rate PCM. */
   char *right_key = g_strdup_printf("audio.lv2.%u.source-right", slot);
   char *right_source = rrclient_database_setting_get(right_key);
   g_free(right_key);
   const gboolean incompatible_right =
      right_source && *right_source && audio_lv2_source_present(right_source) &&
      audio_lv2_source_rate(right_source) != rate;
   g_free(right_source);
   if (incompatible_right) {
      Log(LOG_WARN, "audio.lv2", "Cannot retune effect %u: its two input sources have different PCM rates", slot);
      return FALSE;
   }
   if (rate != 16000) {
      for (guint ch = 0; ch < 2; ch++) {
         char *key = g_strdup_printf(ch ? "audio.lv2.%u.output-right" : "audio.lv2.%u.output", slot);
         char *value = rrclient_database_setting_get(key);
         g_free(key);
         const gboolean tx = value && *value && audio_lv2_tx_route(*value);
         g_free(value);
         if (tx && (ch == 0 || req->channels == 2)) {
            Log(LOG_WARN, "audio.lv2", "Cannot run %u Hz effect %u into 16 kHz TX without an explicit rate boundary", rate, slot);
            return FALSE;
         }
      }
   }
   /* A rate-only change is a make-before-break transition. The existing
    * process is untouched if preparation or mixer migration fails. */
   rr_lv2_effect_t *existing_fx = &lv2_effects[slot - 1];
   if (g_atomic_int_get(&existing_fx->active) &&
       (existing_fx->channels == 1 || existing_fx->channels == 2) &&
       (!req->channels || req->channels == existing_fx->channels) &&
       existing_fx->chain_host == slot &&
       existing_fx->chain_tail == slot &&
       !strcmp(existing_fx->factory, req->factory) &&
       !strcmp(existing_fx->source[0], req->source) &&
       existing_fx->rate_hz != rate)
      return audio_lv2_retune_standalone(existing_fx, slot, rate);
   /* A source may explicitly fan out to multiple effect inputs. Each
    * consumer has its own bounded async queue; only cycles are prohibited. */
   audio_lv2_stop(slot, FALSE);
   rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
   fx->input_fd = -1;
   fx->chain_host = fx->chain_tail = slot;
   fx->rate_hz = rate;
   g_snprintf(fx->name, sizeof(fx->name), "proc.lv2.%u.g%u",
              slot, ++lv2_worker_generation);
   char *channels_key = g_strdup_printf("audio.lv2.%u.channels", slot);
   char *saved_channels = rrclient_database_setting_get(channels_key);
   fx->channels = req->channels == 2 ? 2 : req->channels == 1 ? 1 : saved_channels && !strcmp(saved_channels, "2") ? 2 : 1;
   g_free(saved_channels);
   rrclient_database_setting_set(channels_key, fx->channels == 2 ? "2" : "1");
   g_free(channels_key);
   g_strlcpy(fx->source[0], req->source, sizeof(fx->source[0]));
   g_strlcpy(fx->factory, req->factory, sizeof(fx->factory));

   {
      /* A mono effect may have an explicitly configured second source for
       * a stereo-to-mono average, without changing its one-channel output. */
      char *key = g_strdup_printf("audio.lv2.%u.source-right", slot);
      char *saved = rrclient_database_setting_get(key);

      if (saved && audio_lv2_source_present(saved)) {
         g_strlcpy(fx->source[1], saved, sizeof(fx->source[1]));
      }
      g_free(saved);
      g_free(key);
   }

   for (guint ch = 0; ch < fx->channels; ch++) {
      char *key = g_strdup_printf(ch ? "audio.lv2.%u.output-right" : "audio.lv2.%u.output", slot);
      char *saved = rrclient_database_setting_get(key);
      fx->output[ch] = saved && strchr("LRSXYZ", saved[0]) && !saved[1] ? saved[0] : 'M';
      g_free(saved);
      g_free(key);

      if (fx->channels == 2) {
         g_snprintf(fx->output_stream[ch], sizeof(fx->output_stream[ch]), "proc.lv2.%u.%c", slot, ch ? 'R' : 'L');
      } else {
         g_snprintf(fx->output_stream[ch], sizeof(fx->output_stream[ch]), "proc.lv2.%u", slot);
      }
   }

   /* One native-rate worker clock; the GStreamer effect may internally
    * negotiate another rate, but the process boundary is always explicit. */
   char *pipeline = g_strdup_printf("appsrc name=processor-src is-live=true format=time do-timestamp=true "
                                    "caps=audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
                                    "queue max-size-buffers=8 leaky=downstream ! audioconvert ! audioresample ! "
                                    "%s name=effect ! audioconvert ! audioresample ! "
                                    "audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
                                    "appsink name=processor-sink sync=false max-buffers=8 drop=true",
                                    rate, fx->channels, req->factory, rate, fx->channels);

   for (guint ch = 0; ch < fx->channels; ch++) {
      const rr_pcm_stream_format_t format = {rate, 1, RR_PCM_S16LE};
      if (!audio_local_rx_start_format(fx->output_stream[ch], &format)) {
         for (guint j = 0; j < ch; j++) {
            audio_local_rx_stop(fx->output_stream[j]);
         }

         g_free(pipeline);
         fx->name[0] = 0;

         return FALSE;
      }
   }

   if (!fwdsp_audio_native_processor_start(fx->name, pipeline, audio_lv2_result, fx)) {
      for (guint ch = 0; ch < fx->channels; ch++) {
         audio_local_rx_stop(fx->output_stream[ch]);
      }

      fx->name[0] = 0;
      g_free(pipeline);

      return FALSE;
   }
   g_free(pipeline);
   fx->input_fd = fwdsp_processor_dup_input(fx->name);

   if (fx->input_fd < 0) {
      fwdsp_processor_stop(fx->name);

      for (guint ch = 0; ch < fx->channels; ch++) {
         audio_local_rx_stop(fx->output_stream[ch]);
      }

      fx->name[0] = 0;

      return FALSE;
   }
#ifdef _WIN32
   /* DSP worker input must be a nonblocking Winsock transport on Windows.
    * Reject incompatible descriptors instead of risking a stalled UI on
    * worker shutdown. */
   u_long nonblocking = 1;
   if (ioctlsocket((SOCKET)fx->input_fd, FIONBIO, &nonblocking) != 0) {
      Log(LOG_WARN, "audio.lv2", "No native nonblocking DSP worker socket (Winsock error %d)", WSAGetLastError());
      fwdsp_processor_stop(fx->name);
      close(fx->input_fd);
      fx->input_fd = -1;
      for (guint ch = 0; ch < fx->channels; ch++) {
         audio_local_rx_stop(fx->output_stream[ch]);
      }
      fx->name[0] = 0;
      return FALSE;
   }
#else
   int flags = fcntl(fx->input_fd, F_GETFL, 0);

   if (flags >= 0) {
      fcntl(fx->input_fd, F_SETFL, flags | O_NONBLOCK);
   }
#endif
   fx->queue = g_async_queue_new();
   fx->available = g_async_queue_new();

   for (guint i = 0; i < G_N_ELEMENTS(fx->packets); i++) {
      g_async_queue_push(fx->available, &fx->packets[i]);
   }

   g_atomic_int_set(&fx->failed, FALSE);
   g_atomic_int_set(&fx->active, TRUE);

   for (guint ch = 0; ch < fx->channels; ch++) {
      audio_lv2_apply_output(fx->output_stream[ch], fx->output[ch]);
   }

   struct rrclient_rx_stream streams[128];
   size_t n = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));
   fx->writer = g_thread_new("lv2-input", audio_lv2_writer, fx);
   char *key = g_strdup_printf("audio.lv2.%u.factory", slot);
   rrclient_database_setting_set(key, req->factory);
   g_free(key);
   key = g_strdup_printf("audio.lv2.%u.source", slot);
   rrclient_database_setting_set(key, req->source);
   g_free(key);

   /* Decoder stream identities are session-local. Persist server+UUID so a resumed station can reattach without rewriting its LV2 graph. */
   for (size_t i = 0; i < n; i++) {
      if (!strcmp(streams[i].id, req->source)) {
         key = g_strdup_printf("audio.lv2.%u.server", slot);
         rrclient_database_setting_set(key, streams[i].server);
         g_free(key);
         key = g_strdup_printf("audio.lv2.%u.uuid", slot);
         rrclient_database_setting_set(key, streams[i].uuid);
         g_free(key);
         break;
      }
   }

   char public_id[32];
   g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", slot);
   audio_restore_effect_parameters(public_id);
   Log(LOG_INFO, "audio.lv2", "Started independent effect %u: %s from %s (%u Hz)", slot, req->factory, req->source, rate);

   return TRUE;
}

/* Only linear, format-compatible, unbranched links can be collapsed without inventing a
 * mixer or silently dropping an independently routable effect output. Other
 * topologies retain the existing one-worker-per-effect implementation. */
typedef struct {
   gboolean present;
   char factory[96], source[2][64], output[2];
   guint channels;
} rr_lv2_chain_config_t;

static gint audio_lv2_chain_next(const rr_lv2_chain_config_t *cfg, guint parent) {
   const guint channels = cfg[parent].channels;
   if (!cfg[parent].present || (channels != 1 && channels != 2) || (channels == 1 && cfg[parent].source[1][0])) {
      return -1;
   }
   char output[2][48] = {{0}};
   for (guint ch = 0; ch < channels; ch++) {
      if (cfg[parent].output[ch] != 'M') {
         return -1;
      }
      if (channels == 2) {
         g_snprintf(output[ch], sizeof(output[ch]), "proc.lv2.%u.%c", parent + 1, ch ? 'R' : 'L');
      } else {
         g_snprintf(output[ch], sizeof(output[ch]), "proc.lv2.%u", parent + 1);
      }
   }
   gint consumer = -1;
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (!cfg[i].present || i == parent) {
         continue;
      }
      gboolean matched = FALSE;
      for (guint ch = 0; ch < cfg[i].channels; ch++) {
         for (guint src = 0; src < channels; src++) {
            matched |= !strcmp(cfg[i].source[ch], output[src]);
         }
      }
      if (!matched) {
         continue;
      }
      /* Reject fan-out, channel swaps and mono/stereo conversion. Those
       * topologies retain separately addressable fwdsp processes. */
      if (consumer >= 0 || cfg[i].channels != channels || (cfg[i].channels == 1 && cfg[i].source[1][0])) {
         return -1;
      }
      for (guint ch = 0; ch < channels; ch++) {
         if (strcmp(cfg[i].source[ch], output[ch])) {
            return -1;
         }
      }
      consumer = (gint)i;
   }
   return consumer;
}

/* One appsrc/appsink boundary for a complete chain. Each stage keeps a
 * slot-qualified GStreamer element name for independent parameter control. */
static gboolean audio_lv2_launch_chain(const rr_lv2_chain_config_t *cfg, const guint *slots, guint count) {
   if (count < 2 || count > RR_AUDIO_EFFECT_MAX || !rx_engine) {
      return FALSE;
   }
   guint root_slot = slots[0], last_slot = slots[count - 1];
   guint channels = cfg[root_slot - 1].channels;
   if (channels != 1 && channels != 2) {
      return FALSE;
   }
   const unsigned rate = audio_lv2_source_rate(cfg[root_slot - 1].source[0]);
   if (rate != 16000 && rate != 44100 && rate != 48000)
      return FALSE;
   if (cfg[root_slot - 1].source[1][0] &&
       audio_lv2_source_present(cfg[root_slot - 1].source[1]) &&
       audio_lv2_source_rate(cfg[root_slot - 1].source[1]) != rate)
      return FALSE;
   for (guint j = 0; j < count && rate != 16000; j++) {
      for (guint ch = 0; ch < channels; ch++)
         if (audio_lv2_tx_route(cfg[slots[j] - 1].output[ch]))
            return FALSE;
   }
   GString *pipeline = g_string_new(NULL);
   g_string_append_printf(pipeline,
                          "appsrc name=processor-src is-live=true format=time do-timestamp=true "
                          "caps=audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
                          "queue max-size-buffers=8 leaky=downstream ! audioconvert ! audioresample ! ",
                          rate, channels);
   for (guint j = 0; j < count; j++) {
      guint slot = slots[j];
      if (!slot || slot > RR_AUDIO_EFFECT_MAX || !cfg[slot - 1].present || cfg[slot - 1].channels != channels ||
          !audio_lv2_factory_safe(cfg[slot - 1].factory)) {
         g_string_free(pipeline, TRUE);
         return FALSE;
      }
      g_string_append_printf(pipeline, "%s name=effect_%u ! audioconvert ! audioresample ! ", cfg[slot - 1].factory, slot);
   }
   g_string_append_printf(pipeline,
                          "audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
                          "appsink name=processor-sink sync=false max-buffers=8 drop=true",
                          rate, channels);

   for (guint j = 0; j < count; j++) {
      guint slot = slots[j];
      rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
      fx->input_fd = -1;
      fx->channels = channels;
      fx->rate_hz = rate;
      fx->chain_host = root_slot;
      fx->chain_tail = last_slot;
      g_snprintf(fx->name, sizeof(fx->name), "proc.lv2.%u.g%u",
              slot, ++lv2_worker_generation);
      g_strlcpy(fx->factory, cfg[slot - 1].factory, sizeof(fx->factory));
      for (guint ch = 0; ch < channels; ch++) {
         if (channels == 2) {
            g_snprintf(fx->output_stream[ch], sizeof(fx->output_stream[ch]), "proc.lv2.%u.%c", slot, ch ? 'R' : 'L');
         } else {
            g_snprintf(fx->output_stream[ch], sizeof(fx->output_stream[ch]), "proc.lv2.%u", slot);
         }
         g_strlcpy(fx->source[ch], cfg[slot - 1].source[ch], sizeof(fx->source[ch]));
         fx->output[ch] = cfg[slot - 1].output[ch];
         const rr_pcm_stream_format_t format = {rate, 1, RR_PCM_S16LE};
         if (!audio_local_rx_start_format(fx->output_stream[ch], &format)) {
            goto failed;
         }
         audio_lv2_apply_output(fx->output_stream[ch], fx->output[ch]);
      }
   }

   rr_lv2_effect_t *root = &lv2_effects[root_slot - 1];
   if (!fwdsp_audio_native_processor_start(root->name, pipeline->str, audio_lv2_result, root)) {
      goto failed;
   }
   root->input_fd = fwdsp_processor_dup_input(root->name);
   if (root->input_fd < 0) {
      goto failed;
   }
#ifdef _WIN32
   u_long nonblocking = 1;
   if (ioctlsocket((SOCKET)root->input_fd, FIONBIO, &nonblocking) != 0) {
      Log(LOG_WARN, "audio.lv2", "No native nonblocking DSP chain socket (Winsock error %d)", WSAGetLastError());
      goto failed;
   }
#else
   int flags = fcntl(root->input_fd, F_GETFL, 0);
   if (flags >= 0) {
      fcntl(root->input_fd, F_SETFL, flags | O_NONBLOCK);
   }
#endif
   root->queue = g_async_queue_new();
   root->available = g_async_queue_new();
   for (guint j = 0; j < G_N_ELEMENTS(root->packets); j++) {
      g_async_queue_push(root->available, &root->packets[j]);
   }
   for (guint j = 0; j < count; j++) {
      g_atomic_int_set(&lv2_effects[slots[j] - 1].active, TRUE);
   }
   root->writer = g_thread_new("lv2-chain-input", audio_lv2_writer, root);
   root->chain_count = count;
   memcpy(root->chain_slots, slots, count * sizeof(slots[0]));
   char public_id[32];
   g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", root_slot);
   audio_restore_effect_parameters(public_id);
   Log(LOG_INFO, "audio.lv2", "Consolidated %u directly connected %u-channel LV2 stages into %s (%u Hz)", count, channels, root->name, rate);
   g_string_free(pipeline, TRUE);
   return TRUE;

failed:
   /* Stop the partial worker before releasing its stream aliases. */
   if (lv2_effects[root_slot - 1].name[0]) {
      fwdsp_processor_stop(lv2_effects[root_slot - 1].name);
   }
   if (lv2_effects[root_slot - 1].input_fd >= 0) {
      close(lv2_effects[root_slot - 1].input_fd);
   }
   for (guint j = 0; j < count; j++) {
      for (guint ch = 0; ch < channels; ch++) {
         if (lv2_effects[slots[j] - 1].output_stream[ch][0]) {
            audio_local_rx_stop(lv2_effects[slots[j] - 1].output_stream[ch]);
            if (tx_engine) {
               rr_audio_engine_remove_stream(tx_engine, lv2_effects[slots[j] - 1].output_stream[ch]);
            }
         }
      }
   }
   for (guint j = 0; j < count; j++) {
      rr_lv2_effect_t *fx = &lv2_effects[slots[j] - 1];
      memset(fx->source, 0, sizeof(fx->source));
      memset(fx->output_stream, 0, sizeof(fx->output_stream));
      fx->name[0] = fx->factory[0] = 0;
      fx->chain_host = fx->chain_tail = fx->channels = 0;
      fx->chain_count = 0;
      fx->rate_hz = 0;
      fx->input_fd = -1;
   }
   g_string_free(pipeline, TRUE);
   return FALSE;
}

/* Rate-only promotion for a consolidated pipeline. Keep the same ordered
 * LV2 factories and their public pins; swap the one real process owner after
 * every exposed output stream has migrated as a single atomic group. */
static gboolean audio_lv2_retune_chain(rr_lv2_effect_t *root,
                                        guint root_slot, unsigned new_rate) {
   if (!root || root_slot < 1 || root_slot > RR_AUDIO_EFFECT_MAX ||
       root->chain_host != root_slot || root->chain_count < 2 ||
       root->chain_count > RR_AUDIO_EFFECT_MAX ||
       (root->channels != 1 && root->channels != 2) ||
       !g_atomic_int_get(&root->active) ||
       (new_rate != 16000 && new_rate != 44100 && new_rate != 48000))
      return FALSE;
   if (new_rate == root->rate_hz) return TRUE;
   if (root->source[1][0] &&
       audio_lv2_source_present(root->source[1]) &&
       audio_lv2_source_rate(root->source[1]) != new_rate)
      return FALSE;

   const guint count = root->chain_count;
   guint slots[RR_AUDIO_EFFECT_MAX] = {0};
   memcpy(slots, root->chain_slots, count * sizeof(slots[0]));
   if (slots[0] != root_slot) return FALSE;
   GString *pipeline = g_string_new(NULL);
   g_string_append_printf(pipeline,
      "appsrc name=processor-src is-live=true format=time do-timestamp=true "
      "caps=audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
      "queue max-size-buffers=8 leaky=downstream ! audioconvert ! audioresample ! ",
      new_rate, root->channels);
   gboolean valid = TRUE;
   for (guint j = 0; j < count; j++) {
      if (!slots[j] || slots[j] > RR_AUDIO_EFFECT_MAX) {
         valid = FALSE;
         break;
      }
      rr_lv2_effect_t *fx = &lv2_effects[slots[j] - 1];
      if (!g_atomic_int_get(&fx->active) || fx->chain_host != root_slot ||
          fx->channels != root->channels ||
          !audio_lv2_factory_safe(fx->factory)) {
         valid = FALSE;
         break;
      }
      for (guint ch = 0; ch < fx->channels; ch++) {
         if (audio_lv2_tx_route(fx->output[ch])) valid = FALSE;
      }
      if (!valid) break;
      g_string_append_printf(pipeline,
         "%s name=effect_%u ! audioconvert ! audioresample ! ",
         fx->factory, slots[j]);
   }
   if (!valid) {
      g_string_free(pipeline, TRUE);
      return FALSE;
   }
   g_string_append_printf(pipeline,
      "audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
      "appsink name=processor-sink sync=false max-buffers=8 drop=true",
      new_rate, root->channels);
   gboolean waiting = FALSE;
   rr_lv2_shadow_t *candidate = audio_lv2_shadow_wait_ready(
      root, root_slot, new_rate, pipeline->str, &waiting);
   g_string_free(pipeline, TRUE);
   if (!candidate) return waiting; /* Wait for explicit child PLAYING ack. */

   /* All stage outputs belong to one pipeline generation. Quiesce the
    * public chain first, then drain callbacks without holding the source
    * or utility locks that they may take while feeding downstream. */
   g_mutex_lock(&lv2_effect_lock);
   for (guint j = 0; j < count; j++)
      g_atomic_int_set(&lv2_effects[slots[j] - 1].active, FALSE);
   g_mutex_unlock(&lv2_effect_lock);
   g_mutex_lock(&lv2_output_lock);
   g_mutex_unlock(&lv2_output_lock);
   if (!audio_lv2_migrate_stage_outputs(slots, count, new_rate)) {
      g_mutex_lock(&lv2_effect_lock);
      for (guint j = 0; j < count; j++)
         g_atomic_int_set(&lv2_effects[slots[j] - 1].active, TRUE);
      g_mutex_unlock(&lv2_effect_lock);
      root->preparing = NULL;
      audio_lv2_shadow_destroy(candidate);
      Log(LOG_WARN, "audio.lv2", "Chain %u rate migration rejected; old pipeline retained", root_slot);
      return FALSE;
   }

   g_mutex_lock(&lv2_output_lock);
   g_mutex_lock(&lv2_effect_lock);
   rr_lv2_shadow_t *old_shadow = root->shadow;
   char old_name[sizeof(root->name)];
   g_strlcpy(old_name, root->name, sizeof(old_name));
   root->preparing = NULL;
   root->shadow = candidate;
   g_strlcpy(root->name, candidate->name, sizeof(root->name));
   for (guint j = 0; j < count; j++) {
      rr_lv2_effect_t *fx = &lv2_effects[slots[j] - 1];
      fx->rate_hz = new_rate;
      fx->pending_frames[0] = fx->pending_frames[1] = 0;
      g_atomic_int_set(&fx->failed, FALSE);
      g_atomic_int_set(&fx->active, TRUE);
   }
   g_mutex_unlock(&lv2_effect_lock);
   g_mutex_unlock(&lv2_output_lock);
   if (old_shadow)
      audio_lv2_shadow_destroy(old_shadow);
   else
      audio_lv2_retire_embedded_worker(root, old_name);
   g_atomic_int_set(&root->failed, g_atomic_int_get(&candidate->failed));
   for (guint j = 0; j < count; j++) {
      char public_id[32];
      g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", slots[j]);
      audio_restore_effect_parameters(public_id);
   }
   Log(LOG_INFO, "audio.lv2",
       "Consolidated chain %u (%u stages) live-promoted to %u Hz; retired %s",
       root_slot, count, new_rate, old_name);
   return TRUE;
}

/* Rebuild only when the set of worker owners changes. Slot IDs, saved control
 * bindings and output routes survive consolidation and subsequent splitting. */
static void audio_lv2_reconcile_chains(void) {
   if (!lv2_effect_ready || !audio_enabled || !rx_engine) {
      return;
   }
   rr_lv2_chain_config_t cfg[RR_AUDIO_EFFECT_MAX] = {0};
   gint successor[RR_AUDIO_EFFECT_MAX], predecessor[RR_AUDIO_EFFECT_MAX];
   guint desired[RR_AUDIO_EFFECT_MAX] = {0};
   gboolean used[RR_AUDIO_EFFECT_MAX] = {FALSE};
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      rr_lv2_effect_t *fx = &lv2_effects[i];
      cfg[i].present = g_atomic_int_get(&fx->active) && !audio_lv2_stage_failed(fx);
      cfg[i].channels = fx->channels;
      g_strlcpy(cfg[i].factory, fx->factory, sizeof(cfg[i].factory));
      memcpy(cfg[i].source, fx->source, sizeof(cfg[i].source));
      memcpy(cfg[i].output, fx->output, sizeof(cfg[i].output));
      successor[i] = predecessor[i] = -1;
   }
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      successor[i] = audio_lv2_chain_next(cfg, i);
   }
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      gint next = successor[i];
      if (next < 0) {
         continue;
      }
      if (predecessor[next] >= 0) {
         successor[i] = -1;
         successor[predecessor[next]] = -1;
         predecessor[next] = -1;
      } else {
         predecessor[next] = (gint)i;
      }
   }
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (!cfg[i].present || predecessor[i] >= 0) {
         continue;
      }
      gboolean seen[RR_AUDIO_EFFECT_MAX] = {FALSE};
      gint n = (gint)i;
      while (n >= 0 && !seen[n]) {
         seen[n] = TRUE;
         desired[n] = i + 1;
         n = successor[n];
      }
   }
   gboolean changed = FALSE;
   gboolean affected_roots[RR_AUDIO_EFFECT_MAX] = {FALSE};
   gboolean restart[RR_AUDIO_EFFECT_MAX] = {FALSE};
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (!cfg[i].present) {
         continue;
      }
      if (!desired[i]) {
         desired[i] = i + 1;
      }
      guint actual = lv2_effects[i].chain_host ? lv2_effects[i].chain_host : i + 1;
      gboolean different = actual != desired[i];
      if (desired[i] == i + 1) {
         guint tail = i + 1;
         gboolean seen[RR_AUDIO_EFFECT_MAX] = {FALSE};
         gint n = (gint)i;
         while (n >= 0 && !seen[n]) {
            seen[n] = TRUE;
            tail = n + 1;
            n = successor[n];
         }
         if ((lv2_effects[i].chain_tail ? lv2_effects[i].chain_tail : i + 1) != tail) {
            different = TRUE;
         }
      }
      if (different) {
         changed = TRUE;
         affected_roots[actual - 1] = TRUE;
         affected_roots[desired[i] - 1] = TRUE;
      }
   }
   if (!changed || lv2_chain_rebuild_blocked) {
      return;
   }

   /* Expand affected roots to their complete old and new chains. This
    * prevents a worker from retaining a removed stage without disturbing
    * independent effects that are not part of the change. */
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (!cfg[i].present) {
         continue;
      }
      guint actual = lv2_effects[i].chain_host ? lv2_effects[i].chain_host : i + 1;
      restart[i] = affected_roots[actual - 1] || affected_roots[desired[i] - 1];
   }

   /* Tear down the actual subprocesses first; an in-flight callback must not
    * refer to a virtual tail whose stream has already been removed. */
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (restart[i] && (!lv2_effects[i].chain_host || lv2_effects[i].chain_host == i + 1)) {
         audio_lv2_stop(i + 1, FALSE);
      }
   }
   for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      if (restart[i] && lv2_effects[i].name[0]) {
         audio_lv2_stop(i + 1, FALSE);
      }
   }

   /* Roots whose inputs are unavailable stay configured in the database and
    * are retried by audio_lv2_restore when their streams arrive. */
   for (guint pass = 0; pass < RR_AUDIO_EFFECT_MAX; pass++) {
      gboolean progressed = FALSE;
      for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
         if (!restart[i] || used[i] || desired[i] != i + 1) {
            continue;
         }
         if (cfg[i].source[0][0] && !audio_lv2_source_present(cfg[i].source[0])) {
            continue;
         }
         guint slots[RR_AUDIO_EFFECT_MAX], count = 0;
         gboolean seen[RR_AUDIO_EFFECT_MAX] = {FALSE};
         gint n = (gint)i;
         while (n >= 0 && !seen[n]) {
            seen[n] = TRUE;
            used[n] = TRUE;
            slots[count++] = n + 1;
            n = successor[n];
         }
         gboolean ok = FALSE;
         if (count > 1) {
            ok = audio_lv2_launch_chain(cfg, slots, count);
            if (!ok) {
               lv2_chain_rebuild_blocked = TRUE;
               Log(LOG_WARN, "audio.lv2", "Chain worker unavailable; retaining separate LV2 workers until topology changes");
            }
         }
         if (!ok) {
            /* Safe fallback: preserve existing independent-worker behavior. */
            for (guint j = 0; j < count; j++) {
               guint slot = slots[j];
               rr_audio_effect_request_t req = {.action = 'A', .slot = slot, .channels = cfg[slot - 1].channels};
               g_strlcpy(req.factory, cfg[slot - 1].factory, sizeof(req.factory));
               g_strlcpy(req.source, cfg[slot - 1].source[0], sizeof(req.source));
               audio_lv2_start(&req);
            }
         }
         progressed = TRUE;
      }
      if (!progressed) {
         break;
      }
   }
}

static void audio_lv2_request(const rr_event_message_t *msg, void *unused) {
   (void)unused;

   if (!msg || !msg->payload || msg->length != sizeof(rr_audio_effect_request_t)) {
      return;
   }
   rr_audio_effect_request_t req;
   memcpy(&req, msg->payload, sizeof(req));

   if (!memchr(req.factory, 0, sizeof(req.factory)) || !memchr(req.source, 0, sizeof(req.source))) {
      return;
   }

   if (!strcmp(req.source, "rig.src")) {
      const char *actual = audio_resolve_rig_source(req.source);

      if (!actual) {
         return;
      }
      g_strlcpy(req.source, actual, sizeof(req.source));
   }

   if (req.action == 'A') {
      if (!audio_lv2_start(&req)) {
         Log(LOG_WARN, "audio.lv2", "Cannot start LV2 effect %s on %s", req.factory, req.source);
      }
   } else if (req.action == 'D') {
      if (req.slot && req.slot <= RR_AUDIO_EFFECT_MAX) {
         /* Removing the host must also retire its virtual stages. Their
          * saved configurations survive for a later explicit reconnection. */
         gboolean host = lv2_effects[req.slot - 1].chain_host == req.slot;
         audio_lv2_stop(req.slot, TRUE);
         if (host) {
            for (guint i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
               if (i + 1 != req.slot && lv2_effects[i].chain_host == req.slot) {
                  audio_lv2_stop(i + 1, FALSE);
               }
            }
         }
      }
   } else if (req.action == 'O' && req.slot && req.slot <= RR_AUDIO_EFFECT_MAX) {
      rr_lv2_effect_t *fx = &lv2_effects[req.slot - 1];

      if (g_atomic_int_get(&fx->active) && req.channel < fx->channels && req.output && strchr("MLRSXYZ", req.output) &&
          audio_lv2_apply_output(fx->output_stream[req.channel], req.output)) {
         fx->output[req.channel] = req.output;
         char *key = g_strdup_printf(req.channel ? "audio.lv2.%u.output-right" : "audio.lv2.%u.output", req.slot);
         char value[] = {req.output, 0};
         rrclient_database_setting_set(key, value);
         g_free(key);
         Log(LOG_INFO, "audio.lv2", "Output %s channel %u -> %c", fx->name, req.channel, req.output);
      } else {
         Log(LOG_WARN, "audio.lv2", "Cannot patch output channel %u on LV2 slot %u", req.channel, req.slot);
      }
   } else if (req.action == 'R' && req.slot && req.slot <= RR_AUDIO_EFFECT_MAX) {
      rr_lv2_effect_t *fx = &lv2_effects[req.slot - 1];

      if (g_atomic_int_get(&fx->active) && req.channel < 2 && (!req.source[0] || audio_lv2_source_present(req.source)) &&
          !audio_lv2_would_cycle(req.slot, req.source)) {
         g_mutex_lock(&lv2_effect_lock);
         g_strlcpy(fx->source[req.channel], req.source, sizeof(fx->source[req.channel]));
         fx->pending_frames[0] = fx->pending_frames[1] = 0;
         g_mutex_unlock(&lv2_effect_lock);
         char *key = g_strdup_printf(req.channel ? "audio.lv2.%u.source-right" : "audio.lv2.%u.source", req.slot);
         rrclient_database_setting_set(key, req.source);
         g_free(key);

         if (!req.channel) {
            struct rrclient_rx_stream streams[128];
            size_t n = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));

            for (size_t i = 0; i < n; i++) {
               if (!strcmp(streams[i].id, req.source)) {
                  key = g_strdup_printf("audio.lv2.%u.server", req.slot);
                  rrclient_database_setting_set(key, streams[i].server);
                  g_free(key);
                  key = g_strdup_printf("audio.lv2.%u.uuid", req.slot);
                  rrclient_database_setting_set(key, streams[i].uuid);
                  g_free(key);
                  break;
               }
            }
         }
         Log(LOG_INFO, "audio.lv2", "Connected %s -> %s input %u", req.source[0] ? req.source : "(disconnected)", fx->name, req.channel);
      } else {
         Log(LOG_WARN, "audio.lv2", "Cannot patch input channel %u on LV2 slot %u", req.channel, req.slot);
      }
   }
   lv2_chain_rebuild_blocked = FALSE;
   audio_lv2_reconcile_chains();
   /* An effect connected to a native capture pin is also a demand for its
    * HQ source worker; don't require a modem connection to start it. */
   audio_modem_hq_capture_reconcile();
   event_emit(RRCLIENT_AUDIO_EFFECT_CHANGED, NULL, NULL);
   event_emit("client.audio.route.changed", NULL, NULL);
}

void audio_request_effect_block(const rr_audio_effect_request_t *req) {
   if (!req) {
      return;
   }
   rr_event_message_t msg = {.name = RRCLIENT_AUDIO_EFFECT_REQUEST, .payload = req, .length = sizeof(*req)};
   event_emit_message(&msg);
}

/* Oscillator pins are real independent, opt-in sources. Patch ownership
 * lives on the core thread, just as LV2 and modem routes do. */
static rr_audio_engine_t *audio_osc_bus_engine(unsigned bus) {
   return bus == 1 ? rx_engine : bus == 2 ? hq_engine : bus == 3 ? tx_engine : NULL;
}
static const char *audio_osc_bus_name(unsigned bus) {
   return bus == 1 ? "local.mix.rx.lq" : bus == 2 ? "local.mix.rx.hq" : bus == 3 ? "local.mix.tx.lq" : "";
}
static void audio_osc_pin_name(unsigned slot, unsigned port, char out[64]) {
   g_snprintf(out, 64, "osc.%u.%c", slot, port ? 'Q' : 'I');
}
static gboolean audio_osc_patch(const rr_audio_osc_request_t *req) {
   if (!req || req->slot < 1 || req->slot > RR_AUDIO_OSC_MAX || req->port > 1 || !memchr(req->target, 0, sizeof(req->target))) {
      return FALSE;
   }
   const unsigned slot = req->slot, port = req->port;
   char source[64];
   audio_osc_pin_name(slot, port, source);
   const gboolean connect = req->action == 'C';
   const char *target = req->target;
   if (connect && !oscillator_configs[slot - 1].active) {
      return FALSE;
   }

   if (!strcmp(target, "all")) {
      if (connect) {
         return FALSE;
      }
      /* Disconnect all effect/decoder consumers using this pin as well. */
      for (unsigned fxslot = 1; fxslot <= RR_AUDIO_EFFECT_MAX; fxslot++) {
         rr_lv2_effect_t *fx = &lv2_effects[fxslot - 1];
         if (!g_atomic_int_get(&fx->active)) {
            continue;
         }
         for (unsigned ch = 0; ch < 2; ch++) {
            if (!strcmp(fx->source[ch], source)) {
               rr_audio_effect_request_t r = {.action = 'R', .slot = fxslot, .channel = ch};
               audio_request_effect_block(&r);
            }
         }
      }
      rr_local_modem_route_t modems[RR_LOCAL_MODEM_MAX] = {0};
      size_t count = rr_local_modem_routes(modems, G_N_ELEMENTS(modems));
      for (size_t i = 0; i < count; i++) {
         if (!strcmp(modems[i].source, source)) {
            rr_local_modem_request_t r = {.action = RR_LOCAL_MODEM_ROUTE, .slot = modems[i].slot};
            rr_local_modem_request(&r);
         }
      }
   }
   unsigned bus = !strcmp(target, "local.mix.rx.lq") ? 1 : !strcmp(target, "local.mix.rx.hq") ? 2 : !strcmp(target, "local.mix.tx.lq") ? 3 : 0;
   if (bus || !strcmp(target, "all")) {
      unsigned old = osc_bus[slot - 1][port];
      unsigned bit = bus ? 1u << (bus - 1) : 0;
      if (connect && bus) {
         rr_audio_engine_t *dest = audio_osc_bus_engine(bus);
         if (!dest || oscillator_configs[slot - 1].frequency_hz >= .45 * rr_audio_engine_sample_rate(dest)) {
            return FALSE;
         }
         if (old & bit) {
            return TRUE;
         }
         if (!rr_audio_engine_add_stream(dest, source)) {
            return FALSE;
         }
         rr_audio_engine_route(dest, source, 'S');
      } else {
         unsigned remove = bus ? old & bit : old;
         for (unsigned i = 1; i <= 3; i++) {
            if (remove & (1u << (i - 1))) {
               rr_audio_engine_remove_stream(audio_osc_bus_engine(i), source);
            }
         }
      }
      unsigned mask = connect ? (old | bit) : (bus ? old & ~bit : 0);
      osc_bus[slot - 1][port] = mask;
      char key[80], value[16];
      g_snprintf(key, sizeof(key), "audio.osc.%u.%c.bus", slot, port ? 'Q' : 'I');
      g_snprintf(value, sizeof(value), "%u", mask);
      rrclient_database_setting_set(key, value);
      /* Clock-domain changes can change which frequency override is valid. */
      audio_osc_apply_controls(slot);
      event_emit("client.audio.route.changed", NULL, NULL);
      return TRUE;
   }

   unsigned fxslot = 0;
   char channel = 0, tail = 0;
   if (sscanf(target, "proc.lv2.%u.in.%c%c", &fxslot, &channel, &tail) == 2 && fxslot >= 1 && fxslot <= RR_AUDIO_EFFECT_MAX &&
       (channel == 'L' || channel == 'R')) {
      if (connect && oscillator_configs[slot - 1].frequency_hz >= 7200.) {
         return FALSE;
      }
      rr_lv2_effect_t *fx = &lv2_effects[fxslot - 1];
      if (!g_atomic_int_get(&fx->active)) {
         return FALSE;
      }
      unsigned ch = channel == 'R';
      if (!connect && strcmp(fx->source[ch], source)) {
         return FALSE;
      }
      rr_audio_effect_request_t r = {.action = 'R', .slot = fxslot, .channel = ch};
      if (connect) {
         g_strlcpy(r.source, source, sizeof(r.source));
      }
      audio_request_effect_block(&r);
      audio_osc_apply_controls(slot);
      return TRUE;
   }

   unsigned modem = 0;
   if (sscanf(target, "modem%u.rx%c", &modem, &tail) == 1 && modem >= 1 && modem <= RR_LOCAL_MODEM_MAX) {
      if (connect && oscillator_configs[slot - 1].frequency_hz >= 7200.) {
         return FALSE;
      }
      rr_local_modem_request_t r = {.action = RR_LOCAL_MODEM_ROUTE, .slot = modem};
      if (connect) {
         g_strlcpy(r.source, source, sizeof(r.source));
      }
      rr_local_modem_request(&r);
      audio_osc_apply_controls(slot);
      return TRUE;
   }
   return FALSE;
}

bool audio_soundboard_has_consumer(const char *id) {
   if (rr_audio_utility_wants(id)) {
      return true;
   }
   if (!id) {
      return false;
   }
   if (rr_vrig_rx_wants(id)) {
      return true;
   }
   rr_local_modem_route_t modems[RR_LOCAL_MODEM_MAX] = {0};
   size_t count = rr_local_modem_routes(modems, G_N_ELEMENTS(modems));
   for (size_t i = 0; i < count && i < G_N_ELEMENTS(modems); i++) {
      if (!strcmp(modems[i].source, id)) {
         return true;
      }
   }
   for (unsigned i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
      rr_lv2_effect_t *fx = &lv2_effects[i];
      if (g_atomic_int_get(&fx->active) && (!strcmp(fx->source[0], id) || !strcmp(fx->source[1], id))) {
         return true;
      }
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->mixer && ep->sources && g_hash_table_contains(ep->sources, id)) {
         return true;
      }
   }
   return false;
}

static gboolean audio_secondary_wants(const char *source) {
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->mixer && ep->sources && g_hash_table_contains(ep->sources, source)) {
         return TRUE;
      }
   }
   return FALSE;
}

static gboolean audio_osc_has_low_consumer(unsigned slot) {
   if (slot < 1 || slot > RR_AUDIO_OSC_MAX) {
      return FALSE;
   }
   for (unsigned pin = 0; pin < 2; pin++) {
      if (osc_bus[slot - 1][pin] & 5u) {
         return TRUE;
      }
   }
   rr_local_modem_route_t modems[RR_LOCAL_MODEM_MAX] = {0};
   size_t count = rr_local_modem_routes(modems, G_N_ELEMENTS(modems));
   for (unsigned pin = 0; pin < 2; pin++) {
      char source[64];
      audio_osc_pin_name(slot, pin, source);
      if (audio_secondary_wants(source) || rr_audio_utility_wants(source)) {
         return TRUE;
      }
      for (size_t i = 0; i < count; i++) {
         if (!strcmp(modems[i].source, source)) {
            return TRUE;
         }
      }
      for (unsigned i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
         rr_lv2_effect_t *fx = &lv2_effects[i];
         if (g_atomic_int_get(&fx->active) && (!strcmp(fx->source[0], source) || !strcmp(fx->source[1], source))) {
            return TRUE;
         }
      }
   }
   return FALSE;
}

/* Core-owned 20 ms DSP producer. Only connected sources are rendered.
 * Generate 16k and HQ versions from the same phase instant; downstream
 * mixer and effect queues remain bounded and nonblocking. */
static gboolean audio_osc_pump(gpointer unused) {
   (void)unused;
   /* The GTK face observes a core-owned snapshot, never the live registry. */
   static gint64 meter_sample_at;
   static bool had_meters;
   gint64 sample_now = g_get_monotonic_time();
   if (sample_now - meter_sample_at >= 100000) {
      meter_sample_at = sample_now;
      rr_voltage_samples_t samples = {0};
      bool active = false;
      for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
         rr_voltage_sample_t *s = &samples.meter[i];
         s->active = audio_voltage_meter_info(i + 1, s->source,
            &s->connected, &s->valid, &s->volts);
         active |= s->active;
      }
      if (active || had_meters) {
         event_emit_message(&(rr_event_message_t){.name = RRCLIENT_VOLTMETER_SAMPLES,
            .payload = &samples, .length = sizeof(samples)});
      }
      had_meters = active;
   }
   if (!osc_engine) {
      return G_SOURCE_CONTINUE;
   }
   rr_local_modem_route_t modems[RR_LOCAL_MODEM_MAX] = {0};
   size_t modem_count = rr_local_modem_routes(modems, G_N_ELEMENTS(modems));
   const uint32_t hq_rate = hq_engine ? rr_audio_engine_sample_rate(hq_engine) : 0;
   for (unsigned slot = 1; slot <= RR_AUDIO_OSC_MAX; slot++) {
      if (!oscillator_configs[slot - 1].active) {
         continue;
      }
      char oscillator_id[32];
      g_snprintf(oscillator_id, sizeof(oscillator_id), "osc.%u", slot);
      if (audio_source_graph_muted(oscillator_id)) continue;
      gboolean low_needed = FALSE, high_needed = FALSE;
      for (unsigned ch = 0; ch < 2; ch++) {
         unsigned bus = osc_bus[slot - 1][ch];
         low_needed |= !!(bus & 5u);
         high_needed |= !!(bus & 2u);
      }
      for (unsigned ch = 0; ch < 2; ch++) {
         char name[64];
         audio_osc_pin_name(slot, ch, name);
         if (audio_voltage_meter_wants(name) || rr_vrig_rx_wants(name) || audio_secondary_wants(name) || rr_audio_utility_wants(name)) {
            low_needed = TRUE;
         }
         for (size_t i = 0; i < modem_count; i++) {
            if (!strcmp(modems[i].source, name)) {
               low_needed = TRUE;
            }
         }
         for (unsigned i = 0; i < RR_AUDIO_EFFECT_MAX; i++) {
            rr_lv2_effect_t *fx = &lv2_effects[i];
            if (!g_atomic_int_get(&fx->active)) {
               continue;
            }
            if (!strcmp(fx->source[0], name) || !strcmp(fx->source[1], name)) {
               low_needed = TRUE;
            }
         }
      }
      if (!low_needed && !high_needed) {
         continue;
      }
      int16_t low[320 * 2], high[960 * 2];
      if (!rr_audio_engine_osc_render_dual(osc_engine, slot, low_needed ? low : NULL, high_needed ? high : NULL, hq_rate)) {
         continue;
      }
      for (unsigned ch = 0; ch < 2; ch++) {
         char name[64];
         audio_osc_pin_name(slot, ch, name);
         unsigned bus = osc_bus[slot - 1][ch];
         if (low_needed) {
            int16_t mono[320];
            for (unsigned i = 0; i < 320; i++) {
               mono[i] = low[i * 2 + ch];
            }
            const rr_pcm_stream_format_t format = {16000, 1, RR_PCM_S16LE};
            audio_pcm_publish_subscribers(name, mono, 320, &format);
            if ((bus & 1u) && rx_engine) {
               rr_audio_engine_push(rx_engine, name, mono, 320);
            }
            if ((bus & 4u) && tx_engine) {
               rr_audio_engine_push(tx_engine, name, mono, 320);
            }
         }
         if (high_needed && (bus & 2u) && hq_engine) {
            int16_t mono[960];
            const unsigned frames = hq_rate / 50;
            for (unsigned i = 0; i < frames; i++) {
               mono[i] = high[i * 2 + ch];
            }
            rr_audio_engine_push(hq_engine, name, mono, frames);
         }
      }
   }
   return G_SOURCE_CONTINUE;
}

/* LV2 output is patched separately; source ear changes must not rewire it. */
static void audio_lv2_route_source(const char *source, char output) {
   (void)source;
   (void)output;
}

static void audio_lv2_restore(void) {
   if (!lv2_effect_ready || !audio_enabled || !rx_engine) {
      return;
   }

   for (guint slot = 1; slot <= RR_AUDIO_EFFECT_MAX; slot++) {
      rr_lv2_effect_t *fx = &lv2_effects[slot - 1];

      if (g_atomic_int_get(&fx->active)) {
         if (audio_lv2_stage_failed(fx) && fx->chain_host && (fx->chain_host != slot || fx->chain_tail != slot)) {
            if (!lv2_chain_rebuild_blocked) {
               Log(LOG_WARN, "audio.lv2", "Consolidated LV2 worker failed; recovering with independent workers");
            }
            lv2_chain_rebuild_blocked = TRUE;
         }
         if ((!fx->source[0][0] || audio_lv2_source_present(fx->source[0])) && !audio_lv2_stage_failed(fx)) {
            /* Rate reverted before the shadow received READY: retire that
             * unused candidate, leave the original worker playing. */
            if (fx->chain_host == slot && fx->preparing &&
                audio_lv2_source_rate(fx->source[0]) == fx->rate_hz) {
               rr_lv2_shadow_t *stale = fx->preparing;
               fx->preparing = NULL;
               audio_lv2_shadow_destroy(stale);
            }
            if (fx->chain_host == slot && (fx->channels == 1 || fx->channels == 2) &&
                audio_lv2_source_rate(fx->source[0]) != fx->rate_hz) {
               const unsigned target_rate = audio_lv2_source_rate(fx->source[0]);
               if (fx->chain_tail == slot)
                  audio_lv2_retune_standalone(fx, slot, target_rate);
               else
                  audio_lv2_retune_chain(fx, slot, target_rate);
            }
            continue;
         }
         /* Stream UUIDs can survive a reconnect even when the decoder's temporary client-rx-N identity has changed. */
         audio_lv2_stop(slot, FALSE);
      }
      char *key = g_strdup_printf("audio.lv2.%u.factory", slot);
      char *factory = rrclient_database_setting_get(key);
      g_free(key);
      key = g_strdup_printf("audio.lv2.%u.source", slot);
      char *source = rrclient_database_setting_get(key);
      g_free(key);

      if (factory && *factory) {
         /* Prefer the session's current stream ID; otherwise resolve the persisted peer+resource UUID from the refreshed RX catalog. */
         if (source && *source && !audio_lv2_source_present(source)) {
            key = g_strdup_printf("audio.lv2.%u.server", slot);
            char *server = rrclient_database_setting_get(key);
            g_free(key);
            key = g_strdup_printf("audio.lv2.%u.uuid", slot);
            char *uuid = rrclient_database_setting_get(key);
            g_free(key);

            if (server && *server && uuid && *uuid) {
               struct rrclient_rx_stream streams[128];
               size_t count = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));

               for (size_t i = 0; i < count; i++) {
                  if (!strcmp(streams[i].server, server) && !strcmp(streams[i].uuid, uuid)) {
                     g_free(source);
                     source = g_strdup(streams[i].id);
                     break;
                  }
               }
            }
            g_free(server);
            g_free(uuid);
         }
         rr_audio_effect_request_t req = {.action = 'A', .slot = slot};
         key = g_strdup_printf("audio.lv2.%u.channels", slot);
         char *channels = rrclient_database_setting_get(key);
         g_free(key);
         req.channels = channels && !strcmp(channels, "2") ? 2 : 1;
         g_free(channels);
         g_strlcpy(req.factory, factory, sizeof(req.factory));
         g_strlcpy(req.source, source ? source : "", sizeof(req.source));
         /* Sources may not have connected yet. The UI retains the slot and a later inventory update attempts a guarded activation. */
         audio_lv2_start(&req);
      }
      g_free(factory);
      g_free(source);
   }
   audio_lv2_reconcile_chains();
   audio_roomtx_capture_reconcile();
   audio_modem_hq_capture_reconcile();
}

/* Named decoder PCM enters the shared executable graph once. The old
 * callback separately drove the modem, LV2, VRIG, utility and speaker
 * consumers; that duplicated routing logic and bypassed the PCM ingress. */
static void client_channel_pcm(const char *name, const void *samples, size_t len, void *user) {
   (void)name;
   rx_route_t *route = user;
   if (!route || !samples || !len || (len % sizeof(int16_t)) ||
       g_atomic_int_get(&route->paused) ||
       audio_source_graph_muted(route->identity)) {
      return;
   }
   rr_audio_codec_format_t codec_format = {0};
   if (!rr_audio_codec_format(route->codec, &codec_format)) {
      /* Custom mono pipelines continue to use the established 16k
       * decoder output. Unknown formats must never be guessed as stereo. */
      codec_format = (rr_audio_codec_format_t){16000, 1, 0};
   }
   const unsigned channels = codec_format.pcm_channels;
   const size_t sample_count = len / sizeof(int16_t);
   if (!channels || (sample_count % channels)) return;
   const size_t frames = sample_count / channels;
   /* Count the actual logical room route, not the intentionally muted
    * private decoder. Standby relay PCM never enters the room graph. */
   char logical[64];
   audio_room_transport_id(route->uuid, false, logical);
   rr_audio_engine_t *room_engine = audio_stream_engine(logical);
   rr_audio_stream_status_t room_status = {0};
   const bool selected = audio_room_transport_selected(route->uuid) == route;
   const bool audible = selected && room_engine &&
      rr_audio_engine_stream_status(room_engine, logical, &room_status) &&
      room_status.route != 'M';
   if (selected && rx_pcm_audible(samples, sample_count))
      g_atomic_int_inc(audible ? &rx_legacy_pcm_blocks : &rx_muted_pcm_blocks);
   /* PCM format was published during channel subscription. Feed the
    * original interleaved samples at their actual clock without downmix. */
   route->diag_decoded_callbacks++;
   route->diag_decoded_samples += frames;
   /* The UUID-named room transport is the PCM producer visible to
    * all downstream graphs. Standby relays decode independently but NEVER
    * inject a duplicate audible signal or bypass the chosen attachment. */
   if (selected) {
      /* Serialize with pause/reset so an in-flight callback cannot refill
       * the logical graph queue after PAUSE. */
      g_rec_mutex_lock(&rx_source_epoch_lock);
      if (!g_atomic_int_get(&route->paused)) {
         (void)audio_local_rx_push_pcm_locked(logical, samples, frames);
      }
      g_rec_mutex_unlock(&rx_source_epoch_lock);
   }
}

struct talkback_check {
   const char *uuid;
   bool mute;
};

static void audio_check_talkback(void *data) {
   struct talkback_check *check = data;
   check->mute = rrclient_media_local_tx(check->uuid);
}

void audio_sync_rx_channels(const struct rrclient_rx_audio *channels, size_t count) {
   if (!audio_enabled) {
      return;
   }

   bool changed = false;

   for (rx_route_t *route = rx_routes; route; route = route->next) {
      if (route->connection == rrclient_connection_context()) {
         route->seen = false;
      }
   }

   for (size_t i = 0; i < count; i++) {
      const struct rrclient_rx_audio *channel = &channels[i];
      rx_route_t *route = rx_routes;
      while (route && (route->connection != rrclient_connection_context() || strcmp(route->uuid, channel->uuid))) {
         route = route->next;
      }

      if (!route) {
         route = calloc(1, sizeof(*route));

         if (!route) {
            continue;
         }
         changed = true;
         static unsigned next_identity;
         snprintf(route->identity, sizeof(route->identity), "client-rx-%u", ++next_identity);
         /* Publish a zero-valued counter before the first packet arrives. */
         G_LOCK(rx_frame_stats);
         if (!rx_frame_totals)
            rx_frame_totals = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
         g_hash_table_insert(rx_frame_totals, g_strdup(route->identity), g_new0(guint64, 1));
         G_UNLOCK(rx_frame_stats);
         route->connection = rrclient_connection_context();
         snprintf(route->uuid, sizeof(route->uuid), "%s", channel->uuid);
         route->next = rx_routes;
         rx_routes = route;

         /* Register with the mixer matching the negotiated PCM clock below. */
      }
      route->seen = true;
      g_atomic_int_set(&route->monitor_ptt_active,
                       rrclient_media_rx_ptt_confirmed(route->uuid));
      route->source_rate_hz = channel->source_rate_hz;
      const char *room = channel->room ? channel->room : "";
      /* Initialize the per-room TX worker when negotiated media is seen,
       * NOT as a side effect of rendering Local Routing. Without this,
       * voice/rig TX never starts until the user opens the graph editor. */
      if (rrclient_media_rx_has_tx(route->uuid)) {
         const char *profile=rrclient_connection_name(route->connection);
         rr_roomtx_seen(route->uuid,profile ? profile : "",room);
      }

      if (!route->codec[0] || strcmp(route->room, room)) {
         /* Unchanged inventories/codec changes must retain per-stream routing. */
         snprintf(route->room, sizeof(route->room), "%s", room);
         /* The room transport, not the connection profile, owns routing.
          * Reconcile after the whole inventory is updated below. */
         route->output = 'M';
         char output = 'M';
         route->diag_muted_warned = false;
         Log(LOG_DEBUG, "audio.rx.path",
             "RX source bound profile=%s room=%s id=%s codec=%s route=%c (M means muted)",
             rrclient_connection_name(route->connection), route->room,
             route->identity, channel->codec, output);

         rr_audio_engine_t *owner = audio_stream_engine(route->identity);
         if (owner) rr_audio_engine_route(owner, route->identity, output);
         audio_lv2_route_source(route->identity, output);
         changed = true;
      }

      if (strncmp(route->codec, channel->codec, 4)) {
         changed = true;

         if (route->codec[0]) {
            fwdsp_codec_stop_channel_immediate(route->codec, false, route->identity);
         }
         rx_pcm_clear(route);

         rr_audio_engine_t *owner = audio_stream_engine(route->identity);
         if (owner) rr_audio_engine_route(owner, route->identity, route->output);
         snprintf(route->codec, sizeof(route->codec), "%.4s", channel->codec);
      }

      rr_audio_codec_format_t codec_format = {0};
      if (!rr_audio_codec_format(route->codec, &codec_format))
         codec_format = (rr_audio_codec_format_t){16000, 1, 0};
      const rr_pcm_stream_format_t pcm_format = {
         codec_format.pcm_rate_hz, codec_format.pcm_channels, RR_PCM_S16LE
      };
      if (rr_audio_codec_is_hq(route->codec) &&
          (!hq_engine || rr_audio_engine_sample_rate(hq_engine) != pcm_format.sample_rate_hz)) {
         Log(LOG_WARN, "audio.codec",
             "Cannot attach %s: decoded %u Hz PCM requires an explicit %u Hz HQ bus; no hidden SRC",
             route->codec, pcm_format.sample_rate_hz, pcm_format.sample_rate_hz);
         continue;
      }
      if (!audio_local_rx_start_format(route->identity, &pcm_format)) {
         Log(LOG_WARN, "audio.codec", "Cannot register %s PCM %u Hz/%u ch for %s",
             route->codec, pcm_format.sample_rate_hz, pcm_format.channels,
             route->identity);
         continue;
      }
      /* PCM for all the room's possible network paths converges on one
       * registered source at the correct clock. The chosen input stays
       * explicit and other decoders never become audible. */
      char logical[64];
      audio_room_transport_id(route->uuid, false, logical);
      if (audio_room_transport_selected(route->uuid) == route &&
          !audio_local_rx_start_format(logical, &pcm_format)) {
         Log(LOG_WARN, "audio.codec", "Cannot register room RX transport %s at %u Hz",
             logical, pcm_format.sample_rate_hz);
         continue;
      }
      rr_audio_engine_t *owner = audio_stream_engine(route->identity);
      if (owner) rr_audio_engine_route(owner, route->identity, route->output);
      if (!fwdsp_find_channel_instance(route->codec, false, route->identity)) {
         if (fwdsp_codec_start_local(route->codec, false, route->identity) < 0) {
            continue;
         }

         if (cfg_get_bool("fwdsp:recording.rx", false)) {
            fwdsp_cmd_start_record_named(route->codec, false, route->identity, "radio", false);
         }
      }
      fwdsp_codec_set_pcm_callback(route->codec, route->identity, client_channel_pcm, route);
   }

   rx_route_t **link = &rx_routes;
   while (*link) {
      rx_route_t *route = *link;

      if (route->connection == rrclient_connection_context() && !route->seen) {
         fwdsp_codec_stop_channel_immediate(route->codec, false, route->identity);
         *link = route->next;
         rr_af_spectrum_forget(route->identity);

         char logical[64];
         audio_room_transport_id(route->uuid, false, logical);
         bool last_attachment = audio_room_transport_selected(route->uuid) == NULL;
         audio_local_rx_stop(route->identity);
         if (last_attachment) audio_local_rx_stop(logical);
         char detached_uuid[64];
         g_strlcpy(detached_uuid, route->uuid, sizeof(detached_uuid));
         free(route);
         audio_room_monitor_refresh(detached_uuid);
         changed = true;
      } else {
         link = &route->next;
      }
   }

   audio_room_transport_reconcile();
   if (changed) {
      audio_lv2_restore();
      event_emit("client.audio.streams.changed", NULL, NULL);
   }
}

static void client_rx_pcm(const char *name, const void *samples, size_t len, void *user_data) {
   (void)name;
   (void)user_data;

   const int16_t *mono = samples;
   while (len >= sizeof(int16_t)) {
      size_t count = len / sizeof(int16_t);

      if (count > 320) {
         count = 320;
      }
      int16_t stereo[640];

      for (size_t i = 0; i < count; i++) {
         stereo[2 * i] = stereo[2 * i + 1] = mono[i];
      }

#ifdef RR_AUDIO_ROUTES_TEST
      rr_audio_routes_test_sink(stereo,count*2*sizeof(int16_t));
#endif
      (void)audio_local_rx_push_pcm(DECODER_RX_ID,stereo,count);
      mono += count;
      len -= count * sizeof(int16_t);
   }
}

static void audio_full_frame_cb(const char *event, const void *data, size_t len, rrconn_t *cptr, void *user);
static void audio_full_frame_payload(const void *data, size_t len);

static void audio_quality_hint(const char *event, const char *data, rrconn_t *cptr, void *user) {
   (void)event;
   (void)user;

   if (cptr != rrclient_connection_context() || !data || !tx_codec[0]) {
      return;
   }
   dict *hint = json2dict(data);

   if (!hint) {
      return;
   }

   if (!strcmp(dict_get(hint, "media.codec", ""), tx_codec)) {
      struct fwdsp_subproc *sp = fwdsp_find_instance(tx_codec, true);
      fwdsp_set_quality_hint(sp, dict_get_uint(hint, "media.quality", 100));
   }
   dict_free(hint);
}

static void audio_feedback(const char *event, const char *data, rrconn_t *cptr, void *user) {
   (void)event;
   (void)user;

   if (cptr != rrclient_connection_context() || !data) {
      return;
   }
   dict *message = json2dict(data);
   const struct rr_client_media_chan *channel = rrclient_media_current_channel(true);

   if (message && channel && !strcmp(dict_get(message, "media.cmd", ""), "feedback")) {
      rr_media_feedback(cptr, message, channel->stream, RR_BINFRAME_DIR_TX, channel->codec, mono_us());
   }
   dict_free(message);
}

/* DCC voice is a set of ordinary disconnected-by-default graph sources.
 * Never start a separate playback pipeline for a private-call peer. */
static void dcc_pcm(const char *event, const void *data, size_t len, rrconn_t *client, void *user) {
   (void)event; (void)client; (void)user;
   if (!audio_enabled || len != sizeof(irc_audio_pcm_t)) return;
   const irc_audio_pcm_t *pcm = data;
   if (!pcm->attachment || !*pcm->attachment || strlen(pcm->attachment) >= 64 ||
       !pcm->samples || !pcm->length || (pcm->length & 1u)) return;
   unsigned slot = IRC_AUDIO_MAX_SESSIONS;
   for (unsigned i=0; i<IRC_AUDIO_MAX_SESSIONS; ++i) {
      if (!strcmp(dcc_sinks[i].attachment, pcm->attachment)) {
         slot=i;
         break;
      }
   }
   if (slot == IRC_AUDIO_MAX_SESSIONS) {
      for (unsigned i=0; i<IRC_AUDIO_MAX_SESSIONS; ++i) {
         if (!dcc_sinks[i].attachment[0]) {
            slot=i;
            break;
         }
      }
      if (slot == IRC_AUDIO_MAX_SESSIONS) return;
      char id[32];
      g_snprintf(id, sizeof(id), "dcc.voice.%u",slot);
      if (!audio_local_rx_start(id)) return;
      /* Do not let Auto-plumb route an incoming private call to a speaker.
       * A deliberate wire is required after every source registration. */
      rr_audio_engine_route(rx_engine, id, 'M');
      g_strlcpy(dcc_sinks[slot].attachment, pcm->attachment,
                sizeof(dcc_sinks[slot].attachment));
      g_strlcpy(dcc_sinks[slot].id,id,sizeof(dcc_sinks[slot].id));
      event_emit("client.audio.route.changed",NULL,NULL);
   }
   if (pcm->length <= 640u)
      (void)audio_local_rx_push_pcm(dcc_sinks[slot].id,pcm->samples,pcm->length/sizeof(int16_t));
}
static void dcc_closed(const char *event, const char *data, rrconn_t *client, void *user) {
   (void)event; (void)client; (void)user;
   bool changed=false;
   for (unsigned i=0; i<IRC_AUDIO_MAX_SESSIONS; ++i) {
      if (dcc_sinks[i].attachment[0] && (!data || !strcmp(dcc_sinks[i].attachment,data))) {
         audio_local_rx_stop(dcc_sinks[i].id);
         memset(&dcc_sinks[i],0,sizeof(dcc_sinks[i]));
         changed=true;
      }
   }
   if(changed)event_emit("client.audio.route.changed",NULL,NULL);
}

/* Render a rig room (#site-rigN) as site.rigN. The stream's opaque ID remains the authoritative routing identity; this is display-only. */
static void audio_graph_rig_label(const struct rrclient_rx_stream *stream, char *label, size_t size) {
   const char *room = stream->room;

   if (!strcmp(room, "&local-sdr")) {
      /* Keep the local VFO letter: each bridge is a distinct modem source. */
      g_strlcpy(label, stream->id, size);

      return;
   }

   if (*room == '#') {
      room++;
   }
   const char *rig = strstr(room, "-rig");

   if (rig && rig[4] && g_ascii_isdigit(rig[4])) {
      g_snprintf(label, size, "%.*s.rig%s", (int)(rig - room), room, rig + 4);

      return;
   }
   /* Remote SDR and non-rig receiver names have no site.rig suffix. */
   g_strlcpy(label, *room ? room : stream->server, size);
}

/* Called only by the client core while both RX inventory and receiver
 * attachment ownership are stable. The grid is directory-declared metadata,
 * never an inferred physical site or a TX authorization. */
static void audio_graph_stream_telemetry(rr_ag_view_node_t *node, const rr_audio_stream_status_t *status) {
   node->pcm_telemetry_valid = status->mixer_rate_hz != 0;
   node->queued_ms = status->mixer_rate_hz ? (guint32)(status->queued_frames * 1000ull / status->mixer_rate_hz) : 0;
   node->queue_range_valid = status->queue_range_valid && status->mixer_rate_hz != 0;
   node->queue_min_ms = node->queue_range_valid ? (guint32)(status->queue_min_frames * 1000ull / status->mixer_rate_hz) : 0;
   node->queue_max_ms = node->queue_range_valid ? (guint32)(status->queue_max_frames * 1000ull / status->mixer_rate_hz) : 0;
   node->dropped_frames = status->dropped_frames;
   node->starvation_events = status->starvation_events;
}

static void audio_graph_mixer_telemetry(rr_ag_view_node_t *node, rr_audio_engine_t *engine) {
   rr_audio_mixer_observation_t st = {0};
   if (!rr_audio_engine_mixer_observation(engine, &st)) return;
   node->pcm_input_frames_known = node->pcm_output_frames_known = TRUE;
   node->pcm_input_frames = st.input_frames;
   node->pcm_output_frames = st.output_frames;
   node->pcm_telemetry_valid = st.queue_known;
   node->queue_range_valid = st.queue_range_valid;
   node->queued_ms = st.rate_hz ? (guint32)(st.queued_frames * 1000ull / st.rate_hz) : 0;
   node->queue_min_ms = st.rate_hz ? (guint32)(st.queue_min_frames * 1000ull / st.rate_hz) : 0;
   node->queue_max_ms = st.rate_hz ? (guint32)(st.queue_max_frames * 1000ull / st.rate_hz) : 0;
   node->dropped_frames = st.dropped_frames;
   node->starvation_events = st.starvation_events;
}
static void audio_graph_source_metadata(rr_ag_view_node_t *node, const struct rrclient_rx_stream *stream) {
   if (!node || !stream) {
      return;
   }
   if (strlen(stream->server) < sizeof(node->stream_profile)) {
      g_strlcpy(node->stream_profile, stream->server, sizeof(node->stream_profile));
   }
   if (strlen(stream->room) < sizeof(node->stream_room)) {
      g_strlcpy(node->stream_room, stream->room, sizeof(node->stream_room));
   }
   char *url = rrclient_receiver_room_url(stream->server, stream->room);
   if (url && strlen(url) < sizeof(node->receiver_url)) {
      g_strlcpy(node->receiver_url, url, sizeof(node->receiver_url));
      node->receiver_room_confirmed = TRUE;
      const receiver_directory_entry_t *entry = receiver_directory_find_url(url);
      if (entry && entry->grid && *entry->grid && strlen(entry->grid) < sizeof(node->receiver_grid)) {
         g_strlcpy(node->receiver_grid, entry->grid, sizeof(node->receiver_grid));
      }
   }
   g_free(url);
}

/* Mirror the *existing* mixer topology; the realtime engine remains the executor until graph-driven process supervision is implemented. */
/* Requested hardware rate is not the negotiated GStreamer caps rate. Only claim an override for the stock PulseAudio boundary shape. */
static guint32 audio_device_rate_request(bool capture) {
   const char *mode = cfg_get("audio.pipeline-mode");

   if (!mode || g_ascii_strcasecmp(mode, "generated")) {
      /* Configured pipelines are arbitrary and may not have a device-rate capsfilter. Never claim an inferred rate for custom pipelines. */
      const char *pipeline = cfg_get(capture ? "pipeline:local.dsp0.mic.lq" : "pipeline:local.dsp0.speaker.hq");

      if (!pipeline || !strstr(pipeline, capture ? "pulsesrc " : "pulsesink ") || !strstr(pipeline, "processor-device-caps")) {
         return 0;
      }
   }
   const char *rate = cfg_get(capture ? "audio.capture-rate" : "audio.playback-rate");

   if (!rate || !strcmp(rate, "auto")) {
      return 48000;
   }

   if (!strcmp(rate, "44100")) {
      return 44100;
   }

   if (!strcmp(rate, "48000")) {
      return 48000;
   }

   return 0;
}

/* Capture continuity is based on the traced PCM ancestry of the selected
 * recording bus, not on unrelated edits elsewhere in the patchbay. */
static rr_audio_graph_snapshot_t *recording_last_graph;
static void recording_graph_keys(const rr_audio_graph_snapshot_t *graph, const char *source, GHashTable *keys) {
   if (!graph || !source || !keys) {
      return;
   }
   char target[64];
   if (!strcmp(source, "auto")) {
      g_strlcpy(target, "local.mix.rx.hq", sizeof(target));
   } else if (!strcmp(source, "local.mix.rx.lq")) {
      g_strlcpy(target, source, sizeof(target));
   } else {
      g_snprintf(target, sizeof(target), "mix.%s", source);
   }
   rr_ag_trace_visit_t visits[RR_AUDIO_GRAPH_MAX_NODES];
   const size_t n =
      rr_audio_graph_snapshot_walk(graph, target, true, RR_AUDIO_GRAPH_MAX_NODES, (1u << RR_AG_NORMAL) | (1u << RR_AG_BYPASS), visits, G_N_ELEMENTS(visits));
   if (!n) {
      return;
   }
   gboolean included[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   for (size_t i = 0; i < n; i++) {
      guint32 index = visits[i].node;
      if (index >= graph->node_count) {
         continue;
      }
      included[index] = TRUE;
      const rr_ag_view_node_t *node = &graph->nodes[index];
      /* Structural PCM attributes, never dynamic levels, gains or health. */
      char *key = g_strdup_printf("N:%s:%u:%u:%u:%u", node->id, node->rate_hz, node->downstream_rate_hz, node->channels, node->sample_format);
      g_hash_table_add(keys, key);
   }
   for (guint i = 0; i < graph->link_count; i++) {
      const rr_ag_view_link_t *edge = &graph->links[i];
      if (edge->src >= graph->node_count || edge->dst >= graph->node_count || !included[edge->src] || !included[edge->dst] ||
          (edge->kind != RR_AG_NORMAL && edge->kind != RR_AG_BYPASS)) {
         continue;
      }
      char *key = g_strdup_printf("E:%s>%s:%u:%u:%u:%u", graph->nodes[edge->src].id, graph->nodes[edge->dst].id, (unsigned)edge->kind, (unsigned)edge->channels,
                                  (unsigned)edge->src_channels, (unsigned)edge->dst_channels);
      g_hash_table_add(keys, key);
   }
}
static gboolean recording_graph_changed(const rr_audio_graph_snapshot_t *before, const rr_audio_graph_snapshot_t *after, const char *source) {
   GHashTable *a = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   GHashTable *b = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   recording_graph_keys(before, source, a);
   recording_graph_keys(after, source, b);
   gboolean changed = g_hash_table_size(a) != g_hash_table_size(b);
   if (!changed) {
      GHashTableIter it;
      gpointer key;
      g_hash_table_iter_init(&it, a);
      while (g_hash_table_iter_next(&it, &key, NULL)) {
         if (!g_hash_table_contains(b, key)) {
            changed = TRUE;
            break;
         }
      }
   }
   g_hash_table_destroy(a);
   g_hash_table_destroy(b);
   return changed;
}
/* Query Pulse asynchronously: a graph snapshot must never wait for the
 * desktop audio server or spawn a blocking CLI. The default's physical name
 * is UI metadata, never a new DSP node or an extra audio connection. */
static char pulse_default_sink[128];
static char pulse_default_source[128];
static gboolean pulse_defaults_pending;
static gint64 pulse_defaults_next_us;
/* The PA server default and an individual stream's moved sink are distinct.
 * Never present the former as the latter when pavucontrol moves a stream. */
static gint pulse_stream_sink_index = -1;
static char pulse_stream_sink_name[128];
static gboolean pulse_streams_pending;
static gint64 pulse_streams_next_us;

/* pactl's full endpoint listing contains the user-facing Description,
 * unlike its short listing. Match the exact stream destination index and
 * prefer that description; use the stable Pulse name if unavailable. */
static void audio_pulse_endpoint_description(const char *listing, gint target,
                                             const char *kind,
                                             char *display, gsize capacity) {
   if (!listing || target < 0 || !display || !capacity)
      return;
   gchar **lines = g_strsplit(listing, "\n", -1);
   gint current = -1;
   char name[128] = "";
   char description[128] = "";
   char prefix[32];
   g_snprintf(prefix, sizeof(prefix), "%s #", kind);
   for (guint i = 0; lines[i]; i++) {
      const char *line = g_strstrip(lines[i]);
      if (g_str_has_prefix(line, prefix)) {
         if (current == target)
            break;
         const char *number = line + strlen(prefix);
         char *end = NULL;
         gint64 value = g_ascii_strtoll(number, &end, 10);
         current = end != number && !*end && value >= 0 &&
                   value <= G_MAXINT ? (gint)value : -1;
         name[0] = 0;
         description[0] = 0;
      } else if (current == target && g_str_has_prefix(line, "Name:")) {
         g_strlcpy(name, g_strstrip((char *)line + strlen("Name:")),
                   sizeof(name));
      } else if (current == target &&
                 g_str_has_prefix(line, "Description:")) {
         g_strlcpy(description,
                   g_strstrip((char *)line + strlen("Description:")),
                   sizeof(description));
      }
   }
   if (current == target) {
      const char *label = description[0] ? description : name;
      if (*label)
         g_strlcpy(display, label, capacity);
   }
   g_strfreev(lines);
}
static void audio_pulse_stream_sink_name_done(GObject *object,
                                              GAsyncResult *result,
                                              gpointer userdata) {
   const gint requested_index = GPOINTER_TO_INT(userdata) - 1;
   char *out = NULL, *err = NULL;
   GError *error = NULL;
   if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
            &out, &err, &error) &&
       g_subprocess_get_successful(G_SUBPROCESS(object)) && out) {
      if (requested_index == pulse_stream_sink_index)
         audio_pulse_endpoint_description(out, requested_index, "Sink",
                                          pulse_stream_sink_name,
                                          sizeof(pulse_stream_sink_name));
   }
   g_clear_error(&error);
   g_free(out);
   g_free(err);
   pulse_streams_pending = FALSE;
}
static void audio_pulse_stream_sink_name_refresh(void) {
   if (pulse_stream_sink_index < 0) {
      pulse_streams_pending = FALSE;
      return;
   }
   GError *error = NULL;
   GSubprocess *child = g_subprocess_new(
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
      &error, "pactl", "list", "sinks", NULL);
   if (child) {
      g_subprocess_communicate_utf8_async(child, NULL, NULL,
         audio_pulse_stream_sink_name_done,
         GINT_TO_POINTER(pulse_stream_sink_index + 1));
      g_object_unref(child);
   } else {
      pulse_streams_pending = FALSE;
   }
   g_clear_error(&error);
}
static void audio_pulse_streams_done(GObject *object, GAsyncResult *result,
                                     gpointer unused) {
   (void)unused;
   char *out = NULL, *err = NULL;
   GError *error = NULL;
   gint matched_index = -1;
   if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
            &out, &err, &error) &&
       g_subprocess_get_successful(G_SUBPROCESS(object)) && out) {
      gchar **lines = g_strsplit(out, "\n", -1);
      gint current_sink = -1;
      gboolean is_rrclient = FALSE;
      for (guint i = 0; lines[i]; i++) {
         char *line = g_strstrip(lines[i]);
         if (g_str_has_prefix(line, "Sink Input #")) {
            if (is_rrclient) {
               matched_index = current_sink;
               break;
            }
            current_sink = -1;
            is_rrclient = FALSE;
         } else if (g_str_has_prefix(line, "Sink:")) {
            const char *value = line + strlen("Sink:");
            while (g_ascii_isspace(*value)) value++;
            if (g_ascii_isdigit(*value))
               current_sink = (gint)g_ascii_strtoll(value, NULL, 10);
         } else if (g_str_has_prefix(line, "application.name =") &&
                    !g_strcmp0(g_strstrip(strchr(line, '=') + 1),
                               "\"rrclient-dsp0\"")) {
            is_rrclient = TRUE;
         }
      }
      if (is_rrclient)
         matched_index = current_sink;
      g_strfreev(lines);
      if (matched_index != pulse_stream_sink_index) {
         pulse_stream_sink_index = matched_index;
         pulse_stream_sink_name[0] = 0;
      }
   }
   g_clear_error(&error);
   g_free(out);
   g_free(err);
   if (pulse_stream_sink_index >= 0)
      audio_pulse_stream_sink_name_refresh();
   else
      pulse_streams_pending = FALSE;
}
static void audio_pulse_streams_refresh(void) {
   if (pulse_streams_pending || audio_graph_devices_selected(false))
      return;
   const gint64 now = g_get_monotonic_time();
   if (now < pulse_streams_next_us)
      return;
   pulse_streams_next_us = now + 5 * G_USEC_PER_SEC;
   GError *error = NULL;
   GSubprocess *child = g_subprocess_new(
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
      &error, "pactl", "list", "sink-inputs", NULL);
   if (child) {
      pulse_streams_pending = TRUE;
      g_subprocess_communicate_utf8_async(child, NULL, NULL,
         audio_pulse_streams_done, NULL);
      g_object_unref(child);
   }
   g_clear_error(&error);
}
/* Capture uses the same dsp0 PA client identity but source-output
 * routing is separate from the global default source. */
static gint pulse_stream_source_index = -1;
static char pulse_stream_source_name[128];
static gboolean pulse_capture_pending;
static gint64 pulse_capture_next_us;
static void audio_pulse_capture_source_name_done(GObject *object,
                                                 GAsyncResult *result,
                                                 gpointer userdata) {
   const gint requested_index = GPOINTER_TO_INT(userdata) - 1;
   char *out = NULL, *err = NULL;
   GError *error = NULL;
   if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
            &out, &err, &error) &&
       g_subprocess_get_successful(G_SUBPROCESS(object)) && out) {
      if (requested_index == pulse_stream_source_index)
         audio_pulse_endpoint_description(out, requested_index,
                                          "Source", pulse_stream_source_name,
                                          sizeof(pulse_stream_source_name));
   }
   g_clear_error(&error);
   g_free(out);
   g_free(err);
   pulse_capture_pending = FALSE;
}
static void audio_pulse_capture_source_name_refresh(void) {
   if (pulse_stream_source_index < 0) {
      pulse_capture_pending = FALSE;
      return;
   }
   GError *error = NULL;
   GSubprocess *child = g_subprocess_new(
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
      &error, "pactl", "list", "sources", NULL);
   if (child) {
      g_subprocess_communicate_utf8_async(child, NULL, NULL,
         audio_pulse_capture_source_name_done,
         GINT_TO_POINTER(pulse_stream_source_index + 1));
      g_object_unref(child);
   } else {
      pulse_capture_pending = FALSE;
   }
   g_clear_error(&error);
}
static void audio_pulse_capture_streams_done(GObject *object,
                                              GAsyncResult *result,
                                              gpointer unused) {
   (void)unused;
   char *out = NULL, *err = NULL;
   GError *error = NULL;
   gint matched_index = -1;
   if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
            &out, &err, &error) &&
       g_subprocess_get_successful(G_SUBPROCESS(object)) && out) {
      gchar **lines = g_strsplit(out, "\n", -1);
      gint current_source = -1;
      gboolean is_rrclient = FALSE;
      for (guint i = 0; lines[i]; i++) {
         char *line = g_strstrip(lines[i]);
         if (g_str_has_prefix(line, "Source Output #")) {
            if (is_rrclient) {
               matched_index = current_source;
               break;
            }
            current_source = -1;
            is_rrclient = FALSE;
         } else if (g_str_has_prefix(line, "Source:")) {
            const char *value = line + strlen("Source:");
            while (g_ascii_isspace(*value)) value++;
            if (g_ascii_isdigit(*value))
               current_source = (gint)g_ascii_strtoll(value, NULL, 10);
         } else if (g_str_has_prefix(line, "application.name =") &&
                    strstr(line, "rrclient-dsp0")) {
            is_rrclient = TRUE;
         }
      }
      if (is_rrclient)
         matched_index = current_source;
      g_strfreev(lines);
      if (matched_index != pulse_stream_source_index) {
         pulse_stream_source_index = matched_index;
         pulse_stream_source_name[0] = 0;
      }
   }
   g_clear_error(&error);
   g_free(out);
   g_free(err);
   if (pulse_stream_source_index >= 0)
      audio_pulse_capture_source_name_refresh();
   else
      pulse_capture_pending = FALSE;
}
static void audio_pulse_capture_streams_refresh(void) {
   if (pulse_capture_pending || audio_graph_devices_selected(true))
      return;
   const gint64 now = g_get_monotonic_time();
   if (now < pulse_capture_next_us) return;
   pulse_capture_next_us = now + 5 * G_USEC_PER_SEC;
   GError *error = NULL;
   GSubprocess *child = g_subprocess_new(
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
      &error, "pactl", "list", "source-outputs", NULL);
   if (child) {
      pulse_capture_pending = TRUE;
      g_subprocess_communicate_utf8_async(child, NULL, NULL,
         audio_pulse_capture_streams_done, NULL);
      g_object_unref(child);
   }
   g_clear_error(&error);
}
static void audio_pulse_defaults_done(GObject *object, GAsyncResult *result,
                                      gpointer userdata) {
   (void)userdata;
   char *stdout_text = NULL, *stderr_text = NULL;
   GError *error = NULL;
   if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result,
            &stdout_text, &stderr_text, &error) &&
       g_subprocess_get_successful(G_SUBPROCESS(object)) && stdout_text) {
      gchar **lines = g_strsplit(stdout_text, "\n", -1);
      for (guint i = 0; lines[i]; i++) {
         const char *line = lines[i];
         const char *name = NULL;
         char *dest = NULL;
         if (g_str_has_prefix(line, "Default Sink:")) {
            name = line + strlen("Default Sink:");
            dest = pulse_default_sink;
         } else if (g_str_has_prefix(line, "Default Source:")) {
            name = line + strlen("Default Source:");
            dest = pulse_default_source;
         }
         if (dest && name) {
            char *trimmed = g_strstrip(g_strdup(name));
            g_strlcpy(dest, trimmed, 128);
            g_free(trimmed);
         }
      }
      g_strfreev(lines);
   }
   g_clear_error(&error);
   g_free(stdout_text);
   g_free(stderr_text);
   pulse_defaults_pending = FALSE;
}
static void audio_pulse_defaults_refresh(void) {
   if (pulse_defaults_pending ||
       (audio_graph_devices_selected(true) && audio_graph_devices_selected(false)))
      return;
   const gint64 now = g_get_monotonic_time();
   if (now < pulse_defaults_next_us)
      return;
   pulse_defaults_next_us = now + 3 * G_USEC_PER_SEC;
   GError *error = NULL;
   GSubprocess *child = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                        G_SUBPROCESS_FLAGS_STDERR_PIPE,
                                        &error, "pactl", "info", NULL);
   if (child) {
      pulse_defaults_pending = TRUE;
      g_subprocess_communicate_utf8_async(child, NULL, NULL,
                                          audio_pulse_defaults_done, NULL);
      g_object_unref(child);
   }
   g_clear_error(&error);
}
static void audio_graph_mark_incompatible_sdr_edges(rr_audio_graph_snapshot_t *graph);
static void audio_graph_mark_waiting(rr_audio_graph_snapshot_t *graph);
static void audio_publish_graph(const struct rrclient_rx_stream *streams, size_t count) {
   rr_audio_graph_t *graph = rr_audio_graph_new();

   if (!graph) {
      return;
   }
   audio_pulse_defaults_refresh();
   audio_pulse_streams_refresh();
   audio_pulse_capture_streams_refresh();
   rr_audio_graph_add_node(graph, "local.mix.tx.lq", RR_AG_MIXER);
   /* The common TX mixers remain useful, but encode/transport state now
    * lives under each room-owned room.audio.<UUID>.transport.{lq,hq}.
    * Do not expose a global selector: it silently targets the focused rig. */
   rr_audio_graph_add_node(graph, "local.mix.tx.hq", RR_AG_MIXER);
   rr_audio_graph_set_pcm_rates(graph, "local.mix.tx.hq", tx_hq_rate, tx_hq_rate);
   rr_audio_graph_set_health(graph, "local.mix.tx.hq",
                             tx_hq_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   rr_audio_graph_set_pcm_rates(graph, "local.mix.tx.lq", 16000, 16000);
   rr_audio_graph_set_health(graph, "local.mix.tx.lq",
                            tx_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   rr_audio_graph_add_node(graph, "local.mix.rx.lq", RR_AG_MIXER);
   rr_audio_graph_add_node(graph, "local.resample.rx.hq", RR_AG_PROCESSOR);
   rr_audio_graph_add_node(graph, "local.mix.rx.hq", RR_AG_MIXER);
   const bool show_primary_speaker = audio_primary_playback_enabled();
   if (show_primary_speaker)
      rr_audio_graph_add_node(graph, "local.dsp0.speaker.hq", RR_AG_SINK);
   /* The 16k mixer feeds HQ only through the one declared SRC. No
    * implicit HQ -> 16k feedback or direct mismatched PCM edges. */
   const guint32 hq_clock = rr_audio_engine_sample_rate(hq_engine);
   rr_audio_graph_set_pcm_rates(graph, "local.mix.rx.lq", 16000, 16000);
   rr_audio_graph_set_pcm_rates(graph, "local.resample.rx.hq", 16000, hq_clock);
   rr_audio_graph_set_pcm_rates(graph, "local.mix.rx.hq", hq_clock, hq_clock);
   if (show_primary_speaker)
      rr_audio_graph_set_pcm_rates(graph, "local.dsp0.speaker.hq", hq_clock, 0);
   rr_audio_graph_set_health(graph, "local.mix.rx.lq", rx_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   rr_audio_graph_set_health(graph, "local.resample.rx.hq", rx_engine && hq_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   rr_audio_graph_set_health(graph, "local.mix.rx.hq", hq_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   const bool speaker_wired = g_atomic_int_get(&hq_primary_connected);
   const bool speaker_ready = primary_playback_device.native_endpoint ?
      rr_audio_host_endpoint_ready(primary_playback_device.native_endpoint) :
      rx_sink_fd >= 0;
   if (show_primary_speaker)
      rr_audio_graph_set_health(graph, "local.dsp0.speaker.hq",
         !speaker_wired ? RR_AG_STOPPED :
         speaker_ready ? RR_AG_HEALTHY : RR_AG_FAILED);
   /* One executable SRC connection is represented by both visible edges.
    * Never display a converter-to-HQ link when its PCM input is disabled. */
   if (g_atomic_int_get(&rx16_hq_edge_connected)) {
      rr_audio_graph_add_link(graph, "local.mix.rx.lq", "local.resample.rx.hq", RR_AG_NORMAL);
      rr_audio_graph_add_link(graph, "local.resample.rx.hq", "local.mix.rx.hq", RR_AG_NORMAL);
   }
   if (show_primary_speaker && speaker_wired)
      rr_audio_graph_add_channel_link(graph, "local.mix.rx.hq",
         "local.dsp0.speaker.hq", RR_AG_NORMAL, RR_AG_CHANNEL_STEREO);
   /* The capture endpoint is a local TX source. LV2 taps are explicit
    * connections; its TX path is unaffected until a processed TX route exists. */
   /* Native capture is the true source; 16 kHz microphone PCM is a
    * processor output, not a second independent physical microphone. */
   const char *mic_backend = NULL, *mic_device = NULL;
   const bool no_microphone = !audio_primary_capture_selected();
   const bool native_mic_configured = !no_microphone &&
      !primary_capture_device.custom_pipeline &&
      (!g_strcmp0(cfg_get("audio.pipeline-mode"), "generated") ||
       audio_native_device(audio_graph_default_capture(), &mic_backend, &mic_device));
   if (!no_microphone) {
      rr_audio_graph_add_node(graph, "local.dsp0.mic.lq",
         native_mic_configured ? RR_AG_PROCESSOR : RR_AG_SOURCE);
      if (native_mic_configured)
         rr_audio_graph_set_input_policy(graph, "local.dsp0.mic.lq", RR_AG_INPUT_PER_CHANNEL);
      rr_audio_graph_set_pcm_rates(graph, "local.dsp0.mic.lq",
         native_mic_configured ? 16000 : 0, 16000);
   }
   const bool generator_src_live = primary_mic_generator_src &&
      primary_mic_generator_rate == audio_hq_capture_rate() &&
      audio_primary_mic_width() == 1;
   if (!no_microphone)
      rr_audio_graph_set_health(graph, "local.dsp0.mic.lq",
      (primary_capture_device.started ||
       (generator_src_live && (g_atomic_int_get(&primary_capture_device.rate16_output_connected) & 1)))
         ? RR_AG_HEALTHY : audio_enabled ? RR_AG_STOPPED : RR_AG_FAILED);
   if (!no_microphone && rr_audio_graph_add_node(graph, "local.dsp0.mic.hq", RR_AG_SOURCE)) {
      rr_audio_graph_set_route(graph, "local.dsp0.mic.hq", (char)g_atomic_int_get(&primary_mic_hq_route));
      if (g_atomic_int_get(&primary_mic_hq_route) != 'M')
         rr_audio_graph_add_link(graph, "local.dsp0.mic.hq", "local.mix.rx.hq", RR_AG_NORMAL);
      const unsigned rate = audio_hq_capture_rate();
      rr_audio_graph_set_pcm_rates(graph, "local.dsp0.mic.hq", 0, rate);
      rr_audio_graph_set_health(graph, "local.dsp0.mic.hq",
         (primary_capture_device.started && primary_capture_device.native_capture) || primary_capture_device.modem_hq_started
            ? RR_AG_HEALTHY : RR_AG_STOPPED);
   }
   if (!no_microphone && g_atomic_int_get(&tx_hq_mic_connected)) {
      const unsigned mask = audio_primary_mic_width() == 2 ? RR_AG_CHANNEL_STEREO : RR_AG_CHANNEL_LEFT;
      for (unsigned ch = 0; ch < audio_primary_mic_width(); ch++) {
         const unsigned pin = ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
         if (((unsigned)g_atomic_int_get(&tx_hq_mic_connected) & mask) & pin)
            rr_audio_graph_add_channel_link(graph, "local.dsp0.mic.hq",
                                            "local.mix.tx.hq", RR_AG_NORMAL, pin);
      }
   }
   if (!no_microphone && native_mic_configured) {
      /* The converter is in the device's declared topology even while the
       * capture worker is idle: operators must be able to restore wires. */
      const char *converter = "local.dsp0.mic.resample.lq";
      if (rr_audio_graph_add_node(graph, converter, RR_AG_PROCESSOR)) {
         rr_audio_graph_set_input_policy(graph, converter, RR_AG_INPUT_PER_CHANNEL);
         rr_audio_graph_set_pcm_rates(graph, converter,
            primary_capture_device.native_rate_hz ? primary_capture_device.native_rate_hz : audio_hq_capture_rate(), 16000);
         rr_audio_graph_set_health(graph, converter,
            ((primary_capture_device.src16 && primary_capture_device.started) ||
             generator_src_live) ? RR_AG_HEALTHY : RR_AG_STOPPED);
         const unsigned width_mask = audio_primary_mic_width() == 2 ?
            RR_AG_CHANNEL_STEREO : RR_AG_CHANNEL_LEFT;
         const unsigned mic_in = (unsigned)g_atomic_int_get(&primary_capture_device.rate16_input_connected) & width_mask;
         const unsigned mic_out = (unsigned)g_atomic_int_get(&primary_capture_device.rate16_output_connected) & width_mask;
         for (unsigned ch = 0; ch < audio_primary_mic_width(); ch++) {
            const unsigned pin = ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
            if (mic_in & pin)
               rr_audio_graph_add_channel_link(graph, "local.dsp0.mic.hq", converter,
                                               RR_AG_NORMAL, pin);
            if (mic_out & pin)
               rr_audio_graph_add_channel_link(graph, converter, "local.dsp0.mic.lq",
                                               RR_AG_NORMAL, pin);
         }
      }
   }
   unsigned mic_channels = no_microphone ? 0u : mic_route_mask(mic_tx_channels);
   if (!no_microphone)
      rr_audio_graph_set_route(graph, "local.dsp0.mic.lq", mic_route_from_mask(mic_channels));

   if (mic_channels) {
      /* Each visible L/R pin owns its own patch cord. In mono mode both
       * selected mixer ears may consume the same physical mono source;
       * stereo mode never silently duplicates one channel into the other. */
      for (unsigned ch = 0; ch < 2; ch++) {
         const unsigned pin = ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
         if (mic_channels & pin)
            rr_audio_graph_add_channel_link(graph, "local.dsp0.mic.lq",
                                            "local.mix.tx.lq", RR_AG_NORMAL, pin);
      }
   }
   for (unsigned i = 0; i < extra_audio_count; i++) {
      const rr_client_audio_device_t *ep = &extra_audio[i];
      /* An idle capture is still a routable processor output; health
       * describes execution, never whether its ports/cables exist. */
      if (!rr_audio_graph_add_node(graph, ep->id,
            ep->capture ? RR_AG_PROCESSOR : RR_AG_SINK)) {
         continue;
      }
      if (ep->capture)
         rr_audio_graph_set_pcm_rates(graph, ep->id, 16000, 16000);
      rr_audio_graph_set_health(graph, ep->id, ep->started ? RR_AG_HEALTHY : ep->pipeline ? RR_AG_STOPPED : RR_AG_FAILED);
      if (ep->capture) {
         char hq[64], converter[64];
         audio_extra_hq_name(ep->id, hq, sizeof(hq));
         audio_extra_resampler_name(ep->id, converter, sizeof(converter));
         if (rr_audio_graph_add_node(graph, hq, RR_AG_SOURCE)) {
            unsigned rate = audio_hq_capture_rate();
            rr_audio_graph_set_pcm_rates(graph, hq, 0, rate);
            rr_audio_graph_set_health(graph, hq,
               ep->started && ep->native_capture ? RR_AG_HEALTHY : RR_AG_STOPPED);
            if (rr_audio_graph_add_node(graph, converter, RR_AG_PROCESSOR)) {
               rr_audio_graph_set_pcm_rates(graph, converter, rate, 16000);
               rr_audio_graph_set_health(graph, converter,
                  ep->started && ep->src16 ? RR_AG_HEALTHY : RR_AG_STOPPED);
               if (g_atomic_int_get(&ep->rate16_input_connected))
                  rr_audio_graph_add_link(graph, hq, converter, RR_AG_NORMAL);
               if (g_atomic_int_get(&ep->rate16_output_connected))
                  rr_audio_graph_add_link(graph, converter, ep->id, RR_AG_NORMAL);
               /* Secondary SRC has real sockets even when unplugged. */
               rr_audio_graph_port_register_named(graph, converter, 0x6d01u,
                  RR_SIGNAL_PCM, FALSE, rate, FALSE, "MONO IN");
               rr_audio_graph_port_register_named(graph, converter, 0x6d02u,
                  RR_SIGNAL_PCM, TRUE, 16000, TRUE, "MONO OUT");
               rr_audio_graph_port_register_named(graph, ep->id, 0x6d03u,
                  RR_SIGNAL_PCM, FALSE, 16000, FALSE, "MONO IN");
               rr_audio_graph_port_register_named(graph, ep->id,
                  RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, 16000, TRUE, "MONO OUT");
               rr_audio_graph_port_register_named(graph, hq,
                  RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, rate, TRUE, "MONO OUT");
            }
         }
      }
      if (ep->capture) {
         unsigned mask = g_atomic_int_get(&ep->route_mask) & 3u;
         rr_audio_graph_set_route(graph, ep->id, mic_route_from_mask(mask));
         if (mask) {
            rr_audio_graph_add_channel_link(graph, ep->id, "local.mix.tx.lq", RR_AG_NORMAL, mask);
         }
      } else if (ep->mixer) {
         char *id = audio_device_mixer_id(ep);
         if (rr_audio_graph_add_node(graph, id, RR_AG_MIXER)) {
            rr_audio_graph_set_health(graph, id, ep->started ? RR_AG_HEALTHY : RR_AG_STOPPED);
            rr_audio_graph_add_link(graph, id, ep->id, RR_AG_NORMAL);
            /* Actual saved speaker subscriptions publish their own
             * independent input links below. */
         }
         g_free(id);
      }
   }
   /* Private calls have named, patchable sources, never hidden speakers. */
   for (unsigned i=0; i<IRC_AUDIO_MAX_SESSIONS; ++i) {
      if (!dcc_sinks[i].attachment[0]) continue;
      const char *id=dcc_sinks[i].id;
      if (!rr_audio_graph_add_node(graph,id,RR_AG_SOURCE)) continue;
      rr_audio_graph_set_pcm_rates(graph,id,0,16000);
      rr_audio_graph_set_health(graph,id,rx_engine ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_stream_status_t status={0};
      if (rx_engine && rr_audio_engine_stream_status(rx_engine,id,&status)) {
         rr_audio_graph_set_route(graph,id,status.route);
         if (status.route!='M')
            rr_audio_graph_add_link(graph,id,"local.mix.rx.lq",RR_AG_NORMAL);
      }
   }
   /* The native I/Q oscillator has two phase-locked audio outputs.
    * The actual samples are mixed directly on the HQ audio clock. */
   for (unsigned i = 0; i < RR_AUDIO_OSC_MAX; i++) {
      const rr_audio_osc_config_t *cfg = &oscillator_configs[i];
      if (!cfg->active) {
         continue;
      }
      char id[64];
      g_snprintf(id, sizeof(id), "osc.%u", i + 1);
      if (!rr_audio_graph_add_node(graph, id, RR_AG_SOURCE)) {
         continue;
      }
      rr_audio_graph_set_health(graph, id, osc_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
      unsigned mask = 0;
      for (unsigned pin = 0; pin < 2; pin++) {
         unsigned bus = osc_bus[i][pin];
         if (!bus) {
            continue;
         }
         unsigned bit = pin ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
         mask |= bit;
         for (unsigned dest = 1; dest <= 3; dest++) {
            if (bus & (1u << (dest - 1))) {
               rr_audio_graph_add_port_link(graph, id, audio_osc_bus_name(dest), RR_AG_NORMAL, bit, RR_AG_CHANNEL_STEREO);
            }
         }
      }
      rr_audio_graph_set_route(graph, id, mask == 3 ? 'S' : mask == 1 ? 'L' : mask == 2 ? 'R' : 'M');
      for (unsigned input = 0; input < 3; input++) {
         const char *source = osc_control_bindings[i][input];
         if (!*source) {
            continue;
         }
         rr_audio_graph_add_node(graph, source, RR_AG_SOURCE);
         rr_osc_numeric_t *numeric = audio_osc_numeric_slot(source, FALSE);
         rr_audio_graph_set_health(graph, source, numeric && numeric->valid ? RR_AG_HEALTHY : RR_AG_STOPPED);
         rr_audio_graph_add_numeric_link(graph, source, id, input);
      }
   }
   /* Full-duplex virtual sound cards are physical-media boundaries in
    * their own right, not aliases for CAT/GPS virtual rigs. Publish them
    * independently, even when no virtual rig has been created. */
   for (unsigned slot = 0; slot < RR_SERCOM_VRIG_MAX; slot++) {
      if (!rr_vrig_audio_present(slot)) {
         continue;
      }
      char id[64];
      g_snprintf(id, sizeof(id), "audio.vcard%u", slot);
      if (!rr_audio_graph_add_node(graph, id, RR_AG_PROCESSOR)) {
         continue;
      }
      rr_audio_graph_set_pcm_rates(graph, id, 48000, 48000);
      rr_audio_graph_set_health(graph, id,
         rr_vrig_audio_ready(slot) ? RR_AG_HEALTHY :
         rr_vrig_audio_enabled(slot) ? RR_AG_STARTING : RR_AG_STOPPED);
      rr_audio_graph_port_register_named(graph, id, 0x7c00u,
         RR_SIGNAL_PCM, FALSE, 48000, FALSE, "RX L IN");
      rr_audio_graph_port_register_named(graph, id, 0x7c01u,
         RR_SIGNAL_PCM, FALSE, 48000, FALSE, "RX R IN");
      rr_audio_graph_port_register_named(graph, id, 0x7c02u,
         RR_SIGNAL_PCM, TRUE, 48000, FALSE, "TX L OUT");
      rr_audio_graph_port_register_named(graph, id, 0x7c03u,
         RR_SIGNAL_PCM, TRUE, 48000, FALSE, "TX R OUT");
      char sources[RR_VRIG_PCM_INPUT_MAX][64];
      const size_t inputs = rr_vrig_rx_sources(slot, sources,
                                                G_N_ELEMENTS(sources));
      for (size_t i = 0; i < MIN(inputs, G_N_ELEMENTS(sources)); i++) {
         rr_audio_graph_add_node(graph, sources[i], RR_AG_SOURCE);
         rr_audio_graph_add_channel_link(graph, sources[i], id,
                                         RR_AG_NORMAL, RR_AG_CHANNEL_STEREO);
      }
   }
   /* Read-only numeric voltage sinks use the same graph as other typed
    * controls. Never treat PCM or PTT as an implicit voltage source. */
   audio_voltage_meter_load();
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      G_LOCK(voltage_meter);
      rr_voltage_meter_t saved_meter = voltage_meters[i];
      G_UNLOCK(voltage_meter);
      const rr_voltage_meter_t *meter = &saved_meter;
      if (!meter->active) {
         continue;
      }
      char id[64];
      g_snprintf(id, sizeof(id), "meter.voltage.%u", i + 1);
      if (!rr_audio_graph_add_node(graph, id, RR_AG_SINK)) {
         continue;
      }
      rr_audio_graph_set_health(graph,id,
         meter->pcm && !rr_audio_utility_meter_available() ?
         RR_AG_FAILED : RR_AG_HEALTHY);
      if (!meter->source[0]) {
         continue;
      }
      if (!meter->pcm) {
         rr_audio_graph_add_node(graph, meter->source, g_str_has_prefix(meter->source, "proc.utility.") ? RR_AG_PROCESSOR : RR_AG_SOURCE);
         rr_audio_graph_add_numeric_link(graph, meter->source, id, 0);
      }
   }
   /* User-created numeric control sources can exist before any connection. */
   for (unsigned i = 0; i < RR_OSC_CONTROL_SOURCES; i++) {
      if (!osc_numeric[i].id[0]) {
         continue;
      }
      rr_audio_graph_add_node(graph, osc_numeric[i].id, RR_AG_SOURCE);
      const bool online = osc_numeric[i].valid &&
         (!g_str_has_prefix(osc_numeric[i].id, "control.midi.") ||
          audio_midi_source_online(osc_numeric[i].id));
      rr_audio_graph_set_health(graph, osc_numeric[i].id, online ? RR_AG_HEALTHY : RR_AG_STOPPED);
   }
   /* Real 48 kHz voice speaker mixer. The explicit output connection is
    * reflected here and enforced by the registered hq_engine stream route. */
   if (rr_audio_graph_add_node(graph, "local.chat.mix", RR_AG_MIXER)) {
      rr_audio_graph_set_pcm_rates(graph, "local.chat.mix", 48000, 48000);
      rr_audio_graph_set_health(graph, "local.chat.mix",
         chat_engine ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_set_route(graph, "local.chat.mix", chat_mix_route);
      if (chat_mix_route != 'M')
         rr_audio_graph_add_channel_link(graph, "local.chat.mix", "local.mix.rx.hq",
            RR_AG_NORMAL, chat_mix_route == 'L' ? RR_AG_CHANNEL_LEFT :
            chat_mix_route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO);
   }
   /* The playback source is always present, including while stopped. */
   rr_audio_graph_add_node(graph, RECORDING_PLAYBACK_ID, RR_AG_SOURCE);
   rr_audio_graph_set_pcm_rates(graph, RECORDING_PLAYBACK_ID, 0, 16000);
   if (rr_audio_graph_add_node(graph, DECODER_RX_ID, RR_AG_SOURCE)) {
      rr_audio_graph_set_pcm_rates(graph, DECODER_RX_ID, 0, 16000);
      rr_audio_graph_set_health(graph, DECODER_RX_ID, rx_codec[0] ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_set_route(graph, DECODER_RX_ID, decoder_rx_route);
      if (decoder_rx_route != 'M')
         rr_audio_graph_add_channel_link(graph, DECODER_RX_ID, "local.mix.rx.lq", RR_AG_NORMAL,
            decoder_rx_route == 'L' ? RR_AG_CHANNEL_LEFT :
            decoder_rx_route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO);
   }
   if (rr_audio_graph_add_node(graph, UI_SOUNDS_ID, RR_AG_SOURCE)) {
      rr_audio_graph_set_pcm_rates(graph, UI_SOUNDS_ID, 0, 16000);
      rr_audio_graph_set_health(graph, UI_SOUNDS_ID, rx_engine ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_set_route(graph, UI_SOUNDS_ID, ui_sounds_route);
      if (ui_sounds_route != 'M')
         rr_audio_graph_add_channel_link(graph, UI_SOUNDS_ID, "local.mix.rx.lq", RR_AG_NORMAL,
            ui_sounds_route == 'L' ? RR_AG_CHANNEL_LEFT :
            ui_sounds_route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO);
      if (ui_sounds_tx_route != 'M')
         rr_audio_graph_add_channel_link(graph, UI_SOUNDS_ID, "local.mix.tx.lq", RR_AG_NORMAL,
            ui_sounds_tx_route == 'L' ? RR_AG_CHANNEL_LEFT :
            ui_sounds_tx_route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO);
   }
   if (rr_audio_graph_add_node(graph, UI_SOUNDS_HQ_ID, RR_AG_PROCESSOR)) {
      rr_audio_graph_set_pcm_rates(graph, UI_SOUNDS_HQ_ID, 16000, hq_clock);
      G_LOCK(ui_sounds_hq_src);
      bool ui_hq_ready=ui_sounds_hq_src!=NULL;
      G_UNLOCK(ui_sounds_hq_src);
      rr_audio_graph_set_health(graph, UI_SOUNDS_HQ_ID,
                                hq_engine && ui_hq_ready ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_set_route(graph, UI_SOUNDS_HQ_ID, ui_sounds_hq_route);
      /* This is a real named processor input, not a hidden HQ dispatch.
       * Its output may feed modem/utility/device sinks even if local.mix.rx.hq is
       * disconnected. Only sink-facing wires determine audible routing. */
      rr_audio_graph_add_link(graph, UI_SOUNDS_ID, UI_SOUNDS_HQ_ID, RR_AG_NORMAL);
      if (ui_sounds_hq_route != 'M') {
         rr_audio_graph_add_channel_link(graph, UI_SOUNDS_HQ_ID, "local.mix.rx.hq", RR_AG_NORMAL,
            ui_sounds_hq_route == 'L' ? RR_AG_CHANNEL_LEFT :
            ui_sounds_hq_route == 'R' ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_STEREO);
      }
   }
   rr_audio_graph_set_health(graph, RECORDING_PLAYBACK_ID, rx_engine ? RR_AG_HEALTHY : RR_AG_FAILED);
   rr_audio_graph_set_route(graph, RECORDING_PLAYBACK_ID, recording_playback_route);
   unsigned play_channels = recording_playback_route == 'L'   ? RR_AG_CHANNEL_LEFT
                            : recording_playback_route == 'R' ? RR_AG_CHANNEL_RIGHT
                            : recording_playback_route == 'M' ? 0
                                                              : RR_AG_CHANNEL_STEREO;

   if (play_channels) {
      rr_audio_graph_add_channel_link(graph, RECORDING_PLAYBACK_ID, "local.mix.rx.lq", RR_AG_NORMAL, play_channels);
   }
   unsigned playback_hq_rate = audio_hq_rate_hz();
   if (playback_hq_rate && rr_audio_graph_add_node(graph, RECORDING_PLAYBACK_HQ, RR_AG_SOURCE)) {
      rr_audio_graph_set_pcm_rates(graph, RECORDING_PLAYBACK_HQ, 0, playback_hq_rate);
      rr_audio_graph_set_health(graph, RECORDING_PLAYBACK_HQ, RR_AG_HEALTHY);
      rr_audio_graph_set_route(graph, RECORDING_PLAYBACK_HQ, recording_playback_hq_route);
      unsigned channels = recording_playback_hq_route == 'S' ? RR_AG_CHANNEL_STEREO
                          : recording_playback_hq_route == 'L' ? RR_AG_CHANNEL_LEFT
                          : recording_playback_hq_route == 'R' ? RR_AG_CHANNEL_RIGHT : 0;
      if (channels) {
         rr_audio_graph_add_channel_link(graph, RECORDING_PLAYBACK_HQ, "local.mix.rx.hq", RR_AG_NORMAL, channels);
      }
   }

   for (size_t i = 0; i < count && i < RR_AUDIO_GRAPH_MAX_NODES - 11 - 4 * RR_LOCAL_MODEM_MAX; i++) {
      const struct rrclient_rx_stream *stream = &streams[i];

      /* Only one logical RX transport is published for each owner media
       * UUID. Connection-private client-rx-N decoders never appear as
       * additional routable graph blocks. */
      char logical[64];
      const char *source_id = stream->id;
      bool is_room_rx = false;
      if (g_str_has_prefix(stream->id, "client-rx-")) {
         rx_route_t *bound = audio_room_transport_selected(stream->uuid);
         if (!bound || strcmp(bound->identity, stream->id)) {
            continue;
         }
         audio_room_transport_id(stream->uuid, false, logical);
         source_id = logical;
         is_room_rx = true;
      }

      if (!rr_audio_graph_add_node(graph, source_id, RR_AG_SOURCE)) {
         continue;
      }
      rr_audio_graph_set_health(graph, source_id, RR_AG_HEALTHY);
      rr_audio_engine_t *owner = audio_stream_engine(stream->id);
      rr_audio_graph_set_pcm_rates(graph, source_id, 0, rr_audio_engine_sample_rate(owner));
      /* SOURCE status reports its Boolean MUTE gate. Mixer lane
       * subscriptions are separate graph edges, not a mute state. */
      rr_audio_graph_set_route(graph, source_id,
          (audio_local_sdr_source_id(source_id) ||
           (g_str_has_prefix(source_id,"room.audio.") &&
            g_str_has_suffix(source_id,".rx"))) ?
              (audio_source_graph_muted(source_id) ? 'M' : 'S') :
              stream->output);
      if (is_room_rx) {
         /* The preference-owned Boolean wire gates only the listening
          * stream of this source. The unmodified PCM output still feeds
          * modems, recorders, waterfalls and other graph destinations. */
         char ptt_id[64];
         g_snprintf(ptt_id, sizeof(ptt_id), "room.ptt.%.36s.active",
                    stream->uuid);
         rr_audio_graph_port_register_named(graph, source_id,
            RR_AUDIO_TALKBACK_MONITOR_MUTE_SOCKET, RR_SIGNAL_BOOL,
            FALSE, 0, FALSE, "MONITOR MUTE");
         if (rr_audio_graph_add_node(graph, ptt_id, RR_AG_SOURCE)) {
            rr_audio_graph_set_health(graph, ptt_id, RR_AG_HEALTHY);
            rr_audio_graph_port_register_named(graph, ptt_id,
               RR_AUDIO_TALKBACK_PTT_SOCKET, RR_SIGNAL_BOOL,
               TRUE, 0, FALSE, "PTT ACTIVE");
            if (g_atomic_int_get(&audio_talkback_opt_out)) {
               rr_audio_graph_port_connect(graph, ptt_id,
                  RR_AUDIO_TALKBACK_PTT_SOCKET, source_id,
                  RR_AUDIO_TALKBACK_MONITOR_MUTE_SOCKET, NULL);
            }
         }
      }
      /* An SDR source never grows a monitor wire from route metadata.
       * Its PCM consumers are only the saved, explicit graph connections. */
      if (!audio_local_sdr_source_id(source_id)) {
         unsigned channels = stream->output == 'L' ? RR_AG_CHANNEL_LEFT
                           : stream->output == 'R' ? RR_AG_CHANNEL_RIGHT
                           : stream->output == 'M' ? 0
                                                   : RR_AG_CHANNEL_STEREO;
         if (channels)
            rr_audio_graph_add_channel_link(graph, source_id,
               owner == hq_engine ? "local.mix.rx.hq" : "local.mix.rx.lq",
               RR_AG_NORMAL, channels);
      }
   }

   /* Voice speakers are real PCM-producing graph sources.  Display the
    * current per-speaker mixer routes, rather than hiding the decoder
    * fanout behind a callback. */
   g_rec_mutex_lock(&rx_source_epoch_lock);
   if (chat_engine && chat_pcm_streams) {
      GHashTableIter speaker_iter;
      gpointer speaker_key;
      g_hash_table_iter_init(&speaker_iter, chat_pcm_streams);
      while (g_hash_table_iter_next(&speaker_iter, &speaker_key, NULL)) {
         const char *speaker_id = speaker_key;
         rr_audio_stream_status_t speaker_status = {0};
         rr_pcm_stream_format_t speaker_format = {0};
         if (!rr_audio_engine_stream_status(chat_engine, speaker_id, &speaker_status) ||
             !rr_audio_engine_stream_format(chat_engine, speaker_id, &speaker_format) ||
             !rr_audio_graph_add_node(graph, speaker_id, RR_AG_SOURCE))
            continue;
         rr_audio_graph_set_pcm_rates(graph, speaker_id,
                                      speaker_format.sample_rate_hz, 48000);
         rr_audio_graph_set_health(graph, speaker_id, RR_AG_HEALTHY);
         rr_audio_graph_set_route(graph, speaker_id, speaker_status.route);
         const unsigned speaker_mask =
            speaker_status.route == 'L' ? RR_AG_CHANNEL_LEFT :
            speaker_status.route == 'R' ? RR_AG_CHANNEL_RIGHT :
            speaker_status.route == 'S' ? RR_AG_CHANNEL_STEREO : 0;
         if (speaker_mask)
            rr_audio_graph_add_channel_link(graph, speaker_id,
                                             "local.chat.mix", RR_AG_NORMAL, speaker_mask);
      }
   }
   g_rec_mutex_unlock(&rx_source_epoch_lock);

   /* One real room PCM source per voice room. Individual Opus speaker
    * streams live inside the room mixer and never appear as graph blocks. */
   if (voice_room_mixers) {
      GHashTableIter voice_iter;
      gpointer room_value;
      g_hash_table_iter_init(&voice_iter, voice_room_mixers);
      while (g_hash_table_iter_next(&voice_iter, NULL, &room_value)) {
         rr_voice_room_mix_t *room = room_value;
         if (!rr_audio_graph_add_node(graph, room->id, RR_AG_SOURCE)) continue;
         rr_audio_graph_set_pcm_rates(graph, room->id, 48000, 48000);
         rr_audio_graph_set_health(graph, room->id,
            g_atomic_int_get(&room->active) ? RR_AG_HEALTHY : RR_AG_STOPPED);
         const char route = audio_room_transport_graph_route(room->token,48000);
         rr_audio_graph_set_route(graph, room->id,
             audio_source_graph_muted(room->id) ? 'M' : 'S');
         const unsigned channels = route == 'L' ? RR_AG_CHANNEL_LEFT :
                                   route == 'R' ? RR_AG_CHANNEL_RIGHT :
                                   route == 'S' ? RR_AG_CHANNEL_STEREO : 0;
         if (channels)
            rr_audio_graph_add_channel_link(graph, room->id,
                 "local.mix.rx.hq", RR_AG_NORMAL, channels);
         if (rr_audio_graph_add_node(graph, room->tx_id, RR_AG_SINK)) {
            const int tx_mode = audio_chat_capture_mode(room->tx_source);
            const unsigned tx_rate = tx_mode == 2 ? 48000u : 16000u;
            rr_audio_graph_set_pcm_rates(graph, room->tx_id, tx_rate, 0);
            rr_audio_graph_set_health(graph, room->tx_id,
                 g_atomic_int_get(&room->active) ? RR_AG_HEALTHY : RR_AG_STOPPED);
            if (room->tx_source[0] && tx_mode > 0)
               rr_audio_graph_add_channel_link(graph, room->tx_source,
                       room->tx_id, RR_AG_NORMAL, RR_AG_CHANNEL_LEFT);
         }
      }
   }

   /* Locally attached RTL-SDR slices are physical RX sources, not network
    * media channels: show independent blocks and real PCM mixer links. */
   char local_sdr_sources[8][64] = {0};
   size_t local_sdr_count = rrclient_sdr_local_slices(local_sdr_sources, G_N_ELEMENTS(local_sdr_sources));
   for (size_t i = 0; i < MIN(local_sdr_count, G_N_ELEMENTS(local_sdr_sources)); i++) {
      const char *id = local_sdr_sources[i];
      rr_audio_engine_t *owner = audio_stream_engine(id);
      if (!owner || !rr_audio_graph_add_node(graph, id, RR_AG_SOURCE)) {
         continue;
      }
      rr_audio_graph_set_health(graph, id, RR_AG_HEALTHY);
      rr_audio_graph_set_pcm_rates(graph, id, 0, rr_audio_engine_sample_rate(owner));
      rr_audio_graph_set_route(graph, id,
         audio_source_graph_muted(id) ? 'M' : 'S');
      /* Publish only the mix subscription actually executing in this
       * graph's mixer. This is NOT a saved/default listening route:
       * the subscription is installed by the explicit graph-wire editor
       * and reconciled from its persisted wire intents on reconnect. */
      rr_audio_stream_status_t executed={0};
      if (rr_audio_engine_stream_status(owner,id,&executed)) {
         const unsigned channels=
            executed.route=='L' ? RR_AG_CHANNEL_LEFT :
            executed.route=='R' ? RR_AG_CHANNEL_RIGHT :
            executed.route=='S' ? RR_AG_CHANNEL_STEREO : 0;
         if (channels)
            rr_audio_graph_add_channel_link(graph,id,
               owner==hq_engine ? "local.mix.rx.hq" : "local.mix.rx.lq",
               RR_AG_NORMAL,channels);
      }
   }

   /* Every named script PCM output is an independent patchable source.
    * Port IDs persist even though the producing VM may be reloaded. */
   if (script_pcm_sources) {
      GHashTableIter it;
      gpointer key, value;
      g_hash_table_iter_init(&it, script_pcm_sources);
      while (g_hash_table_iter_next(&it, &key, &value)) {
         const rr_script_pcm_source_t *source = value;
         if (!rr_audio_graph_add_node(graph, source->id, RR_AG_SOURCE)) {
            continue;
         }
         rr_audio_graph_set_pcm_rates(graph, source->id, 0, source->rate);
         rr_audio_graph_set_health(graph, source->id, RR_AG_HEALTHY);
         rr_audio_graph_set_route(graph, source->id, source->masks[0] == 3 ? 'S' : source->masks[0] == 1 ? 'L' : source->masks[0] == 2 ? 'R' : 'M');
         for (unsigned bus = 0; bus < 3; bus++) {
            if (source->masks[bus]) {
               rr_audio_graph_add_channel_link(graph, source->id, script_pcm_bus(bus), RR_AG_NORMAL, source->masks[bus]);
            }
         }
      }
   }
   for (unsigned b = 1; b <= RR_SOUNDBOARD_MAX; b++) {
      rr_soundboard_info_t board;
      if (!rr_soundboard_get(b, &board)) {
         continue;
      }
      char id[32];
      g_snprintf(id, sizeof(id), "soundboard.%u", b);
      if (!rr_audio_graph_add_node(graph, id, RR_AG_SOURCE)) {
         continue;
      }
      rr_audio_graph_set_health(graph, id, board.playing ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_set_route(graph, id, board.route == 'T' ? 'M' : board.route);
      for (unsigned port = 0; port < 2; port++) {
         for (unsigned bus = 0; bus < 3; bus++) {
            unsigned mask = board.mixer_mask[port][bus];
            if (mask) {
               rr_audio_graph_add_port_link(graph, id, bus == 0 ? "local.mix.rx.lq" : bus == 1 ? "local.mix.rx.hq" : "local.mix.tx.lq", RR_AG_NORMAL, 1u << port, mask);
            }
         }
      }
   }

   for (unsigned b = 1; b <= RR_SOUNDBOARD_MAX; b++) {
      rr_soundboard_info_t board;
      if (!rr_soundboard_get(b, &board) || !board.numeric_source[0]) {
         continue;
      }
      char id[32];
      g_snprintf(id, sizeof(id), "soundboard.%u", b);
      rr_audio_graph_add_node(graph, board.numeric_source, RR_AG_SOURCE);
      rr_osc_numeric_t *numeric = audio_osc_numeric_slot(board.numeric_source, FALSE);
      rr_audio_graph_set_health(graph, board.numeric_source, numeric && numeric->valid ? RR_AG_HEALTHY : RR_AG_STOPPED);
      rr_audio_graph_add_numeric_link(graph, board.numeric_source, id, 0);
   }
   /* Each standalone LV2 instance is a genuine one-in/one-out audio processor, not a synthetic UI-only control node. */
   for (guint slot = 1; slot <= RR_AUDIO_EFFECT_MAX; slot++) {
      rr_lv2_effect_t *fx = &lv2_effects[slot - 1];

      if (!g_atomic_int_get(&fx->active)) {
         continue;
      }

      char public_id[32];
      g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", slot);
      if (!rr_audio_graph_add_node(graph, public_id, RR_AG_PROCESSOR)) {
         continue;
      }
      rr_audio_graph_set_input_policy(graph, public_id, RR_AG_INPUT_PER_CHANNEL);
      rr_audio_graph_set_health(graph, public_id, audio_lv2_stage_failed(fx) ? RR_AG_FAILED : RR_AG_HEALTHY);

      if (g_atomic_int_get(&fx->failed)) {
         continue;
      }
   }

   /* All proc.lv2 nodes are now present; links may run from any numbered
    * effect to another, independent of creation/order of the slots. */
   for (guint slot = 1; slot <= RR_AUDIO_EFFECT_MAX; slot++) {
      rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
      if (!g_atomic_int_get(&fx->active) || audio_lv2_stage_failed(fx)) {
         continue;
      }

      char public_id[32];
      g_snprintf(public_id, sizeof(public_id), "proc.lv2.%u", slot);
      for (guint ch = 0; ch < 2; ch++) {
         if (fx->source[ch][0]) {
            /* Processor output streams have .L/.R names in PCM, but the
             * graph node is their common proc.lv2.N block. Resolve the
             * endpoint without discarding the selected output channel. */
            const char *from = fx->source[ch];
            char parent[64];
            unsigned upstream = 0;
            char side = 0, extra = 0;
            if (sscanf(from, "proc.lv2.%u.%c%c", &upstream, &side, &extra) == 2 && upstream >= 1 && upstream <= RR_AUDIO_EFFECT_MAX &&
                (side == 'L' || side == 'R')) {
               g_snprintf(parent, sizeof(parent), "proc.lv2.%u", upstream);
               from = parent;
            }
            unsigned osc_slot = 0, osc_port = 0;
            if (audio_osc_source_port(from, &osc_slot, &osc_port)) {
               g_snprintf(parent, sizeof(parent), "osc.%u", osc_slot);
               from = parent;
            }
            unsigned board_slot = 0, board_port = 0;
            bool board_source = soundboard_port(from, &board_slot, &board_port);
            if (board_source) {
               g_snprintf(parent, sizeof(parent), "soundboard.%u", board_slot);
               from = parent;
            }
            rr_audio_graph_add_port_link(graph, from, public_id, RR_AG_NORMAL,
                                         board_source ? (1u << board_port)
                                         : osc_slot   ? (osc_port ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT)
                                                      : (ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT),
                                         ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT);
         }
         if (ch >= fx->channels) {
            continue; /* Mono has one output only. */
         }
         unsigned mask = (fx->output[ch] == 'L' || fx->output[ch] == 'X')   ? RR_AG_CHANNEL_LEFT
                         : (fx->output[ch] == 'R' || fx->output[ch] == 'Y') ? RR_AG_CHANNEL_RIGHT
                         : (fx->output[ch] == 'S' || fx->output[ch] == 'Z') ? RR_AG_CHANNEL_STEREO
                                                                            : 0;

         if (mask) {
            rr_audio_graph_add_port_link(graph, public_id, audio_lv2_tx_route(fx->output[ch]) ? "local.mix.tx.lq" : fx->rate_hz > 16000 ? "local.mix.rx.hq" : "local.mix.rx.lq", RR_AG_NORMAL,
                                         ch ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT, mask);
         }
      }
   }

   /* Modem decoder blocks branch directly from the pre-effects decoded PCM. Each modem also advertises its future TX audio and PTT side explicitly, but those
    * outputs have no routing links until PTT authorization exists. */
   rr_local_modem_route_t modems[RR_LOCAL_MODEM_MAX] = {0};
   size_t modem_count = rr_local_modem_routes(modems, G_N_ELEMENTS(modems));

   for (size_t i = 0; i < modem_count; i++) {
      char rx_id[64], tx_id[64];
      g_snprintf(rx_id, sizeof(rx_id), "modem%u.rx", modems[i].slot);
      g_snprintf(tx_id, sizeof(tx_id), "modem%u.tx", modems[i].slot);

      if (rr_audio_graph_add_node(graph, rx_id, RR_AG_SINK)) {
         /* The graph pin is the capture boundary, not the decoder's
          * internal processing clock. Its owned FIR is not a graph block. */
         const unsigned capture_rate = audio_modem_capture_source_rate(modems[i].source);
         rr_audio_graph_set_pcm_rates(graph, rx_id,
            capture_rate ? capture_rate : modems[i].input_rate_hz ? modems[i].input_rate_hz : 16000, 0);
         rr_audio_graph_set_health(graph, rx_id, RR_AG_HEALTHY);


      }

      if (modems[i].tx_enabled && rr_audio_graph_add_node(graph, tx_id, RR_AG_SOURCE)) {
         rr_audio_graph_set_health(graph, tx_id, RR_AG_STOPPED);

         if (!strcmp(modems[i].tx_target, "local.mix.tx.lq")) {
            rr_audio_graph_add_channel_link(graph, tx_id, "local.mix.tx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT);
         }
      }
   }

   /* Only real transmit-capable receivers advertise a rig TX sink. RX-only remote SDRs must not gain a phantom TX block. */
   for (size_t i = 0; i < count; i++) {
      if (!rrclient_media_rx_has_tx(streams[i].uuid)) continue;
      if (g_str_has_prefix(streams[i].id, "client-rx-")) {
         rx_route_t *selected = audio_room_transport_selected(streams[i].uuid);
         if (!selected || strcmp(selected->identity, streams[i].id)) continue;
      }
      char tx[64];
      if (g_str_has_prefix(streams[i].id, "client-rx-"))
         audio_room_transport_id(streams[i].uuid, true, tx);
      else
         g_snprintf(tx, sizeof(tx), "rig.%08x.tx", g_str_hash(streams[i].id));

      /* Stable TX endpoint ownership follows the remote room, not the
       * physical server rigN block or the focused GTK connection. */
      if (g_str_has_prefix(streams[i].id, "client-rx-")) {
         /* The room publisher owns all three TX faces and their typed
          * sockets. Pre-creating .tx here prevented the publisher from
          * registering its Boolean input, and legacy direct modem links
          * advertised PCM cables to a control-only node. */
         rr_roomtx_publish_graph(graph, streams[i].uuid);
         continue;
      }
      rr_audio_graph_add_node(graph, tx, RR_AG_SINK);
      /* Transport readiness and RF keying are separate: a subscribed
       * active room is ready even while PTT is safely released. */
      rr_audio_graph_set_health(graph, tx,
         streams[i].active_tx ? RR_AG_HEALTHY : RR_AG_STOPPED);

      if (rrclient_media_rx_is_active_tx(streams[i].uuid)) {
         /* A direct modem wire is bound to this receiver's immutable
          * stream-derived endpoint. It cannot silently move on focus change. */
         for (size_t j = 0; j < modem_count; j++) {
            if (modems[j].tx_enabled && !strcmp(modems[j].tx_target, tx)) {
               char from[64];
               g_snprintf(from, sizeof(from), "modem%u.tx", modems[j].slot);
               rr_audio_graph_add_channel_link(graph, from, tx, RR_AG_NORMAL, RR_AG_CHANNEL_LEFT);
            }
         }
      }

      for (size_t j = 0; j < modem_count; j++) {
         char from[64];
         g_snprintf(from, sizeof(from), "modem%u.tx", modems[j].slot);

         if (modems[j].tx_enabled && !strcmp(modems[j].ptt_target, streams[i].id)) {
            rr_audio_graph_add_channel_link(graph, from, tx, RR_AG_CONTROL, RR_AG_CHANNEL_LEFT);
         }
      }
   }

   /* All SDR slots advertise a permanent IQ OUT port, even while a current
    * receiver is in AF mode, offline, or lacks IQ support. Wiring belongs
    * to the slot, and the executor emits only when native complex IQ arrives.
    * Never assign the 16 kHz speaker clock to the IQ output. */
   {
      rr_audio_graph_snapshot_t *iq_inventory = g_new0(rr_audio_graph_snapshot_t, 1);
      if (iq_inventory && rr_audio_graph_snapshot(graph, iq_inventory)) {
         for (guint i = 0; i < iq_inventory->node_count; ++i) {
            const rr_ag_view_node_t *node = &iq_inventory->nodes[i];
            if (node->type != RR_AG_SOURCE ||
                !audio_local_sdr_source_id(node->id) ||
                node->id[10] < 'A' || node->id[10] > 'Z' || node->id[11])
               continue;
            rr_audio_graph_port_register_named(graph,node->id,4096,
               RR_SIGNAL_IQ,TRUE,0,FALSE,"IQ OUT");
         }
      }
      g_free(iq_inventory);
   }
   /* TCI listener endpoints belong to stable VRig slots, independent
    * of focus or a currently connected peer. Outgoing TCI connections
    * use the same user-visible transport pin schema. These descriptors
    * are intentionally dormant until PCM/IQ workers are graph-bound. */
   for(unsigned slot=0;slot<RR_SERCOM_VRIG_MAX;slot++) {
      if(!rr_vrig_present(slot))continue;
      char key[96],identity[32];
      g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.enabled",slot);
      char *enabled=rrclient_database_setting_get(key);
      bool listen=enabled && !strcmp(enabled,"true");
      g_free(enabled);
      g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.connect-url",slot);
      char *peer=rrclient_database_setting_get(key);
      bool connect=peer && *peer;
      g_free(peer);
      if(!listen && !connect)continue;
      g_snprintf(identity,sizeof(identity),"vrig%u",slot);
      (void)rr_tci_graph_add_blocks(graph,identity,false,false,0,0);
   }
   rr_audio_utility_publish(graph);
   audio_iq_publish_blocks(graph);
   audio_iq_publish_wires(graph);
   /* Saved receiver-to-speaker patches are rendered only when both
    * endpoints currently exist. Unplugging a device never destroys its
    * connection record; it will be restored by its stable PA identity. */
   for (unsigned i = 0; i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture || !ep->mixer || !ep->sources) {
         continue;
      }
      char *mix_id = audio_device_mixer_id(ep);
      GHashTableIter iter;
      gpointer key, value;
      g_hash_table_iter_init(&iter, ep->sources);
      while (g_hash_table_iter_next(&iter, &key, &value)) {
         unsigned channels = mic_route_mask((char)GPOINTER_TO_INT(value));
         if (!channels) {
            continue;
         }
         unsigned bs = 0, bp = 0;
         if (audio_osc_source_port(key, &bs, &bp)) {
            char parent[32];
            g_snprintf(parent, sizeof(parent), "osc.%u", bs);
            rr_audio_graph_add_port_link(graph, parent, mix_id, RR_AG_NORMAL, 1u << bp, channels);
         } else if (soundboard_port(key, &bs, &bp)) {
            char parent[32];
            g_snprintf(parent, sizeof(parent), "soundboard.%u", bs);
            rr_audio_graph_add_port_link(graph, parent, mix_id, RR_AG_NORMAL, 1u << bp, channels);
         } else if (g_str_has_prefix(key, "proc.lv2.")) {
            unsigned slot = 0;
            if (sscanf(key, "proc.lv2.%u", &slot) == 1) {
               char parent[64];
               g_snprintf(parent, sizeof(parent), "proc.lv2.%u", slot);
               rr_audio_graph_add_port_link(graph, parent, mix_id, RR_AG_NORMAL, g_str_has_suffix(key, ".R") ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT,
                                            channels);
            }
         } else if (g_str_has_prefix(key, "proc.utility.")) {
            unsigned slot = 0;
            if (sscanf(key, "proc.utility.%u", &slot) == 1) {
               char parent[64];
               g_snprintf(parent, sizeof(parent), "proc.utility.%u", slot);
               rr_audio_graph_add_port_link(graph, parent, mix_id, RR_AG_NORMAL, g_str_has_suffix(key, ".B") ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT,
                                            channels);
            }
         } else {
            rr_audio_graph_add_channel_link(graph, (const char *)key, mix_id, RR_AG_NORMAL, channels);
         }
      }
      g_free(mix_id);
   }
   /* Private call audio (IRC DCC and rrprotocol voice) can receive PCM only through this visible
    * graph edge. No microphone callback may feed them directly. */
   /* Private-call encoder is itself the terminal PCM consumer. An
    * intermediate AUDIO OUT -> transport sink claimed a second executable
    * stage where there is none. Preserve the externally saved input socket. */
   rr_audio_graph_add_node(graph, RR_AUDIO_MIC_CALL_CAPTURE, RR_AG_SINK);
   rr_audio_graph_set_pcm_rates(graph, RR_AUDIO_MIC_CALL_CAPTURE, 16000, 0);
   rr_audio_graph_set_health(graph, RR_AUDIO_MIC_CALL_CAPTURE, RR_AG_HEALTHY);
   rr_audio_graph_port_register_named(graph, RR_AUDIO_MIC_CALL_CAPTURE,
      RR_AUDIO_MIC_CALL_PCM_SOCKET, RR_SIGNAL_PCM, FALSE, 0, FALSE, "AUDIO IN");
   const char *call_source = g_atomic_pointer_get(&mic_call_capture_source);
   if (call_source && *call_source) {
      rr_audio_graph_port_register_named(graph, call_source,
         RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, 0, TRUE, "AUDIO");
      rr_audio_graph_port_connect(graph, call_source,
         RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_AUDIO_MIC_CALL_CAPTURE,
         RR_AUDIO_MIC_CALL_PCM_SOCKET, NULL);
   }
   /* Every PCM-producing SOURCE has an independent Boolean MUTE input.
    * chat.capture is the voice-channel control source and asserts TALKING
    * only while this client's room microphone is active. */
   rr_audio_graph_add_node(graph, RR_AUDIO_CHAT_PTT_SOURCE, RR_AG_SOURCE);
   rr_audio_graph_set_health(graph, RR_AUDIO_CHAT_PTT_SOURCE, RR_AG_HEALTHY);
   /* The room voice encoder is a terminal PCM input with independent
    * Boolean PTT and TALKING pins. No pretend PCM-through stage. */
   rr_audio_graph_add_node(graph, RR_AUDIO_CHAT_CONTROL_SOURCE, RR_AG_SINK);
   const int room_capture_mode = g_atomic_int_get(&chat_capture_input);
   rr_audio_graph_set_pcm_rates(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
      room_capture_mode == 2 ? 48000 : room_capture_mode == 1 ? 16000 : 0, 0);
   rr_audio_graph_set_health(graph, RR_AUDIO_CHAT_CONTROL_SOURCE, RR_AG_HEALTHY);
   rr_audio_graph_port_register_named(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
      RR_AUDIO_CHAT_PCM_SOCKET, RR_SIGNAL_PCM, FALSE, 0, FALSE, "AUDIO IN");
   rr_audio_graph_port_register_named(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
      RR_AUDIO_CHAT_PTT_SOCKET, RR_SIGNAL_BOOL, FALSE, 0, FALSE, "PTT");
   rr_audio_graph_port_register_named(graph, RR_AUDIO_CHAT_PTT_SOURCE,
      RR_AUDIO_CHAT_PTT_OUTPUT_SOCKET, RR_SIGNAL_BOOL, TRUE, 0, FALSE, "PTT");
   if (audio_chat_room_ptt_connected())
      rr_audio_graph_port_connect(graph, RR_AUDIO_CHAT_PTT_SOURCE,
         RR_AUDIO_CHAT_PTT_OUTPUT_SOCKET, RR_AUDIO_CHAT_CONTROL_SOURCE,
         RR_AUDIO_CHAT_PTT_SOCKET, NULL);
   rr_audio_graph_port_register_named(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
      RR_AUDIO_CHAT_TALKING_SOCKET, RR_SIGNAL_BOOL, TRUE, 0, TRUE, "TALKING");
   /* Only an operator-selected physical source can feed this processor.
    * No synthetic PCM edge is created merely by joining a room. */
   /* A physical capture SOURCE exposes its PCM output regardless of
    * whether a chat cable is connected, so GTK can create the wire. */
   /* The primary native-clock -> 16 kHz SRC is an actual two-port
    * processor, not a decorative link. Expose its typed sockets whether
    * its route is connected or not, so a detached patch can be rebuilt
    * from either end. The mono output is consumed by mic.lq (the TX
    * bus's 16 kHz source), never directly wired across rate domains. */
   const unsigned mic_width = audio_primary_mic_width();
   if (native_mic_configured) {
      /* Each physical channel has its own stable input and output socket.
       * Do not collapse the two jacks into one anonymous stereo port. */
      for (unsigned ch = 0; ch < mic_width; ch++) {
         const guint32 base = ch ? 0x6d10u : 0x6d00u;
         const char *input = mic_width == 1 ? "MONO IN" : ch ? "R IN" : "L IN";
         const char *output = mic_width == 1 ? "MONO OUT" : ch ? "R OUT" : "L OUT";
         rr_audio_graph_port_register_named(graph, "local.dsp0.mic.resample.lq",
            base + 1u, RR_SIGNAL_PCM, FALSE, audio_hq_capture_rate(), FALSE, input);
         rr_audio_graph_port_register_named(graph, "local.dsp0.mic.resample.lq",
            base + 2u, RR_SIGNAL_PCM, TRUE, 16000, TRUE, output);
         rr_audio_graph_port_register_named(graph, "local.dsp0.mic.lq",
            base + 3u, RR_SIGNAL_PCM, FALSE, 16000, FALSE, input);
      }
   }
   rr_audio_graph_port_register_named(graph, "local.dsp0.mic.lq",
      RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, 0, TRUE,
      mic_width == 2 ? "L OUT" : "MONO OUT");
   rr_audio_graph_port_register_named(graph, "local.dsp0.mic.hq",
      RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, 0, TRUE,
      mic_width == 2 ? "L OUT" : "MONO OUT");
   if (mic_width == 2) {
      rr_audio_graph_port_register_named(graph, "local.dsp0.mic.lq",
         0x6d24u, RR_SIGNAL_PCM, TRUE, 16000, TRUE, "R OUT");
      rr_audio_graph_port_register_named(graph, "local.dsp0.mic.hq",
         0x6d25u, RR_SIGNAL_PCM, TRUE, audio_hq_capture_rate(), TRUE, "R OUT");
   }
   const char *chat_input = g_atomic_pointer_get(&chat_capture_source);
   if (chat_input) {
      /* A typed PCM output must exist even if it isn't a primary mic. */
      rr_audio_graph_port_register_named(graph, chat_input,
         RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_SIGNAL_PCM, TRUE, 0, TRUE, "AUDIO");
      rr_audio_graph_port_connect(graph, chat_input,
         RR_AUDIO_CHAT_SOURCE_PCM_SOCKET, RR_AUDIO_CHAT_CONTROL_SOURCE,
         RR_AUDIO_CHAT_PCM_SOCKET, NULL);
   }
   /* Keep the configured room TX faces and cables when all media
    * attachments disappear. Publish after local producers exist. */
   rr_roomtx_publish_inactive_graph(graph);
   rr_audio_graph_snapshot_t *mute_inventory = g_new0(rr_audio_graph_snapshot_t, 1);
   audio_mute_node_count = 0;
   if (audio_mute_bindings) {
      g_hash_table_remove_all(audio_mute_bindings);
   }
   if (mute_inventory && rr_audio_graph_snapshot(graph, mute_inventory)) {
      for (unsigned i = 0; i < mute_inventory->node_count; i++) {
         const rr_ag_view_node_t *node = &mute_inventory->nodes[i];
         if (node->type != RR_AG_SOURCE ||
             !audio_mute_source_id_valid(node->id) ||
             g_str_has_prefix(node->id, "room.ptt.")) {
            continue; /* Boolean-only control nodes have no SOURCE/MUTE. */
         }
         if (!rr_audio_graph_port_register_named(graph, node->id,
                RR_AUDIO_SOURCE_MUTE_SOCKET, RR_SIGNAL_BOOL, FALSE, 0,
                FALSE, "MUTE"))
            continue;
         const unsigned index = audio_mute_node_count++;
         g_strlcpy(audio_mute_nodes[index], node->id, 64);
         audio_mute_last[index] = -1;
         char *key = audio_mute_key(node->id);
         char *controller = rrclient_database_setting_get(key);
         g_strlcpy(audio_mute_controllers[index], controller ? controller : "",
                   sizeof(audio_mute_controllers[index]));
         if (audio_chat_controller_matches(controller)) {
            rr_audio_graph_port_connect(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
               RR_AUDIO_CHAT_TALKING_SOCKET, node->id,
               RR_AUDIO_SOURCE_MUTE_SOCKET, NULL);
         } else if (controller && *controller) {
            rr_roomtx_control_graph_link(graph, controller, node->id,
                                         RR_AUDIO_SOURCE_MUTE_SOCKET);
         }
         g_free(controller);
         g_free(key);
      }
   }
   g_free(mute_inventory);
   /* Sinks are not SOURCE blocks: expose the primary physical speaker's
    * own Boolean MUTE pin without muting the shared upstream PCM bus. */
   rr_audio_graph_port_register_named(graph, "local.dsp0.speaker.hq",
      0x7210u, RR_SIGNAL_PCM, FALSE, audio_hq_output_rate(), FALSE, "L IN");
   rr_audio_graph_port_register_named(graph, "local.dsp0.speaker.hq",
      0x7211u, RR_SIGNAL_PCM, FALSE, audio_hq_output_rate(), FALSE, "R IN");
   rr_audio_graph_port_register_named(graph, "local.dsp0.speaker.hq",
      RR_AUDIO_SOURCE_MUTE_SOCKET, RR_SIGNAL_BOOL, FALSE, 0, FALSE, "MUTE");
   {
      char *key = audio_mute_key("local.dsp0.speaker.hq");
      char *controller = rrclient_database_setting_get(key);
      if (audio_chat_controller_matches(controller)) {
         rr_audio_graph_port_connect(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
            RR_AUDIO_CHAT_TALKING_SOCKET, "local.dsp0.speaker.hq",
            RR_AUDIO_SOURCE_MUTE_SOCKET, NULL);
      } else if (controller && *controller) {
         rr_roomtx_control_graph_link(graph, controller, "local.dsp0.speaker.hq",
                                      RR_AUDIO_SOURCE_MUTE_SOCKET);
      }
      g_free(controller);
      g_free(key);
   }
   /* Every secondary physical speaker has the same stable MUTE socket
    * and independent binding as dsp0. Rebuild even for idle/disconnected
    * devices, so the graph can be rewired before playback starts. */
   for (unsigned i = 0; i < extra_audio_count; i++) {
      const rr_client_audio_device_t *ep = &extra_audio[i];
      if (ep->capture) {
         continue;
      }
      const unsigned rate = ep->mixer_rate_hz ? ep->mixer_rate_hz :
                            audio_hq_output_rate();
      rr_audio_graph_port_register_named(graph, ep->id,
         0x7210u, RR_SIGNAL_PCM, FALSE, rate, FALSE, "L IN");
      rr_audio_graph_port_register_named(graph, ep->id,
         0x7211u, RR_SIGNAL_PCM, FALSE, rate, FALSE, "R IN");
      rr_audio_graph_port_register_named(graph, ep->id,
         RR_AUDIO_SOURCE_MUTE_SOCKET, RR_SIGNAL_BOOL, FALSE, 0, FALSE, "MUTE");
      char *key = audio_mute_key(ep->id);
      char *controller = rrclient_database_setting_get(key);
      if (audio_chat_controller_matches(controller)) {
         rr_audio_graph_port_connect(graph, RR_AUDIO_CHAT_CONTROL_SOURCE,
            RR_AUDIO_CHAT_TALKING_SOCKET, ep->id,
            RR_AUDIO_SOURCE_MUTE_SOCKET, NULL);
      } else if (controller && *controller) {
         rr_roomtx_control_graph_link(graph, controller, ep->id,
                                      RR_AUDIO_SOURCE_MUTE_SOCKET);
      }
      g_free(controller);
      g_free(key);
   }
   /* Restore the primary speaker's cached controller too, including when
    * the graph is reconstructed after an audio-device configuration change. */
   audio_source_mute_apply_one("local.dsp0.speaker.hq");
   audio_source_mute_apply_all();
   /* A passive PCM voltmeter is an ordinary explicit source-to-sink edge.
    * Add after all producers have been registered; never invent a source. */
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      G_LOCK(voltage_meter);
      rr_voltage_meter_t m = voltage_meters[i];
      G_UNLOCK(voltage_meter);
      if (m.active && m.pcm && m.source[0]) {
         char id[64];
         g_snprintf(id, sizeof(id), "meter.voltage.%u", i + 1);
         rr_audio_graph_add_port_link(graph, m.source, id, RR_AG_NORMAL,
            m.channel ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT);
      }
   }
   /* Resolve modem RX edges only after all producers are registered.
    * Numbered switch outlets and utility blocks are published after
    * the early modem inventory. Adding edges earlier loses the route. */
   for (size_t i = 0; i < modem_count; i++) {
      char rx_id[64];
      g_snprintf(rx_id, sizeof(rx_id), "modem%u.rx", modems[i].slot);
      if (modems[i].source[0]) {
         unsigned os = 0, op = 0;
         char parent[64];
         const char *source = modems[i].source;
         if (audio_osc_source_port(source, &os, &op)) {
            g_snprintf(parent, sizeof(parent), "osc.%u", os);
            source = parent;
         }
         unsigned bs = 0, bp = 0;
         bool board_source = soundboard_port(source, &bs, &bp);
         if (board_source) {
            g_snprintf(parent, sizeof(parent), "soundboard.%u", bs);
            source = parent;
         }
         unsigned playback_channel = RR_AG_CHANNEL_LEFT;
         if (!strcmp(source, RECORDING_PLAYBACK_L) || !strcmp(source, RECORDING_PLAYBACK_R)) {
            playback_channel = !strcmp(source, RECORDING_PLAYBACK_R) ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT;
            source = RECORDING_PLAYBACK_ID;
         }
         /* Publish the authored cable directly to the capture boundary.
          * The per-modem FIR runs inside that sink, not as an editable
          * synthetic node with its own placement or cable identity. */
         const unsigned source_pin = board_source ? (bp ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT)
                                     : (os && op) ? RR_AG_CHANNEL_RIGHT : playback_channel;
         rr_audio_graph_add_port_link(graph, source, rx_id, RR_AG_NORMAL,
                                      source_pin, RR_AG_CHANNEL_LEFT);
      }
   }
   audio_logic_gate_graph(graph);
   /* Snapshot the two real post-mixer pin gain stages. */
   rr_audio_graph_snapshot_t *snapshot = g_new0(rr_audio_graph_snapshot_t, 1);

   if (snapshot && rr_audio_graph_snapshot(graph, snapshot)) {
      for (guint i = 0; i < snapshot->node_count; ++i) {
         rr_ag_view_node_t *node = &snapshot->nodes[i];
         /* Collect actual engine statistics before specialized node metadata
          * branches can skip the common stream status path. */
         rr_audio_engine_t *telemetry_owner = audio_stream_engine(node->id);
         rr_audio_stream_status_t telemetry = {0};
         if (telemetry_owner && rr_audio_engine_stream_status(telemetry_owner, node->id, &telemetry)) {
            audio_graph_stream_telemetry(node, &telemetry);
         }
         if (!strcmp(node->id, "local.mix.rx.lq")) audio_graph_mixer_telemetry(node, rx_engine);
         else if (!strcmp(node->id, "local.mix.rx.hq")) audio_graph_mixer_telemetry(node, hq_engine);
         else if (!strcmp(node->id, "local.mix.tx.lq")) audio_graph_mixer_telemetry(node, tx_engine);
         else if (!strcmp(node->id, "local.mix.tx.hq")) audio_graph_mixer_telemetry(node, tx_hq_engine);
         else if (!strcmp(node->id, "local.chat.mix")) audio_graph_mixer_telemetry(node, chat_engine);
         else if (rr_client_is_speaker_mixer(node->id)) {
            for (unsigned j = 0; j < extra_audio_count; j++) {
               char *id = audio_device_mixer_id(&extra_audio[j]);
               bool match = id && !strcmp(id, node->id);
               g_free(id);
               if (match) {
                  audio_graph_mixer_telemetry(node, extra_audio[j].mixer);
                  break;
               }
            }
         }
         if (g_str_has_prefix(node->id, "room.ptt.") &&
             g_str_has_suffix(node->id, ".active")) {
            /* PTT ACTIVE is read-only and server-confirmed. The operator
             * changes its preference-managed MONITOR MUTE wire in Settings,
             * not by overriding a physical transmitter control signal. */
            node->read_only = TRUE;
            char uuid[37] = {0};
            const char *start = node->id + strlen("room.ptt.");
            const size_t length = strlen(start);
            if (length >= 43u) {
               memcpy(uuid, start, 36u);
            }
            bool active = false;
            for (rx_route_t *route = rx_routes; route; route = route->next) {
               if (uuid[0] && !strcmp(route->uuid, uuid) &&
                   g_atomic_int_get(&route->monitor_ptt_active)) {
                  active = true;
                  break;
               }
            }
            g_snprintf(node->rig, sizeof(node->rig),
               "This client's server-confirmed PTT ACTIVE: %s. "
               "Preference-managed wire to this rig's MONITOR MUTE; "
               "decoder/recorder PCM unaffected.",
               active ? "HIGH" : "LOW");
            continue;
         }
         /* The HQ TX bus must publish its actual native clock. A generic
          * 16 kHz fallback makes the editor reject its 48 kHz room TX
          * transport socket despite a live matching mixer worker. */
         if (!strcmp(node->id, "local.mix.tx.hq")) {
            node->rate_hz = tx_hq_rate;
            node->downstream_rate_hz = tx_hq_rate;
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
         }
         if (g_str_has_prefix(node->id,"gate.") && rr_logic_find(node->id)) {
            rr_pcm_stream_format_t fmt={0};
            rr_audio_engine_t *owner=audio_stream_engine(node->id);
            const gboolean ready=owner &&
               rr_audio_engine_stream_format(owner,node->id,&fmt) &&
               (fmt.sample_rate_hz==16000 || fmt.sample_rate_hz==44100 ||
                fmt.sample_rate_hz==48000);
            node->pcm_output=ready;
            node->rate_hz=ready ? fmt.sample_rate_hz : 0;
            node->downstream_rate_hz=node->rate_hz;
            node->channels=ready ? fmt.channels : 1;
            node->sample_format=RR_PCM_S16LE;
            node->read_only=FALSE;
            continue;
         }
         node->pcm_output = !strcmp(node->id,"local.dsp0.mic.lq") ||
                            !strcmp(node->id,"local.dsp0.mic.hq") ||
                            (node->type == RR_AG_PROCESSOR &&
                             g_str_has_prefix(node->id,"local.dsp") &&
                             g_str_has_suffix(node->id, ".mic.lq")) ||
                            !strcmp(node->id,"local.dsp0.mic.resample.lq") ||
                            !strcmp(node->id,"local.mix.rx.hq") || !strcmp(node->id,"local.mix.rx.lq") ||
                            !strcmp(node->id,"local.mix.tx.lq") ||
                            !strcmp(node->id,"local.mix.tx.hq") ||
                            !strcmp(node->id,"local.chat.mix") ||
                             !strcmp(node->id,DECODER_RX_ID) ||
                             !strcmp(node->id,UI_SOUNDS_ID) ||
                             !strcmp(node->id,UI_SOUNDS_HQ_ID) ||
                            (node->type == RR_AG_PROCESSOR && g_str_has_prefix(node->id, "proc.utility.") &&
                             audio_stream_engine(node->id) != NULL) ||
                            (node->type == RR_AG_SOURCE && !g_str_has_prefix(node->id, "osc.") && !g_str_has_prefix(node->id, "control.") &&
                             strcmp(node->id, UI_SOUNDS_ID) &&
                             (audio_stream_engine(node->id) != NULL || g_str_has_prefix(node->id, "rig.") ||
                              g_str_has_prefix(node->id, "local.src.")));

         /* Runtime PCM readiness belongs to the actual RustyAxe worker,
          * not the inventory or the graph configuration. Publish it in the
          * shared audio graph so both the patchbay and rackbay can color
          * inactive physical blocks consistently. No probing on GTK draw. */
         if (!strcmp(node->id, "local.dsp0.mic.lq") || !strcmp(node->id, "local.dsp0.mic.hq")) {
            const rr_audio_host_endpoint_t *ep = !strcmp(node->id, "local.dsp0.mic.hq") && primary_native_hq
                                                ? primary_native_hq : primary_capture_device.native_endpoint;
            if (ep) {
               rr_audio_host_capture_stats_t capture = {0};
               const bool received = rr_audio_host_endpoint_capture_stats(
                  (rr_audio_host_endpoint_t *)ep, &capture) && capture.received_since_open;
               node->health = rr_audio_host_endpoint_failed(ep) ? RR_AG_FAILED :
                  rr_audio_host_endpoint_ready(ep) && received ? RR_AG_HEALTHY : RR_AG_STARTING;
            }
            if (primary_capture_device.capture_failed) {
               node->health = RR_AG_FAILED;
            }
            /* No native endpoint: preserve the fwdsp/legacy graph state. */
         } else if (!strcmp(node->id, "local.dsp0.speaker.hq") && primary_playback_device.native_endpoint) {
            node->health = rr_audio_host_endpoint_ready(primary_playback_device.native_endpoint) ? RR_AG_HEALTHY : rr_audio_host_endpoint_failed(primary_playback_device.native_endpoint) ? RR_AG_FAILED : RR_AG_STARTING;
         } else {
            for (unsigned e = 0; e < extra_audio_count; ++e) {
               rr_client_audio_device_t *ep = &extra_audio[e];
               char hq_id[128];
               audio_extra_hq_name(ep->id, hq_id, sizeof(hq_id));
               if (strcmp(node->id, ep->id) && strcmp(node->id, hq_id)) continue;
               /* One endpoint owns both the native HQ and converted 16k pins. */
               const rr_audio_host_endpoint_t *device = ep->native_endpoint;
               node->health = device ? (rr_audio_host_endpoint_ready(device) ? RR_AG_HEALTHY : rr_audio_host_endpoint_failed(device) ? RR_AG_FAILED : RR_AG_STARTING)
                                     : ep->capture_failed ? RR_AG_FAILED :
                                       ep->started ? RR_AG_HEALTHY : RR_AG_STOPPED;
               break;
            }
         }

         if (g_str_has_prefix(node->id, "osc.")) {
            node->pcm_output = TRUE;
         }
         if (g_str_has_prefix(node->id, "auto.resample.utility")) {
            node->read_only = TRUE;
            node->resampling = TRUE;
            node->channels = 1;
            node->sample_format = RR_PCM_S16LE;
            g_snprintf(node->rig, sizeof(node->rig),
                       "Runtime inline FX resampler: %u -> %u Hz",
                       node->rate_hz, node->downstream_rate_hz);
            continue;
         }
         if (g_str_has_prefix(node->id, "proc.lv2.")) {
            unsigned slot = 0;

            if (sscanf(node->id, "proc.lv2.%u", &slot) == 1 && slot && slot <= RR_AUDIO_EFFECT_MAX) {
               rr_lv2_effect_t *fx = &lv2_effects[slot - 1];
               g_snprintf(node->rig, sizeof(node->rig), "LV2: %.78s", fx->factory);
               node->rate_hz = node->downstream_rate_hz = fx->rate_hz;
               node->channels = fx->channels;
               node->sample_format = RR_PCM_S16LE;
               node->read_only = TRUE;
               node->pcm_output = TRUE;
            }
            continue;
         }

         if (g_str_has_prefix(node->id, "proc.utility.")) {
            unsigned bank = 0, output = 0;
            char trailing = 0;
            if (sscanf(node->id, "proc.utility.%u.N%u%c", &bank, &output,
                       &trailing) == 2 &&
                output >= 1 && output <= RR_AUDIO_SWITCH_OUTPUT_MAX) {
               rr_audio_utility_info_t state;
               if (rr_audio_utility_get(bank, &state) && state.kind == 'Z') {
                  g_snprintf(node->rig, sizeof(node->rig),
                             "Audio Switch %u · OUT %u", bank, output);
                  /* AUTO AF is a native-clock passive sink. The utility's
                * 16k startup placeholder must not become a graph rate. */
               node->rate_hz=state.kind==RR_UTILITY_AF_VIEW && state.rate_auto ?
                  0u : state.rate_hz;
               node->downstream_rate_hz=node->rate_hz;
                  node->channels = 1;
                  node->sample_format = RR_PCM_S16LE;
                  node->pcm_output = TRUE;
                  node->read_only = FALSE;
               }
               continue;
            }
            unsigned slot = 0;
            char extra = 0;
            rr_audio_utility_info_t state;
            if (sscanf(node->id, "proc.utility.%u%c", &slot, &extra) == 1 && rr_audio_utility_get(slot, &state)) {
               rr_audio_mixer_observation_t mix = {0};
               if (rr_audio_utility_mixer_observation(slot, &mix)) {
                  /* The actual graph output count is already recorded at
                   * PCM publication. Mixer-produced frames can be discarded
                   * by the utility handoff; do not substitute that count. */
                  node->pcm_input_frames_known = TRUE;
                  node->pcm_input_frames = mix.input_frames;
                  node->pcm_telemetry_valid = mix.queue_known;
                  node->queue_range_valid = mix.queue_range_valid;
                  node->queued_ms = mix.rate_hz ? (guint32)(mix.queued_frames * 1000ull / mix.rate_hz) : 0;
                  node->queue_min_ms = mix.rate_hz ? (guint32)(mix.queue_min_frames * 1000ull / mix.rate_hz) : 0;
                  node->queue_max_ms = mix.rate_hz ? (guint32)(mix.queue_max_frames * 1000ull / mix.rate_hz) : 0;
                  node->dropped_frames = mix.dropped_frames;
                  node->starvation_events = mix.starvation_events;
               }
               const char *name = rr_audio_utility_testgen(state.kind) ?
                                  rr_testgen_kind_label(rr_audio_utility_testgen_kind(state.kind))
                                  : state.kind == RR_UTILITY_AF_VIEW ? "AF Waterfall"
                                  : state.kind == RR_UTILITY_RECORDER ? "Recorder"
                                  : state.kind == RR_UTILITY_VFO_VIEW ? "VFO"
                                  : state.kind == RR_UTILITY_RF_VIEW ? "RF Waterfall"
                                  : state.kind == 'G'   ? "Noise Gate"
                                  : state.kind == 'S' ? "Squelch + CNG"
                                  : state.kind == 'L' ? "Limiter"
                                  : state.kind == 'l' ? "Low-pass Filter"
                                  : state.kind == 'b' ? "Band-pass Filter"
                                  : state.kind == 'h' ? "High-pass Filter"
                                  : state.kind == 'Y' ? "Tone Detector"
                                  : state.kind == 'V' ? "Speech Detector"
                                  : state.kind == 'N' ? "CNG"
                                  : state.kind == 'C' ? "CNG (inline)"
                                  : state.kind == 'D' ? "A/B Out"
                                  : state.kind == 'M' ? "Mono Mixer"
                                  : state.kind == 'T' ? "Stereo Mixer"
                                  : state.kind == 'F' ? "Beep Buster"
                                  : state.kind == 'R' ? "Resampler"
                                  : state.kind == 'E' ? "Stereo Listener"
                                  : state.kind == 'P' ? "Multi-input Selector"
                                  : state.kind == 'J' ? "Input Switch · 8→1"
                                  : state.kind == 'Z' ? "Output Switch · 1→8"
                                                      : "Switch, A/B, Audio";
               g_strlcpy(node->rig, name, sizeof(node->rig));
               node->rate_hz = node->downstream_rate_hz = state.rate_hz;
               node->channels = state.kind == 'T' || state.kind == 'D' ? 2 : 1;
               node->sample_format = RR_PCM_S16LE;
               node->read_only = FALSE;
               node->pcm_output = !rr_audio_utility_radio_view(state.kind) &&
                                  state.kind != RR_UTILITY_RECORDER &&
                                  state.kind != 'Z';
               if (state.kind == RR_UTILITY_RECORDER) {
                  rr_recording_status st;
                  rr_recordings_channel_status(state.recorder_channel, &st);
                  node->downstream_rate_hz = 0;
                  node->rate_hz = st.rate;
                  node->channels = 1;
                  g_snprintf(node->rig, sizeof(node->rig), "Recorder CH %02u", state.recorder_channel);
               }
               if (rr_audio_utility_radio_view(state.kind)) {
                  node->downstream_rate_hz = 0;
                  if (state.kind != RR_UTILITY_AF_VIEW) node->rate_hz = node->channels = 0;
               }
               if (state.kind == 'S' && state.control[0]) {
                  /* A wire alone doesn't establish a live COS signal.
                   * Display the actual core value alongside the binding. */
                  double cos = 0.;
                  bool valid = audio_numeric_source_value(state.control, &cos) && isfinite(cos);
                  g_snprintf(node->rig, sizeof(node->rig), "Squelch + CNG\nCOS: %s", !valid ? "NO SIGNAL" : cos >= .5 ? "HIGH" : "LOW");
                  node->signal_valid = valid;
                  node->signal_level = valid ? CLAMP(cos, 0., 1.) : 0.;
               }
               if (state.kind == 'F') {
                  g_snprintf(node->rig, sizeof(node->rig), "Beep Buster\n%.0f dB · %s",
                             state.notch_effective_db, state.notch_bypassed ? "BYPASS" : state.notch_count ? "TRACKING" : "IDLE");
               }
               if (rr_audio_utility_filter(state.kind)) {
                  g_strlcpy(node->rig,
                     state.kind == 'l' ? "Low-pass Filter" : state.kind == 'b' ? "Band-pass Filter" : "High-pass Filter",
                     sizeof(node->rig));
               }
               if (state.kind == 'Y') {
                  g_snprintf(node->rig, sizeof(node->rig), "Tone Detector\n%.0f ± %.0f Hz\n%s",
                             state.tone_hz, state.tone_tolerance_hz,
                             !state.tone_valid ? "NO SIGNAL" : state.tone_detected ? "DETECTED" : "IDLE");
                  node->signal_valid = state.tone_valid;
                  node->signal_level = state.tone_detected ? 1.f : 0.f;
               }
               if (state.kind == 'V') {
                  /* Show a meaningful qualitative state on the block.
                   * The raw heuristic score is not calibrated probability. */
                  g_snprintf(node->rig, sizeof(node->rig), "Speech Detector\n%s%s\n%.0f%%", rr_speech_level_name(rr_speech_level(state.score)),
                             state.speech_detected ? " [ON]" : "", CLAMP(state.score, 0.f, 1.f) * 100.f);
                  node->signal_valid = TRUE;
                  node->signal_level = CLAMP(state.score, 0.f, 1.f);
               }
            }
            continue;
         }
         if (g_str_has_prefix(node->id, "soundboard.")) {
            unsigned slot = 0;
            if (sscanf(node->id, "soundboard.%u", &slot) == 1) {
               rr_soundboard_info_t board;
               if (rr_soundboard_get(slot, &board)) {
                  /* Shown in modem RX source choosers as well as Routing:
                   * identify the actual audio source, not its UI styling. */
                  g_snprintf(node->rig, sizeof(node->rig), "Soundboard %u (%ux%u pads, selected %u)", slot, board.columns, board.rows, board.selected);
                  node->pcm_output = TRUE;
                  node->channels = 2;
                  node->rate_hz = 16000;
                  node->sample_format = RR_PCM_S16LE;
               }
            }
            continue;
         }

         if (!strcmp(node->id, "local.transport.tx.hq")) {
            node->rate_hz = tx_hq_rate;
            node->downstream_rate_hz = 16000;
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
            node->read_only = TRUE;
            node->resampling = TRUE;
            g_strlcpy(node->rig, "HQ TX -> final 16k codec SRC", sizeof(node->rig));
            continue;
         }
         if (!strcmp(node->id, "local.transport.tx.lq")) {
            node->rate_hz = node->downstream_rate_hz = 16000;
            node->channels = 1;
            node->sample_format = RR_PCM_S16LE;
            node->read_only = TRUE;
            g_strlcpy(node->rig, "TX codec / media transport", sizeof(node->rig));
            continue;
         }

         if (g_str_has_prefix(node->id, "rig.") && g_str_has_suffix(node->id, ".tx")) {
            for (size_t k = 0; k < count; k++) {
               char id[64];
               g_snprintf(id, sizeof(id), "rig.%08x.tx", g_str_hash(streams[k].id));
               if (strcmp(node->id, id)) continue;
               g_snprintf(node->rig, sizeof(node->rig), "%s TX", streams[k].room);
               node->rate_hz = 16000;
               node->channels = 1;
               node->sample_format = RR_PCM_S16LE;
               node->read_only = TRUE;
               break;
            }

            continue;
         }

         if (g_str_has_prefix(node->id, "modem")) {
            unsigned slot = 0;
            char direction[8] = {0};

            if (sscanf(node->id, "modem%u.%7s", &slot, direction) == 2) {
               for (size_t m = 0; m < modem_count; m++) {
                  if (modems[m].slot != slot) {
                     continue;
                  }
                  gboolean tx = !strcmp(direction, "tx");
                  /* Keep modemN.rx/tx as immutable graph identities.
                   * The human-facing suffix counts instances of this
                   * engine, not slots occupied by unrelated modems. */
                  unsigned instance = 1;
                  for (size_t other = 0; other < modem_count; other++) {
                     if (modems[other].slot < slot &&
                         !strcmp(modems[other].engine, modems[m].engine))
                        instance++;
                  }
                  g_snprintf(node->rig, sizeof(node->rig), "%s-%u %s",
                             modems[m].engine, instance, tx ? "TX / PTT" : "RX");
                  const unsigned worker_rate = modems[m].input_rate_hz ? modems[m].input_rate_hz : 16000;
                  const unsigned capture_rate = tx ? 0 :
                     audio_modem_capture_source_rate(modems[m].source);
                  node->rate_hz = capture_rate ? capture_rate : worker_rate;
                  node->resampling = !tx && worker_rate == 16000 &&
                     (capture_rate == 44100 || capture_rate == 48000);
                  node->downstream_rate_hz = node->resampling ? worker_rate : 0;
                  node->channels = 1;
                  node->sample_format = RR_PCM_S16LE;
                  node->read_only = TRUE;
                  /* The RX face also owns the modem's TX sockets visually.
                   * Publish the exact worker-delivery counters even at zero. */
                  node->pcm_direct = TRUE;
                  node->pcm_telemetry_valid = TRUE;
                  node->pcm_input_frames_known = !tx;
                  node->pcm_input_frames = modems[m].pcm_rx_frames;
                  node->pcm_output_frames_known = tx || modems[m].tx_enabled;
                  node->pcm_output_frames = modems[m].pcm_tx_frames;
                  node->dropped_frames = tx ? modems[m].pcm_tx_dropped :
                     modems[m].pcm_rx_dropped + modems[m].pcm_tx_dropped;
                  node->pcm_waiting = !tx && !modems[m].tx_running &&
                     (!modems[m].pcm_last_rx_us ||
                      g_get_monotonic_time() - modems[m].pcm_last_rx_us >= 2 * G_USEC_PER_SEC);
                  break;
               }
            }
            continue;
         }
         /* Advertise the real core bus and only the requested hardware boundary rate, never an invented negotiated device rate. */
         const guint32 mix_rate = rr_audio_engine_sample_rate(rx_engine);

         if (node->type == RR_AG_PROCESSOR && !strcmp(node->id, "local.resample.rx.hq")) {
            node->read_only = true;
            node->rate_hz = 16000;
            node->downstream_rate_hz = rr_audio_engine_sample_rate(hq_engine);
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
            rr_audio_stream_status_t bridge = {0};

            if (rr_audio_engine_stream_status(hq_engine, HQ_BUS_LEGACY_ID, &bridge)) {
               node->resampling = bridge.resampling;
               node->queued_ms = (guint32)(bridge.queued_frames * 1000u / bridge.mixer_rate_hz);
               node->pcm_telemetry_valid = bridge.mixer_rate_hz != 0;
               node->queue_range_valid = bridge.queue_range_valid && bridge.mixer_rate_hz != 0;
               if (node->queue_range_valid) {
                  node->queue_min_ms = (guint32)(bridge.queue_min_frames * 1000u / bridge.mixer_rate_hz);
                  node->queue_max_ms = (guint32)(bridge.queue_max_frames * 1000u / bridge.mixer_rate_hz);
               }
               node->dropped_frames = bridge.dropped_frames;
               node->starvation_events = bridge.starvation_events;
            }

            for (unsigned ch = 0; ch < 2; ch++) {
               node->input_gain_db[ch] = rr_audio_engine_input_gain_get(hq_engine, HQ_BUS_LEGACY_ID, ch);
            }

            continue;
         }

         if (node->type == RR_AG_MIXER) {
            node->rate_hz = !strcmp(node->id, "local.mix.tx.lq")   ? rr_audio_engine_sample_rate(tx_engine)
                            : !strcmp(node->id, "local.mix.tx.hq") ? tx_hq_rate
                            : !strcmp(node->id, "local.mix.rx.hq") ? rr_audio_engine_sample_rate(hq_engine)
                                                          : mix_rate;
            /* Preserve the same native rate for both sides of the HQ TX
             * mixer. The generic mixer clock is often 16 kHz and used to
             * overwrite this node after its correct initial assignment. */
            if (!strcmp(node->id, "local.mix.tx.hq")) {
               node->downstream_rate_hz = tx_hq_rate;
               node->rate_requested = FALSE;
               node->resampling = FALSE;
            }
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
            /* The upstream converter has its own node and counters. Do not imply that the HQ mix bus itself resamples audio. */
            node->read_only = FALSE; /* HQ output is a patch source for speaker destinations. */
         } else if (node->type == RR_AG_SINK) {
            if (!strcmp(node->id, "local.dsp0.speaker.hq")) {
               if (pulse_stream_sink_index >= 0) {
                  g_snprintf(node->rig, sizeof(node->rig),
                     "Pulse/PipeWire stream output: %s",
                     pulse_stream_sink_name[0] ? pulse_stream_sink_name :
                     "resolving sink name...");
               } else {
                  g_strlcpy(node->rig,
                     speaker_wired ? "Pulse default speaker (destination not yet available)" :
                     "Pulse default speaker (not connected)",
                     sizeof(node->rig));
               }
            }
            for (unsigned device_slot = 0; device_slot < extra_audio_count; device_slot++) {
               const rr_client_audio_device_t *ep = &extra_audio[device_slot];
               if (!ep->capture && !strcmp(ep->id, node->id)) {
                  g_snprintf(node->rig, sizeof(node->rig), "Speaker: %.77s", ep->device);
                  node->read_only = FALSE;
                  break;
               }
            }
            node->rate_hz = rr_audio_engine_sample_rate(hq_engine);
            node->downstream_rate_hz = audio_device_rate_request(false);
            node->rate_requested = node->downstream_rate_hz != 0;
            node->resampling = node->rate_requested && node->downstream_rate_hz != rr_audio_engine_sample_rate(hq_engine);
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
         }

         if (rr_client_is_speaker_mixer(node->id)) {
            for (unsigned i = 0; i < extra_audio_count; i++) {
               rr_client_audio_device_t *ep = &extra_audio[i];
               char *mixer = audio_device_mixer_id(ep);
               bool matched = mixer && !strcmp(node->id, mixer);
               g_free(mixer);
               if (matched) {
                  g_snprintf(node->rig, sizeof(node->rig), "Independent speaker mixer: %.70s", ep->device);
                  node->rate_hz = audio_device_mixer_rate(ep);
                  node->channels = 2;
                  node->sample_format = RR_PCM_S16LE;
                  node->read_only = FALSE;
                  break;
               }
            }
         }
         if (node->type == RR_AG_MIXER || node->type == RR_AG_SINK) {
            rr_audio_engine_t *owner = !strcmp(node->id, "local.mix.tx.lq") ? tx_engine
                                       : !strcmp(node->id, "local.mix.tx.hq") ? tx_hq_engine
                                       : node->type == RR_AG_MIXER && !strcmp(node->id, "local.mix.rx.lq") ? rx_engine
                                       : hq_engine;
            if (rr_client_is_speaker_mixer(node->id)) {
               for (unsigned j = 0; j < extra_audio_count; j++) {
                  rr_client_audio_device_t *ep = &extra_audio[j];
                  char *id = audio_device_mixer_id(ep);
                  bool matched = id && !strcmp(id, node->id);
                  g_free(id);
                  if (matched && ep->mixer) {
                     owner = ep->mixer;
                     break;
                  }
               }
            }
            if (node->type == RR_AG_SINK &&
                strcmp(node->id, "local.dsp0.speaker.hq")) {
               for (unsigned j = 0; j < extra_audio_count; j++)
                  if (!extra_audio[j].capture &&
                      !strcmp(extra_audio[j].id, node->id) &&
                      extra_audio[j].mixer) {
                     owner = extra_audio[j].mixer;
                     break;
                  }
            }
            for (unsigned ch = 0; ch < 2; ch++) {
               if (!strcmp(node->id, "local.dsp0.speaker.hq")) {
                  g_mutex_lock(&rx_sink_lock);
                  node->port_gain_db[ch] = hq_primary_gain_db[ch];
                  g_mutex_unlock(&rx_sink_lock);
               } else
                  node->port_gain_db[ch] =
                     rr_audio_engine_port_gain_get(owner,
                           node->type == RR_AG_SINK, ch);
            }

            continue;
         }

         if (node->type != RR_AG_SOURCE) {
            continue;
         }

         if (g_str_has_prefix(node->id, "control.")) {
            node->channels = 1; /* one numeric output, not PCM */
            node->sample_format = 0;
            node->read_only = FALSE;
            rr_osc_numeric_t *source = audio_osc_numeric_slot(node->id, FALSE);
            if (source && source->valid && isfinite(source->value)) {
               char number[G_ASCII_DTOSTR_BUF_SIZE];
               g_ascii_formatd(number, sizeof(number), "%.9g", source->value);
               g_snprintf(node->rig, sizeof(node->rig), "Numeric control: %s", number);
            } else {
               g_strlcpy(node->rig, "Numeric control: Awaiting value", sizeof(node->rig));
            }
            continue;
         }
         if (g_str_has_prefix(node->id, "osc.")) {
            unsigned slot = 0;
            if (sscanf(node->id, "osc.%u", &slot) == 1 && slot >= 1 && slot <= RR_AUDIO_OSC_MAX) {
               const rr_audio_osc_config_t *cfg = &oscillator_configs[slot - 1];
               /* Unconnected source: actual PCM rate is chosen by the consumer,
                * not the oscillator bank's internal/default clock. */
               node->rate_hz = 0;
               node->downstream_rate_hz = 0;
               node->channels = 2;
               node->sample_format = RR_PCM_S16LE;
               node->read_only = FALSE; /* Output pins connect via the graph; settings use the oscillator dialog. */
               g_snprintf(node->rig, sizeof(node->rig), "Native I/Q oscillator %u: %.1f Hz, %.1f dB (16/44.1/48k)", slot, cfg->frequency_hz, cfg->level_db);
            }
            continue;
         }

         for (unsigned device_slot = 0; device_slot < extra_audio_count; device_slot++) {
            const rr_client_audio_device_t *ep = &extra_audio[device_slot];
            if (ep->capture) {
               char hq[64];
               audio_extra_hq_name(ep->id, hq, sizeof(hq));
               if (!strcmp(node->id, hq)) {
                  node->read_only = TRUE;
                  node->rate_hz = audio_hq_capture_rate();
                  node->downstream_rate_hz = node->rate_hz;
                  node->channels = 1;
                  node->sample_format = RR_PCM_S16LE;
                  g_snprintf(node->rig, sizeof(node->rig), "Native RX soundcard: %.65s", ep->device);
                  break;
               }
            }
            if (ep->capture && !strcmp(node->id, ep->id)) {
               node->read_only = FALSE;
               node->rate_hz = audio_device_rate_request(true);
               node->downstream_rate_hz = 16000;
               node->channels = 1;
               node->sample_format = RR_PCM_S16LE;
               g_snprintf(node->rig, sizeof(node->rig), "Microphone: %.76s", ep->device);
               break;
            }
         }
         if (!strcmp(node->id, "local.dsp0.mic.resample.lq")) {
            /* The SRC's explicit input/output descriptors are MONO. Match
             * the observed channel count to them so drag hit-testing uses
             * the actual mono output, not synthetic left/right sockets. */
            node->channels = audio_primary_mic_width();
            node->sample_format = RR_PCM_S16LE;
            node->pcm_output = TRUE;
            node->read_only = TRUE;
            node->resampling = TRUE;
            node->rate_hz = audio_hq_capture_rate();
            node->downstream_rate_hz = 16000;
            g_strlcpy(node->rig, "Primary mic SRC: native rate -> 16 kHz mono",
                      sizeof(node->rig));
            continue;
         }
         if (!strcmp(node->id, "local.dsp0.mic.hq")) {
            /* Capture controls stay hardware-owned; the PCM output route
             * is writable and still requires a real native-clock sink. */
            node->read_only = FALSE;
            node->pcm_output = TRUE;
            node->rate_hz = audio_hq_capture_rate();
            node->downstream_rate_hz = node->rate_hz;
            node->channels = audio_primary_mic_width();
            node->sample_format = RR_PCM_S16LE;
            g_snprintf(node->rig, sizeof(node->rig),
               "Pulse microphone input: %s (%u Hz)",
               pulse_stream_source_name[0] ? pulse_stream_source_name :
               pulse_stream_source_index >= 0 ? "resolving source..." :
               "system default (idle)", node->rate_hz);
            continue;
         }
         if (g_str_has_prefix(node->id, "local.src.") && strcmp(node->id, "local.dsp0.mic.lq")) {
            continue;
         }

         if (!strcmp(node->id, "local.dsp0.mic.lq")) {
            node->read_only = TRUE;
            node->rate_hz = audio_device_rate_request(true);
            node->downstream_rate_hz = 16000;
            node->rate_requested = node->rate_hz != 0;
            node->resampling = node->rate_requested && node->rate_hz != 16000;
            node->channels = audio_primary_mic_width();
            node->sample_format = RR_PCM_S16LE;
            const char *rate = cfg_get("audio.capture-rate");
            g_snprintf(node->rig, sizeof(node->rig), "Pulse microphone 16 kHz: %.48s (%s capture)",
                       pulse_stream_source_name[0] ? pulse_stream_source_name :
                       "system default (idle)",
                       !rate || !strcmp(rate, "auto") ? "48 kHz"
                       : !strcmp(rate, "44100")       ? "44.1 kHz"
                       : !strcmp(rate, "48000")       ? "48 kHz"
                                                      : "device default");
            continue;
         }

         if (voice_room_mixers && g_str_has_prefix(node->id, "room.audio.v")) {
            GHashTableIter voice_iter;
            gpointer voice_value;
            g_hash_table_iter_init(&voice_iter, voice_room_mixers);
            while (g_hash_table_iter_next(&voice_iter, NULL, &voice_value)) {
               rr_voice_room_mix_t *room = voice_value;
               if (strcmp(node->id, room->id) && strcmp(node->id, room->tx_id)) continue;
               g_strlcpy(node->stream_room, room->room, sizeof(node->stream_room));
               g_snprintf(node->rig, sizeof(node->rig), "Voice room %s %s",
                          room->room, node->type == RR_AG_SINK ? "TX" : "RX");
               node->pcm_output = node->type == RR_AG_SOURCE;
               node->read_only = FALSE;
               node->rate_hz = node->type == RR_AG_SOURCE ? 48000 :
                   audio_chat_capture_mode(room->tx_source) == 2 ? 48000 : 16000;
               node->downstream_rate_hz = node->type == RR_AG_SOURCE ? 48000 : 0;
               node->channels = node->type == RR_AG_SOURCE ? 2 : 1;
               node->sample_format = RR_PCM_S16LE;
               break;
            }
         }
         /* Per-room TX processors are independent of remote rigN backend
          * blocks. Attach the owner room identity for display and playback
          * history; keep the media UUID in the actual graph node key. */
         if (g_str_has_prefix(node->id, "room.audio.") &&
             (g_str_has_suffix(node->id, ".transport.lq") ||
              g_str_has_suffix(node->id, ".transport.hq"))) {
            rr_roomtx_graph_metadata(node);
            for (size_t k = 0; k < count; k++) {
               char prefix[64];
               g_snprintf(prefix, sizeof(prefix), "room.audio.%s.transport.",
                          streams[k].uuid);
               if (!g_str_has_prefix(node->id, prefix)) continue;
               audio_graph_rig_label(&streams[k], node->rig, sizeof(node->rig));
               audio_graph_source_metadata(node, &streams[k]);
               node->read_only = FALSE;
               /* The room TX processor is strictly a PCM consumer.
                * Its encoded network output is not another patchbay audio
                * socket: advertising pcm_output created a phantom MONO OUT
                * that could never deliver PCM. PTT is a separate BOOL IN. */
               node->pcm_output = FALSE;
               node->channels = 2;
               const bool hq = g_str_has_suffix(node->id, ".hq");
               node->rate_hz = hq ? audio_tx_hq_rate_hz() : 16000;
               /* A yellow SRC warning is meaningful only for an actually
                * wired HQ path with a negotiated codec at a different rate.
                * Never label every room encoder as a 16 kHz converter. */
               const unsigned codec_rate = rr_roomtx_codec_pcm_rate(streams[k].uuid);
               const bool converting = hq && rr_roomtx_hq_wired(streams[k].uuid) &&
                  codec_rate && codec_rate != node->rate_hz;
               node->downstream_rate_hz = converting ? codec_rate : 0;
               node->resampling = converting;
               node->sample_format = RR_PCM_S16LE;
               break;
            }
            continue;
         }
         if (g_str_has_prefix(node->id, "room.audio.")) {
            for (size_t k = 0; k < count; k++) {
               char stable[64];
               audio_room_transport_id(streams[k].uuid,
                  node->type == RR_AG_SINK, stable);
               if (strcmp(node->id, stable)) continue;
               /* Read capabilities from the selected live decoder, not
                * the presentation-only stable identity. */
               if (node->type == RR_AG_SOURCE) {
                  rr_audio_engine_t *engine = audio_stream_engine(streams[k].id);
                  rr_audio_stream_status_t status = {0};
                  if (engine && rr_audio_engine_stream_status(engine, streams[k].id, &status)) {
                     audio_graph_stream_telemetry(node, &status);
                     if (!node->pcm_output_frames_known) {
                        rr_audio_graph_pcm_account_snapshot(node, streams[k].id);
                     }
                     node->rate_hz = status.source.sample_rate_hz;
                     node->downstream_rate_hz = status.mixer_rate_hz;
                     node->channels = status.source.channels;
                     node->sample_format = status.source.format;
                  }
               } else {
                  /* A room's RX codec/clock says nothing about its TX input.
                   * The input is the explicit local transport encoder path,
                   * not the server's physical rigN audio interface. */
                  const bool hq_tx = false;
                  node->rate_hz = hq_tx ? tx_hq_rate : 16000;
                  node->downstream_rate_hz = 0;
                  node->channels = hq_tx ? 2 : 1;
                  node->sample_format = RR_PCM_S16LE;
               }
               node->pcm_output = node->type == RR_AG_SOURCE;
               node->read_only = FALSE;
               audio_graph_rig_label(&streams[k], node->rig, sizeof(node->rig));
               audio_graph_source_metadata(node, &streams[k]);
               break;
            }
            continue;
         }

         if (!strcmp(node->id, "rig.src")) {
            for (size_t k = 0; k < count; k++) {
               if (!streams[k].active_rx) {
                  continue;
               }
               rr_audio_stream_status_t status = {0};
               rr_audio_engine_t *owner = audio_stream_engine(streams[k].id);

               if (rr_audio_engine_stream_status(owner, streams[k].id, &status)) {
                  audio_graph_stream_telemetry(node, &status);
                  node->rate_hz = status.source.sample_rate_hz;
                  node->downstream_rate_hz = status.mixer_rate_hz;
                  node->channels = status.source.channels;
                  node->sample_format = status.source.format;
               }
               audio_graph_rig_label(&streams[k], node->rig, sizeof(node->rig));
               audio_graph_source_metadata(node, &streams[k]);

               for (unsigned ch = 0; ch < 2; ch++) {
                  node->input_gain_db[ch] = rr_audio_engine_input_gain_get(owner, streams[k].id, ch);
               }

               break;
            }

            continue;
         }

         if (!strcmp(node->id, DECODER_RX_ID) || !strcmp(node->id, UI_SOUNDS_ID) ||
             !strcmp(node->id, UI_SOUNDS_HQ_ID)) {
            const bool hq=!strcmp(node->id,UI_SOUNDS_HQ_ID);
            rr_audio_engine_t *owner=hq ? hq_engine : rx_engine;
            rr_audio_stream_status_t status={0};
            node->pcm_output = true;
            node->read_only = false;
            node->channels = !strcmp(node->id,UI_SOUNDS_ID) ? 1 : 2;
            node->sample_format = RR_PCM_S16LE;
            if (!strcmp(node->id,DECODER_RX_ID))
               g_snprintf(node->rig,sizeof(node->rig),"RX decoder %s (16 kHz)",
                          rx_codec[0] ? rx_codec : "idle");
            else
               g_strlcpy(node->rig,hq ? "UI sounds 16k -> HQ SRC" :
                          "UI sounds (16 kHz)",sizeof(node->rig));
            if (owner && rr_audio_engine_stream_status(owner,node->id,&status)) {
               /* The HQ stream is already native-rate because the named
                * upstream SRC did the conversion. Report its real input
                * and output clocks, not the mixer stream's native clock. */
               node->rate_hz=hq ? 16000 : status.source.sample_rate_hz;
               node->downstream_rate_hz=status.mixer_rate_hz;
               node->channels=status.source.channels;
               node->resampling=hq ? (status.mixer_rate_hz!=16000) : status.resampling;
               node->queued_ms=status.mixer_rate_hz ?
                  (guint32)(status.queued_frames*1000u/status.mixer_rate_hz) : 0;
               node->pcm_telemetry_valid = status.mixer_rate_hz != 0;
               node->queue_range_valid = status.queue_range_valid && status.mixer_rate_hz != 0;
               if (node->queue_range_valid) {
                  node->queue_min_ms = (guint32)(status.queue_min_frames * 1000u / status.mixer_rate_hz);
                  node->queue_max_ms = (guint32)(status.queue_max_frames * 1000u / status.mixer_rate_hz);
               }
               node->dropped_frames = status.dropped_frames;
               node->starvation_events=status.starvation_events;
            }
            continue;
         }

         if (!strcmp(node->id, RECORDING_PLAYBACK_ID)) {
            node->pcm_output = true;
            node->rate_hz = node->downstream_rate_hz = 16000;
            node->read_only = false;
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
            g_strlcpy(node->rig, "Recording Playback", sizeof(node->rig));
            node->input_gain_db[0] = rr_audio_engine_input_gain_get(rx_engine, RECORDING_PLAYBACK_L, 0);
            node->input_gain_db[1] = rr_audio_engine_input_gain_get(rx_engine, RECORDING_PLAYBACK_R, 1);
            continue;
         }
         if (!strcmp(node->id, RECORDING_PLAYBACK_HQ)) {
            node->pcm_output = true;
            node->read_only = false;
            node->rate_hz = node->downstream_rate_hz = audio_hq_rate_hz();
            node->channels = 2;
            node->sample_format = RR_PCM_S16LE;
            g_strlcpy(node->rig, "Recording Playback HQ", sizeof(node->rig));
         }
         if (g_str_has_prefix(node->id, "local.sdr.")) {
            g_snprintf(node->rig, sizeof(node->rig), "Local SDR: %.72s", node->id + 10);
            if (!audio_stream_engine(node->id)) {
               node->health = RR_AG_STOPPED;
               node->pcm_output = true;
               node->rate_hz = node->downstream_rate_hz = 16000;
               node->channels = 1;
               node->sample_format = RR_PCM_S16LE;
            }
         }
         rr_audio_stream_status_t status = {0};
         rr_audio_engine_t *owner = audio_stream_engine(node->id);

         if (rr_audio_engine_stream_status(owner, node->id, &status)) {
            node->rate_hz = status.source.sample_rate_hz;
            node->downstream_rate_hz = status.mixer_rate_hz;
            node->channels = status.source.channels;
            node->sample_format = status.source.format;
            node->resampling = status.resampling;
            node->queued_ms = status.mixer_rate_hz ? (guint32)(status.queued_frames * 1000u / status.mixer_rate_hz) : 0;
            node->pcm_telemetry_valid = status.mixer_rate_hz != 0;
            node->queue_range_valid = status.queue_range_valid && status.mixer_rate_hz != 0;
            if (node->queue_range_valid) {
               node->queue_min_ms = (guint32)(status.queue_min_frames * 1000u / status.mixer_rate_hz);
               node->queue_max_ms = (guint32)(status.queue_max_frames * 1000u / status.mixer_rate_hz);
            }
            node->dropped_frames = status.dropped_frames;
            node->starvation_events = status.starvation_events;
         }

         for (unsigned channel = 0; channel < 2; channel++) {
            node->input_gain_db[channel] = rr_audio_engine_input_gain_get(owner, node->id, channel);
         }

         for (size_t j = 0; j < count; ++j) {
            if (!strcmp(node->id, streams[j].id)) {
               audio_graph_rig_label(&streams[j], node->rig, sizeof(node->rig));
               audio_graph_source_metadata(node, &streams[j]);
               break;
            }
         }
      }

      rr_recording_status recording = {0};
      rr_recordings_status(&recording);
      if (recording.recording && recording_last_graph && recording_graph_changed(recording_last_graph, snapshot, recording.source)) {
         rr_recordings_stop_reason("Recorded audio path was replumbed");
      }
      if (!recording_last_graph) {
         recording_last_graph = g_new(rr_audio_graph_snapshot_t, 1);
      }
      *recording_last_graph = *snapshot;
      audio_graph_mark_incompatible_sdr_edges(snapshot);
      audio_graph_mark_waiting(snapshot);
      rr_event_message_t event = {.name = RRCLIENT_AUDIO_GRAPH_RESULT, .payload = snapshot, .length = sizeof(*snapshot)};
      event_emit_message(&event);
   }
   g_free(snapshot);
   rr_audio_graph_free(graph);
}

/* Mark incompatible PCM connections without inventing any route-derived
 * wires. Dormant edges remain visible, but execution is graph-owned. */
static void audio_graph_mark_incompatible_sdr_edges(rr_audio_graph_snapshot_t *graph) {
   if(!graph) return;
   for(guint i=0;i<graph->node_count;i++) {
      const rr_ag_view_node_t *source=&graph->nodes[i];
      if(!audio_local_sdr_source_id(source->id) ||
         (source->rate_hz<=16000 && source->downstream_rate_hz<=16000))
         continue;
      for(guint e=0;e<graph->link_count;e++) {
         rr_ag_view_link_t *wire=&graph->links[e];
         if(wire->src!=i || wire->dst>=graph->node_count ||
            wire->kind!=RR_AG_NORMAL) continue;
         const rr_ag_view_node_t *dst=&graph->nodes[wire->dst];
         const guint32 target=dst->rate_hz ? dst->rate_hz : dst->downstream_rate_hz;
         unsigned slot=0;
         char extra;
         rr_audio_utility_info_t view={0};
         if (sscanf(dst->id,"proc.utility.%u%c",&slot,&extra)==1 &&
             rr_audio_utility_get(slot,&view) && view.kind==RR_UTILITY_AF_VIEW &&
             view.rate_auto)
            continue; /* Observed AF clock is not a fixed-rate constraint. */
         if(target==16000)
            wire->inactive=TRUE;
      }
   }
   /* A 16k-only processor fed exclusively by dormant links cannot emit
    * live PCM. Mark its output legs inactive too. A mixed-input processor
    * with at least one active input is intentionally left alone. */
   for(unsigned pass=0;pass<graph->node_count;pass++) {
      gboolean changed=FALSE;
      for(guint i=0;i<graph->node_count;i++) {
         rr_ag_view_node_t *node=&graph->nodes[i];
         if(node->type!=RR_AG_PROCESSOR || node->rate_hz!=16000 ||
            node->health==RR_AG_STOPPED) continue;
         gboolean has_dormant=FALSE,has_live=FALSE;
         for(guint e=0;e<graph->link_count;e++) {
            const rr_ag_view_link_t *wire=&graph->links[e];
            if(wire->dst!=i || wire->kind!=RR_AG_NORMAL) continue;
            if(wire->inactive) has_dormant=TRUE; else has_live=TRUE;
         }
         if(!has_dormant || has_live) continue;
         node->health=RR_AG_STOPPED;
         for(guint e=0;e<graph->link_count;e++) {
            rr_ag_view_link_t *wire=&graph->links[e];
            if(wire->src==i && wire->kind==RR_AG_NORMAL) {
               wire->inactive=TRUE;changed=TRUE;
            }
         }
      }
      if(!changed) break;
   }
}

/* Waiting is a presentation-only observation. A healthy switch branch
 * remains wired and ready, but only the selected outlet receives PCM.
 * Propagate through ordinary pass-through DSP/sinks, not clocked mixers
 * or independent generators. A live alternative input prevents waiting. */
static void audio_graph_mark_waiting(rr_audio_graph_snapshot_t *graph) {
   if (!graph) return;
   for (guint i = 0; i < graph->node_count; i++) {
      rr_ag_view_node_t *node = &graph->nodes[i];
      unsigned slot = 0, outlet = 0;
      char extra;
      if (node->health != RR_AG_HEALTHY) continue;
      const bool lane = sscanf(node->id, "proc.utility.%u.N%u%c",
                               &slot, &outlet, &extra) == 2;
      if (!lane && sscanf(node->id, "proc.utility.%u%c", &slot, &extra) != 1)
         continue;
      rr_audio_utility_info_t state = {0};
      if (!rr_audio_utility_get(slot, &state) ||
          (lane ? state.kind != 'Z' : state.kind != 'J')) continue;
      const unsigned max = lane ? RR_AUDIO_SWITCH_OUTPUT_MAX : RR_AUDIO_SWITCH_INPUT_MAX;
      double value = state.value;
      if (state.control[0]) {
         double cv = 0.;
         value = audio_numeric_source_value(state.control, &cv) && isfinite(cv) ?
            CLAMP(cv, 0., 10.) * max / 10. : 0.;
      }
      const unsigned selected = isfinite(value) ? (unsigned)round(CLAMP(value, 0., (double)max)) : 0;
      node->pcm_waiting = state.muted_pcm || (lane ? selected != outlet : selected == 0);
   }
   /* Fixed point over snapshot edges. Only actual PCM cables participate;
    * a numeric selector/control link is not an alternate audio input. */
   for (guint pass = 0; pass < graph->node_count; pass++) {
      gboolean changed = FALSE;
      gboolean gated[RR_AUDIO_GRAPH_MAX_NODES] = {FALSE};
      gboolean live[RR_AUDIO_GRAPH_MAX_NODES] = {FALSE};
      for (guint e = 0; e < graph->link_count; e++) {
         const rr_ag_view_link_t *wire = &graph->links[e];
         if (wire->src >= graph->node_count || wire->dst >= graph->node_count ||
             wire->inactive || (wire->kind != RR_AG_NORMAL && wire->kind != RR_AG_BYPASS))
            continue;
         const rr_ag_view_node_t *src = &graph->nodes[wire->src];
         if (src->health != RR_AG_HEALTHY) continue;
         if (src->pcm_waiting) gated[wire->dst] = TRUE;
         else live[wire->dst] = TRUE;
      }
      for (guint i = 0; i < graph->node_count; i++) {
         rr_ag_view_node_t *node = &graph->nodes[i];
         if (!node->pcm_waiting && node->health == RR_AG_HEALTHY &&
             (node->type == RR_AG_PROCESSOR || node->type == RR_AG_SINK) &&
             gated[i] && !live[i]) {
            node->pcm_waiting = TRUE;
            changed = TRUE;
         }
      }
      if (!changed) break;
   }
}

/* Count transitions only: no per-second log spam from the GUI watchdog. If the UI shows one source, this identifies which streams the core knew. */
static void audio_log_stream_inventory(const struct rrclient_rx_stream *streams, size_t count) {
   static GString *last;
   GString *current = g_string_new(NULL);

   for (size_t i = 0; i < count; i++) {
      g_string_append_printf(current, "%s%s[%s/%s]", i ? ", " : "", streams[i].id, streams[i].server, streams[i].room);
   }

   if (!last || strcmp(last->str, current->str)) {
      Log(LOG_DEBUG, "audio.routing", "RX routing inventory: %zu stream(s): %s", count, count ? current->str : "(none)");

      if (last) {
         g_string_free(last, TRUE);
      }
      last = current;
   } else {
      g_string_free(current, TRUE);
   }
}

/* The AF FFT consumes 16 kHz PCM regardless of the source's native clock. Carry the source Nyquist limit separately so GTK cannot display frequency ranges
 * manufactured by upsampling. Unknown formats retain the analyzer's honest 8 kHz ceiling until metadata is available. */
static uint32_t audio_af_source_max_hz(const struct rrclient_rx_stream *stream) {
   if (!stream) {
      return RR_AF_MAX_HZ;
   }
   uint32_t rate = stream->source_rate_hz;

   if (!rate && !strcmp(stream->codec, "mu08")) {
      rate = 8000; /* explicitly 8 kHz mu-law in the codec pipeline */
   }

   return rr_af_source_nyquist(rate);
}

/* The core owns rx_routes; never let a GTK redraw enumerate the list. Resolve the audible route here and return only a copy of its FFT bins. */
static void audio_af_spectrum_request(const rr_event_message_t *message, void *unused) {
   (void)unused;

   if (!message || !message->payload || message->length != sizeof(rrclient_af_spectrum_request_t)) {
      return;
   }
   rrclient_af_spectrum_request_t req;
   memcpy(&req, message->payload, sizeof(req));

   if (!memchr(req.server, 0, sizeof(req.server)) || !memchr(req.room, 0, sizeof(req.room))) {
      return;
   }
   rrclient_af_spectrum_result_t result = {.request_id = req.request_id, .max_hz = RR_AF_MAX_HZ, .fft_rate_hz = RR_AF_SAMPLE_RATE};

   /* Resolve source capabilities on the core thread (where the RX route and local SDR native clock are owned), not in the GTK redraw path. */
   if (req.source == 'S') {
      struct rrclient_rx_stream sources[128];
      size_t count = MIN(audio_rx_streams(sources, G_N_ELEMENTS(sources)), G_N_ELEMENTS(sources));

      for (size_t i = 0; i < count; i++) {
         if (!strcmp(sources[i].id, req.stream)) {
            result.max_hz = audio_af_source_max_hz(&sources[i]);
            break;
         }
      }
   }

   if (req.source == 'G') {
      /* Each graph pin is independently wired. A ready right lane must
       * remain visible when the left is absent, paused or clock-invalid. */
      unsigned slot = 0;
      char tail = 0;
      rr_audio_utility_info_t view;
      if (memchr(req.stream, 0, sizeof(req.stream)) &&
          sscanf(req.stream, "proc.utility.%u%c", &slot, &tail) == 1 &&
          rr_audio_utility_get(slot, &view) && view.kind == RR_UTILITY_AF_VIEW) {
         char right_id[80];
         g_snprintf(right_id, sizeof(right_id), "%s:right", req.stream);
         rr_af_pair_status_t lanes;
         result.ready = rr_af_spectrum_read_pair(
            view.source_a[0] ? req.stream : NULL,
            view.source_b[0] ? right_id : NULL,
            result.bins, result.left, result.right, &lanes);
         result.stereo = lanes.stereo;
         result.fft_rate_hz = lanes.display_rate;
         /* Idle or squelched PCM is not necessarily a failure. Keep the
          * detailed readiness trace available to diagnostics, not as a
          * repeated default warning. Observed rates may be stale. */
         static gint64 af_not_ready_log_us[RR_AUDIO_UTILITY_MAX + 1];
         const gint64 now_us = g_get_monotonic_time();
         if (!result.ready && slot <= RR_AUDIO_UTILITY_MAX &&
             (view.source_a[0] || view.source_b[0]) &&
             now_us - af_not_ready_log_us[slot] > 15 * G_USEC_PER_SEC) {
            af_not_ready_log_us[slot] = now_us;
            Log(LOG_DEBUG, "audio.af",
                "AF Waterfall %u waiting for FFT: mode=%s configured=%u Hz L=%s observed=%u Hz ready=%u R=%s observed=%u Hz ready=%u; check audio.graph.rate",
                slot, view.rate_auto ? "AUTO" : "fixed", view.rate_hz,
                view.source_a[0] ? view.source_a : "(unwired)",
                lanes.left_rate, (unsigned)lanes.left_ready,
                view.source_b[0] ? view.source_b : "(unwired)",
                lanes.right_rate, (unsigned)lanes.right_ready);
         }
      }
      if (result.fft_rate_hz) {
         result.max_hz = result.fft_rate_hz / 2;
      }
   } else if (req.source == 'L' || req.source == 'R' || req.source == 'M' || req.source == 'A') {
      if (req.source == 'A') {
         bool l = rr_af_spectrum_read("output:left", result.left);
         bool r = rr_af_spectrum_read("output:right", result.right);
         result.ready = l && r;
         result.stereo = true;

         if (result.ready) {
            for (unsigned i = 0; i < RR_AF_BINS; i++) {
               result.bins[i] = MAX(result.left[i], result.right[i]);
            }
         }
      } else {
         const char *id = req.source == 'L' ? "output:left" : req.source == 'R' ? "output:right" : "output:mixed";
         result.ready = rr_af_spectrum_read(id, result.bins);
      }
   } else if (req.source == 'S' && memchr(req.stream, 0, sizeof(req.stream))) {
      /* Exact user-selected graph stream, including muted diagnostic inputs. */
      result.ready = rr_af_spectrum_read(req.stream, result.bins);
   } else {
      /* Compatibility with the original per-room spectrum requests. */
      struct rrclient_rx_stream streams[64];
      size_t count = MIN(audio_rx_streams(streams, G_N_ELEMENTS(streams)), G_N_ELEMENTS(streams));
      size_t selected = count;

      for (size_t i = 0; i < count; i++) {
         if (strcmp(streams[i].server, req.server) || g_ascii_strcasecmp(streams[i].room, req.room)) {
            continue;
         }

         if (selected == count || (streams[selected].output == 'M' && streams[i].output != 'M')) {
            selected = i;
         }
      }

      if (selected != count) {
         result.ready = rr_af_spectrum_read(streams[selected].id, result.bins);
      }
   }
   rr_event_message_t reply = {.name = RRCLIENT_AF_SPECTRUM_RESULT, .payload = &result, .length = sizeof(result)};
   event_emit_message(&reply);
}

static void audio_snapshot_request(const rr_event_message_t *unused_message, void *unused) {
   (void)unused_message;
   (void)unused;
   size_t count = audio_rx_streams(NULL, 0);

   if (count > 128) {
      count = 128;
   }
   size_t bytes = sizeof(rr_audio_stream_snapshot_t) + count * sizeof(struct rrclient_rx_stream);
   rr_audio_stream_snapshot_t *snapshot = g_malloc0(bytes);
   snapshot->count = (uint32_t)count;

   if (count) {
      audio_rx_streams(snapshot->streams, count);
   }
   audio_log_stream_inventory(snapshot->streams, count);
   audio_publish_graph(snapshot->streams, count);
   rr_event_message_t reply = {.name = RRCLIENT_AUDIO_SNAPSHOT_RESULT, .payload = snapshot, .length = bytes};
   event_emit_message(&reply);
   g_free(snapshot);
}

/* Device selection is committed in the config editor; all fwdsp
 * lifecycle and engine edits happen here, on the core event domain.
 * Do not restart the RX codecs or radio transport: only local hardware
 * endpoints need to change. Secondary connection settings are in SQLite. */
static void audio_recording_route_changed(const rr_event_message_t *message, void *unused) {
   (void)message;
   (void)unused;
   if (rr_recordings_active()) {
      audio_snapshot_request(NULL, NULL);
   }
}
/* A microphone stays failed after its sole opening attempt. Only an
 * explicit operator action on its graph block clears the latch and
 * creates a new worker. Wiring, inventory rescans and hotplug do not. */
static void audio_capture_enable_core(const rr_event_message_t *message,
                                      void *unused) {
   (void)unused;
   if (!message || !message->payload ||
       message->length != sizeof(rr_audio_capture_enable_request_t)) {
      return;
   }
   const rr_audio_capture_enable_request_t *req = message->payload;
   if (!audio_enabled ||
       !memchr(req->source, 0, sizeof(req->source))) {
      return;
   }
   if (!strcmp(req->source, "local.dsp0.mic.lq") ||
       !strcmp(req->source, "local.dsp0.mic.hq")) {
      /* Retire both LQ and independent HQ workers before a user-requested
       * fresh attempt; they must never race for the same microphone. */
      if (primary_native_hq) {
         rr_audio_host_endpoint_close(primary_native_hq);
         primary_native_hq = NULL;
      }
      primary_capture_device.modem_hq_started = false;
      primary_capture_device.modem_hq_shared = false;
      audio_primary_native_capture_stop();
      fwdsp_processor_stop("local.dsp0.mic.lq");
      fwdsp_processor_stop("local.dsp0.mic.hq");
      primary_capture_device.started = false;
      primary_capture_device.capture_failed = false;
      audio_mic_src16_release();
      audio_primary_capture_reconcile();
      audio_modem_hq_capture_reconcile();
      Log(LOG_INFO, "audio.capture",
          "Operator enabled primary microphone for one new open attempt");
   } else {
      for (unsigned i = 0; i < extra_audio_count; i++) {
         rr_client_audio_device_t *ep = &extra_audio[i];
         char hq[128];
         audio_extra_hq_name(ep->id, hq, sizeof(hq));
         if (!ep->capture ||
             (strcmp(req->source, ep->id) &&
              strcmp(req->source, hq))) {
            continue;
         }
         audio_extra_deactivate(ep);
         ep->capture_failed = false;
         (void)audio_extra_activate(ep);
         Log(LOG_INFO, "audio.capture",
             "Operator enabled microphone %s for one new open attempt",
             ep->id);
         break;
      }
   }
   audio_snapshot_request(NULL, NULL);
   event_emit("client.audio.route.changed", NULL, NULL);
}

static void audio_devices_apply_core(const rr_event_message_t *message, void *unused) {
   (void)message;
   (void)unused;
   rr_audio_devices_result_t result = {0};
   if (!audio_enabled || !hq_engine || !rx_engine) {
      g_strlcpy(result.status, "Audio engine is not running", sizeof(result.status));
   } else if (ptt_active || rr_local_modem_tx_in_progress()) {
      g_strlcpy(result.status, "Audio devices not changed: release PTT and stop modem TX first", sizeof(result.status));
   } else {
      audio_graph_devices_reload();
      Log(LOG_INFO, "audio.device",
          "Applying saved client audio choices: playback=%s capture=%s "
          "playback-list=%s capture-list=%s primary-HQ-cable=%s",
          "Pulse/PipeWire default",
          audio_graph_default_capture() ? audio_graph_default_capture() : "(unset)",
          audio_graph_devices_list(false) ? audio_graph_devices_list(false) : "",
          audio_graph_devices_list(true) ? audio_graph_devices_list(true) : "",
          g_atomic_int_get(&hq_primary_connected) ? "wired" : "unwired");
      /* Replacing playback endpoints interrupts a recording of those
       * endpoints; the independent 16 kHz RX mix is unaffected. */
      rr_recording_status recording = {0};
      rr_recordings_status(&recording);
      if (recording.recording && strcmp(recording.source, "local.mix.rx.lq")) {
         rr_recordings_stop_reason("Recorded playback device was reconfigured");
      }
      /* Stop device callbacks before invalidating their stable endpoint
       * records; the individual PCM buses remain alive. */
      if (tx_engine) {
         for (unsigned i = 0; i < extra_audio_count; i++) {
            if (extra_audio[i].capture) {
               rr_audio_engine_route(tx_engine, extra_audio[i].id, 'M');
               rr_audio_engine_remove_stream(tx_engine, extra_audio[i].id);
            }
         }
      }
      audio_extra_stop();
      if (primary_capture_device.modem_hq_started) {
         if (primary_native_hq) {
            rr_audio_host_endpoint_close(primary_native_hq);
            primary_native_hq = NULL;
         } else {
            fwdsp_processor_stop("local.dsp0.mic.hq");
         }
         primary_capture_device.modem_hq_started = false;
      }
      if (primary_capture_device.started) {
         audio_primary_native_capture_stop();
         fwdsp_processor_stop("local.dsp0.mic.lq");
         primary_capture_device.started = false;
         audio_mic_src16_release();
      }
      audio_primary_native_playback_stop();
      rx_sink_set_fd(-1);
      fwdsp_processor_stop("local.dsp0.speaker.hq");

      /* Physical workers are closed before asking Pulse to reconfigure
       * card profiles, which can replace its sink/source identities. */
      unsigned changed = 0, failed = 0;
      rr_audio_pulse_restore_profiles(cfg_get, &changed, &failed);
      if (changed || failed) {
         Log(failed ? LOG_WARN : LOG_INFO, "audio.device", "Pulse card profiles on Apply: %u changed, %u failed", changed, failed);
      }
      /* Device format is immutable per mixer stream. Replace the primary
       * mic registrations before restarting capture, otherwise an Apply
       * from mono to stereo would send interleaved PCM into a mono stream.
       * Wires/routes are independent of the registered buffer format. */
      /* Apply rebuilds mixer streams before capture starts. Match the
       * configured device pipeline's mono/stereo contract now. */
      char *pipeline_setting = rrclient_database_setting_get(
         "audio.graph.device.local.dsp0.mic.lq.pipeline");
      primary_capture_device.custom_pipeline = pipeline_setting && *pipeline_setting;
      g_free(pipeline_setting);
      const unsigned width = audio_primary_mic_width();
      const rr_pcm_stream_format_t primary_lq_format = {16000, width, RR_PCM_S16LE};
      const rr_pcm_stream_format_t primary_hq_format = {audio_hq_capture_rate(), width, RR_PCM_S16LE};
      bool mic_registered = true;
      if (tx_engine) {
         rr_audio_engine_route(tx_engine, "local.dsp0.mic.lq", 'M');
         rr_audio_engine_remove_stream(tx_engine, "local.dsp0.mic.lq");
         mic_registered = rr_audio_engine_add_stream_format(tx_engine,
            "local.dsp0.mic.lq", &primary_lq_format) && mic_registered;
         if (mic_registered)
            rr_audio_engine_route(tx_engine, "local.dsp0.mic.lq", mic_tx_channels);
      }
      if (hq_engine) {
         rr_audio_engine_route(hq_engine, "local.dsp0.mic.hq", 'M');
         rr_audio_engine_remove_stream(hq_engine, "local.dsp0.mic.hq");
         mic_registered = rr_audio_engine_add_stream_format(hq_engine,
            "local.dsp0.mic.hq", &primary_hq_format) && mic_registered;
         if (mic_registered)
            rr_audio_engine_route(hq_engine, "local.dsp0.mic.hq",
                                   (char)g_atomic_int_get(&primary_mic_hq_route));
      }
      if (tx_hq_engine) {
         rr_audio_engine_route(tx_hq_engine, "local.dsp0.mic.hq", 'M');
         rr_audio_engine_remove_stream(tx_hq_engine, "local.dsp0.mic.hq");
         /* The HQ TX mixer clock is fixed during an audio session. */
         const rr_pcm_stream_format_t tx_format = {tx_hq_rate, width, RR_PCM_S16LE};
         mic_registered = rr_audio_engine_add_stream_format(tx_hq_engine,
            "local.dsp0.mic.hq", &tx_format) && mic_registered;
         if (mic_registered)
            rr_audio_engine_route(tx_hq_engine, "local.dsp0.mic.hq",
                                  mic_route_from_mask((unsigned)g_atomic_int_get(&tx_hq_mic_connected)));
      }
      if (!mic_registered)
         Log(LOG_WARN, "audio.device", "Mic channel-width reconfiguration failed; capture stays disconnected");
      /* Primary capture only starts when an explicit TX mixer wire needs
       * it. No auto-PTT or automatic microphone-to-rig connection. */
      bool capture_ok = mic_registered && audio_client_capture_start();
      const bool speaker_wired = audio_primary_playback_restore();
      bool playback_ok = speaker_wired &&
         audio_primary_playback_enabled() && audio_client_playback_start();
      if (playback_ok) {
         if (!primary_playback_device.native_endpoint) {
            fwdsp_processor_setvol("local.dsp0.speaker.hq", cfg_get_int("audio.volume.rx", 30));
            rx_sink_set_fd(fwdsp_processor_dup_input("local.dsp0.speaker.hq"));
         } else {
            rr_audio_engine_set_idle_output(hq_engine, true);
         }
      }
      audio_extra_start();
      audio_modem_hq_capture_reconcile();
      const rr_pcm_stream_format_t format = {16000, 1, RR_PCM_S16LE};
      if (tx_engine) {
         for (unsigned i = 0; i < extra_audio_count; i++) {
            rr_client_audio_device_t *ep = &extra_audio[i];
            if (!ep->capture) {
               continue;
            }
            if (rr_audio_engine_add_stream_format(tx_engine, ep->id, &format)) {
               rr_audio_engine_route(tx_engine, ep->id, mic_route_from_mask(g_atomic_int_get(&ep->route_mask)));
            } else {
               Log(LOG_WARN, "audio.device", "Could not register TX mixer stream %s", ep->id);
            }
         }
      }
      result.applied = true;
      GPtrArray *choices = rr_audio_route_devices_collect(audio_graph_devices_list(true), audio_graph_devices_list(false), audio_graph_default_capture(),
                                                          NULL);
      guint selected_total = choices ? choices->len : 0;
      guint primary_total = 0;
      if (choices) {
         for (guint i = 0; i < choices->len; i++) {
            const rr_audio_route_device_selection_t *item = g_ptr_array_index(choices, i);
            if (item->primary) {
               primary_total++;
            }
         }
         g_ptr_array_unref(choices);
      }
      g_snprintf(result.status, sizeof(result.status),
                 "Audio choices applied: %u selected (%u primary, %u secondary); "
                 "speaker=%s (%s), microphone=%s (%s)",
                 selected_total, primary_total, extra_audio_count,
                 audio_primary_playback_enabled() ? "Pulse/PipeWire default" :
                    "explicit device blocks",
                 !audio_primary_playback_enabled() ? "graph-owned endpoints" :
                 !speaker_wired ? "not connected in Routing" :
                 playback_ok ? "opened" : "FAILED to open",
                 audio_graph_default_capture() ? audio_graph_default_capture() : "(unset)",
                 capture_ok ? "ready" : "idle/unavailable");
      if (audio_primary_playback_enabled() && speaker_wired && !playback_ok)
         Log(LOG_WARN, "audio.playback",
             "Config audio Apply could not open Pulse/PipeWire default speaker "
             "with a live HQ cable; inspect audio service and permissions");
      if (failed) {
         gsize length = strlen(result.status);
         g_snprintf(result.status + length, sizeof(result.status) - length, "; WARNING: %u saved card profile(s) could not be applied", failed);
      }
      Log(failed ? LOG_WARN : LOG_INFO, "audio.device", "%s", result.status);
      /* Trigger immediate graph refresh; the normal snapshot path also
       * publishes typed node identities and their health. */
      audio_snapshot_request(NULL, NULL);
      event_emit("client.audio.route.changed", NULL, NULL);
   }
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_AUDIO_DEVICES_RESULT, .payload = &result, .length = sizeof(result)});
}
void audio_request_devices_apply(void) {
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_AUDIO_DEVICES_APPLY});
}
void audio_request_capture_enable(const char *source) {
   if (!source || !*source || strlen(source) >= 64) {
      return;
   }
   rr_audio_capture_enable_request_t request = {{0}};
   g_strlcpy(request.source, source, sizeof(request.source));
   event_emit_message(&(rr_event_message_t){
      .name = RRCLIENT_AUDIO_CAPTURE_ENABLE,
      .payload = &request, .length = sizeof(request)
   });
}

/* Coalesce live gain adjustments by setting key on the core context.
 * The DSP is updated immediately; only SQLite persistence is delayed. */
static GHashTable *audio_gain_pending;
static GSource *audio_gain_save_source;
static gboolean audio_gain_flush(gpointer unused) {
   (void)unused;
   if (audio_gain_save_source) {
      g_source_destroy(audio_gain_save_source);
      g_source_unref(audio_gain_save_source);
      audio_gain_save_source = NULL;
   }
   if (audio_gain_pending) {
      GHashTableIter iter;
      gpointer key, value;
      g_hash_table_iter_init(&iter, audio_gain_pending);
      while (g_hash_table_iter_next(&iter, &key, &value)) {
         rrclient_database_setting_set(key, value);
      }
      g_hash_table_destroy(audio_gain_pending);
      audio_gain_pending = NULL;
   }
   return G_SOURCE_REMOVE;
}
static void audio_gain_defer(const char *key, const char *value) {
   if (!audio_gain_pending) {
      audio_gain_pending = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   }
   g_hash_table_replace(audio_gain_pending, g_strdup(key), g_strdup(value));
   if (audio_gain_save_source) {
      g_source_destroy(audio_gain_save_source);
      g_source_unref(audio_gain_save_source);
   }
   audio_gain_save_source = g_timeout_source_new(750);
   g_source_set_callback(audio_gain_save_source, audio_gain_flush, NULL, NULL);
   g_source_attach(audio_gain_save_source, rrclient_core_context());
}
static void audio_control_request(const rr_event_message_t *message, void *unused) {
   (void)unused;

   if (!message || !message->payload || message->length != sizeof(rr_audio_control_request_t)) {
      return;
   }
   const rr_audio_control_request_t *req = message->payload;

   switch (req->kind) {
      case RR_AUDIO_CONTROL_MASTER: {
         audio_set_rx_volume(req->percent);
         break;
      }
      case RR_AUDIO_CONTROL_EAR: {
         audio_set_rx_channel_volume(req->channel, req->percent);
         break;
      }
      case RR_AUDIO_CONTROL_STREAM: {
         if (memchr(req->stream, 0, sizeof(req->stream))) {
            if (!audio_set_rx_stream_route(req->stream, req->output)) {
               char detail[256];
               g_snprintf(detail, sizeof(detail),
                  "Connection refused in PCM executor: %.64s -> route %c (source unavailable, clock unsupported or mixer rejected stream)",
                  req->stream, req->output ? req->output : '?');
               Log(LOG_WARN, "audio.routing", "%s", detail);
               event_emit_message(&(rr_event_message_t){
                  .name = "client.audio.route.refused",
                  .payload = detail, .length = strlen(detail) + 1
               });
            }
         }
         break;
      }
      case RR_AUDIO_CONTROL_ROOM_ROUTE: {
         if (memchr(req->server_profile, 0, sizeof(req->server_profile)) &&
             memchr(req->room_name, 0, sizeof(req->room_name)))
            (void)audio_set_room_route(req->server_profile, req->room_name, req->output);
         break;
      }
      case RR_AUDIO_CONTROL_PORT_GAIN: {
         if (!rx_engine || !memchr(req->stream, 0, sizeof(req->stream)) || req->channel > 1 || !isfinite(req->gain_db) || req->gain_db < -60. ||
             req->gain_db > 12.) {
            break;
         }
         bool sink_input = !strcmp(req->stream, "local.dsp0.speaker.hq");
         if (sink_input) {
            g_mutex_lock(&rx_sink_lock);
            hq_primary_gain_db[req->channel] = req->gain_db;
            hq_primary_gain_linear[req->channel] =
               pow(10., req->gain_db / 20.);
            g_mutex_unlock(&rx_sink_lock);
            char *key = g_strdup_printf("audio.graph.port.sink.%c",
                                       req->channel ? 'R' : 'L');
            char val[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(val, sizeof(val), "%.2f", req->gain_db);
            audio_gain_defer(key, val);
            g_free(key);
            break;
         }
         bool hq_mix = !strcmp(req->stream, "local.mix.rx.hq");
         bool tx_mix = !strcmp(req->stream, "local.mix.tx.lq");

         rr_audio_engine_t *custom = NULL;
         if (rr_client_is_speaker_mixer(req->stream)) {
            for (unsigned i = 0; i < extra_audio_count; i++) {
               rr_client_audio_device_t *ep = &extra_audio[i];
               char *id = audio_device_mixer_id(ep);
               bool match = id && !strcmp(id, req->stream);
               g_free(id);
               if (match) {
                  custom = ep->mixer;
                  break;
               }
            }
         }
         bool extra_sink = false;
         if (!custom)
            for (unsigned j = 0; j < extra_audio_count; j++)
               if (!extra_audio[j].capture &&
                   !strcmp(extra_audio[j].id, req->stream) &&
                   extra_audio[j].mixer) {
                  custom = extra_audio[j].mixer;
                  extra_sink = true;
                  break;
               }
         if (!custom && !hq_mix && !tx_mix && strcmp(req->stream, "local.mix.rx.lq")) {
            break;
         }
         rr_audio_engine_t *owner = custom ? custom : tx_mix ? tx_engine : hq_mix ? hq_engine : rx_engine;

         if (rr_audio_engine_port_gain(owner, extra_sink, req->channel, req->gain_db)) {
            char *key = custom ? g_strdup_printf("audio.graph.port.%s.%c", req->stream, req->channel ? 'R' : 'L')
                               : g_strdup_printf("audio.graph.port.%s.%c",
                                                 sink_input ? "sink"
                                                 : hq_mix   ? "hq"
                                                 : tx_mix   ? "tx"
                                                            : "mix",
                                                 req->channel ? 'R' : 'L');
            char val[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(val, sizeof(val), "%.2f", req->gain_db);
            audio_gain_defer(key, val);
            g_free(key);
         }
         break;
      }
      case RR_AUDIO_CONTROL_INPUT_GAIN: {
         if (!memchr(req->stream, 0, sizeof(req->stream)) || req->channel > 1 || !isfinite(req->gain_db) || req->gain_db < -60.0 || req->gain_db > 12.0) {
            break;
         }
         const char *id = audio_resolve_rig_source(req->stream);

         if (!id) {
            break;
         }

         if (!strcmp(id, "local.resample.rx.hq")) {
            id = HQ_BUS_LEGACY_ID;
         }

         if (!strcmp(id, RECORDING_PLAYBACK_ID)) {
            id = req->channel ? RECORDING_PLAYBACK_R : RECORDING_PLAYBACK_L;
         }
         rr_audio_engine_t *owner = audio_stream_engine(id);
         bool ok = rr_audio_engine_input_gain(owner, id, req->channel, req->gain_db);

         if (!strcmp(req->stream, RECORDING_PLAYBACK_ID)) {
            /* A recording channel's trim follows its content when re-routed. */
            rr_audio_engine_input_gain(owner, id, 1 - req->channel, req->gain_db);
         }

         if (ok) {
            char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, id, -1);
            char *key = g_strdup_printf("audio.graph.input.%s.%c", hash, req->channel ? 'R' : 'L');
            char val[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(val, sizeof(val), "%.2f", req->gain_db);
            audio_gain_defer(key, val);
            g_free(key);
            g_free(hash);
         }
         break;
      }
      case RR_AUDIO_CONTROL_MIC_TX_ROUTE: {
         /* Old rig-target selector cannot create invisible graph cables. */
         Log(LOG_WARN, "audio.tx",
             "Legacy TX target ignored; wire the microphone to its TX mixer in Routing");
         break;
      }
      case RR_AUDIO_CONTROL_MIC_TX_CHANNEL: {
         if (req->channel > 1 || (req->percent != 0 && req->percent != 1)) {
            break;
         }
         unsigned bit = 1u << req->channel;
         unsigned mask = mic_route_mask(mic_tx_channels);
         mask = req->percent ? (mask | bit) : (mask & ~bit);
         char route = mic_route_from_mask(mask);
         if (route == mic_tx_channels) {
            break;
         }
         mic_tx_channels = route;
         rrclient_database_setting_set("audio.tx.mic.channels", route == 'S' ? "S" : route == 'L' ? "L" : route == 'R' ? "R" : "M");
         if (tx_engine) {
            rr_audio_engine_route(tx_engine, "local.dsp0.mic.lq", route);
         }
         audio_primary_capture_reconcile();
         event_emit("client.audio.route.changed", NULL, NULL);
         break;
      }
      case RR_AUDIO_CONTROL_EFFECT_STRING: {
         if (!memchr(req->stream, 0, sizeof(req->stream)) || !memchr(req->element, 0, sizeof(req->element)) ||
             !memchr(req->property, 0, sizeof(req->property)) || !memchr(req->string_value, 0, sizeof(req->string_value))) {
            break;
         }
         char host[64] = {0}, stage[128] = {0};
         audio_lv2_property_target(req->stream, req->element, host, sizeof(host), stage, sizeof(stage));
         if (!fwdsp_processor_set_property_string(host, stage, req->property, req->string_value)) {
            Log(LOG_WARN, "audio.effects", "String effect control failed: %.60s / %.60s / %.60s", req->stream, req->element, req->property);
         }
         break;
      }
      case RR_AUDIO_CONTROL_EFFECT_PARAMETER: {
         if (!memchr(req->stream, 0, sizeof(req->stream)) || !memchr(req->element, 0, sizeof(req->element)) ||
             !memchr(req->property, 0, sizeof(req->property)) || !isfinite(req->gain_db)) {
            break;
         }

         char host[64] = {0}, stage[128] = {0};
         audio_lv2_property_target(req->stream, req->element, host, sizeof(host), stage, sizeof(stage));
         if (!fwdsp_processor_set_property(host, stage, req->property, req->gain_db)) {
            Log(LOG_WARN, "audio.effects", "Effect control failed: %.60s / %.60s / %.60s", req->stream, req->element, req->property);
         }
         break;
      }
      case RR_AUDIO_CONTROL_DEVICE_MIXER: {
         if (!memchr(req->stream, 0, sizeof(req->stream))) {
            break;
         }
         char sink_buf[64];
         const char *sink = req->stream;
         gchar *speaker = rr_client_speaker_from_mixer(sink);
         if (speaker) {
            g_strlcpy(sink_buf, speaker, sizeof(sink_buf));
            sink = sink_buf;
            g_free(speaker);
         }
         rr_client_audio_device_t *ep = NULL;
         for (unsigned i = 0; i < extra_audio_count; i++) {
            if (!extra_audio[i].capture && !strcmp(extra_audio[i].id, sink)) {
               ep = &extra_audio[i];
               break;
            }
         }
         if (req->output == 'H') {
            if (!strcmp(sink,"local.dsp0.speaker.hq")) {
               if (!audio_primary_playback_enabled()) {
                  Log(LOG_WARN, "audio.routing",
                      "Default speaker graph route unavailable while explicit playback devices are selected");
                  break;
               }
               g_atomic_int_set(&hq_primary_connected, TRUE);
               rrclient_database_setting_set(HQ_PRIMARY_ROUTE_KEY,"1");
               rrclient_database_setting_delete(HQ_PRIMARY_AUTO_KEY);
               /* The wire is now explicit. Start the selected endpoint
                * on the core thread; reconnecting never enables TX/PTT. */
               if (!primary_playback_device.native_endpoint) {
                  bool missing_fd;
                  g_mutex_lock(&rx_sink_lock);
                  missing_fd = rx_sink_fd < 0;
                  g_mutex_unlock(&rx_sink_lock);
                  if (missing_fd && audio_client_playback_start()) {
                     if (!primary_playback_device.native_endpoint) {
                        fwdsp_processor_setvol("local.dsp0.speaker.hq",
                                              cfg_get_int("audio.volume.rx", 30));
                        rx_sink_set_fd(fwdsp_processor_dup_input("local.dsp0.speaker.hq"));
                     } else {
                        rx_sink_set_fd(-1);
                     }
                  } else if (missing_fd) {
                     Log(LOG_WARN,"audio.playback",
                         "HQ speaker cable connected, but selected playback device is unavailable. "
                         "Choose an output in Config > Audio Devices.");
                  }
               }
               event_emit("client.audio.route.changed",NULL,NULL);
               break;
            }
            if (!ep || ep->capture || !audio_extra_mixer_enable(ep)) {
               Log(LOG_WARN, "audio.routing", "Cannot connect HQ bus to %s", sink);
               break;
            }
            char *ownership_key = g_strdup_printf("audio.graph.auto-wire.secondary.%s", ep->id);
            rrclient_database_setting_set(ownership_key, "manual");
            g_free(ownership_key);
            const rr_pcm_stream_format_t fmt =
               {audio_hq_output_rate(),2,RR_PCM_S16LE};
            rr_pcm_stream_format_t current = {0};
            if (rr_audio_engine_stream_format(ep->mixer,"local.mix.rx.hq",&current) &&
                (current.sample_rate_hz != fmt.sample_rate_hz ||
                 current.channels != 2 || current.format != RR_PCM_S16LE))
               rr_audio_engine_remove_stream(ep->mixer,"local.mix.rx.hq");
            bool existing = rr_audio_engine_stream_format(
               ep->mixer,"local.mix.rx.hq",&current);
            if ((!existing && !rr_audio_engine_add_stream_format(
                     ep->mixer,"local.mix.rx.hq",&fmt)) ||
                !rr_audio_engine_route(ep->mixer,"local.mix.rx.hq",'S')) {
               Log(LOG_WARN,"audio.routing","Cannot connect HQ stereo bus to %s",ep->device);
               break;
            }
            if (!ep->sources)
               ep->sources=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
            g_hash_table_replace(ep->sources,g_strdup("local.mix.rx.hq"),
                                 GINT_TO_POINTER((gint)'S'));
            char *enabled_key=audio_device_mixer_key(ep);
            char *route_key=audio_device_route_key(ep,"local.mix.rx.hq");
            rrclient_database_setting_set(enabled_key,"true");
            rrclient_database_setting_set(route_key,"S:local.mix.rx.hq");
            g_free(route_key);g_free(enabled_key);
            audio_extra_activate(ep);
            event_emit("client.audio.route.changed",NULL,NULL);
            break;
         }
         if (req->output == 'M' &&
             !strcmp(sink,"local.dsp0.speaker.hq") &&
             !strcmp(req->element,"local.mix.rx.hq")) {
            /* Disconnect the graph before releasing the hardware endpoint.
             * The HQ mixer and other speaker outputs remain untouched. */
            g_atomic_int_set(&hq_primary_connected,FALSE);
            rrclient_database_setting_set(HQ_PRIMARY_ROUTE_KEY,"0");
            rrclient_database_setting_delete(HQ_PRIMARY_AUTO_KEY);
            audio_primary_native_playback_stop();
            rx_sink_set_fd(-1);
            fwdsp_processor_stop("local.dsp0.speaker.hq");
            event_emit("client.audio.route.changed",NULL,NULL);
            break;
         }
         if (!ep) {
            break;
         }
         char *enabled_key = audio_device_mixer_key(ep);
         if (req->output == 'A') {
            unsigned requested = (unsigned)req->percent;
            if (requested && requested != 16000 && requested != 44100 && requested != 48000) {
               g_free(enabled_key);
               break;
            }
            if (requested && ep->mixer) {
               /* Existing graph is not re-clocked by a duplicate Add. */
               g_free(enabled_key);
               break;
            }
            if (requested) {
               ep->mixer_rate_hz = requested;
               char *rate_key = audio_device_mixer_rate_key(ep);
               char value[16];
               g_snprintf(value, sizeof(value), "%u", requested);
               rrclient_database_setting_set(rate_key, value);
               g_free(rate_key);
            }
            if (audio_extra_mixer_enable(ep)) {
               rrclient_database_setting_set(enabled_key, "true");
               event_emit("client.audio.route.changed", NULL, NULL);
            }
         } else if (req->output == 'D') {
            char *ownership_key = g_strdup_printf(
               "audio.graph.auto-wire.secondary.%s", ep->id);
            rrclient_database_setting_set(ownership_key, "manual");
            g_free(ownership_key);
            audio_extra_mixer_disable(ep);
            /* An explicitly removed speaker mixer stays disabled after
             * restart, even with auto-plumb enabled by default. */
            rrclient_database_setting_set(enabled_key, "false");
            char *mixer_id = audio_device_mixer_id(ep);
            for (unsigned ch = 0; ch < 2; ch++) {
               char *gain_key = g_strdup_printf("audio.graph.port.%s.%c", mixer_id, ch ? 'R' : 'L');
               rrclient_database_setting_delete(gain_key);
               g_free(gain_key);
            }
            g_free(mixer_id);
            if (ep->sources) {
               GHashTableIter iter;
               gpointer source, value;
               g_hash_table_iter_init(&iter, ep->sources);
               while (g_hash_table_iter_next(&iter, &source, &value)) {
                  char *key = audio_device_route_key(ep, source);
                  rrclient_database_setting_delete(key);
                  g_free(key);
               }
               g_hash_table_remove_all(ep->sources);
            }
            event_emit("client.audio.route.changed", NULL, NULL);
         } else if (strchr("LRSM", req->output) && memchr(req->element, 0, sizeof(req->element)) && ep->mixer) {
            const char *source = audio_resolve_rig_source(req->element);
            if (!source || !*source || strlen(source) >= 64) {
               g_free(enabled_key);
               break;
            }
            bool valid = false;
            for (rx_route_t *route = rx_routes; route; route = route->next) {
               if (!strcmp(route->identity, source)) {
                  valid = true;
                  break;
               }
            }
            if (!valid && (audio_stream_engine(source) || audio_local_sdr_source_id(source) ||
                           !strcmp(source, "local.mix.rx.hq") ||
                           !strcmp(source, RECORDING_PLAYBACK_ID))) {
               valid = true;
            }
            unsigned osc_slot = 0;
            if (!valid && audio_osc_source_port(source, &osc_slot, NULL)) {
               valid = oscillator_configs[osc_slot - 1].active && oscillator_configs[osc_slot - 1].frequency_hz < 7200.;
            }
            if (!valid && g_str_has_prefix(source, "soundboard.")) {
               unsigned slot = 0;
               rr_soundboard_info_t board;
               valid = soundboard_port(source, &slot, NULL) && rr_soundboard_get(slot, &board);
            }
            if (!valid) {
               Log(LOG_WARN, "audio.device", "Unknown PCM source for speaker patch: %s", source);
               g_free(enabled_key);
               break;
            }
            char *key = audio_device_route_key(ep, source);
            if (!strcmp(source, "local.mix.rx.hq")) {
               char *ownership_key = g_strdup_printf(
                  "audio.graph.auto-wire.secondary.%s", ep->id);
               rrclient_database_setting_set(ownership_key, "manual");
               g_free(ownership_key);
            }
            if (req->output == 'M') {
               /* A missing saved key must never make a live wire stick. */
               rrclient_database_setting_delete(key);
               if (ep->sources) g_hash_table_remove(ep->sources, source);
               rr_audio_engine_route(ep->mixer, source, 'M');
               if (!ep->sources || !g_hash_table_size(ep->sources))
                  audio_extra_deactivate(ep);
               event_emit("client.audio.route.changed", NULL, NULL);
            } else {
               char *saved = g_strdup_printf("%c:%s", req->output, source);
               if (rrclient_database_setting_set(key, saved)) {
                  if (!ep->sources) {
                     ep->sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
                  }
                  g_hash_table_replace(ep->sources, g_strdup(source), GINT_TO_POINTER((gint)req->output));
                  rr_pcm_stream_format_t fmt = {16000, 1, RR_PCM_S16LE};
                  rr_audio_engine_t *owner = audio_stream_engine(source);
                  if (!strcmp(source, RECORDING_PLAYBACK_ID)) {
                     fmt.channels = 2;
                  } else if (owner) {
                     rr_audio_engine_stream_format(owner, source, &fmt);
                  }
                  rr_pcm_stream_format_t registered = {0};
                  if (rr_audio_engine_stream_format(ep->mixer, source, &registered) &&
                      (registered.sample_rate_hz != fmt.sample_rate_hz || registered.channels != fmt.channels || registered.format != fmt.format)) {
                     rr_audio_engine_remove_stream(ep->mixer, source);
                  }
                  if (rr_audio_engine_add_stream_format(ep->mixer, source, &fmt)) {
                     rr_audio_engine_route(ep->mixer, source, req->output);
                  }
                  audio_extra_activate(ep);
                  event_emit("client.audio.route.changed", NULL, NULL);
               }
               g_free(saved);
            }
            g_free(key);
         }
         g_free(enabled_key);
         break;
      }
      default: {
         break;
      }
   }
}

/* Numeric properties are graph destinations, not callbacks owned by GTK.
 * The registry is mutated on the core domain; the editor gets copies. */
#define RR_CV_BINDINGS_KEY "audio.graph.cv.bindings.v1"
#define RR_CV_BINDING_EVENT "client.audio.cv.binding"
#define RR_CV_BINDINGS_MAX 512
typedef struct {
   rr_audio_cv_binding_t edge;
   double last;
   bool applied;
   gint64 retry_us;
   char worker[64], stage[128];
} rr_cv_runtime_t;
typedef struct {
   rr_audio_cv_binding_t edge;
   char action;
} rr_cv_edit_t;
static GMutex cv_bindings_lock;
static rr_cv_runtime_t cv_bindings[RR_CV_BINDINGS_MAX];
static size_t cv_binding_count;
static bool cv_binding_valid(const rr_audio_cv_binding_t *b) {
   if (!b || !memchr(b->source, 0, sizeof(b->source)) ||
       !memchr(b->target, 0, sizeof(b->target)) ||
       !memchr(b->element, 0, sizeof(b->element)) ||
       !memchr(b->property, 0, sizeof(b->property)) ||
       !b->source[0] || !b->target[0]) return false;
   if (b->kind == RR_AUDIO_CONTROL_EFFECT_PARAMETER) {
      return b->element[0] && b->property[0];
   }
   return (b->kind == RR_AUDIO_CONTROL_INPUT_GAIN ||
           b->kind == RR_AUDIO_CONTROL_PORT_GAIN) && b->channel < 2;
}
static bool cv_same_destination(const rr_audio_cv_binding_t *a, const rr_audio_cv_binding_t *b) {
   return a->kind == b->kind && !strcmp(a->target, b->target) &&
      (a->kind == RR_AUDIO_CONTROL_EFFECT_PARAMETER ?
       !strcmp(a->element, b->element) && !strcmp(a->property, b->property) :
       a->channel == b->channel);
}
size_t audio_cv_bindings_snapshot(rr_audio_cv_binding_t *out, size_t capacity) {
   g_mutex_lock(&cv_bindings_lock);
   size_t n = out ? MIN(capacity, cv_binding_count) : cv_binding_count;
   for (size_t i = 0; out && i < n; i++) out[i] = cv_bindings[i].edge;
   g_mutex_unlock(&cv_bindings_lock);
   return n;
}
static void audio_cv_save(void) {
   GKeyFile *file = g_key_file_new();
   for (size_t i = 0; i < cv_binding_count; i++) {
      const rr_audio_cv_binding_t *b = &cv_bindings[i].edge;
      char group[32];
      g_snprintf(group, sizeof(group), "edge.%u", (unsigned)i);
      g_key_file_set_string(file, group, "source", b->source);
      g_key_file_set_string(file, group, "target", b->target);
      g_key_file_set_string(file, group, "element", b->element);
      g_key_file_set_string(file, group, "property", b->property);
      g_key_file_set_integer(file, group, "kind", b->kind);
      g_key_file_set_integer(file, group, "channel", b->channel);
   }
   char *data = g_key_file_to_data(file, NULL, NULL);
   rrclient_database_setting_set(RR_CV_BINDINGS_KEY, data);
   g_free(data);
   g_key_file_unref(file);
}
static void audio_cv_restore(void) {
   char *data = rrclient_database_setting_get(RR_CV_BINDINGS_KEY);
   GKeyFile *file = g_key_file_new();
   g_mutex_lock(&cv_bindings_lock);
   cv_binding_count = 0;
   if (data && g_key_file_load_from_data(file, data, -1, G_KEY_FILE_NONE, NULL)) {
      gsize count = 0;
      char **groups = g_key_file_get_groups(file, &count);
      for (gsize i = 0; i < count && cv_binding_count < RR_CV_BINDINGS_MAX; i++) {
         rr_audio_cv_binding_t b = {0};
         const char *keys[] = {"source", "target", "element", "property"};
         char *dst[] = {b.source, b.target, b.element, b.property};
         const size_t sizes[] = {sizeof(b.source), sizeof(b.target), sizeof(b.element), sizeof(b.property)};
         bool valid = true;
         for (unsigned j = 0; j < G_N_ELEMENTS(keys); j++) {
            char *v = g_key_file_get_string(file, groups[i], keys[j], NULL);
            if (!v || strlen(v) >= sizes[j]) valid = false;
            else g_strlcpy(dst[j], v, sizes[j]);
            g_free(v);
         }
         b.kind = g_key_file_get_integer(file, groups[i], "kind", NULL);
         b.channel = g_key_file_get_integer(file, groups[i], "channel", NULL);
         if (!valid || !cv_binding_valid(&b)) continue;
         size_t k = 0;
         while (k < cv_binding_count && !cv_same_destination(&cv_bindings[k].edge, &b)) k++;
         if (k == cv_binding_count) cv_binding_count++;
         cv_bindings[k] = (rr_cv_runtime_t){.edge=b};
      }
      g_strfreev(groups);
   }
   g_mutex_unlock(&cv_bindings_lock);
   g_free(data);
   g_key_file_unref(file);
}
static void audio_cv_tick(void) {
   static gint64 next_us;
   gint64 now = g_get_monotonic_time();
   if (now < next_us) return;
   next_us = now + 50000;
   /* Core owns the registry. Do not hold the copy mutex across engine or
    * plugin operations; GTK only reads the edge records. */
   for (size_t i = 0; i < cv_binding_count; i++) {
      rr_cv_runtime_t *r = &cv_bindings[i];
      const rr_audio_cv_binding_t *b = &r->edge;
      double value = 0.;
      if (!audio_numeric_source_value(b->source, &value) || !isfinite(value)) {
         r->applied = false;
         continue;
      }
      if (b->kind != RR_AUDIO_CONTROL_EFFECT_PARAMETER) value = CLAMP(value, -60., 12.);
      if (now < r->retry_us) continue;
      rr_audio_control_request_t req = {.kind=b->kind, .channel=b->channel, .gain_db=value};
      g_strlcpy(req.stream, b->target, sizeof(req.stream));
      g_strlcpy(req.element, b->element, sizeof(req.element));
      g_strlcpy(req.property, b->property, sizeof(req.property));
      if (b->kind == RR_AUDIO_CONTROL_EFFECT_PARAMETER) {
         char host[64] = {0}, stage[128] = {0};
         if (!audio_lv2_property_target(b->target, b->element, host, sizeof(host), stage, sizeof(stage))) {
            r->retry_us = now + G_TIME_SPAN_SECOND;
            continue;
         }
         if (r->applied && r->last == value && !strcmp(r->worker, host) && !strcmp(r->stage, stage)) continue;
         if (!fwdsp_processor_set_property(host, stage, b->property, value)) {
            r->applied = false;
            r->retry_us = now + 2 * G_TIME_SPAN_SECOND;
            continue;
         }
         g_strlcpy(r->worker, host, sizeof(r->worker));
         g_strlcpy(r->stage, stage, sizeof(r->stage));
      } else {
         if (r->applied && r->last == value) continue;
         audio_control_request(&(rr_event_message_t){.payload=&req,.length=sizeof(req)}, NULL);
      }
      r->last = value;
      r->applied = true;
   }
}
static void audio_cv_binding_request(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || message->length != sizeof(rr_cv_edit_t) || !message->payload) return;
   const rr_cv_edit_t *edit = message->payload;
   const rr_audio_cv_binding_t *b = &edit->edge;
   if (edit->action != 'D' && !cv_binding_valid(b)) return;
   if (!memchr(b->source, 0, sizeof(b->source)) || !b->source[0]) return;
   bool changed = false;
   g_mutex_lock(&cv_bindings_lock);
   if (edit->action == 'B') {
      size_t i = 0;
      while (i < cv_binding_count && !cv_same_destination(&cv_bindings[i].edge, b)) i++;
      if (i < RR_CV_BINDINGS_MAX) {
         if (i == cv_binding_count) cv_binding_count++;
         cv_bindings[i] = (rr_cv_runtime_t){.edge=*b};
         changed = true;
      }
   } else if (edit->action == 'U' || edit->action == 'D') {
      for (size_t i = 0; i < cv_binding_count;) {
         if (!strcmp(cv_bindings[i].edge.source, b->source) &&
             (edit->action == 'D' || cv_same_destination(&cv_bindings[i].edge, b))) {
            memmove(&cv_bindings[i], &cv_bindings[i+1], (cv_binding_count-i-1)*sizeof(cv_bindings[0]));
            cv_binding_count--;
            changed = true;
         } else i++;
      }
   }
   g_mutex_unlock(&cv_bindings_lock);
   if (changed) {
      audio_cv_save();
      audio_cv_tick();
      event_emit("client.audio.route.changed", NULL, NULL);
   }
}
void audio_request_cv_binding(const rr_audio_cv_binding_t *binding, bool connect) {
   if (!cv_binding_valid(binding)) return;
   rr_cv_edit_t edit = {.edge=*binding,.action=connect ? 'B' : 'U'};
   event_emit_message(&(rr_event_message_t){.name=RR_CV_BINDING_EVENT,.payload=&edit,.length=sizeof(edit)});
}
void audio_request_cv_forget_source(const char *source) {
   if (!source || !*source || strlen(source) >= sizeof(((rr_cv_edit_t *)0)->edge.source)) return;
   rr_cv_edit_t edit = {.action='D'};
   g_strlcpy(edit.edge.source, source, sizeof(edit.edge.source));
   event_emit_message(&(rr_event_message_t){.name=RR_CV_BINDING_EVENT,.payload=&edit,.length=sizeof(edit)});
}
static void audio_submit_control(const rr_audio_control_request_t *req) {
   rr_event_message_t message = {.name = RRCLIENT_AUDIO_CONTROL_REQUEST, .payload = req, .length = sizeof(*req)};
   event_emit_message(&message);
}

void audio_request_device_mixer_rate(const char *sink_id, unsigned rate) {
   if (!sink_id || !*sink_id || strlen(sink_id) >= 64 || (rate != 16000 && rate != 44100 && rate != 48000)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_DEVICE_MIXER, .output = 'A', .percent = (int)rate};
   g_strlcpy(req.stream, sink_id, sizeof(req.stream));
   audio_submit_control(&req);
}
void audio_request_device_mixer(const char *sink_id, const char *source, char action) {
   if (!sink_id || !*sink_id || strlen(sink_id) >= 64 || (source && strlen(source) >= 96) || !strchr("ADLRSMH", action)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_DEVICE_MIXER, .output = action};
   g_strlcpy(req.stream, sink_id, sizeof(req.stream));
   if (source) {
      g_strlcpy(req.element, source, sizeof(req.element));
   }
   audio_submit_control(&req);
}
void audio_request_mic_tx_channel(unsigned channel, bool connect) {
   if (channel > 1) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_MIC_TX_CHANNEL, .channel = channel, .percent = connect ? 1 : 0};
   audio_submit_control(&req);
}

void audio_request_mic_tx_route(const char *rx_uuid) {
   if (!rx_uuid || !*rx_uuid || strlen(rx_uuid) >= 64) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_MIC_TX_ROUTE};
   g_strlcpy(req.stream, rx_uuid, sizeof(req.stream));
   audio_submit_control(&req);
}

void audio_request_rx_volume(int percent) {
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_MASTER, .percent = percent};
   audio_submit_control(&req);
}

void audio_request_rx_channel_volume(unsigned channel, int percent) {
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_EAR, .channel = channel, .percent = percent};
   audio_submit_control(&req);
}

void audio_request_rx_input_gain(const char *id, unsigned channel, double gain_db) {
   if (!id || channel > 1 || !isfinite(gain_db)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_INPUT_GAIN, .channel = channel, .gain_db = gain_db};
   g_strlcpy(req.stream, id, sizeof(req.stream));
   audio_submit_control(&req);
}

void audio_request_port_gain(const char *id, unsigned channel, double db) {
   if (!id || channel > 1 || !isfinite(db) ||
       (strcmp(id, "local.mix.rx.lq") &&
        strcmp(id, "local.mix.tx.lq") &&
        strcmp(id, "local.mix.rx.hq") &&
        strcmp(id, "local.dsp0.speaker.hq") &&
        !rr_client_is_speaker_mixer(id) &&
        !(g_str_has_prefix(id, "local.dsp") &&
          g_str_has_suffix(id, ".speaker.hq")))) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_PORT_GAIN, .channel = channel, .gain_db = db};
   g_strlcpy(req.stream, id, sizeof(req.stream));
   audio_submit_control(&req);
}

void audio_request_effect_parameter(const char *processor, const char *element, const char *property, double value) {
   if (!processor || !element || !property || !*processor || !*element || !*property || !isfinite(value) ||
       strlen(processor) >= sizeof(((rr_audio_control_request_t *)0)->stream) || strlen(element) >= sizeof(((rr_audio_control_request_t *)0)->element) ||
       strlen(property) >= sizeof(((rr_audio_control_request_t *)0)->property)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_EFFECT_PARAMETER, .gain_db = value};
   g_strlcpy(req.stream, processor, sizeof(req.stream));
   g_strlcpy(req.element, element, sizeof(req.element));
   g_strlcpy(req.property, property, sizeof(req.property));
   audio_submit_control(&req);
}

void audio_request_effect_string(const char *processor, const char *element, const char *property, const char *value) {
   if (!processor || !*processor || !element || !*element || !property || !*property || !value ||
       strlen(processor) >= sizeof(((rr_audio_control_request_t *)0)->stream) || strlen(element) >= sizeof(((rr_audio_control_request_t *)0)->element) ||
       strlen(property) >= sizeof(((rr_audio_control_request_t *)0)->property) || strlen(value) >= sizeof(((rr_audio_control_request_t *)0)->string_value)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_EFFECT_STRING};
   g_strlcpy(req.stream, processor, sizeof(req.stream));
   g_strlcpy(req.element, element, sizeof(req.element));
   g_strlcpy(req.property, property, sizeof(req.property));
   g_strlcpy(req.string_value, value, sizeof(req.string_value));
   audio_submit_control(&req);
}

void audio_request_rx_stream_route(const char *id, char output) {
   if (!id || strlen(id) >= sizeof(((rr_audio_control_request_t *)0)->stream)) {
      return;
   }
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_STREAM, .output = output};
   g_strlcpy(req.stream, id, sizeof(req.stream));
   audio_submit_control(&req);
}

void audio_request_room_route(const char *profile, const char *room, char output) {
   if (!profile || !*profile || strlen(profile) >= sizeof(((rr_audio_control_request_t *)0)->server_profile) ||
       !room || !*room || strlen(room) >= sizeof(((rr_audio_control_request_t *)0)->room_name) ||
       !output || !strchr("LRSM", output))
      return;
   rr_audio_control_request_t req = {.kind = RR_AUDIO_CONTROL_ROOM_ROUTE, .output = output};
   g_strlcpy(req.server_profile, profile, sizeof(req.server_profile));
   g_strlcpy(req.room_name, room, sizeof(req.room_name));
   audio_submit_control(&req);
}

/* Oscillator registration belongs with the implementation, not scripting. */
static rr_block_property_registration_t *osc_property_registration;
static bool oscillator_property_resolve(const char *id,void *user,rr_block_property_binding_t *out) {
   (void)user;
   if(!osc_property_slot(id)) return false;
   *out=(rr_block_property_binding_t){.provider=&rr_audio_oscillator_property_provider};
   return true;
}
#include "audio.midi.inc"

bool audio_init(void) {
   if(!osc_property_registration)
      osc_property_registration=rr_block_property_register(oscillator_property_resolve,NULL);
   /* Lock exists before any capture callback or graph publication. */
   static bool mute_registry_initialized;
   if (!mute_registry_initialized) {
      g_mutex_init(&audio_graph_mute_lock);
      audio_graph_muted_sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      audio_graph_talkback_muted_sources =
         g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      mute_registry_initialized = true;
   }
   /* Keep typed logic gates synchronized with DETECT/CV even when no
    * routing or talking-status event occurs. This source belongs to the
    * core context and never executes on an audio worker thread. */
   static GSource *logic_gate_poll_source;
   if(!logic_gate_poll_source) {
      logic_gate_poll_source=g_timeout_source_new(20);
      g_source_set_callback(logic_gate_poll_source,
         audio_logic_gate_poll_tick,NULL,NULL);
      g_source_attach(logic_gate_poll_source,rrclient_core_context());
   }
   g_atomic_int_set(&audio_talkback_opt_out,
                    !cfg_get_bool("audio.hear-own-transmissions", true));
   memset(osc_bus, 0, sizeof(osc_bus));
   memset(oscillator_configs, 0, sizeof(oscillator_configs));
   memset(osc_control_bindings, 0, sizeof(osc_control_bindings));
   memset(osc_numeric, 0, sizeof(osc_numeric));
   audio_osc_control_restore();
   audio_cv_restore();
   event_on_message_domain_token(RRCLIENT_AUDIO_GATE_PCM_BIND,
      audio_logic_gate_bind_core,NULL,"core");
   audio_mic_rate_binding_restore();
   audio_tx_transport_bind_restore();
   audio_iq_restore();
   event_on_message_domain_token(RRCLIENT_AUDIO_MIC_RATE_BIND,
                                  audio_mic_rate_bind_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_TX_HQ_MIC_BIND,
                                  audio_tx_hq_mic_bind_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_DEVICE_RATE_BIND,
                                  audio_device_rate_bind_core, NULL, "core");
   /* An independent source bank must not depend on speaker playback,
    * audio devices or an active TX pipeline. 16k is the initial modem rate. */
   if (!osc_engine) {
      osc_engine = rr_audio_engine_new(NULL, NULL);
   }
   if (osc_engine) {
      for (unsigned slot = 1; slot <= RR_AUDIO_OSC_MAX; slot++) {
         char key[80];
         g_snprintf(key, sizeof(key), "audio.osc.%u", slot);
         char *saved = rrclient_database_setting_get(key);
         rr_audio_osc_config_t cfg = {.active = true};
         if (saved && sscanf(saved, "%lf,%lf,%u,%c", &cfg.frequency_hz, &cfg.level_db, &cfg.waveform, &cfg.route) == 4) {
            cfg.route = 'M';
            if (rr_audio_engine_osc_set(osc_engine, slot, &cfg)) {
               oscillator_configs[slot - 1] = cfg;
            }
         }
         g_free(saved);
         for (unsigned p = 0; p < 3; p++) {
            const char *name = p == 0 ? "frequency" : p == 1 ? "level" : "waveform";
            char binding_key[96];
            g_snprintf(binding_key, sizeof(binding_key), "audio.osc.%u.control.%s", slot, name);
            char *src = rrclient_database_setting_get(binding_key);
            if (src && audio_osc_control_source(src)) {
               g_strlcpy(osc_control_bindings[slot - 1][p], src, 64);
            }
            g_free(src);
         }
         /* Persisted numeric sources win immediately after restart, without
          * requiring a new script event or opening the Properties dialog. */
         audio_osc_apply_controls(slot);
      }
   }
   /* Restore only the explicitly patched mixer channels. Old rig-specific
    * target selectors never manufacture routing edges on startup. */
   char *saved_channels = rrclient_database_setting_get("audio.tx.mic.channels");
   mic_tx_channels = saved_channels && saved_channels[0] && !saved_channels[1] &&
                     strchr("MLRS", saved_channels[0]) ? saved_channels[0] : 'M';
   g_free(saved_channels);
   // RX audio is routed by the frame header (stream id + codec) via the
   // full-frame event; see audio_full_frame_cb. The legacy payload-only
   // media.frame.audio event is deliberately not consumed: a frame would
   // otherwise be decoded twice (both events fire per packet).
   event_on_binary(RR_AUDIO_FRAME_EVENT, audio_full_frame_cb, NULL);
   event_on("client.audio.voice.changed", audio_voice_demand, NULL);
   event_on("client.audio.roomvoice.changed", audio_roomvoice_demand, NULL);
   event_on("client.audio.roomvoice.hq.changed", audio_roomvoice_hq_demand, NULL);
   event_on("client.audio.roomvoice.talking", audio_source_mute_talking_changed, NULL);
   audio_chat_ptt_restore();
   audio_chat_capture_restore();
   rrclient_roomvoice_init();
   event_on_binary(IRC_AUDIO_PCM_EVENT, dcc_pcm, NULL);
   event_on(IRC_AUDIO_CLOSED_EVENT, dcc_closed, NULL);
   event_on("media.quality-hint", audio_quality_hint, NULL);
   event_on("ws.msg.media", audio_feedback, NULL);

   if (!lv2_effect_ready) {
      g_mutex_init(&lv2_effect_lock);
      lv2_effect_ready = TRUE;
   }
   event_on_message_domain_token(RR_SCRIPT_AUDIO_PORT_EVENT, script_pcm_port_event, NULL, "core");
   event_on_message_domain_token(RR_SCRIPT_AUDIO_PCM_EVENT, script_pcm_sample_event, NULL, "core");
   event_on_message_domain_token(RR_SCRIPT_AUDIO_ROUTE_EVENT, script_pcm_route_event, NULL, "core");
   rrscript_audio_foreach(script_pcm_restore, NULL);
   event_on_message_domain_token(RRCLIENT_AUDIO_OSC_REQUEST, audio_osc_request, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_IQ_REQUEST, audio_iq_request_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_OSC_CONTROL_REQUEST, audio_osc_control_request, NULL, "core");
   audio_midi_start();
   event_on_message_domain_token(RRCLIENT_AUDIO_EFFECT_REQUEST, audio_lv2_request, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_CONTROL_REQUEST, audio_control_request, NULL, "core");
   event_on_message_domain_token(RR_CV_BINDING_EVENT, audio_cv_binding_request, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_SOURCE_MUTE_BIND, audio_source_mute_bind_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_TALKBACK_PREFERENCE,
                                 audio_talkback_preference_apply, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_CHAT_SOURCE_BIND, audio_chat_capture_source_bind_core, NULL, "core");
   event_on_message_domain_token(RR_ROOMVOICE_TX_BIND_EVENT, audio_voice_tx_bind_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_MIC_CALL_SOURCE_BIND, audio_mic_call_capture_source_bind_core, NULL, "core");
   audio_mic_call_capture_restore();
   event_on_message_domain_token(RRCLIENT_AUDIO_CHAT_PTT_BIND, audio_chat_ptt_bind_core, NULL, "core");
   event_on_message_domain_token("client.audio.ui.bell", audio_ui_bell_event, NULL, "core");
   event_on_message_domain_token("client.audio.ui.sound", audio_ui_named_event, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_SNAPSHOT_REQUEST, audio_snapshot_request, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_DEVICES_APPLY, audio_devices_apply_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AUDIO_CAPTURE_ENABLE,
                                 audio_capture_enable_core, NULL, "core");
   event_on_message_domain_token("client.audio.route.changed", audio_modem_capture_changed, NULL, "core");
   event_on_message_domain_token("client.audio.route.changed", audio_recording_route_changed, NULL, "core");
   event_on_message_domain_token(RRCLIENT_AF_SPECTRUM_REQUEST, audio_af_spectrum_request, NULL, "core");
   rr_local_modem_init();
   if (!osc_pump_source) {
      osc_pump_source = g_timeout_source_new(20);
      g_source_set_callback(osc_pump_source, audio_osc_pump, NULL, NULL);
      g_source_attach(osc_pump_source, rrclient_core_context());
   }

   /* fwdsp's encoded-output callbacks inspect the currently selected media
    * connection and submit frames to its socket. Those objects are owned by
    * the rrclient core context, not GLib's default main/GTK context.
    * Without this assignment, the fwdsp fd reactor can invoke TX callbacks
    * off-core, where rrclient_connection_context() has no active connection:
    * correctly mixed and encoded TX audio then disappears silently. */
   fwdsp_set_reactor_context(rrclient_core_context());
    /* Only named encoders can publish to an explicit transport. */
    fwdsp_set_encoded_output_callback(NULL, NULL);
   fwdsp_set_named_encoded_output_callback(audio_vrig_encoded, NULL);

   /* Initialize the shared codec registry before arming the 20 ms room-TX
    * poller. A negotiated room may be ready to prewarm its encoder as soon
    * as the core context starts dispatching. */
   if (fwdsp_init()) {
      Log(LOG_CRIT, "audio",
          "Unable to initialize fwdsp manager for client audio; "
          "TX encoders cannot start. Check the fwdsp installation and config.");

      return true;
   }
   rr_roomtx_init();
   audio_graph_devices_reload();
   Log(LOG_INFO, "audio", "fwdsp manager initialized; starting client audio endpoints (playback=%s, capture=%s)",
       "Pulse/PipeWire default",
       audio_graph_default_capture() ? audio_graph_default_capture() : "(unset)");

   /* Apply saved physical card configurations before opening the first
    * capture/playback worker. The active channel map is rediscovered by
    * libpulse; a requested surround mode is not assumed to have succeeded. */
   unsigned profiles_changed = 0, profiles_failed = 0;
   rr_audio_pulse_restore_profiles(cfg_get, &profiles_changed, &profiles_failed);
   if (profiles_changed || profiles_failed) {
      Log(profiles_failed ? LOG_WARN : LOG_INFO, "audio.device", "Pulse card profiles on startup: %u changed, %u failed", profiles_changed, profiles_failed);
   }
   g_atomic_int_set(&native_speaker_volume, CLAMP(cfg_get_int("audio.volume.rx", 30), 0, 100));
   /* An explicit saved disconnect always wins, even in default mode. */
   const bool speaker_wired = audio_primary_playback_restore();
   g_mutex_init(&rx_sink_lock);
   bool mic_ok = audio_client_capture_start();
   bool speaker_ok = speaker_wired &&
      audio_primary_playback_enabled() && audio_client_playback_start();
   audio_extra_start();

   /* TX capture and RX playback are independent. Failure to open a microphone must never disable received audio or its sound card. A failed speaker endpoint
    * starts with fd=-1 and is retried by the core maintenance timer while the mixing engines keep running. */
   if (!mic_ok) {
      Log(LOG_WARN, "audio.tx", "Microphone capture unavailable; RX playback remains enabled");
   }

   if (!audio_primary_playback_enabled()) {
      Log(LOG_INFO, "audio.playback",
          "Selected playback-device blocks own the sinks; Pulse default dsp0 is disabled");
   } else if (!speaker_wired) {
      Log(LOG_INFO, "audio.playback",
          "Primary speaker dsp0 is disconnected in Local Routing. "
          "Wire local.mix.rx.hq -> local.dsp0.speaker.hq to enable playback.");
   } else if (!speaker_ok) {
      Log(LOG_WARN, "audio.playback",
          "Primary speaker has an explicit HQ wire but the selected device '%s' could not open. "
          "Check Config > Audio Devices, Pulse/ALSA availability and device permissions; RX engine continues.",
          "Pulse/PipeWire default");
   }

   if (speaker_ok && !primary_playback_device.native_endpoint) {
      fwdsp_processor_setvol("local.dsp0.speaker.hq", cfg_get_int("audio.volume.rx", 30));
   }
   rx_channel_volume[0] = CLAMP(cfg_get_int("audio.volume.rx.left", 100), 0, 100);
   rx_channel_volume[1] = CLAMP(cfg_get_int("audio.volume.rx.right", 100), 0, 100);
   rx_sink_set_fd(speaker_ok && !primary_playback_device.native_endpoint ? fwdsp_processor_dup_input("local.dsp0.speaker.hq") : -1);
   /* Start the final sound-card bus first. The 16 kHz radio/AF bus feeds a single stereo 16->HQ converter at its input. HQ demodulators are admitted directly
    * to this bus without first losing bandwidth at 16k. */
   active_hq_output_rate = audio_hq_output_rate();
   hq_engine = rr_audio_engine_new_rate(active_hq_output_rate, rx_sink_output, NULL);
   const rr_pcm_stream_format_t low_bus_format = {16000, 2, RR_PCM_S16LE};
   /* New graphs auto-wire the one 16k/HQ boundary. The saved edge is
    * authoritative after that, including an intentional disconnection. */
   char *saved_bridge = rrclient_database_setting_get(RX16_HQ_EDGE_KEY);
   const bool bridge_connected = !saved_bridge ||
      (!g_ascii_strcasecmp(saved_bridge, "true") || !strcmp(saved_bridge, "1"));
   g_free(saved_bridge);
   g_atomic_int_set(&rx16_hq_edge_connected, bridge_connected);
   char *mic_route_saved = rrclient_database_setting_get(PRIMARY_MIC_HQ_ROUTE_KEY);
   g_atomic_int_set(&primary_mic_hq_route,
      mic_route_saved && strlen(mic_route_saved) == 1 &&
      strchr("LRSM", mic_route_saved[0]) ? mic_route_saved[0] : 'M');
   g_free(mic_route_saved);
   if (primary_mic_hq_route != 'M' &&
       audio_hq_capture_rate() != active_hq_output_rate) {
      Log(LOG_WARN, "audio.routing",
          "Saved microphone-to-HQ cable disabled: native capture=%u Hz, HQ mixer=%u Hz; explicit resampler required",
          audio_hq_capture_rate(), active_hq_output_rate);
      g_atomic_int_set(&primary_mic_hq_route, 'M');
      (void)rrclient_database_setting_set(PRIMARY_MIC_HQ_ROUTE_KEY, "M");
   }
   const rr_pcm_stream_format_t mic_hq_format = {audio_hq_capture_rate(), audio_primary_mic_width(), RR_PCM_S16LE};
   bool hq_ok = hq_engine &&
      rr_audio_engine_add_stream_format(hq_engine, HQ_BUS_LEGACY_ID, &low_bus_format) &&
      rr_audio_engine_route(hq_engine, HQ_BUS_LEGACY_ID, bridge_connected ? 'S' : 'M') &&
      rr_audio_engine_add_stream_format(hq_engine, "local.dsp0.mic.hq", &mic_hq_format) &&
      rr_audio_engine_route(hq_engine, "local.dsp0.mic.hq",
                            (char)g_atomic_int_get(&primary_mic_hq_route)) &&
      rr_audio_engine_start(hq_engine);

   if (hq_ok) {
      rx_engine = rr_audio_engine_new(rx_low_bus_output, NULL);
   }

   if (!hq_ok || !rx_engine || !rr_audio_engine_start(rx_engine)) {
      Log(LOG_CRIT, "audio", "Unable to start 16 kHz and HQ client mixing buses");

      if (rx_engine) {
         rr_audio_engine_free(rx_engine);
         rx_engine = NULL;
      }

      if (hq_engine) {
         rr_audio_engine_free(hq_engine);
         hq_engine = NULL;
      }
      audio_primary_native_playback_stop();
      rx_sink_set_fd(-1);
      audio_extra_stop();
      g_mutex_clear(&rx_sink_lock);
      if (primary_capture_device.modem_hq_started) {
         if (primary_native_hq) {
            rr_audio_host_endpoint_close(primary_native_hq);
            primary_native_hq = NULL;
         } else {
            fwdsp_processor_stop("local.dsp0.mic.hq");
         }
         primary_capture_device.modem_hq_started = false;
      }
      audio_primary_native_capture_stop();
      fwdsp_processor_stop("local.dsp0.mic.lq");
      primary_capture_device.started = false;
      audio_mic_src16_release();
      fwdsp_processor_stop("local.dsp0.speaker.hq");

      return true;
   }
    /* Independent TX mixers publish only to explicitly wired room transports. */
   /* Dedicated voice-channel speaker mix and explicit graph output to HQ.
    * The output is disconnected until wired to local.mix.rx.hq. */
   const rr_pcm_stream_format_t chat_format = {48000, 2, RR_PCM_S16LE};
   if (hq_engine && rr_audio_engine_add_stream_format(hq_engine, "local.chat.mix", &chat_format)) {
      char *saved_chat_route = rrclient_database_setting_get("audio.graph.local.chat.mix.route");
      chat_mix_route = saved_chat_route && strlen(saved_chat_route) == 1 &&
                       strchr("LRSM", saved_chat_route[0]) ?
                       saved_chat_route[0] : 'M';
      g_free(saved_chat_route);
      rr_audio_engine_route(hq_engine, "local.chat.mix", chat_mix_route);
      g_atomic_int_set(&chat_mix_output_connected, chat_mix_route != 'M');
      chat_engine = rr_audio_engine_new_rate(48000, audio_chat_mix_output, NULL);
      if (chat_engine && !rr_audio_engine_start(chat_engine)) {
         rr_audio_engine_free(chat_engine);
         chat_engine = NULL;
      }
   }
   if (!chat_engine)
      Log(LOG_WARN, "audio.chat", "Independent local.chat.mix PCM mixer unavailable");
   tx_engine = rr_audio_engine_new_rate_channels(16000, tx_mix_output, NULL);
   const rr_pcm_stream_format_t mic_lq_format = {16000, audio_primary_mic_width(), RR_PCM_S16LE};
   gboolean tx_ok = tx_engine && rr_audio_engine_add_stream_format(tx_engine, "local.dsp0.mic.lq", &mic_lq_format);
   /* Modem workers produce 16 kHz mono S16LE; the mixer resamples when
    * its output clock differs instead of requiring a manual converter. */
   const rr_pcm_stream_format_t modem_format = {16000, 1, RR_PCM_S16LE};
   for (unsigned i = 0; tx_ok && i < extra_audio_count; i++) {
      rr_client_audio_device_t *ep = &extra_audio[i];
      if (!ep->capture) {
         continue;
      }
      /* A selected microphone can be patched later: register its TX input
       * even when capture fwdsp is intentionally dormant at startup. */
      tx_ok = rr_audio_engine_add_stream_format(tx_engine, ep->id, &modem_format);
   }
   for (unsigned slot = 1; tx_ok && slot <= RR_LOCAL_MODEM_MAX; slot++) {
      char id[32];
      g_snprintf(id, sizeof(id), "modem%u.tx", slot);
      tx_ok = rr_audio_engine_add_stream_format(tx_engine, id, &modem_format);
   }

   if (tx_ok) {
      rr_audio_engine_route(tx_engine, "local.dsp0.mic.lq", mic_tx_channels);
      for (unsigned i = 0; i < extra_audio_count; i++) {
         rr_client_audio_device_t *ep = &extra_audio[i];
         if (ep->capture) {
            rr_audio_engine_route(tx_engine, ep->id, mic_route_from_mask(g_atomic_int_get(&ep->route_mask)));
         }
      }

      for (unsigned slot = 1; slot <= RR_LOCAL_MODEM_MAX; slot++) {
         char id[32];
         g_snprintf(id, sizeof(id), "modem%u.tx", slot);
         rr_audio_engine_route(tx_engine, id, 'M');
      }

      tx_ok = rr_audio_engine_start(tx_engine);
   }

   /* HQ is an independent TX clock, never the RX speaker mixer. The only
    * rate conversion is at its own transport's final encoder boundary. */
   tx_hq_rate = audio_hq_capture_rate();
   if (tx_hq_rate != 44100 && tx_hq_rate != 48000)
      tx_hq_rate = 48000;
   tx_hq_engine = rr_audio_engine_new_rate_channels(tx_hq_rate, tx_hq_mix_output, NULL);
   const rr_pcm_stream_format_t tx_hq_format = {tx_hq_rate, audio_primary_mic_width(), RR_PCM_S16LE};
    if (!tx_hq_engine ||
       !rr_audio_engine_add_stream_format(tx_hq_engine, "local.dsp0.mic.hq", &tx_hq_format) ||
       !rr_audio_engine_route(tx_hq_engine, "local.dsp0.mic.hq",
                              mic_route_from_mask((unsigned)g_atomic_int_get(&tx_hq_mic_connected))) ||
       !rr_audio_engine_start(tx_hq_engine)) {
      if (tx_hq_engine) rr_audio_engine_free(tx_hq_engine);
      tx_hq_engine = NULL;
      Log(LOG_WARN, "audio.tx", "HQ TX mixer unavailable; LQ TX remains enabled");
   }
    if (!tx_ok) {
      Log(LOG_WARN, "audio.tx", "TX mixer unavailable; RX playback remains enabled");

      if (tx_engine) {
         rr_audio_engine_free(tx_engine);
         tx_engine = NULL;
      }

   }
   /* UI sounds may be deliberately patched into TX AUDIO, never PTT. */
   if (tx_engine) {
      const rr_pcm_stream_format_t ui_tx_format={16000,1,RR_PCM_S16LE};
      if (rr_audio_engine_add_stream_format(tx_engine,UI_SOUNDS_ID,&ui_tx_format)) {
         char *saved=rrclient_database_setting_get("audio.graph.local.ui.sounds.tx.route");
         ui_sounds_tx_route=saved && strlen(saved)==1 && strchr("LRSM",saved[0]) ?
            saved[0] : 'M';
         g_free(saved);
         rr_audio_engine_route(tx_engine,UI_SOUNDS_ID,ui_sounds_tx_route);
      }
   }
   audio_input_gain_load(hq_engine, HQ_BUS_LEGACY_ID);
   rr_audio_engine_set_pre_gain_tap(rx_engine, rx_analysis_output, NULL);
   /* Every PCM producer is named; beta builds do not restore the
    * retired pooled decoder route. */
   const rr_pcm_stream_format_t decoder_format={16000,2,RR_PCM_S16LE};
   const rr_pcm_stream_format_t ui_format={16000,1,RR_PCM_S16LE};
   rr_audio_engine_add_stream_format(rx_engine,DECODER_RX_ID,&decoder_format);
   rr_audio_engine_add_stream_format(rx_engine,UI_SOUNDS_ID,&ui_format);
   G_LOCK(ui_sounds_hq_src);
   rr_pcm_resampler_free(ui_sounds_hq_src);
   ui_sounds_hq_src=rr_pcm_resampler_new(16000,active_hq_output_rate);
   G_UNLOCK(ui_sounds_hq_src);
   const rr_pcm_stream_format_t ui_hq_format={active_hq_output_rate,1,RR_PCM_S16LE};
   rr_audio_engine_add_stream_format(hq_engine,UI_SOUNDS_HQ_ID,&ui_hq_format);
   /* The first restore ran before runtime stream registration. Revalidate
    * saved UI-sound and other built-in chat sources now that they exist. */
   audio_chat_capture_restore();
   const char *sources[]={DECODER_RX_ID,UI_SOUNDS_ID,UI_SOUNDS_HQ_ID};
   char *routes[]={&decoder_rx_route,&ui_sounds_route,&ui_sounds_hq_route};
   for (unsigned i=0;i<G_N_ELEMENTS(sources);i++) {
      char *key=g_strdup_printf("audio.graph.%s.route",sources[i]);
      char *value=rrclient_database_setting_get(key);
      *routes[i]=value && strlen(value)==1 && strchr("LRSM",value[0]) ?
         value[0] : 'M';
      rr_audio_engine_route(i==2 ? hq_engine : rx_engine,sources[i],*routes[i]);
      g_free(value);
      g_free(key);
   }
   /* Create the permanent recording playback source before the graph's first snapshot; preserve user L/R routing across repeated Play actions. */
   rr_audio_engine_add_stream(rx_engine, RECORDING_PLAYBACK_L);
   rr_audio_engine_add_stream(rx_engine, RECORDING_PLAYBACK_R);
   if (hq_engine) {
      const rr_pcm_stream_format_t hq_playback = {audio_hq_rate_hz(), 2, RR_PCM_S16LE};
      rr_audio_engine_add_stream_format(hq_engine, RECORDING_PLAYBACK_HQ, &hq_playback);
      audio_input_gain_load(hq_engine, RECORDING_PLAYBACK_HQ);
   }
   char *saved_play_route = rrclient_database_setting_get("audio.graph.playback.route");

   if (saved_play_route && strlen(saved_play_route) == 1 && strchr("LRSM", saved_play_route[0])) {
      recording_playback_route = saved_play_route[0];
      recording_playback_hq_route = 'M'; /* preserve an existing explicit patch */
   }
   g_free(saved_play_route);
   char *saved_hq_route = rrclient_database_setting_get("audio.graph.playback.hq.route");
   if (saved_hq_route && strlen(saved_hq_route) == 1 && strchr("LRSM", saved_hq_route[0])) {
      recording_playback_hq_route = saved_hq_route[0];
   }
   g_free(saved_hq_route);
   if (!hq_engine && recording_playback_route == 'M') {
      recording_playback_route = 'S';
   }
   recording_playback_apply_route(false);
   audio_input_gain_load(rx_engine, RECORDING_PLAYBACK_L);
   audio_input_gain_load(rx_engine, RECORDING_PLAYBACK_R);
   /* Each recorded channel retains its trim even if sent to the other ear. */
   double left_db = rr_audio_engine_input_gain_get(rx_engine, RECORDING_PLAYBACK_L, 0);
   double right_db = rr_audio_engine_input_gain_get(rx_engine, RECORDING_PLAYBACK_R, 1);
   rr_audio_engine_input_gain(rx_engine, RECORDING_PLAYBACK_L, 1, left_db);
   rr_audio_engine_input_gain(rx_engine, RECORDING_PLAYBACK_R, 0, right_db);

   for (unsigned stage = 0; stage < 4; stage++) {
      for (unsigned ch = 0; ch < 2; ch++) {
         char *key = g_strdup_printf("audio.graph.port.%s.%c", stage == 3 ? "tx" : stage == 2 ? "sink" : stage == 1 ? "hq" : "mix", ch ? 'R' : 'L');
         char *saved = rrclient_database_setting_get(key);

         if (saved && *saved) {
            char *end = NULL;
            double db = g_ascii_strtod(saved, &end);

            if (end != saved && !*end) {
               if (stage == 2) {
                  g_mutex_lock(&rx_sink_lock);
                  hq_primary_gain_db[ch] = db;
                  hq_primary_gain_linear[ch] = pow(10., db / 20.);
                  g_mutex_unlock(&rx_sink_lock);
               } else
                  rr_audio_engine_port_gain(stage == 3 ? tx_engine :
                                           stage == 1 ? hq_engine : rx_engine,
                                           false, ch, db);
            }
         }
         g_free(saved);
         g_free(key);
      }
   }

   rr_audio_engine_gain(hq_engine, 0, rx_channel_volume[0]);
   rr_audio_engine_gain(hq_engine, 1, rx_channel_volume[1]);
   /* New engine lifetime gets a fresh set of diagnostic windows. */
   memset(&audio_diag_hq, 0, sizeof(audio_diag_hq));
   memset(&audio_diag_rx, 0, sizeof(audio_diag_rx));
   memset(&audio_diag_play, 0, sizeof(audio_diag_play));
   memset(&audio_diag_legacy, 0, sizeof(audio_diag_legacy));
   audio_diag_elapsed = 0;
   rx_diag_at = 0;
   rx_late_ticks = rx_late_max_us = rx_skipped_blocks = 0;
   rx_underrun_blocks = rx_underrun_samples = rx_overflow_samples = 0;
   rx_decoder_write_fail = rx_speaker_write_fail = rx_mixed_blocks = 0;
   GSource *maintenance = g_timeout_source_new_seconds(10);
   g_source_set_callback(maintenance, rx_engine_maintenance, NULL, NULL);
   g_source_attach(maintenance, rrclient_core_context());
   rx_maintenance_source = maintenance;
   audio_enabled = true;
   gst_active = true;
   rrclient_ic_runtime_start();
   if (!native_pcm_source) {
      native_pcm_source = g_timeout_source_new(10);
      g_source_set_callback(native_pcm_source, audio_native_pcm_tick, NULL, NULL);
      g_source_attach(native_pcm_source, rrclient_core_context());
   }
   audio_modem_capture_changed(NULL, NULL);
   rr_vrig_audio_init();
   rr_soundboard_init();
   rr_audio_utility_init();
   audio_lv2_restore();
   /* Restore only explicitly saved oscillator patches. Unpatched blocks
    * remain silent, even if they were enabled at the previous shutdown. */
   for (unsigned slot = 1; slot <= RR_AUDIO_OSC_MAX; slot++) {
      if (!oscillator_configs[slot - 1].active) {
         continue;
      }
      for (unsigned port = 0; port < 2; port++) {
         char key[80];
         g_snprintf(key, sizeof(key), "audio.osc.%u.%c.bus", slot, port ? 'Q' : 'I');
         char *dest = rrclient_database_setting_get(key);
         if (dest && *dest) {
            unsigned mask = !strcmp(dest, "local.mix.rx.lq")   ? 1
                            : !strcmp(dest, "local.mix.rx.hq") ? 2
                            : !strcmp(dest, "local.mix.tx.lq") ? 4
                                                      : (unsigned)g_ascii_strtoull(dest, NULL, 10);
            for (unsigned bus = 1; bus <= 3; bus++) {
               if (!(mask & (1u << (bus - 1)))) {
                  continue;
               }
               rr_audio_osc_request_t req = {.action = 'C', .slot = slot, .port = port};
               g_strlcpy(req.target, audio_osc_bus_name(bus), sizeof(req.target));
               if (!audio_osc_patch(&req)) {
                  Log(LOG_WARN, "audio.osc", "Could not restore oscillator %u.%c -> %s", slot, port ? 'Q' : 'I', req.target);
               }
            }
         }
         g_free(dest);
      }
   }
   /* These are mixing buses, not an unconditional hardware route. Device
    * endpoints come from the complete selected capture/playback lists. */
   Log(LOG_INFO, "audio", "Client PCM mixing buses ready: RX 16 kHz -> HQ %u Hz; TX 16 kHz. Empty playback list uses Pulse/PipeWire default; each selected speaker uses its independent graph block.",
       rr_audio_engine_sample_rate(hq_engine));
   {
      GPtrArray *choices = rr_audio_route_devices_collect(audio_graph_devices_list(true), audio_graph_devices_list(false),
                                                           audio_graph_default_capture(), NULL);
      unsigned cap = 0, play = 0, primary = 0;
      if (choices) {
         for (guint i = 0; i < choices->len; ++i) {
            const rr_audio_route_device_selection_t *choice = g_ptr_array_index(choices, i);
            cap += choice->capture ? 1u : 0u;
            play += choice->capture ? 0u : 1u;
            primary += choice->primary ? 1u : 0u;
            Log(LOG_INFO, "audio.device", "Selected %s endpoint: %s (%s)",
                choice->capture ? "capture" : "playback", choice->name,
                choice->primary ? "primary" : "secondary");
         }
         g_ptr_array_unref(choices);
      }
      Log(LOG_INFO, "audio.device", "Configured audio endpoints: capture=%u playback=%u primary=%u secondary=%u; primary playback=%s; primary capture=%s; secondary registered=%u",
          cap, play, primary, cap + play - primary,
          !speaker_wired ? "unwired" : speaker_ok ? "ready" : "unavailable",
          mic_ok ? "ready" : "unavailable", extra_audio_count);
   }

   return false;
}

bool audio_switch_codec(const char *codec, bool is_tx) {
   if (!codec || strlen(codec) != 4) {
      return true;
   }
   if (rr_audio_codec_is_hq(codec) && is_tx && tx_hq_rate != 48000) {
      Log(LOG_WARN, "audio.codec",
          "HQ codec %.4s requires a 48 kHz TX mixer; this host is %u Hz. Add an explicit rate converter.",
          codec, tx_hq_rate);
      return true;
   }

   char *active = is_tx ? tx_codec : rx_codec;

   if (active[0] != '\0' && strncmp(active, codec, 4) == 0) {
      return false;
   }

   char old_codec[5] = {0};

   if (active[0] != '\0') {
      memcpy(old_codec, active, sizeof(old_codec));
   }

   // Start the replacement first. fwdsp_codec_stop() destroys decoders
   // immediately, while encoders are retained for fwdsp.hangtime.
   if (fwdsp_init() || fwdsp_codec_start(codec, is_tx, NULL) < 0) {
      Log(LOG_WARN, "audio", "Unable to switch client fwdsp to %s.%s", codec, (is_tx ? "tx" : "rx"));

      return true;
   }

   if (!is_tx && !fwdsp_codec_set_pcm_callback(codec, NULL, client_rx_pcm, NULL)) {
      Log(LOG_WARN, "audio", "Unable to route decoded %s RX audio to local.dsp0.speaker.hq", codec);
      fwdsp_codec_stop_immediate(codec, false);

      return true;
   }

   memcpy(active, codec, 4);
   active[4] = '\0';


   if (cfg_get_bool(is_tx ? "fwdsp:recording.tx" : "fwdsp:recording.rx", false)) {
      const char *who = "radio";

      if (is_tx) {
         who = server_name ? get_server_property(server_name, "server.user") : NULL;
      }

      if (fwdsp_cmd_start_record_named(codec, is_tx, NULL, who && *who ? who : "unknown", is_tx)) {
         Log(LOG_WARN, "record", "Unable to start client %s recording", is_tx ? "tx" : "rx");
      }
   }

   if (old_codec[0] != '\0') {
      fwdsp_codec_stop(old_codec, is_tx);
   }

   if (is_tx) {
      audio_set_tx_volume(cfg_get_int("audio.volume.tx", 40));
   } else {
      audio_set_rx_volume(cfg_get_int("audio.volume.rx", 30));
   }

   Log(LOG_INFO, "audio", "Switched client fwdsp %s to %s", (is_tx ? "tx" : "rx"), active);

   return false;
}

bool audio_set_rx_channel_volume(unsigned channel, int percent) {
   if (channel > 1) {
      return true;
   }
   percent = CLAMP(percent, 0, 100);
   rx_channel_volume[channel] = percent;

   if (hq_engine) {
      rr_audio_engine_gain(hq_engine, channel, percent);
   }
   dict_add_int(cfg, channel ? "audio.volume.rx.right" : "audio.volume.rx.left", percent);

   return false;
}

bool audio_set_rx_volume(int percent) {
   if (percent < 0) {
      percent = 0;
   }

   if (percent > 100) {
      percent = 100;
   }

   dict_add_int(cfg, "audio.volume.rx", percent);
   g_atomic_int_set(&native_speaker_volume, percent);

   /* DCC voice is a graph mixer source, not a private fwdsp sink.
    * The HQ speaker gain below controls its playback with other sources. */

   return primary_playback_device.native_endpoint ? false : fwdsp_processor_setvol("local.dsp0.speaker.hq", percent);
}

bool audio_set_tx_volume(int percent) {
   if (percent < 0) {
      percent = 0;
   }

   if (percent > 100) {
      percent = 100;
   }

   dict_add_int(cfg, "audio.volume.tx", percent);

   if (tx_codec[0] == '\0') {
      return false;
   }

   return fwdsp_cmd_setvol(tx_codec, true, percent);
}

void audio_stop_codec(bool is_tx) {
   char *active = is_tx ? tx_codec : rx_codec;

   if (active[0]) {
      fwdsp_cmd_stop_record(active, is_tx, 0);
      fwdsp_codec_stop_immediate(active, is_tx);
      active[0] = '\0';
   }
}

void ws_audio_shutdown(void) {
   audio_midi_stop();
   rrclient_ic_runtime_stop();
   rr_vrig_audio_shutdown();
   rr_vrig_mix_shutdown();
   audio_gain_flush(NULL);
   if (osc_pump_source) {
      g_source_destroy(osc_pump_source);
      g_source_unref(osc_pump_source);
      osc_pump_source = NULL;
   }
   if (osc_engine) {
      rr_audio_engine_free(osc_engine);
      osc_engine = NULL;
   }
   rr_recordings_shutdown();

   /* audio_init() can fail before rx_sink_lock is initialized, and cleanup can be called more than once. Never clear an uninitialized mutex. */
   if (!audio_enabled) {
      return;
   }
   audio_enabled = false;

   for (unsigned slot = 1; slot <= RR_AUDIO_EFFECT_MAX; slot++) {
      audio_lv2_stop(slot, FALSE);
   }

   rr_soundboard_shutdown();
   rr_audio_utility_stop();
   rr_local_modem_shutdown();


   if (tx_engine) {
      rr_audio_engine_free(tx_engine);
      tx_engine = NULL;
   }
   if (tx_hq_engine) {
      rr_audio_engine_free(tx_hq_engine);
      tx_hq_engine = NULL;
   }
   fwdsp_set_encoded_output_callback(NULL, NULL);
   fwdsp_set_named_encoded_output_callback(NULL, NULL);
   rrclient_local_bridge_disconnect();
   rr_af_spectrum_shutdown();

   if (rx_maintenance_source) {
      g_source_destroy(rx_maintenance_source);
      g_source_unref(rx_maintenance_source);
      rx_maintenance_source = NULL;
   }
   if (native_pcm_source) {
      g_source_destroy(native_pcm_source);
      g_source_unref(native_pcm_source);
      native_pcm_source = NULL;
   }

   audio_voice_mixers_shutdown();
   rr_roomtx_shutdown();
   /* Stop the producer bus before the HQ consumer to prevent a callback attempting to enqueue into an already freed output engine. */
   g_atomic_int_set(&chat_mix_output_connected, 0);
   if (chat_engine) {
      rr_audio_engine_free(chat_engine);
      chat_engine = NULL;
   }
   g_clear_pointer(&chat_pcm_streams, g_hash_table_destroy);
   if (rx_engine) {
      rr_audio_engine_free(rx_engine);
      rx_engine = NULL;
   }

   G_LOCK(ui_sounds_hq_src);
   rr_pcm_resampler_free(ui_sounds_hq_src);
   ui_sounds_hq_src=NULL;
   G_UNLOCK(ui_sounds_hq_src);
   if (hq_engine) {
      rr_audio_engine_free(hq_engine);
      hq_engine = NULL;
   }
   audio_primary_native_playback_stop();
   rx_sink_set_fd(-1);
   g_mutex_clear(&rx_sink_lock);

   dcc_closed(NULL, NULL, NULL, NULL);
   while (rx_routes) {
      rx_route_t *route = rx_routes;
      rx_routes = route->next;
      fwdsp_codec_stop_channel_immediate(route->codec, false, route->identity);
      free(route);
   }
   audio_stop_codec(false);
   audio_stop_codec(true);
   audio_extra_stop();
   if (primary_capture_device.modem_hq_started) {
      if (primary_native_hq) {
         rr_audio_host_endpoint_close(primary_native_hq);
         primary_native_hq = NULL;
      } else {
         fwdsp_processor_stop("local.dsp0.mic.hq");
      }
      primary_capture_device.modem_hq_started = false;
   }
   audio_primary_native_capture_stop();
   fwdsp_processor_stop("local.dsp0.mic.lq");
   primary_capture_device.started = false;
   audio_mic_src16_release();
   fwdsp_processor_stop("local.dsp0.speaker.hq");
   audio_enabled = false;
   gst_active = false;
}

//
// Deal with a received audio frame (legacy payload-only entry point; the
// wire path is audio_full_frame_cb, which routes by stream id)
bool audio_process_frame(const char *data, size_t len) {
   audio_full_frame_payload(data, len);

   return false;
}

// Full-frame RX audio: route by the frame's own stream id, matching the
// same discipline as the GPS path (gps_frame). During a codec switch the
// channel table and the wire can disagree for a few frames; trusting the
// frame header instead of the table keeps old-codec frames out of the new
// decoder (corruption) and stops frames being fed to a torn-down decoder
// (post-NONE silence).
typedef struct {
   const void *data;
   size_t len;
} audio_frame_dispatch_t;

static void audio_full_frame_in_connection(void *userdata) {
   const audio_frame_dispatch_t *frame = userdata;
   audio_full_frame_payload(frame->data, frame->len);
}

static void audio_full_frame_cb(const char *event, const void *data, size_t len, rrconn_t *cptr, void *user) {
   (void)event;
   (void)user;
   /* An RX packet belongs to the connection that delivered it, not the
    * selected tab. The media channel table is swapped per connection;
    * resolve stream/codec and decoder only inside the sender's context. */
   audio_frame_dispatch_t frame = {.data = data, .len = len};
   if (cptr)
      rrclient_connection_dispatch(cptr, audio_full_frame_in_connection, &frame);
   else
      audio_full_frame_in_connection(&frame);
}

static void audio_full_frame_payload(const void *data, size_t len) {
   struct rr_binframe frame;

   if (rr_binframe_parse(data, len, &frame) || !frame.len) {
      return;
   }
   const char *codec = rrclient_media_rx_codec_for_stream(frame.hdr.stream, (const char *)frame.hdr.codec);

   if (!codec) {
      return;
   }

   const char *uuid = rrclient_media_rx_uuid_for_stream(frame.hdr.stream, (const char *)frame.hdr.codec);

   if (!uuid) {
      return;
   }
   rx_route_t *route = rx_routes;
   while (route && (route->connection != rrclient_connection_context() || strcmp(route->uuid, uuid))) {
      route = route->next;
   }

   if (!route || !fwdsp_find_channel_instance(codec, false, route->identity)) {
      // A decoder may have exited since the last subscription update.
      // Rebuild it without altering the subscription or any other channel.
      rrclient_media_sync_audio();
      route = rx_routes;
      while (route && (route->connection != rrclient_connection_context() || strcmp(route->uuid, uuid))) {
         route = route->next;
      }

      if (!route || !fwdsp_find_channel_instance(codec, false, route->identity)) {
         return;
      }
   }

   bool discontinuity = false;
   dict *feedback = NULL;

   if (rrclient_connection_context() && !rr_media_observe(rrclient_connection_context(), &frame.hdr, mono_us(), &discontinuity, &feedback)) {
      return;
   }

   if (feedback) {
      ws_send_dict(NULL, rrclient_connection_context(), feedback, WEBSOCKET_OP_TEXT);
      dict_free(feedback);
   }

   /* Use the monotonic ingress clock: an arrival gap may be batching,
    * scheduling or network jitter. Decoder/PCM underruns are separate
    * worker statistics and must not be inferred from this alone. */
   const uint64_t rx_now=mono_us();
   if (!g_atomic_int_get(&route->paused)) {
      if (!route->rx_health_since_us) route->rx_health_since_us=rx_now;
      if (route->rx_last_packet_us && rx_now>=route->rx_last_packet_us) {
         const uint64_t delta=rx_now-route->rx_last_packet_us;
         if (delta>=40000) route->rx_window_gaps_40ms++;
         if (delta>=100000) route->rx_window_gaps_100ms++;
         if (delta>route->rx_window_max_gap_us) route->rx_window_max_gap_us=delta;
      }
      route->rx_last_packet_us=rx_now;
      route->rx_window_packets++;
      if (discontinuity) route->rx_window_discontinuities++;
      if (rx_now-route->rx_health_since_us>=60*G_USEC_PER_SEC) {
         const uint64_t decoded=route->diag_decoded_callbacks-route->rx_last_decoded_callbacks;
         Log((route->rx_window_discontinuities || route->rx_window_gaps_100ms) ?
                 LOG_WARN : LOG_INFO,"audio.rx.health",
             "RX health/60s profile=%s room=%s codec=%s ingress=%" G_GUINT64_FORMAT
             " decoded-callbacks=%" G_GUINT64_FORMAT
             " sequence-discontinuities=%" G_GUINT64_FORMAT
             " arrival-gaps>=40ms=%" G_GUINT64_FORMAT
             " arrival-gaps>=100ms=%" G_GUINT64_FORMAT
             " worst-arrival-gap-us=%" G_GUINT64_FORMAT,
             rrclient_connection_name(route->connection),route->room,route->codec,
             (guint64)route->rx_window_packets,(guint64)decoded,
             (guint64)route->rx_window_discontinuities,
             (guint64)route->rx_window_gaps_40ms,
             (guint64)route->rx_window_gaps_100ms,
             (guint64)route->rx_window_max_gap_us);
         route->rx_health_since_us=rx_now;
         route->rx_window_packets=route->rx_window_discontinuities=0;
         route->rx_window_gaps_40ms=route->rx_window_gaps_100ms=0;
         route->rx_window_max_gap_us=0;
         route->rx_last_decoded_callbacks=route->diag_decoded_callbacks;
      }
   }
   /* Keep feeding the decoder even while paused (container setup and
    * in-flight packets may still arrive). Its PCM callback gates delivery. */
   /* Count a wire frame only when it actually reaches decoder ingress. */
   if (!fwdsp_write_audio_samples(codec, route->identity, frame.data, frame.len, discontinuity)) {
      rx_decoder_write_fail++;
      Log(LOG_WARN, "audio", "Unable to write RX frame to fwdsp %s.rx", codec);
   } else {
      audio_rx_network_frame_count(route->identity);
      if (audio_room_transport_selected(route->uuid) == route) {
         char logical[64];
         audio_room_transport_id(route->uuid, false, logical);
         audio_rx_network_frame_count(logical);
      }
      route->diag_encoded_frames++;
      char logical[64];
      audio_room_transport_id(route->uuid, false, logical);
      rr_audio_stream_status_t bound_status = {0};
      rr_audio_engine_t *bound_engine = audio_stream_engine(logical);
      const char bound_route = bound_engine &&
         rr_audio_engine_stream_status(bound_engine, logical, &bound_status)
         ? bound_status.route : 'M';
      if (audio_room_transport_selected(route->uuid) == route &&
          bound_route == 'M' && !route->diag_muted_warned) {
         route->diag_muted_warned = true;
         Log(LOG_WARN, "audio.rx.path",
             "RX audio from profile=%s room=%s reaches decoder but output is MUTED; "
             "connect %s to the matching RX mixer in Local Routing",
             rrclient_connection_name(route->connection), route->room, logical);
      }
      if (route->diag_encoded_frames == 1 || route->diag_encoded_frames % 500 == 0) {
         Log(LOG_DEBUG, "audio.rx.path",
             "RX profile=%s room=%s id=%s codec=%s route=%c encoded=%" G_GUINT64_FORMAT
             " decoded-callbacks=%" G_GUINT64_FORMAT " decoded-frames=%" G_GUINT64_FORMAT,
             rrclient_connection_name(route->connection), route->room, route->identity,
             route->codec, bound_route, (guint64)route->diag_encoded_frames,
             (guint64)route->diag_decoded_callbacks, (guint64)route->diag_decoded_samples);
      }
   }
}

void try_send_next_frame(rrconn_t *cptr) {
   (void)cptr;
}

void audio_tx_free_frame(void) {
}

#if 0 // we need to make audio_settings_t
bool send_au_control_msg(rrconn_t *cptr, audio_settings_t *au) {
   if (!cptr || !au) {
      Log(LOG_CRIT, "ws.audio", "send_au_control_msg: Got invalid cptr:<%x> or au:<%x>", cptr, au);

      return true;
   }

   int codec_id = au_codec_by_id(au->codec);
   dict *d = dict_new();
   dict_add(d, "media.codec", au_codec_get_magic(codec_id));
   dict_add_int(d, "media.rate", au_codec_get_samplerate(codec_id));
   dict_add_bool(d, "media.active", au->active);
   ws_send_dict(NULL, cptr, d, WEBSOCKET_OP_TEXT);
   dict_free(d);

   return true;
}

#endif
