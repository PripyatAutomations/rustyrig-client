/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_TCI_CLIENT_H
#define RRCLIENT_TCI_CLIENT_H
#include <stdbool.h>
#include <stddef.h>
/* Outgoing TCI connection associated with exactly one local VRig identity.
 * Its WebSocket does not create audio/PCM routes or transmit privileges. */
bool rrclient_tci_client_config_get(unsigned slot,char *url,size_t cap);
bool rrclient_tci_client_config_set(unsigned slot,const char *url);
bool rrclient_tci_client_apply(unsigned slot);
bool rrclient_tci_client_connect(unsigned slot,const char *url);
void rrclient_tci_client_disconnect(unsigned slot);
void rrclient_tci_client_shutdown(void);
bool rrclient_tci_client_status(unsigned slot,char *url,size_t cap,
                                bool *connected);
bool rrclient_tci_client_send(unsigned slot,const char *command);
#endif
