/* SPDX-License-Identifier: GPL-2.0-only */
#include "gtk.server-gpio.paint.h"
#include "gtk.server-gpio.model.h"
#include <gtk/gtk.h>
#include <math.h>

/* Chip-level GPIO graph faces already carry individual named terminals.
 * Paint a compact observed-state indicator beside every value socket;
 * never infer physical relay-contact continuity from a logical output. */
static void srvgpio_led(cairo_t *cr,double x,double y,
                        gboolean active,gboolean known,gboolean fault) {
   cairo_save(cr);
   if(fault) cairo_set_source_rgb(cr,.91,.22,.18);
   else if(!known) cairo_set_source_rgb(cr,.83,.68,.2);
   else if(active) cairo_set_source_rgb(cr,.20,.90,.35);
   else cairo_set_source_rgb(cr,.17,.22,.19);
   cairo_arc(cr,x,y,4.,0.,2.*G_PI);
   cairo_fill(cr);
   cairo_restore(cr);
}
void srvgpio_model_paint(cairo_t *cr,const rr_gtk_graph_node_t *nodes,
                         guint graph_count,guint base) {
   if(!cr || !nodes) return;
   const guint count=srvgpio_controller_count();
   for(guint controller=0;controller<count && base+controller<graph_count;controller++) {
      const rr_gtk_graph_node_t *node=&nodes[base+controller];
      if(node->hidden) continue;
      const guint n=srvgpio_controller_port_count(controller);
      for(guint port=0;port<n && port<node->port_count;port++) {
         const srvgpio_block_t *line=NULL;
         guint native=G_MAXUINT;
         if(!srvgpio_controller_port_decode(controller,port,&line,&native) ||
            native!=1 || !line) continue;
         const gboolean known=line->online && line->observed && !line->fault;
         srvgpio_led(cr,node->x+RR_GTK_GRAPH_NODE_W-15.,
                     node->y+node->ports[port].y,
                     known && line->value>0,known,line->fault);
      }
   }
}
