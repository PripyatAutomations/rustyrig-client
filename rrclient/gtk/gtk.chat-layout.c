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

static void bounded_chat_allocate(GtkWidget *widget, GtkAllocation *allocation) {
   /* GtkBox owns a CSS gadget which must be allocated by GtkBox itself.
    * Skipping this caused "Drawing a gadget with negative dimensions" in
    * windowed mode. Reallocate only our two content children afterward. */
   GTK_WIDGET_CLASS(rr_bounded_chat_box_parent_class)->size_allocate(
      widget, allocation);
   GtkWidget *transcript = g_object_get_data(G_OBJECT(widget),
                                             "rr-chat-transcript");
   GtkWidget *composer = chat_composer(widget);
   if (!GTK_IS_WIDGET(transcript) || !GTK_IS_WIDGET(composer)) return;
   gint border = (gint)gtk_container_get_border_width(GTK_CONTAINER(widget));
   gint x = allocation->x + border;
   gint y = allocation->y + border;
   gint width = MAX(1, allocation->width - border * 2);
   gint height = MAX(1, allocation->height - border * 2);
   gint editor_min = 1, editor_nat = 1;
   gtk_widget_get_preferred_height_for_width(composer, width,
                                             &editor_min, &editor_nat);
   gint editor_height = gtk_widget_get_visible(composer) ?
      MIN(height, MAX(editor_min, editor_nat)) : 0;
   gint transcript_height = MAX(1, height - editor_height);
   GtkAllocation transcript_rect = {x, y, width, transcript_height};
   GtkAllocation composer_rect = {x, y + height - editor_height,
                                  width, MAX(1, editor_height)};
   if (gtk_widget_get_visible(transcript)) {
      gtk_widget_size_allocate(transcript, &transcript_rect);
      gtk_widget_set_clip(transcript, &transcript_rect);
   }
   if (gtk_widget_get_visible(composer)) {
      gtk_widget_size_allocate(composer, &composer_rect);
      gtk_widget_set_clip(composer, &composer_rect);
   }
}

static void rr_bounded_chat_box_class_init(RRBoundedChatBoxClass *klass) {
   GtkWidgetClass *widget = GTK_WIDGET_CLASS(klass);
   widget->get_preferred_height = bounded_chat_preferred_height;
   widget->get_preferred_height_for_width = bounded_chat_preferred_height_for_width;
   widget->get_preferred_width = bounded_chat_preferred_width;
   widget->get_preferred_width_for_height = bounded_chat_preferred_width_for_height;
   widget->size_allocate = bounded_chat_allocate;
}

static void rr_bounded_chat_box_init(RRBoundedChatBox *self) {
   gtk_orientable_set_orientation(GTK_ORIENTABLE(self), GTK_ORIENTATION_VERTICAL);
}

GtkWidget *rr_bounded_chat_box_new(void) {
   return g_object_new(rr_bounded_chat_box_get_type(), NULL);
}
