/* SPDX-License-Identifier: GPL-2.0-only
 * USB RTL-SDR DDC slices currently require the Unix SEQPACKET rrsdr
 * subprocess. Do not fake a local RF source on native Windows; remote
 * SDR rooms, decoded audio and spectrum from rrserver remain supported.
 */
#ifdef _WIN32
#include <rrclient/sdr.local.h>
#include <librustyaxe/core.h>
#include <string.h>

static bool local_usb_unavailable(void) {
   Log(LOG_WARN, "win64.sdr", "Local USB SDR needs a native rrsdr worker and IPC backend; use an rrserver SDR room for Win64.");
   return false;
}
bool rrclient_sdr_local_slice_remove(const char *name) { (void)name; return false; }
void rrclient_sdr_local_waterfall_enable(bool enable) { (void)enable; }
void rrclient_sdr_local_stop(void) {}
bool rrclient_sdr_local_running(void) { return false; }
const char *rrclient_sdr_local_serial(void) { return NULL; }
const char *rrclient_sdr_local_source(void) { return NULL; }
size_t rrclient_sdr_local_slices(char (*sources)[64], size_t capacity) { (void)sources; (void)capacity; return 0; }
bool rrclient_sdr_local_server_running(void) { return false; }
const char *rrclient_sdr_local_server_profile(void) { return NULL; }
bool rrclient_sdr_local_start(const char *serial, uint32_t center_hz) {
   (void)serial; (void)center_hz; return local_usb_unavailable();
}
bool rrclient_sdr_local_slice_add(const char *name, uint32_t tune_hz, const char *mode) {
   (void)name; (void)tune_hz; (void)mode; return local_usb_unavailable();
}
bool rrclient_sdr_local_slice_tune(const char *name, uint32_t tune_hz, const char *mode) {
   (void)name; (void)tune_hz; (void)mode; return local_usb_unavailable();
}
bool rrclient_sdr_local_slice_state(const char *name, uint32_t *center_hz, uint32_t *tune_hz, char mode[8]) {
   (void)name;
   if (center_hz) *center_hz = 0;
   if (tune_hz) *tune_hz = 0;
   if (mode) mode[0] = 0;
   return false;
}
bool rrclient_sdr_local_open(const char *serial, uint32_t center_hz, uint32_t tune_hz, const char *mode) {
   (void)serial; (void)center_hz; (void)tune_hz; (void)mode; return local_usb_unavailable();
}
bool rrclient_sdr_local_cli(int argc, char **args) { (void)argc; (void)args; return false; }
#endif
