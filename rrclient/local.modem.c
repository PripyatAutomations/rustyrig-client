#include <librustyrig/block.registry.h>
#include <librustyrig/audio.graph.h>
// SPDX-License-Identifier: GPL-2.0-only
/* GTK-free, receive-only external decoder supervisor. Owns up to eight worker processes on the client core context. PCM taps use trylock/nonblocking sockets;
 * never block audio or forward TX PCM/PTT.
 */
#include <errno.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <limits.h>
#include <glib/gwin32.h>
#endif

/* Decoder PCM and control traffic are never allowed to block audio.
 * Windows lacks MSG_DONTWAIT and MSG_NOSIGNAL; use a zero-time Winsock
 * readiness check and retain the same EAGAIN/EINTR contract as POSIX. */
static ssize_t modem_send_nowait(int fd, const void *data, size_t bytes) {
#ifdef _WIN32
   /* The decoder supervisor owns binary CRT pipes, not Winsock sockets.
    * Use bounded writes; future backpressure queues can make large writes
    * fully asynchronous, without pretending a CRT fd is a SOCKET. */
   return _write(fd, data, (unsigned)MIN(bytes, (size_t)INT_MAX));
#else
   return send(fd, data, bytes, MSG_DONTWAIT | MSG_NOSIGNAL);
#endif
}
static ssize_t modem_recv_nowait(int fd, void *data, size_t bytes) {
#ifdef _WIN32
   intptr_t native = _get_osfhandle(fd);
   if (native == -1 || native == -2) {
      errno = EBADF;
      return -1;
   }
   DWORD available = 0;
   if (!PeekNamedPipe((HANDLE)native, NULL, 0, NULL, &available, NULL)) {
      DWORD error = GetLastError();
      if (error == ERROR_BROKEN_PIPE) return 0;
      errno = EIO;
      return -1;
   }
   if (!available) {
      errno = EAGAIN;
      return -1;
   }
   return _read(fd, data, (unsigned)MIN(bytes, (size_t)available));
#else
   return recv(fd, data, bytes, MSG_DONTWAIT);
#endif
}
#include <libfwdspmgr/dsp-worker.h>
#ifdef _WIN32
#define MODEM_SERIAL_WRITE_FD(worker) ((worker).serial_write_fd)
#else
#define MODEM_SERIAL_WRITE_FD(worker) ((worker).serial_fd)
#endif
#include <rrclient/audio.h>
#include <rrclient/audio.blocks.h>
#include <librustyrig/audio.engine.h>
#include <rrclient/objects.h>
#include <rrclient/connman.h>
#include <rrclient/receiver.connect.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/map.store.h>
#include <rrclient/local.bridge.h>
#include <rrclient/sdr.local.h>
#include <rrclient/local.modem.h>
#include <rrclient/process.roles.h>
extern void rrclient_process_role_add(pid_t, rr_client_process_role_t) __attribute__((weak));
extern void rrclient_process_role_remove(pid_t) __attribute__((weak));
#include <rrclient/time.offset.h>
#include <rrclient/modem.capabilities.h>
#include <rrclient/modem.ui.h>
#include <rrclient/modem.ui.h>
#include <rrclient/modem.wiring.h>
#include <librustyrig/modem-link.h>
#include <librustyrig/kiss.h>
#include <rrclient/sercom.h>
#include <rrclient/modem.callsign.h>
#include <rrclient/watch.h>
#include <rrclient/database.h>
#include <librustyaxe/json.h>
#include <rrclient/ui.h>
#include <rrclient/frontend.h>
#include <rrclient/rrclient.h>

typedef struct {
   rr_dsp_worker_t worker;
   bool active, tx_enabled, tx_was_allowed, ptt_owned, tx_running;
   bool stream_active, stream_worker_started, stream_ending;
   size_t stream_len;
   char stream_queue[2048];
   gint64 ptt_deadline_us, release_at_us, tx_started_us;
   char pending_text[256];
   char source[64], engine[16], option[24];
   char tx_target[64], ptt_target[64];
   unsigned value, input_rate_hz;
   rr_pcm_resampler_t *rx_resampler;
   unsigned rx_resampler_source_rate;
   guint64 drops, received, pcm_frames_delivered;
   guint64 pcm_rx_dropped, pcm_tx_frames, pcm_tx_dropped;
   gint64 pcm_last_rx_us;
   char text[RR_LOCAL_MODEM_TEXT];
   size_t text_len;
   char line[RR_LOCAL_MODEM_TEXT];
   size_t line_len;
   rr_aprs_kiss_decoder_t kiss;
   rr_modem_link_parser_t packet_kiss;
   rr_modem_link_status_t link;
} decoder_t;
static ssize_t modem_worker_write_nowait(decoder_t *d, int fd, const void *bytes, size_t length) {
#ifdef _WIN32
   return rr_dsp_worker_write_nowait(&d->worker, fd, bytes, length);
#else
   return modem_send_nowait(fd, bytes, length);
#endif
}
static decoder_t decoders[RR_LOCAL_MODEM_MAX];
static rr_event_token_t decode_watch_token;
/* TX audio is routed to the 16 kHz encoder mix bus. The direct rig
 * endpoint is a logical route to that same gated transport, not a bypass
 * around PTT authorization or codec negotiation. */
/* TX defaults to forbidden for every future decoder. Open, tested encoders
 * must be deliberately approved here; unknown or proprietary modes never
 * acquire a PTT route just because an engine name was registered. */
static bool modem_tx_engine_allowed(const char *engine) {
   return rr_modem_has_cap(engine, RR_MODEM_CAP_TX_AUDIO);
}
static bool modem_tx_audio_target(const char *target) {
   if (!target) return false;
   if (!strcmp(target, "local.mix.tx.lq")) return true;
   /* Per-receiver TX graph IDs are rig.<8 hex digits>.tx. Do not
    * resolve them through the focused RIG selector or accept the old
    * global sink alias: each cable must retain its actual destination. */
   if (strlen(target) != 15 || strncmp(target, "rig.", 4) ||
       strcmp(target + 12, ".tx")) return false;
   for (unsigned i=4; i<12; i++)
      if (!g_ascii_isxdigit(target[i])) return false;
   return true;
}
static bool modem_tx_wired(const decoder_t *d) {
   return modem_tx_audio_target(d->tx_target);
}
/* One authorization vocabulary for keyboard/waveform and future packet
 * modems. Routing enables a request, NEVER hardware permission itself.
 * Actual rig PTT is granted by rrclient_modem_ptt_send(). */
static rr_modem_link_authority_t modem_tx_authority(
   const decoder_t *d,bool ptt_confirmed,bool radio_active) {
   return (rr_modem_link_authority_t){
      .engine_tx_reviewed=modem_tx_engine_allowed(d->engine),
      .operator_enabled=d->active && d->tx_enabled,
      .audio_tx_wired=modem_tx_wired(d),
      .ptt_wired=d->ptt_target[0] != 0,
      .lease_owned=d->ptt_owned,
      .ptt_confirmed=ptt_confirmed,
      .radio_tx_active=radio_active
   };
}
static bool modem_tx_can_request_ptt(const decoder_t *d) {
   rr_modem_link_authority_t a=modem_tx_authority(d,false,false);
   return rr_modem_link_ptt_request_ok(&a);
}

static GMutex decoder_lock;
static guint poll_id, restore_id;
static bool initialized;
static rr_event_token_t request_token, serial_input_token, rehash_token;
static char last_status[192];
static volatile gint modem_tx_active;
/* Client-local corrected UTC for display/events/FT8; never modify the OS clock. */
static gint digimode_offset_ms;
int rr_local_modem_time_offset_ms(void) {
   return g_atomic_int_get(&digimode_offset_ms);
}
int64_t rr_local_modem_corrected_time_us(void) {
   return rr_client_corrected_utc_us(g_get_real_time(), rr_local_modem_time_offset_ms());
}
static void apply_ft8_offset(decoder_t *d) {
   if (!d->active || (strcmp(d->engine, "ft8") && strcmp(d->engine, "ft4") && strcmp(d->engine, "wspr")) || d->worker.serial_fd < 0) {
      return;
   }
   char command[48];
   int len = g_snprintf(command, sizeof(command), "OFFSET_MS %d\n", rr_local_modem_time_offset_ms());
   if (len > 0 && (size_t)len < sizeof(command)) {
      (void)modem_worker_write_nowait(d, MODEM_SERIAL_WRITE_FD(d->worker), command, (size_t)len);
   }
}

bool rr_local_modem_tx_in_progress(void) {
   return g_atomic_int_get(&modem_tx_active) != 0;
}

static void modem_refresh_tx_active(void) {
   gboolean any = FALSE;

   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      if (decoders[i].ptt_owned || decoders[i].tx_running) {
         any = TRUE;
         break;
      }
   }

   g_atomic_int_set(&modem_tx_active, any);
}

static void append_text(decoder_t *d, const char *bytes, size_t n) {
   for (size_t i = 0; i < n; i++) {
      unsigned char ch = (unsigned char)bytes[i];

      if (ch < 32 && ch != '\n' && ch != '\r' && ch != '\t') {
         continue;
      }

      if (d->text_len + 2 >= sizeof(d->text)) {
         memmove(d->text, d->text + 512, d->text_len - 512);
         d->text_len -= 512;
      }
      d->text[d->text_len++] = ch == '\r' ? '\n' : (char)ch;
      d->text[d->text_len] = 0;
   }
}

static void modem_ptt_source(unsigned index, char out[64]) {
   g_snprintf(out, 64, "modem%u.ptt", index + 1);
}

static void modem_release_ptt(unsigned index) {
   decoder_t *d = &decoders[index];

   if (d->ptt_owned) {
      char source[64];
      modem_ptt_source(index, source);
      rrclient_modem_ptt_send(source, d->ptt_target, false);
   }
   d->ptt_owned = false;
   d->tx_running = false;
   modem_refresh_tx_active();
   d->pending_text[0] = 0;
   d->stream_active = d->stream_worker_started = d->stream_ending = false;
   d->stream_len = 0;
   d->ptt_deadline_us = d->release_at_us = d->tx_started_us = 0;
}

static void modem_cancel_waveform(decoder_t *d) {
   static const char cancel[] = "CANCEL\n";

   if (d->active && d->worker.serial_fd >= 0) {
      modem_send_nowait(d->worker.serial_fd, cancel, sizeof(cancel) - 1);
   }
}

static void stop_one(unsigned index) {
   decoder_t *d = &decoders[index];
   modem_cancel_waveform(d);
   modem_release_ptt(index);
   g_mutex_lock(&decoder_lock);
   rr_pcm_resampler_free(d->rx_resampler);
   d->rx_resampler = NULL;
   d->rx_resampler_source_rate = 0;
   d->line_len = 0;

   if (d->active) {
      if (rrclient_process_role_remove)
         rrclient_process_role_remove(d->worker.pid);
      rr_dsp_worker_stop(&d->worker);
      d->active = false;
   }
   g_mutex_unlock(&decoder_lock);
}

/* The fixed descriptors grant reviewed mode semantics and TX capabilities.
 * Workers installed later may supply additional RX-only modes. Registry
 * entries are snapshotted under a lock for GTK/TUI readers. */
#define RR_MODEM_DYNAMIC_MAX 64
static GMutex modem_registry_lock;
static rr_local_modem_worker_t modem_dynamic[RR_MODEM_DYNAMIC_MAX];
static size_t modem_dynamic_count;
/* Installed, bundled, and developer workers share the same lookup.
 * A user-selected directory wins on every host; no downloads or shell.
 * The macOS locations cover both Homebrew prefixes. */
#ifdef _WIN32
static const char *const modem_worker_dirs[] = {"bin/modems", "modems"};
#elif defined(__APPLE__)
static const char *const modem_worker_dirs[] = {
   "/opt/homebrew/libexec/rustyrig/modems",
   "/usr/local/libexec/rustyrig/modems",
   "modems", "modems/ft8"
};
#else
static const char *const modem_worker_dirs[] = {
   "/usr/libexec/rustyrig/modems", "/usr/lib/rustyrig/modems",
   "/usr/local/libexec/rustyrig/modems", "modems", "modems/ft8"
};
#endif
static size_t modem_worker_dir_count(void) {
   return G_N_ELEMENTS(modem_worker_dirs) + (g_getenv("RR_MODEM_WORKER_DIR") && *g_getenv("RR_MODEM_WORKER_DIR") ? 1 : 0)
#ifdef _WIN32
      + 2
#endif
      ;
}
static const char *modem_worker_directory(size_t index) {
   const char *override = g_getenv("RR_MODEM_WORKER_DIR");
   const bool configured = override && *override;
   if (configured && !index) return override;
   if (configured) index--;
#ifdef _WIN32
   if (index < 2) {
      /* Installed Windows clients must not depend on their working directory. */
      static _Thread_local char installed[2][1024];
      gchar *root = g_win32_get_package_installation_directory_of_module(NULL);
      if (!root) return NULL;
      g_snprintf(installed[index], sizeof(installed[index]), "%s/%s",
                 root, index ? "bin/modems" : "modems");
      g_free(root);
      return installed[index];
   }
   index -= 2;
#endif
   return index < G_N_ELEMENTS(modem_worker_dirs) ? modem_worker_dirs[index] : NULL;
}
static bool modem_binary_name(const char *name, char engine[16]) {
   if (!name || !g_str_has_prefix(name, "rrmodem-")) {
      return false;
   }
   const char *suffix = name + 8;
   size_t len = strlen(suffix);
#ifdef _WIN32
   if (len > 4 && !g_ascii_strcasecmp(suffix + len - 4, ".exe")) len -= 4;
#endif
   if (!len || len >= 16) {
      return false;
   }
   for (size_t i = 0; i < len; i++) {
      const unsigned char p = (unsigned char)suffix[i];
      if (!g_ascii_islower(p) && !g_ascii_isdigit(p) && p != '-') {
         return false;
      }
   }
   memcpy(engine, suffix, len);
   engine[len] = '\0';
   /* Deprecated script/JS bridge workers must never enter the dynamic
    * discovery path, even if left over from an older installation. */
   if (!strcmp(engine, "fmlink") || !strcmp(engine, "mt63") ||
       !strcmp(engine, "pskr") || !strcmp(engine, "psk8"))
      return false;
   return true;
}
bool rr_local_modem_engine_cap(const char *engine, unsigned capability) {
   if (rr_modem_has_cap(engine, capability)) {
      return true;
   }
   /* Never extend a known engine's permissions from an executable scan. */
   if (rr_modem_descriptor_find(engine) || capability != RR_MODEM_CAP_RX) {
      return false;
   }
   gboolean found = FALSE;
   g_mutex_lock(&modem_registry_lock);
   for (size_t i = 0; i < modem_dynamic_count; i++) {
      if (!strcmp(modem_dynamic[i].engine, engine)) {
         found = TRUE;
         break;
      }
   }
   g_mutex_unlock(&modem_registry_lock);
   return found;
}
size_t rr_local_modem_registry_count(void) {
   g_mutex_lock(&modem_registry_lock);
   size_t n = rr_modem_descriptor_count() + modem_dynamic_count;
   g_mutex_unlock(&modem_registry_lock);
   return n;
}
bool rr_local_modem_registry_at(size_t index, rr_local_modem_worker_t *out) {
   if (!out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   if (index < rr_modem_descriptor_count()) {
      const rr_modem_descriptor_t *d = rr_modem_descriptor_at(index);
      g_strlcpy(out->engine, d->engine, sizeof(out->engine));
      g_strlcpy(out->executable, d->executable, sizeof(out->executable));
      out->capabilities = d->capabilities;
      out->available = rr_local_modem_worker_available(d->engine);
      return true;
   }
   index -= rr_modem_descriptor_count();
   g_mutex_lock(&modem_registry_lock);
   bool found = index < modem_dynamic_count;
   if (found) {
      *out = modem_dynamic[index];
   }
   g_mutex_unlock(&modem_registry_lock);
   if (found) {
      out->available = rr_local_modem_worker_available(out->engine);
   }
   return found;
}
static const char *worker_path(const char *engine) {
   const rr_modem_descriptor_t *desc = rr_modem_descriptor_find(engine);
   char executable[64] = {0};
   if (desc) {
      g_strlcpy(executable, desc->executable, sizeof(executable));
   } else {
      g_mutex_lock(&modem_registry_lock);
      for (size_t i = 0; i < modem_dynamic_count; i++) {
         if (!strcmp(engine, modem_dynamic[i].engine)) {
            g_strlcpy(executable, modem_dynamic[i].executable, sizeof(executable));
            break;
         }
      }
      g_mutex_unlock(&modem_registry_lock);
   }
   if (!*executable) {
      return NULL;
   }
   static _Thread_local char candidate[1024];
   for (size_t i = 0; i < modem_worker_dir_count(); i++) {
      const char *directory = modem_worker_directory(i);
      if (!directory) continue;
#ifdef _WIN32
      g_snprintf(candidate, sizeof(candidate), "%s/%s.exe", directory, executable);
#else
      g_snprintf(candidate, sizeof(candidate), "%s/%s", directory, executable);
#endif
#ifdef _WIN32
      /* Windows does not use POSIX executable permission bits; the .exe
       * suffix and regular-file check are the relevant local constraints. */
      if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) return candidate;
#else
      if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR) && !access(candidate, X_OK)) {
         return candidate;
      }
#endif
   }
   return NULL;
}
bool rr_local_modem_worker_available(const char *engine) {
   if (!rr_local_modem_engine_cap(engine, RR_MODEM_CAP_RX)) {
      return false;
   }
   if (!strcmp(engine, "acars")) {
      /* The worker and its external acarsdec decoder are native C now.
       * Never require Python merely to show/launch an ACARS block. */
      gchar *decoder = g_find_program_in_path("acarsdec");
      bool ready = decoder != NULL;
      g_free(decoder);
      if (!ready) return false;
   }
   if (!strcmp(engine, "multimon")) {
      gchar *upstream = g_find_program_in_path("multimon-ng");
      if (!upstream) {
         return false;
      }
      g_free(upstream);
   }
   return worker_path(engine) != NULL;
}
/* File names are discovery candidates, never shell commands. Only installed
 * executable regular files with valid bounded engine names are admitted.
 * No mode is started by a scan; unknown modes are RX-only with no PTT grant. */
static void modem_inventory_scan(const char *reason) {
   rr_local_modem_worker_t found[RR_MODEM_DYNAMIC_MAX] = {0};
   size_t added = 0;
   for (size_t dir = 0; dir < modem_worker_dir_count(); dir++) {
      const char *directory = modem_worker_directory(dir);
      if (!directory) continue;
      GDir *entries = g_dir_open(directory, 0, NULL);
      if (!entries) {
         continue;
      }
      const char *name;
      while ((name = g_dir_read_name(entries))) {
         char engine[16];
         if (!modem_binary_name(name, engine)) {
            continue;
         }
         gchar *path = g_build_filename(directory, name, NULL);
   #ifdef _WIN32
      bool executable = g_file_test(path, G_FILE_TEST_IS_REGULAR);
#else
      bool executable = g_file_test(path, G_FILE_TEST_IS_REGULAR) && !access(path, X_OK);
#endif
         g_free(path);
         if (!executable) {
            continue;
         }
         bool builtin = false;
         for (size_t k = 0; k < rr_modem_descriptor_count(); k++) {
            if (!strcmp(rr_modem_descriptor_at(k)->executable, name)) {
               builtin = true;
               break;
            }
         }
         if (builtin || rr_modem_descriptor_find(engine)) {
            continue;
         }
         bool duplicate = false;
         for (size_t k = 0; k < added; k++) {
            if (!strcmp(found[k].engine, engine)) {
               duplicate = true;
            }
         }
         if (duplicate) {
            continue;
         }
         if (added >= RR_MODEM_DYNAMIC_MAX) {
            Log(LOG_WARN, "modem", "Dynamic modem registry full; skipped %s", name);
            continue;
         }
         rr_local_modem_worker_t *entry = &found[added++];
         g_strlcpy(entry->engine, engine, sizeof(entry->engine));
         g_strlcpy(entry->executable, name, sizeof(entry->executable));
         entry->capabilities = RR_MODEM_CAP_RX;
         entry->available = true;
      }
      g_dir_close(entries);
   }
   g_mutex_lock(&modem_registry_lock);
   for (size_t i = 0; i < added; i++) {
      bool present = false;
      for (size_t k = 0; k < modem_dynamic_count; k++) {
         if (!strcmp(found[i].engine, modem_dynamic[k].engine)) {
            present = true;
            break;
         }
      }
      if (!present) {
         Log(LOG_INFO, "modem", "Registered RX-only worker: %s (%s)", found[i].engine, found[i].executable);
      }
   }
   for (size_t i = 0; i < modem_dynamic_count; i++) {
      bool present = false;
      for (size_t k = 0; k < added; k++) {
         if (!strcmp(modem_dynamic[i].engine, found[k].engine)) {
            present = true;
            break;
         }
      }
      if (!present) {
         Log(LOG_INFO, "modem", "Worker no longer installed: %s", modem_dynamic[i].engine);
      }
   }
   memcpy(modem_dynamic, found, added * sizeof(found[0]));
   modem_dynamic_count = added;
   g_mutex_unlock(&modem_registry_lock);
   unsigned installed = 0, missing = 0;
   for (size_t i = 0; i < rr_modem_descriptor_count(); i++) {
      if (rr_local_modem_worker_available(rr_modem_descriptor_at(i)->engine)) {
         installed++;
      } else {
         missing++;
      }
   }
   Log(LOG_INFO, "modem", "Worker scan (%s): %u built-in modes available, %u missing, %zu newly registered RX-only modes", reason ? reason : "startup",
       installed, missing, added);
}
static void modem_inventory_rehash(const char *event, const char *data, rrconn_t *conn, void *unused) {
   (void)event;
   (void)conn;
   (void)unused;
   modem_inventory_scan(data ? data : "rehash");
}

/* Resolve RF tuning in the core event domain, never from GTK. Stream UUIDs refer to remote VFO resources; local SDRs use the VFO letter. */
/* Resolve the dial frequency from the *actual* connected decoder source.
 * Modems can receive an output-switch lane or an inline DSP block rather
 * than the original room/SDR source. Follow that graph path, never borrow
 * the currently selected VFO from an unrelated rig. */
typedef struct {
   const char *uuid;
   uint64_t hz;
   char *grid;
   size_t grid_capacity;
} decoder_frequency_query_t;
static void decoder_copy_grid(const char *value,char *grid,size_t capacity) {
   rr_map_bounds_t bounds;
   if(grid && capacity && !*grid && value && strlen(value)<capacity &&
      rr_map_grid_bounds(value,&bounds))g_strlcpy(grid,value,capacity);
}
static void decoder_directory_grid(const char *url,char *grid,size_t capacity) {
   if(!url || !*url || !grid || !capacity || *grid)return;
   const receiver_directory_entry_t *e=receiver_directory_find_url(url);
   if(e)decoder_copy_grid(e->grid,grid,capacity);
}
static void decoder_frequency_in_context(void *data) {
   decoder_frequency_query_t *q=data;
   const dict *vfo=rrclient_object_descriptor(q->uuid);
   const char *owner=vfo?dict_get((dict *)vfo,"object.owner",""):"";
   const dict *rig=*owner?rrclient_object_descriptor(owner):NULL;
   const dict *descriptors[]={vfo,rig};
   for(unsigned i=0;i<G_N_ELEMENTS(descriptors);i++) {
      const dict *d=descriptors[i];
      if(!d)continue;
      decoder_copy_grid(dict_get((dict *)d,"object.gridsquare",""),q->grid,q->grid_capacity);
      decoder_copy_grid(dict_get((dict *)d,"object.grid",""),q->grid,q->grid_capacity);
   }
   const dict *frequency=rrclient_object_property(q->uuid,"frequency");
   if(!frequency || !dict_get_bool((dict *)frequency,"property.known",false) ||
      !dict_get_bool((dict *)frequency,"property.available",true))return;
   const long hz=dict_get_long((dict *)frequency,"property.value",0);
   if(hz>0)q->hz=(uint64_t)hz;
}
static void decoder_local_origin(char vfo,char *origin,size_t capacity,
                                 char *grid,size_t grid_capacity) {
   if(!origin || capacity<=4)return;
   if(rrclient_local_bridge_url_vfo(vfo,origin+4,capacity-4)) {
      memcpy(origin,"url:",4);
      decoder_directory_grid(origin+4,grid,grid_capacity);
   }
}
static uint64_t decoder_source_frequency_chain(const char *source,unsigned depth,
                                                char *vfo,size_t capacity,
                                                char *origin,size_t origin_capacity,
                                                char *grid,size_t grid_capacity) {
   if (!source || !*source || depth>8) return 0;
   if (g_str_has_prefix(source,"local.sdr.") &&
       source[10]>='A' && source[10]<='Z' && !source[11]) {
      uint64_t hz=0;
      /* VFO association is useful even when its current dial has not
       * arrived. Keep identity and RF frequency separate. */
      if(vfo && capacity)g_strlcpy(vfo,source,capacity);
      decoder_local_origin(source[10],origin,origin_capacity,grid,grid_capacity);
      return rrclient_local_bridge_state_vfo(source[10],&hz,NULL) ? hz : 0;
   }
   unsigned slot=0,output=0;
   char extra=0;
   if (sscanf(source,"proc.utility.%u.N%u%c",&slot,&output,&extra)==2 &&
       output>=1 && output<=RR_AUDIO_SWITCH_OUTPUT_MAX) {
      rr_audio_utility_info_t info={0};
      /* Z is a native one-input selector; it has no mixer instance.
       * rr_audio_utility_input() is mixer-only and would *always* fail. */
      if (rr_audio_utility_get(slot,&info) && info.kind=='Z' &&
          info.source_a[0] && strcmp(info.source_a,source))
         return decoder_source_frequency_chain(info.source_a,depth+1,vfo,capacity,origin,origin_capacity,grid,grid_capacity);
      return 0;
   }
   if (sscanf(source,"proc.utility.%u%c",&slot,&extra)==1 && slot) {
      rr_audio_utility_info_t info={0};
      if (rr_audio_utility_get(slot,&info)) {
         /* A multi-source mixer has no single RF dial to attribute;
          * inline DSP processors with one source do. */
         /* A/B and N-way selectors need an authoritative selected
          * input, not the first configured source. Until that is exposed,
          * their tuning is unknown. Likewise do not guess stereo ancestry. */
         if(!info.kind || strchr("MTEPWJ",info.kind) || info.source_b[0])
            return 0;
         if(info.source_a[0] && strcmp(info.source_a,source))
            return decoder_source_frequency_chain(info.source_a,depth+1,vfo,capacity,origin,origin_capacity,grid,grid_capacity);
      }
   }
   struct rrclient_rx_stream streams[RR_LOCAL_MODEM_STREAMS]={0};
   const size_t count=audio_rx_streams(streams,G_N_ELEMENTS(streams));
   for(size_t i=0;i<MIN(count,G_N_ELEMENTS(streams));i++) {
      if(strcmp(streams[i].id,source)) continue;
      if(!strcmp(streams[i].server,"Local")) {
         const char *vfo_suffix=strrchr(streams[i].uuid,'_');
         uint64_t hz=0;
         if(vfo_suffix && vfo_suffix[1]>='a' && vfo_suffix[1]<='z' &&
            !vfo_suffix[2] &&
            rrclient_local_bridge_state_vfo((char)g_ascii_toupper(vfo_suffix[1]),&hz,NULL)) {
            if(vfo && capacity)g_strlcpy(vfo,streams[i].uuid,capacity);
            decoder_local_origin((char)g_ascii_toupper(vfo_suffix[1]),origin,origin_capacity,grid,grid_capacity);
            return hz;
         }
      }
      if(!streams[i].uuid[0] || !streams[i].server[0] ||
         !strcmp(streams[i].server,"Local")) return 0;
      rrconn_t *connection=rrclient_connection_find(streams[i].server);
      if(!connection || !connection->is_ws || !connection->authenticated)return 0;
      if(vfo && capacity)g_strlcpy(vfo,streams[i].uuid,capacity);
      if(origin && origin_capacity && streams[i].room[0]) {
         char *url=rrclient_receiver_room_url(streams[i].server,streams[i].room);
         int n=url && *url?g_snprintf(origin,origin_capacity,"url:%s",url):
             g_snprintf(origin,origin_capacity,"room:%s/%s",streams[i].server,streams[i].room);
         if(n<0 || (size_t)n>=origin_capacity)origin[0]=0;
         decoder_directory_grid(url,grid,grid_capacity);
         g_free(url);
      }
      decoder_frequency_query_t query={.uuid=streams[i].uuid,
                         .grid=grid,.grid_capacity=grid_capacity};
      rrclient_connection_dispatch(connection,decoder_frequency_in_context,&query);
      return query.hz;
   }
   return 0;
}
bool rr_local_modem_source_vfo(const char *source,char *vfo_id,size_t capacity,
                               uint64_t *dial_hz) {
   if(vfo_id && capacity)vfo_id[0]=0;
   if(dial_hz)*dial_hz=0;
   if(!vfo_id || !capacity)return false;
   const uint64_t hz=decoder_source_frequency_chain(source,0,vfo_id,capacity,NULL,0,NULL,0);
   if(!vfo_id[0])return false;
   if(dial_hz)*dial_hz=hz;
   return true;
}
static void decoder_capture_origin(rr_local_modem_decode_t *item) {
   item->frequency_hz=decoder_source_frequency_chain(item->source,0,NULL,0,
                    item->receiver_origin,sizeof(item->receiver_origin),
                    item->receiver_grid,sizeof(item->receiver_grid));
}

/* Whole-token matching, independent of GTK and active Terminal tabs. */
static char *decode_plain(const rr_local_modem_decode_t *d) {
   if (d->line[0] != '{') {
      return g_strdup(d->line);
   }
   dict *json = json2dict(d->line);
   if (!json) {
      return NULL;
   }
   const char *type = dict_get(json, "type", "");
   const char *text = dict_get(json, "text", NULL);
   char *plain = NULL;
   if (text && *text && (!g_ascii_strcasecmp(d->engine, "ft8") ? !strcmp(type, "ft8.decode") : TRUE)) {
      plain = g_strdup(text);
   }
   dict_free(json);
   return plain;
}
/* A reported Maidenhead locator is a decoded claim about the heard
 * station, not the listener's location. Only accept an adjacent CALL GRID
 * pair, never a free-floating grid elsewhere in an arbitrary message. */
static char *watch_decode_grid(const char *body,const char *call) {
   if(!body || !call || !*call) return NULL;
   gchar **tokens=g_strsplit_set(body," \t\r\n,;:<>!?()[]",-1);
   char *result=NULL;
   for(guint i=0;tokens && tokens[i];i++) {
      if(g_ascii_strcasecmp(tokens[i],call)) continue;
      for(guint j=i+1;tokens[j];j++) {
         if(!*tokens[j]) continue;
         gchar *upper=g_ascii_strup(tokens[j],-1);
         if(rr_watch_is_grid(upper)) result=upper;
         else g_free(upper);
         break;
      }
      break;
   }
   g_strfreev(tokens);
   return result;
}
static void callsign_notify(const rr_local_modem_decode_t *d, const char *body, const char *call, const char *kind, int watch_id) {
   dict *fields = dict_new();
   if (!fields) {
      return;
   }
   dict_add(fields, "callsign", call);
   const rr_watch_region_t *region = rr_watch_region(call);
   if (region) {
      dict_add(fields, "country", region->country);
      dict_add(fields, "dxcc_prefix", region->entity);
      dict_add(fields, "continent", region->continent);
      if (region->cq) {
         dict_add_int(fields, "cq_zone", region->cq);
      }
      if (region->itu) {
         dict_add_int(fields, "itu_zone", region->itu);
      }
   }
   dict_add_bool(fields, "cq", rr_modem_callsign_in_text(body, "CQ"));
   dict_add(fields, "kind", kind);
   dict_add(fields, "origin", "modem");
   dict_add(fields, "receiver_origin", d->receiver_origin);
   dict_add(fields, "receiver_grid", d->receiver_grid);
   char modem[24];
   g_snprintf(modem, sizeof(modem), "modem%u", d->slot);
   dict_add(fields, "modem", modem);
   dict_add(fields, "audio_source", d->source);
   /* Enrich source metadata from the exact RX stream, not the selected GTK rig. */
   struct rrclient_rx_stream matched[RR_LOCAL_MODEM_STREAMS] = {0};
   size_t nmatched = audio_rx_streams(matched, G_N_ELEMENTS(matched));
   const char *rig = "", *model = "", *server = "", *vfo_uuid = "", *rx_room = "";
   for (size_t i = 0; i < MIN(nmatched, G_N_ELEMENTS(matched)); i++) {
      const struct rrclient_rx_stream *rx = &matched[i];
      if (strcmp(rx->id, d->source)) {
         continue;
      }
      server = rx->server;
      rx_room = rx->room;
      vfo_uuid = rx->uuid;
      if (rx->room[0] == '#' && strstr(rx->room, "-rig")) {
         rig = rx->room + 1;
      }
      if (rx->uuid[0]) {
         const dict *vfo = rrclient_object_descriptor(rx->uuid);
         const char *owner = vfo ? dict_get((dict *)vfo, "object.owner", NULL) : NULL;
         const dict *parent = owner ? rrclient_object_descriptor(owner) : NULL;
         if (parent && !strcmp(dict_get((dict *)parent, "object.type", ""), "rig")) {
            model = dict_get((dict *)parent, "object.model", "");
            const char *room = dict_get((dict *)parent, "object.room", "");
            if (room[0] == '#') {
               rig = room + 1;
            }
         }
      }
      break;
   }
   dict_add(fields, "rig", rig);
   dict_add(fields, "model", model);
   dict_add(fields, "server", server);
   dict_add(fields, "rx_room", rx_room);
   dict_add(fields, "vfo_uuid", vfo_uuid);
   /* Prefer the true RX source's advertised site/locator; do not silently
    * substitute the local operator's station.grid for a remote SDR. */
   dict_add(fields,"receiver_grid",d->receiver_grid);
   dict_add(fields,"receiver_origin",d->receiver_origin);
   char *reported_grid=watch_decode_grid(body,call);
   dict_add(fields,"heard_grid",reported_grid?reported_grid:"");
   g_free(reported_grid);
   dict_add(fields, "text", body);
   dict_add(fields, "raw", d->line);
   dict_add_long(fields, "time_ms", (long)(rr_local_modem_corrected_time_us() / 1000));
   dict_add_int(fields, "time_offset_ms", rr_local_modem_time_offset_ms());
   dict_add_bool(fields, "own", !strcmp(kind, "own"));
   dict_add(fields, "engine", d->engine);
   dict_add(fields, "mode", rr_modem_callsign_mode(d->engine, d->mode));
   dict_add(fields, "source", d->source);
   const char *band = rr_modem_callsign_band(d->frequency_hz);
   dict_add(fields, "band", band ? band : "");
   dict_add_int(fields, "slot", (int)d->slot);
   dict_add_long(fields, "frequency_hz", (long)d->frequency_hz);
   dict_add_int(fields, "watch_id", watch_id);
   if (d->line[0] == '{') {
      dict *raw = json2dict(d->line);
      if (raw) {
         const char *keys[] = {"audio_hz",        "dt",     "sync_score",           "snr", "baud", "shift_hz", "mark_hz", "tune_hz", "auto_tune", "center_hz",
                               "tuned_center_hz", "afc_hz", "timing_adjust_samples"};
         for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
            val_type_t type = dict_get_type(raw, keys[i]);
            if (type == VAL_STR) {
               const char *value = dict_get(raw, keys[i], NULL);
               if (value && *value) {
                  dict_add(fields, keys[i], value);
               }
            } else if (type != VAL_END && type != VAL_NULL) {
               /* Preserve worker-supplied numeric metrics as numbers. */
               dict_add_double(fields, keys[i], dict_get_double(raw, keys[i], 0));
            }
         }
         if (dict_get_type(raw, "locked") == VAL_BOOL) {
            dict_add_bool(fields, "locked", dict_get_bool(raw, "locked", false));
         }
         dict_free(raw);
      }
   }
   char *json = dict2json(fields);
   if (json) {
      event_emit(RR_WATCH_CALLSIGN_EVENT, NULL, json);
   }
   free(json);
   dict_free(fields);
}
/* Collect matches before emitting events. Script handlers may update the
 * watchlist; never invoke them while SQLite is stepping its SELECT cursor. */
typedef struct {
   char *callsign;
   int id;
} watch_hit_t;
typedef struct {
   const rr_local_modem_decode_t *decode;
   const char *text;
   GPtrArray *hits;
   gboolean global_cq;
} watch_context_t;
static void watch_hit_free(gpointer data) {
   watch_hit_t *hit = data;
   g_free(hit->callsign);
   g_free(hit);
}
static void callsign_watch_rule(const rrclient_watched_call_t *rule, void *data) {
   watch_context_t *ctx = data;
   if (!rule->callsign) {
      return;
   }
   const char *mode = rr_modem_callsign_mode(ctx->decode->engine, ctx->decode->mode), *band = rr_modem_callsign_band(ctx->decode->frequency_hz);
   gboolean mode_ok = !g_ascii_strcasecmp(rule->mode, "Any") || !g_ascii_strcasecmp(rule->mode, mode) ||
                      (!g_ascii_strcasecmp(rule->mode, "PSK31") && (!g_ascii_strcasecmp(mode, "BPSK31") || !g_ascii_strcasecmp(mode, "QPSK31")));
   gboolean band_ok = !g_ascii_strcasecmp(rule->band, "Any") || (band && !g_ascii_strcasecmp(rule->band, band));
   if (mode_ok && band_ok) {
      char *call = rr_watch_match(ctx->text, rule->callsign, rule->match_type, rule->cq_only || ctx->global_cq);
      if (!call) {
         return;
      }
      watch_hit_t *hit = g_new0(watch_hit_t, 1);
      hit->callsign = call;
      hit->id = rule->id;
      g_ptr_array_add(ctx->hits, hit);
   }
}
static void notify_decode_callsigns(const rr_local_modem_decode_t *d) {
   char *plain = decode_plain(d);
   if (!plain || !*plain) {
      g_free(plain);
      return;
   }
   GPtrArray *hits = g_ptr_array_new_with_free_func(watch_hit_free);
   char *cq = rrclient_database_setting_get("watch.cq-only");
   watch_context_t ctx = {.decode = d, .text = plain, .hits = hits, .global_cq = !g_strcmp0(cq, "true")};
   g_free(cq);
   rrclient_database_watched_calls_foreach(callsign_watch_rule, &ctx);
   char *own = rrclient_database_setting_get("modem.my_callsign");
   for (guint i = 0; i < hits->len; i++) {
      const watch_hit_t *hit = g_ptr_array_index(hits, i);
      callsign_notify(d, plain, hit->callsign, "watchlist", hit->id);
   }
   if (own && rr_modem_callsign_in_text(plain, own)) {
      callsign_notify(d, plain, own, "own", 0);
   }
   g_free(own);
   g_ptr_array_unref(hits);
   g_free(plain);
}

/* Every successfully decoded message gets a script-visible event, not just
 * callsigns on a watchlist. A worker's status/control JSON is not a decode.
 * Keep this on the client core domain, regardless of any GTK map/view. */
static void publish_decode_event(const rr_local_modem_decode_t *d) {
   char *plain = decode_plain(d);
   if (!plain || !*plain) {
      g_free(plain);
      return;
   }
   dict *fields = dict_new();
   if (!fields) {
      g_free(plain);
      return;
   }
   dict_add(fields, "text", plain);
   dict_add(fields, "raw", d->line);
   dict_add(fields, "engine", d->engine);
   const char *actual_mode = rr_modem_callsign_mode(d->engine, d->mode);
   dict *multimon = NULL;
   if ((!strcmp(d->engine, "multimon") || !strcmp(d->engine, "rtty") || !strcmp(d->engine, "mfsk") || !strcmp(d->engine, "contestia") ||
        !strcmp(d->engine, "navtex") || !strcmp(d->engine, "amtor") || !strcmp(d->engine, "domino") || !strcmp(d->engine, "thor") || !strcmp(d->engine, "cw") ||
        !strcmp(d->engine, "throb") || !strcmp(d->engine, "ifkp") || !strcmp(d->engine, "fsq") || !strcmp(d->engine, "rsid") || !strcmp(d->engine, "pi4")) &&
       d->line[0] == '{') {
      multimon = json2dict(d->line);
      if (multimon) {
         actual_mode = dict_get(multimon, "mode", actual_mode);
      }
   }
   dict_add(fields, "mode", actual_mode);
   if (multimon) {
      dict_free(multimon);
   }
   dict_add(fields, "source", d->source);
   dict_add(fields, "origin", "modem");
   dict_add_bool(fields, "cq", strcmp(d->engine, "multimon") && rr_modem_callsign_in_text(plain, "CQ"));
   dict_add_int(fields, "slot", (int)d->slot);
   dict_add_long(fields, "frequency_hz", (long)d->frequency_hz);
   dict_add_long(fields, "time_ms", (long)(rr_local_modem_corrected_time_us() / 1000));
   dict_add_int(fields, "time_offset_ms", rr_local_modem_time_offset_ms());
   if (d->line[0] == '{') {
      dict *raw = json2dict(d->line);
      if (raw) {
         const char *keys[] = {"audio_hz",
                               "dt",
                               "sync_score",
                               "snr",
                               "center_hz",
                               "tuned_center_hz",
                               "afc_hz",
                               "timing_adjust_samples",
                               "frequency_offset_hz",
                               "tones",
                               "bandwidth_hz",
                               "serial",
                               "repaired",
                               "carrier_hz",
                               "fsk_shift_hz",
                               "matched_symbols",
                               "total_symbols",
                               "match_quality"};
         for (unsigned i = 0; i < G_N_ELEMENTS(keys); i++) {
            val_type_t type = dict_get_type(raw, keys[i]);
            if (type == VAL_STR) {
               const char *value = dict_get(raw, keys[i], NULL);
               if (value && *value) {
                  dict_add(fields, keys[i], value);
               }
            } else if (type != VAL_END && type != VAL_NULL) {
               dict_add_double(fields, keys[i], dict_get_double(raw, keys[i], 0));
            }
         }
         if (dict_get_type(raw, "locked") == VAL_BOOL) {
            dict_add_bool(fields, "locked", dict_get_bool(raw, "locked", false));
         }
         if (dict_get_type(raw, "complete") == VAL_BOOL) {
            dict_add_bool(fields, "complete", dict_get_bool(raw, "complete", false));
         }
         if (dict_get_type(raw, "matched_beacon") == VAL_BOOL) {
            dict_add_bool(fields, "matched_beacon", dict_get_bool(raw, "matched_beacon", false));
         }
         if (!strcmp(d->engine, "pi4")) {
            const char *call = dict_get(raw, "call", NULL);
            if (call && *call) {
               dict_add(fields, "call", call);
            }
         }
         if (!strcmp(d->engine, "navtex")) {
            const char *station = dict_get(raw, "station", NULL);
            const char *subject = dict_get(raw, "subject", NULL);
            if (station && *station) {
               dict_add(fields, "station", station);
            }
            if (subject && *subject) {
               dict_add(fields, "subject", subject);
            }
         }
         dict_free(raw);
      }
   }
   char *json = dict2json(fields);
   if (json) {
      event_emit("modem.decode", NULL, json);
   }
   free(json);
   dict_free(fields);
   g_free(plain);
}
/* Both locally spawned workers and subscribed remote workers publish this
 * event. Callsign/script watches must use the same core-owned path. */
static void decoded_watch_received(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length != sizeof(rr_local_modem_decode_t)) {
      return;
   }
   const rr_local_modem_decode_t *item = message->payload;
   if (rr_modem_has_cap(item->engine, RR_MODEM_CAP_RASTER)) {
      return;
   }
   /* Time markers are diagnostic receiver events, not amateur decodes.
    * Preserve the worker's explicit unverified/clock-ineligible flags. */
   if (!strcmp(item->engine, "time") && item->line[0] == '{') {
      dict *decoded = json2dict(item->line);
      if (decoded) {
         const char *type = dict_get(decoded, "type", "");
         if (!strcmp(type, "time.marker") || !strcmp(type, "time.minute_marker") || !strcmp(type, "time.decode") || !strcmp(type, "time.frame_rejected")) {
            event_emit(type, NULL, item->line);
         }
         dict_free(decoded);
      }
      return;
   }
   publish_decode_event(item);
   /* Do not mistake pager/alert/tone payloads for amateur callsign spots. */
   if (strcmp(item->engine, "multimon") && strcmp(item->engine, "navtex")) {
      notify_decode_callsigns(item);
   }
}

/* Preserve each complete worker line as a discrete event. The JSON line is carried verbatim so the presentation layer can interpret mode-specific data. */
static void decode_bytes(decoder_t *d, unsigned slot, const char *bytes, size_t n) {
   for (size_t j = 0; j < n; j++) {
      unsigned char ch = (unsigned char)bytes[j];

      if (ch == '\r') {
         continue;
      }

      if (ch == '\n') {
         if (d->line_len) {
            d->line[d->line_len] = 0;
            rr_local_modem_decode_t item = {.slot = slot};
            g_strlcpy(item.source, d->source, sizeof(item.source));
            g_strlcpy(item.engine, d->engine, sizeof(item.engine));
            g_strlcpy(item.mode, d->option, sizeof(item.mode));
            decoder_capture_origin(&item);
            g_strlcpy(item.line, d->line, sizeof(item.line));
            rr_event_message_t msg = {.name = RR_LOCAL_MODEM_DECODE, .payload = &item, .length = sizeof(item)};
            event_emit_message(&msg);
            d->line_len = 0;
         }
      } else if (ch >= 32 || ch == '\t') {
         if (d->line_len + 1 < sizeof(d->line)) {
            d->line[d->line_len++] = (char)ch;
         }
      }
   }
}

/* Native KISS data frames also produce text-mode APRS decode
 * events for the existing map/watchlist. Binary MODEM output is emitted
 * unchanged below; these conversions do not feed RF transmit paths. */
typedef struct {
   decoder_t *decoder;
   unsigned slot;
} aprs_kiss_context_t;
static void local_aprs_kiss_frame(void *user, uint8_t command, const uint8_t *frame, size_t len) {
   if (command != 0) {
      return;
   }
   aprs_kiss_context_t *context = user;
   decoder_t *d = context->decoder;
   char line[RR_LOCAL_MODEM_TEXT];
   if (!rr_aprs_ax25_ui_text(frame, len, line, sizeof(line))) {
      return;
   }
   rr_local_modem_decode_t item = {.slot = context->slot};
   g_strlcpy(item.source, d->source, sizeof(item.source));
   g_strlcpy(item.engine, "aprs", sizeof(item.engine));
   g_strlcpy(item.mode, d->option, sizeof(item.mode));
   decoder_capture_origin(&item);
   g_strlcpy(item.line, line, sizeof(item.line));
   rr_event_message_t event = {.name = RR_LOCAL_MODEM_DECODE, .payload = &item, .length = sizeof(item)};
   event_emit_message(&event);
   append_text(d, line, strlen(line));
   append_text(d, "\n", 1);
}
/* Worker stdin is SOCK_SEQPACKET. DATAHEX stays below the worker's
 * 512-byte command buffer and preserves typed control characters. */
static bool modem_stream_send(decoder_t *d, const char *cmd, size_t bytes) {
   if (d->worker.serial_fd < 0) {
      return false;
   }
   return modem_send_nowait(d->worker.serial_fd, cmd, bytes) == (ssize_t)bytes;
}
static bool modem_stream_flush(decoder_t *d) {
   if (!d->stream_len) {
      return true;
   }
   size_t n = MIN(d->stream_len, 200u);
   char cmd[410];
   static const char hex[] = "0123456789ABCDEF";
   memcpy(cmd, "DATAHEX ", 8);
   for (size_t i = 0; i < n; i++) {
      unsigned char c = (unsigned char)d->stream_queue[i];
      cmd[8 + 2 * i] = hex[c >> 4];
      cmd[9 + 2 * i] = hex[c & 15];
   }
   cmd[8 + 2 * n] = '\n';
   if (!modem_stream_send(d, cmd, 9 + 2 * n)) {
      return false;
   }
   memmove(d->stream_queue, d->stream_queue + n, d->stream_len - n);
   d->stream_len -= n;
   return true;
}

/* Opaque packet event: no assumptions about AX.25, APRS or callsigns.
 * Only a local event subscriber sees the raw bytes; never cluster chat. */
typedef struct {unsigned slot;} packet_rx_ctx_t;
static void local_packet_rx(void *user,uint8_t port,const uint8_t *bytes,size_t n) {
   packet_rx_ctx_t *ctx=user;
   if (!ctx || !bytes || !n || n>RR_MODEM_LINK_MAX_PACKET) return;
   rr_local_modem_packet_rx_t packet={.slot=ctx->slot,.port=port,.length=(unsigned)n};
   memcpy(packet.bytes,bytes,n);
   event_emit_message(&(rr_event_message_t){.name=RR_LOCAL_MODEM_PACKET_RX,
      .payload=&packet,.length=offsetof(rr_local_modem_packet_rx_t,bytes)+n});
   /* The ttyMODEM application port receives only complete validated KISS
    * DATA frames, never malformed input or modem-management commands. */
   uint8_t wire[2*RR_KISS_GENERIC_MAX_FRAME+3];
   size_t wire_len=rr_kiss_encode((uint8_t)(port<<4),bytes,n,wire,sizeof(wire));
   for (size_t pos=0;pos<wire_len;) {
      size_t chunk=MIN(wire_len-pos,256u);
      rr_local_modem_stream_rx_t rx={.slot=ctx->slot,.length=(unsigned)chunk};
      memcpy(rx.bytes,wire+pos,chunk);
      event_emit_message(&(rr_event_message_t){.name=RR_LOCAL_MODEM_STREAM_RX,
         .payload=&rx,.length=sizeof(rx)});
      rr_sercom_serial_bytes_t output={.modem=ctx->slot,.length=(unsigned)chunk};
      memcpy(output.bytes,wire+pos,chunk);
      event_emit_message(&(rr_event_message_t){.name=RR_SERCOM_SERIAL_MODEM_OUTPUT,
         .payload=&output,.length=sizeof(output)});
      pos+=chunk;
   }
}
static void publish_snapshot(void);
static guint64 modem_reported_drops[RR_LOCAL_MODEM_MAX];
static gboolean poll_decoders(gpointer unused) {
   (void)unused;
   gint64 tick_started = g_get_monotonic_time(), max_slot_us = 0;
   unsigned max_slot = 0, active_slots = 0;
   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      decoder_t *d = &decoders[i];

      if (!d->active) {
         continue;
      }
      active_slots++;
      gint64 slot_started = g_get_monotonic_time();
      bool ended = false;
      char bytes[256];

      for (unsigned k = 0; k < 8; k++) {
         ssize_t n = modem_recv_nowait(d->worker.serial_fd, bytes, sizeof(bytes));

         if (n > 0) {
            const bool packet_mode=rr_modem_has_cap(d->engine,RR_MODEM_CAP_PACKET);
            const bool binary_kiss=packet_mode ||
               (!strcmp(d->engine,"aprs") && g_str_has_suffix(d->option,"-kiss"));
            g_mutex_lock(&decoder_lock);
            if (!binary_kiss) {
               append_text(d, bytes, (size_t)n);
            }
            d->received += (unsigned)n;
            g_mutex_unlock(&decoder_lock);
            if (!binary_kiss) {
               decode_bytes(d, i + 1, bytes, (size_t)n);
            } else if (packet_mode) {
               packet_rx_ctx_t ctx={.slot=i+1};
               rr_modem_link_parser_feed(&d->packet_kiss,(const uint8_t *)bytes,
                  (size_t)n,local_packet_rx,&ctx);
            } else {
               aprs_kiss_context_t context = {.decoder = d, .slot = i + 1};
               rr_aprs_kiss_feed(&d->kiss, (const uint8_t *)bytes, (size_t)n, local_aprs_kiss_frame, &context);
            }
            if (!strcmp(d->engine, "psk") || (binary_kiss && !packet_mode)) {
               rr_local_modem_stream_rx_t rx = {.slot = i + 1, .length = (unsigned)n};
               memcpy(rx.bytes, bytes, (size_t)n);
               rr_event_message_t msg = {.name = RR_LOCAL_MODEM_STREAM_RX, .payload = &rx, .length = sizeof(rx)};
               event_emit_message(&msg);
               rr_sercom_serial_bytes_t packet = {.modem = i + 1, .length = (unsigned)n};
               memcpy(packet.bytes, bytes, (size_t)n);
               event_emit_message(&(rr_event_message_t){.name = RR_SERCOM_SERIAL_MODEM_OUTPUT, .payload = &packet, .length = sizeof(packet)});
            }
         } else if (n == 0) {
            ended = true;
            break;
         } else if (errno == EINTR) {
            continue;
         } else {
            if (errno != EAGAIN
#if EWOULDBLOCK != EAGAIN
                && errno != EWOULDBLOCK
#endif
            ) {
               ended = true;
            }
            break;
         }
      }

      if (ended) {
         Log(LOG_WARN, "modem.worker",
             "Decoder worker exited slot=%u engine=%s received_bytes=%u"
             " dropped_pcm=%" G_GUINT64_FORMAT " tx_enabled=%s",
             i + 1, d->engine, d->received, (guint64)d->drops, d->tx_enabled ? "yes" : "no");
         g_snprintf(last_status, sizeof(last_status), "Decoder %u exited", i + 1);
         stop_one(i);
         /* The worker and its FDs are gone. Never process TX/control state
          * against a stopped decoder in this poll tick. The saved RX-only
          * configuration stays intact for the restore timer. */
         publish_snapshot();
         event_emit("client.audio.route.changed",NULL,NULL);
         continue;
      }

      /* TX completion is a control message on fd3, never decoded text on stdout; no text/data race or accidental fabricated decode record. */
      if (d->worker.control_fd >= 0) {
         for (unsigned k = 0; k < 8; k++) {
            char status[RR_MODEM_LINK_STATUS_MAX+1];
            ssize_t n = modem_recv_nowait(d->worker.control_fd, status, sizeof(status));

            if (n <= 0) break;

            if (n>=5 && !memcmp(status,"LINK ",5) &&
                rr_modem_link_status_feed(&d->link,status,(size_t)n)) {
               rr_local_modem_link_status_event_t update={.slot=i+1,.status=d->link};
               g_strlcpy(update.engine,d->engine,sizeof(update.engine));
               event_emit_message(&(rr_event_message_t){.name=RR_LOCAL_MODEM_LINK_STATUS,
                  .payload=&update,.length=sizeof(update)});
            }
            if (((n==7 && !memcmp(status,"TX_DONE",7)) ||
                 (n==12 && !memcmp(status,"LINK TX_DONE",12))) &&
                d->ptt_owned && d->tx_running && (!d->stream_active || d->stream_ending)) {
               d->release_at_us = g_get_monotonic_time() + 750000;
            }
         }
      }
      /* Modem-owned keying: generate TX PCM only after the server reports PTT asserted. Never continue a waveform after its route is removed. */
      gint64 now_us = g_get_monotonic_time();
      bool allowed = d->tx_enabled && modem_tx_wired(d) && d->ptt_target[0] && audio_modem_tx_allowed(d->ptt_target);

      if (d->ptt_owned && (!d->tx_enabled || !d->ptt_target[0] || !modem_tx_wired(d) || (d->tx_running && !allowed))) {
         modem_cancel_waveform(d);
         modem_release_ptt(i);
      } else if (d->ptt_owned && d->stream_active && allowed) {
         if (!d->stream_worker_started) {
            static const char cmd[] = "START\n";
            if (!modem_stream_send(d, cmd, sizeof(cmd) - 1)) {
               modem_cancel_waveform(d);
               modem_release_ptt(i);
            } else {
               d->stream_worker_started = true;
               d->tx_running = true;
               d->tx_started_us = now_us;
               modem_refresh_tx_active();
               d->ptt_deadline_us = now_us + 180000000; /* finite continuous TX */
            }
         } else if (!modem_stream_flush(d)) {
            modem_cancel_waveform(d);
            modem_release_ptt(i);
         } else if (d->stream_ending && !d->stream_len) {
            static const char cmd[] = "END\n";
            if (!modem_stream_send(d, cmd, sizeof(cmd) - 1)) {
               modem_cancel_waveform(d);
               modem_release_ptt(i);
            } else {
               d->stream_active = false;
            }
         }
      } else if (d->ptt_owned && d->pending_text[0] && allowed) {
         gchar *command = g_strdup_printf("TX %s\n", d->pending_text);
         ssize_t nw = modem_send_nowait(d->worker.serial_fd, command, strlen(command));

         if (nw == (ssize_t)strlen(command)) {
            d->tx_running = true;
            modem_refresh_tx_active();
            d->pending_text[0] = 0;
            d->ptt_deadline_us = now_us + 180000000; /* finite TX, server TOT remains authoritative */
         } else {
            modem_cancel_waveform(d);
            modem_release_ptt(i);
         }
         g_free(command);
      } else if (d->ptt_owned && ((d->release_at_us && now_us >= d->release_at_us) || (d->ptt_deadline_us && now_us >= d->ptt_deadline_us))) {
         modem_cancel_waveform(d);
         modem_release_ptt(i);
      }
      d->tx_was_allowed = allowed;

      /* Drain the worker TX socket even when disarmed to avoid backpressure carrying old PCM into a future PTT session. 16 kHz mono S16LE. */
      if (d->worker.tx_pcm_fd >= 0) {
         for (unsigned k = 0; k < 16; k++) {
            int16_t samples[1024];
            ssize_t n = modem_recv_nowait(d->worker.tx_pcm_fd, samples, sizeof(samples));

            if (n <= 0) {
               break;
            }
            char target[64], ptt[64];
            gboolean enabled;
            g_mutex_lock(&decoder_lock);
            enabled = d->active && d->tx_enabled;
            g_strlcpy(target, d->tx_target, sizeof(target));
            g_strlcpy(ptt, d->ptt_target, sizeof(ptt));
            g_mutex_unlock(&decoder_lock);

            /* Samples from an upstream packet/TNC worker must never bypass
             * the same verified PTT/media gate as PSK and Olivia. Discard
             * stale FD5 samples while unkeyed, disconnected or disarmed. */
            bool live=d->ptt_owned && d->tx_running;
            bool radio_ok=live && enabled && *ptt &&
                          audio_modem_tx_allowed(ptt);
            rr_modem_link_authority_t auth=modem_tx_authority(d,radio_ok,radio_ok);
            if (live && n % (ssize_t)sizeof(int16_t)==0 &&
                rr_modem_link_pcm_tx_ok(&auth)) {
               const size_t frames = (size_t)n / sizeof(int16_t);
               const bool sent = audio_modem_tx_pcm(i + 1, ptt, samples, frames);
               g_mutex_lock(&decoder_lock);
               if (sent)
                  d->pcm_tx_frames += frames;
               else
                  d->pcm_tx_dropped += frames;
               g_mutex_unlock(&decoder_lock);
            }
         }
      }
      gint64 slot_us = g_get_monotonic_time() - slot_started;
      if (slot_us > max_slot_us) {
         max_slot_us = slot_us;
         max_slot = i + 1;
      }
   }
   gint64 total_us = g_get_monotonic_time() - tick_started;
   /* Report loss only on change and at most once per ten seconds/slot;
    * no per-packet logging on the realtime PCM ingress path. */
   static gint64 last_drop_report[RR_LOCAL_MODEM_MAX];
   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      decoder_t *d = &decoders[i];
      if (!d->active) {
         modem_reported_drops[i] = 0;
         last_drop_report[i] = 0;
         continue;
      }
      g_mutex_lock(&decoder_lock);
      guint64 drops = d->drops;
      g_mutex_unlock(&decoder_lock);
      if (drops < modem_reported_drops[i]) {
         modem_reported_drops[i] = 0;
      }
      if (drops > modem_reported_drops[i] && tick_started - last_drop_report[i] >= 10000000) {
         Log(LOG_WARN, "modem.worker", "Decoder PCM drops slot=%u engine=%s total=%" G_GUINT64_FORMAT " delta=%" G_GUINT64_FORMAT, i + 1, d->engine, drops,
             drops - modem_reported_drops[i]);
         modem_reported_drops[i] = drops;
         last_drop_report[i] = tick_started;
      }
   }
   static gint64 last_warning;
   if (total_us > 20000 && tick_started - last_warning > 5000000) {
      last_warning = tick_started;
      Log(LOG_WARN, "modem.scheduler", "Slow modem poll total_us=%" G_GINT64_FORMAT " active=%u slowest_slot=%u slowest_us=%" G_GINT64_FORMAT, total_us,
          active_slots, max_slot, max_slot_us);
   }
   return G_SOURCE_CONTINUE;
}

size_t rr_local_modem_routes(rr_local_modem_route_t *routes, size_t capacity) {
   if (!routes || !capacity) {
      return 0;
   }
   size_t count = 0;
   g_mutex_lock(&decoder_lock);

   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX && count < capacity; i++) {
      const decoder_t *d = &decoders[i];

      if (!d->active) {
         continue;
      }
      routes[count].slot = i + 1;
      routes[count].input_rate_hz = d->input_rate_hz;
      routes[count].tx_enabled = d->tx_enabled;
      routes[count].tx_running = d->ptt_owned && d->tx_running;
      routes[count].pcm_rx_frames = d->pcm_frames_delivered;
      routes[count].pcm_rx_dropped = d->pcm_rx_dropped;
      routes[count].pcm_tx_frames = d->pcm_tx_frames;
      routes[count].pcm_tx_dropped = d->pcm_tx_dropped;
      routes[count].pcm_last_rx_us = d->pcm_last_rx_us;
      g_strlcpy(routes[count].source, d->source, sizeof(routes[count].source));
      g_strlcpy(routes[count].engine, d->engine, sizeof(routes[count].engine));
      g_strlcpy(routes[count].tx_target, d->tx_target, sizeof(routes[count].tx_target));
      g_strlcpy(routes[count].ptt_target, d->ptt_target, sizeof(routes[count].ptt_target));
      count++;
   }

   g_mutex_unlock(&decoder_lock);

   return count;
}

/* Count complete PCM frames accepted at the nonblocking worker boundary.
 * Deliberately gated input never reaches this function and is not a drop.
 * Socket/pipe acceptance does not imply that the decoder consumed a frame. */
static void modem_pcm_deliver(decoder_t *d, unsigned slot,
                              const int16_t *pcm, size_t frames) {
   const size_t bytes = frames * sizeof(*pcm);
   const ssize_t written = modem_worker_write_nowait(d, d->worker.rx_pcm_fd, pcm, bytes);
   const size_t accepted = written > 0 ? MIN(frames, (size_t)written / sizeof(*pcm)) : 0;
   d->pcm_frames_delivered += accepted;
   d->pcm_rx_dropped += frames - accepted;
   if (written != (ssize_t)bytes) d->drops++;
   if (accepted) {
      char id[64];
      g_snprintf(id, sizeof(id), "modem%u.rx", slot);
      rr_audio_graph_pcm_account(id, FALSE, accepted);
   }
}

/* The modem worker contract is mono S16. Convert at its input boundary
 * only when its PCM clock differs from the received stream clock. Reuse the
 * shared bandlimited FIR kernel; per-modem history maintains continuity. */
void rr_local_modem_feed_rate(const char *source, const int16_t *pcm, size_t frames, unsigned rate_hz) {
   if (audio_source_graph_muted(source)) return;
   if (!source || !pcm || !frames || frames > 2048 || !g_mutex_trylock(&decoder_lock)) {
      return;
   }
   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      decoder_t *d = &decoders[i];
      if (!d->active || d->worker.rx_pcm_fd < 0 || strcmp(d->source, source))
         continue;
      d->pcm_last_rx_us = g_get_monotonic_time();
      if (d->input_rate_hz == rate_hz) {
         modem_pcm_deliver(d, i + 1, pcm, frames);
         continue;
      }
      /* Capture adaptation is owned by the modem, regardless of whether
       * its upstream PCM is an SDR, a switch outlet or another producer.
       * Native-rate-only engines must not be downsampled. */
      if (!rr_modem_pcm_rate_compatible(d->engine, rate_hz))
         continue;
      /* Avoid accidentally advertising unsupported native-rate conversion.
       * Other rate-domain connections require explicit negotiation. */
      if (d->input_rate_hz != 16000 || (rate_hz != 44100 && rate_hz != 48000)) {
         d->drops++;
         continue;
      }
      if (!d->rx_resampler || d->rx_resampler_source_rate != rate_hz) {
         rr_pcm_resampler_free(d->rx_resampler);
         d->rx_resampler = rr_pcm_resampler_new(rate_hz, 16000);
         d->rx_resampler_source_rate = d->rx_resampler ? rate_hz : 0;
      }
      if (!d->rx_resampler) {
         d->drops++;
         continue;
      }
      /* The shared converter accepts stereo S16; duplicate the mono tap
       * and take the left converted lane. No channel mixing is introduced. */
      int16_t input[2048 * 2], output[2048 * 2];
      for (size_t k = 0; k < frames; k++)
         input[2 * k] = input[2 * k + 1] = pcm[k];
      size_t converted = 0;
      if (!rr_pcm_resampler_process(d->rx_resampler, input, frames, output, 2048, &converted)) {
         d->drops++;
         continue;
      }
      int16_t mono[2048];
      for (size_t k = 0; k < converted; k++)
         mono[k] = output[2 * k];
      if (converted)
         modem_pcm_deliver(d, i + 1, mono, converted);
   }
   g_mutex_unlock(&decoder_lock);
}
void rr_local_modem_feed(const char *source, const int16_t *pcm, size_t frames) {
   rr_local_modem_feed_rate(source, pcm, frames, 16000);
}
bool rr_local_modem_source_wants(const char *source) {
   if (!source || !*source) {
      return false;
   }
   bool wanted = false;
   g_mutex_lock(&decoder_lock);
   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      if (decoders[i].active && !strcmp(decoders[i].source, source)) {
         wanted = true;
         break;
      }
   }
   g_mutex_unlock(&decoder_lock);
   return wanted;
}

static bool source_present(const char *source) {
   if (audio_local_sdr_source_id(source)) {
      return true; /* A persistent RX tap can be armed before the SDR connects. */
   }
   /* The recorder's playback inputs exist even when no file is playing.
    * Modems can be armed before playback begins, or while the RX speaker
    * output is muted, and will receive pre-fader 16 kHz PCM. */
   if (!strcmp(source, "local.playback") || !strcmp(source, "local.playback.L") || !strcmp(source, "local.playback.R")) {
      return true;
   }
   if (audio_modem_capture_source_rate(source)) {
      return true;
   }
   if (audio_oscillator_source_present(source) || audio_soundboard_source_present(source)) {
      return true;
   }
   char local_slices[8][64] = {0};
   size_t local_count = rrclient_sdr_local_slices(local_slices, G_N_ELEMENTS(local_slices));
   for (size_t i = 0; i < MIN(local_count, G_N_ELEMENTS(local_slices)); i++) {
      if (!strcmp(source, local_slices[i])) {
         return true;
      }
   }
   struct rrclient_rx_stream streams[RR_LOCAL_MODEM_STREAMS] = {0};
   size_t n = audio_rx_streams(streams, G_N_ELEMENTS(streams));

   for (size_t i = 0; i < n && i < G_N_ELEMENTS(streams); i++) {
      if (!strcmp(streams[i].id, source)) {
         return true;
      }
   }

   return false;
}

/* The launcher accepts a command string. Demod names MUST remain an exact
 * allowlist, never arbitrary user or network-supplied arguments. */
static bool multimon_mode_supported(const char *mode) {
   static const char *const modes[] = {"PAGERS", "PACKET", "DTMF",     "EAS",     "POCSAG", "POCSAG512", "POCSAG1200", "POCSAG2400", "FLEX",       "FLEX_NEXT", "GSC",
                                       "UFSK1200", "CLIPFSK", "FMSFSK", "AFSK1200",  "AFSK2400",   "AFSK2400_2", "AFSK2400_3", "HAPN4800",  "ZVEI1",
                                       "ZVEI2",    "ZVEI3",   "DZVEI",  "PZVEI",     "EEA",        "EIA",        "CCIR",       "MORSE_CW",  "TONES"};
   if (!mode) {
      return false;
   }
   for (size_t i = 0; i < G_N_ELEMENTS(modes); i++) {
      if (!strcmp(mode, modes[i])) {
         return true;
      }
   }
   return false;
}

/* Individual Baudot presets are the whole command vocabulary: never
 * interpolate an untrusted mode string into a worker command. */
static bool rtty_mode_supported(const char *mode) {
   static const char *const modes[] = {"45", "45R", "45-425", "45-425R", "45-850", "45-850R", "50",  "50R",  "50-425",  "50-425R",  "50-850",  "50-850R",
                                       "75", "75R", "75-425", "75-425R", "75-850", "75-850R", "100", "100R", "100-425", "100-425R", "100-850", "100-850R", "110", "110R", "110-425", "110-425R", "110-850", "110-850R",
                                        "150", "150R", "150-425", "150-425R", "150-850", "150-850R"};
   if (!mode) {
      return false;
   }
   char manual[24];
   const size_t len = strlen(mode);
   /* A is an optional RX-only acquisition suffix, not a separate modem.
    * Strip exactly one trailing A and validate the remaining fixed preset. */
   if (len && mode[len - 1] == 'A') {
      if (len <= 1 || len >= sizeof(manual)) {
         return false;
      }
      memcpy(manual, mode, len - 1);
      manual[len - 1] = 0;
      mode = manual;
   }
   for (size_t i = 0; i < G_N_ELEMENTS(modes); i++) {
      if (!strcmp(mode, modes[i])) {
         return true;
      }
   }
   return false;
}

static void modem_save_slot(unsigned slot);
static void modem_forget_slot(unsigned slot);
static bool start_one(const rr_local_modem_request_t *req) {
   if (!memchr(req->source, 0, sizeof(req->source)) || !memchr(req->engine, 0, sizeof(req->engine)) || !memchr(req->option, 0, sizeof(req->option)) ||
       (req->source[0] && !source_present(req->source))) {
      g_strlcpy(last_status, "Invalid or unavailable PCM source", sizeof(last_status));

      return false;
   }
   const char *engine = req->engine;

   if (!rr_local_modem_engine_cap(engine, RR_MODEM_CAP_RX)) {
      g_strlcpy(last_status, "Unknown decoder engine", sizeof(last_status));

      return false;
   }
   unsigned index = RR_LOCAL_MODEM_MAX;

   if (req->slot > 0 && req->slot <= RR_LOCAL_MODEM_MAX) {
      index = req->slot - 1;
   } else if (req->slot == 0) {
      for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
         if (!decoders[i].active) {
            index = i;
            break;
         }
      }
   }

   if (index == RR_LOCAL_MODEM_MAX) {
      g_strlcpy(last_status, "All eight decoder slots are in use", sizeof(last_status));

      return false;
   }
   const char *exe = worker_path(engine);

   if (!exe) {
      if (!strcmp(engine, "sstv")) {
         g_strlcpy(last_status, "SSTV decoder unavailable: build WITH_SSTV=yes using a local sstv-ref checkout (not bundled by default)", sizeof(last_status));
      } else {
         g_snprintf(last_status, sizeof(last_status), "%s decoder unavailable: build/install its modem worker", engine);
      }
      Log(LOG_WARN, "modem", "%s", last_status);
      return false;
   }
   char command[512];
   if (!strcmp(engine, "psk")) {
      static const char *const modes[] = {"BPSK31", "QPSK31", "BPSK63", "BPSK125", "QPSK63", "QPSK125"};
      bool recognized = false;

      for (unsigned i = 0; i < G_N_ELEMENTS(modes); i++) {
         if (!strcmp(req->option, modes[i])) {
            recognized = true;
         }
      }

      if (!recognized || req->value < 100 || req->value > 3500) {
         g_strlcpy(last_status, "Invalid PSK mode or center frequency", sizeof(last_status));

         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u", exe, req->option, req->value);
   } else if (!strcmp(engine, "olivia")) {
      unsigned tones = (unsigned)g_ascii_strtoull(req->option, NULL, 10);

      if ((tones != 4 && tones != 8 && tones != 16 && tones != 32 && tones != 64) ||
          (req->value != 125 && req->value != 250 && req->value != 500 && req->value != 1000 && req->value != 2000)) {
         g_strlcpy(last_status, "Invalid Olivia tones or bandwidth", sizeof(last_status));

         return false;
      }
      g_snprintf(command, sizeof(command), "%s %u %u", exe, tones, req->value);
   } else if (!strcmp(engine, "contestia")) {
      const char *mode = req->option[0] ? req->option : "8";
      unsigned tones = (unsigned)g_ascii_strtoull(mode, NULL, 10);
      unsigned bandwidth = req->value ? req->value : 250;
      if (strspn(mode, "0123456789") != strlen(mode) || (tones != 4 && tones != 8 && tones != 16 && tones != 32 && tones != 64) ||
          (bandwidth != 125 && bandwidth != 250 && bandwidth != 500 && bandwidth != 1000 && bandwidth != 2000)) {
         g_strlcpy(last_status, "Contestia: tones 4/8/16/32/64, bandwidth 125/250/500/1000/2000", sizeof(last_status));
         return false;
      }
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      g_snprintf(command, sizeof(command), "%s %u %u %u", exe, tones, bandwidth, rate);
   } else if (!strcmp(engine, "aprs")) {
      const bool kiss = g_str_has_suffix(req->option, "-kiss");
      char baud[16];
      g_strlcpy(baud, req->option[0] ? req->option : "1200", sizeof(baud));
      if (kiss) {
         baud[strlen(baud) - strlen("-kiss")] = 0;
      }
      if (strcmp(baud, "300") && strcmp(baud, "1200") && strcmp(baud, "9600")) {
         g_strlcpy(last_status, "APRS baud must be 300, 1200 or 9600", sizeof(last_status));
         return false;
      }
      if (!strcmp(baud, "9600")) {
         g_strlcpy(last_status, "9600-baud APRS requires a real 48 kHz modem RX source; current FD4 is 16 kHz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s%s", exe, baud, kiss ? " kiss" : "");
   } else if (!strcmp(engine, "time")) {
      /* The worker expects sample rate and station pip frequency on argv.
       * Without these arguments WWVH erroneously decoded as 1000-Hz WWV
       * and native-rate 44.1/48-kHz sources were treated as 16 kHz. */
      const char *station = req->option[0] ? req->option : "WWV";
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if ((strcmp(station, "WWV") && strcmp(station, "WWVH")) || (rate != 16000 && rate != 44100 && rate != 48000)) {
         g_strlcpy(last_status, "Radio time decoder requires WWV or WWVH and 16/44.1/48 kHz PCM", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %u %u", exe, rate, !strcmp(station, "WWVH") ? 1200u : 1000u);
   } else if (!strcmp(engine, "multimon")) {
      const char *mode = req->option[0] ? req->option : "DTMF";
      if (!multimon_mode_supported(mode)) {
         g_strlcpy(last_status, "Unsupported multimon-ng demodulator", sizeof(last_status));
         return false;
      }
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      g_snprintf(command, sizeof(command), "%s %s %u", exe, mode, rate);
   } else if (!strcmp(engine, "navtex") || !strcmp(engine, "amtor")) {
      const bool amtor = !strcmp(engine, "amtor");
      const char *mode = req->option[0] ? req->option : amtor ? "AMTOR-B" : "SITOR-B";
      unsigned mark = req->value ? req->value : 1615;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if ((amtor ? (strcmp(mode, "AMTOR-B") && strcmp(mode, "AMTOR-BR")) : (strcmp(mode, "SITOR-B") && strcmp(mode, "SITOR-BR"))) || mark < 300 ||
          mark > 5000 || mark + 170 >= rate / 2 - 200) {
         g_strlcpy(last_status, "NAVTEX/AMTOR-B FEC: choose normal/reverse and 300..5000 Hz mark", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, mark, rate);
   } else if (!strcmp(engine, "rtty")) {
      const char *mode = req->option[0] ? req->option : "45";
      unsigned mark = req->value ? req->value : 2125;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!rtty_mode_supported(mode) || mark < 300 || mark > 5000 || mark + 850 >= rate / 2 - 200) {
         g_strlcpy(last_status, "RTTY: choose 45/50/75/100/110/150, optional -425/-850 and R; mark 300..5000 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, mark, rate);
   } else if (!strcmp(engine, "mfsk")) {
      const char *mode = req->option[0] ? req->option : "MFSK16";
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      unsigned min_center = !strncmp(mode, "MFSK16", 6) ? 350u : !strncmp(mode, "MFSK32", 6) ? 450u : 700u;
      if ((strcmp(mode, "MFSK16") && strcmp(mode, "MFSK16R") && strcmp(mode, "MFSK32") && strcmp(mode, "MFSK32R") && strcmp(mode, "MFSK64") &&
           strcmp(mode, "MFSK64R")) ||
          center < min_center || center > 5000 || center + 700 >= rate / 2) {
         g_strlcpy(last_status, "MFSK16 center >=350 Hz, MFSK32 >=450, MFSK64 >=700 (max 5000 Hz)", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, center, rate);
   } else if (!strcmp(engine, "pi4")) {
      const char *call = req->option[0] ? req->option : "OZ7IGY";
      size_t len = strlen(call);
      bool valid = len >= 1 && len <= 8;
      for (size_t i = 0; i < len && valid; i++) {
         if (!((call[i] >= 'A' && call[i] <= 'Z') || (call[i] >= '0' && call[i] <= '9') || call[i] == '/')) {
            valid = false;
         }
      }
      unsigned carrier = req->value ? req->value : 800;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!valid || carrier < 400 || carrier > 2500 || carrier + 600 >= rate / 2) {
         g_strlcpy(last_status,
                   "PI4 expects known 1..8-character uppercase beacon call "
                   "and 400..2500 Hz nominal carrier",
                   sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, call, carrier, rate);
   } else if (!strcmp(engine, "acars")) {
       unsigned rate = audio_modem_capture_source_rate(req->source);
       if (rate != 48000 || (req->option[0] && strcmp(req->option, "auto"))) {
          g_strlcpy(last_status,
             "ACARS requires real 48 kHz PCM and an installed acarsdec with libsndfile support",
             sizeof(last_status));
          return false;
       }
       g_snprintf(command, sizeof(command), "%s 48000", exe);
    } else if (!strcmp(engine, "rsid")) {
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (center < 300 || center > 3700 || center >= rate / 2 - 300) {
         g_strlcpy(last_status, "RSID center requires 300..3700 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %u %u", exe, center, rate);
   } else if (!strcmp(engine, "ifkp") || !strcmp(engine, "fsq")) {
      const bool fsq = !strcmp(engine, "fsq");
      const char *mode = req->option[0] ? req->option : (fsq ? "FSQ3" : "IFKP1");
      static const char *const ifkp_modes[] = {"IFKP05", "IFKP1", "IFKP2"};
      static const char *const fsq_modes[] = {"FSQ15", "FSQ2", "FSQ3", "FSQ45", "FSQ6"};
      bool valid = false;
      if (fsq) {
         for (unsigned i = 0; i < G_N_ELEMENTS(fsq_modes); i++) {
            if (!strcmp(mode, fsq_modes[i])) {
               valid = true;
            }
         }
      } else {
         for (unsigned i = 0; i < G_N_ELEMENTS(ifkp_modes); i++) {
            if (!strcmp(mode, ifkp_modes[i])) {
               valid = true;
            }
         }
      }
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!valid || center < 400 || center > 3700 || center >= rate / 2 - 400) {
         g_strlcpy(last_status, fsq ? "FSQ15/2/3/45/6 center 400..3700 Hz" : "IFKP05/1/2 center 400..3700 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, center, rate);
   } else if (!strcmp(engine, "throb")) {
      const char *mode = req->option[0] ? req->option : "THROB2";
      static const char *const modes[] = {"THROB1",  "THROB1R",  "THROB2",  "THROB2R",  "THROB4",  "THROB4R",
                                          "THROBX1", "THROBX1R", "THROBX2", "THROBX2R", "THROBX4", "THROBX4R"};
      bool allowed = false;
      for (unsigned i = 0; i < G_N_ELEMENTS(modes); i++) {
         if (!strcmp(mode, modes[i])) {
            allowed = true;
         }
      }
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!allowed || center < 350 || center > 5000 || center + 200 >= rate / 2) {
         g_strlcpy(last_status, "Throb/ThrobX1/2/4 [R] requires center 350..5000 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, center, rate);
   } else if (!strcmp(engine, "cw")) {
      const char *mode = req->option[0] ? req->option : "20";
      char *end = NULL;
      unsigned long wpm = strtoul(mode, &end, 10);
      unsigned shift = 0;
      bool valid_shift = !end || !*end;
      if (end && !strcmp(end, "-250")) {
         shift = 250;
         valid_shift = true;
      } else if (end && !strcmp(end, "-400")) {
         shift = 400;
         valid_shift = true;
      }
      unsigned center = req->value ? req->value : (shift ? 800 : 700);
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!*mode || !valid_shift || wpm < 5 || wpm > 60 || center < 300 || center > 5000 || center >= rate / 2 - 200 || (shift && center < shift + 200)) {
         g_strlcpy(last_status, "CW requires WPM 5..60 [-250|-400 FSK] and tone 300..5000 Hz", sizeof(last_status));
         return false;
      }
      if (shift) {
         g_snprintf(command, sizeof(command), "%s %lu %u %u %u", exe, wpm, center, rate, shift);
      } else {
         g_snprintf(command, sizeof(command), "%s %lu %u %u", exe, wpm, center, rate);
      }
   } else if (!strcmp(engine, "thor")) {
      const char *mode = req->option[0] ? req->option : "THOR16";
      static const char *const modes[] = {"THOR4",  "THOR4R",  "THOR5",  "THOR5R",  "THOR8",  "THOR8R",
                                          "THOR11", "THOR11R", "THOR16", "THOR16R", "THOR22", "THOR22R"};
      bool valid = false;
      for (unsigned i = 0; i < G_N_ELEMENTS(modes); i++) {
         if (!strcmp(mode, modes[i])) {
            valid = true;
         }
      }
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!valid || center < 350 || center > 5000 || center + 700 >= rate / 2) {
         g_strlcpy(last_status, "THOR4/5/8/11/16/22 [R] requires center 350..5000 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, center, rate);
   } else if (!strcmp(engine, "domino")) {
      const char *mode = req->option[0] ? req->option : "DOMINOEX16";
      static const char *const modes[] = {"DOMINOEX5", "DOMINOEX5R", "DOMINOEX11", "DOMINOEX11R", "DOMINOEX16", "DOMINOEX16R", "DOMINOEX22", "DOMINOEX22R"};
      bool valid = false;
      for (unsigned i = 0; i < G_N_ELEMENTS(modes); i++) {
         if (!strcmp(mode, modes[i])) {
            valid = true;
         }
      }
      unsigned center = req->value ? req->value : 1500;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (!valid || center < 700 || center > 5000 || center + 700 >= rate / 2) {
         g_strlcpy(last_status, "DominoEX5/11/16/22 [R] requires audio center 700..5000 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %s %u %u", exe, mode, center, rate);
   } else if (!strcmp(engine, "hell")) {
      unsigned center = req->value ? req->value : 980;
      unsigned rate = audio_modem_capture_source_rate(req->source);
      if (!rate) {
         rate = 16000;
      }
      if (center < 300 || center > 5000 || center + 600 >= rate / 2) {
         g_strlcpy(last_status, "Feld Hell audio carrier must be 300..5000 Hz", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %u %u", exe, center, rate);
   } else if (!strcmp(engine, "wefax")) {
      unsigned ioc = strcmp(req->option, "288") == 0 ? 288 : 576;
      if (req->option[0] && strcmp(req->option, "288") && strcmp(req->option, "576") && strcmp(req->option, "auto")) {
         g_strlcpy(last_status, "WEFAX IOC must be 288 or 576", sizeof(last_status));
         return false;
      }
      unsigned lpm = req->value ? req->value : 120;
      if (lpm != 60 && lpm != 90 && lpm != 120 && lpm != 240) {
         g_strlcpy(last_status, "WEFAX LPM must be 60, 90, 120 or 240", sizeof(last_status));
         return false;
      }
      g_snprintf(command, sizeof(command), "%s %u %u", exe, ioc, lpm);
   } else {
      g_snprintf(command, sizeof(command), "%s", exe);
   }
   stop_one(index);
   decoder_t *d = &decoders[index];
   rr_dsp_worker_init(&d->worker);

   /* A packet modem's app FD0/FD1 is KISS, NOT decoded text. Still use
    * exactly the same RX/TX PCM and PTT supervision as other workers. */
   unsigned actual_rate=audio_modem_capture_source_rate(req->source);
   rr_dsp_worker_ports_t ports=rr_modem_has_cap(engine,RR_MODEM_CAP_PACKET)
      ?rr_dsp_worker_packet_modem_ports(actual_rate?actual_rate:16000)
      :rr_dsp_worker_modem_ports();
   if (!rr_dsp_worker_spawn_ports(&d->worker,command,&ports)) {
      g_snprintf(last_status, sizeof(last_status), "Failed to launch %s", command);
      Log(LOG_WARN, "modem", "%s", last_status);
      return false;
   }
   if (rrclient_process_role_add)
      rrclient_process_role_add(d->worker.pid, RR_CLIENT_PROCESS_MODEM);
   g_mutex_lock(&decoder_lock);
   d->active = true;
   g_strlcpy(d->source, req->source, sizeof(d->source));
   g_strlcpy(d->engine, engine, sizeof(d->engine));
   g_strlcpy(d->option,
             !req->option[0] && !strcmp(engine, "multimon")    ? "DTMF"
             : !req->option[0] && !strcmp(engine, "rtty")      ? "45"
             : !req->option[0] && !strcmp(engine, "mfsk")      ? "MFSK16"
             : !req->option[0] && !strcmp(engine, "navtex")    ? "SITOR-B"
             : !req->option[0] && !strcmp(engine, "amtor")     ? "AMTOR-B"
             : !req->option[0] && !strcmp(engine, "contestia") ? "8"
             : !req->option[0] && !strcmp(engine, "domino")    ? "DOMINOEX16"
             : !req->option[0] && !strcmp(engine, "thor")      ? "THOR16"
             : !req->option[0] && !strcmp(engine, "cw")        ? "20"
             : !req->option[0] && !strcmp(engine, "time")      ? "WWV"
             : !req->option[0] && !strcmp(engine, "throb")     ? "THROB2"
             : !req->option[0] && !strcmp(engine, "ifkp")      ? "IFKP1"
             : !req->option[0] && !strcmp(engine, "fsq")       ? "FSQ3"
             : !req->option[0] && !strcmp(engine, "pi4")       ? "OZ7IGY"
                                                               : req->option,
             sizeof(d->option));
   d->value = !req->value && !strcmp(engine, "rtty")                                                          ? 2125
              : !req->value && !strcmp(engine, "hell")                                                        ? 980
              : !req->value && !strcmp(engine, "mfsk")                                                        ? 1500
              : !req->value && !strcmp(engine, "navtex")                                                      ? 1615
              : !req->value && !strcmp(engine, "amtor")                                                       ? 1615
              : !req->value && !strcmp(engine, "contestia")                                                   ? 250
              : !req->value && !strcmp(engine, "domino")                                                      ? 1500
              : !req->value && !strcmp(engine, "thor")                                                        ? 1500
              : !req->value && !strcmp(engine, "cw")                                                          ? 700
              : !req->value && !strcmp(engine, "throb")                                                       ? 1500
              : !req->value && (!strcmp(engine, "ifkp") || !strcmp(engine, "fsq") || !strcmp(engine, "rsid")) ? 1500
              : !req->value && !strcmp(engine, "pi4")                                                         ? 800
                                                                                                              : req->value;
   d->input_rate_hz =
      rr_modem_has_cap(engine, RR_MODEM_CAP_NATIVE_PCM) && audio_modem_capture_source_rate(req->source) ? audio_modem_capture_source_rate(req->source) : 16000;
   d->text_len = 0;
   d->text[0] = 0;
   rr_aprs_kiss_reset(&d->kiss);
   rr_modem_link_parser_init(&d->packet_kiss);
   rr_modem_link_status_init(&d->link);
   d->tx_target[0] = d->ptt_target[0] = 0;
   d->tx_enabled = req->tx_enabled && modem_tx_engine_allowed(engine);
   d->ptt_owned = d->tx_running = d->tx_was_allowed = false;
   d->stream_active = d->stream_worker_started = d->stream_ending = false;
   d->stream_len = 0;
   modem_refresh_tx_active();
   d->pending_text[0] = 0;
   d->ptt_deadline_us = d->release_at_us = d->tx_started_us = 0;
   d->drops = d->received = 0;
   d->pcm_frames_delivered = d->pcm_rx_dropped = 0;
   d->pcm_tx_frames = d->pcm_tx_dropped = 0;
   d->pcm_last_rx_us = 0;
   apply_ft8_offset(d);
   g_mutex_unlock(&decoder_lock);
   g_snprintf(last_status, sizeof(last_status), "Decoder %u started: %s / %s (%s)", index + 1, engine, req->source,
              d->tx_enabled ? "TX routing enabled, PTT still gated" : "RX-only");
   /* Save the actual allocated slot, including CLI and auto-slot starts. */
   modem_save_slot(index + 1);
   return true;
}

bool rr_local_modem_get(unsigned slot, rr_local_modem_entry_t *out) {
   if (!out || !initialized || slot < 1 || slot > RR_LOCAL_MODEM_MAX)
      return false;
   memset(out, 0, sizeof(*out));
   g_mutex_lock(&decoder_lock);
   const decoder_t *d = &decoders[slot - 1];
   out->slot = slot;
   out->running = d->active;
   out->tx_enabled = d->active && d->tx_enabled;
   out->value = d->value;
   g_strlcpy(out->engine, d->engine, sizeof(out->engine));
   g_strlcpy(out->source, d->source, sizeof(out->source));
   g_strlcpy(out->option, d->option, sizeof(out->option));
   g_mutex_unlock(&decoder_lock);
   return true;
}

/* A single reconfiguration request preserves slot identity and existing
 * graph wiring. Core revalidates worker availability, PCM and TX state. */
rr_control_result_t rr_local_modem_configure(unsigned slot,const char *engine,const char *mode,unsigned value) {
   rr_local_modem_entry_t old;
   const rr_modem_ui_descriptor_t *d=rr_modem_ui_find(engine);
   if(!rr_local_modem_get(slot,&old)||!old.running) return RR_CONTROL_NOT_FOUND;
   if(!d||!mode||!rr_modem_ui_mode_supported(d,mode)||!rr_modem_ui_value_allowed(d,value))
      return RR_CONTROL_INVALID;
   if(!rr_local_modem_worker_available(engine)) return RR_CONTROL_UNSUPPORTED;
   if(old.source[0] && !rr_modem_pcm_rate_compatible(engine,audio_modem_capture_source_rate(old.source)))
      return RR_CONTROL_INVALID;
   if(!strcmp(old.engine,engine)&&!strcmp(old.option,mode)&&old.value==value) return RR_CONTROL_OK;
   rr_local_modem_request_t request={.action=RR_LOCAL_MODEM_RECONFIGURE,.slot=slot,.value=value};
   if(strlen(engine)>=sizeof(request.engine)||strlen(mode)>=sizeof(request.option)) return RR_CONTROL_INVALID;
   g_strlcpy(request.engine,engine,sizeof(request.engine));
   g_strlcpy(request.option,mode,sizeof(request.option));
   rr_local_modem_request(&request);
   return RR_CONTROL_PENDING;
}
bool rr_local_modem_property_slot(const char *id,unsigned *slot) {
   unsigned n=0;int used=0;
   if(!id||!slot||sscanf(id,"modem%u%n",&n,&used)!=1||!used||n<1||n>RR_LOCAL_MODEM_MAX) return false;
   if(id[used] && strcmp(id+used,".rx") && strcmp(id+used,".tx")) return false;
   *slot=n;return true;
}
static bool modem_property_state(const char *id,rr_local_modem_entry_t *entry) {
   unsigned slot;
   return rr_local_modem_property_slot(id,&slot)&&rr_local_modem_get(slot,entry)&&entry->running;
}
static bool modem_property_foreach(void *owner,const char *id,rr_property_iter_fn visit,void *user) {
   (void)owner;
   rr_local_modem_entry_t entry;
   if(!visit||!modem_property_state(id,&entry)) return false;
   const rr_modem_ui_descriptor_t *d=rr_modem_ui_find(entry.engine);
   rr_property_descriptor_t schema[]={
      {.name="type",.label="Decoder",.type=VAL_STR,.readable=true,.writable=true},
      {.name="mode",.label=d?d->mode_label:"Mode",.type=VAL_STR,.readable=true,.writable=d!=NULL,
         .has_default=d!=NULL,.default_value={.s=rr_modem_ui_default_mode(d)}},
      {.name="value",.label=d?d->value_label:"Parameter",.type=VAL_UINT,.readable=true,.writable=rr_modem_ui_has_parameter(d),
         .has_min=d!=NULL,.minimum={.ui=d?d->min_value:0},.has_max=d!=NULL,.maximum={.ui=d?d->max_value:0},
         .has_default=d!=NULL,.default_value={.ui=rr_modem_ui_default_value(d)},.has_step=true,.step={.ui=1}},
      {.name="running",.label="Running",.type=VAL_BOOL,.readable=true},
      {.name="tx_enabled",.label="TX enabled",.type=VAL_BOOL,.readable=true},
      {.name="source",.label="Audio source",.type=VAL_STR,.readable=true}
   };
   for(size_t i=0;i<G_N_ELEMENTS(schema);i++) if(!visit(&schema[i],user)) return false;
   return true;
}
typedef struct {const char *name;rr_property_descriptor_t *out;bool found;} modem_property_lookup_t;
static bool modem_property_match(const rr_property_descriptor_t *d,void *user) {
   modem_property_lookup_t *c=user;
   if (!strcmp(c->name,d->name)) {
      *c->out=*d;
      c->found=true;
   }
   return true;
}
static bool modem_property_describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   if(!name||!out) return false;
   modem_property_lookup_t c={.name=name,.out=out};
   return modem_property_foreach(owner,id,modem_property_match,&c)&&c.found;
}
static bool modem_property_read(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   (void)owner;
   /* Thread-local snapshot keeps borrowed string values alive until next read. */
   static _Thread_local rr_local_modem_entry_t entry;
   rr_property_descriptor_t d;
   if(!out||!modem_property_state(id,&entry)||!modem_property_describe(NULL,id,name,&d)) return false;
   *out=(rr_property_snapshot_t){.value_type=d.type,.known=true,.observed=true,.available=true};
   if(!strcmp(name,"type")) out->value.s=entry.engine;
   else if(!strcmp(name,"mode")) out->value.s=entry.option;
   else if(!strcmp(name,"value")) out->value.ui=entry.value;
   else if(!strcmp(name,"source")) out->value.s=entry.source;
   else if(!strcmp(name,"running")) out->value.i=entry.running;
   else out->value.i=entry.tx_enabled;
   return true;
}
static rr_control_result_t modem_property_configure(void *owner,const char *id,const dict *changes,
   rr_block_property_complete_fn complete,void *user) {
   (void)owner;(void)user;
   if(complete) return RR_CONTROL_UNSUPPORTED;
   rr_local_modem_entry_t entry;
   if(!changes||!modem_property_state(id,&entry)) return RR_CONTROL_NOT_FOUND;
   const char *engine=entry.engine,*mode=NULL;
   unsigned value=0;bool has_value=false;
   int rank=0;const char *key;dict_value_t v;val_type_t type;
   while((rank=dict_enumerate_typed((dict *)changes,rank,&key,&v,&type))>=0) {
      if(!strcmp(key,"type")&&type==VAL_STR&&v.s) engine=v.s;
      else if(!strcmp(key,"mode")&&type==VAL_STR&&v.s) mode=v.s;
      else if (!strcmp(key,"value")&&type==VAL_UINT) {
         value=v.ui;
         has_value=true;
      }
      else return RR_CONTROL_INVALID;
   }
   const rr_modem_ui_descriptor_t *d=rr_modem_ui_find(engine);
   if(!d) return RR_CONTROL_INVALID;
   bool changed=strcmp(engine,entry.engine)!=0;
   if(!mode) mode=changed?rr_modem_ui_default_mode(d):entry.option;
   if(!has_value) value=changed?rr_modem_ui_default_value(d):entry.value;
   return rr_local_modem_configure(entry.slot,engine,mode,value);
}
static rr_control_result_t modem_property_write(void *owner,const char *id,const char *name,val_type_t type,
   const dict_value_t *v,rr_block_property_complete_fn complete,void *user) {
   dict *changes=dict_new();
   if(!changes) return RR_CONTROL_BACKEND_FAILED;
   int rc=type==VAL_STR?dict_add(changes,name,v->s):type==VAL_UINT?dict_add_uint(changes,name,v->ui):-1;
   rr_control_result_t result=rc?RR_CONTROL_INVALID:modem_property_configure(owner,id,changes,complete,user);
   dict_free(changes);return result;
}
const rr_block_property_provider_t rr_local_modem_property_provider={
   .foreach=modem_property_foreach,.describe=modem_property_describe,.read=modem_property_read,
   .write=modem_property_write,.configure=modem_property_configure
};

static void publish_snapshot(void) {
   rr_local_modem_snapshot_t *snapshot = g_new0(rr_local_modem_snapshot_t, 1);
   struct rrclient_rx_stream streams[RR_LOCAL_MODEM_STREAMS] = {0};
   size_t n = audio_rx_streams(streams, G_N_ELEMENTS(streams));
   /* Stable file playback sources must not be pushed out of a full
    * network receiver inventory: they exist even before Play is pressed. */
   snapshot->sources = 0;
   const char *playback_sources[] = {"local.playback", "local.playback.L", "local.playback.R"};
   for (size_t i = 0; i < G_N_ELEMENTS(playback_sources); i++) {
      g_strlcpy(snapshot->source_id[snapshot->sources++], playback_sources[i], sizeof(snapshot->source_id[0]));
   }
   /* Soundcards must remain discoverable even with a full receiver
    * directory; keep local capture choices ahead of remote stream IDs. */
   char capture_ids[48][64] = {{0}};
   size_t capture_count = audio_modem_capture_sources(capture_ids, G_N_ELEMENTS(capture_ids));
   for (size_t i = 0; i < capture_count && snapshot->sources < G_N_ELEMENTS(snapshot->source_id); i++) {
      g_strlcpy(snapshot->source_id[snapshot->sources++], capture_ids[i], sizeof(snapshot->source_id[0]));
   }
   for (size_t i = 0; i < MIN(n, G_N_ELEMENTS(streams)) && snapshot->sources < G_N_ELEMENTS(snapshot->source_id); i++) {
      g_strlcpy(snapshot->source_id[snapshot->sources++], streams[i].id, sizeof(snapshot->source_id[0]));
   }
   /* Standalone USB-slicer PCM sources are not network media streams.
    * Offer them in the same modem source chooser as the receiver streams. */
   char local_slices[8][64] = {0};
   size_t local_count = rrclient_sdr_local_slices(local_slices, G_N_ELEMENTS(local_slices));
   for (size_t i = 0; i < MIN(local_count, G_N_ELEMENTS(local_slices)) && snapshot->sources < G_N_ELEMENTS(snapshot->source_id); i++) {
      bool duplicate = false;
      for (unsigned j = 0; j < snapshot->sources; j++) {
         if (!strcmp(snapshot->source_id[j], local_slices[i])) {
            duplicate = true;
         }
      }
      if (!duplicate) {
         g_strlcpy(snapshot->source_id[snapshot->sources++], local_slices[i], sizeof(snapshot->source_id[0]));
      }
   }

   g_mutex_lock(&decoder_lock);
   snapshot->count = RR_LOCAL_MODEM_MAX;

   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      const decoder_t *d = &decoders[i];
      rr_local_modem_entry_t *entry = &snapshot->entries[i];
      entry->slot = i + 1;
      entry->running = d->active;
      entry->tx_enabled = d->tx_enabled;
      entry->stream_active = d->stream_active;
      entry->tx_on = d->ptt_owned && d->tx_running && d->tx_started_us > 0;
      entry->tx_started_us = entry->tx_on ? d->tx_started_us : 0;
      /* Keep the pending unkey deadline visible during the final 750 ms.
       * Values are monotonic timestamps from the same client process. */
      entry->tx_release_at_us = d->ptt_owned ? d->release_at_us : 0;
      entry->tx_timeout_at_us = d->ptt_owned && d->tx_running ? d->ptt_deadline_us : 0;
      entry->value = d->value;
      entry->drops = d->drops;
      entry->received = d->received;
      entry->link=d->link;
      g_strlcpy(entry->source, d->source, sizeof(entry->source));
      g_strlcpy(entry->engine, d->engine, sizeof(entry->engine));
      g_strlcpy(entry->option, d->option, sizeof(entry->option));
      g_strlcpy(entry->text, d->text, sizeof(entry->text));
   }

   g_mutex_unlock(&decoder_lock);
   g_strlcpy(snapshot->status, last_status, sizeof(snapshot->status));
   rr_event_message_t response = {.name = RR_LOCAL_MODEM_RESULT, .payload = snapshot, .length = sizeof(*snapshot)};
   event_emit_message(&response);
   g_free(snapshot);
}

/* RX modem instances are user configuration, not ephemeral UI
 * blueprints. Persist one stable slot per worker; never persist an armed
 * transmitter. Restoring a session only starts receive-only instances,
 * preserving all graph IDs and saved cables across client restarts. */
static void modem_saved_key(char *dst, size_t len, unsigned slot,
                            const char *field) {
   g_snprintf(dst, len, "audio.modem.%u.%s", slot, field);
}
static void modem_save_slot(unsigned slot) {
   if (!slot || slot > RR_LOCAL_MODEM_MAX) return;
   const decoder_t *d = &decoders[slot - 1];
   char key[96], numeric[32];
   if (!d->active) return;
   modem_saved_key(key, sizeof(key), slot, "engine");
   rrclient_database_setting_set(key, d->engine);
   modem_saved_key(key, sizeof(key), slot, "mode");
   rrclient_database_setting_set(key, d->option);
   modem_saved_key(key, sizeof(key), slot, "source");
   rrclient_database_setting_set(key, d->source);
   modem_saved_key(key, sizeof(key), slot, "value");
   g_snprintf(numeric, sizeof(numeric), "%u", d->value);
   rrclient_database_setting_set(key, numeric);
}
static void modem_forget_slot(unsigned slot) {
   const char *fields[] = {"engine", "mode", "source", "value"};
   for (unsigned i = 0; i < G_N_ELEMENTS(fields); ++i) {
      char key[96];
      modem_saved_key(key, sizeof(key), slot, fields[i]);
      rrclient_database_setting_delete(key);
   }
}
static gboolean modem_restore_saved(gpointer unused) {
   (void)unused;
   if (!initialized) return G_SOURCE_REMOVE;
   /* Packages can be installed/reinstalled while the client is running.
    * Static engines resolve binaries on demand, but the dynamic RX-only
    * inventory otherwise refreshed only on startup/core.rehash. Retry
    * discovery periodically, without starting or modifying active workers. */
   static gint64 last_registry_scan_us;
   /* Log transitions of a saved modem's restore blocker, not one warning
    * on every timer retry while a provider or PCM source is absent. */
   static unsigned blocked_reason[RR_LOCAL_MODEM_MAX] = {0};
   for (unsigned slot = 1; slot <= RR_LOCAL_MODEM_MAX; ++slot) {
      if (decoders[slot - 1].active) continue;
      char key[96];
      modem_saved_key(key, sizeof(key), slot, "engine");
      char *engine = rrclient_database_setting_get(key);
      if (!engine || !*engine) { g_free(engine); continue; }
      modem_saved_key(key, sizeof(key), slot, "mode");
      char *mode = rrclient_database_setting_get(key);
      modem_saved_key(key, sizeof(key), slot, "source");
      char *source = rrclient_database_setting_get(key);
      modem_saved_key(key, sizeof(key), slot, "value");
      char *value = rrclient_database_setting_get(key);
      /* The core can come up before playback, SDR aliases or worker
       * discovery. Leave the saved slot untouched until it can run. */
      const gboolean valid = strlen(engine) < sizeof(((rr_local_modem_request_t *)0)->engine) &&
         (!mode || strlen(mode) < sizeof(((rr_local_modem_request_t *)0)->option)) &&
         (!source || strlen(source) < sizeof(((rr_local_modem_request_t *)0)->source));
      gboolean worker_ok = valid && rr_local_modem_worker_available(engine);
      if(valid && !worker_ok) {
         const gint64 now_us=g_get_monotonic_time();
         if(!last_registry_scan_us ||
            now_us-last_registry_scan_us>=30 * G_USEC_PER_SEC) {
            modem_inventory_scan("saved worker missing / reinstall");
            last_registry_scan_us=now_us;
            worker_ok=rr_local_modem_worker_available(engine);
         }
      }
      const gboolean source_ok = !source || !*source || source_present(source);
      const unsigned reason = !valid ? 1u : !worker_ok ? 2u : !source_ok ? 3u : 0u;
      if (reason && reason != blocked_reason[slot - 1]) {
         if (reason == 1u)
            Log(LOG_WARN, "modem", "Saved modem slot %u (%s) has invalid configuration; retaining settings", slot, engine);
         else if (reason == 2u)
            Log(LOG_WARN, "modem", "Saved modem slot %u (%s) awaiting executable/dependency; install rustyrig-modems or check RR_MODEM_WORKER_DIR", slot, engine);
         else if (reason == 3u)
            Log(LOG_INFO, "modem", "Saved modem slot %u (%s) awaiting PCM source %s", slot, engine, source);
         blocked_reason[slot - 1] = reason;
      }
      if (!reason) {
         rr_local_modem_request_t request = {
            .action = RR_LOCAL_MODEM_START, .slot = slot, .tx_enabled = false
         };
         g_strlcpy(request.engine, engine, sizeof(request.engine));
         g_strlcpy(request.option, mode ? mode : "", sizeof(request.option));
         g_strlcpy(request.source, source ? source : "", sizeof(request.source));
         if (value && *value) {
            char *end = NULL;
            guint64 parsed = g_ascii_strtoull(value, &end, 10);
            if (end && !*end && parsed <= G_MAXUINT)
               request.value = (unsigned)parsed;
         }
         if (start_one(&request)) {
            blocked_reason[slot - 1] = 0;
            Log(LOG_INFO, "modem", "Restored receive-only modem slot %u (%s)",
                slot, request.engine);
            publish_snapshot();
            event_emit("client.audio.route.changed", NULL, NULL);
         } else if (blocked_reason[slot - 1] != 4u) {
            Log(LOG_WARN, "modem",
                "Saved modem slot %u (%s) failed to start: %s; retaining settings",
                slot, engine, last_status);
            blocked_reason[slot - 1] = 4u;
         }
      }
      g_free(engine); g_free(mode); g_free(source); g_free(value);
   }
   return G_SOURCE_CONTINUE;
}
static void request_received(const rr_event_message_t *message, void *unused) {
   (void)unused;

   if (!message || !message->payload || message->length != sizeof(rr_local_modem_request_t)) {
      return;
   }
   const rr_local_modem_request_t *req = message->payload;
   bool route_accepted = false;

   if (req->action == RR_LOCAL_MODEM_SET_TIME_OFFSET) {
      if (req->time_offset_ms < -30000 || req->time_offset_ms > 30000) {
         g_strlcpy(last_status, "Digimode time offset must be -30000..30000 milliseconds", sizeof(last_status));
      } else {
         g_atomic_int_set(&digimode_offset_ms, req->time_offset_ms);
         g_mutex_lock(&decoder_lock);
         for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
            apply_ft8_offset(&decoders[i]);
         }
         g_mutex_unlock(&decoder_lock);
         g_snprintf(last_status, sizeof(last_status), "Client UTC correction set to %+d ms (OS clock unchanged)", rr_local_modem_time_offset_ms());
      }
   } else if (req->action == RR_LOCAL_MODEM_START) {
      start_one(req);
   } else if (req->action == RR_LOCAL_MODEM_RECONFIGURE) {
      /* The slot owns stable graph pin IDs. Do not delete/recreate it:
       * preserve the input and all graph-side connections across restart.
       * Reject active transmit before touching the worker or its PTT. */
      if (req->slot < 1 || req->slot > RR_LOCAL_MODEM_MAX ||
          !memchr(req->engine, 0, sizeof(req->engine)) ||
          !memchr(req->option, 0, sizeof(req->option))) {
         g_strlcpy(last_status, "Invalid modem reconfigure request", sizeof(last_status));
      } else {
         const unsigned index = req->slot - 1;
         decoder_t *d = &decoders[index];
         const rr_modem_ui_descriptor_t *schema = rr_modem_ui_find(req->engine);
         if (!d->active) {
            g_strlcpy(last_status, "Modem is not running; cannot reconfigure", sizeof(last_status));
         } else if (d->ptt_owned || d->tx_running || d->stream_active ||
                    d->pending_text[0]) {
            g_strlcpy(last_status, "Modem is transmitting or has pending TX; cancel TX before changing decoder", sizeof(last_status));
         } else if (!schema || !rr_local_modem_engine_cap(req->engine, RR_MODEM_CAP_RX) ||
                    !worker_path(req->engine)) {
            g_strlcpy(last_status, "New decoder is unavailable or not registered", sizeof(last_status));
         } else if (!rr_modem_pcm_rate_compatible(req->engine,
                    audio_modem_capture_source_rate(d->source)) && d->source[0]) {
            g_strlcpy(last_status, "Existing PCM source is incompatible with the selected decoder", sizeof(last_status));
         } else if (!rr_modem_ui_mode_supported(schema, req->option) ||
                    !rr_modem_ui_value_allowed(schema, req->value)) {
            g_strlcpy(last_status, "Invalid modem mode or parameter", sizeof(last_status));
         } else {
            rr_local_modem_request_t previous = {
               .action = RR_LOCAL_MODEM_START, .slot = req->slot,
               .value = d->value, .tx_enabled = d->tx_enabled
            };
            g_strlcpy(previous.engine, d->engine, sizeof(previous.engine));
            g_strlcpy(previous.option, d->option, sizeof(previous.option));
            g_strlcpy(previous.source, d->source, sizeof(previous.source));
            char old_tx[64], old_ptt[64];
            g_strlcpy(old_tx, d->tx_target, sizeof(old_tx));
            g_strlcpy(old_ptt, d->ptt_target, sizeof(old_ptt));
            rr_local_modem_request_t next = *req;
            next.action = RR_LOCAL_MODEM_START;
            g_strlcpy(next.source, previous.source, sizeof(next.source));
            /* Switching decoder types must not inherit armed TX capability. */
            next.tx_enabled = !strcmp(previous.engine, next.engine) && previous.tx_enabled;
            if (start_one(&next)) {
               if (next.tx_enabled && d->tx_enabled) {
                  g_strlcpy(d->tx_target, old_tx, sizeof(d->tx_target));
                  g_strlcpy(d->ptt_target, old_ptt, sizeof(d->ptt_target));
               }
               g_snprintf(last_status, sizeof(last_status),
                          "Modem %u reconfigured: %s -> %s", req->slot,
                          previous.engine, next.engine);
            } else {
               char failure[sizeof(last_status)];
               g_strlcpy(failure, last_status, sizeof(failure));
               /* Worker argument validation can fail before start_one()
                * stops the old decoder. Avoid restarting a worker that was
                * never stopped, particularly for a rejected mode or rate. */
               if (d->active && !strcmp(d->engine, previous.engine)) {
                  g_snprintf(last_status, sizeof(last_status),
                             "Modem %u change rejected; running decoder unchanged (%s)",
                             req->slot, failure);
               } else if (start_one(&previous)) {
                  if (previous.tx_enabled && d->tx_enabled) {
                     g_strlcpy(d->tx_target, old_tx, sizeof(d->tx_target));
                     g_strlcpy(d->ptt_target, old_ptt, sizeof(d->ptt_target));
                  }
                  g_snprintf(last_status, sizeof(last_status),
                             "Modem %u change rejected; previous decoder restored (%s)",
                             req->slot, failure);
               } else {
                  Log(LOG_WARN, "modem", "Modem %u rollback failed after: %s", req->slot, failure);
               }
            }
         }
      }
   } else if (req->action == RR_LOCAL_MODEM_SEND_TEXT) {
      if (req->slot < 1 || req->slot > RR_LOCAL_MODEM_MAX || !memchr(req->text, 0, sizeof(req->text)) || !req->text[0]) {
         g_strlcpy(last_status, "Invalid modem TX text request", sizeof(last_status));
      } else {
         decoder_t *d = &decoders[req->slot - 1];

         /* The PTT socket is a real message output: no wire, no keying. Queue text only after the authoritative radio PTT echo. */
         if (!modem_tx_can_request_ptt(d) || (strcmp(d->engine, "psk") && strcmp(d->engine, "olivia")) ||
             d->ptt_owned || d->tx_running || d->pending_text[0]) {
            g_strlcpy(last_status, "Modem TX needs audio patched to local.mix.tx.lq or a specific rig TX sink and PTT to an active rig", sizeof(last_status));
         } else {
            char pin[64];
            modem_ptt_source(req->slot - 1, pin);

            if (rrclient_modem_ptt_send(pin, d->ptt_target, true)) {
               g_strlcpy(d->pending_text, req->text, sizeof(d->pending_text));
               d->ptt_owned = true;
               modem_refresh_tx_active();
               d->ptt_deadline_us = g_get_monotonic_time() + 5000000;
               d->release_at_us = 0;
               g_snprintf(last_status, sizeof(last_status), "Modem %u PTT requested; awaiting radio confirmation", req->slot);
            } else {
               g_strlcpy(last_status, "Modem PTT request rejected: check TX access and active rig", sizeof(last_status));
            }
         }
      }
   } else if (req->action == RR_LOCAL_MODEM_STREAM_BEGIN || req->action == RR_LOCAL_MODEM_STREAM_DATA || req->action == RR_LOCAL_MODEM_STREAM_END ||
              req->action == RR_LOCAL_MODEM_STREAM_ABORT) {
      if (req->slot < 1 || req->slot > RR_LOCAL_MODEM_MAX) {
         g_strlcpy(last_status, "Invalid keyboard modem slot", sizeof(last_status));
      } else {
         decoder_t *d = &decoders[req->slot - 1];
         if (req->action == RR_LOCAL_MODEM_STREAM_ABORT) {
            modem_cancel_waveform(d);
            modem_release_ptt(req->slot - 1);
            g_snprintf(last_status, sizeof(last_status), "Modem %u TX aborted", req->slot);
         } else if (!d->active || strcmp(d->engine, "psk") || !d->tx_enabled) {
            g_strlcpy(last_status, "Modem does not support enabled keyboard TX", sizeof(last_status));
         } else if (req->action == RR_LOCAL_MODEM_STREAM_BEGIN) {
            if (d->ptt_owned || d->tx_running || d->pending_text[0] || !modem_tx_can_request_ptt(d)) {
               g_strlcpy(last_status, "Keyboard TX needs both audio and PTT routes", sizeof(last_status));
            } else {
               char pin[64];
               modem_ptt_source(req->slot - 1, pin);
               if (rrclient_modem_ptt_send(pin, d->ptt_target, true)) {
                  d->ptt_owned = true;
                  d->stream_active = true;
                  d->stream_worker_started = false;
                  d->stream_ending = false;
                  d->stream_len = 0;
                  d->ptt_deadline_us = g_get_monotonic_time() + 5000000;
                  d->release_at_us = 0;
                  modem_refresh_tx_active();
                  g_snprintf(last_status, sizeof(last_status), "Modem %u keyboard TX awaiting PTT confirmation", req->slot);
               } else {
                  g_strlcpy(last_status, "Keyboard TX rejected: PTT access or rig busy", sizeof(last_status));
               }
            }
         } else if (!d->stream_active || !d->ptt_owned) {
            g_strlcpy(last_status, "Keyboard TX is not active", sizeof(last_status));
         } else if (req->action == RR_LOCAL_MODEM_STREAM_END) {
            d->stream_ending = true;
            g_snprintf(last_status, sizeof(last_status), "Modem %u draining keyboard TX", req->slot);
         } else if (d->stream_ending) {
            g_strlcpy(last_status, "Keyboard TX is draining", sizeof(last_status));
         } else if (!memchr(req->text, 0, sizeof(req->text))) {
            g_strlcpy(last_status, "Invalid keyboard TX payload", sizeof(last_status));
         } else {
            size_t n = strlen(req->text);
            if (n > sizeof(d->stream_queue) - d->stream_len) {
               g_strlcpy(last_status, "Keyboard TX queue full", sizeof(last_status));
            } else {
               memcpy(d->stream_queue + d->stream_len, req->text, n);
               d->stream_len += n;
               g_snprintf(last_status, sizeof(last_status), "Modem %u keyboard TX queued %zu bytes", req->slot, n);
            }
         }
      }
   } else if (req->action == RR_LOCAL_MODEM_SET_TX_ENABLED) {
      if (req->slot > 0 && req->slot <= RR_LOCAL_MODEM_MAX) {
         decoder_t *d = &decoders[req->slot - 1];

         if (d->active && !req->tx_enabled) {
            modem_cancel_waveform(d);
            modem_release_ptt(req->slot - 1);
         }
         g_mutex_lock(&decoder_lock);

         if (d->active) {
            d->tx_enabled = req->tx_enabled && modem_tx_engine_allowed(d->engine);
            d->tx_was_allowed = false;

            if (!d->tx_enabled) {
               d->tx_target[0] = d->ptt_target[0] = 0;
            }
         }
         g_mutex_unlock(&decoder_lock);
         event_emit("client.audio.route.changed", NULL, NULL);
      }
   } else if (req->action == RR_LOCAL_MODEM_ROUTE) {
      if (req->slot > 0 && req->slot <= RR_LOCAL_MODEM_MAX &&
          decoders[req->slot-1].engine[0] &&
          memchr(req->source, 0, sizeof(req->source)) &&
          (!req->source[0] ||
           (source_present(req->source) &&
            rr_modem_pcm_rate_compatible(decoders[req->slot-1].engine,
                                         audio_modem_capture_source_rate(req->source))))) {
         decoder_t *d = &decoders[req->slot - 1];
         unsigned rate = audio_modem_capture_source_rate(req->source);
         if (!rate) {
            rate = 16000;
         }
         if (d->active && rr_modem_has_cap(d->engine, RR_MODEM_CAP_NATIVE_PCM) && d->input_rate_hz != rate) {
            /* Only an RX-only modem restarts on a true source clock change.
             * Other existing workers retain their established 16k ABI. */
            rr_local_modem_request_t restart = {.action = RR_LOCAL_MODEM_START, .slot = req->slot, .value = d->value, .tx_enabled = false};
            g_strlcpy(restart.engine, d->engine, sizeof(restart.engine));
            g_strlcpy(restart.option, d->option, sizeof(restart.option));
            g_strlcpy(restart.source, req->source, sizeof(restart.source));
            route_accepted = start_one(&restart);
            if (!route_accepted) {
               Log(LOG_WARN, "modem", "Failed to change modem %u to %u Hz", req->slot, rate);
            }
         } else {
            g_mutex_lock(&decoder_lock);
            /* A configured modem is a graph sink even when its worker has
             * stopped or failed to start. Preserve the selected PCM route
             * so restarting the worker restores the cable without requiring
             * the user to wire it again. Only runtime buffers require an
             * active worker. */
            if (d->engine[0]) {
               if (d->active && strcmp(d->source, req->source)) {
                  d->pcm_last_rx_us = 0;
                  rr_pcm_resampler_free(d->rx_resampler);
                  d->rx_resampler = NULL;
                  d->rx_resampler_source_rate = 0;
               }
               g_strlcpy(d->source, req->source, sizeof(d->source));
               route_accepted = true;
               g_snprintf(last_status, sizeof(last_status),
                          "Decoder %u RX routed to %s%s", req->slot,
                          req->source, d->active ? "" : " (worker stopped)");
            }
            g_mutex_unlock(&decoder_lock);
         }
      } else {
         g_strlcpy(last_status, "Modem routing rejected: invalid PCM source or slot", sizeof(last_status));
      }
   } else if (req->action == RR_LOCAL_MODEM_TX_ROUTE || req->action == RR_LOCAL_MODEM_PTT_ROUTE) {
      /* Audio targets are logical TX paths, not RX stream IDs.
       * PTT targets still require an actual catalog-backed RX/TX resource. */
      if (req->slot > 0 && req->slot <= RR_LOCAL_MODEM_MAX && memchr(req->source, 0, sizeof(req->source)) &&
          (req->source[0] == 0 || (req->action == RR_LOCAL_MODEM_TX_ROUTE ? modem_tx_audio_target(req->source) : source_present(req->source)))) {
         decoder_t *d = &decoders[req->slot - 1];
         char *target = req->action == RR_LOCAL_MODEM_TX_ROUTE ? d->tx_target : d->ptt_target;

         if (d->active && d->ptt_owned && strcmp(target, req->source)) {
            modem_cancel_waveform(d);
            modem_release_ptt(req->slot - 1);
         }
         g_mutex_lock(&decoder_lock);

         if (d->active && d->tx_enabled) {
            g_strlcpy(target, req->source, 64);
            g_snprintf(last_status, sizeof(last_status), "Modem %u %s route: %s (configuration only)", req->slot,
                       req->action == RR_LOCAL_MODEM_TX_ROUTE ? "TX audio" : "PTT", *target ? target : "disconnected");
         }
         g_mutex_unlock(&decoder_lock);
      }
   } else if (req->action == RR_LOCAL_MODEM_STOP && req->slot > 0 && req->slot <= RR_LOCAL_MODEM_MAX) {
      stop_one(req->slot - 1);
      g_snprintf(last_status, sizeof(last_status), "Decoder %u stopped", req->slot);
   }

   /* Save only successfully active configurations. An explicit Stop forgets
    * its slot; shutdown calls stop_one directly and preserves all slots. */
   if (req->action == RR_LOCAL_MODEM_STOP)
      modem_forget_slot(req->slot);
   else if (req->slot >= 1 && req->slot <= RR_LOCAL_MODEM_MAX &&
            (req->action == RR_LOCAL_MODEM_START ||
             req->action == RR_LOCAL_MODEM_RECONFIGURE ||
             req->action == RR_LOCAL_MODEM_ROUTE ||
             req->action == RR_LOCAL_MODEM_SET_TX_ENABLED))
      modem_save_slot(req->slot);

   /* The graph patch is executable state: an absent TX wire mutes the source in the actual TX mixer, even if a worker emits samples. */
   for (unsigned k = 0; k < RR_LOCAL_MODEM_MAX; k++) {
      decoder_t *d = &decoders[k];
      char id[32];
      g_snprintf(id, sizeof(id), "modem%u.tx", k + 1);
      g_mutex_lock(&decoder_lock);
      bool connected = d->active && d->tx_enabled && modem_tx_wired(d);
      g_mutex_unlock(&decoder_lock);
      audio_tx_source_route(id, connected);
   }

   publish_snapshot();

   if (req->action == RR_LOCAL_MODEM_ROUTE && req->route_cookie) {
      rr_local_modem_route_result_t result = {
         .cookie = req->route_cookie, .slot = req->slot, .accepted = route_accepted
      };
      g_strlcpy(result.status, last_status, sizeof(result.status));
      event_emit_message(&(rr_event_message_t){
         .name = RR_LOCAL_MODEM_ROUTE_RESULT, .payload = &result, .length = sizeof(result)
      });
   }
   if (req->action == RR_LOCAL_MODEM_RECONFIGURE || req->action == RR_LOCAL_MODEM_START || req->action == RR_LOCAL_MODEM_STOP || req->action == RR_LOCAL_MODEM_ROUTE ||
       req->action == RR_LOCAL_MODEM_TX_ROUTE || req->action == RR_LOCAL_MODEM_PTT_ROUTE) {
      event_emit("client.audio.route.changed", NULL, NULL);
   }
}

/* Serial input supplies data to an explicitly armed keyboard TX stream.
 * A wire alone cannot key a transmitter. Other protocol workers can later
 * implement their own byte handlers without changing the graph transport. */
static void serial_modem_input_received(const rr_event_message_t *message, void *unused) {
   (void)unused;
   if (!message || !message->payload || message->length != sizeof(rr_sercom_serial_bytes_t)) {
      return;
   }
   const rr_sercom_serial_bytes_t *packet = message->payload;
   if (!packet->modem || packet->modem > RR_LOCAL_MODEM_MAX || !packet->length || packet->length > sizeof(packet->bytes)) {
      return;
   }
   decoder_t *d = &decoders[packet->modem - 1];
   if (!d->active || strcmp(d->engine, "psk") || !d->tx_enabled || !d->stream_active || !d->ptt_owned || d->stream_ending ||
       packet->length > sizeof(d->stream_queue) - d->stream_len) {
      Log(LOG_WARN, "modem", "Modem %u: serial input rejected (stream inactive or queue full)", packet->modem);
      return;
   }
   memcpy(d->stream_queue + d->stream_len, packet->bytes, packet->length);
   d->stream_len += packet->length;
}

/* A local modem instance resolves itself; providers can be unloaded
 * without changing the global script or GTK property model. */
static rr_block_property_registration_t *local_modem_property_registration;
static bool local_modem_property_resolve(const char *id,void *user,rr_block_property_binding_t *out) {
   (void)user;
   rr_local_modem_entry_t entry;
   if(!modem_property_state(id,&entry)) return false;
   *out=(rr_block_property_binding_t){.provider=&rr_local_modem_property_provider};
   return true;
}
void rr_local_modem_init(void) {
   if(!local_modem_property_registration)
      local_modem_property_registration=rr_block_property_register(local_modem_property_resolve,NULL);
   if (initialized) {
      return;
   }
   initialized = true;
   /* Radio-derived corrections belong to this client session only. */
   g_atomic_int_set(&digimode_offset_ms, 0);

   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      rr_dsp_worker_init(&decoders[i].worker);
   }
   modem_inventory_scan("startup");
   rehash_token = event_on_domain_token("core.rehash", modem_inventory_rehash, NULL, "core");

   request_token = event_on_message_domain_token(RR_LOCAL_MODEM_REQUEST, request_received, NULL, "core");
   serial_input_token = event_on_message_domain_token(RR_SERCOM_SERIAL_MODEM_INPUT, serial_modem_input_received, NULL, "core");
   decode_watch_token = event_on_message_domain_token(RR_LOCAL_MODEM_DECODE, decoded_watch_received, NULL, "core");
   GSource *timer = g_timeout_source_new(20);
   g_source_set_callback(timer, poll_decoders, NULL, NULL);
   poll_id = g_source_attach(timer, rrclient_core_context());
   g_source_unref(timer);
   /* Restoration belongs to the core loop after database and PCM sources
    * have had a chance to initialize. Missing workers stay saved. */
   GSource *restore = g_timeout_source_new_seconds(5);
   g_source_set_callback(restore, modem_restore_saved, NULL, NULL);
   restore_id = g_source_attach(restore, rrclient_core_context());
   g_source_unref(restore);
}

void rr_local_modem_request(const rr_local_modem_request_t *req) {
   if (!req) {
      return;
   }
   rr_event_message_t message = {.name = RR_LOCAL_MODEM_REQUEST, .payload = req, .length = sizeof(*req)};
   event_emit_message(&message);
}

void rr_local_modem_shutdown(void) {
   rr_block_property_unregister(local_modem_property_registration);
   local_modem_property_registration=NULL;
   if (!initialized) {
      return;
   }

   if (poll_id) {
      GSource *source = g_main_context_find_source_by_id(rrclient_core_context(), poll_id);

      if (source) {
         g_source_destroy(source);
      }
   }
   poll_id = 0;
   if (restore_id) {
      GSource *source = g_main_context_find_source_by_id(rrclient_core_context(), restore_id);
      if (source) g_source_destroy(source);
      restore_id = 0;
   }

   if (rehash_token) {
      event_off_token(rehash_token);
      rehash_token = 0;
   }
   if (request_token) {
      event_off_token(request_token);
   }
   request_token = 0;
   if (decode_watch_token) {
      event_off_token(decode_watch_token);
   }
   decode_watch_token = NULL;
   if (serial_input_token) {
      event_off_token(serial_input_token);
      serial_input_token = NULL;
   }

   for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
      stop_one(i);
   }

   initialized = false;
}

bool cmd_local_modem(int argc, char **argv) {
   if (argc == 1 || (argc == 2 && (!strcasecmp(argv[1], "gui") || !strcasecmp(argv[1], "window")))) {
      const rr_frontend_ops_t *frontend = frontend_ops();

      if (frontend && frontend->show_decoders) {
         frontend->show_decoders();

         return false;
      }
      ui_print(NULL, "Decoder GUI requires GTK; use /modem list, status, start or stop in TUI");

      return false;
   }

   if (argc == 2 && !strcasecmp(argv[1], "list")) {
      struct rrclient_rx_stream streams[RR_LOCAL_MODEM_STREAMS] = {0};
      size_t n = audio_rx_streams(streams, G_N_ELEMENTS(streams));

      for (size_t i = 0; i < n && i < G_N_ELEMENTS(streams); i++) {
         ui_print(NULL, "%s (%s / %s)", streams[i].id, streams[i].server, streams[i].room);
      }

      return false;
   }

   if (argc == 2 && !strcasecmp(argv[1], "status")) {
      for (unsigned i = 0; i < RR_LOCAL_MODEM_MAX; i++) {
         decoder_t *d = &decoders[i];

         if (d->active) {
            ui_print(NULL, "#%u %s %s %s %u (drops=%llu)", i + 1, d->source, d->engine, d->option, d->value, (unsigned long long)d->drops);
         }
      }

      return false;
   }

   if (argc >= 3 && !strcasecmp(argv[1], "stop")) {
      unsigned id = (unsigned)atoi(argv[2]);

      if (id < 1 || id > RR_LOCAL_MODEM_MAX) {
         return true;
      }
      stop_one(id - 1);
      modem_forget_slot(id);

      return false;
   }

   if (argc >= 4 && argc <= 7 && !strcasecmp(argv[1], "start")) {
      rr_local_modem_request_t req = {.action = RR_LOCAL_MODEM_START};
      req.slot = argc >= 7 ? (unsigned)atoi(argv[6]) : 0;
      g_strlcpy(req.engine, argv[2], sizeof(req.engine));
      g_strlcpy(req.source, argv[3], sizeof(req.source));
      /* CLI and GTK share worker-validated defaults. The request ABI stays
       * unchanged: one mode string and one numeric worker parameter. */
      const rr_modem_ui_descriptor_t *descriptor = rr_modem_ui_find(req.engine);
      g_strlcpy(req.option, argc >= 5 ? argv[4] :
                rr_modem_ui_default_mode(descriptor), sizeof(req.option));
      req.value = argc >= 6 ? (unsigned)atoi(argv[5]) :
                  rr_modem_ui_default_value(descriptor);

      return !start_one(&req);
   }
   ui_print(NULL, "Usage: /modem [gui] | list | status | stop <slot> | start "
                  "<psk|olivia|ft8|sstv|wefax|hell|mfsk|navtex|amtor|domino|thor|cw|time|throb|ifkp|fsq|rsid|pi4|contestia|aprs|multimon|rtty> <stream> "
                  "[mode|tones] [carrier|bandwidth] [slot]");

   return true;
}
