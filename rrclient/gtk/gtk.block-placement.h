/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared two-phase block placement gesture for Routing and SrvRouting.
 * Providers own creation, live preview and rollback; this controller owns
 * mouse/key semantics and guarantees exactly one terminal callback. */
#ifndef RRCLIENT_GTK_BLOCK_PLACEMENT_H
#define RRCLIENT_GTK_BLOCK_PLACEMENT_H
#include <gtk/gtk.h>

typedef void (*rr_gtk_block_place_move_fn)(gpointer owner, double canvas_x, double canvas_y);
typedef void (*rr_gtk_block_place_finish_fn)(gpointer owner, gboolean cancel);

typedef struct {
   GtkWidget *canvas;
   gpointer owner;
   rr_gtk_block_place_move_fn move;
   rr_gtk_block_place_finish_fn finish;
   gboolean active;
} rr_gtk_block_placement_t;

static inline gboolean rr_gtk_block_placement_active(const rr_gtk_block_placement_t *place) {
   return place && place->active;
}
static inline void rr_gtk_block_placement_end(rr_gtk_block_placement_t *place, gboolean cancel) {
   if (!rr_gtk_block_placement_active(place)) return;
   rr_gtk_block_place_finish_fn done = place->finish;
   gpointer owner = place->owner;
   GtkWidget *canvas = place->canvas;
   place->active = FALSE;
   place->finish = NULL;
   place->move = NULL;
   place->owner = NULL;
   place->canvas = NULL;
   if (done) done(owner, cancel);
   if (GTK_IS_WIDGET(canvas)) gtk_widget_queue_draw(canvas);
}
static inline void rr_gtk_block_placement_begin(rr_gtk_block_placement_t *place,
   GtkWidget *canvas, gpointer owner, rr_gtk_block_place_move_fn move,
   rr_gtk_block_place_finish_fn finish) {
   if (!place || !GTK_IS_WIDGET(canvas) || !finish) return;
   rr_gtk_block_placement_end(place, TRUE);
   *place = (rr_gtk_block_placement_t){
      .canvas = canvas, .owner = owner, .move = move, .finish = finish, .active = TRUE
   };
   gtk_widget_grab_focus(canvas);
}
static inline gboolean rr_gtk_block_placement_motion(rr_gtk_block_placement_t *place,
   double x, double y) {
   if (!rr_gtk_block_placement_active(place)) return FALSE;
   if (place->move) place->move(place->owner, x, y);
   if (GTK_IS_WIDGET(place->canvas)) gtk_widget_queue_draw(place->canvas);
   return TRUE;
}
static inline gboolean rr_gtk_block_placement_button(rr_gtk_block_placement_t *place,
   const GdkEventButton *event) {
   if (!rr_gtk_block_placement_active(place)) return FALSE;
   if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY)
      rr_gtk_block_placement_end(place, FALSE);
   else if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_SECONDARY)
      rr_gtk_block_placement_end(place, TRUE);
   return TRUE;
}
static inline gboolean rr_gtk_block_placement_key(rr_gtk_block_placement_t *place,
   const GdkEventKey *event) {
   if (!rr_gtk_block_placement_active(place) || event->keyval != GDK_KEY_Escape) return FALSE;
   rr_gtk_block_placement_end(place, TRUE);
   return TRUE;
}
#endif
