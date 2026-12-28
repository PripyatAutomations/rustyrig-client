// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
// Muted rig streams keep decoding; only selected PCM reaches the speaker.
#include <assert.h>
#include <stddef.h>
static void rr_audio_routes_test_sink(const void *pcm, size_t bytes);
#define RR_AUDIO_ROUTES_TEST 1
#include <rrclient/audio.c>
/* The standalone audio route harness intentionally does not link the
 * native utility/module owner. Exercise the existing compatibility path. */
bool rr_audio_utility_meter_available(void) { return false; }
bool rr_audio_utility_meter_pcm_peak(const int16_t *samples,size_t frames,
                                      unsigned channels,unsigned channel,
                                      double *volts) {
   (void)samples;(void)frames;(void)channels;(void)channel;(void)volts;
   return false;
}

/* This unit test includes audio.c without media.c. Simulate two independently subscribed radios and exercise the stable selected-radio alias. */
/* Only client audio routing is under test; external features are inactive. */
/* No room transport or graph control publisher is running in this fixture. */
bool rr_roomtx_control_registered(const char *source) {
   (void)source;
   return false;
}
bool rr_roomtx_control_graph_link(rr_audio_graph_t *graph, const char *source,
                                  const char *sink, unsigned sink_socket) {
   (void)graph;
   (void)source;
   (void)sink;
   (void)sink_socket;
   return false;
}

bool rrclient_media_rx_has_tx(const char *uuid) {
   (void)uuid;
   return false;
}

uint32_t rrclient_local_bridge_stream_sample_rate(const char *id) {
   (void)id;
   return 0;
}

gboolean rr_recordings_play_busy(void) {
   return FALSE;
}

void rr_local_modem_feed(const char *source, const int16_t *pcm, size_t frames) {
   (void)source;
   (void)pcm;
   (void)frames;
}
void rr_local_modem_feed_rate(const char *source, const int16_t *pcm, size_t frames, unsigned rate) {
   (void)source; (void)pcm; (void)frames; (void)rate;
}

/* This fixture has no actual RustyScript/LV2 rate planner or voice
 * transport. Keep the core graph's source-epoch transaction boundary
 * present while its downstream no-op fixtures model absent consumers. */
static unsigned char rate_plan_fixture;
rr_audio_utility_rate_plan_t *rr_audio_utility_rate_plan_prepare(
   const char *source, const rr_pcm_stream_format_t *format) {
   (void)source; (void)format;
   return (rr_audio_utility_rate_plan_t *)&rate_plan_fixture;
}
void rr_audio_utility_rate_plan_commit(rr_audio_utility_rate_plan_t *plan) { (void)plan; }
void rr_audio_utility_rate_plan_free(rr_audio_utility_rate_plan_t *plan) { (void)plan; }
void rr_audio_utility_source_format_changed(const char *source,
                                             const rr_pcm_stream_format_t *format) {
   (void)source; (void)format;
}
bool rr_audio_utility_wants(const char *source) { (void)source; return false; }

/* Model the utility owner's published inventory without linking the
 * device/DSP executor. An absent or inactive slot is not a PCM provider. */
static rr_audio_utility_info_t test_utilities[RR_AUDIO_UTILITY_MAX];
bool rr_audio_utility_get(unsigned slot, rr_audio_utility_info_t *out) {
   if (!slot || slot > RR_AUDIO_UTILITY_MAX || !out ||
       !test_utilities[slot - 1].active) {
      return false;
   }
   *out = test_utilities[slot - 1];
   return true;
}

static void test_switch_capture_rate(void) {
   /* A registered Output Switch advertises all stable outlet clocks
    * before any PCM stream has appeared (including the spare outlet).
    * Selection Off does not erase the provider's registered sockets. */
   test_utilities[1] = (rr_audio_utility_info_t){
      .active = true, .kind = 'Z', .rate_hz = 48000, .value = 0
   };
   test_utilities[2] = (rr_audio_utility_info_t){
      .active = true, .kind = 'J', .rate_hz = 48000
   };
   assert(audio_modem_capture_source_rate("proc.utility.2.N1") == 48000);
   assert(audio_modem_capture_source_rate("proc.utility.2.N8") == 48000);
   test_utilities[1].rate_hz = 44100;
   assert(audio_modem_capture_source_rate("proc.utility.2.N8") == 44100);
   assert(audio_modem_capture_source_rate("proc.utility.2.N0") == 0);
   assert(audio_modem_capture_source_rate("proc.utility.2.N9") == 0);
   assert(audio_modem_capture_source_rate("proc.utility.2.N1.extra") == 0);
   assert(audio_modem_capture_source_rate("proc.utility.3.N1") == 0);
   assert(audio_modem_capture_source_rate("proc.utility.4.N1") == 0);
   test_utilities[1].active = false;
   assert(audio_modem_capture_source_rate("proc.utility.2.N1") == 0);
   memset(test_utilities, 0, sizeof(test_utilities));
}

bool rrclient_roomvoice_talking(void) { return false; }
bool rrclient_roomvoice_hq_capture_needed(void) { return false; }
void rrclient_roomvoice_capture(const void *pcm, size_t bytes) {
   (void)pcm; (void)bytes;
}
void rrclient_roomvoice_capture_rate(const void *pcm, size_t bytes, unsigned rate) {
   (void)pcm; (void)bytes; (void)rate;
}
void rrclient_private_call_capture(const void *pcm, size_t bytes) {
   (void)pcm; (void)bytes;
}
/* This RX queue fixture has no IC, room TX, or room voice transports.
 * Keep these producer boundaries explicit; a real TX test uses roomtx.c. */
void rrclient_ic_pcm_publish(const char *source, const void *samples,
                             size_t frames, const rr_pcm_stream_format_t *format) {
   (void)source; (void)samples; (void)frames; (void)format;
}
bool rr_roomtx_wants_source(const char *source) {
   (void)source;
   return false;
}
void rr_roomtx_seen(const char *rx_uuid, const char *profile, const char *room) {
   (void)rx_uuid; (void)profile; (void)room;
}
void rr_roomtx_feed(const char *source, const void *pcm, size_t frames,
                    const rr_pcm_stream_format_t *format) {
   (void)source; (void)pcm; (void)frames; (void)format;
}
void rrclient_roomvoice_capture_room(const char *room, const void *pcm,
                                     size_t bytes, unsigned rate) {
   (void)room; (void)pcm; (void)bytes; (void)rate;
}

/* The routing fixture intentionally has no physical rig, virtual rig,
 * utility viewers, soundboard or modem TX. The client core now calls
 * these interfaces from the shared PCM fanout; model their *absent*
 * endpoints explicitly rather than linking unrelated live backends. */
bool ptt_active;
unsigned rr_audio_utility_feed(const char *source, const int16_t *pcm, size_t frames) {
   (void)source;
   (void)pcm;
   (void)frames;
   return 0;
}
unsigned rr_audio_utility_feed_format_collect(const char *source, const void *pcm,
                                               size_t frames, const rr_pcm_stream_format_t *format,
                                               GPtrArray *destinations) {
   (void)source; (void)pcm; (void)frames; (void)format; (void)destinations;
   return 0;
}
void rr_vrig_rx_feed(const char *source, const void *pcm, size_t frames,
                     const rr_pcm_stream_format_t *format) {
   (void)source;
   (void)pcm;
   (void)frames;
   (void)format;
}
bool rr_local_modem_tx_in_progress(void) {
   return false;
}
bool rr_local_modem_source_wants(const char *source) {
   (void)source;
   return false;
}
void rr_soundboard_request(const rr_soundboard_request_t *request) {
   (void)request;
}
bool rr_soundboard_get(unsigned board, rr_soundboard_info_t *info) {
   (void)board;
   (void)info;
   return false;
}
char vfo_state_get_active(void) {
   return 'A';
}
bool vfo_state_get_bool(const char *vfo, const char *key, bool fallback) {
   (void)vfo;
   (void)key;
   return fallback;
}
const char *rrclient_media_current_codec(bool tx) {
   (void)tx;
   return NULL;
}

static const char *active_rx_uuid;
bool rrclient_media_rx_is_active_rx(const char *uuid) {
   return active_rx_uuid && !strcmp(active_rx_uuid, uuid);
}

bool rrclient_media_rx_is_active_tx(const char *uuid) {
   return active_rx_uuid && !strcmp(active_rx_uuid, uuid);
}

/* This fixture simulates an RX channel with confirmed local TX. */
bool rrclient_media_rx_ptt_confirmed(const char *uuid) {
   return rrclient_media_rx_is_active_tx(uuid);
}

/* Persist real graph routes for this fixture. The generic weak database
 * stub discards writes and would make every transport reconnect muted. */
static GHashTable *test_settings;
char *rrclient_database_setting_get(const char *key) {
   return test_settings ? g_strdup(g_hash_table_lookup(test_settings, key)) : NULL;
}
bool rrclient_database_setting_set(const char *key, const char *value) {
   if (!key) {
      return false;
   }
   if (!test_settings) {
      test_settings = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   }
   if (value) {
      g_hash_table_replace(test_settings, g_strdup(key), g_strdup(value));
   } else {
      g_hash_table_remove(test_settings, key);
   }
   return true;
}

static rrconn_t first, second;
rrconn_t *ws_conn = &first;
rrconn_t *rrclient_active_connection(void) {
   return ws_conn;
}

static const char *selected = "first";
time_t now;
static unsigned starts, stops, played, decoded, speaker_starts, speaker_stops, volume_restores;
static bool speaker_broken, restart_fails;
static unsigned inventory_events;
static void inventory_changed(const char *event, const char *data, rrconn_t *connection, void *user) {
   inventory_events++;
}

static uint64_t test_clock;
static int16_t last_stereo[640];
long long mono_us(void) {
   return test_clock;
}

int cfg_get_int(const char *name, int fallback) {
   return 42;
}

bool fwdsp_audio_playback_start(const char *name, const char *pipeline) {
   assert(!strcmp(name, "local.dsp0.speaker.hq"));
   speaker_starts++;

   if (restart_fails) {
      return false;
   }
   speaker_broken = false;

   return true;
}

bool fwdsp_processor_stop(const char *name) {
   assert(!strcmp(name, "local.dsp0.speaker.hq"));
   speaker_stops++;

   return false;
}

bool fwdsp_processor_setvol(const char *name, int volume) {
   assert(!strcmp(name, "local.dsp0.speaker.hq") && volume == 42);
   volume_restores++;

   return false;
}

static struct fwdsp_subproc instances[16];
static bool used[16];
const char *rrclient_connection_name(const rrconn_t *connection) {
   return connection == &first ? "first" : "second";
}

const char *rrclient_selected_server(void) {
   return selected;
}

bool cfg_get_bool(const char *name, bool fallback) {
   return fallback;
}

void Log(logpriority_t priority, const char *subsystem, const char *format, ...) {
}

struct fwdsp_subproc *fwdsp_find_channel_instance(const char *codec, bool tx, const char *identity) {
   for (unsigned i = 0; i < 16; i++) {
      if (used[i] && !strcmp(identity, instances[i].channel_uuid) && !strcmp(codec, instances[i].pl_id)) {
         return &instances[i];
      }
   }

   return NULL;
}

int fwdsp_codec_start_local(const char *codec, bool tx, const char *identity) {
   assert(!tx && !fwdsp_find_channel_instance(codec, tx, identity));

   for (unsigned i = 0; i < 16; i++) {
      if (!used[i]) {
         used[i] = true;
         memset(&instances[i], 0, sizeof(instances[i]));
         snprintf(instances[i].pl_id, sizeof(instances[i].pl_id), "%s", codec);
         snprintf(instances[i].channel_uuid, sizeof(instances[i].channel_uuid), "%s", identity);
         starts++;

         return i;
      }
   }

   abort();
}

int fwdsp_codec_stop_channel_immediate(const char *codec, bool tx, const char *identity) {
   struct fwdsp_subproc *sp = fwdsp_find_channel_instance(codec, tx, identity);
   assert(sp);
   used[sp - instances] = false;
   stops++;

   return 0;
}

bool fwdsp_codec_set_pcm_callback(const char *codec, const char *identity, fwdsp_processor_output_cb callback, void *data) {
   struct fwdsp_subproc *sp = fwdsp_find_channel_instance(codec, false, identity);
   assert(sp);
   sp->processor_output = callback;
   sp->processor_output_data = data;

   return true;
}

bool fwdsp_cmd_start_record_named(const char *codec, bool tx, const char *identity, const char *user, bool transmit) {
   return false;
}

/* Inspect the legacy mixer output before the real shared engine boundary.
 * This fixture has no active audio engine or physical playback process. */
static void rr_audio_routes_test_sink(const void *pcm, size_t bytes) {
   (void)fwdsp_processor_write("local.dsp0.speaker.hq", pcm, bytes);
}
bool fwdsp_processor_write(const char *name, const void *data, size_t length) {
   assert(!strcmp(name, "local.dsp0.speaker.hq"));

   if (speaker_broken) {
      return false;
   }
   assert(length == sizeof(last_stereo));
   memcpy(last_stereo, data, length);
   played++;

   return true;
}

static void decode_all(void) {
   int16_t pcm[320] = {0};

   for (unsigned i = 0; i < 16; i++) {
      if (used[i]) {
         for (unsigned j = 0; j < 320; j++) {
            pcm[j] = 1000 * (i + 1);
         }

         decoded++;
         instances[i].processor_output("decoder", pcm, sizeof(pcm), instances[i].processor_output_data);
      }
   }

}

int main(void) {
   /* A device selection is never a physical PCM wire. First boot with no
    * graph route must not start dsp0 or repeatedly retry a default sink. */
   assert(!audio_primary_speaker_saved_wire(NULL));
   assert(!audio_primary_speaker_saved_wire(""));
   assert(!audio_primary_speaker_saved_wire("0"));
   assert(!audio_primary_speaker_saved_wire("false"));
   assert(!audio_primary_speaker_saved_wire("unexpected"));
   assert(audio_primary_speaker_saved_wire("1"));
   assert(audio_primary_speaker_saved_wire("true"));
   assert(audio_primary_speaker_saved_wire("TRUE"));
   g_atomic_int_set(&hq_primary_connected, FALSE);
   assert(!audio_client_playback_start());
   assert(speaker_starts == 0 && speaker_stops == 0);
   event_init();
   event_on("client.audio.streams.changed", inventory_changed, NULL);
   /* The named decoder publishes into the real headless PCM executor.
    * The former audio_mix_block/ring-buffer fixture is intentionally gone. */
   rx_engine = rr_audio_engine_new(NULL, NULL);
   assert(rx_engine);
   test_switch_capture_rate();
   audio_enabled = true;
   struct rrclient_rx_audio channels[] = {{"rig-a", "g722", "#a"}, {"rig-b", "opus", "#b"}};
   assert(!audio_set_room_route("first", "#a", 'X'));
   audio_sync_rx_channels(channels, 2);
   assert(inventory_events == 1);
   audio_sync_rx_channels(channels, 2);
   assert(inventory_events == 1);

   struct rrclient_rx_stream streams[3];
   assert(audio_rx_streams(streams, 3) == 2);
   char a[64] = "", b[64] = "";
   char private_a[64] = "", private_b[64] = "";
   for (size_t i = 0; i < 2; ++i) {
      if (!strcmp(streams[i].room, "#a")) {
         audio_room_transport_id(streams[i].uuid, false, a);
         g_strlcpy(private_a, streams[i].id, sizeof(private_a));
      }
      if (!strcmp(streams[i].room, "#b")) {
         audio_room_transport_id(streams[i].uuid, false, b);
         g_strlcpy(private_b, streams[i].id, sizeof(private_b));
      }
   }
   assert(a[0] && b[0] && strcmp(a, b) && private_a[0] && private_b[0]);
   rr_audio_stream_status_t status = {0};
   /* Discovering a transport cannot wire it. Wire the UUID-owned block
    * after discovery, then check the real queue on that block. */
   assert(rr_audio_engine_stream_status(rx_engine, a, &status));
   assert(status.route == 'M' && !status.queued_frames);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.route == 'M' && !status.queued_frames);
   assert(audio_set_rx_stream_route(a, 'L'));
   assert(audio_set_rx_stream_route(b, 'R'));
   decode_all();
   assert(starts == 2 && !stops && decoded == 2);
   assert(rr_audio_engine_stream_status(rx_engine, private_a, &status));
   assert(status.route == 'M' && !status.queued_frames);
   assert(rr_audio_engine_stream_status(rx_engine, private_b, &status));
   assert(status.route == 'M' && !status.queued_frames);
   assert(rr_audio_engine_stream_status(rx_engine, a, &status));
   assert(status.route == 'L' && status.queued_frames > 0);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.route == 'R' && status.queued_frames > 0);

   /* Disconnect actually discards buffered PCM; decoding may continue
    * for independent modem/recording consumers without speaker leakage. */
   assert(audio_set_room_route("first", "#a", 'M'));
   assert(rr_audio_engine_stream_status(rx_engine, a, &status));
   assert(status.route == 'M' && !status.queued_frames);
   decode_all();
   assert(rr_audio_engine_stream_status(rx_engine, a, &status));
   assert(!status.queued_frames);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.queued_frames > 0);
   assert(audio_set_room_route("first", "#a", 'S'));
   decode_all();
   assert(rr_audio_engine_stream_status(rx_engine, a, &status));
   assert(status.route == 'S' && status.queued_frames > 0);
   assert(starts == 2 && !stops); /* Graph edits do not restart decoders. */

   selected = "second";
   active_rx_uuid = "rig-b";
   audio_rx_streams(streams, 3);
   assert(audio_set_rx_stream_route(a, 'L'));
   /* Same media UUID through another server is a standby attachment,
    * not a second audible source. Even a focus change must not rewire it. */
   ws_conn = &second;
   struct rrclient_rx_audio duplicate = {"rig-b", "opus", "#b"};
   audio_sync_rx_channels(&duplicate, 1);
   assert(audio_rx_streams(streams, 3) == 3 && starts == 3);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.route == 'R');
   assert(audio_room_transport_selected("rig-b")->connection == &first);
   ws_conn = &first;
   audio_sync_rx_channels(NULL, 0);
   assert(stops == 2);
   assert(audio_room_transport_selected("rig-b")->connection == &second);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.route == 'R');
   ws_conn = &second;
   duplicate.codec = "pc16";
   audio_sync_rx_channels(&duplicate, 1);
   assert(starts == 4 && stops == 3);
   audio_sync_rx_channels(NULL, 0);
   assert(stops == 4 && !rx_routes);
   assert(!rr_audio_engine_stream_status(rx_engine, b, &status));
   /* Reconnect must restore the explicit cable to the same logical ID. */
   audio_sync_rx_channels(&duplicate, 1);
   assert(starts == 5);
   assert(rr_audio_engine_stream_status(rx_engine, b, &status));
   assert(status.route == 'R');
   audio_sync_rx_channels(NULL, 0);
   assert(stops == 5 && !rx_routes);

   /* The old pooled legacy.speaker stream is gone. The selected decoder
    * and UI notification producer are separate, disconnected graph sources. */
   const rr_pcm_stream_format_t decoder_fmt={16000,2,RR_PCM_S16LE};
   const rr_pcm_stream_format_t ui_fmt={16000,1,RR_PCM_S16LE};
   assert(rr_audio_engine_add_stream_format(rx_engine,DECODER_RX_ID,&decoder_fmt));
   assert(rr_audio_engine_add_stream_format(rx_engine,UI_SOUNDS_ID,&ui_fmt));
   assert(rr_audio_engine_route(rx_engine,DECODER_RX_ID,'M'));
   assert(rr_audio_engine_route(rx_engine,UI_SOUNDS_ID,'M'));
   assert(!rr_audio_engine_stream_status(rx_engine,"legacy.speaker",&status));
   int16_t notification[320]={0};
   for (size_t i=0;i<G_N_ELEMENTS(notification);i++) notification[i]=(int16_t)(i%32*100);
   assert(audio_ui_sounds_push(notification,320));
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(status.route=='M' && !status.queued_frames);
   assert(audio_set_rx_stream_route(UI_SOUNDS_ID,'S'));
   assert(audio_ui_sounds_push(notification,320));
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(status.queued_frames>0);
   assert(audio_set_rx_stream_route(UI_SOUNDS_ID,'M'));
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(!status.queued_frames);
   /* The actual UI bell event also respects the disconnected source. */
   audio_ui_bell_event(NULL,NULL);
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(!status.queued_frames);
   assert(audio_set_rx_stream_route(UI_SOUNDS_ID,'S'));
   audio_ui_bell_event(NULL,NULL);
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(status.queued_frames>0);
   assert(audio_set_rx_stream_route(UI_SOUNDS_ID,'M'));

   /* TX is an optional separate 16k cable, not the RX source's route
    * and never a request for rig PTT authority. */
   tx_engine=rr_audio_engine_new(NULL,NULL);
   assert(tx_engine);
   assert(rr_audio_engine_add_stream_format(tx_engine,UI_SOUNDS_ID,&ui_fmt));
   assert(rr_audio_engine_route(tx_engine,UI_SOUNDS_ID,'M'));
   assert(audio_ui_sounds_push(notification,320));
   assert(rr_audio_engine_stream_status(tx_engine,UI_SOUNDS_ID,&status));
   assert(status.route=='M' && !status.queued_frames);
   assert(audio_set_rx_stream_route("local.ui.sounds.tx",'L'));
   assert(audio_ui_sounds_push(notification,320));
   assert(rr_audio_engine_stream_status(tx_engine,UI_SOUNDS_ID,&status));
   assert(status.route=='L' && status.queued_frames>0);
   assert(rr_audio_engine_stream_status(rx_engine,UI_SOUNDS_ID,&status));
   assert(status.route=='M' && !status.queued_frames);
   assert(audio_set_rx_stream_route("local.ui.sounds.tx",'M'));
   assert(rr_audio_engine_stream_status(tx_engine,UI_SOUNDS_ID,&status));
   assert(!status.queued_frames);
   rr_audio_engine_free(tx_engine);
   tx_engine=NULL;

   assert(audio_set_rx_stream_route(DECODER_RX_ID,'S'));
   client_rx_pcm(NULL,notification,sizeof(notification),NULL);
   assert(rr_audio_engine_stream_status(rx_engine,DECODER_RX_ID,&status));
   assert(status.queued_frames>0);
   assert(audio_set_rx_stream_route(DECODER_RX_ID,'M'));
   assert(!rr_audio_engine_stream_status(rx_engine,"legacy.speaker",&status));

   /* The explicit UI SRC can target either supported HQ clock. Its
    * native-rate output must never pay a second mixer FIR conversion. */
   const unsigned hq_rates[]={44100,48000};
   for (unsigned i=0;i<G_N_ELEMENTS(hq_rates);i++) {
      const unsigned rate=hq_rates[i];
      hq_engine=rr_audio_engine_new_rate(rate,NULL,NULL);
      assert(hq_engine);
      const rr_pcm_stream_format_t hq_fmt={rate,1,RR_PCM_S16LE};
      assert(rr_audio_engine_add_stream_format(hq_engine,UI_SOUNDS_HQ_ID,&hq_fmt));
      G_LOCK(ui_sounds_hq_src);
      ui_sounds_hq_src=rr_pcm_resampler_new(16000,rate);
      G_UNLOCK(ui_sounds_hq_src);
      assert(ui_sounds_hq_src);
      assert(rr_audio_engine_route(hq_engine,UI_SOUNDS_HQ_ID,'M'));
      assert(audio_set_rx_stream_route(UI_SOUNDS_HQ_ID,'S'));
      assert(audio_ui_sounds_push(notification,320));
      assert(rr_audio_engine_stream_status(hq_engine,UI_SOUNDS_HQ_ID,&status));
      assert(status.source.sample_rate_hz==rate && status.queued_frames>0);
      assert(!status.resampling);
      assert(audio_set_rx_stream_route(UI_SOUNDS_HQ_ID,'M'));
      G_LOCK(ui_sounds_hq_src);
      rr_pcm_resampler_free(ui_sounds_hq_src);
      ui_sounds_hq_src=NULL;
      G_UNLOCK(ui_sounds_hq_src);
      rr_audio_engine_free(hq_engine);
      hq_engine=NULL;
   }
   rr_audio_engine_free(rx_engine);
   rx_engine = NULL;
   if (test_settings) {
      g_hash_table_destroy(test_settings);
   }
   puts("PASS: room UUID PCM queues, private decoder isolation, failover and persistent explicit wiring");
}

/* This fixture models network receivers, not local SDR or visualization. */
size_t rrclient_local_bridge_streams(char ids[][64], char vfos[], size_t capacity) {
   return 0;
}

void rr_af_spectrum_push(const char *stream, const int16_t *pcm, size_t frames) {
}

void rr_af_spectrum_forget(const char *stream) {
}
