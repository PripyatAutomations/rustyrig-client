/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared two-phase block placement gesture for Routing and SrvRouting.
 * Providers own creation, live preview and rollback; this controller owns
 * mouse/key semantics and guarantees exactly one terminal callback. */
#ifndef RRCLIENT_GTK_BLOCK_PLACEMENT_H
#define RRCLIENT_GTK_BLOCK_PLACEMENT_H
#include <gtk/gtk.h>
#include <math.h>
#include "gtk.mdi-dialog.h"

typedef void (*rr_gtk_block_place_move_fn)(gpointer owner, double canvas_x, double canvas_y);
typedef void (*rr_gtk_block_place_finish_fn)(gpointer owner, gboolean cancel);

typedef struct {
   GtkWidget *canvas;
   gpointer owner;
   rr_gtk_block_place_move_fn move;
   rr_gtk_block_place_finish_fn finish;
   gboolean active;
   gboolean layout_only;
   gboolean confirming;
   gboolean pressed;
   gboolean dragged;
   double press_x, press_y;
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
   place->confirming = FALSE;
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
   if (place->confirming) {
      return TRUE;
   }
   if (place->move) place->move(place->owner, x, y);
   if (GTK_IS_WIDGET(place->canvas)) gtk_widget_queue_draw(place->canvas);
   return TRUE;
}
/* Drag is never a placement gesture. Commit only when left press and
 * release occurred with no movement, and do not swallow pan gestures. */
static inline void rr_gtk_block_placement_pointer_move(
   rr_gtk_block_placement_t *place, double x, double y) {
   if (!rr_gtk_block_placement_active(place) || !place->pressed) return;
   if (hypot(x-place->press_x, y-place->press_y) > 5.)
      place->dragged=TRUE;
}
static inline gboolean rr_gtk_block_placement_button(rr_gtk_block_placement_t *place,
   const GdkEventButton *event) {
   if (!rr_gtk_block_placement_active(place)) return FALSE;
   /* MMB/Alt-left pan is owned by the normal viewport controller.
    * In particular, a release with Alt held must disarm any preceding
    * plain-left press: otherwise it could commit a block accidentally
    * after the viewport gesture has finished. */
   if (event->button == GDK_BUTTON_MIDDLE) return FALSE;
   if (event->button == GDK_BUTTON_PRIMARY &&
       (event->state & GDK_MOD1_MASK)) {
      place->pressed = FALSE;
      place->dragged = FALSE;
      return FALSE;
   }
   if (place->confirming) return TRUE;
   if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_SECONDARY) {
      rr_gtk_block_placement_end(place, TRUE);
   } else if (event->button == GDK_BUTTON_PRIMARY) {
      if (event->type == GDK_BUTTON_PRESS) {
         place->pressed=TRUE;
         place->dragged=FALSE;
         place->press_x=event->x;
         place->press_y=event->y;
      } else if (event->type == GDK_BUTTON_RELEASE && place->pressed) {
         rr_gtk_block_placement_pointer_move(place,event->x,event->y);
         const gboolean commit=!place->dragged;
         place->pressed=FALSE;
         place->dragged=FALSE;
         if (commit) rr_gtk_block_placement_end(place,FALSE);
      }
   }
   return TRUE;
}
static inline gboolean rr_gtk_block_placement_key(rr_gtk_block_placement_t *place,
   const GdkEventKey *event) {
   if (!rr_gtk_block_placement_active(place) || event->keyval != GDK_KEY_Escape) {
      return FALSE;
   }
   if (place->confirming) {
      return TRUE;
   }
   if (place->layout_only) {
      rr_gtk_block_placement_end(place, TRUE);
      return TRUE;
   }
   GtkWidget *canvas = g_object_ref(place->canvas);
   GtkWidget *parent = gtk_widget_get_toplevel(canvas);
   GtkWidget *dialog = gtk_message_dialog_new(GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING,
      GTK_BUTTONS_NONE, "Cancel block creation?");
   gtk_window_set_title(GTK_WINDOW(dialog), "Cancel block creation");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
      "The new block will be deleted. You can also keep it and continue placing it.");
   gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Keep placing", GTK_RESPONSE_CANCEL,
                          "_Delete block", GTK_RESPONSE_ACCEPT, NULL);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
   place->confirming = TRUE;
   const gint response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), canvas);
   gtk_widget_destroy(dialog);
   if (place->active && place->confirming && place->canvas == canvas) {
      place->confirming = FALSE;
      if (response == GTK_RESPONSE_ACCEPT) {
         rr_gtk_block_placement_end(place, TRUE);
      } else if (gtk_widget_get_mapped(canvas)) {
         gtk_widget_grab_focus(canvas);
      }
   }
   g_object_unref(canvas);
   return TRUE;
}
#endif
