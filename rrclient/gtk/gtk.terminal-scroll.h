/* SPDX-License-Identifier: GPL-2.0-only
 * Shared GTK3 terminal scrollback keys for serial, modem and decoder views.
 * Hook only read-only output widgets, never command/TX entry fields. */
#ifndef RR_GTK_TERMINAL_SCROLL_H
#define RR_GTK_TERMINAL_SCROLL_H
#include <gtk/gtk.h>

static gboolean rr_gtk_terminal_scroll_key(GtkWidget *widget,
                                            GdkEventKey *event,
                                            gpointer unused) {
   (void)unused;
   if(!event || event->type!=GDK_KEY_PRESS)return FALSE;
   /* Leave Ctrl/Alt/Super combinations to terminal/window accelerators.
    * Permit Shift+PageUp/Down, the traditional terminal shortcuts. */
   const GdkModifierType mods=event->state &
      (GDK_CONTROL_MASK|GDK_MOD1_MASK|GDK_SUPER_MASK|GDK_META_MASK);
   if(mods)return FALSE;
   GtkWidget *scroller=gtk_widget_get_ancestor(widget,GTK_TYPE_SCROLLED_WINDOW);
   if(!scroller)return FALSE;
   GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
   if(!adj)return FALSE;
   const double lower=gtk_adjustment_get_lower(adj);
   const double end=MAX(lower,gtk_adjustment_get_upper(adj)-
                                gtk_adjustment_get_page_size(adj));
   const double current=gtk_adjustment_get_value(adj);
   double target;
   switch(event->keyval) {
      case GDK_KEY_Home:
      case GDK_KEY_KP_Home:
         target=lower;break;
      case GDK_KEY_End:
      case GDK_KEY_KP_End:
         target=end;break;
      case GDK_KEY_Page_Up:
      case GDK_KEY_KP_Page_Up:
         target=current-MAX(1.,gtk_adjustment_get_page_increment(adj));break;
      case GDK_KEY_Page_Down:
      case GDK_KEY_KP_Page_Down:
         target=current+MAX(1.,gtk_adjustment_get_page_increment(adj));break;
      default:
         return FALSE;
   }
   gtk_adjustment_set_value(adj,CLAMP(target,lower,end));
   return TRUE;
}
#endif
