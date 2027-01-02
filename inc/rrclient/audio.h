//
// rrclient/audio.h
//      This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#if !defined(__rrclient_audio_h)
#define __rrclient_audio_h
#include <librustyaxe/core.h>
#include <librustyrig/block.registry.h>
#include <stddef.h>
#include <rrclient/audio.engine.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/spectrum.af.h>

/* Boolean control sockets on ordinary SOURCE blocks and chat.capture.
 * These IDs are stable independent of source ordering or GTK layout. */
#define RR_AUDIO_SOURCE_MUTE_SOCKET 0x7001u
#define RR_AUDIO_CHAT_TALKING_SOCKET 0x7002u
#define RR_AUDIO_CHAT_PCM_SOCKET 0x7003u /* Endpoint AUDIO IN */
#define RR_AUDIO_CHAT_TRANSPORT_SOCKET 0x7004u
#define RR_AUDIO_CHAT_SOURCE_PCM_SOCKET 0x7005u
#define RR_AUDIO_CHAT_PCM_OUTPUT_SOCKET 0x7006u
#define RR_AUDIO_CHAT_TRANSPORT "chat.transport"
#define RRCLIENT_AUDIO_CHAT_SOURCE_BIND "client.audio.chat.source.bind"
typedef struct {
   char source[64]; /* empty unbinds; local.dsp0.mic.lq or local.dsp0.mic.hq */
} rr_audio_chat_source_bind_t;
void audio_request_chat_capture_source(const char *source);
bool audio_chat_capture_source_connected(unsigned sample_rate);

/* Private-call PCM (IRC DCC AUDIO and rrprotocol voice) needs a graph edge. */
#define RR_AUDIO_MIC_CALL_CAPTURE "mic.calls"
#define RR_AUDIO_MIC_CALL_TRANSPORT "mic.calls.transport"
#define RR_AUDIO_MIC_CALL_PCM_SOCKET 0x7010u
#define RR_AUDIO_MIC_CALL_PCM_OUTPUT_SOCKET 0x7011u
#define RR_AUDIO_MIC_CALL_TRANSPORT_SOCKET 0x7012u
#define RRCLIENT_AUDIO_MIC_CALL_SOURCE_BIND "client.audio.mic.calls.source.bind"
void audio_request_mic_call_capture_source(const char *source);

/* Native microphone SRC has two independently patchable PCM cables:
 * mic.hq -> mic.resample.lq (input), resample.lq -> mic.lq (output).
 * Neither cable runs the converter unless the other is also connected. */
#define RRCLIENT_AUDIO_MIC_RATE_BIND "client.audio.mic.rate.bind"
typedef struct {
   bool input_edge; /* true=HQ->SRC, false=SRC->16k mic source */
   bool connected;
   uint8_t channel; /* 0 mono/left, 1 right; no implicit coupling */
} rr_audio_mic_rate_edge_request_t;
void audio_request_mic_rate_edge(bool input_edge, bool connected);
void audio_request_mic_rate_edge_channel(bool input_edge, unsigned channel, bool connected);
/* TX mixer to encoded media is another explicit PCM cable, not a built-in
 * always-on forwarding shortcut. PTT and codec checks are additional gates. */
#define RRCLIENT_AUDIO_TX_TRANSPORT_BIND "client.audio.tx.transport.bind"
#define RR_AUDIO_TX_TRANSPORT_IN_SOCKET 0x7020u
#define RR_AUDIO_TX_TRANSPORT_OUT_SOCKET 0x7021u
#define RR_AUDIO_TX_TRANSPORT_IN_RIGHT_SOCKET 0x7022u
void audio_request_tx_transport_binding(bool connected);
/* HQ and LQ TX transports select one executable encoder ingress. HQ samples
 * remain 44.1/48 kHz until the final resampler into the negotiated codec. */
#define RRCLIENT_AUDIO_TX_HQ_TRANSPORT_BIND "client.audio.tx.transport.hq.bind"
#define RRCLIENT_AUDIO_TX_HQ_MIC_BIND "client.audio.tx.mic.hq.bind"
void audio_request_tx_transport_binding_rate(bool connected, bool hq);
void audio_request_tx_transport_binding_channel_rate(bool connected, bool hq, unsigned channel);
void audio_request_tx_hq_mic_binding(bool connected);
void audio_request_tx_hq_mic_binding_channel(unsigned channel, bool connected);
/* Secondary microphone rate conversion likewise has two distinct
 * operator-owned PCM cables. No old single switch implies both. */
#define RRCLIENT_AUDIO_DEVICE_RATE_BIND "client.audio.device.rate.bind"
void audio_request_device_rate_edge(const char *source, bool input_edge, bool connected);

#define RR_AUDIO_CHAT_CONTROL_SOURCE "chat.room"
#define RR_AUDIO_CHAT_LEGACY_CONTROL_SOURCE "chat.capture"
#define RR_AUDIO_CHAT_PTT_SOURCE "chat.ptt"
#define RR_AUDIO_CHAT_PTT_SOCKET 0x7007u
#define RR_AUDIO_CHAT_PTT_OUTPUT_SOCKET 0x7008u
#define RRCLIENT_AUDIO_CHAT_PTT_BIND "client.audio.chat.ptt.bind"
void audio_request_chat_ptt_binding(bool connected);
bool audio_chat_room_ptt_connected(void);
#define RRCLIENT_AUDIO_SOURCE_MUTE_BIND "client.audio.source-mute.bind"
typedef struct {
   char source[64];     /* existing PCM source node */
   char controller[64]; /* chat.capture, or empty to disconnect */
} rr_audio_source_mute_bind_t;
void audio_request_source_mute_binding(const char *source, const char *controller);
/* Connect a real PCM source to the DATA IN of the same gate.N block. */
void audio_request_logic_gate_pcm_binding(const char *gate_id, const char *source);
/* Refresh physical speaker mute from a saved Boolean graph connection on core. */
void audio_speaker_mute_poll(void);
void audio_mute_controls_poll(void);
/* Gate source PCM at producer boundaries, before DSP/decoder/monitor fanout. */
bool audio_source_graph_muted(const char *source);
/* Core-only; scoped to the subscribed RX attachment on this connection. */
void audio_rx_set_paused(rrconn_t *connection, const char *uuid, bool paused,
                         const char *reason);
/* Server-confirmed, room/VFO-scoped local PTT affects only the listener
 * mixer gate; raw RX PCM still reaches every explicitly wired consumer. */
void audio_room_monitor_ptt_changed(rrconn_t *connection, const char *room,
                                    char vfo, bool active);
#define RRCLIENT_AUDIO_TALKBACK_PREFERENCE "client.audio.talkback.preference"
#define RR_AUDIO_TALKBACK_PTT_SOCKET 0x7030u
#define RR_AUDIO_TALKBACK_MONITOR_MUTE_SOCKET 0x7031u

/* Control pins carry source-qualified logical signals, not rig status. The initial emitter is the local client's PTT command output. */
#define RRCLIENT_ROUTING_PTT_SIGNAL "client.routing.ptt.signal"
#define RRCLIENT_ROUTING_PTT_LOCAL "local.ptt.manual"
/* Central locally enforced PTT interlock. The reload barrier increments a
 * temporary inhibit and releases only its own reference afterwards. It
 * never changes the user's pre-existing TX-power/permission inhibit. */
bool rrclient_ptt_allowed(void);
void rrclient_ptt_reload_inhibit(bool inhibit);
bool rrclient_ptt_reload_inhibited(void);

typedef struct {
   char source[64];
   bool raised;
} rrclient_routing_ptt_signal_t;
/* Core-only: send source-qualified modem PTT through the rig's server. */
bool rrclient_modem_ptt_send(const char *source, const char *rx_id, bool on);

/* Native oscillator controls cross GTK/core domains; no implicit TX/PTT route. */
#define RRCLIENT_AUDIO_OSC_REQUEST "client.audio.osc.request"
typedef struct {
   char action; /* A add/update, D delete, P set parameter, C connect, U unplug */
   unsigned slot;
   rr_audio_osc_config_t config;
   char property[24]; /* P: frequency, level, waveform, route */
   double number;     /* P numeric parameter */
   char value[24];    /* P string enum value */
   unsigned port;     /* C/U source pin: 0 = I, 1 = Q */
   char target[64];   /* C/U sink: local.mix.rx.lq, local.mix.rx.hq, local.mix.tx.lq, proc.lv2.N.in.L/R, modemN.rx */
} rr_audio_osc_request_t;
void audio_request_oscillator(const rr_audio_osc_request_t *request);
extern const rr_block_property_provider_t rr_audio_oscillator_property_provider;
/* Numeric control sources are core-owned and may override an oscillator
 * property while connected; saved defaults remain unchanged. */
#define RRCLIENT_AUDIO_OSC_CONTROL_REQUEST "client.audio.osc.control.request"
typedef struct {
   char action; /* B bind, U unbind, V live value, S save value, D delete source */
   unsigned slot;
   char property[24]; /* frequency, level, waveform */
   char source[64];   /* control source ID (e.g. control.ctcss) */
   double value;      /* valid only for V */
} rr_audio_osc_control_request_t;
void audio_request_oscillator_control(const rr_audio_osc_control_request_t *request);
/* MIDI configuration is consumed on the core reactor, independently of GTK. */
#define RRCLIENT_MIDI_RELOAD "client.midi.reload"
#define RRCLIENT_MIDI_LEARN "client.midi.learn"
#define RRCLIENT_MIDI_WIDGET "client.midi.widget"
typedef struct {
   char uuid[40], source[96];
   double value;
   char action; /* V: observed value; L: learned source */
} rr_client_midi_widget_event_t;
void audio_midi_reload_request(void);
void audio_midi_learn_request(const char *uuid);

/* Core-domain source identity shared by modem and LV2 consumers. */
bool audio_oscillator_source_present(const char *source);
/* Physical soundcard capture ports for RX decoders: normal 16k and direct
 * native 44.1/48k taps. Native taps never imply a PTT/TX route. */
unsigned audio_modem_capture_source_rate(const char *source);
size_t audio_modem_capture_sources(char out[][64], size_t capacity);
extern bool audio_enabled;
/* Actual non-setup encoded audio frames accepted for network TX, counted
 * since client start (not PCM sample frames or confirmed remote delivery). */
guint64 audio_tx_network_frames_sent(void);
/* Valid encoded network RX frames delivered to decoder ingress per local
 * receiver block; FALSE means the stream identity is not tracked. */
gboolean audio_rx_network_frames_received(const char *identity, guint64 *frames);
/* Playback requests must cross the GTK -> core event boundary. */
#define RR_AUDIO_RECORDING_CONTROL_REQUEST "client.audio.recording.control"
typedef struct {
   char operation; /* P play/seek, S stop, H pause, R resume */
   gboolean reverse;
   double seconds;
   char path[2048];
} rr_audio_recording_control_t;
void audio_recording_events_init(void);
void audio_recording_control_core(const char *event, const void *data, size_t size, rrconn_t *conn, void *user);
bool audio_recording_play_at(const char *path, double seconds, bool reverse);
/* File playback is routed into the client PCM hub. */
bool audio_recording_play(const char *path);
void audio_recording_play_stop(void);
void audio_recording_play_collect(void);
extern bool gst_active;

extern bool audio_init(void);
/* Low-rate local SDR PCM joins the 16 kHz radio bus, shared with remote codecs/modems; higher-rate sources enter the 44.1/48 kHz HQ mixer directly. PCM formats
 * are internal and never advertised as codecs. */
bool audio_local_rx_start(const char *id);
/* Valid persistent 16 kHz local SDR identity, regardless of worker availability. */
bool audio_local_sdr_source_id(const char *id);
/* Core-only: a soundboard mono output is independently patchable to RX/HQ/TX mixers. */
bool audio_soundboard_set_route(const char *id, char route);
bool audio_soundboard_patch(const char *id, unsigned bus, unsigned mask);
void audio_soundboard_feed(const char *id, const int16_t *pcm, size_t frames);
bool audio_soundboard_has_consumer(const char *id);
bool audio_soundboard_source_present(const char *id);
/* Script-owned output: route explicitly to RX/HQ/TX with an independent
 * two-channel mask per destination. No PTT is generated by routing. */
void audio_request_script_route(const char *id, unsigned bus, unsigned mask);
/* Core-only utility PCM source output route, no PTT/TX permissions. */
bool audio_utility_set_pcm_route(const char *id, char route);
/* Explicit mono utility output -> native-rate TX mixer, independent of RX. */
bool audio_utility_set_tx_route(const char *id, unsigned rate, unsigned mask);
/* Alternate source for the visible mono primary mic SRC input. Core only. */
bool audio_utility_mic_src_bind(const char *id, unsigned rate, bool connected);
void audio_utility_mic_src_feed(const char *id, const int16_t *pcm, size_t frames, unsigned rate);
/* Read a validated numeric source on the core event thread. */
bool audio_numeric_source_value(const char *name, double *value);
/* Persistent 0..10 V read-only probe. Numeric input uses an explicit
 * volts interpretation; PCM/boolean ports require external conversion.
 * Call from the client core event context, never from the audio thread. */
#define RR_AUDIO_VOLT_METER_MAX 16u
bool audio_voltage_meter_create(unsigned slot);
bool audio_voltage_meter_remove(unsigned slot);
bool audio_voltage_meter_bind(unsigned slot, const char *source);
bool audio_voltage_meter_bind_pcm(unsigned slot, const char *source, unsigned channel);
bool audio_voltage_meter_pcm(unsigned slot, unsigned *channel);
#define RRCLIENT_VOLTMETER_SAMPLES "client.voltmeter.samples"
typedef struct {
   bool active, connected, valid;
   double volts;
   char source[64];
} rr_voltage_sample_t;
typedef struct {
   rr_voltage_sample_t meter[RR_AUDIO_VOLT_METER_MAX];
} rr_voltage_samples_t;
/* Explicit mono/left or right PCM probe; 'L' also selects mono signals.
 * Existing Boolean and CV bindings use audio_voltage_meter_bind(). */
bool audio_voltage_meter_bind_channel(unsigned slot, const char *source,
                                      char channel);
bool audio_voltage_meter_is_pcm(unsigned slot, char *channel);
bool audio_voltage_meter_info(unsigned slot, char source[64], bool *connected, bool *valid, double *volts);

void audio_soundboard_unregister(const char *id);
void audio_roomtx_capture_reconcile(void);
/* Core-only diagnostic snapshot of actual microphone/mixer PCM boundaries. */
void audio_tx_path_diagnostics(void);
/* Current physical HQ playback clock; 0 if the HQ mixer is unavailable. */
unsigned audio_hq_rate_hz(void);
unsigned audio_tx_hq_rate_hz(void); /* actual configured native TX clock: 44100 or 48000 */
/* Serialize a core-thread patchbay rate replacement against PCM ingress.
 * Call end exactly once after begin; recursive while changing stream format. */
void audio_pcm_source_epoch_begin(void);
void audio_pcm_source_epoch_end(void);
bool audio_local_rx_start_format(const char *id, const rr_pcm_stream_format_t *format);
/* Core-only atomic source-clock transaction for a block with multiple
 * advertised mono outlets; caller quiesces its producer before publishing. */
bool audio_local_rx_reclock_group(const char *const *ids, unsigned count,
                                  unsigned rate);
/* UI notification PCM: mono S16LE at 16 kHz. Sends only to wired graph consumers. */
bool audio_ui_sounds_push(const int16_t *samples, size_t frames);
bool audio_local_rx_push_pcm(const char *id, const void *interleaved, size_t frames);
bool audio_local_rx_push(const char *id, const int16_t *pcm, size_t frames);
bool audio_local_rx_status(const char *id, rr_audio_stream_status_t *status);
void audio_local_rx_stop(const char *id);
/* A voice room has one stable RX source. Individual speaker decoders feed
 * the room-private 48 kHz mixer, not the global chat speaker bus. */
bool audio_roomvoice_room_open(const char *room);
void audio_roomvoice_room_close(const char *room);
bool audio_roomvoice_speaker_start(const char *room, unsigned speaker, unsigned rate);
bool audio_roomvoice_speaker_push(const char *room, unsigned speaker,
                                 const int16_t *pcm, size_t frames);
void audio_roomvoice_speaker_stop(const char *room, unsigned speaker);
/* Explicit graph source -> room TX sink. A missing PCM wire never transmits. */
void audio_request_roomvoice_tx_source(const char *room_tx_id, const char *source);
bool audio_roomvoice_tx_source_connected(const char *room, unsigned sample_rate);
/* Core-thread modem PCM TX ingress. Never keys PTT; requires active, authorized TX media and a confirmed PTT state before forwarding. */
bool audio_modem_tx_pcm(unsigned slot, const char *ptt_target, const int16_t *pcm, size_t frames);
bool audio_modem_tx_allowed(const char *target);
/* Core-only slot mixer handoff; NULL PCM performs readiness/teardown checks. */
void audio_vrig_tx_tick(unsigned slot, const int16_t *mono, size_t frames);
void audio_vrig_tx_reset(unsigned slot);
/* Internal source patch interface. Producers register their PCM format, route into local.mix.tx.lq, then push samples; no source touches the encoder. */
bool audio_tx_source_register(const char *id, const rr_pcm_stream_format_t *format);
bool audio_tx_source_route(const char *id, bool connected);
bool audio_tx_source_push(const char *id, const void *pcm, size_t frames);

/* Send a complete encoded audio binframe via the existing WS/direct-RTP media transport. Core context only. */
bool rrclient_send_tx_audio_frame(rrconn_t *connection, const void *frame, size_t length, bool setup);
extern void audio_tx_free_frame(void);
extern bool ws_audio_init(void);
extern void ws_audio_shutdown(void);
extern bool audio_process_frame(const char *data, size_t len);
/* Every local LV2 block is its own proc.lv2.N fwdsp subprocess. GTK only submits messages; the core owns worker lifetime and PCM routes. */
#define RRCLIENT_AUDIO_EFFECT_REQUEST "client.audio.effect.request"
#define RRCLIENT_AUDIO_EFFECT_CHANGED "client.audio.effect.changed"
#define RR_AUDIO_EFFECT_MAX 8
typedef struct {
   char action;   /* A add/start, D delete, R input, O output */
   unsigned slot; /* 0 = next free for A */
   char factory[96];
   char source[64];   /* decoded 16 kHz mono stream ID */
   char output;       /* O: M disconnect, L/R mixer channel, S both */
   unsigned channel;  /* 0 mono/left, 1 right (stereo plugins only) */
   unsigned channels; /* A: plugin audio layout 1 mono / 2 stereo (persistent) */
} rr_audio_effect_request_t;
void audio_request_effect_block(const rr_audio_effect_request_t *request);
/* Apply Audio Devices selections on the core event domain, not GTK. */
#define RRCLIENT_AUDIO_DEVICES_APPLY "client.audio.devices.apply"
#define RRCLIENT_AUDIO_DEVICES_RESULT "client.audio.devices.result"
typedef struct {
   bool applied;
   char status[192];
} rr_audio_devices_result_t;
void audio_request_devices_apply(void);
/* Explicit operator re-enable of a failed microphone graph source.
 * This creates a new capture worker; never changes PTT or graph wiring. */
#define RRCLIENT_AUDIO_CAPTURE_ENABLE "client.audio.capture.enable"
typedef struct {
   char source[64];
} rr_audio_capture_enable_request_t;
void audio_request_capture_enable(const char *source);

#define RRCLIENT_AUDIO_CONTROL_REQUEST "client.audio.control.request"
typedef enum {
   RR_AUDIO_CONTROL_MASTER = 1,
   RR_AUDIO_CONTROL_EAR,
   RR_AUDIO_CONTROL_STREAM,
   RR_AUDIO_CONTROL_INPUT_GAIN,
   RR_AUDIO_CONTROL_PORT_GAIN,
   RR_AUDIO_CONTROL_EFFECT_PARAMETER,
   RR_AUDIO_CONTROL_EFFECT_STRING,
   RR_AUDIO_CONTROL_MIC_TX_ROUTE,
   RR_AUDIO_CONTROL_MIC_TX_CHANNEL, /* channel=0/1; percent=connect (0/1) */
   RR_AUDIO_CONTROL_DEVICE_MIXER,   /* stream=sink ID, element=source, output='A'/'D'/'C'/'U' or 'L'/'R'/'S' */
   RR_AUDIO_CONTROL_ROOM_ROUTE      /* Stable server + room route, including when no RX stream exists */
} rr_audio_control_kind_t;
typedef struct {
   rr_audio_control_kind_t kind;
   unsigned channel;
   int percent;
   double gain_db;
   char stream[64];
   char element[96], property[96];
   char string_value[256];
   char server_profile[128], room_name[128]; /* ROOM_ROUTE only */
   char output;
} rr_audio_control_request_t;
/* Persistent numeric graph edges. Each destination socket owns one
 * binding; source identity may occur on any number of edges. */
typedef struct {
   char source[64], target[64], element[96], property[96];
   rr_audio_control_kind_t kind;
   unsigned channel;
} rr_audio_cv_binding_t;
size_t audio_cv_bindings_snapshot(rr_audio_cv_binding_t *out, size_t capacity);
void audio_request_cv_binding(const rr_audio_cv_binding_t *binding, bool connect);
void audio_request_cv_forget_source(const char *source);
/* Native-clock IQ graph requests are handled only on the audio core
 * context. Socket IDs are persistent, independent of labels/position. */
#define RRCLIENT_AUDIO_IQ_REQUEST "client.audio.iq.request"
#define RRCLIENT_IQ_SOURCE_SOCKET 4096u
#define RRCLIENT_IQ_BLOCK_MAX 16u
typedef struct {
   char action; /* A=add, D=delete, C=connect, X=disconnect */
   char kind;   /* S=splitter, C=combiner (create only) */
   unsigned slot;
   char source[64], destination[64];
   uint32_t source_socket, destination_socket;
} rr_audio_iq_request_t;
bool audio_request_iq_block(const rr_audio_iq_request_t *request);
/* Core-domain, synchronous borrowed raw-IQ input; never routes through PCM. */
struct rrp_bridge_iq_frame;
void audio_iq_receive(const char *source, const struct rrp_bridge_iq_frame *frame);
/* Core-context-only TCI IQ ingest. Network callbacks supply owned bytes
 * via a bounded context dispatch; no GTK or WebSocket in the DSP graph. */
void audio_tci_iq_receive(unsigned slot,unsigned receiver,unsigned epoch,
                          uint64_t center_hz,bool discontinuity,
                          const uint8_t *packet,size_t length);
/* TCI RX audio is a native source; the normal PCM graph decides all sinks. */
void audio_tci_pcm_receive(unsigned slot,unsigned receiver,
                           const uint8_t *packet,size_t length);

/* Asynchronous GTK -> core dispatch; do not mutate fwdsp or routing state on GTK. */
void audio_request_rx_volume(int percent);
void audio_request_rx_channel_volume(unsigned channel, int percent);
void audio_request_rx_stream_route(const char *id, char output);
/* Persist and apply the RX route by stable server/room, even when offline. */
void audio_request_room_route(const char *profile, const char *room, char output);
/* A = add independent mixer for selected speaker, D = remove mixer,
 * L/R/S = connect source to mixer ear(s), M = disconnect source.
 * Both endpoints use their stable routing graph IDs. */
void audio_request_device_mixer(const char *sink_id, const char *source, char action);
/* Create a speaker mixer at 16/44.1/48 kHz; source PCM is resampled at ingress. */
void audio_request_device_mixer_rate(const char *sink_id, unsigned rate);
/* Route local microphone into a real rig TX media channel (RX UUID),
 * "auto" follows the selected TX channel, "none" disconnects. */
void audio_request_mic_tx_route(const char *rx_uuid);
/* Patch one mono microphone output to either TX mixer ear independently.
 * Two connections are allowed; TX encoder ultimately downmixes both. */
void audio_request_mic_tx_channel(unsigned channel, bool connect);
void audio_request_rx_input_gain(const char *id, unsigned channel, double gain_db);
void audio_request_port_gain(const char *id, unsigned channel, double gain_db);
void audio_request_effect_parameter(const char *processor, const char *element, const char *property, double value);
void audio_request_effect_string(const char *processor, const char *element, const char *property, const char *value);
extern bool audio_set_rx_volume(int percent);
extern bool audio_set_rx_channel_volume(unsigned channel, int percent);
extern bool audio_set_tx_volume(int percent);
struct rrclient_rx_audio {
   const char *uuid, *codec;
   const char *room;
   uint32_t source_rate_hz;
};
/* Per-server room routing: L/R/S (both ears)/M. Independent of UI selection. */
char audio_room_route(const char *server, const char *room);
bool audio_set_room_route(const char *server, const char *room, char output);
/* Snapshot of all subscribed native RX streams, across connections. Opaque IDs survive codec changes; use only on the client main loop. Returns total count. */
struct rrclient_rx_stream {
   char id[64], server[512], room[128], uuid[64], codec[5];
   char output;
   uint32_t source_rate_hz;
   bool active_rx; /* selected radio's RX alias: rig.src */
   bool active_tx; /* real TX capability: selected rig exposes rig.sink */
};
size_t audio_rx_streams(struct rrclient_rx_stream *streams, size_t capacity);
/* AF visualization request/reply. Only core reads RX route inventory;
 * GTK receives an owned spectrum sample, never a route pointer. */
#define RRCLIENT_AF_SPECTRUM_REQUEST "client.audio.af-spectrum.request"
#define RRCLIENT_AF_SPECTRUM_RESULT "client.audio.af-spectrum.result"
typedef struct {
   guint64 request_id;
   char server[512], room[128];
   /* M = heard mix, L/R = heard ear, A = combined stereo, S = explicit decoder stream. */
   char source;
   char stream[64];
} rrclient_af_spectrum_request_t;
typedef struct {
   guint64 request_id;
   bool ready;
   bool stereo;
   /* Highest meaningful AF frequency for the selected source, bounded by the 16 kHz analyzer Nyquist. Zero means metadata unavailable. */
   uint32_t max_hz, fft_rate_hz;
   float bins[RR_AF_BINS];
   float left[RR_AF_BINS], right[RR_AF_BINS]; /* final mixer channels, for stereo overlay */
} rrclient_af_spectrum_result_t;
#define RRCLIENT_AUDIO_SNAPSHOT_REQUEST "client.audio.snapshot.request"
#define RRCLIENT_AUDIO_SNAPSHOT_RESULT "client.audio.snapshot.result"
typedef struct {
   uint32_t count;
   struct rrclient_rx_stream streams[];
} rr_audio_stream_snapshot_t;

/* Persist an explicit PCM source -> RX mixer wire in the shared graph.
 * Used by terminal and headless clients; channel mask: 0, L=1, R=2, both=3. */
bool audio_graph_monitor_wire_set(const char *source, const char *bus, unsigned mask);
bool audio_set_rx_stream_route(const char *id, char output);
/* Synchronize this connection's subscribed decoders without stopping muted ones. */
void audio_sync_rx_channels(const struct rrclient_rx_audio *channels, size_t count);

extern bool audio_switch_codec(const char *codec, bool is_tx);
extern void audio_stop_codec(bool is_tx);

extern void try_send_next_frame(rrconn_t *cptr);

#endif // !defined(__rrclient_audio_h)
