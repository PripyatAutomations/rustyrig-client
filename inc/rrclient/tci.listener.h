/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_TCI_LISTENER_H
#define RRCLIENT_TCI_LISTENER_H
#include <stdbool.h>
/* Loopback-only TCI service bound to a numbered virtual rig.
 * Listening is explicit; no RF TX privilege is granted on connect. */
/* Virtual-rig block property. Enabled by default; permission still passes
 * through the exact bound radio and server-side PTT grant. */
bool rrclient_tci_listener_tx_enabled(unsigned slot);
bool rrclient_tci_listener_tx_set(unsigned slot,bool enabled);
bool rrclient_tci_listener_start(unsigned slot,unsigned port);
void rrclient_tci_listener_stop(unsigned slot);
void rrclient_tci_listener_shutdown(void);
bool rrclient_tci_listener_status(unsigned slot,unsigned *port);
#endif
