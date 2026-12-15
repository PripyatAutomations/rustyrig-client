/* SPDX-License-Identifier: GPL-2.0-only */
#include "gtk.server-gpio.paint.h"
#include "gtk.server-gpio.model.h"
#include <gtk/gtk.h>
#include <string.h>
#include <math.h>

/* External device front-panel symbols are presentation only. LED readings
 * indicate logical commanded/observed state, never guaranteed contact
 * continuity without a separate physical feedback input. */
static void srvgpio_led(cairo_t *cr,double x,double y,gboolean active,gboolean known,gboolean fault) {
   cairo_save(cr);
   if (fault) cairo_set_source_rgb(cr,.91,.22,.18);
   else if (!known) cairo_set_source_rgb(cr,.83,.68,.2);
   else if (active) cairo_set_source_rgb(cr,.20,.90,.35);
   else cairo_set_source_rgb(cr,.17,.22,.19);
   cairo_arc(cr,x,y,5.,0.,2.*G_PI);
   cairo_fill_preserve(cr);
   cairo_set_source_rgba(cr,1.,1.,1.,.55);
   cairo_set_line_width(cr,1.);
   cairo_stroke(cr);
   cairo_restore(cr);
}
void srvgpio_model_paint(cairo_t *cr, const rr_gtk_graph_node_t *nodes, guint graph_count, guint base) {
   guint count=srvgpio_model.blocks?srvgpio_model.blocks->len:0;
   if (!nodes || !count) return;
   for (guint i=0;i<count && base+i<graph_count;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      const rr_gtk_graph_node_t *node=&nodes[base+i];
      if (node->hidden) continue;
      const double x=node->x+100.,y=node->y+110.;
      const gboolean known=b->online && b->observed && !b->fault;
      const gboolean high=known && b->value>0;
      cairo_save(cr);
      cairo_set_source_rgba(cr,.75,.85,.91,.9);
      cairo_set_line_width(cr,2.);
      cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
      if (!strcmp(b->klass,"relay")) {
         /* Coil and changeover contact, commanded position not feedback. */
         cairo_arc(cr,x-18.,y,12.,0.,2.*G_PI);
         cairo_move_to(cr,x-6.,y);cairo_line_to(cr,x+8.,y);
         cairo_move_to(cr,x+8.,y);cairo_line_to(cr,x+32.,y+(high?-10.:10.));
         cairo_move_to(cr,x+36.,y-10.);cairo_line_to(cr,x+46.,y-10.);
         cairo_move_to(cr,x+36.,y+10.);cairo_line_to(cr,x+46.,y+10.);
      } else if (!strcmp(b->klass,"led")) {
         cairo_move_to(cr,x-18.,y-13.);cairo_line_to(cr,x+9.,y);
         cairo_line_to(cr,x-18.,y+13.);cairo_close_path(cr);
         cairo_move_to(cr,x+9.,y-15.);cairo_line_to(cr,x+9.,y+15.);
         for (int j=0;j<2;j++) {
            double shift=j*13.;
            cairo_move_to(cr,x+13.+shift,y-9.);
            cairo_line_to(cr,x+24.+shift,y-21.);
         }
      } else if (!strcmp(b->klass,"transistor") || !strcmp(b->klass,"mosfet")) {
         cairo_move_to(cr,x-18.,y);cairo_line_to(cr,x-4.,y);
         cairo_move_to(cr,x+1.,y-20.);cairo_line_to(cr,x+1.,y+20.);
         cairo_move_to(cr,x+1.,y-12.);cairo_line_to(cr,x+19.,y-24.);
         cairo_move_to(cr,x+1.,y+12.);cairo_line_to(cr,x+19.,y+24.);
         if (!strcmp(b->klass,"mosfet")) {
            cairo_move_to(cr,x-6.,y-18.);cairo_line_to(cr,x-6.,y+18.);
         } else {
            cairo_move_to(cr,x+12.,y+21.);cairo_line_to(cr,x+7.,y+13.);
            cairo_line_to(cr,x+17.,y+14.);
         }
      } else if (!strcmp(b->klass,"buzzer")) {
         cairo_rectangle(cr,x-21.,y-13.,23.,26.);
         cairo_arc(cr,x+2.,y,17.,-G_PI/3.,G_PI/3.);
         cairo_new_sub_path(cr);
         cairo_arc(cr,x+2.,y,26.,-G_PI/3.,G_PI/3.);
      } else {
         cairo_rectangle(cr,x-17.,y-15.,34.,30.);
      }
      cairo_stroke(cr);
      /* Small status LEDs near the output sockets, not large color blocks. */
      for (guint j=1;j<node->port_count;j++) {
         const rr_gtk_graph_port_t *pin=&node->ports[j];
         gboolean active=j==2?b->fault:j==4?!high:high;
         srvgpio_led(cr,node->x+RR_GTK_GRAPH_NODE_W-18.,node->y+pin->y,
                     active,j==2?TRUE:known,b->fault && j!=2);
      }
      cairo_restore(cr);
   }
}
