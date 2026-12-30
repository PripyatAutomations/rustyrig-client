// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_CONTROL_GRAPH_H
#define RRCLIENT_GTK_CONTROL_GRAPH_H
/* Common datum for gate DATA jack drawing, hit-testing and wire ends. */
#define RR_GTK_LOGIC_DATA_PORT_BOTTOM_INSET 22.
#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdint.h>
typedef gboolean (*rr_logic_source_position_cb)(const char *id, double *x, double *y, gpointer user);
typedef void (*rr_logic_sink_attach_cb)(const char *id, gpointer user);
void rr_logic_canvas_init(rr_logic_source_position_cb position, rr_logic_sink_attach_cb attach, gpointer user);
void rr_logic_canvas_add(GtkWidget *parent);
/* Display one logic-graph page without modifying the underlying evaluator. */
void rr_logic_canvas_set_page(uint32_t page);
uint32_t rr_logic_canvas_get_page(void);
void rr_logic_canvas_add_constant(gboolean high);
void rr_logic_canvas_add_timer(unsigned mode);
void rr_logic_canvas_add_slew(void);
void rr_logic_canvas_add_sign(void);
void rr_logic_canvas_add_text(void);
void rr_logic_canvas_add_note(void);
void rr_logic_canvas_add_kind(unsigned kind);
/* One-shot placement consumed by the next Add operation. */
void rr_logic_canvas_place_next(double x, double y);
const char *rr_logic_canvas_last_created(void);
gboolean rr_logic_canvas_disconnect_at(double x, double y, GdkEventButton *event);
void rr_logic_canvas_draw(cairo_t *cr);
typedef void (*rr_logic_wire_path_cb)(const char *source, const char *destination,
                                      unsigned pin, cairo_t *cr, gpointer user);
void rr_logic_canvas_draw_observe(cairo_t *cr, rr_logic_wire_path_cb observe, gpointer user);
gboolean rr_logic_canvas_disconnect_wire(const char *source, const char *destination, unsigned pin);
void rr_logic_canvas_highlight_wires(cairo_t *cr, GHashTable *roots);
gboolean rr_logic_canvas_can_duplicate(const char *id);
gboolean rr_logic_canvas_duplicate(const char *id);
gboolean rr_logic_canvas_press(double x, double y, GdkEventButton *event);
gboolean rr_logic_canvas_note_grip_at(double x, double y);
/* Stop body movement/resize without completing a cable connection. */
gboolean rr_logic_canvas_end_block_gesture(void);
gboolean rr_logic_canvas_motion(double x, double y, guint modifiers);
gboolean rr_logic_canvas_release(double x, double y, gboolean at_onair);
gboolean rr_logic_canvas_connect_source(const char *source, double x, double y);
gboolean rr_logic_canvas_output_position(const char *name, double *x, double *y);
gboolean rr_logic_canvas_output_at(double x, double y, char *id, size_t capacity);
typedef gboolean (*rr_logic_external_output_hit_cb)(double x, double y, char out[64]);
void rr_logic_canvas_set_external_output_hit(rr_logic_external_output_hit_cb callback);
gboolean rr_logic_canvas_output(const char *name, bool *valid, bool *high);
void rr_logic_canvas_signal(const char *name, bool valid, bool high);
void rr_logic_canvas_reset_sources(void);
void rr_logic_canvas_bounds(double *width, double *height);
void rr_logic_canvas_set_snap_distance(double radius);
/* Shared Routing selection and profile infrastructure use stable block IDs. */
typedef void (*rr_logic_canvas_block_cb)(const char *id, double x, double y, double width, double height, gpointer user);
void rr_logic_canvas_foreach_block(rr_logic_canvas_block_cb cb, gpointer user);
const char *rr_logic_canvas_hit_block(double x, double y);
gboolean rr_logic_canvas_remove_block(const char *id);
gboolean rr_logic_canvas_pin_at(double x, double y);
gboolean rr_logic_canvas_move_block(const char *id, double x, double y);
void rr_logic_canvas_save_positions(void);
typedef gboolean (*rr_logic_canvas_selected_cb)(const char *id, gpointer user);
void rr_logic_canvas_set_selected_cb(rr_logic_canvas_selected_cb cb, gpointer user);
/* Versioned editable graph data, independent of GTK drawing state. */
gchar *rr_logic_canvas_export(void);
gboolean rr_logic_canvas_import(const char *serialized);

#endif
