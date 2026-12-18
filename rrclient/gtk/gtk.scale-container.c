// RustyRig GTK3 scaled container: one Cairo transform for the entire native subtree.
// SPDX-License-Identifier: GPL-2.0-only
#include <gtk/gtk.h>
#include <math.h>
#include "gtk.scale-container.h"

/* A single offscreen native GTK subtree is painted with a Cairo transform.
 * The GDK embedder maps pointer coordinates back into child coordinates;
 * never rescale fonts, widget margins, or individual child geometries. */
typedef struct {
   GtkContainer parent;
   GtkWidget *child;
   GdkWindow *offscreen;
   double scale;
} RRScaleBin;
typedef struct { GtkContainerClass parent; } RRScaleBinClass;
G_DEFINE_TYPE(RRScaleBin, rr_scale_bin, GTK_TYPE_CONTAINER)

static int scaled(double n) { return MAX(1, (int)ceil(n)); }

static void bin_get_width(GtkWidget *widget, gint *min, gint *nat) {
   RRScaleBin *b = (RRScaleBin *)widget;
   gint a = 1, c = 1;
   if (b->child && gtk_widget_get_visible(b->child))
      gtk_widget_get_preferred_width(b->child, &a, &c);
   *min = scaled(a * b->scale);
   *nat = scaled(c * b->scale);
}
static void bin_get_height(GtkWidget *widget, gint *min, gint *nat) {
   RRScaleBin *b = (RRScaleBin *)widget;
   gint a = 1, c = 1;
   if (b->child && gtk_widget_get_visible(b->child))
      gtk_widget_get_preferred_height(b->child, &a, &c);
   *min = scaled(a * b->scale);
   *nat = scaled(c * b->scale);
}
static void bin_get_height_for_width(GtkWidget *widget, gint width, gint *min, gint *nat) {
   RRScaleBin *b = (RRScaleBin *)widget;
   gint a = 1, c = 1;
   if (b->child && gtk_widget_get_visible(b->child))
      gtk_widget_get_preferred_height_for_width(b->child, scaled(width / b->scale), &a, &c);
   *min = scaled(a * b->scale);
   *nat = scaled(c * b->scale);
}
static void bin_get_width_for_height(GtkWidget *widget, gint height, gint *min, gint *nat) {
   RRScaleBin *b = (RRScaleBin *)widget;
   gint a = 1, c = 1;
   if (b->child && gtk_widget_get_visible(b->child))
      gtk_widget_get_preferred_width_for_height(b->child, scaled(height / b->scale), &a, &c);
   *min = scaled(a * b->scale);
   *nat = scaled(c * b->scale);
}
static void bin_add(GtkContainer *container, GtkWidget *child) {
   RRScaleBin *b = (RRScaleBin *)container;
   if (b->child) { g_warning("RRScaleBin already contains a widget"); return; }
   b->child = child;
   if (b->offscreen) gtk_widget_set_parent_window(child, b->offscreen);
   gtk_widget_set_parent(child, GTK_WIDGET(b));
}
static void bin_remove(GtkContainer *container, GtkWidget *child) {
   RRScaleBin *b = (RRScaleBin *)container;
   if (b->child != child) return;
   gboolean visible = gtk_widget_get_visible(child);
   gtk_widget_unparent(child);
   b->child = NULL;
   if (visible) gtk_widget_queue_resize(GTK_WIDGET(b));
}
static void bin_forall(GtkContainer *container, gboolean internals,
                       GtkCallback callback, gpointer data) {
   RRScaleBin *b = (RRScaleBin *)container;
   (void)internals;
   if (b->child) callback(b->child, data);
}
static GType bin_child_type(GtkContainer *container) {
   return ((RRScaleBin *)container)->child ? G_TYPE_NONE : GTK_TYPE_WIDGET;
}
static GdkWindow *bin_pick(GdkWindow *window, gdouble x, gdouble y, RRScaleBin *b) {
   (void)window;
   if (!b->offscreen || !b->child || !gtk_widget_get_visible(b->child)) return NULL;
   double cx = x / b->scale, cy = y / b->scale;
   return cx >= 0 && cy >= 0 && cx < gdk_window_get_width(b->offscreen) &&
          cy < gdk_window_get_height(b->offscreen) ? b->offscreen : NULL;
}
static void bin_to_embedder(GdkWindow *window, gdouble x, gdouble y,
                            gdouble *out_x, gdouble *out_y, RRScaleBin *b) {
   (void)window;
   *out_x = x * b->scale; *out_y = y * b->scale;
}
static void bin_from_embedder(GdkWindow *window, gdouble x, gdouble y,
                              gdouble *out_x, gdouble *out_y, RRScaleBin *b) {
   (void)window;
   *out_x = x / b->scale; *out_y = y / b->scale;
}
static void bin_realize(GtkWidget *widget) {
   RRScaleBin *b = (RRScaleBin *)widget;
   GtkAllocation a;
   gtk_widget_get_allocation(widget, &a);
   gtk_widget_set_realized(widget, TRUE);
   GdkWindowAttr attrs = {0};
   attrs.window_type = GDK_WINDOW_CHILD;
   attrs.wclass = GDK_INPUT_OUTPUT;
   attrs.x = a.x; attrs.y = a.y;
   attrs.width = MAX(1, a.width); attrs.height = MAX(1, a.height);
   attrs.visual = gtk_widget_get_visual(widget);
   attrs.event_mask = gtk_widget_get_events(widget) | GDK_EXPOSURE_MASK |
      GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
      GDK_SCROLL_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK;
   GdkWindow *window = gdk_window_new(gtk_widget_get_parent_window(widget), &attrs,
                                      GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);
   gtk_widget_set_window(widget, window);
   gdk_window_set_user_data(window, widget);
   g_signal_connect(window, "pick-embedded-child", G_CALLBACK(bin_pick), b);
   attrs.window_type = GDK_WINDOW_OFFSCREEN;
   attrs.x = 0; attrs.y = 0;
   attrs.width = scaled(a.width / b->scale);
   attrs.height = scaled(a.height / b->scale);
   b->offscreen = gdk_window_new(gdk_screen_get_root_window(gtk_widget_get_screen(widget)),
                                 &attrs, GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);
   gdk_window_set_user_data(b->offscreen, widget);
   if (b->child) gtk_widget_set_parent_window(b->child, b->offscreen);
   gdk_offscreen_window_set_embedder(b->offscreen, window);
   g_signal_connect(b->offscreen, "to-embedder", G_CALLBACK(bin_to_embedder), b);
   g_signal_connect(b->offscreen, "from-embedder", G_CALLBACK(bin_from_embedder), b);
   gdk_window_show(b->offscreen);
}
static void bin_unrealize(GtkWidget *widget) {
   RRScaleBin *b = (RRScaleBin *)widget;
   if (b->offscreen) {
      gdk_window_set_user_data(b->offscreen, NULL);
      gdk_window_destroy(b->offscreen);
      b->offscreen = NULL;
   }
   GTK_WIDGET_CLASS(rr_scale_bin_parent_class)->unrealize(widget);
}
static void bin_size_allocate(GtkWidget *widget, GtkAllocation *a) {
   RRScaleBin *b = (RRScaleBin *)widget;
   gtk_widget_set_allocation(widget, a);
   gint width = scaled(a->width / b->scale), height = scaled(a->height / b->scale);
   if (gtk_widget_get_realized(widget)) {
      gdk_window_move_resize(gtk_widget_get_window(widget), a->x, a->y,
                             MAX(1, a->width), MAX(1, a->height));
      gdk_window_move_resize(b->offscreen, 0, 0, width, height);
   }
   if (b->child && gtk_widget_get_visible(b->child)) {
      GtkAllocation child = { .x = 0, .y = 0, .width = width, .height = height };
      gtk_widget_size_allocate(b->child, &child);
   }
}
static gboolean bin_draw(GtkWidget *widget, cairo_t *cr) {
   RRScaleBin *b = (RRScaleBin *)widget;
   if (gtk_cairo_should_draw_window(cr, gtk_widget_get_window(widget))) {
      if (b->offscreen && b->child && gtk_widget_get_visible(b->child)) {
         cairo_surface_t *surface = gdk_offscreen_window_get_surface(b->offscreen);
         if (surface) {
            cairo_save(cr);
            cairo_scale(cr, b->scale, b->scale);
            cairo_set_source_surface(cr, surface, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);
         }
      }
   } else if (b->offscreen && gtk_cairo_should_draw_window(cr, b->offscreen)) {
      /* The panel face is a windowless GtkOverlay. Its CSS background is
       * not automatically painted when the subtree is embedded offscreen.
       * Paint the child's style explicitly before drawing its controls,
       * otherwise a 100%-opaque panel still appears transparent. */
      GtkStyleContext *style = gtk_widget_get_style_context(b->child ? b->child : widget);
      gint w = gdk_window_get_width(b->offscreen);
      gint h = gdk_window_get_height(b->offscreen);
      /* A windowless GtkOverlay may not submit its own themed background
       * during offscreen damage. Start with a fully opaque base; the
       * outer floating frame still controls user-requested opacity. */
      GdkRGBA bg;
      if (!gtk_style_context_lookup_color(style, "theme_bg_color", &bg)) {
         GtkStyleContext *parent_style = gtk_widget_get_style_context(widget);
         if (!gtk_style_context_lookup_color(parent_style, "theme_bg_color", &bg))
            gdk_rgba_parse(&bg, "#292c32");
      }
      cairo_save(cr);
      cairo_set_source_rgb(cr, bg.red, bg.green, bg.blue);
      cairo_rectangle(cr, 0, 0, w, h);
      cairo_fill(cr);
      cairo_restore(cr);
      gtk_render_background(style, cr, 0, 0, w, h);
      gtk_render_frame(style, cr, 0, 0, w, h);
      if (b->child) gtk_container_propagate_draw(GTK_CONTAINER(widget), b->child, cr);
   }
   return FALSE;
}
static gboolean bin_damage(GtkWidget *widget, GdkEventExpose *event) {
   (void)event;
   gdk_window_invalidate_rect(gtk_widget_get_window(widget), NULL, FALSE);
   return TRUE;
}
static void rr_scale_bin_class_init(RRScaleBinClass *klass) {
   GtkWidgetClass *w = GTK_WIDGET_CLASS(klass);
   GtkContainerClass *c = GTK_CONTAINER_CLASS(klass);
   w->realize = bin_realize; w->unrealize = bin_unrealize;
   w->size_allocate = bin_size_allocate; w->draw = bin_draw;
   w->get_preferred_width = bin_get_width;
   w->get_preferred_height = bin_get_height;
   w->get_preferred_height_for_width = bin_get_height_for_width;
   w->get_preferred_width_for_height = bin_get_width_for_height;
   c->add = bin_add; c->remove = bin_remove;
   c->forall = bin_forall; c->child_type = bin_child_type;
   g_signal_override_class_closure(g_signal_lookup("damage-event", GTK_TYPE_WIDGET),
                                   rr_scale_bin_get_type(),
                                   g_cclosure_new(G_CALLBACK(bin_damage), NULL, NULL));
}
static void rr_scale_bin_init(RRScaleBin *b) {
   b->scale = 1.0;
   gtk_widget_set_has_window(GTK_WIDGET(b), TRUE);
}
GtkWidget *rr_scale_container_new(GtkWidget *content) {
   g_return_val_if_fail(GTK_IS_WIDGET(content), NULL);
   GtkWidget *widget = g_object_new(rr_scale_bin_get_type(), NULL);
   gtk_container_add(GTK_CONTAINER(widget), content);
   return widget;
}
void rr_scale_container_set_zoom(GtkWidget *widget, double scale) {
   g_return_if_fail(G_TYPE_CHECK_INSTANCE_TYPE(widget, rr_scale_bin_get_type()));
   RRScaleBin *b = (RRScaleBin *)widget;
   scale = CLAMP(scale, .10, 3.0);
   if (fabs(scale - b->scale) < 0.0001) return;
   b->scale = scale;
   gtk_widget_queue_resize(widget);
   gtk_widget_queue_draw(widget);
}
