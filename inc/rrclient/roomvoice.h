// SPDX-License-Identifier: GPL-2.0-only
/* Independent compressed room voice. Neither capture nor playback asserts rig PTT. */
#ifndef RRCLIENT_ROOMVOICE_H
#define RRCLIENT_ROOMVOICE_H
#include <stddef.h>
#include <stdbool.h>
void rrclient_roomvoice_init(void);
void rrclient_roomvoice_capture(const void *pcm, size_t bytes);
bool rrclient_roomvoice_opus_available(void);
#endif
