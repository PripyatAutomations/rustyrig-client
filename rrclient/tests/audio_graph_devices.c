/* SPDX-License-Identifier: GPL-2.0-only
 * Graph device record serialization regression checks.
 *
 * Manual run:
 * cc -Iinc $(pkg-config --cflags glib-2.0) rrclient/tests/audio_graph_devices.c \
 *    $(pkg-config --libs glib-2.0) -o /tmp/audio_graph_devices_test
 * /tmp/audio_graph_devices_test
 */
#include <rrclient/audio.graph-devices.h>
#include "../gtk/gtk.audio-device-groups.h"

int main(void) {
   g_assert_cmpstr(rr_audio_group_label("none"), ==, "System Managed");
   char *document = rr_audio_graph_devices_document(
      "pulse:usb-mic;alsa://hw:2,0",
      "alsa://hw:3,0;pulse:desk-speakers");
   g_assert_nonnull(document);
   g_assert_nonnull(strstr(document, "direction=capture"));
   g_assert_nonnull(strstr(document, "direction=playback"));

   char *captures = rr_audio_graph_devices_list(document, TRUE);
   char *playbacks = rr_audio_graph_devices_list(document, FALSE);
   g_assert_cmpstr(captures, ==, "pulse:usb-mic;alsa://hw:2,0");
   g_assert_cmpstr(playbacks, ==, "alsa://hw:3,0;pulse:desk-speakers");
   g_free(captures);
   g_free(playbacks);
   g_free(document);

   document = rr_audio_graph_devices_document("none", "");
   captures = rr_audio_graph_devices_list(document, TRUE);
   playbacks = rr_audio_graph_devices_list(document, FALSE);
   g_assert_cmpstr(captures, ==, "");
   g_assert_cmpstr(playbacks, ==, "");
   g_free(captures);
   g_free(playbacks);
   g_free(document);

   captures = rr_audio_graph_devices_list("[devices]\ncount=9999\n", TRUE);
   g_assert_cmpstr(captures, ==, "");
   g_free(captures);

   captures = rr_audio_graph_devices_list("not a keyfile", TRUE);
   g_assert_cmpstr(captures, ==, "");
   g_free(captures);
   return 0;
}
