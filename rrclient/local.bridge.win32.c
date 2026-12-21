/* SPDX-License-Identifier: GPL-2.0-only
 * Client-only Win64 build: local rrbridge/Kiwi subprocess transport still
 * needs a native Windows IPC and rrbridge.exe port. Never present a fake
 * connected receiver, PCM source, or tune success. Remote SDRs through
 * rrserver/rrprotocol remain fully available.
 */
#ifdef _WIN32
#include <rrclient/local.bridge.h>
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <string.h>
#include <stdint.h>

static bool bridge_unavailable(void) {
   const char *reason = "Direct local SDR/rrbridge is not built for Win64 yet; connect through an rrserver SDR room.";
   Log(LOG_WARN, "win64.local-bridge", "%s", reason);
   event_emit("client.receiver-directory.failed", NULL, reason);
   return false;
}
size_t rrclient_local_bridge_stats_snapshot(rr_local_bridge_stats_t *out, size_t n) { (void)out; (void)n; return 0; }
void rrclient_local_bridge_traffic(uint64_t *rx, uint64_t *tx) {
   if (rx) *rx = 0;
   if (tx) *tx = 0;
}
int64_t rrclient_local_bridge_ui_unreachable_until(const char *url) { (void)url; return 0; }
bool rrclient_local_bridge_ui_failed(const char *url) { (void)url; return false; }
bool rrclient_local_bridge_ui_expire_failures(void) { return false; }
bool rrclient_local_bridge_ui_state(rr_local_bridge_ui_state_t *out) {
   if (out) memset(out, 0, sizeof(*out));
   return false;
}
bool rrclient_local_bridge_ui_state_vfo(char vfo, rr_local_bridge_ui_state_t *out) {
   if (out) {
      memset(out, 0, sizeof(*out));
      out->vfo = vfo;
   }
   return false;
}
bool rrclient_local_bridge_ui_connected(const char *url) { (void)url; return false; }
bool rrclient_local_bridge_ui_connecting(const char *url) { (void)url; return false; }
bool rrclient_local_bridge_ui_reconnecting(const char *url) { (void)url; return false; }
bool rrclient_local_bridge_request_waterfall_vfo(char vfo, bool enabled, unsigned zoom, uint64_t center_hz) {
   (void)vfo; (void)enabled; (void)zoom; (void)center_hz; return false;
}
bool rrclient_local_bridge_request_waterfall(bool enabled, unsigned zoom, uint64_t center_hz) {
   return rrclient_local_bridge_request_waterfall_vfo(0, enabled, zoom, center_hz);
}
bool rrclient_local_bridge_select_vfo(char vfo) { (void)vfo; return false; }
bool rrclient_local_bridge_request_tune(rr_local_tune_kind_t kind, char vfo, uint64_t hz, const char *value) {
   (void)kind; (void)vfo; (void)hz; (void)value; return bridge_unavailable();
}
void rrclient_local_bridge_controls_init(void) {}
bool rrclient_local_bridge_connected(const char *url) { (void)url; return false; }
bool rrclient_local_bridge_waterfall_caps(unsigned *min_zoom, unsigned *max_zoom) {
   if (min_zoom) *min_zoom = 0;
   if (max_zoom) *max_zoom = 0;
   return false;
}
bool rrclient_local_bridge_waterfall_at(bool enabled, unsigned zoom, uint64_t center_hz) {
   (void)enabled; (void)zoom; (void)center_hz; return false;
}
bool rrclient_local_bridge_waterfall(bool enabled, unsigned zoom) {
   return rrclient_local_bridge_waterfall_at(enabled, zoom, 0);
}
bool rrclient_local_bridge_active(void) { return false; }
bool rrclient_local_bridge_state_vfo(char vfo, uint64_t *hz, const char **mode) {
   (void)vfo;
   if (hz) *hz = 0;
   if (mode) *mode = NULL;
   return false;
}
bool rrclient_local_bridge_state(uint64_t *hz, const char **mode) {
   return rrclient_local_bridge_state_vfo('A', hz, mode);
}
bool rrclient_local_bridge_tune_vfo(char vfo, uint64_t hz, const char *mode) {
   (void)vfo; (void)hz; (void)mode; return bridge_unavailable();
}
bool rrclient_local_bridge_tune(uint64_t hz, const char *mode) {
   return rrclient_local_bridge_tune_vfo('A', hz, mode);
}
bool rrclient_local_bridge_set_frequency(char vfo, uint64_t hz) {
   (void)vfo; (void)hz; return bridge_unavailable();
}
bool rrclient_local_bridge_mode_supported(char vfo, const char *mode) { (void)vfo; (void)mode; return false; }
bool rrclient_local_bridge_set_mode(char vfo, const char *mode) { (void)vfo; (void)mode; return bridge_unavailable(); }
bool rrclient_local_bridge_set_width(char vfo, const char *width) { (void)vfo; (void)width; return bridge_unavailable(); }
bool rrclient_local_bridge_command(const char *line) { (void)line; return false; }
bool rrclient_local_bridge_cli(int argc, char **argv) { (void)argc; (void)argv; return false; }
uint32_t rrclient_local_bridge_stream_sample_rate(const char *stream_id) { (void)stream_id; return 0; }
size_t rrclient_local_bridge_streams(char ids[][64], char vfos[], size_t capacity) {
   (void)ids; (void)vfos; (void)capacity; return 0;
}
void rrclient_local_bridge_disconnect_url(const char *url) { (void)url; }
void rrclient_local_bridge_disconnect(void) {}
bool rrclient_local_bridge_gps_active(void) { return false; }
bool rrclient_local_bridge_connect_driver(const char *url, const char *driver) {
   (void)url; (void)driver; return bridge_unavailable();
}
bool rrclient_local_bridge_connect(const char *url) {
   return rrclient_local_bridge_connect_driver(url, "kiwi");
}
bool rrclient_local_bridge_kiwi_tune_or_random(uint64_t hz, const char *mode) {
   (void)hz; (void)mode; return bridge_unavailable();
}
#endif
