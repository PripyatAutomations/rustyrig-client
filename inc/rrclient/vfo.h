//
// rrclient/vfo.h
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#if !defined(__rrclient_vfo_h)
#define __rrclient_vfo_h
#include <librustyaxe/config.h>
#include <librustyaxe/event-bus.h>

// Central VFO state (rrclient/vfo.c) -- UI-agnostic, shared by TUI and GTK.
// There may be multiple VFOs, each identified by a single upper case letter
// (see librrprotocol/vfo.h: vfo_lookup(), vfo_name()).  State is stored
// per-VFO internally; all accessors take that letter as `vfo`.
// vfo_set_dict() writes it on ws.msg.cat events; vfo_update_ui() pushes the
// ACTIVE vfo (vfo_state_get_active()) to the UI; vfo_state_get_*() read it
// (TUI statusbar, etc).
extern bool vfo_set_dict(const char *vfo, dict *d);
extern bool vfo_update_ui(void);
extern const char *vfo_state_get(const char *vfo, const char *key, const char *def);
extern long vfo_state_get_long(const char *vfo, const char *key, long def);
extern bool vfo_state_get_bool(const char *vfo, const char *key, bool def);
/* Core-domain handler for targeted Channel Memories VFO snapshot reads. */
extern void rrclient_vfo_snapshot_request(const rr_event_message_t *message, void *unused);
extern void vfo_state_disconnect(void);
/* Core-only: authoritative fault state, scoped to the owning room/VFO. */
void vfo_note_ptt_fault(const char *room, char vfo, const char *reason);
bool vfo_ptt_fault(const char *room, char vfo);
extern char vfo_state_get_active(void); // single upper case letter
extern void vfo_state_set_active(const char *vfo);
/* Record a frequency setpoint actually sent to a selected rig. The object
 * model remains authoritative, but a subsequently observed CAT confirmation
 * can bridge a lagging object-property stream until its version advances.
 * Call only from the core/connection domain after a successful send. */
extern void vfo_note_tune_request(const char *profile, const char *room, const char *vfo, unsigned long hz);
#endif // __rclient_vfo_h
