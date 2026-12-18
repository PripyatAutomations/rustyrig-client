// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* Native-widget, per-panel zoom. Unlike a Cairo surface this keeps controls and their event windows interactive at every scale. */
#include <math.h>
#include <string.h>
#include "gtk.scale-container.h"
#include "gtk.core.h"

typedef struct {
   GtkWidget *content;
   GtkCssProvider *css;
   double scale;
} RRScaleContainer;

/* Capture native geometry once. Every zoom operation derives from the same
 * baseline so repeated 70% -> 100% changes never accumulate rounding error. */
typedef struct {
   gint width, height;
   gint margin_left, margin_right, margin_top, margin_bottom;
   gint box_spacing, border_width, icon_pixels;
} RRScaleGeometry;

static void rr_scale_geometry(GtkWidget *widget, double scale) {
   RRScaleGeometry *geometry = g_object_get_data(G_OBJECT(widget), "rr-panel-base-geometry");
   if (!geometry) {
      geometry = g_new0(RRScaleGeometry, 1);
      gtk_widget_get_size_request(widget, &geometry->width, &geometry->height);
      geometry->margin_left = gtk_widget_get_margin_start(widget);
      geometry->margin_right = gtk_widget_get_margin_end(widget);
      geometry->margin_top = gtk_widget_get_margin_top(widget);
      geometry->margin_bottom = gtk_widget_get_margin_bottom(widget);
      geometry->box_spacing = GTK_IS_BOX(widget) ? gtk_box_get_spacing(GTK_BOX(widget)) : -1;
      geometry->border_width = GTK_IS_CONTAINER(widget) ?
          (gint)gtk_container_get_border_width(GTK_CONTAINER(widget)) : -1;
      geometry->icon_pixels = GTK_IS_IMAGE(widget) ?
          gtk_image_get_pixel_size(GTK_IMAGE(widget)) : -1;
      g_object_set_data_full(G_OBJECT(widget), "rr-panel-base-geometry", geometry, g_free);
   }
   if (geometry->width > 0 || geometry->height > 0) {
      gtk_widget_set_size_request(widget,
          geometry->width > 0 ? MAX(1, (gint)round(geometry->width * scale)) : geometry->width,
          geometry->height > 0 ? MAX(1, (gint)round(geometry->height * scale)) : geometry->height);
   }
   gtk_widget_set_margin_start(widget, MAX(0, (gint)round(geometry->margin_left * scale)));
   gtk_widget_set_margin_end(widget, MAX(0, (gint)round(geometry->margin_right * scale)));
   gtk_widget_set_margin_top(widget, MAX(0, (gint)round(geometry->margin_top * scale)));
   gtk_widget_set_margin_bottom(widget, MAX(0, (gint)round(geometry->margin_bottom * scale)));
   if (GTK_IS_BOX(widget) && geometry->box_spacing >= 0)
      gtk_box_set_spacing(GTK_BOX(widget), MAX(0, (gint)round(geometry->box_spacing * scale)));
   if (GTK_IS_CONTAINER(widget) && geometry->border_width > 0)
      gtk_container_set_border_width(GTK_CONTAINER(widget),
          MAX(0, (guint)round(geometry->border_width * scale)));
   if (GTK_IS_IMAGE(widget) && geometry->icon_pixels > 0)
      gtk_image_set_pixel_size(GTK_IMAGE(widget), MAX(1, (gint)round(geometry->icon_pixels * scale)));
}

static void rr_scale_widget(GtkWidget *widget, double scale, GtkCssProvider *css) {
   /* Custom Cairo canvases maintain their own visual and pointer-coordinate transforms; scaling their size request again would apply zoom twice. */
   if (g_object_get_data(G_OBJECT(widget), "rr-scale-exempt")) {
      return;
   }
   rr_scale_geometry(widget, scale);
   /* Track the actual provider, not a boolean: a widget can be reparented to another floating panel with a different zoom. */
   GtkCssProvider *prior = g_object_get_data(G_OBJECT(widget), "rr-scale-styled");

   if (css && prior != css) {
      if (prior) {
         gtk_style_context_remove_provider(gtk_widget_get_style_context(widget), GTK_STYLE_PROVIDER(prior));
      }
      gtk_style_context_add_provider(gtk_widget_get_style_context(widget), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
      g_object_set_data_full(G_OBJECT(widget), "rr-scale-styled", g_object_ref(css), g_object_unref);
   }
   if (GTK_IS_CONTAINER(widget)) {
      GList *children = gtk_container_get_children(GTK_CONTAINER(widget));

      for (GList *i = children; i; i = i->next) {
         rr_scale_widget(GTK_WIDGET(i->data), scale, css);
      }

      g_list_free(children);
   }
}

static void rr_scale_install(GtkWidget *widget, GtkWidget *wrapper);
static void rr_scale_child_added(GtkContainer *container, GtkWidget *child, gpointer user) {
   (void)container;
   GtkWidget *wrapper = GTK_WIDGET(user);
   RRScaleContainer *ctx = g_object_get_data(G_OBJECT(wrapper), "rr-scale-context");

   if (!ctx) {
      return;
   }

   if (ctx->scale != 1.0) {
      rr_scale_widget(child, ctx->scale, ctx->css);
      gtk_ui_zoom_widget_tree(child);
   }
   rr_scale_install(child, wrapper);
}

static void rr_scale_install(GtkWidget *widget, GtkWidget *wrapper) {
   if (!GTK_IS_CONTAINER(widget)) {
      return;
   }

   /* Use a weak object-bound signal connection so a reparented child cannot call into freed zoom state after its former panel closes. */
   if (g_object_get_data(G_OBJECT(widget), "rr-scale-observed") != wrapper) {
      g_object_set_data(G_OBJECT(widget), "rr-scale-observed", wrapper);
      g_signal_connect_object(widget, "add", G_CALLBACK(rr_scale_child_added), G_OBJECT(wrapper), 0);
   }
   GList *children = gtk_container_get_children(GTK_CONTAINER(widget));

   for (GList *i = children; i; i = i->next) {
      rr_scale_install(GTK_WIDGET(i->data), wrapper);
   }

   g_list_free(children);
}

static void rr_scale_dispose(gpointer data) {
   RRScaleContainer *ctx = data;
   g_clear_object(&ctx->css);
   g_free(ctx);
}

GtkWidget *rr_scale_container_new(GtkWidget *content) {
   g_return_val_if_fail(GTK_IS_WIDGET(content), NULL);
   GtkWidget *wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   RRScaleContainer *ctx = g_new0(RRScaleContainer, 1);
   ctx->content = content;
   ctx->scale = 1.0;
   g_object_set_data(G_OBJECT(wrapper), "rr-local-geometry-scale", &ctx->scale);
   ctx->css = gtk_css_provider_new();
   gtk_style_context_add_class(gtk_widget_get_style_context(wrapper), "rr-scale-container");
   gtk_style_context_add_provider(gtk_widget_get_style_context(wrapper), GTK_STYLE_PROVIDER(ctx->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_set_data_full(G_OBJECT(wrapper), "rr-scale-context", ctx, rr_scale_dispose);
   gtk_box_pack_start(GTK_BOX(wrapper), content, TRUE, TRUE, 0);

   return wrapper;
}

void rr_scale_container_set_zoom(GtkWidget *wrapper, double scale) {
   RRScaleContainer *ctx = g_object_get_data(G_OBJECT(wrapper), "rr-scale-context");

   if (!ctx) {
      return;
   }
   ctx->scale = CLAMP(scale, .10, 3.0);
   char css[240];
   /* Use the inherited desktop font as our baseline. A hard-coded 13px
    * font made floating controls microscopic on HiDPI/4K displays and
    * cancelled the user's GTK font DPI and global UI zoom. em is relative
    * to the parent font; only the panel-local zoom changes that ratio. */
   g_snprintf(css, sizeof(css),
              ".rr-scale-container { font-size: %.3fem; } "
              ".rr-scale-container button, .rr-scale-container entry, "
              ".rr-scale-container combobox { min-height: %.2fem; padding: %.2fem; }",
              ctx->scale, 1.55, .31);
   gtk_css_provider_load_from_data(ctx->css, css, -1, NULL);
   rr_scale_widget(ctx->content, ctx->scale, ctx->css);
   gtk_ui_zoom_widget_tree(ctx->content);
   rr_scale_install(ctx->content, wrapper);
   gtk_widget_queue_resize(wrapper);
}
