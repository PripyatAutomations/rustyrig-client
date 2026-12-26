/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_TCI_LISTENER_H
#define RRCLIENT_TCI_LISTENER_H
#include <stdbool.h>
#include <stddef.h>
/* Loopback-only TCI service bound to a numbered virtual rig.
 * Listening is explicit; no RF TX privilege is granted on connect. */
/* Virtual-rig block property. Enabled by default; permission still passes
 * through the exact bound radio and server-side PTT grant. */
bool rrclient_tci_listener_tx_enabled(unsigned slot);
bool rrclient_tci_listener_tx_set(unsigned slot,bool enabled);
typedef struct {
   bool enabled, tls;
   unsigned port;
   char bind[64];
   char cert_file[256],key_file[256];
} rrclient_tci_listener_config_t;
void rrclient_tci_listener_config_get(unsigned slot,rrclient_tci_listener_config_t *out);
bool rrclient_tci_listener_config_set(unsigned slot,const rrclient_tci_listener_config_t *config);
bool rrclient_tci_listener_apply(unsigned slot);
bool rrclient_tci_listener_start(unsigned slot,unsigned port);
bool rrclient_tci_listener_address(unsigned slot,char *address,size_t length,
                                   bool *tls,bool *connected);

void rrclient_tci_listener_stop(unsigned slot);
void rrclient_tci_listener_shutdown(void);
bool rrclient_tci_listener_status(unsigned slot,unsigned *port);
#endif
