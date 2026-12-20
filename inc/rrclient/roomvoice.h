// SPDX-License-Identifier: GPL-2.0-only
/* Independent compressed room voice. Neither capture nor playback asserts rig PTT. */
#ifndef RRCLIENT_ROOMVOICE_H
#define RRCLIENT_ROOMVOICE_H
#include <stddef.h>
#include <stdbool.h>
#define RR_ROOMVOICE_STATUS_UI_EVENT "client.ui.roomvoice.status"
typedef struct {
   char profile[512], room[128], codec[5];
   unsigned speakers;
   unsigned sample_rate;
   bool joined, keyed;
} rr_roomvoice_status_ui_t;
void rrclient_roomvoice_init(void);
void rrclient_roomvoice_capture(const void *pcm, size_t bytes);
void rrclient_roomvoice_capture_rate(const void *pcm, size_t bytes, unsigned sample_rate);
/* Only PCM delivered through the selected room's explicit TX graph sink. */
void rrclient_roomvoice_capture_room(const char *room, const void *pcm,
                                     size_t bytes, unsigned sample_rate);
bool rrclient_roomvoice_hq_capture_needed(void);
bool rrclient_roomvoice_hq_capable(void);
bool rrclient_roomvoice_opus_available(void);
/* Local hard mute closes microphone capture independently of server PTT. */
bool rrclient_roomvoice_local_muted(void);
/* Asserted only while this client is actively sending microphone audio to
 * a voice channel. Never means hardware rig PTT. */
bool rrclient_roomvoice_talking(void);
/* Local PTT request is separate from server-authorized TALKING and rig PTT.
 * Only a connected Boolean chat.room/PTT control may arm room capture. */
void rrclient_roomvoice_set_ptt_requested(bool active);
bool rrclient_roomvoice_ptt_requested(void);
/* Recalculate voice capture permission after its graph input changes. */
void rrclient_roomvoice_capture_routing_changed(void);
void rrclient_roomvoice_set_local_mute(bool muted);
#endif
