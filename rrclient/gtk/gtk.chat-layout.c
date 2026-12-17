// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
#include "gtk.chat-layout.h"

/* The transcript's height-for-width (and the roster's natural height) must
 * never push the entry outside the rectangle assigned to a chat page.
 * GtkBox normally negotiates from both children's requisitions; on a narrow
 * window those requisitions can exceed the notebook's actual allocation.
 * Allocate the editor first at the bottom, then give the rest to the
 * scrollable transcript. No resize callbacks, pixel-derived size requests,
 * or reparenting of the GtkEntry are necessary. */
typedef struct { GtkBox parent; } RRBoundedChatBox;
typedef struct { GtkBoxClass parent_class; } RRBoundedChatBoxClass;
G_DEFINE_TYPE(RRBoundedChatBox, rr_bounded_chat_box, GTK_TYPE_BOX)

static GtkWidget *chat_composer(GtkWidget *widget) {
   return g_object_get_data(G_OBJECT(widget), "rr-chat-composer");
}

static void bounded_chat_heights(GtkWidget *widget, gint width,
                                 gint *minimum, gint *natural) {
   gint editor_min = 1, editor_nat = 1;
   GtkWidget *composer = chat_composer(widget);
   if (GTK_IS_WIDGET(composer) && gtk_widget_get_visible(composer)) {
      if (width < 0)
         gtk_widget_get_preferred_height(composer, &editor_min, &editor_nat);
      else
         gtk_widget_get_preferred_height_for_width(composer, MAX(1, width),
                                                   &editor_min, &editor_nat);
   }
   /* A scrolled transcript does not contribute an unbounded preferred
    * height. vexpand still fills every extra pixel offered by the workspace. */
   *minimum = MAX(1, editor_min + 1);
   *natural = MAX(*minimum, editor_nat + 96);
}

static void bounded_chat_preferred_height(GtkWidget *widget,
                                           gint *minimum, gint *natural) {
   bounded_chat_heights(widget, -1, minimum, natural);
}

static void bounded_chat_preferred_height_for_width(GtkWidget *widget, gint width,
                                                     gint *minimum, gint *natural) {
   bounded_chat_heights(widget, width, minimum, natural);
}

static void bounded_chat_preferred_width(GtkWidget *widget,
                                          gint *minimum, gint *natural) {
   GTK_WIDGET_CLASS(rr_bounded_chat_box_parent_class)->get_preferred_width(
      widget, minimum, natural);
   *minimum = MIN(*minimum, 1);
}

static void bounded_chat_preferred_width_for_height(GtkWidget *widget, gint height,
                                                     gint *minimum, gint *natural) {
   GtkWidgetClass *parent = GTK_WIDGET_CLASS(rr_bounded_chat_box_parent_class);
   if (parent->get_preferred_width_for_height)
      parent->get_preferred_width_for_height(widget, height, minimum, natural);
   else
      parent->get_preferred_width(widget, minimum, natural);
   *minimum = MIN(*minimum, 1);
}

/* GtkBox's own single allocation pass is authoritative. It reserves the
 * bottom-packed, nonexpanding composer and gives the rest to the expanding
 * scrolled transcript. Reallocating either child afterward desynchronizes
 * GtkTextView's vertical adjustment/page-size from the visible transcript,
 * preventing users from scrolling to the final lines after a resize. */

static void rr_bounded_chat_box_class_init(RRBoundedChatBoxClass *klass) {
   GtkWidgetClass *widget = GTK_WIDGET_CLASS(klass);
   widget->get_preferred_height = bounded_chat_preferred_height;
   widget->get_preferred_height_for_width = bounded_chat_preferred_height_for_width;
   widget->get_preferred_width = bounded_chat_preferred_width;
   widget->get_preferred_width_for_height = bounded_chat_preferred_width_for_height;
}

static void rr_bounded_chat_box_init(RRBoundedChatBox *self) {
   gtk_orientable_set_orientation(GTK_ORIENTABLE(self), GTK_ORIENTATION_VERTICAL);
}

GtkWidget *rr_bounded_chat_box_new(void) {
   return g_object_new(rr_bounded_chat_box_get_type(), NULL);
}

/* GtkNotebook can allocate a page using another (inactive) tab's height-
 * for-width requisition, even when the notebook itself fits the visible
 * workspace. A GtkBox then faithfully puts its bottom-packed editor beyond
 * MAIN. Bound the *page* before GtkBox's CSS gadget and its children are
 * allocated; never reallocate the transcript afterward because its scroll
 * adjustment must describe the final visible height. */
typedef struct { GtkBox parent; } RRBoundedChatPage;
typedef struct { GtkBoxClass parent_class; } RRBoundedChatPageClass;
G_DEFINE_TYPE(RRBoundedChatPage, rr_bounded_chat_page, GTK_TYPE_BOX)

static void bounded_chat_page_allocate(GtkWidget *widget,
                                        GtkAllocation *allocation) {
   GtkAllocation bounded = *allocation;
   GtkWidget *book = gtk_widget_get_parent(widget);
   if (GTK_IS_NOTEBOOK(book) && !gtk_notebook_get_show_tabs(GTK_NOTEBOOK(book))) {
      gint parent_height = gtk_widget_get_allocated_height(book);
      if (parent_height > 1) {
         gint offset_x = 0, offset_y = 0;
         /* Use widget-coordinate translation, not allocation->y - parent->y:
          * GtkNotebook owns a GdkWindow on some GTK builds and its page
          * allocations can use a different coordinate origin. */
         if (!gtk_widget_translate_coordinates(widget, book, 0, 0,
                                               &offset_x, &offset_y))
            offset_y = 0;
         gint max_height = MAX(1, parent_height - MAX(0, offset_y));
         if (bounded.height > max_height) {
            g_debug("gtk.chat: page height %d exceeds MAIN notebook %d "
                    "(top=%d); bounding to %d", bounded.height, parent_height,
                    offset_y, max_height);
            bounded.height = max_height;
         }
      }
   }
   GTK_WIDGET_CLASS(rr_bounded_chat_page_parent_class)->size_allocate(
      widget, &bounded);
}

static void rr_bounded_chat_page_class_init(RRBoundedChatPageClass *klass) {
   GTK_WIDGET_CLASS(klass)->size_allocate = bounded_chat_page_allocate;
}

static void rr_bounded_chat_page_init(RRBoundedChatPage *page) {
   gtk_orientable_set_orientation(GTK_ORIENTABLE(page),
                                  GTK_ORIENTATION_VERTICAL);
}

GtkWidget *rr_bounded_chat_page_new(void) {
   return g_object_new(rr_bounded_chat_page_get_type(), NULL);
}
