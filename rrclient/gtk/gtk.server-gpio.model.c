/* SPDX-License-Identifier: GPL-2.0-only
 * Parse server GPIO inventory independently of GTK and admin transport. */
#include "gtk.server-gpio.model.h"
#include <librustyaxe/json.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

srvgpio_model_t srvgpio_model;

guint srvgpio_controller_index(const char *chip) {
   if (!chip || !*chip || !srvgpio_model.blocks) return G_MAXUINT;
   guint result=0;
   for (guint i=0;i<srvgpio_model.blocks->len;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      gboolean first=TRUE;
      for(guint j=0;j<i;j++) {
         const srvgpio_block_t *previous=g_ptr_array_index(srvgpio_model.blocks,j);
         if (!strcmp(b->chip,previous->chip)) { first=FALSE; break; }
      }
      if (!first) continue;
      if (!strcmp(b->chip,chip)) return result;
      result++;
   }
   return G_MAXUINT;
}
guint srvgpio_controller_count(void) {
   if (!srvgpio_model.blocks) return 0;
   guint result=0;
   for(guint i=0;i<srvgpio_model.blocks->len;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if (srvgpio_controller_index(b->chip)==result) result++;
   }
   return result;
}
const char *srvgpio_controller_chip(guint controller) {
   if(!srvgpio_model.blocks) return NULL;
   for(guint i=0;i<srvgpio_model.blocks->len;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if(srvgpio_controller_index(b->chip)==controller) return b->chip;
   }
   return NULL;
}
guint srvgpio_controller_lines(guint controller) {
   const char *chip=srvgpio_controller_chip(controller);
   guint total=0;
   for(guint i=0;chip && srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if(!strcmp(b->chip,chip)) total++;
   }
   return total;
}
const srvgpio_block_t *srvgpio_controller_line(guint controller,guint line_index) {
   const char *chip=srvgpio_controller_chip(controller);
   for(guint i=0;chip && srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
      const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if(strcmp(b->chip,chip)) continue;
      if (!line_index--) return b;
   }
   return NULL;
}
void srvgpio_controller_move(guint controller,double x,double y) {
   const char *chip=srvgpio_controller_chip(controller);
   for(guint i=0;chip && srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
      srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if(!strcmp(b->chip,chip) && !strcmp(b->source,"routing")) {
         b->x=x;b->y=y;b->moved=TRUE;
      }
   }
}
/* Source pin numbers (1/3/4) match the existing persisted Boolean
 * GPIO wire format. A disabled SET socket is not created for inputs. */
static guint gpio_line_port_count(const srvgpio_block_t *line) {
   if (!line) return 0;
   return (line->output ? 2u : 1u) +
      (!strcmp(line->klass,"relay") ? 2u : 0u);
}
guint srvgpio_controller_port_count(guint controller) {
   guint count=0;
   for(guint i=0;i<srvgpio_controller_lines(controller);i++)
      count+=gpio_line_port_count(srvgpio_controller_line(controller,i));
   return count;
}
gboolean srvgpio_controller_port_decode(guint controller,guint port,
                                        const srvgpio_block_t **line,guint *line_pin) {
   for(guint i=0;i<srvgpio_controller_lines(controller);i++) {
      const srvgpio_block_t *b=srvgpio_controller_line(controller,i);
      const guint n=gpio_line_port_count(b);
      if (port<n) {
         if (line) *line=b;
         if (line_pin) {
            if (b->output) *line_pin=port==0 ? 0u :
               port==1 ? 1u : port==2 ? 3u : 4u;
            else *line_pin=port==0 ? 1u : port==1 ? 3u : 4u;
         }
         return TRUE;
      }
      port-=n;
   }
   return FALSE;
}
guint srvgpio_controller_port_for_line(guint controller,const char *id,guint line_pin) {
   guint port=0;
   for(guint i=0;i<srvgpio_controller_lines(controller);i++) {
      const srvgpio_block_t *b=srvgpio_controller_line(controller,i);
      if (id && !strcmp(b->id,id)) {
         for(guint k=0;k<gpio_line_port_count(b);k++) {
            const srvgpio_block_t *found=NULL;
            guint native=G_MAXUINT;
            if(srvgpio_controller_port_decode(controller,port+k,&found,&native) &&
               found==b && native==line_pin) return port+k;
         }
         return G_MAXUINT;
      }
      port+=gpio_line_port_count(b);
   }
   return G_MAXUINT;
}
void srvgpio_model_ensure(void) {
   if (!srvgpio_model.chips) srvgpio_model.chips=g_ptr_array_new_with_free_func(g_free);
   if (!srvgpio_model.lines) srvgpio_model.lines=g_ptr_array_new_with_free_func(g_free);
   if (!srvgpio_model.blocks) srvgpio_model.blocks=g_ptr_array_new_with_free_func(g_free);
   if (!srvgpio_model.links) srvgpio_model.links=g_ptr_array_new_with_free_func(g_free);
}

void srvgpio_model_apply(const char *action, dict *row) {
   if (!action) return;
   srvgpio_model_ensure();
   if (!g_strcmp0(action,"begin")) {
      g_ptr_array_set_size(srvgpio_model.chips,0);
      g_ptr_array_set_size(srvgpio_model.lines,0);
      g_ptr_array_set_size(srvgpio_model.blocks,0);
      g_ptr_array_set_size(srvgpio_model.links,0);
   } else if (!g_strcmp0(action,"chip") && row) {
      srvgpio_chip_t *item=g_new0(srvgpio_chip_t,1);
      g_strlcpy(item->path,dict_get(row,"path",""),sizeof(item->path));
      g_strlcpy(item->label,dict_get(row,"label",""),sizeof(item->label));
      item->lines=(unsigned)g_ascii_strtoull(dict_get(row,"lines","0"),NULL,10);
      g_ptr_array_add(srvgpio_model.chips,item);
   } else if (!g_strcmp0(action,"line") && row) {
      srvgpio_line_t *item=g_new0(srvgpio_line_t,1);
      g_strlcpy(item->chip,dict_get(row,"chip",""),sizeof(item->chip));
      g_strlcpy(item->name,dict_get(row,"name",""),sizeof(item->name));
      g_strlcpy(item->consumer,dict_get(row,"consumer",""),sizeof(item->consumer));
      item->offset=(unsigned)g_ascii_strtoull(dict_get(row,"offset","0"),NULL,10);
      item->used=dict_get_bool(row,"used",FALSE);
      g_ptr_array_add(srvgpio_model.lines,item);
   } else if (!g_strcmp0(action,"block") && row) {
      srvgpio_block_t *item=g_new0(srvgpio_block_t,1);
      g_strlcpy(item->id,dict_get(row,"id",""),sizeof(item->id));
      g_strlcpy(item->pin_label,dict_get(row,"pin_label",item->id),sizeof(item->pin_label));
      g_strlcpy(item->chip,dict_get(row,"chip",""),sizeof(item->chip));
      g_strlcpy(item->klass,dict_get(row,"device_class","gpio"),sizeof(item->klass));
      g_strlcpy(item->source,dict_get(row,"source",""),sizeof(item->source));
      g_strlcpy(item->owner,dict_get(row,"owner",""),sizeof(item->owner));
      item->offset=(unsigned)g_ascii_strtoull(dict_get(row,"offset","0"),NULL,10);
      item->bias=(unsigned)g_ascii_strtoull(dict_get(row,"bias","0"),NULL,10);
      item->x=g_ascii_strtod(dict_get(row,"x","120"),NULL);
      item->y=g_ascii_strtod(dict_get(row,"y","200"),NULL);
      if (!isfinite(item->x) || !isfinite(item->y)) {
         item->x=120.;
         item->y=200.;
      }
      item->output=dict_get_bool(row,"output",FALSE);
      item->active_low=dict_get_bool(row,"active_low",FALSE);
      item->safe=dict_get_bool(row,"safe",FALSE);
      item->online=dict_get_bool(row,"online",FALSE);
      item->observed=dict_get_bool(row,"observed",FALSE);
      item->fault=dict_get_bool(row,"fault",FALSE);
      item->value=atoi(dict_get(row,"value","-1"));
      g_ptr_array_add(srvgpio_model.blocks,item);
   } else if (!g_strcmp0(action,"state") && row) {
      const char *id=dict_get(row,"id","");
      for (guint i=0; i<srvgpio_model.blocks->len; i++) {
         srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
         if (strcmp(id,b->id)) continue;
         b->online=dict_get_bool(row,"online",FALSE);
         b->observed=dict_get_bool(row,"observed",FALSE);
         b->fault=dict_get_bool(row,"fault",FALSE);
         b->value=atoi(dict_get(row,"value","-1"));
         break;
      }

   } else if (!g_strcmp0(action,"link") && row) {
      srvgpio_link_t *l=g_new0(srvgpio_link_t,1);
      g_strlcpy(l->source,dict_get(row,"source",""),sizeof(l->source));
      g_strlcpy(l->target,dict_get(row,"target",""),sizeof(l->target));
      l->pin=(unsigned)g_ascii_strtoull(dict_get(row,"source_pin","1"),NULL,10);
      g_ptr_array_add(srvgpio_model.links,l);
   }
}
