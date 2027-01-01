// SPDX-License-Identifier: GPL-2.0-only
/* One codec, queue, mixer pair and transport destination per remote TX room.
 * The media UUID is the key, never the selected GTK tab or server rig ordinal.
 * Physical/server-side rigN graph routing is deliberately untouched.
 */
#include <rrclient/roomtx.h>
#include <rrclient/roomtx.codec-policy.h>
#include <rrclient/audio.h>
#include <rrclient/audio.engine.h>
#include <rrclient/local.modem.h>
#include <rrclient/logic.model.h>
#include <stdio.h>
#include <rrclient/media.h>
#include <rrclient/cmd.h> /* struct rr_client_media_chan */
#include <rrclient/rrclient.h>
#include <rrclient/connman.h>
#include <rrclient/connection.state.h>
#include <rrclient/database.h>
#include <rrclient/vfo.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <librrprotocol/rrprotocol.h>
#include <librrprotocol/codecneg.h>
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <librustyscript/signal.gate.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>

#define ROOMTX_QUEUE_LIMIT 8
#define ROOMTX_BIND_EVENT "client.audio.roomtx.bind"
typedef struct {
   gint generation;
   unsigned frames, rate, lanes;
   bool contract_update;
   int codec_fd; /* Core gives the worker ownership of a duplicated IPC fd. */
   char codec[5], tx_uuid[64];
   uint8_t stream;
   int16_t pcm[960 * 2];
} roomtx_packet_t;
typedef struct {
   char source[64];
   unsigned source_channel;
} roomtx_pcm_pin_t;
typedef struct roomtx {
   struct roomtx *next;
   char rx_uuid[64], profile[256], room[128];
   char lq_id[64], hq_id[64], tx_id[64], identity[64];
   roomtx_pcm_pin_t pcm[2][2]; /* [LQ/HQ][destination L/R] */
   char ptt_source[2][64];
   unsigned derived_ptt_armed; /* a valid LOW must precede each new HIGH */
   volatile gint pcm_lanes[2];
   rr_audio_engine_t *lq, *hq;
   rr_pcm_resampler_t *hq_src, *hq_codec_src;
   unsigned hq_rate;
   int16_t hq_codec_pending[960 * 2];
   size_t hq_codec_pending_count;
   unsigned hq_codec_pending_lanes;
   GAsyncQueue *queue;
   GThread *encoder_thread;
   GMutex contract_lock; /* Core publishes only the authorized codec contract. */
   volatile gint worker_stop;
   char worker_codec[5], worker_tx_uuid[64]; /* Encoder-thread owned. */
   uint8_t worker_stream;
   int worker_fd; /* Worker owns this descriptor until next contract. */
   gboolean codec_installed; /* Core only. */
   gint installed_generation; /* Last PCM generation with a queued IPC fd. */
   volatile gint codec_write_failed;
   volatile gint worker_pcm_no_codec, worker_pcm_written;
   gint64 codec_start_attempt_us, codec_start_warn_us, codec_health_check_us;
   volatile gint pending, generation, ready;
   char codec[5], tx_uuid[64];
   uint8_t stream;
   uint32_t sequence;
   gint64 last_failure_log;
   gint64 ptt_since_us, last_grant_probe_us;
   const char *last_grant_problem, *last_signal_problem;
   uint64_t sent_frames;
   volatile gint granted, ptt_asserted, codec_pcm_rate;
   unsigned control_levels;
   bool controls_published;
   volatile gint pcm_seen, pcm_nonzero, pcm_enqueued, pcm_encoded, frames_sent;
   volatile gint pcm_channel_missing;
   volatile gint queue_dropped, encode_failed, send_failed, pcm_format_rejected;
   volatile gint setup_sent, setup_failed;
   gint64 grant_since_us, last_diag_us, last_encoder_warn_us, last_setup_warn_us;
   gint64 last_worker_slow_log_us;
   int16_t hq_pending[320 * 2];
   size_t hq_pending_count;
   unsigned hq_pending_lanes;
} roomtx_t;
typedef struct { char transport[64], source[64]; bool ptt; unsigned lanes, source_channel; } roomtx_bind_t;
typedef struct { roomtx_t *room; const char *codec; const void *data;
                 size_t bytes; bool setup; } roomtx_encoded_work_t;
typedef struct { roomtx_t *room; roomtx_packet_t *packet; } roomtx_work_t;
/* Use the same authenticated transport-profile readiness as Remote Routing.
 * The connection-state wrapper additionally requires 'active', which can be
 * false on a usable native WSS session and used to suppress all room TX
 * grant checks, audio queues and encoded frames. */
static bool roomtx_profile_connected(const char *profile, rrconn_t **out) {
   rrconn_t *conn = profile ? rrclient_connection_find(profile) : NULL;
   if (out) *out = conn;
   return conn && conn->is_ws && conn->authenticated &&
          rrclient_connection_state(profile) > 0;
}
static roomtx_t *roomtx_rooms;
G_LOCK_DEFINE_STATIC(roomtx_registry);
static volatile gint roomtx_running;
static volatile gint roomtx_any_granted;
static GSource *roomtx_source;
static gpointer roomtx_encoder_worker(gpointer data);

bool rr_roomtx_any_ptt_asserted(void) {
   bool active=false;
   G_LOCK(roomtx_registry);
   for(roomtx_t *r=roomtx_rooms;r;r=r->next)
      if(g_atomic_int_get(&r->ptt_asserted)) { active=true; break; }
   G_UNLOCK(roomtx_registry);
   return active;
}
static roomtx_t *roomtx_find(const char *rx_uuid) {
   if (!rx_uuid) return NULL;
   for (roomtx_t *r = roomtx_rooms; r; r = r->next)
      if (!strcmp(r->rx_uuid, rx_uuid)) return r;
   return NULL;
}
/* Stable control identities are short enough for the logic graph even when
 * the transport's public block ID consumes the whole graph ID buffer. */
static void roomtx_control_name(const roomtx_t *r, unsigned lane,
                                unsigned pin, char out[64]) {
   g_snprintf(out, 64, "roomtx.%s.%s.%s", r->rx_uuid,
              lane ? "hq" : "lq", pin ? "ptt" : "tx");
}
bool rr_roomtx_control_source(const char *transport_id, unsigned output_pin,
                              char *out, size_t capacity) {
   if (!transport_id || !out || !capacity || output_pin > 1) {
      return false;
   }
   out[0] = 0;
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      for (unsigned lane = 0; lane < 2; lane++) {
         if (!strcmp(transport_id, lane ? r->hq_id : r->lq_id)) {
            char name[64];
            roomtx_control_name(r, lane, output_pin, name);
            return g_strlcpy(out, name, capacity) < capacity;
         }
      }
   }
   return false;
}
bool rr_roomtx_control_registered(const char *source) {
   if (!source || !*source) {
      return false;
   }
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      for (unsigned lane = 0; lane < 2; lane++) {
         for (unsigned pin = 0; pin < 2; pin++) {
            char id[64];
            roomtx_control_name(r, lane, pin, id);
            if (!strcmp(source, id)) {
               return true;
            }
         }
      }
   }
   return false;
}
bool rr_roomtx_control_graph_link(rr_audio_graph_t *graph, const char *source,
                                  const char *sink, unsigned sink_socket) {
   if (!graph || !source || !sink) {
      return false;
   }
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      for (unsigned lane = 0; lane < 2; lane++) {
         for (unsigned pin = 0; pin < 2; pin++) {
            char name[64];
            roomtx_control_name(r, lane, pin, name);
            if (!strcmp(source, name)) {
               return rr_audio_graph_port_connect(graph,
                  lane ? r->hq_id : r->lq_id,
                  pin ? RR_ROOMTX_PTT_ACTIVE_SOCKET : RR_ROOMTX_TX_ACTIVE_SOCKET,
                  sink, sink_socket, NULL);
            }
         }
      }
   }
   return false;
}
static void roomtx_sync_controls(roomtx_t *r) {
   const bool granted = g_atomic_int_get(&r->granted) != 0;
   const bool transmitting = granted && g_atomic_int_get(&r->ptt_asserted) != 0;
   /* Pin 1 is *our* active PTT, never merely a reserved TX grant.
    * The separate TX ACTIVE output still needs authoritative server
    * occupancy to include transmissions by other users. */
   const unsigned levels = (granted ? 1u : 0u) | (transmitting ? 2u : 0u);
   if (r->controls_published && r->control_levels == levels) {
      return;
   }
   r->controls_published = true;
   r->control_levels = levels;
   for (unsigned lane = 0; lane < 2; lane++) {
      for (unsigned pin = 0; pin < 2; pin++) {
         char name[64];
         roomtx_control_name(r, lane, pin, name);
         rr_logic_signal(name, true, (levels & (pin ? 2u : 1u)) != 0);
      }
   }
}
static roomtx_t *roomtx_from_identity(const char *identity) {
   if (!identity) return NULL;
   for (roomtx_t *r = roomtx_rooms; r; r = r->next)
      if (!strcmp(r->identity, identity)) return r;
   return NULL;
}
static void roomtx_queue(const int16_t *pcm, size_t frames, unsigned mask,
                         unsigned rate, roomtx_t *r) {
   if (!r || !r->queue || !pcm || !frames || frames > 960) return;
   if (g_atomic_int_get(&r->pending) >= ROOMTX_QUEUE_LIMIT) {
      g_atomic_int_inc(&r->queue_dropped);
      return;
   }
   roomtx_packet_t *p = g_new(roomtx_packet_t, 1);
   p->frames = (unsigned)frames;
   p->rate = rate;
   p->lanes = mask & (unsigned)g_atomic_int_get(&r->pcm_lanes[rate != 16000]);
   if (!p->lanes) {
      g_free(p);
      return;
   }
   p->generation = g_atomic_int_get(&r->generation);
   memcpy(p->pcm, pcm, frames * 2 * sizeof(*pcm));
   g_atomic_int_inc(&r->pending);
   g_atomic_int_inc(&r->pcm_enqueued);
   g_async_queue_push(r->queue, p);
}
static void roomtx_lq_output(const int16_t *pcm, size_t frames,
                             unsigned mask, void *user) {
   roomtx_queue(pcm, frames, mask, 16000, user);
}
static void roomtx_hq_output(const int16_t *pcm, size_t frames,
                             unsigned mask, void *user) {
   roomtx_t *r = user;
   roomtx_queue(pcm, frames, mask, r ? r->hq_rate : 0, r);
}
static char *roomtx_source_key(roomtx_t *r, bool hq) {
   return g_strdup_printf("audio.graph.room-transport.%s.tx.%s.source",
                          r->rx_uuid, hq ? "hq" : "lq");
}
/* Per-input mono streams are internal to the transport mixer. External
 * graph cables independently name their producer and output channel. */
static const char *roomtx_input_stream(unsigned channel) {
   return channel ? "input.r" : "input.l";
}
static unsigned roomtx_pcm_mask(const roomtx_t *r, bool hq) {
   return (unsigned)g_atomic_int_get(&r->pcm_lanes[hq]);
}
static unsigned roomtx_source_mask(const roomtx_t *r, bool hq, const char *source) {
   unsigned mask = 0;
   for (unsigned pin = 0; pin < 2; pin++) {
      if (r->pcm[hq][pin].source[0] && !strcmp(r->pcm[hq][pin].source, source)) {
         mask |= 1u << pin;
      }
   }
   return mask;
}
static const char *roomtx_source_text(const roomtx_t *r, bool hq, char out[160]) {
   const roomtx_pcm_pin_t *pins = r->pcm[hq];
   g_snprintf(out, 160, "L=%s/%c R=%s/%c",
      pins[0].source[0] ? pins[0].source : "(unwired)", pins[0].source_channel ? 'R' : 'L',
      pins[1].source[0] ? pins[1].source : "(unwired)", pins[1].source_channel ? 'R' : 'L');
   return out;
}
static void roomtx_set_binding(roomtx_t *r, bool hq, const roomtx_pcm_pin_t pins[2]) {
   rr_audio_engine_t *engine = hq ? r->hq : r->lq;
   unsigned mask = 0;
   gboolean changed = FALSE;
   G_LOCK(roomtx_registry);
   for (unsigned ch = 0; ch < 2; ch++) {
      if (pins[ch].source[0]) {
         mask |= 1u << ch;
      }
      roomtx_pcm_pin_t *old = &r->pcm[hq][ch];
      if (!strcmp(old->source, pins[ch].source) &&
          old->source_channel == pins[ch].source_channel) {
         continue;
      }
      changed = TRUE;
      if (engine) {
         rr_audio_engine_remove_stream(engine, roomtx_input_stream(ch));
      }
      *old = pins[ch];
   }
   g_atomic_int_set(&r->pcm_lanes[hq], mask);
   if (changed) {
      g_atomic_int_inc(&r->generation);
   }
   G_UNLOCK(roomtx_registry);
   /* The generation was advanced while the binding lock was held.
    * Only the encoder worker resets its SRC accumulators. */
}
/* One Boolean cable per transport input, with independent levels. */
static char *roomtx_ptt_key(const roomtx_t *r, unsigned lane) {
   return g_strdup_printf("audio.graph.room-transport.%s.tx.ptt.%s.source",
                          r->rx_uuid, lane ? "hq" : "lq");
}
/* Offline transports use the exact same persisted key as live rooms.
 * Validate the UUID and suffix; never instantiate or key a transmitter
 * merely because a saved route is edited. */
static char *roomtx_offline_ptt_key(const char *id) {
   const char *prefix = "room.audio.";
   if (!id || !g_str_has_prefix(id, prefix)) {
      return NULL;
   }
   const char *uuid = id + strlen(prefix);
   const char *suffix = strchr(uuid, '.');
   if (!suffix || suffix - uuid != 36) {
      return NULL;
   }
   char *identity = g_strndup(uuid, 36);
   if (!g_uuid_string_is_valid(identity)) {
      g_free(identity);
      return NULL;
   }
   const char *lane = !strcmp(suffix, ".transport.lq") ? "lq" :
                      !strcmp(suffix, ".transport.hq") ? "hq" : NULL;
   char *key = lane ? g_strdup_printf("audio.graph.room-transport.%s.tx.ptt.%s.source",
                                      identity, lane) : NULL;
   g_free(identity);
   return key;
}
static gboolean roomtx_ptt_wired(const roomtx_t *r) {
   return r->ptt_source[0][0] || r->ptt_source[1][0];
}
static gboolean roomtx_ptt_lane_wired(const roomtx_t *r, bool hq) {
   return r && r->ptt_source[hq][0];
}
static gboolean roomtx_ptt_lane_high(const roomtx_t *r, bool hq) {
   return roomtx_ptt_lane_wired(r, hq) &&
          (g_atomic_int_get(&r->ptt_asserted) & (1 << hq));
}
static gboolean roomtx_direct_ptt_source(const char *source) {
   if (!source || !*source) return TRUE; /* explicit disconnect */
   if (!strcmp(source, RRCLIENT_ROUTING_PTT_LOCAL)) return TRUE;
   unsigned slot = 0;
   char tail = 0;
   if (sscanf(source, "modem%u.ptt%c", &slot, &tail) != 1 ||
       slot < 1 || slot > RR_LOCAL_MODEM_MAX) return FALSE;
   char canonical[64];
   g_snprintf(canonical, sizeof(canonical), "modem%u.ptt", slot);
   return !strcmp(source, canonical);
}
static gboolean roomtx_valid_ptt_source(const char *source) {
   if (!source || !*source) {
      return TRUE;
   }
   if (strlen(source) >= RR_CONTROL_NAME_LEN || !g_utf8_validate(source, -1, NULL)) {
      return FALSE;
   }
   for (const char *c = source; *c; c++) {
      if (!g_ascii_isalnum(*c) && *c != '.' && *c != '_' && *c != '-') {
         return FALSE;
      }
   }
   return TRUE;
}
/* Prevent stale FIR samples from an earlier keyed interval from entering
 * the next room TX session. Runs on the serialized core control path. */
static void roomtx_encoder_reset_pcm(roomtx_t *r) {
   r->hq_pending_count = 0;
   r->hq_pending_lanes = 0;
   r->hq_codec_pending_count = 0;
   r->hq_codec_pending_lanes = 0;
   if (r->hq_src) rr_pcm_resampler_reset(r->hq_src);
   if (r->hq_codec_src) rr_pcm_resampler_reset(r->hq_codec_src);
}
static void roomtx_ptt_signal_core(const rr_event_message_t *event, void *unused) {
   (void)unused;
   if (!event || !event->payload ||
       event->length != sizeof(rrclient_routing_ptt_signal_t)) return;
   const rrclient_routing_ptt_signal_t *signal = event->payload;
   if (!memchr(signal->source, 0, sizeof(signal->source))) return;
   /* Every Boolean consumer receives the same level, including CV sinks
    * and logic gates; it does not depend on opening the GTK patchbay. */
   rr_logic_signal(signal->source, true, signal->raised);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      const gint previous = g_atomic_int_get(&r->ptt_asserted);
      gint current = previous;
      for (unsigned lane = 0; lane < 2; lane++) {
         if (!r->ptt_source[lane][0] || strcmp(r->ptt_source[lane], signal->source)) {
            continue;
         }
         if (signal->raised && rrclient_ptt_allowed()) {
            current |= 1 << lane;
         } else {
            current &= ~(1 << lane);
         }
      }
      if (previous != current) {
         g_atomic_int_set(&r->ptt_asserted, current);
         r->ptt_since_us = current ? g_get_monotonic_time() : 0;
         r->last_grant_probe_us = 0;
         r->last_grant_problem = NULL;
         r->last_signal_problem = NULL;
         g_atomic_int_inc(&r->generation);
         /* Generation invalidates worker PCM state. */
         Log(LOG_DEBUG, "audio.roomtx",
             "Room TX control: room=%s source=%s level=%s lane-mask=%x",
             r->room, signal->source, signal->raised ? "HIGH" : "LOW",
             (unsigned)current);
         roomtx_sync_controls(r);
      }
   }
   /* A Boolean source may feed other graph consumers instead of TX. */
}
static void roomtx_bind_core(const rr_event_message_t *event, void *unused) {
   (void)unused;
   if (!event || !event->payload || event->length != sizeof(roomtx_bind_t)) return;
   const roomtx_bind_t *req = event->payload;
   if (!memchr(req->transport, 0, sizeof(req->transport)) ||
       !memchr(req->source, 0, sizeof(req->source))) return;
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      if (req->ptt && (!strcmp(req->transport, r->lq_id) ||
                       !strcmp(req->transport, r->hq_id))) {
         const unsigned lane = !strcmp(req->transport, r->hq_id);
         bool valid = false, high = false;
         if (!roomtx_valid_ptt_source(req->source) ||
             (!roomtx_direct_ptt_source(req->source) &&
              !rr_logic_output(req->source, &valid, &high))) {
            Log(LOG_WARN, "audio.roomtx",
                "Cannot connect %s to %s PTT IN: source is not a registered Boolean/CV output.",
                req->source, req->transport);
            return;
         }
         char *key = roomtx_ptt_key(r, lane);
         const bool saved = rrclient_database_setting_set(key, req->source);
         g_free(key);
         if (!saved) {
            Log(LOG_WARN, "audio.roomtx",
                "PTT cable not saved: room=%s input=%s; settings write failed",
                r->room, req->transport);
            return;
         }
         G_LOCK(roomtx_registry);
         g_strlcpy(r->ptt_source[lane], req->source, 64);
         g_atomic_int_and(&r->ptt_asserted, ~(1u << lane));
         r->derived_ptt_armed &= ~(1u << lane);
         g_atomic_int_inc(&r->generation);
         G_UNLOCK(roomtx_registry);
         /* Generation invalidates worker PCM state. */
         event_emit("client.audio.route.changed", NULL, NULL);
         return;
      }
      if (req->ptt) continue;
      bool hq;
      if (!strcmp(req->transport, r->hq_id)) hq = true;
      else if (!strcmp(req->transport, r->lq_id)) hq = false;
      else continue;
      /* Never allow a radio's TX input to loop back from its own RX/TX. */
      if (g_str_has_prefix(req->source, "room.audio.") ||
          g_str_has_prefix(req->source, "roomvoice.")) return;
      if (strchr(req->source, '|')) {
         return;
      }
      const unsigned requested = req->lanes & RR_AG_CHANNEL_STEREO;
      if (!requested || req->source_channel > 2) {
         return;
      }
      roomtx_pcm_pin_t pins[2];
      memcpy(pins, r->pcm[hq], sizeof(pins));
      for (unsigned ch = 0; ch < 2; ch++) {
         if (!(requested & (1u << ch))) {
            continue;
         }
         memset(&pins[ch], 0, sizeof(pins[ch]));
         if (req->source[0]) {
            g_strlcpy(pins[ch].source, req->source, sizeof(pins[ch].source));
            pins[ch].source_channel = req->source_channel == 2 ? ch : req->source_channel;
         }
      }
      char *key = roomtx_source_key(r, hq);
      char *value = g_strdup_printf("v2|%s|%u|%s|%u",
         pins[0].source, pins[0].source_channel,
         pins[1].source, pins[1].source_channel);
      const bool saved = rrclient_database_setting_set(key, value);
      g_free(value);
      g_free(key);
      if (!saved) {
         Log(LOG_WARN,"audio.roomtx",
             "PCM cable not saved: room=%s lane=%s input=%s source=%s; "
             "local settings database write failed; previous cable retained",
             r->room,hq?"HQ":"LQ",req->transport,
             req->source[0]?req->source:"(disconnect)");
         return;
      }
      roomtx_set_binding(r, hq, pins);
      Log(LOG_DEBUG,"audio.roomtx",
          "PCM cable %s: room=%s lane=%s input=%s source=%s rate=%u Hz",
          req->source[0]?"connected":"disconnected",r->room,
          hq?"HQ":"LQ",req->transport,
          req->source[0]?req->source:"(none)",hq?r->hq_rate:16000u);
      audio_roomtx_capture_reconcile();
      event_emit("client.audio.route.changed", NULL, NULL);
      return;
   }
   if (req->ptt) {
      char *key = roomtx_offline_ptt_key(req->transport);
      if (!key) {
         return;
      }
      bool valid = false, high = false;
      if (!roomtx_valid_ptt_source(req->source) ||
          (!roomtx_direct_ptt_source(req->source) &&
           !rr_logic_output(req->source, &valid, &high))) {
         Log(LOG_WARN, "audio.roomtx", "Cannot connect %s to offline %s: invalid PTT source",
             req->source, req->transport);
      } else if (rrclient_database_setting_set(key, req->source)) {
         event_emit("client.audio.route.changed", NULL, NULL);
      } else {
         Log(LOG_WARN, "audio.roomtx", "Cannot save offline PTT cable for %s", req->transport);
      }
      g_free(key);
   }
}
/* Display only: turn the room's stable UUID-backed graph node into its
 * operator-facing backend identity. Never rewrite graph IDs or bindings. */
bool rr_roomtx_display_title(const char *node_id, char *out, size_t capacity) {
   if (!out || !capacity) return false;
   out[0] = 0;
   const char *prefix = "room.audio.";
   if (!node_id || !g_str_has_prefix(node_id, prefix)) return false;
   const char *uuid = node_id + strlen(prefix);
   const roomtx_t *matched = NULL;
   char room[128] = {0};
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      size_t len = strlen(r->rx_uuid);
      if (len && !strncmp(uuid, r->rx_uuid, len) && uuid[len] == '.') {
         g_strlcpy(room, r->room, sizeof(room));
         matched = r;
         break;
      }
   }
   G_UNLOCK(roomtx_registry);
   if (!matched || !room[0]) return false;
   const char *base = (room[0] == '#' || room[0] == '&') ? room + 1 : room;
   const char *rig = g_strrstr(base, "-rig");
   bool numbered = rig && rig > base && g_ascii_isdigit(rig[4]);
   for (const char *p = numbered ? rig + 4 : NULL; p && *p; p++)
      if (!g_ascii_isdigit(*p)) {
         numbered = false;
         break;
      }
   char owner[128];
   if (numbered)
      g_snprintf(owner, sizeof(owner), "%.*s.rig%s", (int)(rig - base), base, rig + 4);
   else
      g_strlcpy(owner, room, sizeof(owner));
   const char *suffix = g_str_has_suffix(node_id, ".transport.lq") ? "tx.lq" :
                        g_str_has_suffix(node_id, ".transport.hq") ? "tx.hq" :
                        g_str_has_suffix(node_id, ".tx") ? "tx" :
                        g_str_has_suffix(node_id, ".rx") ? "rx" : NULL;
   if (!suffix) return false;
   g_snprintf(out, capacity, "%s.%s", owner, suffix);
   return true;
}
unsigned rr_roomtx_codec_pcm_rate(const char *rx_uuid) {
   roomtx_t *r = roomtx_find(rx_uuid);
   return r ? (unsigned)g_atomic_int_get(&r->codec_pcm_rate) : 0;
}
bool rr_roomtx_hq_wired(const char *rx_uuid) {
   bool wired = false;
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next)
      if (rx_uuid && !strcmp(rx_uuid, r->rx_uuid)) {
         wired = roomtx_pcm_mask(r, TRUE) != 0;
         break;
      }
   G_UNLOCK(roomtx_registry);
   return wired;
}
bool rr_roomtx_ptt_binding(const char *transport_id, char *out, size_t capacity) {
   if (!transport_id || !out || !capacity) return false;
   out[0] = 0;
   bool found = false;
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      const bool hq = !strcmp(transport_id, r->hq_id);
      if ((hq || !strcmp(transport_id, r->lq_id)) && r->ptt_source[hq][0]) {
         g_strlcpy(out, r->ptt_source[hq], capacity);
         found = true;
         break;
      }
   }
   G_UNLOCK(roomtx_registry);
   if (!found) {
      char *key = roomtx_offline_ptt_key(transport_id);
      if (key) {
         char *saved = rrclient_database_setting_get(key);
         if (saved && *saved && roomtx_valid_ptt_source(saved)) {
            g_strlcpy(out, saved, capacity);
            found = true;
         }
         g_free(saved);
         g_free(key);
      }
   }
   return found;
}
static void roomtx_request_bind_typed(const char *transport_id,
                                     const char *source, bool ptt, unsigned lanes,
                                     unsigned source_channel) {
   if (!transport_id || strlen(transport_id) >= 64 ||
       (source && strlen(source) >= 64)) return;
   roomtx_bind_t req = {.ptt=ptt, .lanes=lanes, .source_channel=source_channel};
   g_strlcpy(req.transport, transport_id, sizeof(req.transport));
   if (source) g_strlcpy(req.source, source, sizeof(req.source));
   rr_event_message_t message = {.name=ROOMTX_BIND_EVENT, .sender="routing",
                                   .payload=&req, .length=sizeof(req)};
   event_emit_message(&message);
}
void rr_roomtx_request_bind(const char *transport_id, const char *source) {
   roomtx_request_bind_typed(transport_id, source, false,
                             source ? RR_AG_CHANNEL_LEFT : RR_AG_CHANNEL_STEREO, 2);
}
void rr_roomtx_request_bind_channels(const char *transport_id, const char *source, unsigned lanes) {
   if (lanes & RR_AG_CHANNEL_STEREO) {
      roomtx_request_bind_typed(transport_id, source, false, lanes, 2);
   }
}
void rr_roomtx_request_bind_port(const char *transport_id, const char *source,
                                unsigned source_channel, unsigned destination_channel) {
   if (source_channel < 2 && destination_channel < 2) {
      roomtx_request_bind_typed(transport_id, source, false,
                                1u << destination_channel, source_channel);
   }
}
void rr_roomtx_request_ptt_bind(const char *transport_id, const char *source) {
   roomtx_request_bind_typed(transport_id, source, true, 0, 0);
}
void rr_roomtx_seen(const char *rx_uuid, const char *profile, const char *room) {
   if (!rx_uuid || !*rx_uuid || strlen(rx_uuid) > 36 || !profile ||
       strlen(profile) >= 256 || !room || strlen(room) >= 128) return;
   roomtx_t *r = roomtx_find(rx_uuid);
   if (r) {
      if (strcmp(r->profile, profile)) {
         /* A different profile requires a fresh authenticated codec and
          * an independent writer. Retire the old process on core, then
          * invalidate its worker descriptor by generation. */
         if (r->codec_installed) {
            fwdsp_codec_stop_channel(r->codec, true, r->identity);
            r->codec_installed = FALSE;
         }
         g_mutex_lock(&r->contract_lock);
         r->codec[0] = 0;
         r->tx_uuid[0] = 0;
         r->stream = 0;
         g_mutex_unlock(&r->contract_lock);
         r->sequence = 0;
         g_atomic_int_set(&r->ready, 0);
         g_atomic_int_set(&r->ptt_asserted, 0);
         g_strlcpy(r->profile, profile, sizeof(r->profile));
         g_atomic_int_inc(&r->generation);
      }
      return;
   }
   r = g_new0(roomtx_t, 1);
   g_strlcpy(r->rx_uuid, rx_uuid, sizeof(r->rx_uuid));
   g_strlcpy(r->profile, profile, sizeof(r->profile));
   g_strlcpy(r->room, room, sizeof(r->room));
   g_snprintf(r->lq_id, sizeof(r->lq_id), "room.audio.%s.transport.lq", rx_uuid);
   g_snprintf(r->hq_id, sizeof(r->hq_id), "room.audio.%s.transport.hq", rx_uuid);
   g_snprintf(r->tx_id, sizeof(r->tx_id), "room.audio.%s.tx", rx_uuid);
   g_snprintf(r->identity, sizeof(r->identity), "roomtx.%s", rx_uuid);
   r->queue = g_async_queue_new();
   r->worker_fd = -1;
   g_mutex_init(&r->contract_lock);
   r->lq = rr_audio_engine_new_rate_channels(16000, roomtx_lq_output, r);
   r->hq_rate = audio_tx_hq_rate_hz();
   r->hq = rr_audio_engine_new_rate_channels(r->hq_rate, roomtx_hq_output, r);
   if (r->lq && !rr_audio_engine_start(r->lq)) {
      rr_audio_engine_free(r->lq); r->lq = NULL;
   }
   if (r->hq && !rr_audio_engine_start(r->hq)) {
      rr_audio_engine_free(r->hq); r->hq = NULL;
   }
   r->hq_src = rr_pcm_resampler_new(r->hq_rate, 16000);
   /* Codec sample-rate conversion is independent of the configured HQ bus. */
   if (r->hq_rate != 48000)
      r->hq_codec_src = rr_pcm_resampler_new(r->hq_rate, 48000);
   for (unsigned i = 0; i < 2; i++) {
      const bool hq = i != 0;
      char *key = roomtx_source_key(r, hq);
      char *saved = rrclient_database_setting_get(key);
      if (!saved) {
         /* Room TX is never implicitly wired to a microphone. */
         rrclient_database_setting_set(key, "");
         saved = g_strdup("");
      }
      if (saved && g_str_has_prefix(saved, "v2|")) {
         char **parts = g_strsplit(saved, "|", -1);
         if (g_strv_length(parts) == 5) {
            unsigned mask = 0;
            for (unsigned ch = 0; ch < 2; ch++) {
               const char *id = parts[1 + 2 * ch];
               const char *pin = parts[2 + 2 * ch];
               if (*id && strlen(id) < 64 &&
                   (!strcmp(pin, "0") || !strcmp(pin, "1")) &&
                   !g_str_has_prefix(id, "room.audio.") &&
                   !g_str_has_prefix(id, "roomvoice.")) {
                  g_strlcpy(r->pcm[hq][ch].source, id, 64);
                  r->pcm[hq][ch].source_channel = (unsigned)(pin[0] - '0');
                  mask |= 1u << ch;
               }
            }
            g_atomic_int_set(&r->pcm_lanes[hq], mask);
         }
         g_strfreev(parts);
      } else if (saved && *saved) {
         /* Legacy single producer: preserve only its saved channels. */
         unsigned lanes = RR_AG_CHANNEL_LEFT;
         char *separator = strrchr(saved, '|');
         if (separator) {
            *separator = 0;
            lanes = (unsigned)g_ascii_strtoull(separator + 1, NULL, 10);
         }
         if (*saved && strlen(saved) < 64 && lanes && !(lanes & ~RR_AG_CHANNEL_STEREO) &&
             !g_str_has_prefix(saved, "room.audio.") &&
             !g_str_has_prefix(saved, "roomvoice.")) {
            for (unsigned ch = 0; ch < 2; ch++) {
               if (lanes & (1u << ch)) {
                  g_strlcpy(r->pcm[hq][ch].source, saved, 64);
                  r->pcm[hq][ch].source_channel = ch;
               }
            }
            g_atomic_int_set(&r->pcm_lanes[hq], lanes);
         }
      }
      g_free(saved);
      g_free(key);
   }
   /* The retired room-wide input gated both variants. Preserve that
    * explicitly saved behavior as two visible cables, not a hidden gate. */
   char *binding_key = g_strdup_printf("audio.graph.room-transport.%s.tx.ptt.binding", rx_uuid);
   char *saved = rrclient_database_setting_get(binding_key);
   if (saved) {
      char *separator = strchr(saved, '|');
      if (separator && !strchr(separator + 1, '|')) {
         *separator = 0;
         if (strlen(separator + 1) < 64 && roomtx_valid_ptt_source(separator + 1)) {
            for (unsigned lane = 0; lane < 2; lane++) {
               if (!strcmp(saved, r->tx_id) || !strcmp(saved, lane ? r->hq_id : r->lq_id)) {
                  g_strlcpy(r->ptt_source[lane], separator + 1, 64);
               }
            }
         }
      }
   } else {
      char *key = g_strdup_printf("audio.graph.room-transport.%s.tx.ptt.source", rx_uuid);
      char *legacy = rrclient_database_setting_get(key);
      if (legacy && strlen(legacy) < 64 && roomtx_valid_ptt_source(legacy)) {
         g_strlcpy(r->ptt_source[0], legacy, 64);
         g_strlcpy(r->ptt_source[1], legacy, 64);
      }
      g_free(legacy);
      g_free(key);
   }
   g_free(saved);
   g_free(binding_key);
   for (unsigned lane = 0; lane < 2; lane++) {
      char *key = roomtx_ptt_key(r, lane);
      char *value = rrclient_database_setting_get(key);
      if (value) {
         r->ptt_source[lane][0] = 0;
         if (strlen(value) < 64 && roomtx_valid_ptt_source(value)) {
            g_strlcpy(r->ptt_source[lane], value, 64);
         }
      }
      g_free(value);
      g_free(key);
   }
   G_LOCK(roomtx_registry);
   r->next = roomtx_rooms;
   roomtx_rooms = r;
   G_UNLOCK(roomtx_registry);
   roomtx_sync_controls(r);
   r->encoder_thread = g_thread_new("room-tx-encode", roomtx_encoder_worker, r);
   Log(LOG_DEBUG, "audio.roomtx", "Created independent room TX: %s profile=%s", room, profile);
}
/* Caller holds the registry lock so edits cannot repurpose an input
 * while its old producer is still pushing samples. */
static void roomtx_feed_one(roomtx_t *r, bool hq, unsigned dest,
                            const void *pcm, size_t frames,
                            const rr_pcm_stream_format_t *format) {
   rr_audio_engine_t *engine = hq ? r->hq : r->lq;
   const unsigned source_channel = r->pcm[hq][dest].source_channel;
   if (!engine || format->sample_rate_hz != (hq ? r->hq_rate : 16000u) ||
       format->format != RR_PCM_S16LE ||
       (format->channels != 1 && format->channels != 2) ||
       source_channel >= format->channels) {
      g_atomic_int_inc(&r->pcm_format_rejected);
      return;
   }
   const char *stream = roomtx_input_stream(dest);
   const rr_pcm_stream_format_t mono_format = {format->sample_rate_hz, 1, RR_PCM_S16LE};
   rr_pcm_stream_format_t registered = {0};
   if (!rr_audio_engine_stream_format(engine, stream, &registered)) {
      if (!rr_audio_engine_add_stream_format(engine, stream, &mono_format) ||
          !rr_audio_engine_route(engine, stream, dest ? 'R' : 'L')) {
         g_atomic_int_inc(&r->pcm_format_rejected);
         return;
      }
   }
   const int16_t *samples = pcm;
   gboolean nonzero = FALSE;
   for (size_t offset = 0; offset < frames;) {
      int16_t mono[960];
      const size_t count = MIN(frames - offset, G_N_ELEMENTS(mono));
      for (size_t i = 0; i < count; i++) {
         mono[i] = samples[(offset + i) * format->channels + source_channel];
         nonzero |= mono[i] != 0;
      }
      if (!rr_audio_engine_push_pcm(engine, stream, mono, count)) {
         g_atomic_int_inc(&r->pcm_format_rejected);
      }
      offset += count;
   }
   g_atomic_int_inc(&r->pcm_seen);
   if (nonzero) {
      g_atomic_int_inc(&r->pcm_nonzero);
   }
}
bool rr_roomtx_has_any(void) {
   bool any;
   G_LOCK(roomtx_registry);
   any = roomtx_rooms != NULL;
   G_UNLOCK(roomtx_registry);
   return any;
}
bool rr_roomtx_wants_source(const char *source) {
   if (!source || !*source || !g_atomic_int_get(&roomtx_running)) return false;
   bool found = false;
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      if ((r->lq && roomtx_source_mask(r, FALSE, source)) ||
          (r->hq && roomtx_source_mask(r, TRUE, source))) {
         found = true;
         break;
      }
   }
   G_UNLOCK(roomtx_registry);
   return found;
}
/* Exactly one PCM lane is eligible for an authorized room: the codec
 * rate, existing audio cable and matching explicit PTT pin all matter.
 * Keep mixer clock gating and encoder delivery on this same decision. */
static gboolean roomtx_lane_selected(const roomtx_t *r,bool hq) {
   if(!r || !g_atomic_int_get(&r->granted) ||
      !g_atomic_int_get(&r->ptt_asserted)) return FALSE;
   const unsigned rate=(unsigned)g_atomic_int_get(&r->codec_pcm_rate);
   const gboolean lq_ok=(rate==16000 && r->lq &&
      roomtx_pcm_mask(r, FALSE) && roomtx_ptt_lane_high(r,FALSE));
   if(!hq) return lq_ok;
   return r->hq && roomtx_pcm_mask(r, TRUE) &&
      roomtx_ptt_lane_high(r,TRUE) &&
      ((rate==16000 && !lq_ok) || rate==44100 || rate==48000);
}
/* A shared TX mixer is clocked for a room only after that room has
 * explicitly connected the mixer AND received its authenticated TX grant
 * AND asserted its independently wired PTT intent. Legacy global TX mode
 * is not involved in this room-owned graph. */
bool rr_roomtx_source_active(const char *source) {
   if (!source || !*source || !g_atomic_int_get(&roomtx_running) ||
       !g_atomic_int_get(&roomtx_any_granted)) return false;
   bool active = false;
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      if ((roomtx_lane_selected(r,FALSE) && roomtx_source_mask(r, FALSE, source)) ||
          (roomtx_lane_selected(r,TRUE) && roomtx_source_mask(r, TRUE, source))) {
         active = true;
         break;
      }
   }
   G_UNLOCK(roomtx_registry);
   return active;
}
void rr_roomtx_feed_channels(const char *source, const void *pcm, size_t frames,
                             const rr_pcm_stream_format_t *format, unsigned available) {
   if (!source || !pcm || !format || !frames ||
       !g_atomic_int_get(&roomtx_running) ||
       !g_atomic_int_get(&roomtx_any_granted)) {
      return;
   }
   G_LOCK(roomtx_registry);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      for (unsigned hq = 0; hq < 2; hq++) {
         if (!roomtx_lane_selected(r, hq)) {
            continue;
         }
         const unsigned mask = roomtx_source_mask(r, hq, source);
         for (unsigned dest = 0; dest < 2; dest++) {
            if (!(mask & (1u << dest))) {
               continue;
            }
            if (!(available & (1u << r->pcm[hq][dest].source_channel))) {
               g_atomic_int_inc(&r->pcm_channel_missing);
               continue;
            }
            roomtx_feed_one(r, hq, dest, pcm, frames, format);
         }
      }
   }
   G_UNLOCK(roomtx_registry);
}
void rr_roomtx_feed(const char *source, const void *pcm, size_t frames,
                    const rr_pcm_stream_format_t *format) {
   rr_roomtx_feed_channels(source, pcm, frames, format,
      format && format->channels == 2 ? RR_AG_CHANNEL_STEREO : RR_AG_CHANNEL_LEFT);
}
static void roomtx_send_encoded_connection(void *user) {
   roomtx_encoded_work_t *w = user;
   roomtx_t *r = w->room;
   const struct rr_client_media_chan *tx = rrclient_media_tx_for_rx(r->rx_uuid);
   rrconn_t *conn = rrclient_connection_context();
   if (!conn || !tx || !tx->stream_valid || !tx->subscribed ||
       tx->disabled || strcmp(tx->codec, w->codec) ||
       strcmp(tx->uuid, r->tx_uuid) || tx->stream != r->stream ||
       tx->direction != RR_BINFRAME_DIR_TX ||
       tx->subsystem != RR_BINFRAME_SUBSYS_AUDIO ||
       !rrclient_media_local_tx(tx->uuid) ||
       (!w->setup &&
        !roomtx_lane_selected(r, FALSE) &&
        !roomtx_lane_selected(r, TRUE))) {
      /* Old-generation output during key-up or channel replacement is
       * expected. A setup packet dropped during a current PTT grant is
       * not: Ogg/FLAC decoders may never recover without that header. */
      if (w->setup && g_atomic_int_get(&r->granted) &&
          g_atomic_int_get(&r->ptt_asserted))
         g_atomic_int_inc(&r->setup_failed);
      return;
   }
   uint8_t *frame = NULL;
   int n = rr_binframe_frame(&frame, RR_BINFRAME_SUBSYS_AUDIO,
       w->codec, RR_BINFRAME_DIR_TX, tx->vfo, tx->rig, tx->stream,
       ++r->sequence, mono_us(), w->data, w->bytes);
   if (n > 0 && rrclient_send_tx_audio_frame(conn, frame, (size_t)n, w->setup)) {
      if (w->setup)
         g_atomic_int_inc(&r->setup_sent);
      else {
         r->sent_frames++;
         const gint first=g_atomic_int_add(&r->frames_sent,1);
         if(!first)
            Log(LOG_DEBUG,"audio.roomtx",
                "First room TX encoded audio frame sent: room=%s "
                "profile=%s channel=%s codec=%s stream=%u "
                "encoded-bytes=%zu. This confirms client network send, "
                "not server decoder or rig playback.",
                r->room,r->profile,r->tx_uuid,w->codec,
                (unsigned)r->stream,w->bytes);
      }
   } else {
      if (w->setup) {
         g_atomic_int_inc(&r->setup_failed);
         const gint64 at=g_get_monotonic_time();
         if (!r->last_setup_warn_us ||
             at-r->last_setup_warn_us>=5*G_USEC_PER_SEC) {
            r->last_setup_warn_us=at;
            Log(LOG_WARN,"audio.roomtx",
                "TX codec setup frame was not sent: room=%s channel=%s "
                "codec=%s stream=%u setup-bytes=%zu framed=%d; "
                "Ogg/FLAC decoder initialization may fail. "
                "Inspect WSS delivery and current subscription.",
                r->room,r->tx_uuid,w->codec,(unsigned)r->stream,
                w->bytes,n>0);
         }
      } else g_atomic_int_inc(&r->send_failed);
   }
   free(frame);
}
typedef struct {
   char identity[64], codec[5];
   size_t bytes;
   bool setup;
   uint8_t payload[];
} roomtx_encoded_event_t;

/* Runs only on the core context. Connection activation and all WebSocket
 * framing/sends must remain serialized with the normal media handlers. */
static gboolean roomtx_encoded_on_core(gpointer data) {
   roomtx_encoded_event_t *event = data;
   if (!g_atomic_int_get(&roomtx_running)) return G_SOURCE_REMOVE;
   roomtx_t *r = roomtx_from_identity(event->identity);
   if (!r || strcmp(event->codec, r->codec)) return G_SOURCE_REMOVE;
   if (!event->setup && !g_atomic_int_add(&r->pcm_encoded, 1)) {
      Log(LOG_DEBUG, "audio.roomtx",
          "First room TX encoder output: room=%s codec=%s "
          "identity=%s compressed-bytes=%zu",
          r->room, event->codec, event->identity, event->bytes);
   }
   rrconn_t *conn = NULL;
   if (!roomtx_profile_connected(r->profile, &conn)) return G_SOURCE_REMOVE;
   roomtx_encoded_work_t work = {
      .room = r, .codec = event->codec, .data = event->payload,
      .bytes = event->bytes, .setup = event->setup
   };
   rrclient_connection_dispatch(conn, roomtx_send_encoded_connection, &work);
   return G_SOURCE_REMOVE;
}

/* Called by the codec manager's reader thread (or synchronously by its
 * encoder). Never call connman from here, and never pass a borrowed codec
 * payload across thread boundaries. */
void rr_roomtx_encoded(const char *identity, const char codec[5],
                       const void *data, size_t bytes, bool setup, bool *handled) {
   if (handled) *handled = false;
   if (!identity || !g_str_has_prefix(identity, "roomtx.")) return;
   if (handled) *handled = true;
   if (!g_atomic_int_get(&roomtx_running)) return;
   if (!codec || !data || !bytes || bytes > RR_BINFRAME_MAX_PAYLOAD ||
       strlen(identity) >= 64 || strlen(codec) > 4) {
      return;
   }
   roomtx_encoded_event_t *event = g_malloc(sizeof(*event) + bytes);
   g_strlcpy(event->identity, identity, sizeof(event->identity));
   g_strlcpy(event->codec, codec, sizeof(event->codec));
   event->bytes = bytes;
   event->setup = setup;
   memcpy(event->payload, data, bytes);
   g_main_context_invoke_full(rrclient_core_context(), G_PRIORITY_DEFAULT,
                              roomtx_encoded_on_core, event, g_free);
}
/* A mono route feeding a stereo codec is intentionally duplicated at
 * the visible codec boundary, not mixed into a hidden secondary source. */
static bool roomtx_pack_pcm(int16_t *output, const int16_t *stereo,
                            size_t frames, unsigned lanes, unsigned channels) {
   if (!output || !stereo || !frames || !lanes) return false;
   if (channels == 2 && lanes != RR_AG_CHANNEL_STEREO) {
      const unsigned lane = (lanes & RR_AG_CHANNEL_LEFT) ? 0u : 1u;
      for (size_t i = 0; i < frames; i++) {
         const int16_t sample = stereo[2 * i + lane];
         output[2 * i] = sample;
         output[2 * i + 1] = sample;
      }
      return true;
   }
   if (channels == 1 && lanes == RR_AG_CHANNEL_STEREO) {
      for (size_t i = 0; i < frames; i++) {
         output[i] = (int16_t)(((int32_t)stereo[2 * i] + stereo[2 * i + 1]) / 2);
      }
      return true;
   }
   return rr_pcm_pack_transport_s16(output, stereo, frames, lanes);
}
static void roomtx_encode_packet(roomtx_t *r, roomtx_packet_t *p) {
   /* Pure worker-owned state and a duplicated IPC descriptor. No connman,
    * shared codec registry or GStreamer lifecycle on this thread. */
   if (r->worker_fd < 0 || !r->worker_codec[0]) {
      g_atomic_int_inc(&r->worker_pcm_no_codec);
      return;
   }
   struct rr_client_media_chan snapshot = {0};
   g_strlcpy(snapshot.codec, r->worker_codec, sizeof(snapshot.codec));
   g_strlcpy(snapshot.uuid, r->worker_tx_uuid, sizeof(snapshot.uuid));
   snapshot.stream = r->worker_stream;
   const struct rr_client_media_chan *tx = &snapshot;
   /* A packet invalidated by PTT release, a new graph cable, or codec
    * handoff is expected. It must not reset a newer encoder's READY state
    * or produce a misleading "TX blocked" error. */
   if (p->generation != g_atomic_int_get(&r->generation)) return;
   /* A graph rewire can change the PTT source and PCM pin names.
    * Read both under the short registry gate; do not hold it while
    * resampling, encoding, or writing IPC. */
   G_LOCK(roomtx_registry);
   const gboolean selected = roomtx_lane_selected(r, p->rate != 16000);
   G_UNLOCK(roomtx_registry);
   if (!selected) {
      g_atomic_int_set(&r->ready, 0);
      return;
   }
   if (!tx->codec[0] || !tx->stream || !tx->uuid[0]) {
      g_atomic_int_set(&r->ready, 0);
      const gint64 at = g_get_monotonic_time();
      if (!r->last_failure_log ||
          at < r->last_failure_log ||
          at - r->last_failure_log >= 5 * G_USEC_PER_SEC) {
         r->last_failure_log = at;
         Log(LOG_DEBUG, "audio.roomtx",
             "TX encoder has no authorized codec contract: room=%s channel=%s "
             "codec=%s. No PCM encoded.",
             r->room,tx->uuid[0]?tx->uuid:"(none)",
             tx->codec[0]?tx->codec:"(not-negotiated)");
      }
      return;
   }
   /* A room's authoritative talk grant, not the globally selected VFO's
    * local PTT flag, is its TX permission. The server enforces this again
    * before it accepts media frames. */
   rr_audio_codec_format_t format = {0};
   if (!rr_audio_codec_format(tx->codec, &format) ||
       !format.pcm_rate_hz ||
       format.pcm_channels < 1 || format.pcm_channels > 2) {
      g_atomic_int_inc(&r->pcm_format_rejected);
      const gint64 at=g_get_monotonic_time();
      if(!r->last_encoder_warn_us ||
         at-r->last_encoder_warn_us>=5*G_USEC_PER_SEC) {
         r->last_encoder_warn_us=at;
         Log(LOG_WARN,"audio.roomtx",
             "Cannot feed room TX encoder: room=%s channel=%s codec=%s "
             "has no valid PCM rate/channel contract. Check shared "
             "librrprotocol codec profiles and installed GStreamer recipe.",
             r->room,tx->uuid,tx->codec);
      }
      return;
   }
   if (p->rate == r->hq_rate && format.pcm_rate_hz == 16000) {
      /* One room never emits the same microphone twice. Prefer its native
       * LQ graph cable; use HQ SRC only when that cable was removed. */
      /* A stored but unkeyed LQ source cannot block the explicitly
       * PTT-wired HQ fallback. Never downsample unless HQ was selected. */
      G_LOCK(roomtx_registry);
      const gboolean lq_active = roomtx_lane_selected(r, FALSE);
      G_UNLOCK(roomtx_registry);
      if (lq_active || !r->hq_src) {
         return;
      }
      int16_t converted[1024 * 2];
      size_t produced = 0;
      if (!rr_pcm_resampler_process(r->hq_src, p->pcm, p->frames,
                                   converted, 1024, &produced)) return;
      for (size_t i = 0; i < produced; i++) {
         r->hq_pending[2 * r->hq_pending_count] = converted[2 * i];
         r->hq_pending[2 * r->hq_pending_count + 1] = converted[2 * i + 1];
         r->hq_pending_lanes |= p->lanes;
         if (++r->hq_pending_count != 320) continue;
         r->hq_pending_count = 0;
         const unsigned lanes = r->hq_pending_lanes;
         r->hq_pending_lanes = 0;
         int16_t packed[320 * 2];
         if (!roomtx_pack_pcm(packed, r->hq_pending, 320, lanes,
                              format.pcm_channels)) continue;
         g_atomic_int_set(&r->ready, 1);
         if (!fwdsp_pcm_write_fd(r->worker_fd,
                         packed, 320 * format.pcm_channels * sizeof(int16_t))) {
            g_atomic_int_inc(&r->encode_failed);
            g_atomic_int_set(&r->ready, 0);
            g_close(r->worker_fd, NULL);
            r->worker_fd = -1;
            if (p->generation == g_atomic_int_get(&r->generation)) {
               g_atomic_int_set(&r->codec_write_failed, 1);
            }
            return;
         }
         g_atomic_int_inc(&r->worker_pcm_written);
      }
      return;
   }
   /* HQ follows the user's 44.1/48 kHz mixer clock. Some codecs demand
    * their own PCM rate (e.g. 48 kHz Opus); the only rate change here is
    * at that explicit codec boundary, never in the room graph bus. */
   if (p->rate == r->hq_rate && p->rate != format.pcm_rate_hz &&
       format.pcm_rate_hz == 48000 && r->hq_codec_src) {
      int16_t converted[1024 * 2];
      size_t produced = 0;
      if (!rr_pcm_resampler_process(r->hq_codec_src, p->pcm, p->frames,
                                    converted, 1024, &produced)) {
         g_atomic_int_inc(&r->encode_failed);
         return;
      }
      for (size_t i = 0; i < produced; i++) {
         const size_t n = r->hq_codec_pending_count++;
         r->hq_codec_pending[2*n] = converted[2*i];
         r->hq_codec_pending[2*n+1] = converted[2*i+1];
         r->hq_codec_pending_lanes |= p->lanes;
         if (r->hq_codec_pending_count != 960) continue;
         r->hq_codec_pending_count = 0;
         const unsigned lanes = r->hq_codec_pending_lanes;
         r->hq_codec_pending_lanes = 0;
         int16_t packed[960 * 2];
         if (!roomtx_pack_pcm(packed, r->hq_codec_pending, 960, lanes,
                              format.pcm_channels)) continue;
         g_atomic_int_set(&r->ready, 1);
         if (!fwdsp_pcm_write_fd(r->worker_fd,
                             packed, 960 * format.pcm_channels * sizeof(int16_t))) {
            g_atomic_int_inc(&r->encode_failed);
            g_atomic_int_set(&r->ready, 0);
            g_close(r->worker_fd, NULL);
            r->worker_fd = -1;
            if (p->generation == g_atomic_int_get(&r->generation)) {
               g_atomic_int_set(&r->codec_write_failed, 1);
            }
            return;
         }
         g_atomic_int_inc(&r->worker_pcm_written);
      }
      return;
   }
   if (p->rate != format.pcm_rate_hz ||
       p->frames != format.pcm_rate_hz / 50u) {
      g_atomic_int_inc(&r->pcm_format_rejected);
      const gint64 at=g_get_monotonic_time();
      if(!r->last_encoder_warn_us ||
         at-r->last_encoder_warn_us>=5*G_USEC_PER_SEC) {
         r->last_encoder_warn_us=at;
         Log(LOG_WARN,"audio.roomtx",
             "Room TX PCM packet shape rejected: room=%s codec=%s "
             "actual-rate=%u Hz frames=%u expected-rate=%u Hz "
             "expected-frames=%u channels=%u. "
             "Check LQ/HQ source cable and explicit codec resampler.",
             r->room,r->worker_codec,p->rate,p->frames,format.pcm_rate_hz,
             format.pcm_rate_hz/50u,format.pcm_channels);
      }
      return;
   }
   int16_t encoded_pcm[960 * 2];
   if (!roomtx_pack_pcm(encoded_pcm, p->pcm, p->frames, p->lanes,
                        format.pcm_channels)) return;
   g_atomic_int_set(&r->ready, 1);
   if (!fwdsp_pcm_write_fd(r->worker_fd,
                 encoded_pcm, p->frames * format.pcm_channels * sizeof(int16_t))) {
      g_atomic_int_inc(&r->encode_failed);
      g_atomic_int_set(&r->ready, 0);
      g_close(r->worker_fd, NULL);
      r->worker_fd = -1;
      if (p->generation == g_atomic_int_get(&r->generation)) {
         g_atomic_int_set(&r->codec_write_failed, 1);
      }
   } else {
      g_atomic_int_inc(&r->worker_pcm_written);
   }
}
/* The only consumer of this room's PCM queue. Codec lifecycle and
 * resampler state never run on GTK/core or on the network connection context. */
static gpointer roomtx_encoder_worker(gpointer data) {
   roomtx_t *r = data;
   gint last_generation = -1;
   while (!g_atomic_int_get(&r->worker_stop)) {
      roomtx_packet_t *packet = g_async_queue_timeout_pop(r->queue, 20000);
      const gint generation = g_atomic_int_get(&r->generation);
      if (generation != last_generation) {
         /* A revoked grant or changed codec invalidates ALL old bytes. */
         roomtx_encoder_reset_pcm(r);
         if (r->worker_fd >= 0) {
            g_close(r->worker_fd, NULL);
            r->worker_fd = -1;
         }
         r->worker_codec[0] = 0;
         r->worker_tx_uuid[0] = 0;
         r->worker_stream = 0;
         g_atomic_int_set(&r->ready, 0);
         last_generation = generation;
      }
      if (!packet) {
         continue;
      }
      if (packet->contract_update) {
         if (packet->generation == generation &&
             !g_atomic_int_get(&r->worker_stop) && packet->codec_fd >= 0) {
            /* Repeated authorization/graph refresh may deliver another
             * descriptor without a generation change. This worker owns the
             * old duplicate; replacing it without closing it leaks an fd
             * every time PTT is rearmed. */
            if (r->worker_fd >= 0) {
               if (!g_close(r->worker_fd, NULL)) {
                  Log(LOG_WARN, "audio.roomtx",
                      "Room TX worker old codec IPC descriptor was already invalid: room=%s fd=%d; "
                      "checking repeated codec handoffs", r->room, r->worker_fd);
               }
            }
            r->worker_fd = packet->codec_fd;
            packet->codec_fd = -1;
            g_strlcpy(r->worker_codec, packet->codec,
                      sizeof(r->worker_codec));
            g_strlcpy(r->worker_tx_uuid, packet->tx_uuid,
                      sizeof(r->worker_tx_uuid));
            r->worker_stream = packet->stream;
         }
         if (packet->codec_fd >= 0) {
            g_close(packet->codec_fd, NULL);
         }
      } else {
         if (!g_atomic_int_get(&r->worker_stop) &&
             packet->generation == generation) {
            const gint64 started = g_get_monotonic_time();
            roomtx_encode_packet(r, packet);
            const gint64 elapsed = g_get_monotonic_time() - started;
            if (elapsed >= 20000 &&
                (!r->last_worker_slow_log_us ||
                 started - r->last_worker_slow_log_us >= 5 * G_USEC_PER_SEC)) {
               r->last_worker_slow_log_us = started;
               Log(LOG_WARN, "audio.roomtx",
                   "TX encoder worker spent %" G_GINT64_FORMAT
                   " us on one PCM frame: room=%s queued=%d. "
                   "This no longer blocks the core/RX event loop; "
                   "inspect encoder IPC latency or CPU saturation.",
                   elapsed, r->room, g_atomic_int_get(&r->pending));
            }
         }
         g_atomic_int_add(&r->pending, -1);
      }
      g_free(packet);
   }
   if (r->worker_fd >= 0) {
      g_close(r->worker_fd, NULL);
      r->worker_fd = -1;
   }
   return NULL;
}

typedef struct {
   roomtx_t *room;
   gboolean known_tx, subscribed, stream, local_ptt;
   char codec[5];
} roomtx_grant_probe_t;
static void roomtx_grant_probe_connection(void *data) {
   roomtx_grant_probe_t *p=data;
   const struct rr_client_media_chan *tx =
       rrclient_media_tx_for_rx(p->room->rx_uuid);
   p->known_tx=tx!=NULL;
   if (!tx) return;
   p->subscribed=tx->subscribed && !tx->disabled;
   p->stream=tx->stream_valid;
   g_strlcpy(p->codec,tx->codec,sizeof(p->codec));
   p->local_ptt=rrclient_media_local_tx(tx->uuid);
}
static void roomtx_refresh_grant(void *data) {
   roomtx_t *r = data;
   const struct rr_client_media_chan *tx = rrclient_media_tx_for_rx(r->rx_uuid);
   /* Prewarm an explicitly wired, subscribed room encoder BEFORE PTT.
    * Codec lifetime is not RF permission: neither PCM nor setup may be
    * published until the server confirms this client's TX grant. */
   const gboolean negotiated = tx && tx->subscribed && tx->stream_valid &&
      !tx->disabled && tx->codec[0];
   const gboolean granted = negotiated && rrclient_media_local_tx(tx->uuid);
   const gboolean graph_wired = roomtx_ptt_wired(r) &&
      (roomtx_pcm_mask(r, FALSE) || roomtx_pcm_mask(r, TRUE));
   const gboolean wanted = rr_roomtx_codec_wanted(
      negotiated, graph_wired, granted);
   rr_audio_codec_format_t pcm = {0};
   const unsigned codec_rate = negotiated &&
      rr_audio_codec_format(tx->codec, &pcm) ? pcm.pcm_rate_hz : 0;
   g_atomic_int_set(&r->codec_pcm_rate, codec_rate);
   /* The shared fwdsp registry is core-owned. Worker PCM retains only
    * a duplicated, independently closable IPC writer. */
   const gboolean changed = (!wanted && r->codec[0]) ||
      (wanted && tx &&
       (strcmp(r->codec, tx->codec) || strcmp(r->tx_uuid, tx->uuid) ||
        r->stream != tx->stream));
   const gint64 at = g_get_monotonic_time();
   if (r->codec_installed &&
       (!r->codec_health_check_us ||
        at - r->codec_health_check_us >= G_USEC_PER_SEC)) {
      r->codec_health_check_us = at;
      if (!fwdsp_codec_local_input_ready(r->codec, r->identity)) {
         /* An exited worker may disappear while PTT is idle. Without
          * this check, the next grant inherits a stale codec_installed
          * bit and never repairs the missing input writer. */
         g_atomic_int_set(&r->codec_write_failed, 1);
      }
   }
   const gboolean write_failed = g_atomic_int_get(&r->codec_write_failed);
   if (changed || write_failed) {
      g_atomic_int_set(&r->codec_write_failed, 0);
      if (r->codec_installed) {
         if (write_failed) {
            /* The old writer or worker is damaged. A graceful STOP
             * leaves the broken process warm; retire it immediately. */
            fwdsp_codec_stop_channel_immediate(
               r->codec, true, r->identity);
         } else {
            fwdsp_codec_stop_channel(r->codec, true, r->identity);
         }
         r->codec_installed = FALSE;
      }
      g_mutex_lock(&r->contract_lock);
      if (wanted && tx) {
         g_strlcpy(r->codec, tx->codec, sizeof(r->codec));
         g_strlcpy(r->tx_uuid, tx->uuid, sizeof(r->tx_uuid));
         r->stream = tx->stream;
      } else {
         r->codec[0] = 0;
         r->tx_uuid[0] = 0;
         r->stream = 0;
      }
      g_mutex_unlock(&r->contract_lock);
      r->sequence = 0;
      g_atomic_int_inc(&r->generation);
      if (changed) {
         /* A different negotiated codec/channel should be attempted
          * immediately, independently of the old worker's backoff. */
         r->codec_start_attempt_us = 0;
      }
   }
   if (wanted && r->codec[0] && !r->codec_installed) {
      /* Repeatedly trying a broken codec once per second exhausts the
       * fwdsp restart guard before the operator can diagnose the failure.
       * Eleven seconds allows quick recovery without three starts in 30s. */
      if (!r->codec_start_attempt_us ||
          at - r->codec_start_attempt_us >= 11 * G_USEC_PER_SEC) {
         r->codec_start_attempt_us = at;
         int fd = -1;
         if (fwdsp_codec_start_local(r->codec, true, r->identity) >= 0) {
            fd = fwdsp_codec_dup_input(r->codec, true, r->identity);
            if (fd < 0) {
               /* Start succeeded but its IPC writer is unusable. Do not
                * cache a broken child for the next PTT grant. */
               fwdsp_codec_stop_channel_immediate(
                  r->codec, true, r->identity);
            }
         }
         if (fd >= 0) {
            roomtx_packet_t *command = g_new0(roomtx_packet_t, 1);
            command->contract_update = true;
            command->codec_fd = fd;
            command->generation = g_atomic_int_get(&r->generation);
            g_strlcpy(command->codec, r->codec, sizeof(command->codec));
            g_strlcpy(command->tx_uuid, r->tx_uuid, sizeof(command->tx_uuid));
            command->stream = r->stream;
            r->codec_installed = TRUE;
            r->codec_start_warn_us = 0;
            r->installed_generation = command->generation;
            g_async_queue_push(r->queue, command);
            Log(LOG_DEBUG, "audio.roomtx",
                "Room TX encoder IPC ready: room=%s codec=%s stream=%u "
                "generation=%d ptt-granted=%s (codec process prewarmed; "
                "PCM remains gated until server-confirmed PTT)",
                r->room, r->codec, (unsigned)r->stream, command->generation,
                granted ? "yes" : "no");
         } else if (!r->codec_start_warn_us ||
                    at - r->codec_start_warn_us >= 60 * G_USEC_PER_SEC) {
            r->codec_start_warn_us = at;
            Log(LOG_WARN, "audio.roomtx",
                "TX encoder could not start or supply an IPC writer: room=%s "
                "codec=%s. Nonzero PCM can reach the room graph but cannot "
                "be transmitted. The encoder is prewarmed before PTT; "
                "check the preceding fwdsp error, worker executable path "
                "and GStreamer codec plugins. Retry follows the 11-second "
                "backoff.",
                r->room, r->codec);
         }
      }
   }
   /* PTT and graph wiring also invalidate PCM generations. The worker
    * discards its old fd on generation change; promptly reissue a duplicate
    * for the SAME authorized codec without restarting the subprocess. */
   if (wanted && r->codec_installed &&
       r->installed_generation != g_atomic_int_get(&r->generation)) {
      int fd = fwdsp_codec_dup_input(r->codec, true, r->identity);
      if (fd >= 0) {
         roomtx_packet_t *command = g_new0(roomtx_packet_t, 1);
         command->contract_update = true;
         command->codec_fd = fd;
         command->generation = g_atomic_int_get(&r->generation);
         g_strlcpy(command->codec, r->codec, sizeof(command->codec));
         g_strlcpy(command->tx_uuid, r->tx_uuid, sizeof(command->tx_uuid));
         command->stream = r->stream;
         r->installed_generation = command->generation;
         g_async_queue_push(r->queue, command);
      }
   }
   const gboolean was_granted = g_atomic_int_get(&r->granted);
   if (was_granted != granted) {
      if (r->codec_installed &&
          !fwdsp_codec_local_tx_session(r->codec, r->identity, granted)) {
         Log(LOG_WARN, "audio.roomtx",
             "TX encoder could not %s its GStreamer session: room=%s "
             "codec=%s; inspect fwdsp control IPC and worker status.",
             granted ? "resume" : "pause/flush",
             r->room, r->codec);
         /* A failed key-up FLUSH is just as unsafe as a failed RESUME:
          * retire the child before allowing another grant to use it. */
         g_atomic_int_set(&r->codec_write_failed, 1);
      }
      if (granted) {
         g_atomic_int_set(&r->pcm_seen, 0);
         g_atomic_int_set(&r->pcm_channel_missing, 0);
         g_atomic_int_set(&r->pcm_nonzero, 0);
         g_atomic_int_set(&r->pcm_format_rejected, 0);
         g_atomic_int_set(&r->pcm_enqueued, 0);
         g_atomic_int_set(&r->pcm_encoded, 0);
         g_atomic_int_set(&r->frames_sent, 0);
         g_atomic_int_set(&r->setup_sent, 0);
         g_atomic_int_set(&r->setup_failed, 0);
         g_atomic_int_set(&r->worker_pcm_no_codec, 0);
         g_atomic_int_set(&r->worker_pcm_written, 0);
         g_atomic_int_set(&r->queue_dropped, 0);
         g_atomic_int_set(&r->encode_failed, 0);
         g_atomic_int_set(&r->send_failed, 0);
      }
      r->grant_since_us = granted ? g_get_monotonic_time() : 0;
      r->last_diag_us = 0;
      r->last_grant_problem = NULL;
      r->last_signal_problem = NULL;
      /* A stored audio cable without a matching PTT IN is not a
       * selected TX lane; describing it as LQ/HQ was misleading. */
      const bool lq_wired=r->lq && roomtx_pcm_mask(r, FALSE) &&
                          roomtx_ptt_lane_wired(r,FALSE);
      const bool hq_wired=r->hq && roomtx_pcm_mask(r, TRUE) &&
                          roomtx_ptt_lane_wired(r,TRUE);
      const char *selected = codec_rate == 16000 ?
         (lq_wired ? "LQ" : hq_wired ? "HQ->16k at codec" :
          "NO_MATCHING_AUDIO_AND_PTT_CABLE") :
         (codec_rate == 44100 || codec_rate == 48000) ?
         (hq_wired ? "HQ" : "HQ_AUDIO_OR_PTT_UNWIRED") :
         "UNKNOWN_CODEC_PCM_CONTRACT";
      char lq_desc[160], hq_desc[160];
      Log(LOG_DEBUG, "audio.roomtx",
          "Room TX %s: room=%s profile=%s channel=%s codec=%s "
          "pcm-rate=%u Hz selected=%s stream=%u ptt-intent=%d "
          "ptt-lq=%s ptt-hq=%s lq=%s hq=%s; "
          "PTT authorization does not imply PCM arrived at the encoder",
          granted ? "grant acquired" : "grant released", r->room, r->profile,
          tx ? tx->uuid : "(none)",
          tx && tx->codec[0] ? tx->codec : "-", codec_rate, selected,
          tx ? (unsigned)tx->stream : 0,
          g_atomic_int_get(&r->ptt_asserted),
          r->ptt_source[0][0] ? r->ptt_source[0] : "(unwired)",
          r->ptt_source[1][0] ? r->ptt_source[1] : "(unwired)",
          roomtx_source_text(r, FALSE, lq_desc),
          roomtx_source_text(r, TRUE, hq_desc));
   }
   /* Preserve the asserted intent while the grant handshake completes.
    * A command may precede the server's acknowledged PTT state. The
    * disconnect path and explicit key-up still clear this fail-closed gate. */
   g_atomic_int_set(&r->granted, granted);
   if (was_granted && !granted) {
      /* A finished/denied PTT session cannot automatically reopen an old
       * asserted intent if permissions change or the talker reconnects. */
      g_atomic_int_set(&r->ptt_asserted, 0);
      g_atomic_int_inc(&r->generation);
      /* Generation invalidates worker PCM state. */
   }
}
/* Evaluate derived Boolean sources from the committed runtime graph.
 * Invalid data is LOW and requires a new valid LOW/HIGH cycle. Holding a
 * constant HIGH across a lost grant never re-arms the transport. */
static void roomtx_poll_derived_ptt(roomtx_t *r) {
   const gint previous = g_atomic_int_get(&r->ptt_asserted);
   gint current = previous;
   for (unsigned lane = 0; lane < 2; lane++) {
      const unsigned bit = 1u << lane;
      const char *source = r->ptt_source[lane];
      if (!*source || roomtx_direct_ptt_source(source)) {
         continue;
      }
      bool valid = false, high = false;
      if (!rr_logic_output(source, &valid, &high) || !valid) {
         current &= ~bit;
         r->derived_ptt_armed &= ~bit;
      } else if (!high) {
         current &= ~bit;
         r->derived_ptt_armed |= bit;
      } else if ((r->derived_ptt_armed & bit) && rrclient_ptt_allowed()) {
         current |= bit;
         r->derived_ptt_armed &= ~bit;
      }
   }
   if (current != previous) {
      g_atomic_int_set(&r->ptt_asserted, current);
      r->ptt_since_us = current ? g_get_monotonic_time() : 0;
      r->last_grant_probe_us = 0;
      r->last_grant_problem = NULL;
      r->last_signal_problem = NULL;
      g_atomic_int_inc(&r->generation);
      /* Generation invalidates worker PCM state. */
      Log(LOG_DEBUG, "audio.roomtx",
          "Room TX derived control: room=%s lane-mask=%x", r->room, (unsigned)current);
   }
}
static gboolean roomtx_poll(gpointer unused) {
   (void)unused;
   gboolean any_granted = FALSE;
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      rrconn_t *conn = NULL;
      if (roomtx_profile_connected(r->profile, &conn)) {
         roomtx_poll_derived_ptt(r);
         rrclient_connection_dispatch(conn, roomtx_refresh_grant, r);
      } else {
         if (r->codec_installed) {
            fwdsp_codec_stop_channel(r->codec, true, r->identity);
            r->codec_installed = FALSE;
         }
         if (r->codec[0]) {
            g_mutex_lock(&r->contract_lock);
            r->codec[0] = 0;
            r->tx_uuid[0] = 0;
            r->stream = 0;
            g_mutex_unlock(&r->contract_lock);
            g_atomic_int_inc(&r->generation);
         }
         if (g_atomic_int_get(&r->ptt_asserted) || g_atomic_int_get(&r->granted)) {
            Log(LOG_WARN, "audio.roomtx",
                "TX gate released for %s: server profile %s is disconnected or unauthenticated.",
                r->room, r->profile);
            g_atomic_int_inc(&r->generation);
            /* Generation invalidates worker PCM state. */
         }
         g_atomic_int_set(&r->granted, 0);
         g_atomic_int_set(&r->ptt_asserted, 0);
         g_atomic_int_set(&r->codec_pcm_rate, 0);
         r->derived_ptt_armed = 0;
         g_atomic_int_set(&r->ready, 0);
      }
      roomtx_sync_controls(r);
      if (g_atomic_int_get(&r->granted)) {
         any_granted = TRUE;
      }
   }
   g_atomic_int_set(&roomtx_any_granted, any_granted);
   audio_mute_controls_poll();
   /* No grant means the usual source/mixer/encoder counters never start.
    * Emit a limited diagnostic during PTT instead of leaving the relay
    * watchdog as the sole explanation for missing TX audio. */
   {
      const gint64 at=g_get_monotonic_time();
      for (roomtx_t *r=roomtx_rooms; r; r=r->next) {
         /* Use each room's wired Boolean intent, not a selected VFO's
          * global UI flag. That flag may never become true on a relay
          * whose grant echo is missing, exactly when diagnostics matter. */
         if (!roomtx_ptt_wired(r) || !g_atomic_int_get(&r->ptt_asserted) ||
             g_atomic_int_get(&r->granted) ||
             (r->ptt_since_us && at-r->ptt_since_us < 750 * 1000) ||
             (r->last_grant_probe_us && at-r->last_grant_probe_us < G_USEC_PER_SEC)) continue;
         rrconn_t *conn=NULL;
         const gboolean connected=roomtx_profile_connected(r->profile,&conn);
         roomtx_grant_probe_t probe={.room=r};
         if (connected)
            rrclient_connection_dispatch(conn,roomtx_grant_probe_connection,&probe);
         r->last_grant_probe_us=at;
         const gboolean wired = roomtx_pcm_mask(r, FALSE) || roomtx_pcm_mask(r, TRUE);
         const char *state = !wired ? "UNWIRED" : !connected ? "DISCONNECTED" :
            !probe.known_tx ? "NO_TX_CHANNEL" :
            !probe.subscribed || !probe.stream || !probe.codec[0] ? "NOT_SUBSCRIBED" :
            !probe.local_ptt ? "PTT_IDLE_OR_GRANT_MISSING" : "WAITING_FOR_GRANT";
         const char *next = !wired ?
            "Connect a local TX mixer to this room's AUDIO IN in Local Routing." :
            !connected ? "Reconnect the authenticated server WSS profile." :
            !probe.known_tx ? "Refresh media channels and join the rig room." :
            !probe.subscribed || !probe.stream || !probe.codec[0] ?
               "Subscribe to the room TX channel and select a supported codec." :
            !probe.local_ptt ? "Request PTT and check server authorization." :
            "Check the server PTT result in the PTT and relay logs.";
         if (g_strcmp0(r->last_grant_problem, state)) {
            r->last_grant_problem = state;
            Log(LOG_WARN, "audio.roomtx", "TX not ready for %s via %s [%s]. %s",
                r->room, r->profile, state, next);
         }
         Log(LOG_DEBUG, "audio.roomtx",
             "TX grant probe: room=%s profile=%s state=%s tx=%d subscribed=%d stream=%d codec=%s local-ptt=%d",
             r->room,r->profile,state,probe.known_tx,probe.subscribed,
             probe.stream,probe.codec[0]?probe.codec:"-",probe.local_ptt);
      }
   }
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      if (!g_atomic_int_get(&r->granted) || !r->grant_since_us) continue;
      const gint64 at = g_get_monotonic_time();
      /* Relay PTT audio-liveness expires after 3 seconds. Waiting three
       * seconds to log the missing TX stage produces diagnostics only after
       * the server has already released the user's PTT. */
      if (at - r->grant_since_us < 500 * 1000 ||
          (r->last_diag_us && at - r->last_diag_us < 5 * G_USEC_PER_SEC))
         continue;
      const gint seen = g_atomic_int_get(&r->pcm_seen);
      const gint missing_channel = g_atomic_int_get(&r->pcm_channel_missing);
      const gint queued = g_atomic_int_get(&r->pcm_enqueued);
      const gint nonzero = g_atomic_int_get(&r->pcm_nonzero);
      const gint rejected = g_atomic_int_get(&r->pcm_format_rejected);
      const gint encoded = g_atomic_int_get(&r->pcm_encoded);
      const gint sent = g_atomic_int_get(&r->frames_sent);
      const gint dropped = g_atomic_int_get(&r->queue_dropped);
      const gint encoder_failed = g_atomic_int_get(&r->encode_failed);
      const gint network_failed = g_atomic_int_get(&r->send_failed);
      const gint setup_failed = g_atomic_int_get(&r->setup_failed);
      const gint setup_sent = g_atomic_int_get(&r->setup_sent);
      const gint worker_no_codec = g_atomic_int_get(&r->worker_pcm_no_codec);
      const gint worker_written = g_atomic_int_get(&r->worker_pcm_written);
      const gboolean ptt_wired = roomtx_ptt_wired(r);
      const gboolean ptt_high = g_atomic_int_get(&r->ptt_asserted) != 0;
      const unsigned selected_rate=(unsigned)g_atomic_int_get(&r->codec_pcm_rate);
      const gboolean lq_ptt=roomtx_ptt_lane_high(r,FALSE);
      const gboolean hq_ptt=roomtx_ptt_lane_high(r,TRUE);
      const gboolean selected_gate=(selected_rate==16000 &&
          ((roomtx_pcm_mask(r, FALSE) && lq_ptt) ||
           (roomtx_pcm_mask(r, TRUE) && hq_ptt))) ||
          ((selected_rate==44100 || selected_rate==48000) &&
           roomtx_pcm_mask(r, TRUE) && hq_ptt);
      if (!ptt_wired || !ptt_high || !selected_gate || !seen || !nonzero ||
          rejected || !queued || !encoded || !sent || dropped ||
          encoder_failed || network_failed || setup_failed || !selected_rate) {
         r->last_diag_us = at;
         const char *stage = !ptt_wired ? "PTT_UNWIRED" : !ptt_high ? "PTT_LOW" :
            !roomtx_pcm_mask(r, FALSE) && !roomtx_pcm_mask(r, TRUE) ? "AUDIO_UNWIRED" :
            !selected_rate ? "UNKNOWN_CODEC_PCM_FORMAT" :
            !selected_gate ? "PTT_LANE_UNWIRED" :
            rejected && !queued ? "PCM_FORMAT_REJECTED" :
            !seen && missing_channel ? "SOURCE_CHANNEL_MISSING" :
            !seen ? "SOURCE_MISSING" : !queued ? "MIXER_SILENT" :
            worker_no_codec && !worker_written ? "TX_WORKER_NO_CODEC_FD" :
            worker_written && !encoded ? "CODEC_NO_OUTPUT" :
            encoder_failed ? "ENCODER_ERROR" : setup_failed ? "CODEC_SETUP_SEND_FAILED" :
            !encoded ? "ENCODER_SILENT" :
            network_failed ? "NETWORK_SEND_ERROR" : !sent ? "NETWORK_SEND_SILENT" :
            dropped ? "QUEUE_OVERFLOW" : !nonzero ? "PCM_ZERO" :
            rejected ? "PCM_FORMAT_REJECTED" : "OK";
         const char *next = !ptt_wired ? "Wire a Boolean source to room PTT IN." :
            !ptt_high ? "Check that the wired PTT input stays high while keyed." :
            !roomtx_pcm_mask(r, FALSE) && !roomtx_pcm_mask(r, TRUE) ? "Connect the TX mixer to the room's AUDIO IN." :
            !selected_rate ? "Codec PCM format unknown; check librrprotocol profile and matching fwdsp pipeline." :
            !selected_gate ? "Wire PTT IN to the codec-selected LQ/HQ lane." :
            rejected && !queued ? "PCM reached this transport but was rejected; check rate, sample format and input registration." :
            !seen && missing_channel ? "The wired producer published PCM without the selected L/R output; inspect mixer routing and cable pins." :
            !seen ? "No PCM reached the selected wired input; inspect the named producer's output and upstream graph cables." :
            !queued ? "Inspect the room transport mixer clock." :
            worker_no_codec && !worker_written ? "Encoder worker has no active IPC writer; inspect codec grant and descriptor handoff." :
            worker_written && !encoded ? "PCM reached codec IPC but no encoded frames returned; inspect fwdsp stdout and pipeline." :
            setup_failed ? "Inspect codec setup-frame delivery, especially Ogg/FLAC stream headers." :
            encoder_failed || !encoded ? "Inspect the fwdsp encoder pipeline and startup log." :
            network_failed || !sent ? "Inspect WSS transport and media subscription." :
            dropped ? "TX queue is saturated; inspect encoder/core latency." :
            !nonzero ? "Inspect source mute, IC output and mixer gain." :
            rejected ? "Check PCM rate and mono/stereo width at the input." :
            "Inspect stage counters.";
         /* Silence and a low PTT input can be intentional. Put them with
          * counters in the TX profile, not in the normal warning stream. */
         if (!seen || !queued) {
            audio_tx_path_diagnostics();
         }
         char lq_desc[160], hq_desc[160];
         roomtx_source_text(r, FALSE, lq_desc);
         roomtx_source_text(r, TRUE, hq_desc);
         if (g_strcmp0(r->last_signal_problem, stage)) {
            r->last_signal_problem = stage;
            /* A channel may be subscribed while the operator is not
             * transmitting. PTT_LOW then describes normal idle state,
             * not broken audio. Keep detailed state in the TX debug
             * profile, not the user-facing warning stream. */
            if (!strcmp(stage, "PTT_LOW") || (!strcmp(stage, "PCM_ZERO") && sent)) {
               Log(LOG_DEBUG, "audio.roomtx",
                   "TX idle/quiet: room=%s profile=%s stage=%s; %s",
                   r->room, r->profile, stage, next);
            } else {
               Log(LOG_WARN, "audio.roomtx",
                   "TX audio incomplete for %s via %s [%s, encoder %s]. "
                   "PCM rate=%u Hz; LQ inputs: %s; HQ inputs: %s. %s",
                   r->room, r->profile, stage,
                   r->codec[0] ? r->codec : "not started",
                   selected_rate, lq_desc, hq_desc, next);
            }
         }
         Log(LOG_DEBUG, "audio.roomtx",
             "Room TX incomplete stage=%s room=%s via=%s lq=%s hq=%s "
             "ptt=%s/%d codec=%s channel=%s codec-rate=%u lq-ptt=%d hq-ptt=%d counters=source:%d missing-channel:%d nonzero:%d format-rejected:%d queued:%d encoded:%d sent:%d setup-sent:%d setup-failed:%d queue-drops:%d encoder-errors:%d send-errors:%d; next=%s",
             stage,r->room,r->profile,
             roomtx_source_text(r, FALSE, lq_desc),
             roomtx_source_text(r, TRUE, hq_desc),
             ptt_wired ? "(wired)" : "(unwired)",ptt_high,
             r->codec[0]?r->codec:"(not-started)",
             r->tx_uuid[0]?r->tx_uuid:"(unassigned)",
             selected_rate,lq_ptt,hq_ptt,
             seen,missing_channel,nonzero,rejected,queued,encoded,sent,setup_sent,setup_failed,
             dropped,encoder_failed,network_failed,
             next);
      } else {
         r->last_signal_problem = NULL;
      }
   }
   /* PCM queues are consumed by independent room encoder threads.
    * The control loop must never run codec start/stop, resample or writes. */
   return G_SOURCE_CONTINUE;
}
static void roomtx_publish_nodes(rr_audio_graph_t *graph, roomtx_t *r, bool attached) {
   if (!graph || !r) {
      return;
   }
   const char *nodes[2] = {r->lq_id, r->hq_id};
   for (unsigned i = 0; i < 2; i++) {
      unsigned rate = i ? r->hq_rate : 16000;
      if (!rr_audio_graph_add_node(graph, nodes[i], RR_AG_PROCESSOR)) continue;
      rr_audio_graph_set_input_policy(graph, nodes[i], RR_AG_INPUT_PER_CHANNEL);
      /* Codec negotiation is per room. The processor's output clock is
       * unknown until that room's actual selected codec is validated. */
      rr_audio_graph_set_pcm_rates(graph, nodes[i], rate, 0);
      rr_audio_engine_t *engine = i ? r->hq : r->lq;
      /* The graph endpoint is patchable whenever its PCM worker exists.
       * PTT, grant and codec subscription are run-time gates; hiding the
       * block before it is keyed would make manual wiring impossible. */
      rr_audio_graph_set_health(graph, nodes[i],
                                !attached ? RR_AG_STOPPED :
                                engine ? RR_AG_HEALTHY : RR_AG_FAILED);
      rr_audio_graph_port_register_named(graph, nodes[i], 0x7200u,
                 RR_SIGNAL_PCM, false, rate, false, "L IN");
      rr_audio_graph_port_register_named(graph, nodes[i], 0x7201u,
                 RR_SIGNAL_PCM, false, rate, false, "R IN");
      /* Independent explicit Boolean gate on each transport. Codec
       * negotiation selects one rate; PTT alone grants no RF authority. */
      rr_audio_graph_port_register_named(graph, nodes[i], 0x7202u,
                 RR_SIGNAL_BOOL, false, 0, false, "PTT IN");
      rr_audio_graph_port_register_named(graph, nodes[i],
                 RR_ROOMTX_TX_ACTIVE_SOCKET, RR_SIGNAL_BOOL, true,
                 0, false, "TX ACTIVE");
      rr_audio_graph_port_register_named(graph, nodes[i],
                 RR_ROOMTX_PTT_ACTIVE_SOCKET, RR_SIGNAL_BOOL, true,
                 0, false, "PTT ACTIVE");
      /* This transport consumes local PCM and sends encoded media to the
       * room; it does NOT publish a patchable PCM output. Publishing one
       * generated a fake AUDIO -> PTT cable on the room TX control node. */
      for (unsigned ch = 0; ch < 2; ch++) {
         const roomtx_pcm_pin_t *pin = &r->pcm[i][ch];
         if (pin->source[0]) {
            rr_audio_graph_add_port_link(graph, pin->source, nodes[i], RR_AG_NORMAL,
                                         1u << pin->source_channel, 1u << ch);
         }
      }
      /* The room codec/network connection is internal to this worker, not
       * an ordinary graph audio edge to the separate PTT control sink. */
   }
   /* No redundant room-wide control face: the transport inputs own PTT. */
}
void rr_roomtx_publish_graph(rr_audio_graph_t *graph, const char *rx_uuid) {
   roomtx_publish_nodes(graph, roomtx_find(rx_uuid), true);
}
void rr_roomtx_publish_inactive_graph(rr_audio_graph_t *graph) {
   /* Active attachments have already registered their nodes. Duplicate
    * add_node fails harmlessly; only absent room faces get STOPPED.
    * This is the configured graph inventory, never a new media grant. */
   for (roomtx_t *r=roomtx_rooms; r; r=r->next) {
      roomtx_publish_nodes(graph,r,false);
   }
}
void rr_roomtx_graph_metadata(rr_ag_view_node_t *node) {
   if (!node) {
      return;
   }
   for (roomtx_t *r=roomtx_rooms; r; r=r->next) {
      if (strcmp(node->id,r->lq_id) && strcmp(node->id,r->hq_id)) {
         continue;
      }
      g_strlcpy(node->stream_room,r->room,sizeof(node->stream_room));
      g_strlcpy(node->stream_profile,r->profile,sizeof(node->stream_profile));
      node->channels=2;
      node->sample_format=RR_PCM_S16LE;
      node->pcm_output=FALSE;
      /* Independent LQ/HQ engine observations represent accepted input
       * frames, not network packets or a synthetic PCM output socket. */
      rr_audio_engine_t *engine = !strcmp(node->id,r->hq_id) ? r->hq : r->lq;
      rr_audio_mixer_observation_t st = {0};
      if (engine && rr_audio_engine_mixer_observation(engine, &st)) {
         node->pcm_input_frames_known = TRUE;
         node->pcm_input_frames = st.input_frames;
         node->pcm_telemetry_valid = st.queue_known;
         node->queue_range_valid = st.queue_range_valid;
         node->queued_ms = st.rate_hz ? (guint32)(st.queued_frames * 1000ull / st.rate_hz) : 0;
         node->queue_min_ms = st.rate_hz ? (guint32)(st.queue_min_frames * 1000ull / st.rate_hz) : 0;
         node->queue_max_ms = st.rate_hz ? (guint32)(st.queue_max_frames * 1000ull / st.rate_hz) : 0;
         node->dropped_frames = st.dropped_frames;
         node->starvation_events = st.starvation_events;
      }
      node->pcm_output_frames_known = FALSE;
      break;
   }
}
void rr_roomtx_init(void) {
   g_atomic_int_set(&roomtx_running, 1);
   event_on_message_domain_token(ROOMTX_BIND_EVENT, roomtx_bind_core, NULL, "core");
   event_on_message_domain_token(RRCLIENT_ROUTING_PTT_SIGNAL, roomtx_ptt_signal_core, NULL, "core");
   if (!roomtx_source) {
      roomtx_source = g_timeout_source_new(20);
      g_source_set_callback(roomtx_source, roomtx_poll, NULL, NULL);
      g_source_attach(roomtx_source, rrclient_core_context());
   }
}
void rr_roomtx_shutdown(void) {
   g_atomic_int_set(&roomtx_running, 0);
   g_atomic_int_set(&roomtx_any_granted, 0);
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      g_atomic_int_set(&r->ptt_asserted, 0);
      g_atomic_int_set(&r->granted, 0);
      roomtx_sync_controls(r);
   }
   if (roomtx_source) {
      g_source_destroy(roomtx_source);
      g_source_unref(roomtx_source);
      roomtx_source = NULL;
   }
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      g_atomic_int_inc(&r->generation);
      g_atomic_int_set(&r->worker_stop, 1);
   }
   /* Join codec workers before releasing their queues, resamplers and DSP.
    * Worker shutdown is only allowed during the audio subsystem teardown. */
   for (roomtx_t *r = roomtx_rooms; r; r = r->next) {
      if (r->encoder_thread) {
         g_thread_join(r->encoder_thread);
         r->encoder_thread = NULL;
      }
      if (r->lq) {
         rr_audio_engine_free(r->lq);
         r->lq = NULL;
      }
      if (r->hq) {
         rr_audio_engine_free(r->hq);
         r->hq = NULL;
      }
      if (r->codec_installed) {
         fwdsp_codec_stop_channel(r->codec, true, r->identity);
         r->codec_installed = FALSE;
      }
      r->codec[0] = 0;
      if (r->hq_src) {
         rr_pcm_resampler_free(r->hq_src);
         r->hq_src = NULL;
      }
   if (r->hq_codec_src) {
      rr_pcm_resampler_free(r->hq_codec_src);
      r->hq_codec_src = NULL;
   }
      if (r->queue) {
         roomtx_packet_t *p;
         while ((p = g_async_queue_try_pop(r->queue))) {
            if (p->contract_update && p->codec_fd >= 0) {
               g_close(p->codec_fd, NULL);
            }
            g_free(p);
         }
         g_async_queue_unref(r->queue);
         r->queue = NULL;
      }
      g_mutex_clear(&r->contract_lock);
   }
}
