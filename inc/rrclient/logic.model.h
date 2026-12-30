/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_LOGIC_MODEL_H
#define RRCLIENT_LOGIC_MODEL_H
#include <stdbool.h>
#include <stdint.h>
#include <glib.h>
#include <rrclient/control.graph.h>
#include <rrpb/logic.signal.h>
#include <librustyaxe/patchbay.pages.h>
#include <librustyui/action.h>
#define MAX_UI_GATES RR_CONTROL_MAX_GATES
#define MAX_UI_WIRES RR_CONTROL_MAX_WIRES
typedef struct {
   char id[RR_CONTROL_NAME_LEN];
   rr_gate_kind_t kind;
   unsigned inputs;
   gboolean constant, level; /* Constant nodes are ordinary reusable sources. */
   double x, y;
   double width, height;                  /* Custom note size; 0 retains legacy graph geometry. */
   gboolean sign, note;                   /* Notes are persistent signs without signal pins. */
   gboolean timer;                        /* Timer is a control source, never a gate or PTT sink. */
   gboolean slew; /* Stateful control-voltage limiter; not a Boolean gate. */
   char pcm_source[64]; /* Optional typed DATA IN on this same logic gate. */
   double slew_rise_ms, slew_fall_ms; /* Persisted property values. */

   guint timer_mode;                      /* 0 duration, 1 delay, 2 repeat, 3 daily, 4 dawn, 5 dusk, 6 greyline */
   gboolean timer_solar_dawn;             /* Legacy single-edge timer selection. */
   guint timer_on_event, timer_off_event; /* 0 civil dusk, 1 civil dawn, 2 greyline dusk, 3 greyline dawn */
   gint timer_on_offset_seconds, timer_off_offset_seconds;
   gboolean timer_solar_level; /* Running ON/OFF state, never persisted as permission. */
   guint timer_ms;
   /* 0 EVENT, 1 timed CV, 2 held CV. Independent of timer interval. */
   guint timer_output_mode;
   guint64 timer_pulse_ms;
   gint64 timer_pulse_deadline_us;
   gint64 timer_solar_deadline_us[2];
   guint timer_solar_pulse_source[2]; /* Ephemeral dusk/dawn expirations. */
   guint timer_seconds_of_day;
   guint timer_source; /* Ephemeral GLib source; never persisted. */
   guint timer_pulse_source;
   gint64 timer_last_day;
   gint64 timer_last_solar_event;
   gint64 timer_last_observed_unix;
   gboolean timer_location_set;
   double timer_latitude, timer_longitude;
   gint timer_offset_seconds;
   char label[1024];
   char off_label[1024]; /* Boolean LOW display; empty preserves legacy same-text signs. */
   uint32_t color; /* ON background, legacy key */
   uint32_t on_fg, off_fg, off_bg;
   gboolean border;
   char font[96];
} gate_view_t;
typedef struct {
   char from[RR_CONTROL_NAME_LEN], to[RR_CONTROL_NAME_LEN];
   unsigned pin;
} wire_view_t;

extern gate_view_t rr_logic_blocks[MAX_UI_GATES];
extern wire_view_t rr_logic_wires[MAX_UI_WIRES];
extern unsigned rr_logic_block_count, rr_logic_wire_count;
extern rr_control_graph_t *rr_logic_model;
void rr_logic_model_init(void);
/* Rescan installed immutable generations and atomically replace the logic
 * module under the published graph's callback lock. Must run on the owner
 * thread, never in a PCM callback. An error is returned with g_malloc. */
bool rr_logic_module_reload(char **error);
/* Thread-safe UI entry: queue reload on core, then retry after TX release. */
bool rr_logic_module_reload_request(void);
/* Generation-pinned typed execution for the existing gate.N instances.
 * The caller owns per-instance fade state; missing modules fail closed. */
bool rr_logic_signal_process(const char *gate_id,
    const rrpb_logic_signal_input *in, rrpb_logic_signal_output *out,
    rrpb_logic_signal_ramp *ramp, uint32_t fade_frames);
/* Core-cached control state, no graph reads on PCM callbacks. */
bool rr_logic_signal_process_level(bool valid, bool high,
    const rrpb_logic_signal_input *in, rrpb_logic_signal_output *out,
    rrpb_logic_signal_ramp *ramp, uint32_t fade_frames);
/* Borrowed owner-thread-only action registry. GTK uses macro events instead. */
rrui_actions_t *rr_logic_actions(void);
void rr_logic_macro_register_events(void);
gate_view_t *rr_logic_find(const char *id);
void rr_logic_save(void);
gboolean rr_logic_connect(const char *src, const char *dst, unsigned pin, gboolean save);
/* Persistent PCM input subscription. Empty source disconnects DATA IN. */
gboolean rr_logic_gate_pcm_bind(const char *gate_id, const char *source);
gboolean rr_logic_disconnect_index(unsigned i);
gboolean rr_logic_remove(const char *id);
gate_view_t *rr_logic_add(rr_gate_kind_t kind, unsigned inputs, bool constant, bool level);
gate_view_t *rr_logic_add_sign(const char *label, uint32_t color);
gate_view_t *rr_logic_add_note(const char *label);
gate_view_t *rr_logic_add_timer(unsigned mode, guint milliseconds, unsigned seconds_of_day);
/* Native patchbay slew limiter, one CV input and one CV output. */
gate_view_t *rr_logic_add_slew(void);
gboolean rr_logic_slew_timings(const char *id,double rise_ms,double fall_ms);

gboolean rr_logic_timer_configure(const char *id, unsigned mode, guint milliseconds, unsigned seconds_of_day);
gboolean rr_logic_timer_pulse_width(const char *id, guint64 pulse_ms);
gboolean rr_logic_timer_output_configure(const char *id, guint mode, guint64 pulse_ms);
gboolean rr_logic_timer_reset(const char *id);
gboolean rr_logic_timer_start(const char *id);
gboolean rr_logic_timer_solar_edge(const char *id, gboolean dawn);
gboolean rr_logic_timer_solar_pair(const char *id, unsigned on_event, gint on_offset_seconds, unsigned off_event, gint off_offset_seconds);
gboolean rr_logic_timer_solar_configure(const char *id, gboolean location_set, double latitude, double longitude, gint offset_seconds);
gboolean rr_logic_timer_stop(const char *id);
/* Called on the scheduler main context; never from an audio worker. */
void rr_logic_timer_set_notify(void (*notify)(void *), void *user);
gboolean rr_logic_note_set_text(const char *id, const char *text);
gboolean rr_logic_note_resize(const char *id, double width, double height);
gboolean rr_logic_sign_configure(const char *id, const char *label, uint32_t color);
gboolean rr_logic_sign_texts(const char *id, const char *on_text, const char *off_text);
gboolean rr_logic_sign_style(const char *id, const char *label, uint32_t on_fg, uint32_t on_bg, uint32_t off_fg, uint32_t off_bg, const char *font,
                             gboolean border);
gboolean rr_logic_sign_state(const char *id, bool *valid, bool *high);
gboolean rr_logic_configure(const char *id, rr_gate_kind_t kind, unsigned inputs);
gboolean rr_logic_constant_set(const char *id, gboolean level);
gboolean rr_logic_output(const char *name, bool *valid, bool *high);
/* Runtime CV evaluation uses the committed topology, not GTK-owned state. */
gboolean rr_logic_output_voltage(const char *name, bool *valid, double *volts);
void rr_logic_signal(const char *name, bool valid, bool high);
void rr_logic_signal_voltage(const char *name, bool valid, double volts);
void rr_logic_reset_sources(void);
/* Stable page identity/metadata. A move that would leave a cross-page
 * physical cable is rejected; use a paired trunk before moving it. */
size_t rr_logic_page_count(void);
gboolean rr_logic_page_at(size_t index, rr_page_info_t *out);
gboolean rr_logic_page_add(const char *name, const char *description, uint32_t *id);
gboolean rr_logic_page_update(uint32_t id, const char *name, const char *description);
gboolean rr_logic_pages_reorder(const uint32_t *ids, size_t count);
gboolean rr_logic_page_remove(uint32_t id);
uint32_t rr_logic_page_of(const char *node);
gboolean rr_logic_page_move(const char *node, uint32_t id);
gboolean rr_logic_page_move_many(const char *const *nodes, size_t count, uint32_t id);
gchar *rr_logic_export(void);
gboolean rr_logic_import(const char *serialized);
#endif
