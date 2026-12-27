// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <gtk/gtk.h>
#include "../gtk/gtk.block-placement.h"

typedef struct {
   int previews, commits, cancels;
   double x, y;
} fixture_t;
static void preview(gpointer user, double x, double y) {
   fixture_t *f = user;
   f->previews++;
   f->x = x;
   f->y = y;
}
static void done(gpointer user, gboolean cancel) {
   fixture_t *f = user;
   if (cancel) f->cancels++;
   else f->commits++;
}
int main(int argc, char **argv) {
   assert(gtk_init_check(&argc, &argv));
   GtkWidget *canvas = gtk_drawing_area_new();
   gtk_widget_set_can_focus(canvas, TRUE);
   fixture_t f = {0};
   rr_gtk_block_placement_t placement = {0};
   rr_gtk_block_placement_begin(&placement, canvas, &f, preview, done);
   assert(rr_gtk_block_placement_active(&placement));
   assert(rr_gtk_block_placement_motion(&placement, 123., 456.));
   assert(f.previews == 1 && f.x == 123. && f.y == 456.);
   GdkEventButton release = {.type = GDK_BUTTON_RELEASE, .button = GDK_BUTTON_PRIMARY, .x=25., .y=35.};
   assert(rr_gtk_block_placement_button(&placement, &release));
   assert(rr_gtk_block_placement_active(&placement));
   GdkEventButton press = {.type = GDK_BUTTON_PRESS, .button = GDK_BUTTON_PRIMARY, .x=25., .y=35.};
   assert(rr_gtk_block_placement_button(&placement, &press));
   assert(rr_gtk_block_placement_active(&placement));
   rr_gtk_block_placement_pointer_move(&placement,80.,100.);
   assert(rr_gtk_block_placement_button(&placement, &release));
   assert(rr_gtk_block_placement_active(&placement)); /* Drag must not drop. */
   assert(f.commits==0);
   assert(rr_gtk_block_placement_button(&placement, &press));
   assert(rr_gtk_block_placement_button(&placement, &release));
   assert(!rr_gtk_block_placement_active(&placement));
   assert(f.commits == 1 && f.cancels == 0);
   assert(!rr_gtk_block_placement_button(&placement, &press));
   rr_gtk_block_placement_begin(&placement, canvas, &f, preview, done);
   GdkEventButton pan={.type=GDK_BUTTON_PRESS,.button=GDK_BUTTON_MIDDLE};
   GdkEventButton alt={.type=GDK_BUTTON_PRESS,.button=GDK_BUTTON_PRIMARY,.state=GDK_MOD1_MASK};
   assert(!rr_gtk_block_placement_button(&placement,&pan));
   assert(!rr_gtk_block_placement_button(&placement,&alt));
   assert(rr_gtk_block_placement_active(&placement));
   GdkEventKey escape = {.type = GDK_KEY_PRESS, .keyval = GDK_KEY_Escape};
   assert(rr_gtk_block_placement_key(&placement, &escape));
   assert(f.cancels == 1 && f.commits == 1);
   rr_gtk_block_placement_begin(&placement, canvas, &f, preview, done);
   rr_gtk_block_placement_begin(&placement, canvas, &f, preview, done);
   assert(f.cancels == 2); /* Replacing an unfinished placement cancels it. */
   GdkEventButton right = {.type = GDK_BUTTON_PRESS, .button = GDK_BUTTON_SECONDARY};
   assert(rr_gtk_block_placement_button(&placement, &right));
   assert(f.cancels == 3);
   assert(!rr_gtk_block_placement_active(&placement));
   gtk_widget_destroy(canvas);
   return 0;
}
