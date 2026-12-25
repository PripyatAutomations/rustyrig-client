// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#ifndef RRCLIENT_GTK_CATALOG_H
#define RRCLIENT_GTK_CATALOG_H
/* GTK catalog (formerly Resource Explorer) lifecycle. */
void gtk_resources_init(void);
void gtk_resources_shutdown(void);
/* Navigate to a cached graph instance; empty profile selects This Client. */
gboolean gtk_resources_focus_block(const char *profile, const char *block_id);
/* Surface acknowledged mesh server lifecycle transitions in Explorer and Log. */
void gtk_resources_server_lifecycle_result(const char *profile, const char *owner, const char *operation);
/* Read-only projection of the already received, verified resource inventory.
 * Does not issue an inventory request or touch the network. */
typedef void (*GtkCatalogSdrVisit)(const char *profile, const char *name, const char *serial, const char *model, const char *identity, const char *site_name,
                                   void *user);
void gtk_resources_foreach_sdr_device(GtkCatalogSdrVisit visit, void *user);
/* MIDI ports use the same already-authenticated server inventory cache.
 * owner is the UUID of the hardware's node, not the relay endpoint.
 * Device names are discovery-only; configure through the owner admin API. */
typedef void (*GtkCatalogMidiVisit)(const char *profile, const char *owner,
                                    const char *device, const char *name,
                                    const char *backend, void *user);
void gtk_resources_foreach_midi_device(GtkCatalogMidiVisit visit, void *user);
/* Advertised SDR rooms are existing RX resources, not upstream SDR URLs.
 * Only rooms in an authenticated, already-loaded resource inventory appear. */
typedef void (*GtkCatalogSdrRoomVisit)(const char *profile, const char *room, const char *site_name, void *user);
void gtk_resources_foreach_sdr_room(GtkCatalogSdrRoomVisit visit, void *user);
/* Authenticated global room listing. GTK thread only; each row is borrowed
 * during the callback. Profile is the connected route to the owner node.
 * IRC LIST is deliberately excluded (unbounded lists are prohibited). */
typedef void (*GtkCatalogRoomVisit)(const char *profile, const char *room,
                                    const char *site, const char *topic, const char *owner, void *user);
void gtk_resources_foreach_room(GtkCatalogRoomVisit visit, void *user);
/* Refresh missing/expired authenticated catalog inventory without opening Explorer. */
void gtk_resources_ensure_sdr_inventory(void);
#endif
