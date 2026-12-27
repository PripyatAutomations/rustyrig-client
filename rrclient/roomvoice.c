// SPDX-License-Identifier: GPL-2.0-only
/* Ordinary rooms: independent compressed Opus tracks, local speaker mix, no RF PTT. */
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <glib.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <librrprotocol/codecneg.h>
#include <rrclient/audio.h>
#include <rrclient/connman.h>
#include <rrclient/roomvoice.h>
#ifdef __linux__
#include <dlfcn.h>
#endif

typedef struct {
   void *module;
   void *(*create_encoder)(int, int, int, int *);
   void *(*create_decoder)(int, int, int *);
   void (*destroy_encoder)(void *);
   void (*destroy_decoder)(void *);
   int (*encode)(void *, const int16_t *, int, unsigned char *, int);
   int (*ctl)(void *, int, ...);
   int (*decode)(void *, const unsigned char *, int, int16_t *, int, int);
} roomvoice_opus_api;
static roomvoice_opus_api opus;

typedef struct {
   void *decoder;
   bool started;
} rr_roomvoice_rx;
typedef struct {
   GMutex mutex;
   bool initialized, joined, keyed;
   rrconn_t *server;
   char room[128], codec[5];
   unsigned stream, sequence, bandwidth_kbps, speakers;
   unsigned sample_rate;
   void *encoder;
   rr_roomvoice_rx rx[129]; /* 1-based server-assigned speaker IDs. */
   int16_t input[960];
   unsigned input_used;
} rr_client_roomvoice;
static rr_client_roomvoice primary_voice;
/* Session contexts remain allocated while capture callbacks may hold a pointer. */
static rr_client_roomvoice *active_voice = &primary_voice;
static GPtrArray *roomvoice_sessions;
static rr_client_roomvoice *roomvoice_find(rrconn_t *server, const char *room) {
   if (!roomvoice_sessions || !room || !*room) return NULL;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      rr_client_roomvoice *session = g_ptr_array_index(roomvoice_sessions, i);
      if (session->server == server && !g_ascii_strcasecmp(session->room, room))
         return session;
   }
   return NULL;
}
static rr_client_roomvoice *roomvoice_join_context(rrconn_t *server, const char *room) {
   rr_client_roomvoice *session = roomvoice_find(server, room);
   if (session) return session;
   if (!roomvoice_sessions || !room || !*room) return NULL;
   /* Reuse inactive contexts across disconnect/reconnect. Their addresses
    * remain valid for any already queued core-domain capture messages. */
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      rr_client_roomvoice *idle = g_ptr_array_index(roomvoice_sessions, i);
      if (!idle->joined && !idle->server && !g_ascii_strcasecmp(idle->room, room)) {
         idle->server = server;
         return idle;
      }
   }
   if (roomvoice_sessions->len >= 128) return NULL;
   if (!primary_voice.room[0]) session = &primary_voice;
   else {
      session = g_new0(rr_client_roomvoice, 1);
      if (!session) return NULL;
      g_mutex_init(&session->mutex);
      session->initialized = true;
   }
   session->server = server;
   g_strlcpy(session->room, room, sizeof(session->room));
   g_ptr_array_add(roomvoice_sessions, session);
   return session;
}
static rr_client_roomvoice *roomvoice_stream_context(rrconn_t *server, unsigned stream) {
   if (!roomvoice_sessions) return NULL;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      rr_client_roomvoice *session = g_ptr_array_index(roomvoice_sessions, i);
      if (session->joined && session->server == server && session->stream == stream)
         return session;
   }
   return NULL;
}
/* Exactly one joined attachment supplies the room's RX graph source.
 * Secondary direct/relay subscriptions are standby and never double audio. */
static bool roomvoice_selected_receiver(const rr_client_roomvoice *session) {
   if (!roomvoice_sessions || !session || !session->joined) return false;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      const rr_client_roomvoice *candidate = g_ptr_array_index(roomvoice_sessions, i);
      if (candidate->joined && !g_ascii_strcasecmp(candidate->room, session->room))
         return candidate == session;
   }
   return false;
}
static bool roomvoice_room_has_session(const char *room) {
   if (!roomvoice_sessions || !room) return false;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      const rr_client_roomvoice *candidate = g_ptr_array_index(roomvoice_sessions, i);
      if (candidate->joined && !g_ascii_strcasecmp(candidate->room, room))
         return true;
   }
   return false;
}
static volatile gint roomvoice_capture_armed, roomvoice_pending;
static volatile gint roomvoice_hq_capture_armed;
static volatile gint roomvoice_local_muted;
static volatile gint roomvoice_talking;
static volatile gint roomvoice_ptt_requested;
/* Generation tags prevent queued capture from crossing room/codec/PTT lifetimes. */
static volatile gint roomvoice_generation;

static bool roomvoice_load_opus(void) {
#ifdef __linux__
   if (opus.module) {
      return true;
   }
   void *module = dlopen("libopus.so.0", RTLD_NOW | RTLD_LOCAL);
   if (!module) {
      return false;
   }
#define OPUS_SYMBOL(field, name) do { \
   void *symbol = dlsym(module, name); \
   if (!symbol) { \
      dlclose(module); \
      return false; \
   } \
   memcpy(&opus.field, &symbol, sizeof(symbol)); \
} while (0)
   OPUS_SYMBOL(create_encoder, "opus_encoder_create");
   OPUS_SYMBOL(create_decoder, "opus_decoder_create");
   OPUS_SYMBOL(destroy_encoder, "opus_encoder_destroy");
   OPUS_SYMBOL(destroy_decoder, "opus_decoder_destroy");
   OPUS_SYMBOL(encode, "opus_encode");
   OPUS_SYMBOL(ctl, "opus_encoder_ctl");
   OPUS_SYMBOL(decode, "opus_decode");
#undef OPUS_SYMBOL
   opus.module = module;
   return true;
#else
   return false;
#endif
}
bool rrclient_roomvoice_opus_available(void) {
   return roomvoice_load_opus();
}
bool rrclient_roomvoice_hq_capable(void) {
   /* Opus requires 48k, not 44.1k. A selected 44.1k native capture
    * clock currently uses the safe 16k path until a SRC is attached. */
   const char *capture_rate = cfg_get("audio.capture-rate");
   return roomvoice_load_opus() &&
          (!capture_rate || strcmp(capture_rate, "44100"));
}

static void roomvoice_encoder_clear(rr_client_roomvoice *voice) {
   g_atomic_int_inc(&roomvoice_generation);
   if (voice->encoder && opus.destroy_encoder) {
      opus.destroy_encoder(voice->encoder);
   }
   voice->encoder = NULL;
   voice->input_used = 0;
   voice->sequence = 0;
}
static void roomvoice_speaker_clear(rr_client_roomvoice *voice, unsigned speaker) {
   if (!speaker || speaker > RR_ROOM_VOICE_SPEAKER_MAX) {
      return;
   }
   rr_roomvoice_rx *rx = &voice->rx[speaker];
   if (rx->decoder && opus.destroy_decoder) {
      opus.destroy_decoder(rx->decoder);
   }
   rx->decoder = NULL;
   if (rx->started) {
      audio_roomvoice_speaker_stop(voice->room, speaker);
      rx->started = false;
   }
}
static void roomvoice_decoder_clear(rr_client_roomvoice *voice) {
   for (unsigned speaker = 1; speaker <= RR_ROOM_VOICE_SPEAKER_MAX; ++speaker) {
      roomvoice_speaker_clear(voice, speaker);
   }
}
static void roomvoice_microphone(bool active) {
   rr_client_roomvoice *voice = g_atomic_pointer_get(&active_voice);
   bool capturing = active && !g_atomic_int_get(&roomvoice_local_muted);
   /* Core events and GTK mute clicks may arrive on different threads. */
   g_mutex_lock(&voice->mutex);
   unsigned rate = voice->sample_rate;
   g_mutex_unlock(&voice->mutex);
   /* The live PTT input is an independent Boolean graph edge.  The
    * server's authoritative voice grant and a physical PCM connection
    * must ALSO be present: PTT never directly writes radio TX. */
   capturing = capturing && g_atomic_int_get(&roomvoice_ptt_requested) &&
               audio_chat_room_ptt_connected() &&
               audio_roomvoice_tx_source_connected(voice->room, rate);
   bool hq = capturing && rate == 48000;
   g_atomic_int_set(&roomvoice_capture_armed, capturing && !hq ? 1 : 0);
   g_atomic_int_set(&roomvoice_hq_capture_armed, hq ? 1 : 0);
   bool changed = (g_atomic_int_get(&roomvoice_talking) != (capturing ? 1 : 0));
   if (changed) g_atomic_int_inc(&roomvoice_generation);
   g_atomic_int_set(&roomvoice_talking, capturing ? 1 : 0);
   if (changed) event_emit("client.audio.roomvoice.talking", NULL, capturing ? "on" : "off");
   /* Keep HQ and narrow capture requests distinct from all rig TX/PTT. */
   event_emit("client.audio.roomvoice.changed", NULL,
              capturing && !hq ? "on" : "off");
   event_emit("client.audio.roomvoice.hq.changed", NULL, hq ? "on" : "off");
}
void rrclient_roomvoice_capture_routing_changed(void) {
   rr_client_roomvoice *voice = g_atomic_pointer_get(&active_voice);
   if (!voice->initialized) return;
   g_mutex_lock(&voice->mutex);
   bool keyed = voice->keyed;
   g_mutex_unlock(&voice->mutex);
   roomvoice_microphone(keyed);
}
bool rrclient_roomvoice_hq_capture_needed(void) {
   return g_atomic_int_get(&roomvoice_hq_capture_armed) != 0;
}
bool rrclient_roomvoice_ptt_requested(void) {
   return g_atomic_int_get(&roomvoice_ptt_requested) != 0;
}
void rrclient_roomvoice_set_ptt_requested(bool active) {
   /* Also honor the graph reload inhibit for room voice PTT. Release is
    * always permitted; never let a new capture gate assert mid-handoff. */
   if (active && rrclient_ptt_reload_inhibited())
      return;
   g_atomic_int_set(&roomvoice_ptt_requested, active ? 1 : 0);
   rrclient_roomvoice_capture_routing_changed();
   event_emit("client.audio.route.changed", NULL, NULL);
}
bool rrclient_roomvoice_talking(void) {
   return g_atomic_int_get(&roomvoice_talking) != 0;
}
bool rrclient_roomvoice_local_muted(void) {
   return g_atomic_int_get(&roomvoice_local_muted) != 0;
}
void rrclient_roomvoice_set_local_mute(bool muted) {
   rr_client_roomvoice *voice = g_atomic_pointer_get(&active_voice);
   /* Stop physical capture before requesting any server-side PTT release.
    * Clear buffered samples so unmute cannot replay pre-mute speech. */
   g_atomic_int_set(&roomvoice_local_muted, muted ? 1 : 0);
   if (!voice->initialized) return;
   g_mutex_lock(&voice->mutex);
   if (muted) roomvoice_encoder_clear(voice);
   bool keyed = voice->keyed;
   g_mutex_unlock(&voice->mutex);
   roomvoice_microphone(keyed);
}
/* The authenticated mesh owner returns the original RX packet in a
 * signed relay reply. The home server verifies owner/session/room before
 * passing the compact roomvoice.frame control to this client. */
static void roomvoice_frame(const char *event, const void *payload, size_t length,
                            rrconn_t *sender, void *user);
static void roomvoice_status(const char *event, const char *payload,
                             rrconn_t *sender, void *user) {
   (void)event;
   (void)user;
   dict *d = payload ? json2dict(payload) : NULL;
   if (!d) {
      return;
   }
   const char *room = dict_get(d, "roomvoice.room", "");
   const char *cmd = dict_get(d, "roomvoice.cmd", "");
   rr_client_roomvoice *voice = !strcmp(cmd, "joined") ?
      roomvoice_join_context(sender, room) : roomvoice_find(sender, room);
   if (!voice) {
      dict_free(d);
      return;
   }
   if (!strcmp(cmd, "frame")) {
      /* The active room and server must still match; stream numbers are
       * scoped to an owner and may be reused after leaving a room. */
      bool same_room;
      g_mutex_lock(&voice->mutex);
      same_room = voice->joined && voice->server == sender &&
                  !g_strcmp0(voice->room, room);
      g_mutex_unlock(&voice->mutex);
      if (!same_room) {
         dict_free(d);
         return;
      }
      const char *encoded = dict_get(d, "roomvoice.data", "");
      size_t chars = strlen(encoded);
      if (sender && sender->authenticated && chars && chars <= 5600 &&
          !(chars % 4) &&
          strspn(encoded, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") == chars) {
         gsize length = 0;
         uint8_t *packet = g_base64_decode(encoded, &length);
         struct rr_binframe frame;
         if (packet && length >= RR_BINFRAME_HDR_LEN &&
             length <= RR_BINFRAME_HDR_LEN + 4096 &&
             !rr_binframe_parse(packet, length, &frame) &&
             length == RR_BINFRAME_HDR_LEN + frame.len &&
             frame.hdr.direction == RR_BINFRAME_DIR_RX) {
            roomvoice_frame("roomvoice.frame", packet, length, sender, NULL);
         }
         g_free(packet);
      }
      dict_free(d);
      return;
   }
   const char *codec = dict_get(d, "roomvoice.codec", "");
   unsigned stream = dict_get_uint(d, "roomvoice.stream", 0);
   unsigned bandwidth_kbps = dict_get_uint(d, "roomvoice.bandwidth-kbps", 128);
   unsigned rate = dict_get_uint(d, "roomvoice.sample-rate", 16000);
   if (rate != 16000 && rate != 48000) {
      dict_free(d);
      return; /* Unknown format: don't key the microphone. */
   }
   if (!room[0] || stream < 128 || stream >= 160) {
      dict_free(d);
      return;
   }
   bool was_keyed, now_keyed = false, changed_target = false;
   g_mutex_lock(&voice->mutex);
   was_keyed = voice->keyed;
   if (!strcmp(cmd, "joined")) {
      if (g_atomic_pointer_get(&active_voice) != voice) {
         g_atomic_int_inc(&roomvoice_generation);
         g_atomic_pointer_set(&active_voice, voice);
         g_atomic_int_set(&roomvoice_ptt_requested, 0);
         changed_target = true;
      }
      roomvoice_encoder_clear(voice);
      roomvoice_decoder_clear(voice);
      voice->joined = true;
      voice->server = sender;
      voice->stream = stream;
      voice->bandwidth_kbps = bandwidth_kbps;
      voice->sample_rate = rate;
      voice->speakers = dict_get_uint(d, "roomvoice.speakers", 0);
      g_strlcpy(voice->room, room, sizeof(voice->room));
      g_strlcpy(voice->codec, codec, sizeof(voice->codec));
      voice->keyed = false;
   } else if (voice->joined && voice->server == sender && !g_strcmp0(voice->room, room)) {
      if (!strcmp(cmd, "left")) {
         roomvoice_encoder_clear(voice);
         roomvoice_decoder_clear(voice);
         voice->joined = false;
         voice->keyed = false;
         voice->codec[0] = '\0';
         voice->sample_rate = 0;
         voice->speakers = 0;
         voice->server = NULL;
      } else if (!strcmp(cmd, "changed")) {
         roomvoice_encoder_clear(voice);
         roomvoice_decoder_clear(voice);
         voice->keyed = false;
         g_strlcpy(voice->codec, codec, sizeof(voice->codec));
         voice->sample_rate = rate;
         voice->bandwidth_kbps = bandwidth_kbps;
         voice->speakers = dict_get_uint(d, "roomvoice.speakers", 0);
      } else if (!strcmp(cmd, "speaker-left")) {
         roomvoice_speaker_clear(voice, dict_get_uint(d, "roomvoice.speaker", 0));
         if (voice->speakers) voice->speakers--;
      } else if (!strcmp(cmd, "status")) {
         voice->bandwidth_kbps = bandwidth_kbps;
         voice->speakers = dict_get_uint(d, "roomvoice.speakers", 0);
         if (voice->sample_rate != rate) {
            roomvoice_encoder_clear(voice);
            roomvoice_decoder_clear(voice);
            voice->sample_rate = rate;
            voice->keyed = false;
         }
         voice->keyed = dict_get_bool(d, "roomvoice.talk", false) && !strcmp(voice->codec, "opus");
         if (voice->encoder && opus.ctl) {
            unsigned budget = voice->bandwidth_kbps ? voice->bandwidth_kbps : 128;
            opus.ctl(voice->encoder, 4002,
                     (int)MIN(voice->sample_rate == 48000 ? 96000u : 64000u,
                              budget * 700u));
         }
      }
   }
   now_keyed = voice->keyed;
   /* A voice tab can request TALK in an earlier joined room. The owner's
    * positive grant selects that room's independent TX graph sink, rather
    * than silently sending microphone samples to the last joined room. */
   if (now_keyed && g_atomic_int_get(&roomvoice_ptt_requested) &&
       g_atomic_pointer_get(&active_voice) != voice) {
      g_atomic_int_inc(&roomvoice_generation);
      g_atomic_pointer_set(&active_voice, voice);
      changed_target = true;
   }
   rr_roomvoice_status_ui_t status = {0};
   const char *profile = sender ? rrclient_connection_name(sender) : NULL;
   g_strlcpy(status.profile, profile ? profile : "", sizeof(status.profile));
   g_strlcpy(status.room, room, sizeof(status.room));
   g_strlcpy(status.codec, voice->codec, sizeof(status.codec));
   status.joined = voice->joined;
   status.keyed = voice->keyed;
   status.speakers = voice->speakers;
   status.sample_rate = voice->sample_rate;
   g_mutex_unlock(&voice->mutex);
   if (!strcmp(cmd, "joined")) audio_roomvoice_room_open(room);
   if (!strcmp(cmd, "left") && !roomvoice_room_has_session(room))
      audio_roomvoice_room_close(room);
   if ((changed_target || was_keyed != now_keyed) &&
       g_atomic_pointer_get(&active_voice) == voice) {
      roomvoice_microphone(now_keyed);
   }
   event_emit_message(&(rr_event_message_t){
      .name = RR_ROOMVOICE_STATUS_UI_EVENT, .sender = "roomvoice",
      .payload = &status, .length = sizeof(status)
   });
   dict_free(d);
}
static void roomvoice_frame(const char *event, const void *payload, size_t length,
                            rrconn_t *sender, void *user) {
   (void)event;
   (void)user;
   struct rr_binframe frame;
   if (!payload || rr_binframe_parse(payload, length, &frame) < 0 ||
       length != RR_BINFRAME_HDR_LEN + frame.len ||
       frame.hdr.direction != RR_BINFRAME_DIR_RX ||
       frame.len < 2 || frame.len > 4096) {
      return;
   }
   /* Server prefixes raw compressed Opus with the authorized 1-based
    * speaker slot. Each speaker gets its own decoder and RX mixer input. */
   unsigned speaker = 0;
   const uint8_t *opus_packet = NULL;
   size_t opus_length = 0;
   if (!rr_room_voice_payload_unwrap(frame.data, frame.len, &speaker,
                                      &opus_packet, &opus_length)) {
      return;
   }
   rr_client_roomvoice *voice = roomvoice_stream_context(sender, frame.hdr.stream);
   if (!voice || !roomvoice_selected_receiver(voice)) return;
   int16_t decoded[960];
   int frames = -1;
   bool started = false;
   unsigned decoded_rate = 16000;
   /* Decoded tracks belong exclusively to their room mixer. */
   g_mutex_lock(&voice->mutex);
   if (voice->joined && voice->server == sender && voice->stream == frame.hdr.stream &&
       !strcmp(voice->codec, "opus") && !memcmp(frame.hdr.codec, "opus", 4) &&
       roomvoice_load_opus()) {
      rr_roomvoice_rx *rx = &voice->rx[speaker];
      if (!rx->decoder) {
         int error = 0;
         rx->decoder = opus.create_decoder(voice->sample_rate ?
                                            (int)voice->sample_rate : 16000,
                                            1, &error);
         if (error || !rx->decoder) {
            rx->decoder = NULL;
         }
      }
      if (rx->decoder) {
         decoded_rate = voice->sample_rate ? voice->sample_rate : 16000;
         frames = opus.decode(rx->decoder, opus_packet,
                              (int)opus_length, decoded, 960, 0);
         started = rx->started;
      }
   }
   g_mutex_unlock(&voice->mutex);
   if (frames > 0) {
      if (!started) {
         started = audio_roomvoice_speaker_start(voice->room, speaker, decoded_rate);
         if (started) {
            g_mutex_lock(&voice->mutex);
            if (voice->joined && voice->server == sender &&
                voice->stream == frame.hdr.stream) {
               voice->rx[speaker].started = true;
            }
            g_mutex_unlock(&voice->mutex);
         }
      }
      if (started) {
         audio_roomvoice_speaker_push(voice->room, speaker, decoded, (size_t)frames);
      }
   }
}
static void roomvoice_closed_one(rr_client_roomvoice *voice, rrconn_t *sender) {
   bool was_keyed;
   g_mutex_lock(&voice->mutex);
   if (!voice->joined || (sender && sender != voice->server)) {
      g_mutex_unlock(&voice->mutex);
      return;
   }
   was_keyed = voice->keyed;
   rr_roomvoice_status_ui_t status = {0};
   const char *profile = voice->server ? rrclient_connection_name(voice->server) : NULL;
   g_strlcpy(status.profile, profile ? profile : "", sizeof(status.profile));
   g_strlcpy(status.room, voice->room, sizeof(status.room));
   roomvoice_encoder_clear(voice);
   roomvoice_decoder_clear(voice);
   voice->joined = voice->keyed = false;
   voice->speakers = 0;
   voice->server = NULL;
   g_mutex_unlock(&voice->mutex);
   if (!roomvoice_room_has_session(status.room))
      audio_roomvoice_room_close(status.room);
   if (g_atomic_pointer_get(&active_voice) == voice)
      g_atomic_int_set(&roomvoice_ptt_requested, 0);
   if (was_keyed && g_atomic_pointer_get(&active_voice) == voice)
      roomvoice_microphone(false);
   event_emit_message(&(rr_event_message_t){
      .name = RR_ROOMVOICE_STATUS_UI_EVENT, .sender = "roomvoice",
      .payload = &status, .length = sizeof(status)
   });
}
/* PART can precede an owner-side mesh cleanup notification. Stop local
 * microphone capture immediately rather than waiting for a round trip. */
static void roomvoice_closed(const char *event, const char *payload,
                             rrconn_t *sender, void *user) {
   (void)event; (void)payload; (void)user;
   if (!roomvoice_sessions) return;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      rr_client_roomvoice *session = g_ptr_array_index(roomvoice_sessions, i);
      if (session->joined && (!sender || session->server == sender))
         roomvoice_closed_one(session, sender);
   }
}
static void roomvoice_room_parted(const char *event, const char *room,
                                  rrconn_t *sender, void *user) {
   (void)event;
   (void)user;
   if (!room) {
      return;
   }
   if (!roomvoice_sessions) return;
   for (guint i = 0; i < roomvoice_sessions->len; i++) {
      rr_client_roomvoice *session = g_ptr_array_index(roomvoice_sessions, i);
      if (session->joined && (!sender || sender == session->server) &&
          !g_ascii_strcasecmp(session->room, room))
         roomvoice_closed_one(session, sender);
   }
}
/* Capture callback is not the core thread. Never call rr_transport_* or
 * the Opus encoder from a physical microphone/GStreamer callback. */
#define RR_ROOMVOICE_PCM_EVENT "client.roomvoice.pcm"
typedef struct {
   size_t bytes;
   unsigned sample_rate;
   gint generation;
   uint8_t pcm[1920]; /* 20ms at 48kHz mono S16. */
} rr_roomvoice_pcm_t;
static void roomvoice_pcm_core(const rr_event_message_t *msg, void *unused) {
   rr_client_roomvoice *voice = g_atomic_pointer_get(&active_voice);
   (void)unused;
   g_atomic_int_add(&roomvoice_pending, -1);
   if (!msg || msg->length != sizeof(rr_roomvoice_pcm_t) || !msg->payload) {
      return;
   }
   const rr_roomvoice_pcm_t *chunk = msg->payload;
   if (chunk->generation != g_atomic_int_get(&roomvoice_generation) ||
       !rrclient_roomvoice_talking() || g_atomic_int_get(&roomvoice_local_muted)) return;
   if (!chunk->bytes || chunk->bytes > sizeof(chunk->pcm) || (chunk->bytes & 1u)) {
      return;
   }
   if (chunk->sample_rate != 16000 && chunk->sample_rate != 48000) return;
   const int16_t *samples = (const int16_t *)chunk->pcm;
   size_t remaining = chunk->bytes / sizeof(int16_t);
   while (remaining) {
      unsigned char encoded[1500];
      int encoded_bytes = -1;
      rrconn_t *server;
      unsigned stream, seq = 0;
      g_mutex_lock(&voice->mutex);
      if (chunk->generation != g_atomic_int_get(&roomvoice_generation) ||
          !voice->joined || !voice->keyed ||
          voice->sample_rate != chunk->sample_rate ||
          strcmp(voice->codec, "opus") || !roomvoice_load_opus()) {
         g_mutex_unlock(&voice->mutex);
         return;
      }
      if (!voice->encoder) {
         int error = 0;
         voice->encoder = opus.create_encoder((int)voice->sample_rate,
                                             1, 2048, &error);
         if (error || !voice->encoder) {
            voice->encoder = NULL;
            g_mutex_unlock(&voice->mutex);
            return;
         }
         unsigned budget = voice->bandwidth_kbps ? voice->bandwidth_kbps : 128;
         int bitrate = (int)MIN(voice->sample_rate == 48000 ?
                                96000u : 64000u, budget * 700u);
         opus.ctl(voice->encoder, 4002, bitrate); /* OPUS_SET_BITRATE_REQUEST */
      }
      unsigned frame_samples = voice->sample_rate / 50;
      size_t count = MIN(remaining, (size_t)(frame_samples - voice->input_used));
      memcpy(voice->input + voice->input_used, samples, count * sizeof(*samples));
      voice->input_used += count;
      samples += count;
      remaining -= count;
      server = voice->server;
      stream = voice->stream;
      if (voice->input_used == frame_samples) {
         seq = ++voice->sequence;
         encoded_bytes = opus.encode(voice->encoder, voice->input,
                                    (int)frame_samples, encoded, sizeof(encoded));
         voice->input_used = 0;
      }
      g_mutex_unlock(&voice->mutex);
      if (encoded_bytes <= 0) {
         continue;
      }
      uint8_t *packet = NULL;
      int size = rr_binframe_frame(&packet, RR_BINFRAME_SUBSYS_AUDIO, "opus",
                                   RR_BINFRAME_DIR_TX, RR_BINFRAME_VFO_NA,
                                   RR_BINFRAME_RIG_NA, stream, seq, mono_us(),
                                   encoded, (size_t)encoded_bytes);
      if (size > 0 && packet && chunk->generation == g_atomic_int_get(&roomvoice_generation) &&
          !g_atomic_int_get(&roomvoice_local_muted)) {
         rrclient_send_tx_audio_frame(server, packet, (size_t)size, false);
      }
      free(packet);
   }
}
void rrclient_roomvoice_capture_rate(const void *pcm, size_t bytes,
                                      unsigned sample_rate) {
   rr_client_roomvoice *voice = g_atomic_pointer_get(&active_voice);
   const gint generation = g_atomic_int_get(&roomvoice_generation);
   if (!voice->initialized || !pcm || !bytes || (bytes & 1u) ||
       g_atomic_int_get(&roomvoice_local_muted) ||
       (sample_rate == 16000 ?
        !g_atomic_int_get(&roomvoice_capture_armed) :
        sample_rate == 48000 ?
        !g_atomic_int_get(&roomvoice_hq_capture_armed) : true)) return;
   const uint8_t *samples = pcm;
   size_t frame_bytes = sample_rate / 50u * sizeof(int16_t);
   for (size_t off = 0; off < bytes; off += frame_bytes) {
      rr_roomvoice_pcm_t chunk = {.sample_rate = sample_rate, .generation = generation};
      chunk.bytes = MIN(bytes - off, frame_bytes);
      memcpy(chunk.pcm, samples + off, chunk.bytes);
      /* Drop instead of allowing a stalled queue to produce late speech. */
      if (g_atomic_int_add(&roomvoice_pending, 1) >= 12) {
         g_atomic_int_add(&roomvoice_pending, -1);
         continue;
      }
      event_emit_message(&(rr_event_message_t){
         .name = RR_ROOMVOICE_PCM_EVENT, .sender = "capture",
         .payload = &chunk, .length = sizeof(chunk)
      });
   }
}
void rrclient_roomvoice_capture_room(const char *room, const void *pcm,
                                     size_t bytes, unsigned sample_rate) {
   rr_client_roomvoice *selected = g_atomic_pointer_get(&active_voice);
   if (!selected || !selected->joined || !room ||
       g_ascii_strcasecmp(selected->room, room)) return;
   rrclient_roomvoice_capture_rate(pcm, bytes, sample_rate);
}
void rrclient_roomvoice_capture(const void *pcm, size_t bytes) {
   rrclient_roomvoice_capture_rate(pcm, bytes, 16000);
}
void rrclient_roomvoice_init(void) {
   if (primary_voice.initialized) {
      return;
   }
   g_mutex_init(&primary_voice.mutex);
   primary_voice.initialized = true;
   roomvoice_sessions = g_ptr_array_new();
   event_on_message_domain_token(RR_ROOMVOICE_PCM_EVENT, roomvoice_pcm_core, NULL, "core");
   event_on("ws.msg.roomvoice", roomvoice_status, NULL);
   event_on_binary("roomvoice.frame", roomvoice_frame, NULL);
   event_on("disconnected", roomvoice_closed, NULL);
   event_on("client.room.parted", roomvoice_room_parted, NULL);
}
