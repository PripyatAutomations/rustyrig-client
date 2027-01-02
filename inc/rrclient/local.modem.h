// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_LOCAL_MODEM_H
#define RRCLIENT_LOCAL_MODEM_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <librustyaxe/event-bus.h>
#include <librustyrig/modem-link.h>
#include <librustyrig/block.registry.h>
#define RR_LOCAL_MODEM_MAX 8
#define RR_REMOTE_MODEM_SLOTS 32
#define RR_LOCAL_MODEM_REMOTE_RESET "client.modem.decoder.remote-reset"
#define RR_LOCAL_MODEM_STREAMS 48
#define RR_LOCAL_MODEM_TEXT 2048
#define RR_LOCAL_MODEM_REQUEST "client.modem.decoder.request"
#define RR_LOCAL_MODEM_RESULT "client.modem.decoder.snapshot"
#define RR_LOCAL_MODEM_ROUTE_RESULT "client.modem.decoder.route-result"
#define RR_LOCAL_MODEM_DECODE "client.modem.decoder.decode"
#define RR_LOCAL_MODEM_STREAM_RX "client.modem.stream.rx"
#define RR_LOCAL_MODEM_PACKET_RX "client.modem.packet.rx"
#define RR_LOCAL_MODEM_LINK_STATUS "client.modem.packet.status"
typedef struct {
   unsigned slot;
   uint8_t port;
   unsigned length;
   uint8_t bytes[RR_MODEM_LINK_MAX_PACKET];
} rr_local_modem_packet_rx_t;
/* Event length is offsetof(rr_local_modem_packet_rx_t,bytes) + length.
 * The payload is opaque and stays local; recipients must validate length. */
typedef struct {
   unsigned slot;
   char engine[16];
   rr_modem_link_status_t status;
} rr_local_modem_link_status_event_t;
typedef struct {
   unsigned slot;
   unsigned length;
   char bytes[256];
} rr_local_modem_stream_rx_t;
typedef struct {
   unsigned slot;
   char source[64], engine[16], mode[24];
   uint64_t frequency_hz; /* RF dial frequency at decode time; 0 = unavailable. */
   char receiver_origin[1024]; /* Decode-time url: or room: identity; empty means unresolved. */
   char receiver_grid[16]; /* Captured Maidenhead locator, empty if unknown. */
   char line[RR_LOCAL_MODEM_TEXT];
} rr_local_modem_decode_t;
typedef enum {
   RR_LOCAL_MODEM_SNAPSHOT = 1,
   RR_LOCAL_MODEM_START,
   RR_LOCAL_MODEM_STOP,
   RR_LOCAL_MODEM_ROUTE,
   RR_LOCAL_MODEM_TX_ROUTE,
   RR_LOCAL_MODEM_PTT_ROUTE,
   RR_LOCAL_MODEM_SET_TX_ENABLED,
   RR_LOCAL_MODEM_SEND_TEXT,
   RR_LOCAL_MODEM_STREAM_BEGIN,
   RR_LOCAL_MODEM_STREAM_DATA,
   RR_LOCAL_MODEM_STREAM_END,
   RR_LOCAL_MODEM_STREAM_ABORT,
   RR_LOCAL_MODEM_SET_TIME_OFFSET,
   RR_LOCAL_MODEM_RECONFIGURE /* Change worker in the same slot; rollback on launch failure. */
} rr_local_modem_action_t;
typedef struct {
   rr_local_modem_action_t action;
   unsigned slot; /* 1..8; 0 = first free slot on START */
   char source[64];
   char engine[16];    /* psk / olivia / ft8 / rtty / etc. */
   char option[24];    /* BPSK31 or Olivia tones */
   unsigned value;     /* carrier Hz or Olivia bandwidth */
   int time_offset_ms; /* SET_TIME_OFFSET: signed local FT8 slot correction */
   bool tx_enabled;    /* Opt-in TX routing; does not authorize PTT */
   char text[256];     /* SEND_TEXT / STREAM_DATA: bounded UTF-8 payload */
   uint64_t route_cookie; /* Optional local RX route acknowledgement. */
} rr_local_modem_request_t;
typedef struct {
   uint64_t cookie;
   unsigned slot;
   bool accepted;
   char status[192];
} rr_local_modem_route_result_t;
typedef struct {
   unsigned slot, value;
   bool running, tx_enabled, stream_active, tx_on;
   char source[64], engine[16], option[24];
   guint64 drops, received;
   gint64 tx_started_us;    /* Monotonic clock of confirmed key-down; zero in RX */
   gint64 tx_release_at_us; /* Confirmed waveform drain + unkey delay; 0 until scheduled */
   gint64 tx_timeout_at_us; /* Absolute safety timeout for this keyed session */
   rr_modem_link_status_t link; /* TNC telemetry, never PTT authority */
   char text[RR_LOCAL_MODEM_TEXT];
} rr_local_modem_entry_t;
/* Snapshot one slot under the decoder lock; safe for RustyScript and UIs. */
bool rr_local_modem_get(unsigned slot, rr_local_modem_entry_t *out);
/* Read-only, core-thread source-to-VFO lookup for modem metadata and scripts.
 * Returns false on missing/ambiguous upstream tuning; never selects a
 * global/default rig. ID is a stable local VFO path or remote VFO UUID. */
bool rr_local_modem_source_vfo(const char *source,char *vfo_id,size_t capacity,
                               uint64_t *dial_hz);
extern const rr_block_property_provider_t rr_local_modem_property_provider;
bool rr_local_modem_property_slot(const char *id, unsigned *slot);
rr_control_result_t rr_local_modem_configure(unsigned slot,const char *engine,const char *mode,unsigned value);
typedef struct {
   unsigned count, sources;
   rr_local_modem_entry_t entries[RR_LOCAL_MODEM_MAX];
   char source_id[RR_LOCAL_MODEM_STREAMS][64];
   char status[192];
} rr_local_modem_snapshot_t;
/* One immutable inventory used by the core routing graph. RX is currently connected to a decoded PCM source; TX/PTT ports are reserved, not armed. */
typedef struct {
   unsigned slot;
   unsigned input_rate_hz; /* Actual worker PCM clock, not the speaker mix rate. */
   bool tx_enabled, tx_running;
   guint64 pcm_rx_frames, pcm_rx_dropped, pcm_tx_frames, pcm_tx_dropped;
   gint64 pcm_last_rx_us;
   char source[64], engine[16];
   char tx_target[64], ptt_target[64]; /* Planned rig routes, not TX grants. */
} rr_local_modem_route_t;
size_t rr_local_modem_routes(rr_local_modem_route_t *routes, size_t capacity);
/* Client-wide manual correction: corrected UTC = system UTC + offset.
 * The OS clock and monotonic durations are never modified. */
int rr_local_modem_time_offset_ms(void);
int64_t rr_local_modem_corrected_time_us(void);
void rr_local_modem_init(void);
void rr_local_modem_feed(const char *source, const int16_t *pcm, size_t frames);
/* Capture-clock-aware input: no implicit 16k-to-HQ upsampling. */
void rr_local_modem_feed_rate(const char *source, const int16_t *pcm, size_t frames, unsigned rate_hz);
/* Core-only: true when a live modem is wired to the named capture port. */
bool rr_local_modem_source_wants(const char *source);
void rr_local_modem_shutdown(void);
void rr_local_modem_request(const rr_local_modem_request_t *request);
/* Live registry, refreshed at startup and on core.rehash. Fields are copied
 * across GTK/core threads; no borrowed mutable descriptor pointers.
 * Unrecognized executable names are registered RX-only, never TX. */
typedef struct {
   char engine[16];
   char executable[64];
   unsigned capabilities;
   bool available;
} rr_local_modem_worker_t;
size_t rr_local_modem_registry_count(void);
bool rr_local_modem_registry_at(size_t index, rr_local_modem_worker_t *out);
bool rr_local_modem_engine_cap(const char *engine, unsigned capability);
/* True when an executable decoder worker is installed locally. */
bool rr_local_modem_worker_available(const char *engine);
/* Atomic signal: local modem owns the TX encoder, so mic PCM must be muted. */
bool rr_local_modem_tx_in_progress(void);
bool cmd_local_modem(int argc, char **argv);
#endif
