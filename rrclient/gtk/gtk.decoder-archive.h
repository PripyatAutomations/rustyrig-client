/* SPDX-License-Identifier: GPL-2.0-only
 * Internal decoded-image and text archive interface, GTK-neutral metadata. */
#ifndef RRCLIENT_GTK_DECODER_ARCHIVE_H
#define RRCLIENT_GTK_DECODER_ARCHIVE_H
#include <glib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librustyrig/audio.graph.h>
#include <rrclient/local.modem.h>
typedef struct {
   char source[64], mode[32], grid[16], site[64], receiver_url[512];
   guint64 frequency_hz;
   guint32 origin_candidates;
   rr_ag_origin_status_t origin_status;
} decode_image_origin_t;

const rr_audio_graph_snapshot_t *decoder_archive_current_graph(void);
gchar *decode_field(const char *json, const char *key);
void decoder_image_origin_capture(decode_image_origin_t *origin, const rr_local_modem_decode_t *d, const char *submode);
void decoder_archive_image(const char *mode, const GdkPixbuf *pix, const decode_image_origin_t *origin);
void decoder_archive_text_event(const rr_local_modem_decode_t *d, const char *decoded_text);
#endif
