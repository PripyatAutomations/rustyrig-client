// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* Lightweight AF visualizer. Presentation modes consume identical dBFS bins;
 * waterfall contrast is tied to an absolute level window, not per-frame AGC. Future server RF rows can feed this widget without changing its renderer. */
#include <gtk/gtk.h>
#include <math.h>
#include <errno.h>
#include <string.h>
#include <rrclient/audio.h>
#include <rrclient/database.h>
#include <rrclient/local.bridge.h>
#include <rrclient/sdr.local.h>
#include <rrclient/rooms.h>
#include <rrclient/sercom.h>
#include <rrclient/spectrum.af.h>
#include <rrclient/waterfall.palette.h>
#include <rrclient/gtk/gtk.spectrum.h>
#include <rrclient/gtk/gtk.vfo-box.h>
#include <rrclient/gtk/gtk.decoders.h>
#include <rrbridge/spectrum.row.h>
#include <rrclient/remote.spectrum.h>
#include <rrclient/rf.zoom.prefs.h>
#include <rrclient/af.zoom.prefs.h>
#include <librrprotocol/rrprotocol.h>
#include <librustyaxe/event-bus.h>
#include <librustyaxe/config.h>
#include <librustyaxe/core.h>
#include "gtk.profile.h"
#include "gtk.audio-routing.h"
#include "gtk.tuning-group.h"
#include "gtk.waterfall.geometry.h"
#include "gtk.waterfall.gpu.h"

/* All buttons and RustyScript snapshot requests use this one GTK-thread
 * exporter. A PNG is the displayed pixels, not a reconstructed RF FFT. */
#define RR_WATERFALL_SNAPSHOT_REQUEST "client.waterfall.snapshot.request"
static void waterfall_script_enable(void);
/* The MDI frame can have a resize cursor on its parent GdkWindow.
 * Give the waterfall's own input window an explicit content cursor;
 * NULL would inherit the frame cursor even far from a resize grip. */
static void waterfall_content_cursor(GtkWidget *widget, gpointer unused) {
   (void)unused;
   if (!gtk_widget_get_has_window(widget)) {
      return;
   }
   GdkWindow *window = gtk_widget_get_window(widget);
   if (window) {
      GdkCursor *cursor = gdk_cursor_new_for_display(gdk_window_get_display(window), GDK_LEFT_PTR);
      gdk_window_set_cursor(window, cursor);
      g_object_unref(cursor);
   }
}
static GtkWidget *waterfall_drawing_new(void) {
   GtkWidget *drawing = gtk_drawing_area_new();
   g_signal_connect(drawing, "realize", G_CALLBACK(waterfall_content_cursor), NULL);
   return drawing;
}
#ifdef RR_WATERFALL_GPU_GL
static gboolean waterfall_gpu_render(GtkGLArea *area,GdkGLContext *context,gpointer unused);
static gboolean waterfall_gl_offscreen(GtkWidget *widget) {
   for (GdkWindow *w=gtk_widget_get_window(widget); w; w=gdk_window_get_parent(w))
      if (gdk_window_get_window_type(w)==GDK_WINDOW_OFFSCREEN) return TRUE;
   return FALSE;
}
/* GtkGLArea may fail before its render signal is emitted. Inspect the
 * result immediately after realization rather than waiting for a frame. */
static void waterfall_gpu_context_check(GtkGLArea *area) {
   const GError *error=gtk_gl_area_get_error(area);
   if (!error) return;
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   if (state) {
      state->ready=FALSE;
      state->failed=TRUE;
   }
   if (!g_object_get_data(G_OBJECT(area),"rr-wf-error-logged")) {
      GdkDisplay *display=gtk_widget_get_display(GTK_WIDGET(area));
      Log(LOG_WARN,"gtk.waterfall",
          "Waterfalls: CPU/Cairo fallback (OpenGL context failed: %s; backend=%s offscreen=%s)",
          error->message,display?G_OBJECT_TYPE_NAME(display):"none",
          waterfall_gl_offscreen(GTK_WIDGET(area))?"yes":"no");
      g_object_set_data(G_OBJECT(area),"rr-wf-error-logged",GINT_TO_POINTER(1));
   }
   GtkWidget *drawing=g_object_get_data(G_OBJECT(area),"rr-wf-drawing");
   if (drawing) gtk_widget_queue_draw(drawing);
}
static void waterfall_gpu_realized(GtkWidget *widget,gpointer unused) {
   (void)unused;
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(widget),"rr-wf-gl-state");
   if (state) {
      state->context_attempts++;
      state->ready=FALSE;
      state->failed=FALSE;
   }
   g_object_set_data(G_OBJECT(widget),"rr-wf-error-logged",NULL);
   waterfall_gpu_context_check(GTK_GL_AREA(widget));
}
static GtkWidget *waterfall_gpu_surface(GtkWidget *drawing,void *owner,gboolean rf) {
   const char *disabled=g_getenv("RR_WATERFALL_SOFTWARE");
   if(disabled && !strcmp(disabled,"1")) {
      static gboolean logged=FALSE;
      if(!logged) {
         Log(LOG_INFO,"gtk.waterfall",
             "Waterfalls: CPU/Cairo rendering (RR_WATERFALL_SOFTWARE=1)");
         logged=TRUE;
      }
      return drawing;
   }
   GtkWidget *surface=gtk_overlay_new();
   GtkWidget *gpu=gtk_gl_area_new();
   gtk_gl_area_set_required_version(GTK_GL_AREA(gpu),3,2);
   gtk_gl_area_set_use_es(GTK_GL_AREA(gpu),FALSE);
   /* GTK must render at least once even when the FFT is still empty.
    * Auto rendering also makes initial context probing independent of
    * the 'GPU-only 3D' checkbox and first PCM frame. */
   gtk_gl_area_set_auto_render(GTK_GL_AREA(gpu),TRUE);
   gtk_widget_set_hexpand(gpu,TRUE);
   gtk_widget_set_vexpand(gpu,TRUE);
   gtk_widget_set_halign(gpu,GTK_ALIGN_FILL);
   gtk_widget_set_valign(gpu,GTK_ALIGN_FILL);
   gtk_container_add(GTK_CONTAINER(surface),gpu);
   gtk_widget_set_hexpand(drawing,TRUE);
   gtk_widget_set_vexpand(drawing,TRUE);
   gtk_widget_set_halign(drawing,GTK_ALIGN_FILL);
   gtk_widget_set_valign(drawing,GTK_ALIGN_FILL);
   gtk_overlay_add_overlay(GTK_OVERLAY(surface),drawing);
   static gboolean gpu_candidate_logged=FALSE;
   if(!gpu_candidate_logged) {
      Log(LOG_INFO,"gtk.waterfall",
          "Waterfalls: OpenGL enabled; hardware renderer check pending");
      gpu_candidate_logged=TRUE;
   }
   rr_wf_gl_state_t *state=g_new0(rr_wf_gl_state_t,1);
   g_object_set_data_full(G_OBJECT(gpu),"rr-wf-gl-state",state,rr_wf_gl_state_free);
   g_object_set_data(G_OBJECT(gpu),"rr-wf-owner",owner);
   g_object_set_data(G_OBJECT(gpu),"rr-wf-rf",GINT_TO_POINTER(rf));
   g_object_set_data(G_OBJECT(gpu),"rr-wf-drawing",drawing);
   g_object_set_data(G_OBJECT(drawing),"rr-wf-gl-area",gpu);
   g_signal_connect_after(gpu,"realize",G_CALLBACK(waterfall_gpu_realized),NULL);
   g_signal_connect(gpu,"render",G_CALLBACK(waterfall_gpu_render),NULL);
   g_signal_connect(gpu,"unrealize",G_CALLBACK(rr_wf_gl_release),NULL);
   return surface;
}
static gboolean waterfall_gpu_active(GtkWidget *drawing) {
   GtkWidget *gpu=g_object_get_data(G_OBJECT(drawing),"rr-wf-gl-area");
   if(!gpu)return FALSE;
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(gpu),"rr-wf-gl-state");
   return state && state->ready && !state->failed;
}
static void waterfall_gpu_queue(GtkWidget *drawing) {
   if(!drawing)return;
   gtk_widget_queue_draw(drawing);
   GtkWidget *gpu=g_object_get_data(G_OBJECT(drawing),"rr-wf-gl-area");
   if(gpu && gtk_widget_get_realized(gpu))
      gtk_gl_area_queue_render(GTK_GL_AREA(gpu));
}
#else
static GtkWidget *waterfall_gpu_surface(GtkWidget *drawing,void *owner,gboolean rf) {
   (void)owner;(void)rf;
   static gboolean logged=FALSE;
   if(!logged) {
      Log(LOG_INFO,"gtk.waterfall",
          "Waterfalls: CPU/Cairo rendering (OpenGL not compiled in)");
      logged=TRUE;
   }
   return drawing;
}
static gboolean waterfall_gpu_active(GtkWidget *drawing) {
   (void)drawing;return FALSE;
}
static void waterfall_gpu_queue(GtkWidget *drawing) {
   if(drawing)gtk_widget_queue_draw(drawing);
}
#endif

/* One shared preference, not a per-FFT processing option. Disabled by
 * default to preserve the existing Cairo 3D perspective fallback. */
#define WATERFALL_REQUIRE_GPU_KEY "ui.waterfall.3d-require-gpu"
static gint waterfall_require_gpu_for_3d=-1;
static void waterfall_queue_all_viewers(void);
static gboolean waterfall_3d_requires_gpu(void) {
   if(waterfall_require_gpu_for_3d<0) {
      char *saved=rrclient_database_setting_get(WATERFALL_REQUIRE_GPU_KEY);
      waterfall_require_gpu_for_3d=saved && !strcmp(saved,"1");
      g_free(saved);
   }
   return waterfall_require_gpu_for_3d!=0;
}
static gboolean waterfall_perspective_enabled(unsigned dimension,unsigned flow,
                                              GtkWidget *drawing) {
   return dimension==1 && (!waterfall_3d_requires_gpu() ||
                          waterfall_gpu_active(drawing));
}
static void waterfall_require_gpu_toggled(GtkCheckMenuItem *item,gpointer unused) {
   (void)unused;
   waterfall_require_gpu_for_3d=gtk_check_menu_item_get_active(item);
   rrclient_database_setting_set(WATERFALL_REQUIRE_GPU_KEY,
                                  waterfall_require_gpu_for_3d?"1":"0");
   Log(LOG_INFO,"gtk.waterfall",
       "3D waterfall hardware-only policy: %s",
       waterfall_require_gpu_for_3d?"enabled":"disabled (Cairo allowed)");
   /* Redraw immediately, including detached fullscreen viewers. */
   waterfall_queue_all_viewers();
}
static GtkWidget *waterfall_gpu_policy_menu(void) {
   GtkWidget *item=gtk_check_menu_item_new_with_label(
      "Disable 3D when GPU unavailable");
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item),
                                   waterfall_3d_requires_gpu());
   gtk_widget_set_tooltip_text(item,
      "When enabled, use 2D instead of CPU-rendered 3D if OpenGL cannot run.");
   g_signal_connect(item,"toggled",
       G_CALLBACK(waterfall_require_gpu_toggled),NULL);
   return item;
}
static char *waterfall_safe_field(const char *value) {
   GString *out = g_string_sized_new(48);
   for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p && out->len < 96; p++) {
      if (g_ascii_isalnum(*p) || *p == '-' || *p == '_') g_string_append_c(out, *p);
      else if (*p == '.' || *p == ' ') {
         if (out->len && out->str[out->len-1] != '_') g_string_append_c(out, '_');
      }
   }
   if (!out->len) g_string_append(out, "Unknown");
   return g_string_free(out, FALSE);
}
/* Only trust a real Maidenhead token. A place-name, receiver callsign or
 * arbitrary URL must not be turned into a fictitious locator. */
static char *waterfall_grid_from_location(const char *location) {
   const char *p = location ? location : "";
   for (; *p; p++) {
      if (p != location && g_ascii_isalnum(p[-1])) continue;
      for (int len = 8; len >= 4; len -= 2) {
         bool valid = true;
         if ((int)strlen(p) < len || g_ascii_isalnum(p[len])) continue;
         for (int i = 0; i < len; i++) {
            unsigned char c = g_ascii_toupper(p[i]);
            if (i < 2) valid &= c >= 'A' && c <= 'R';
            else if (i < 4) valid &= g_ascii_isdigit(c);
            else if (i < 6) valid &= c >= 'A' && c <= 'X';
            else valid &= g_ascii_isdigit(c);
         }
         if (valid) return g_ascii_strup(p, len);
      }
   }
   return g_strdup("GridUnknown");
}
static gboolean waterfall_snapshot_export(GtkWidget *drawing, const char *kind,
                                          guint64 hz, const char *mode,
                                          const char *receiver, const char *location,
                                          char **saved_path) {
   if (saved_path) *saved_path = NULL;
   if (!GTK_IS_WIDGET(drawing) || !gtk_widget_get_mapped(drawing) ||
       !gtk_widget_get_window(drawing)) return FALSE;
   GdkWindow *window = gtk_widget_get_window(drawing);
   int x = 0, y = 0;
   if (!gtk_widget_get_has_window(drawing)) {
      GtkAllocation allocation;
      gtk_widget_get_allocation(drawing, &allocation);
      x = allocation.x;
      y = allocation.y;
   }
   int w = gtk_widget_get_allocated_width(drawing);
   int h = gtk_widget_get_allocated_height(drawing);
   if (w <= 0 || h <= 0) return FALSE;
   GdkPixbuf *image = gdk_pixbuf_get_from_window(window, x, y, w, h);
   if (!image) return FALSE;
   /* A visible footer travels with the PNG even when EXIF/text chunks or
    * filenames are lost during sharing. Its grid comes from the actual
    * receiver's directory entry; never substitute the operator's grid. */
   gchar *footer_grid = waterfall_grid_from_location(location);
   gchar *caption = g_strdup_printf("%s | %s | %s | %s | %s",
                     kind, footer_grid, receiver && *receiver ? receiver : "Unknown receiver",
                     mode && *mode ? mode : "Unknown mode",
                     hz ? "RF tuned" : "Frequency unknown");
   if (hz) {
      g_free(caption);
      caption = g_strdup_printf("%s | %s | %s | %s | %.6f MHz",
                     kind, footer_grid, receiver && *receiver ? receiver : "Unknown receiver",
                     mode && *mode ? mode : "Unknown mode", (double)hz / 1e6);
   }
   cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h + 28);
   if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
      cairo_t *cr = cairo_create(surface);
      gdk_cairo_set_source_pixbuf(cr, image, 0, 0);
      cairo_paint(cr);
      cairo_set_source_rgb(cr, .05, .08, .13);
      cairo_rectangle(cr, 0, h, w, 28);
      cairo_fill(cr);
      cairo_rectangle(cr, 0, h, w, 28);
      cairo_clip(cr);
      cairo_set_source_rgb(cr, .9, .94, .97);
      cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
      cairo_set_font_size(cr, 12);
      cairo_move_to(cr, 7, h + 19);
      cairo_show_text(cr, caption);
      cairo_destroy(cr);
      GdkPixbuf *annotated = gdk_pixbuf_get_from_surface(surface, 0, 0, w, h + 28);
      if (annotated) {
         g_object_unref(image);
         image = annotated;
      }
   }
   cairo_surface_destroy(surface);
   g_free(caption);
   g_free(footer_grid);
   gchar *directory = g_build_filename(g_get_user_data_dir(), "rustyrig", "snapshots", "waterfall", NULL);
   GError *error = NULL;
   gboolean ok = g_mkdir_with_parents(directory, 0700) == 0;
   if (!ok) {
      Log(LOG_WARN, "gtk.waterfall", "Cannot create snapshot folder %s: %s", directory, g_strerror(errno));
   } else {
      GDateTime *date = g_date_time_new_now_local();
      gchar *stamp = g_date_time_format(date, "%Y-%m-%d_%H-%M-%S");
      gchar *safe_mode = waterfall_safe_field(mode);
      gchar *safe_receiver = waterfall_safe_field(receiver);
      gchar *grid = waterfall_grid_from_location(location);
      gchar *frequency = hz ? g_strdup_printf("%.6fMHz", (double)hz / 1e6) : g_strdup("FreqUnknown");
      gchar *filename = g_strdup_printf("%s_%s_%s_%s_%s_%s.png", stamp,
                            frequency, safe_mode, safe_receiver, grid, kind);
      gchar *path = g_build_filename(directory, filename, NULL);
      /* Never overwrite an image captured in the same second. */
      for (unsigned attempt = 1; g_file_test(path, G_FILE_TEST_EXISTS) && attempt < 1000; attempt++) {
         g_free(path);
         g_free(filename);
         filename = g_strdup_printf("%s_%s_%s_%s_%s_%s_%03u.png",
                           stamp, frequency, safe_mode, safe_receiver, grid, kind, attempt);
         path = g_build_filename(directory, filename, NULL);
      }
      gchar *frequency_hz = g_strdup_printf("%" G_GUINT64_FORMAT, hz);
      ok = gdk_pixbuf_save(image, path, "png", &error,
                           "tEXt::Receiver", receiver && *receiver ? receiver : "Unknown",
                           "tEXt::Grid", grid,
                           "tEXt::Mode", mode && *mode ? mode : "Unknown",
                           "tEXt::FrequencyHz", frequency_hz, NULL);
      g_free(frequency_hz);
      if (ok) {
         Log(LOG_INFO, "gtk.waterfall", "Saved %s waterfall snapshot: %s", kind, path);
         if (saved_path) *saved_path = g_strdup(path);
      } else {
         Log(LOG_WARN, "gtk.waterfall", "Snapshot save failed: %s", error ? error->message : path);
      }
      g_free(path);
      g_free(filename);
      g_free(frequency);
      g_free(grid);
      g_free(safe_mode);
      g_free(safe_receiver);
      g_free(stamp);
      g_date_time_unref(date);
   }
   g_clear_error(&error);
   g_free(directory);
   g_object_unref(image);
   return ok;
}
static GtkWidget *waterfall_camera_button(void) {
   /* Small corner camera; GTK draws it using the current icon theme. */
   GtkWidget *button = gtk_button_new_from_icon_name("camera-photo-symbolic", GTK_ICON_SIZE_MENU);
   gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(button, "Save waterfall snapshot as PNG");
   gtk_widget_set_halign(button, GTK_ALIGN_START);
   gtk_widget_set_valign(button, GTK_ALIGN_START);
   gtk_widget_set_margin_start(button, 3);
   gtk_widget_set_margin_top(button, 3);
   return button;
}

/* Keep enough samples for expanded panels/fullscreen views. The renderer
 * consumes only the visible portion: retention does not imply extra paints. */
#define HISTORY 1024
#define RF_HISTORY 1024
#define WATERFALL_TIME_ROW_PX 2.0
/* History storage remains at full resolution; only the viewport changes. */
static double waterfall_2d_pitch(unsigned scale,unsigned count,int height,
                                  unsigned classic_rows) {
   if(scale==3)
      return count ? (double)MAX(1,height)/MIN(count,classic_rows) : WATERFALL_TIME_ROW_PX;
   return WATERFALL_TIME_ROW_PX*(1u<<MIN(scale,2));
}
#define WATERFALL_3D_ROW_PX 3.0
/* Each viewer retains distinct 2D/3D history origins. */
enum { WF_ORIGIN_TOP, WF_ORIGIN_BOTTOM, WF_ORIGIN_LEFT, WF_ORIGIN_RIGHT };
static unsigned waterfall_origin_active(unsigned dimension,unsigned origin_2d,unsigned origin_3d) {
   return dimension ? origin_3d : origin_2d;
}
static unsigned waterfall_origin_flow(unsigned dimension,unsigned origin_2d,unsigned origin_3d) {
   return waterfall_origin_active(dimension,origin_2d,origin_3d)>=WF_ORIGIN_LEFT;
}
/* Logical time runs downward. 2D's newest row starts at 0, while
 * perspective 3D starts at the far end of its plotting area. */
static gboolean waterfall_origin_reverse_2d(unsigned origin) {
   return origin==WF_ORIGIN_BOTTOM || origin==WF_ORIGIN_LEFT;
}
static gboolean waterfall_origin_reverse_3d(unsigned origin) {
   return origin==WF_ORIGIN_TOP || origin==WF_ORIGIN_RIGHT;
}
#define SPECTRUM_AXIS_FONT 20
#define SPECTRUM_AXIS_HEIGHT 30
#define SPECTRUM_HOVER_FONT 20

/* Opt-in, low-overhead field diagnostics for reports of high client CPU
 * after SDR connection. Avoid logging every RF sample or every draw. */
static guint64 spectrum_af_received, spectrum_rf_received;
typedef struct {
   gint64 since_us, total_us, max_us;
   guint64 paints;
} spectrum_perf_t;
static spectrum_perf_t spectrum_af_perf, spectrum_rf_perf;
static gboolean spectrum_profile_enabled(void) {
   return rr_gtk_profile_enabled() && cfg_get_bool("profiling.gtk.metrics", true) && cfg_get_bool("profiling.gtk.spectrum", true);
}
static void spectrum_profile_draw(const char *kind, spectrum_perf_t *perf, gint64 started_us) {
   if (!spectrum_profile_enabled()) {
      return;
   }
   gint64 now = g_get_monotonic_time();
   if (!perf->since_us) {
      perf->since_us = now;
   }
   gint64 duration = MAX((gint64)0, now - started_us);
   perf->paints++;
   perf->total_us += duration;
   perf->max_us = MAX(perf->max_us, duration);
   if (now - perf->since_us < G_GINT64_CONSTANT(10000000)) {
      return;
   }
   guint64 incoming = kind[0] == 'R' ? spectrum_rf_received : spectrum_af_received;
   g_log("RustyRig-GTK", G_LOG_LEVEL_MESSAGE,
         "spectrum profile %s /10s: samples=%llu paints=%llu "
         "mean-draw=%.2fms max-draw=%.2fms",
         kind, (unsigned long long)incoming, (unsigned long long)perf->paints, perf->paints ? (double)perf->total_us / perf->paints / 1000. : 0.,
         (double)perf->max_us / 1000.);
   if (rr_gtk_profile_enabled()) {
      char summary[180];
      g_snprintf(summary, sizeof(summary), "samples=%llu paints=%llu mean_draw_ms=%.2f max_draw_ms=%.2f", (unsigned long long)incoming,
                 (unsigned long long)perf->paints, perf->paints ? (double)perf->total_us / perf->paints / 1000. : 0., (double)perf->max_us / 1000.);
      rr_gtk_profile_metric(kind[0] == 'R' ? "RF-spectrum" : "AF-spectrum", summary);
   }
   if (kind[0] == 'R') {
      spectrum_rf_received = 0;
   } else {
      spectrum_af_received = 0;
   }
   *perf = (spectrum_perf_t){.since_us = now};
}

/* Cairo coordinates are GTK logical pixels. Unlike native GTK fonts,
 * Cairo text is not scaled by gtk-xft-dpi, so use the shared UI geometry
 * multiplier for axes, hover labels and their hit-test margins. */
extern double gtk_ui_geometry_scale(void);
extern double gtk_ui_font_scale(void);
static double spectrum_ui_scale(void) {
   return CLAMP(gtk_ui_font_scale(), .75, 3.);
}
static int spectrum_axis_height(void) {
   return (int)round(SPECTRUM_AXIS_HEIGHT * MAX(spectrum_ui_scale(), CLAMP(gtk_ui_geometry_scale(), .75, 3.)));
}
static int spectrum_tick_intervals(int width) {
   double logical = width / spectrum_ui_scale();
   return logical < 340 ? 1 : logical < 640 ? 2 : 4;
}
/* Both views render in frequency/age coordinates. Horizontal flow
 * reflects across the anti-diagonal: low frequencies at the bottom,
 * newest history at the right. Keep labels upright in physical space. */
static rr_waterfall_geometry spectrum_geometry(GtkWidget *widget, unsigned flow) {
   return rr_waterfall_geometry_make(gtk_widget_get_allocated_width(widget),
      gtk_widget_get_allocated_height(widget), flow != 0,
      spectrum_axis_height(), (int)ceil(100 * spectrum_ui_scale()));
}
static void spectrum_geometry_begin(cairo_t *cr, const rr_waterfall_geometry *g) {
   cairo_save(cr);
   if (g->horizontal) {
      cairo_matrix_t m;
      cairo_matrix_init(&m, 0, -1, -1, 0, g->height, g->width);
      cairo_transform(cr, &m);
   }
}
/* The inverse linear transform is identical to the forward one. Use it
 * only around text, after translating to an anchor in plot coordinates. */
static void spectrum_upright(cairo_t *cr, double x, double y) {
   cairo_translate(cr, x, y);
   cairo_matrix_t m;
   cairo_matrix_init(&m, 0, -1, -1, 0, 0, 0);
   cairo_transform(cr, &m);
}
static void spectrum_axis_label(cairo_t *cr, const rr_waterfall_geometry *g,
                                double frequency_x, const char *label) {
   cairo_text_extents_t ext;
   cairo_text_extents(cr, label, &ext);
   if (!g->horizontal) {
      const double tx = CLAMP(frequency_x - ext.width / 2., 2.,
                              MAX(2., g->width - ext.width - 2.));
      cairo_move_to(cr, tx, g->height - 7);
      cairo_show_text(cr, label);
      return;
   }
   /* The frequency scale is on the left; label baselines are clamped
    * against top and bottom independently of the history-axis length. */
   cairo_save(cr);
   spectrum_upright(cr, frequency_x, g->height);
   const double physical_y = g->width - frequency_x;
   const double baseline = CLAMP(physical_y - ext.y_bearing / 2.,
      -ext.y_bearing + 2., MAX(-ext.y_bearing + 2., g->width - 2.));
   cairo_move_to(cr, 4., baseline - physical_y);
   cairo_show_text(cr, label);
   cairo_restore(cr);
}
/* Shared cursor marker and upright readout in both flow directions. */
static void spectrum_hover_label(cairo_t *cr, const rr_waterfall_geometry *g,
                                 double x, const char *label) {
   cairo_save(cr);
   cairo_set_source_rgba(cr, .95, .95, .95, .65);
   cairo_set_line_width(cr, 1);
   cairo_move_to(cr, x + .5, 0);
   cairo_line_to(cr, x + .5, g->plot_height);
   cairo_stroke(cr);
   cairo_set_font_size(cr, SPECTRUM_HOVER_FONT * spectrum_ui_scale());
   cairo_text_extents_t ext;
   cairo_text_extents(cr, label, &ext);
   double tx = CLAMP(x - ext.width / 2, 5., MAX(5., g->width - ext.width - 9.));
   double baseline = 27.;
   if (g->horizontal) {
      spectrum_upright(cr, x, g->plot_height);
      tx = 5.;
      const double physical_y = g->width - x;
      baseline = CLAMP(physical_y, -ext.y_bearing + 5.,
                       MAX(-ext.y_bearing + 5., g->width - 5.)) - physical_y;
   }
   cairo_set_source_rgba(cr, 0, 0, 0, .85);
   cairo_rectangle(cr, tx - 4, baseline + ext.y_bearing - 4,
                   ext.width + 8, ext.height + 8);
   cairo_fill(cr);
   cairo_set_source_rgb(cr, 1, 1, 1);
   cairo_move_to(cr, tx, baseline);
   cairo_show_text(cr, label);
   cairo_restore(cr);
}
static void spectrum_plot_text(cairo_t *cr, const rr_waterfall_geometry *g,
                               double x, double y, const char *label) {
   cairo_save(cr);
   if (g->horizontal) {
      spectrum_upright(cr, g->width, g->plot_height);
   }
   cairo_move_to(cr, x, y);
   cairo_show_text(cr, label);
   cairo_restore(cr);
}
static gboolean spectrum_fullscreen_key(GtkWidget *window, GdkEventKey *event, gpointer unused) {
   (void)unused;
   if (event->keyval == GDK_KEY_Escape) {
      gtk_widget_destroy(window);
      return TRUE;
   }
   return FALSE;
}

/* Auto is stored as 4; explicit levels 0..3 bypass adaptation.
 * Sampling the actual painter cost avoids GPU-model guessing. */
#define WATERFALL_3D_AUTO 4u
typedef struct {
   unsigned level,slow,fast,samples,gpu_frames;
   gint64 last_change_us;
} waterfall_auto_quality_t;
static unsigned waterfall_3d_quality(unsigned preference,
                                      waterfall_auto_quality_t *state) {
   if(preference!=WATERFALL_3D_AUTO)return MIN(preference,3u);
   if(!state->samples && !state->last_change_us)state->level=2;
   return MIN(state->level,3u);
}
static gboolean waterfall_3d_quality_sample(unsigned preference,
   waterfall_auto_quality_t *state,gint64 elapsed_us) {
   if(preference!=WATERFALL_3D_AUTO || elapsed_us<=0)return FALSE;
   const gint64 now=g_get_monotonic_time();
   if(!state->samples && !state->last_change_us)state->level=2;
   state->samples++;
   /* Lower quickly on repeated >18ms frames; only raise after sustained
    * <6.5ms frames. Hold every change for 2s to avoid oscillation. */
   if(elapsed_us>18000) {
      state->slow++;
      state->fast=0;
   } else if(elapsed_us<6500) {
      state->fast++;
      if(state->slow)state->slow--;
   } else {
      state->slow=state->fast=0;
   }
   if(now-state->last_change_us<2000000)return FALSE;
   if(state->slow>=4 && state->level>0) {
      state->level--;
      state->last_change_us=now;
      state->slow=state->fast=0;
      return TRUE;
   }
   if(state->fast>=30 && state->level<3) {
      state->level++;
      state->last_change_us=now;
      state->slow=state->fast=0;
      return TRUE;
   }
   return FALSE;
}
typedef struct {
   char *server, *room;
   char *member;
   char *gain_setting_key;
   char *palette_setting_key, *history_scale_key;
   char *origin_2d_key, *origin_3d_key;
   unsigned origin_2d, origin_3d, history_scale;
   GtkWidget *fullscreen, *fullscreen_drawing;
   GtkWidget *drawing, *mode, *gain, *source;
   GtkWidget *hover_widget;
   double hover_x, hover_y;
   unsigned preferred_span_hz, palette_index, style, dimension;
   unsigned perspective_angle, perspective_height, perspective_depth, perspective_quality;
   waterfall_auto_quality_t auto_quality;
   char *perspective_angle_key, *perspective_height_key, *perspective_depth_key,
        *perspective_quality_key;
   char *dimension_setting_key;
   char *span_setting_key, *pan_setting_key;
   uint32_t max_hz, fft_rate_hz; /* useful band and actual FFT clock */
   double pan_hz, drag_start_x, drag_start_pan;
   bool dragging, drag_moved;
   float rows[HISTORY][RR_AF_BINS];
   float current[RR_AF_BINS];
   float left[HISTORY][RR_AF_BINS], right[HISTORY][RR_AF_BINS];
   float current_left[RR_AF_BINS], current_right[RR_AF_BINS];
   bool stereo;
   bool source_refreshing, graph_owned;
   char *source_inventory;
   unsigned head, count;
   guint timer;
   bool listening, af_pending;
   gint64 af_requested_at, af_last_ready_at;
   guint64 af_request_id;
   rr_event_token_t af_result_token, streams_token;
   char source_id[64];
   char source_mode;
   gint64 streams_requested_at;
   double display_gain_db, exaggeration;
   char *exaggeration_key;
   unsigned modem_rx_hz, modem_tx_hz;
   GtkWidget *modem_rx_spin, *modem_tx_spin;
} spectrum_panel_t;
static GList *af_viewers;
/* Display-only contrast around a low-level pivot; 1x is unchanged. */
static double waterfall_exaggerate(double v,double factor) {
   return CLAMP(.20+(v-.20)*CLAMP(factor,1.,5.),0.,1.);
}
static double waterfall_exaggeration_load(const char *key) {
   char *saved=rrclient_database_setting_get(key),*end=NULL;
   double n=saved?g_ascii_strtod(saved,&end):1.;
   if(!saved || end==saved || *end || !isfinite(n))n=1.;
   g_free(saved);
   return CLAMP(n,1.,5.);
}
static double level(float db, double gain_db) {
   /* The FFT normalization uses 8192, half the signed 16-bit full scale. Correct the reference, then show a fixed -90..-30 dBFS window. */
   return CLAMP((db + 30.0 + gain_db) / 60.0, 0.0, 1.0);
}

/* AF/RF share the palette catalog, not the selected viewer preference. */
/* AF and RF windows carry separate settings, saved in client SQLite. */
static unsigned waterfall_pref(const char *key, unsigned fallback, unsigned max) {
   char *saved = rrclient_database_setting_get(key);
   unsigned value = fallback;

   if (saved && *saved) {
      char *end = NULL;
      unsigned long n = strtoul(saved, &end, 10);

      if (end && !*end && n <= max) {
         value = (unsigned)n;
      }
   }
   g_free(saved);

   return value;
}

/* Persist presentation gain per viewer; new-view defaults live solely in
 * defconfig. Bad/stale values cannot drive a GTK range outside its bounds. */
static double waterfall_gain_load(const char *key, const char *default_key,
                                  double min, double max) {
   const char *configured = cfg_get(default_key);
   char *saved = key ? rrclient_database_setting_get(key) : NULL;
   const char *source = saved && *saved ? saved : configured;
   char *end = NULL;
   double gain = source ? g_ascii_strtod(source, &end) : 0.0;
   if (!source || end == source || *end || !isfinite(gain)) {
      gain = configured ? g_ascii_strtod(configured, NULL) : 0.0;
   }
   g_free(saved);
   return CLAMP(gain, min, max);
}

static void waterfall_gain_save(const char *key, double gain) {
   if (!key || !isfinite(gain)) return;
   char value[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(value, sizeof(value), gain);
   rrclient_database_setting_set(key, value);
}

/* Anonymous AF viewers get independent, reusable slots, like RF zoom. */
static char *af_gain_key(const spectrum_panel_t *self) {
   if (self->member && *self->member) {
      char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, self->member, -1);
      char *key = g_strdup_printf("ui.waterfall.af.gain.%s", hash);
      g_free(hash);
      return key;
   }
   for (unsigned slot = 0; ; ++slot) {
      char *key = g_strdup_printf("ui.waterfall.af.gain.standalone.%u", slot);
      gboolean used = FALSE;
      for (GList *it = af_viewers; it; it = it->next) {
         const spectrum_panel_t *other = it->data;
         if (other != self && !g_strcmp0(other->gain_setting_key, key)) {
            used = TRUE;
            break;
         }
      }
      if (!used) return key;
      g_free(key);
   }
}

static char *waterfall_view_key(const char *gain_key, const char *kind, const char *setting) {
   const char *identity = strrchr(gain_key, '.');
   /* Standalone identities include the ordinal as well as the word standalone. */
   const char *prefix = !strcmp(kind, "af") ? "ui.waterfall.af.gain." : "ui.waterfall.rf.gain.";
   if (g_str_has_prefix(gain_key, prefix)) {
      identity = gain_key + strlen(prefix);
   } else {
      identity = identity ? identity + 1 : gain_key;
   }
   return g_strdup_printf("ui.waterfall.%s.%s.%s", kind, setting, identity);
}
static char *waterfall_palette_key(const char *gain_key, const char *kind) {
   return waterfall_view_key(gain_key, kind, "palette");
}
static unsigned waterfall_palette_load(const char *key, const char *legacy, unsigned max) {
   return waterfall_pref(key, waterfall_pref(legacy, 0, G_N_ELEMENTS(palettes) - 1), max);
}
static void waterfall_save(const char *key, unsigned value) {
   char buf[24];
   g_snprintf(buf, sizeof(buf), "%u", value);
   rrclient_database_setting_set(key, buf);
}

typedef struct {
   unsigned *value;
   char *key;
   GtkWidget *drawing;
   GtkWidget **fullscreen;
   unsigned index;
} waterfall_option_t;
static void waterfall_option_activate(GtkCheckMenuItem *item, gpointer user) {
   if (!gtk_check_menu_item_get_active(item)) {
      return;
   }
   waterfall_option_t *opt = user;
   *opt->value = opt->index;
   waterfall_save(opt->key, opt->index);
   waterfall_gpu_queue(opt->drawing);
   if (opt->fullscreen && *opt->fullscreen)
      waterfall_gpu_queue(*opt->fullscreen);
}

static void waterfall_option_free(gpointer data, GClosure *closure) {
   (void)closure;
   waterfall_option_t *opt = data;
   g_free(opt->key);
   g_free(opt);
}

typedef struct {
   double *value;
   char *key;
   GtkWidget *drawing;
   GtkWidget **fullscreen;
} wf_exaggeration_control_t;
static void wf_exaggeration_changed(GtkRange *range,gpointer user) {
   wf_exaggeration_control_t *control=user;
   *control->value=CLAMP(gtk_range_get_value(range),1.,5.);
   waterfall_gain_save(control->key,*control->value);
   waterfall_gpu_queue(control->drawing);
   if(control->fullscreen && *control->fullscreen)
      waterfall_gpu_queue(*control->fullscreen);
}
static void wf_exaggeration_control_destroy(gpointer data) {
   wf_exaggeration_control_t *control=data;
   g_free(control->key);
   g_free(control);
}
static gboolean wf_exaggeration_dialog_idle(gpointer user) {
   wf_exaggeration_control_t *control=user;
   /* Wait until GtkMenuShell releases its mouse/keyboard grab. Otherwise
    * the scale inside even a separate dialog may still refuse dragging. */
   GtkWidget *toplevel=gtk_widget_get_toplevel(control->drawing);
   GtkWindow *parent=GTK_IS_WINDOW(toplevel)?GTK_WINDOW(toplevel):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Waterfall Exaggeration",
      parent,GTK_DIALOG_DESTROY_WITH_PARENT,"_Close",GTK_RESPONSE_CLOSE,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
   gtk_container_set_border_width(GTK_CONTAINER(box),12);
   GtkWidget *label=gtk_label_new("Exaggeration (1.0× = normal, 5.0× = maximum)");
   GtkWidget *scale=gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,1.,5.,.1);
   gtk_scale_set_digits(GTK_SCALE(scale),1);
   gtk_widget_set_size_request(scale,250,-1);
   gtk_range_set_value(GTK_RANGE(scale),*control->value);
   gtk_widget_set_tooltip_text(scale,
      "Display-only peak contrast; no changes to audio, FFT or input level.");
   gtk_box_pack_start(GTK_BOX(box),label,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(box),scale,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(area),box);
   /* Live updates while dragging; controls are owned by the menu item, which
    * remains alive during this nested GTK dialog event loop. */
   g_signal_connect(scale,"value-changed",
                    G_CALLBACK(wf_exaggeration_changed),control);
   gtk_widget_show_all(dialog);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
   return G_SOURCE_REMOVE;
}
static void wf_exaggeration_menu_activate(GtkMenuItem *item,gpointer user) {
   (void)item;
   wf_exaggeration_control_t *original=user;
   /* The menu item may be destroyed when its menu is dismissed. The idle
    * callback therefore owns its own copy of the preference binding. */
   wf_exaggeration_control_t *control=g_new0(wf_exaggeration_control_t,1);
   *control=*original;
   control->key=g_strdup(original->key);
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,wf_exaggeration_dialog_idle,
      control,wf_exaggeration_control_destroy);
}
static GtkWidget *waterfall_exaggeration_item(double *value,const char *key,
      GtkWidget *drawing,GtkWidget **fullscreen) {
   GtkWidget *item=gtk_menu_item_new_with_label("Exaggeration…");
   wf_exaggeration_control_t *control=g_new0(wf_exaggeration_control_t,1);
   control->value=value;
   control->key=g_strdup(key);
   control->drawing=drawing;
   control->fullscreen=fullscreen;
   g_object_set_data_full(G_OBJECT(item),"rr-wf-exaggeration-control",
      control,(GDestroyNotify)wf_exaggeration_control_destroy);
   g_signal_connect(item,"activate",
      G_CALLBACK(wf_exaggeration_menu_activate),control);
   return item;
}
static GtkWidget *waterfall_menu(const char *const *names, unsigned count, unsigned selected, unsigned *value, const char *key, GtkWidget *drawing, GtkWidget **fullscreen) {
   GtkWidget *menu = gtk_menu_new();
   GSList *group = NULL;

   for (unsigned i = 0; i < count; i++) {
      GtkWidget *item = gtk_radio_menu_item_new_with_label(group, names[i]);
      group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   }
   /* Finish radio group construction before installing callbacks; changing
    * the selected item while building it must not rewrite saved settings. */
   GList *items = gtk_container_get_children(GTK_CONTAINER(menu));
   GtkWidget *active = g_list_nth_data(items, MIN(selected, count - 1));
   if (active) {
      gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(active), TRUE);
   }
   unsigned i = 0;
   for (GList *it = items; it; it = it->next, i++) {
      waterfall_option_t *opt = g_new0(waterfall_option_t, 1);
      opt->value = value;
      opt->key = g_strdup(key);
      opt->drawing = drawing;
      opt->fullscreen = fullscreen;
      opt->index = i;
      g_signal_connect_data(it->data, "toggled", G_CALLBACK(waterfall_option_activate), opt, waterfall_option_free, 0);
   }
   g_list_free(items);
   return menu;
}

static void waterfall_origin_load(char **key,unsigned *origin,
                                  const char *gain_key,const char *kind,
                                  const char *mode,unsigned fallback) {
   g_free(*key);
   *key=waterfall_view_key(gain_key,kind,mode);
   /* Honor the previous per-view flow preference on first use, without
    * linking the independent 2D and 3D origin choices thereafter. */
   char *legacy_key=waterfall_view_key(gain_key,kind,"flow");
   const unsigned legacy_flow=waterfall_pref(legacy_key,0,1);
   g_free(legacy_key);
   const unsigned migrated=legacy_flow ?
      (!strcmp(mode,"origin-2d")?WF_ORIGIN_RIGHT:WF_ORIGIN_LEFT) : fallback;
   *origin=waterfall_pref(*key,migrated,WF_ORIGIN_RIGHT);
}
static GtkWidget *waterfall_origin_menu(unsigned *origin,const char *key,
                                        const char *mode,GtkWidget *drawing,
                                        GtkWidget **fullscreen) {
   static const char *const names[]={"Top","Bottom","Left","Right"};
   GtkWidget *item=gtk_menu_item_new_with_label(mode);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(item),
      waterfall_menu(names,G_N_ELEMENTS(names),*origin,origin,key,drawing,fullscreen));
   return item;
}
static void waterfall_history_scale_load(char **key,unsigned *scale,
                                         const char *gain_key,const char *kind) {
   g_free(*key);
   *key=waterfall_view_key(gain_key,kind,"2d-history-scale");
   *scale=waterfall_pref(*key,0,3);
}
static GtkWidget *waterfall_history_scale_menu(unsigned *scale,const char *key,
                                         GtkWidget *drawing,GtkWidget **fullscreen) {
   static const char *const labels[]={
      "Accurate (2 px / row)","Relaxed (4 px / row)",
      "Sparse (8 px / row)","Classic stretch (48 AF / 32 RF rows)"
   };
   GtkWidget *item=gtk_menu_item_new_with_label("2D history scale");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(item),
      waterfall_menu(labels,G_N_ELEMENTS(labels),*scale,scale,key,drawing,fullscreen));
   return item;
}
static const char *const af_styles[] = {"Spectrum + Waterfall", "Spectrum", "Waterfall", "Bars", "Waterfall + Bars"};

static const char *const rf_styles[] = {"Waterfall", "Spectrum", "Spectrum + Waterfall"};
/* AF offers the old channel-specific rendering as an explicit option;
 * it must never silently override a selected ordinary palette. */
#define AF_STEREO_PALETTE G_N_ELEMENTS(palettes)
static GtkWidget *waterfall_palette_menu(unsigned selected, unsigned *value, const char *key, GtkWidget *drawing, GtkWidget **fullscreen, gboolean af) {
   const char *names[G_N_ELEMENTS(palettes) + 1];

   for (unsigned i = 0; i < G_N_ELEMENTS(palettes); i++) {
      names[i] = palettes[i].name;
   }
   names[AF_STEREO_PALETTE] = "Stereo L/R (cyan/amber)";
   return waterfall_menu(names, G_N_ELEMENTS(palettes) + (af ? 1 : 0), selected, value, key, drawing, fullscreen);
}

static uint32_t palette_pixel(double v,unsigned selected_palette) {
   return 0xff000000u | rr_waterfall_palette_rgb(v,selected_palette);
}

static gboolean af_context_menu(GtkWidget *widget, GdkEventButton *event, gpointer data);
/* Offset tuning is UI state until the modem catalog/control API exists. This never keys PTT or changes physical CAT tuning.
 */
static bool af_in_modem_mode(void) {
   const char *mode = rr_cat_property(NULL, "mode", NULL);

   return mode && (!strncmp(mode, "M-", 2) || !strcmp(mode, "MFM") || !strncmp(mode, "D-", 2) || !strcmp(mode, "DFM"));
}

/* The FFT is always 0..8 kHz. The display instead uses the selected source's true upstream Nyquist, and zoom/panning remain within it. */
static unsigned af_limit(const spectrum_panel_t *p) {
   unsigned nyquist = p->fft_rate_hz ? p->fft_rate_hz / 2 : RR_AF_MAX_HZ;
   return p->max_hz && p->max_hz <= nyquist ? p->max_hz : nyquist;
}

static void af_view_bounds(const spectrum_panel_t *p, double *low, double *high) {
   rr_af_view_bounds(p->preferred_span_hz, p->pan_hz, af_limit(p), low, high);
}

static void af_view_settings_load(spectrum_panel_t *p) {
   /* The gain key already owns the stable member or standalone identity. */
   const char *identity = p->gain_setting_key + strlen("ui.waterfall.af.gain.");
   g_free(p->span_setting_key);
   g_free(p->pan_setting_key);
   p->span_setting_key = g_strdup_printf("ui.waterfall.af.span-hz.%s", identity);
   p->pan_setting_key = g_strdup_printf("ui.waterfall.af.pan-hz.%s", identity);
   char *saved = rrclient_database_setting_get(p->span_setting_key);
   p->preferred_span_hz = rr_af_span_decode(saved);
   g_free(saved);
   saved = rrclient_database_setting_get(p->pan_setting_key);
   p->pan_hz = rr_af_pan_decode(saved);
   g_free(saved);
}

static void af_view_redraw(spectrum_panel_t *p) {
   waterfall_gpu_queue(p->drawing);
   if (p->fullscreen_drawing) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
}

static void af_view_set_span(spectrum_panel_t *p, unsigned span) {
   p->preferred_span_hz = CLAMP(span, RR_AF_VIEW_MIN_HZ, RR_AF_VIEW_MAX_HZ);
   p->pan_hz = 0.;
   waterfall_save(p->span_setting_key, p->preferred_span_hz);
   waterfall_gain_save(p->pan_setting_key, p->pan_hz);
   af_view_redraw(p);
}

/* Sample at a *screen* pixel, not the next integer FFT bin. This
 * prevents stair-step spectrum peaks and checkerboard waterfall columns
 * without doing another FFT or adding PCM-side work. Frequency axes and
 * clicks retain the same source-Nyquist/zoom mapping. */
static double af_fractional_bin(const spectrum_panel_t *p,
                                double x, int width) {
   double low, high;
   af_view_bounds(p, &low, &high);
   const double nyquist=p->fft_rate_hz ? p->fft_rate_hz*.5 : RR_AF_MAX_HZ;
   const double hz=low+(high-low)*CLAMP(x/MAX(1.,width-1.),0.,1.);
   return CLAMP(hz*(RR_AF_BINS-1.)/MAX(1.,nyquist),
                0.,RR_AF_BINS-1.);
}
static double af_sample_db(const float *bins,double index) {
   const unsigned first=(unsigned)index;
   const unsigned second=MIN(first+1,RR_AF_BINS-1);
   const double part=index-first;
   return bins[first]*(1.-part)+bins[second]*part;
}

/* A subpixel signal must survive when several source FFT bins share one
 * display column. Interpolate only while magnified; when compressed, use
 * the strongest real bin intersecting the pixel footprint. No synthetic
 * frequency resolution or extra audio-side DSP is introduced. */
static double af_pixel_db(const float *bins,double center,double half_span) {
   if(half_span<=.5)
      return af_sample_db(bins,center);
   const unsigned first=(unsigned)CLAMP(ceil(center-half_span),0.,RR_AF_BINS-1.);
   const unsigned last=(unsigned)CLAMP(floor(center+half_span),0.,RR_AF_BINS-1.);
   if(first>last)
      return af_sample_db(bins,center);
   double peak=bins[first];
   for(unsigned i=first+1;i<=last;i++)
      peak=MAX(peak,bins[i]);
   return peak;
}
static double af_hz_to_x(const spectrum_panel_t *p, unsigned hz, int width) {
   double low, high;
   af_view_bounds(p, &low, &high);

   return width > 1 ? ((double)hz - low) * (width - 1.) / (high - low) : 0.;
}

static unsigned af_x_to_hz(const spectrum_panel_t *p, double x, int width) {
   if (width < 2) {
      return 0;
   }
   double low, high;
   af_view_bounds(p, &low, &high);
   double hz = low + CLAMP(x, 0., width - 1.) * (high - low) / (width - 1.);

   return (unsigned)CLAMP(round(hz), 0., (double)af_limit(p));
}

static void af_offset_update(spectrum_panel_t *p, bool tx, unsigned hz);
static void af_pan_move(spectrum_panel_t *p, double x, int width) {
   if (!p->dragging || width < 2) {
      return;
   }
   double low, high;
   af_view_bounds(p, &low, &high);
   double span = high - low;

   if (span >= af_limit(p)) {
      return;
   }

   if (fabs(x - p->drag_start_x) > 3.) {
      p->drag_moved = true;
   }

   if (!p->drag_moved) {
      return;
   }
   double offset = (p->drag_start_x - x) * span / (width - 1.);
   double max_pan = af_limit(p) - span;
   double next = CLAMP(p->drag_start_pan + offset, 0., max_pan);

   if (p->pan_hz != next) {
      p->pan_hz = next;
      af_view_redraw(p);
   }
}

/* One input window spans the entire AF drawing, including the trace and
 * the spectrogram. Overlay buttons remain separate siblings. */
static GtkWidget *af_input_drawing(GtkWidget *input) {
   GtkWidget *drawing = g_object_get_data(G_OBJECT(input), "rr-af-drawing");
   if(!drawing)
      drawing=g_object_get_data(G_OBJECT(input),"rr-wf-drawing");
   return drawing ? drawing : input;
}
static gboolean af_motion(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   spectrum_panel_t *p = data;
   widget = af_input_drawing(widget);
   if (p->hover_widget && p->hover_widget != widget) {
      gtk_widget_queue_draw(p->hover_widget);
   }
   p->hover_widget = widget;
   p->hover_x = event->x;
   p->hover_y = event->y;
   if (p->dragging && (event->state & GDK_BUTTON1_MASK)) {
      const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
      af_pan_move(p, rr_waterfall_frequency_x(&g, event->x, event->y), g.width);
   }
   gtk_widget_queue_draw(widget);
   return TRUE;
}
static gboolean af_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
   spectrum_panel_t *p = data;
   /* Moving into a child render window is not leaving the waterfall. */
   if(event->detail == GDK_NOTIFY_INFERIOR)return FALSE;
   widget = af_input_drawing(widget);
   if (p->hover_widget == widget) {
      p->hover_widget = NULL;
      gtk_widget_queue_draw(widget);
   }
   return FALSE;
}

static gboolean af_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   spectrum_panel_t *p = data;
   widget = af_input_drawing(widget);

   if (event->button != 1 || !p->dragging) {
      return FALSE;
   }
   const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
   af_pan_move(p, rr_waterfall_frequency_x(&g, event->x, event->y), g.width);
   p->dragging = false;
   if (p->drag_moved) {
      waterfall_gain_save(p->pan_setting_key, p->pan_hz);
   }

   if (!p->drag_moved && !(event->state & GDK_CONTROL_MASK) &&
       rr_waterfall_plot_contains(&g, event->x, event->y) && af_in_modem_mode()) {
      unsigned hz = af_x_to_hz(p, rr_waterfall_frequency_x(&g, event->x, event->y), g.width);
      af_offset_update(p, !!(event->state & GDK_SHIFT_MASK), hz);
   }

   return TRUE;
}

static void af_offset_update(spectrum_panel_t *p, bool tx, unsigned hz) {
   hz = MIN(hz, af_limit(p));
   GtkWidget *spin = tx ? p->modem_tx_spin : p->modem_rx_spin;
   unsigned *current = tx ? &p->modem_tx_hz : &p->modem_rx_hz;

   if (*current != hz) {
      *current = hz;
      waterfall_save(tx ? "modem.af.tx-offset-hz" : "modem.af.rx-offset-hz", hz);
   }

   if (spin && gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin)) != (int)hz) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), hz);
   }

   if (p->drawing) {
      waterfall_gpu_queue(p->drawing);
   }
}

static void af_spin_changed(GtkSpinButton *spin, gpointer data) {
   spectrum_panel_t *p = data;
   af_offset_update(p, GTK_WIDGET(spin) == p->modem_tx_spin, (unsigned)gtk_spin_button_get_value_as_int(spin));
}

static gboolean draw_spectrum(GtkWidget *widget, cairo_t *cr, gpointer data);
static gboolean af_click(GtkWidget *widget, GdkEventButton *event, gpointer data);
static GtkWidget *af_input_new(GtkWidget *drawing, spectrum_panel_t *p) {
   GtkWidget *input = gtk_event_box_new();
   gtk_event_box_set_visible_window(GTK_EVENT_BOX(input), FALSE);
   gtk_event_box_set_above_child(GTK_EVENT_BOX(input), TRUE);
   gtk_widget_set_hexpand(input, TRUE);
   gtk_widget_set_vexpand(input, TRUE);
   gtk_widget_set_halign(drawing, GTK_ALIGN_FILL);
   gtk_widget_set_valign(drawing, GTK_ALIGN_FILL);
   gtk_widget_add_events(input, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
      GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
   g_object_set_data(G_OBJECT(input), "rr-af-drawing", drawing);
   gtk_container_add(GTK_CONTAINER(input), waterfall_gpu_surface(drawing,p,FALSE));
   /* A GtkGLArea has its own native GdkWindow. In accelerated 3D mode
    * it can receive pointer events before the outer event box, unlike
    * the old Cairo-only drawing. Attach to both possible event targets.
    * Returning TRUE for a handled right click prevents duplicate popups
    * if the event propagates to the parent event box. */
   GtkWidget *targets[] = { drawing,
#ifdef RR_WATERFALL_GPU_GL
      g_object_get_data(G_OBJECT(drawing),"rr-wf-gl-area"),
#endif
   };
   for(guint i=0;i<G_N_ELEMENTS(targets);i++) {
      GtkWidget *target=targets[i];
      if(!target)continue;
      gtk_widget_add_events(target,GDK_BUTTON_PRESS_MASK |
         GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
      g_signal_connect(target,"button-press-event",G_CALLBACK(af_click),p);
      g_signal_connect(target,"button-release-event",G_CALLBACK(af_release),p);
      g_signal_connect(target,"motion-notify-event",G_CALLBACK(af_motion),p);
      g_signal_connect(target,"leave-notify-event",G_CALLBACK(af_leave),p);
   }
   g_signal_connect(input, "button-press-event", G_CALLBACK(af_click), p);
   g_signal_connect(input, "button-release-event", G_CALLBACK(af_release), p);
   g_signal_connect(input, "motion-notify-event", G_CALLBACK(af_motion), p);
   g_signal_connect(input, "leave-notify-event", G_CALLBACK(af_leave), p);
   g_signal_connect(drawing, "draw", G_CALLBACK(draw_spectrum), p);
   return input;
}
static void af_fullscreen_closed(GtkWidget *window, gpointer data) {
   (void)window;
   spectrum_panel_t *p = data;
   if (p->hover_widget == p->fullscreen_drawing) {
      p->hover_widget = NULL;
   }
   p->fullscreen = p->fullscreen_drawing = NULL;
   p->dragging = false;
}

static void af_fullscreen_toggle(spectrum_panel_t *p) {
   if (p->fullscreen) {
      gtk_widget_destroy(p->fullscreen);
      return;
   }
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *drawing = waterfall_drawing_new();
   p->fullscreen = window;
   p->fullscreen_drawing = drawing;
   gtk_window_set_title(GTK_WINDOW(window), "RustyRig AF Waterfall");
   gtk_container_add(GTK_CONTAINER(window), af_input_new(drawing, p));
   g_signal_connect(window, "destroy", G_CALLBACK(af_fullscreen_closed), p);
   g_signal_connect(window, "key-press-event", G_CALLBACK(spectrum_fullscreen_key), NULL);
   gtk_window_fullscreen(GTK_WINDOW(window));
   gtk_widget_show_all(window);
   gtk_window_present(GTK_WINDOW(window));
}

static gboolean af_click(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   spectrum_panel_t *p = data;
   widget = af_input_drawing(widget);

   if (event->button == 1 && (event->state & GDK_CONTROL_MASK)) {
      p->dragging = false;
      if (event->type == GDK_2BUTTON_PRESS) {
         af_fullscreen_toggle(p);
      }
      return TRUE;
   }
   if (event->type == GDK_BUTTON_PRESS && event->button == 1) {
      p->dragging = p->drag_moved = false;
      const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
      if (!rr_waterfall_plot_contains(&g, event->x, event->y)) return TRUE;
      p->dragging = true;
      p->drag_start_x = rr_waterfall_frequency_x(&g, event->x, event->y);
      double low, high;
      af_view_bounds(p, &low, &high);
      p->drag_start_pan = low;

      return TRUE;
   }

   return af_context_menu(widget, event, data);
}

/* A display-only complexity budget: fewer sampled frequency columns and
 * fewer *drawn* history ridges. All source FFT and history data are retained. */
static unsigned waterfall_3d_columns(int width,unsigned quality) {
   static const unsigned budgets[]={48,96,160,256};
   return MIN((unsigned)MAX(8,width),budgets[MIN(quality,3)]);
}
static unsigned waterfall_3d_row_stride(unsigned quality) {
   static const unsigned stride[]={4,2,1,1};
   return stride[MIN(quality,3)];
}
static unsigned waterfall_3d_drawn_rows(unsigned visible,unsigned stride) {
   return (visible+stride-1)/stride;
}
/* Time geometry uses a fixed pitch even with only a few received rows.
 * When enlarged, the extra projected depth exposes additional samples. */
static unsigned waterfall_3d_visible_rows(unsigned count,unsigned limit,
                                           double projected_depth) {
   const unsigned fit=MAX(1,(unsigned)ceil(MAX(1.,projected_depth)/
                                       WATERFALL_3D_ROW_PX));
   return MIN(MIN(count,limit),fit);
}
/* 3D perspective is a presentation of the same FFT history, not another
 * signal-processing path. Each ribbon segment takes its own palette color
 * from its measured frequency bin; a single max-per-row color obscures
 * weak adjacent signals and looks nothing like an SDR relief display. */
static void af_draw_perspective(cairo_t *cr,spectrum_panel_t *p,
                                int width,int height) {
   const int columns=(int)waterfall_3d_columns(width,waterfall_3d_quality(p->perspective_quality,&p->auto_quality));
   const unsigned stride=waterfall_3d_row_stride(waterfall_3d_quality(p->perspective_quality,&p->auto_quality));
   const unsigned max_rows[]={48,160,HISTORY};
   const double depth_ratios[]={.40,.57,.70};
   const double projected_depth=height*depth_ratios[MIN(p->perspective_angle,2)];
   const unsigned visible=waterfall_3d_visible_rows(p->count,
               max_rows[MIN(p->perspective_depth,2)],projected_depth);
   const unsigned ridges=waterfall_3d_drawn_rows(visible,stride);
   const double lean[]={.055,.12,.20};
   const double depth[]={.40,.57,.70};
   const double reliefs[]={.23,.36,.49};
   const double side=MAX(5.,width*.012);
   const double skew=lean[MIN(p->perspective_angle,2)]*width;
   const double depth_y=depth[MIN(p->perspective_angle,2)]*height;
   const double front_width=MAX(1.,width-skew-side*2);
   const double floor_y=height-5.;
   const double relief=height*reliefs[MIN(p->perspective_height,2)];
   const double half_bin=fabs(af_fractional_bin(p,1.,columns)-
                              af_fractional_bin(p,0.,columns))*.5;
   const unsigned palette=p->palette_index==AF_STEREO_PALETTE ?
                          0:p->palette_index;
   double values[257];
   cairo_save(cr);
   cairo_rectangle(cr,0,0,width,height);
   cairo_clip(cr);
   cairo_set_antialias(cr,CAIRO_ANTIALIAS_BEST);
   /* Receding frequency/time floor grid. */
   cairo_set_source_rgba(cr,.42,.62,.75,.20);
   cairo_set_line_width(cr,1.);
   for(int i=0;i<=6;i++) {
      const double d=i/6.;
      const double x=side+d*skew, y=floor_y-d*depth_y;
      cairo_move_to(cr,x,y);
      cairo_line_to(cr,x+front_width,y);
   }
   for(int i=0;i<=8;i++) {
      const double x=side+front_width*i/8.;
      cairo_move_to(cr,x,floor_y);
      cairo_line_to(cr,x+skew,floor_y-depth_y);
   }
   cairo_stroke(cr);
   /* Oldest first for painter-correct occlusion; newest ridge on top. */
   for(int ridge=(int)ridges-1;ridge>=0;ridge--) {
      const unsigned age=(unsigned)ridge*stride;
      const float *bins=p->rows[(p->head+HISTORY-1-age)%HISTORY];
      const double d=MIN(1.,age*WATERFALL_3D_ROW_PX/MAX(1.,depth_y));
      const double x0=side+d*skew;
      const double baseline=floor_y-d*depth_y;
      const double scale=relief*(1.-d*.38);
      for(int i=0;i<=columns;i++) {
         const double b=af_fractional_bin(p,(double)i*(columns-1)/columns,
                                          columns);
         values[i]=waterfall_exaggerate(level(af_pixel_db(bins,b,half_bin),p->display_gain_db),p->exaggeration);
      }
      /* Thin filled segment walls retain per-frequency palette detail.
       * Avoid per-pixel image allocation or filtering the FFT itself. */
      for(int i=0;i<columns;i++) {
         const double u0=(double)i/columns,u1=(double)(i+1)/columns;
         const double x1=x0+u0*front_width,x2=x0+u1*front_width;
         const double v0=values[i],v1=values[i+1];
         const double v=MAX(v0,v1);
         const uint32_t rgb=palette_pixel(v,palette);
         const double r=((rgb>>16)&255)/255.;
         const double g=((rgb>>8)&255)/255.;
         const double b=(rgb&255)/255.;
         cairo_new_path(cr);
         cairo_move_to(cr,x1,baseline);
         cairo_line_to(cr,x1,baseline-v0*scale);
         cairo_line_to(cr,x2,baseline-v1*scale);
         cairo_line_to(cr,x2,baseline);
         cairo_close_path(cr);
         /* Slope-dependent lighting gives the relief readable facets,
          * while the palette continues to encode actual signal strength. */
         const double light=CLAMP(.78-(v1-v0)*.72,.52,1.12);
         cairo_set_source_rgba(cr,CLAMP(r*light,0.,1.),
                                 CLAMP(g*light,0.,1.),
                                 CLAMP(b*light,0.,1.),.27+.48*(1.-d));
         cairo_fill(cr);
      }
      /* Draw crisp ridge highlights separately from the filled walls. */
      cairo_new_path(cr);
      for(int i=0;i<=columns;i++) {
         const double x=x0+front_width*i/columns;
         const double y=baseline-values[i]*scale;
         if(!i)cairo_move_to(cr,x,y);
         else cairo_line_to(cr,x,y);
      }
      if(age==0) {
         cairo_set_source_rgba(cr,0.,0.,0.,.85);
         cairo_set_line_width(cr,3.6);
         cairo_stroke_preserve(cr);
         cairo_set_source_rgba(cr,.90,.97,1.,1.);
         cairo_set_line_width(cr,1.8);
      } else {
         cairo_set_source_rgba(cr,.76,.92,1.,.24+.58*(1.-d));
         cairo_set_line_width(cr,.75);
      }
      cairo_stroke(cr);
   }
   cairo_restore(cr);
}
static gboolean draw_spectrum(GtkWidget *widget, cairo_t *cr, gpointer data) {
   gint64 draw_started_us = g_get_monotonic_time();
   spectrum_panel_t *p = data;
   const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
   int width = g.width, height = g.height;

   if (width < 8 || height < 8) {
      return FALSE;
   }
   const gboolean gpu=waterfall_perspective_enabled(p->dimension,waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d),
                      widget) && waterfall_gpu_active(widget);
   if(!gpu) {
      cairo_set_source_rgb(cr, 0.05, 0.085, 0.13);
      cairo_paint(cr);
   }
   spectrum_geometry_begin(cr, &g);
   int mode = (int)p->style;
   const bool three_d=waterfall_perspective_enabled(p->dimension,
                                                     waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d),widget);
   bool bars = !three_d && (mode == 3 || mode == 4);
   bool trace = !three_d && (mode == 0 || mode == 1 || bars);
   bool waterfall = !three_d && (mode == 0 || mode == 2 || mode == 4);

   int plot_height = g.plot_height;
   int trace_height = trace ? (waterfall ? MIN(plot_height, MAX(34, plot_height / 4)) : plot_height) : 0;

   if(three_d && p->count && !gpu) {
      cairo_save(cr);
      if(waterfall_origin_reverse_3d(p->origin_3d)) {
         cairo_translate(cr,0.,plot_height);
         cairo_scale(cr,1.,-1.);
      }
      af_draw_perspective(cr,p,width,plot_height);
      cairo_restore(cr);
   }

   if (trace && p->count) {
      cairo_save(cr);
      cairo_set_antialias(cr,CAIRO_ANTIALIAS_BEST);
      cairo_set_line_join(cr,CAIRO_LINE_JOIN_ROUND);
      cairo_set_line_width(cr,1.35);
      /* Draw a single filled contour instead of thousands of 1px bars.
       * It retains narrow peaks, gives lower-level signals continuity,
       * and avoids the comb-shaped outline when the viewer is scaled. */
      const double bottom=trace_height-1.;
      const double trace_bin_half_span=fabs(af_fractional_bin(p,1.,width)-
                                           af_fractional_bin(p,0.,width))*.5;
      cairo_move_to(cr,0.,bottom);
      for(int x=0;x<width;x++) {
         const double index=af_fractional_bin(p,x+.5,width);
         const double strength=waterfall_exaggerate(level(af_pixel_db(p->current,index,trace_bin_half_span),
                                     p->display_gain_db),p->exaggeration);
         const double y=trace_height-3.-strength*(trace_height-6.);
         cairo_line_to(cr,x,y);
      }
      cairo_line_to(cr,width-1.,bottom);
      cairo_close_path(cr);
      if (bars) {
         cairo_set_source_rgba(cr,.31,.66,.91,waterfall?.58:.78);
         cairo_fill_preserve(cr);
      }
      cairo_set_source_rgb(cr,.51,.83,1.);
      cairo_stroke(cr);
      cairo_restore(cr);
   }

   if (waterfall) {
      int top = trace_height + (trace ? 2 : 0);
      int available = MAX(1, plot_height - top);
      /* Render in viewport pixels to avoid nearest-neighbor zoom blocks.
       * Blend adjacent FFT frames along time for smooth scrolling; keep
       * input FFT bins and the palette's full dynamic range intact. */
      const int raster_width=MIN(width,4096);
      cairo_surface_t *surface=cairo_image_surface_create(
         CAIRO_FORMAT_ARGB32,raster_width,available);
      if (cairo_surface_status(surface)==CAIRO_STATUS_SUCCESS) {
         unsigned char *pixels=cairo_image_surface_get_data(surface);
         const int stride=cairo_image_surface_get_stride(surface);
         const unsigned palette=p->palette_index==AF_STEREO_PALETTE ?
            0:p->palette_index;
         /* Frequency mapping is stable for an entire redraw. */
         double *indices=g_new(double,raster_width);
         const double waterfall_bin_half_span=
            fabs(af_fractional_bin(p,1.,raster_width)-
                 af_fractional_bin(p,0.,raster_width))*.5;
         for(int x=0;x<raster_width;x++)
            indices[x]=af_fractional_bin(p,x+.5,raster_width);
         /* Scale changes the visible time window, never the retained FFT. */
         const double pitch=waterfall_2d_pitch(p->history_scale,p->count,available,48);
         for(int y=0;y<available;y++) {
            uint32_t *scanline=(uint32_t *)(pixels+(size_t)y*stride);
            const unsigned origin=waterfall_origin_active(p->dimension,p->origin_2d,p->origin_3d);
            const double history_y=waterfall_origin_reverse_2d(origin)?available-1-y:y;
            const double age=history_y/pitch;
            const unsigned current_age=(unsigned)age;
            const unsigned older_age=current_age+1;
            const double blend=age-current_age;
            const gboolean fresh=current_age<p->count;
            const gboolean older=older_age<p->count;
            const unsigned latest=(p->head+HISTORY-1-current_age)%HISTORY;
            const unsigned previous=(p->head+HISTORY-1-older_age%HISTORY)%HISTORY;
            const float *now=fresh?p->rows[latest]:NULL;
            const float *before=older?p->rows[previous]:NULL;
            const float *left=fresh?p->left[latest]:NULL;
            const float *right=fresh?p->right[latest]:NULL;
            const float *old_left=older?p->left[previous]:NULL;
            const float *old_right=older?p->right[previous]:NULL;
            for(int x=0;x<raster_width;x++) {
               if(!now) {
                  scanline[x]=0xff0d1621u;
                  continue;
               }
               const double index=indices[x];
               double db=af_pixel_db(now,index,waterfall_bin_half_span);
               if(before)db=db*(1.-blend)+
                  af_pixel_db(before,index,waterfall_bin_half_span)*blend;
               double normalized=waterfall_exaggerate(level(db,p->display_gain_db),p->exaggeration);
               if(p->stereo) {
                  double l=af_pixel_db(left,index,waterfall_bin_half_span);
                  double r=af_pixel_db(right,index,waterfall_bin_half_span);
                  if(old_left && old_right) {
                     l=l*(1.-blend)+af_pixel_db(old_left,index,waterfall_bin_half_span)*blend;
                     r=r*(1.-blend)+af_pixel_db(old_right,index,waterfall_bin_half_span)*blend;
                  }
                  l=waterfall_exaggerate(level(l,p->display_gain_db),p->exaggeration);
                  r=waterfall_exaggerate(level(r,p->display_gain_db),p->exaggeration);
                  normalized=MAX(l,r);
                  if(p->palette_index==AF_STEREO_PALETTE) {
                     const unsigned red=(unsigned)(255*CLAMP(.04+.12*l+.96*r,0.,1.));
                     const unsigned green=(unsigned)(255*CLAMP(.06+.80*l+.50*r,0.,1.));
                     const unsigned blue=(unsigned)(255*CLAMP(.10+.94*l+.06*r,0.,1.));
                     scanline[x]=0xff000000u|(red<<16)|(green<<8)|blue;
                     continue;
                  }
               }
               scanline[x]=palette_pixel(normalized,palette);
            }
         }
         g_free(indices);
         cairo_surface_mark_dirty(surface);
         cairo_save(cr);
         cairo_translate(cr,0,top);
         cairo_scale(cr,(double)width/raster_width,1.);
         cairo_set_source_surface(cr,surface,0,0);
         cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
         cairo_rectangle(cr,0,0,raster_width,available);
         cairo_fill(cr);
         cairo_restore(cr);
      }
      cairo_surface_destroy(surface);
   }
   cairo_set_source_rgb(cr, 0.68, 0.73, 0.79);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);

   if (!p->count) {
      cairo_set_font_size(cr, 12 * spectrum_ui_scale());
      spectrum_plot_text(cr, &g, 12, g.horizontal ? 24 : height / 2.,
                         "Waiting for audio on selected source...");
   }
   /* Draw the true, source-constrained viewport frequency scale. The same bounds drive AF offset click tuning and the FFT bin crop. */
   cairo_set_source_rgb(cr, .04, .06, .09);
   cairo_rectangle(cr, 0, plot_height, width, height - plot_height);
   cairo_fill(cr);
   cairo_set_source_rgb(cr, .95, .96, .98);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
   cairo_set_font_size(cr, SPECTRUM_AXIS_FONT * spectrum_ui_scale());

   /* Reduce tick density on narrow panels; never truncate the frequency span. */
   unsigned tick_intervals = spectrum_tick_intervals(width);
   for (unsigned tick = 0; tick <= tick_intervals; tick++) {
      double x = (width - 1.) * tick / tick_intervals;
      unsigned hz = af_x_to_hz(p, x, width);
      char label[24];

      if (hz && hz % 1000 == 0) {
         g_snprintf(label, sizeof(label), "%u kHz", hz / 1000);
      } else {
         g_snprintf(label, sizeof(label), "%u Hz", hz);
      }
      spectrum_axis_label(cr, &g, x, label);
   }

   if (af_in_modem_mode()) {
      /* RX cyan, TX amber; outside-viewport markers are deliberately clipped. */
      const unsigned offsets[] = {p->modem_rx_hz, p->modem_tx_hz};

      for (unsigned i = 0; i < 2; i++) {
         double x = af_hz_to_x(p, offsets[i], width);

         if (x < 0 || x >= width) {
            continue;
         }
         cairo_set_source_rgba(cr, i ? 1.0 : 0.25, i ? 0.65 : 0.9, i ? 0.18 : 1.0, 0.85);
         cairo_set_line_width(cr, 1.2);
         cairo_move_to(cr, x + 0.5, 0);
         cairo_line_to(cr, x + 0.5, plot_height);
         cairo_stroke(cr);
      }
   }

   if (p->stereo) {
      cairo_set_font_size(cr, 12 * spectrum_ui_scale());
      cairo_set_source_rgb(cr, .35, .92, 1);
      spectrum_plot_text(cr, &g, 8, 13, "L");
      cairo_set_source_rgb(cr, 1, .65, .20);
      spectrum_plot_text(cr, &g, 23, 13, "R");
   }

   if (p->hover_widget == widget && g.width > 1 &&
       rr_waterfall_plot_contains(&g, p->hover_x, p->hover_y)) {
      double x = rr_waterfall_frequency_x(&g, p->hover_x, p->hover_y);
      char label[32];
      g_snprintf(label, sizeof(label), "%u Hz", af_x_to_hz(p, x, g.width));
      spectrum_hover_label(cr, &g, x, label);
   }
   cairo_restore(cr);
   if(three_d && !gpu &&
      waterfall_3d_quality_sample(p->perspective_quality,&p->auto_quality,
                                  g_get_monotonic_time()-draw_started_us))
      waterfall_gpu_queue(widget);
   spectrum_profile_draw("AF", &spectrum_af_perf, draw_started_us);
   return FALSE;
}

static guint64 af_next_request_id;
static void af_result_event(const rr_event_message_t *message, void *data) {
   spectrum_panel_t *p = data;

   if (!message || !message->payload || message->length != sizeof(rrclient_af_spectrum_result_t)) {
      return;
   }
   const rrclient_af_spectrum_result_t *result = message->payload;

   if (!p->af_pending || result->request_id != p->af_request_id) {
      return;
   }
   p->af_pending = false;

   if (!p->listening) {
      return;
   }

   if (!result->ready) {
      if (p->count && g_get_monotonic_time() - p->af_last_ready_at >= G_USEC_PER_SEC) {
         p->head = p->count = 0;
         if (gtk_widget_get_mapped(p->drawing)) {
            waterfall_gpu_queue(p->drawing);
         }
         if (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)) {
            waterfall_gpu_queue(p->fullscreen_drawing);
         }
      }

      return;
   }
   p->af_last_ready_at = g_get_monotonic_time();
   if (spectrum_profile_enabled()) {
      spectrum_af_received++;
   }
   unsigned rate = result->fft_rate_hz ? result->fft_rate_hz : RR_AF_SAMPLE_RATE;
   unsigned max_hz = result->max_hz && result->max_hz <= rate / 2 ? result->max_hz : rate / 2;

   if (max_hz != af_limit(p) || rate != p->fft_rate_hz) {
      p->fft_rate_hz = rate;
      p->max_hz = max_hz;
      /* Keep the viewer's preferred frequency span and pan. The new
       * Nyquist only limits the effective display, never the saved view. */
      p->head = p->count = 0; /* no mixed frequency axes in history */
   }
   p->stereo = result->stereo;
   memcpy(p->current, result->bins, sizeof(p->current));
   memcpy(p->current_left, result->left, sizeof(p->current_left));
   memcpy(p->current_right, result->right, sizeof(p->current_right));
   memcpy(p->rows[p->head], p->current, sizeof(p->current));
   memcpy(p->left[p->head], p->current_left, sizeof(p->current_left));
   memcpy(p->right[p->head], p->current_right, sizeof(p->current_right));
   p->head = (p->head + 1) % HISTORY;
   p->count = MIN(p->count + 1, HISTORY);
   if (gtk_widget_get_mapped(p->drawing)) {
      waterfall_gpu_queue(p->drawing);
   }
   if (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
}

static gboolean update(gpointer data) {
   spectrum_panel_t *p = data;
   bool visible = gtk_widget_get_mapped(p->drawing) || (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing));
   /* Hidden fullscreen drawings must not be repainted on each 250ms
    * status tick. New AF bins already queue their own redraws. */
   if (visible != p->listening) {
      rr_af_spectrum_listen(visible);
      p->listening = visible;
   }

   if (!visible) {
      return G_SOURCE_CONTINUE;
   }
   /* Refresh the stream chooser periodically; no GTK access to core routes. */
   gint64 now = g_get_monotonic_time();

   if (!p->graph_owned && (!p->streams_requested_at || now - p->streams_requested_at > 5000000)) {
      rr_event_message_t snapshot = {.name = RRCLIENT_AUDIO_SNAPSHOT_REQUEST};
      event_emit_message(&snapshot);
      p->streams_requested_at = now;
   }
   /* Only a copied request crosses to the core. Bound outstanding requests if the core stalls so GTK cannot build an unbounded event backlog. */

   if (!p->af_pending || now - p->af_requested_at > G_USEC_PER_SEC) {
      rrclient_af_spectrum_request_t req = {.request_id = ++af_next_request_id, .source = p->source_mode};
      g_strlcpy(req.stream, p->source_id, sizeof(req.stream));
      g_strlcpy(req.server, p->server, sizeof(req.server));
      g_strlcpy(req.room, p->room, sizeof(req.room));
      p->af_request_id = req.request_id;
      p->af_requested_at = now;
      p->af_pending = true;
      rr_event_message_t message = {.name = RRCLIENT_AF_SPECTRUM_REQUEST, .payload = &req, .length = sizeof(req)};
      event_emit_message(&message);
   }

   return G_SOURCE_CONTINUE;
}

static void destroy_panel(gpointer data) {
   spectrum_panel_t *p = data;
   af_viewers = g_list_remove(af_viewers, p);
   if (p->fullscreen) {
      gtk_widget_destroy(p->fullscreen);
   }

   if (p->af_result_token) {
      event_off_token(p->af_result_token);
   }

   if (p->streams_token) {
      event_off_token(p->streams_token);
   }
   g_free(p->member);
   g_free(p->gain_setting_key);
   g_free(p->exaggeration_key);
   g_free(p->palette_setting_key);
   g_free(p->origin_2d_key);
   g_free(p->origin_3d_key);
   g_free(p->history_scale_key);
   g_free(p->span_setting_key);
   g_free(p->pan_setting_key);
   g_free(p->dimension_setting_key);
   g_free(p->perspective_angle_key);
   g_free(p->perspective_height_key);
   g_free(p->perspective_depth_key);
   g_free(p->perspective_quality_key);
   g_free(p->source_inventory);

   if (p->listening) {
      rr_af_spectrum_listen(false);
      p->listening = false;
   }

   if (p->timer) {
      g_source_remove(p->timer);
   }
   g_free(p->server);
   g_free(p->room);
   g_free(p);
}

static void af_zoom_activate(GtkCheckMenuItem *item, gpointer data) {
   if (!gtk_check_menu_item_get_active(item)) {
      return;
   }
   spectrum_panel_t *p = g_object_get_data(G_OBJECT(item), "spectrum-panel");
   af_view_set_span(p, GPOINTER_TO_UINT(data));
}

static void af_fullscreen_menu_activate(GtkMenuItem *item, gpointer data) {
   (void)item;
   af_fullscreen_toggle((spectrum_panel_t *)data);
}

/* Navigate after the menu grab is released. Copy the stable graph ID
 * rather than retaining a pointer into the waterfall's mutable state. */
static gboolean af_show_graph_idle(gpointer user) {
   const char *id=user;
   if(!id || !*id || !gtk_audio_graph_focus_block(id))
      gtk_audio_graph_present();
   return G_SOURCE_REMOVE;
}
static void af_show_graph_activate(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"rr-af-graph-id");
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,af_show_graph_idle,
                   g_strdup(id?id:""),g_free);
}
static gboolean af_context_menu(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;

   if (event->type != GDK_BUTTON_PRESS || event->button != 3) {
      return FALSE;
   }
   spectrum_panel_t *p = data;
   GtkWidget *menu = gtk_menu_new();
   /* A graph-backed AF view can navigate directly to its PCM block.
    * Ordinary mixed-source AF viewers open the graph without claiming
    * a graph node that does not exist. */
   GtkWidget *graph=gtk_menu_item_new_with_label("Show in graph");
   const char *graph_id=(p->graph_owned || p->source_mode=='S') &&
                        p->source_id[0] ? p->source_id : "";
   g_object_set_data_full(G_OBJECT(graph),"rr-af-graph-id",
                          g_strdup(graph_id),g_free);
   g_signal_connect(graph,"activate",G_CALLBACK(af_show_graph_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),graph);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
   gtk_tuning_group_menu_append(menu, p->member);
   GtkWidget *palette_item = gtk_menu_item_new_with_label("Color palette");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(palette_item), waterfall_palette_menu(p->palette_index, &p->palette_index, p->palette_setting_key, p->drawing, &p->fullscreen_drawing, TRUE));
   GtkWidget *dimension_item=gtk_menu_item_new_with_label("Waterfall view (2D / 3D)");
   const char *const dimensions[]={"2D Waterfall","3D Perspective Waterfall"};
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(dimension_item),
      waterfall_menu(dimensions,G_N_ELEMENTS(dimensions),p->dimension,
                     &p->dimension,p->dimension_setting_key,
                     p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),dimension_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),waterfall_exaggeration_item(&p->exaggeration,p->exaggeration_key,p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),waterfall_gpu_policy_menu());
   /* Keep 3D settings discoverable even in 2D mode. The parent items
    * remain visible but insensitive until perspective rendering is selected. */
   {
      GtkWidget *angle_item=gtk_menu_item_new_with_label("3D viewing angle");
      const char *const angles[]={"Shallow","Standard","Deep"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(angle_item),
         waterfall_menu(angles,G_N_ELEMENTS(angles),p->perspective_angle,
                        &p->perspective_angle,p->perspective_angle_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),angle_item);
      gtk_widget_set_sensitive(angle_item,p->dimension==1);
      GtkWidget *height_item=gtk_menu_item_new_with_label("3D peak height");
      const char *const heights[]={"Low","Normal","High"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(height_item),
         waterfall_menu(heights,G_N_ELEMENTS(heights),p->perspective_height,
                        &p->perspective_height,p->perspective_height_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),height_item);
      gtk_widget_set_sensitive(height_item,p->dimension==1);
      GtkWidget *history=gtk_menu_item_new_with_label("3D history depth");
      const char *const depths[]={"Short","Medium","Long"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(history),
         waterfall_menu(depths,G_N_ELEMENTS(depths),p->perspective_depth,
                        &p->perspective_depth,p->perspective_depth_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),history);
      gtk_widget_set_sensitive(history,p->dimension==1);
      GtkWidget *quality=gtk_menu_item_new_with_label("3D complexity");
      const char *const qualities[]={"Potato (fastest)","Low","Balanced","High detail","Auto (adaptive)"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(quality),
         waterfall_menu(qualities,G_N_ELEMENTS(qualities),p->perspective_quality,
                        &p->perspective_quality,p->perspective_quality_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),quality);
      gtk_widget_set_sensitive(quality,p->dimension==1);
      if(p->dimension==1 && p->perspective_quality==WATERFALL_3D_AUTO) {
         const char *const levels[]={"Potato","Low","Balanced","High detail"};
         char *label=g_strdup_printf("Auto currently: %s",
            levels[waterfall_3d_quality(p->perspective_quality,&p->auto_quality)]);
         GtkWidget *status=gtk_menu_item_new_with_label(label);
         gtk_widget_set_sensitive(status,FALSE);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),status);
         g_free(label);
      }
   }
   GtkWidget *style_item = gtk_menu_item_new_with_label("Display style");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(style_item),
                             waterfall_menu(af_styles, G_N_ELEMENTS(af_styles), p->style, &p->style, "waterfall.af.style", p->drawing, &p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), style_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), palette_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_origin_menu(&p->origin_2d,p->origin_2d_key,
                            "2D origin",p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_origin_menu(&p->origin_3d,p->origin_3d_key,
                            "3D origin",p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_history_scale_menu(&p->history_scale,p->history_scale_key,
                                   p->drawing,&p->fullscreen_drawing));
   GtkWidget *zoom_item = gtk_menu_item_new_with_label("Zoom");
   GtkWidget *zoom_menu = gtk_menu_new();
   GSList *group = NULL;
   /* Frequency widths are independent of source rate. Include the
    * current preference even when it is temporarily outside Nyquist. */
   const unsigned spans[] = {500, 1000, 2000, 3000, 4000, 6000, 8000, 12000, 16000, 24000, 48000, 96000, 192000};
   gboolean found = FALSE;
   GtkWidget *selected = NULL;
   for (unsigned i = 0; i < G_N_ELEMENTS(spans); i++) {
      if (spans[i] > af_limit(p) && spans[i] != p->preferred_span_hz) {
         continue;
      }
      char label[64];
      g_snprintf(label, sizeof(label), "%.3g kHz", (double)spans[i] / 1000.);
      GtkWidget *item = gtk_radio_menu_item_new_with_label(group, label);
      group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
      g_object_set_data(G_OBJECT(item), "spectrum-panel", p);
      if (spans[i] == p->preferred_span_hz) {
         selected = item;
         found = TRUE;
      }
      g_object_set_data(G_OBJECT(item), "rr-af-span", GUINT_TO_POINTER(spans[i]));
      gtk_menu_shell_append(GTK_MENU_SHELL(zoom_menu), item);
   }
   if (!found) {
      char label[64];
      g_snprintf(label, sizeof(label), "%.3g kHz (saved)", p->preferred_span_hz / 1000.);
      selected = gtk_radio_menu_item_new_with_label(group, label);
      g_object_set_data(G_OBJECT(selected), "spectrum-panel", p);
      g_object_set_data(G_OBJECT(selected), "rr-af-span", GUINT_TO_POINTER(p->preferred_span_hz));
      gtk_menu_shell_append(GTK_MENU_SHELL(zoom_menu), selected);
   }
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(selected), TRUE);
   GList *zoom_items = gtk_container_get_children(GTK_CONTAINER(zoom_menu));
   for (GList *it = zoom_items; it; it = it->next) {
      g_signal_connect(it->data, "activate", G_CALLBACK(af_zoom_activate),
                       g_object_get_data(G_OBJECT(it->data), "rr-af-span"));
   }
   g_list_free(zoom_items);

   gtk_menu_item_set_submenu(GTK_MENU_ITEM(zoom_item), zoom_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
   GtkWidget *full=gtk_menu_item_new_with_label(
      p->fullscreen?"Exit Full Screen":"Full Screen");
   gtk_widget_set_tooltip_text(full,"Toggle full-screen AF waterfall (Escape to exit).");
   g_signal_connect(full,"activate",G_CALLBACK(af_fullscreen_menu_activate),p);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),full);
   gtk_widget_show_all(menu);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);

   return TRUE;
}

static void source_changed(GtkComboBox *combo, gpointer data) {
   spectrum_panel_t *p = data;
   const char *id = gtk_combo_box_get_active_id(combo);

   if (!id || p->source_refreshing || p->graph_owned) {
      return;
   }
   char next = !strcmp(id, "stereo") ? 'A' : !strcmp(id, "mixed") ? 'M' : !strcmp(id, "left") ? 'L' : !strcmp(id, "right") ? 'R' : 'S';

   if (next == p->source_mode && (next != 'S' || !strcmp(p->source_id, id))) {
      return;
   }
   p->source_mode = next;
   p->fft_rate_hz = RR_AF_SAMPLE_RATE;
   p->max_hz = RR_AF_MAX_HZ; /* replaced by next core spectrum reply */
   p->source_id[0] = 0;

   if (p->source_mode == 'S') {
      g_strlcpy(p->source_id, id, sizeof(p->source_id));
   }
   p->head = p->count = 0;
   p->af_pending = false;
   waterfall_gpu_queue(p->drawing);
}

/* Source names come from the core-owned audio graph snapshot, never from GTK walking decoder/route lists. This same snapshot drives Audio Graph. */
static void source_snapshot(const rr_event_message_t *message, void *user) {
   spectrum_panel_t *p = user;

   if (p->graph_owned || !message || !message->payload || message->length < sizeof(rr_audio_stream_snapshot_t)) {
      return;
   }
   const rr_audio_stream_snapshot_t *snapshot = message->payload;

   if (snapshot->count > 128 || (size_t)snapshot->count > (message->length - sizeof(*snapshot)) / sizeof(snapshot->streams[0])) {
      return;
   }
   /* Avoid rebuilding the selector every five seconds when nothing changed. Rebuilding emits "changed" and would otherwise erase the history. */
   GString *inventory = g_string_new("");

   for (uint32_t i = 0; i < snapshot->count; i++) {
      const struct rrclient_rx_stream *st = &snapshot->streams[i];

      if (memchr(st->id, 0, sizeof(st->id)) && memchr(st->server, 0, sizeof(st->server)) && memchr(st->room, 0, sizeof(st->room))) {
         g_string_append_printf(inventory, "%s/%s/%s/%c;", st->id, st->server, st->room, st->output);
      }
   }

   if (!g_strcmp0(p->source_inventory, inventory->str)) {
      g_string_free(inventory, TRUE);

      return;
   }
   g_free(p->source_inventory);
   p->source_inventory = g_string_free(inventory, FALSE);
   const char *prior = gtk_combo_box_get_active_id(GTK_COMBO_BOX(p->source));
   char saved[64] = "";

   if (prior) {
      g_strlcpy(saved, prior, sizeof(saved));
   }
   p->source_refreshing = true;
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p->source));
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "stereo", "Stereo L/R");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "mixed", "Mixed (heard)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "left", "Left (heard)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "right", "Right (heard)");
   bool present = false;

   for (uint32_t i = 0; i < snapshot->count; i++) {
      const struct rrclient_rx_stream *stream = &snapshot->streams[i];

      if (!memchr(stream->id, 0, sizeof(stream->id))) {
         continue;
      }

      if (!strcmp(stream->id, "left") || !strcmp(stream->id, "right") || !strcmp(stream->id, "mixed") || !strcmp(stream->id, "stereo")) {
         continue;
      }
      char label[256];
      g_snprintf(label, sizeof(label), "%s / %s (%c)", stream->server, stream->room, stream->output ? stream->output : 'S');
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), stream->id, label);

      if (!strcmp(saved, stream->id)) {
         present = true;
      }
   }

   if (!strcmp(saved, "stereo") || !strcmp(saved, "mixed") || !strcmp(saved, "left") || !strcmp(saved, "right")) {
      present = true;
   }
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->source), present ? saved : "stereo");
   p->source_refreshing = false;

   if (!present && p->source_mode == 'S') {
      p->source_mode = 'M';
      p->source_id[0] = 0;
      p->head = p->count = 0;
   }
}

static void gain_changed(GtkRange *range, gpointer data) {
   spectrum_panel_t *p = data;
   p->display_gain_db = gtk_range_get_value(range);
   waterfall_gain_save(p->gain_setting_key, p->display_gain_db);
   waterfall_gpu_queue(p->drawing);
}

/* Spectrum selectors should not cover the trace when idle. The menu and focused/hovered widget always remain fully opaque and usable. */
static gboolean spectrum_popup_shown(GtkWidget *widget) {
   gboolean shown = FALSE;
   /* GtkRange and GtkEventBox do not have the GtkComboBox popup property.
    * All spectrum overlay controls share the same fade handlers. */
   if (g_object_class_find_property(G_OBJECT_GET_CLASS(widget), "popup-shown")) {
      g_object_get(widget, "popup-shown", &shown, NULL);
   }
   return shown;
}

static void spectrum_selector_opacity(GtkWidget *widget) {
   gboolean active = gtk_widget_has_focus(widget) || spectrum_popup_shown(widget);

   if (gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT) {
      active = TRUE;
   }
   gtk_widget_set_opacity(widget, active ? 1.0 : 0.36);
}

static gboolean spectrum_selector_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer user) {
   (void)event;
   (void)user;
   gtk_widget_set_opacity(widget, 1.0);

   return FALSE;
}

static gboolean spectrum_selector_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer user) {
   (void)event;
   (void)user;
   /* During leave-notify, PRELIGHT may not yet be cleared. */
   gboolean active = gtk_widget_has_focus(widget) || spectrum_popup_shown(widget);
   gtk_widget_set_opacity(widget, active ? 1.0 : 0.36);

   return FALSE;
}

static gboolean spectrum_selector_focus(GtkWidget *widget, GdkEventFocus *event, gpointer user) {
   (void)event;
   (void)user;
   /* An idle callback observes the updated GTK focus state. */
   spectrum_selector_opacity(widget);

   return FALSE;
}

static void spectrum_selector_popup(GObject *object, GParamSpec *pspec, gpointer user) {
   (void)pspec;
   (void)user;
   spectrum_selector_opacity(GTK_WIDGET(object));
}

static void spectrum_selector_fade(GtkWidget *widget) {
   gtk_widget_add_events(widget, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
   g_signal_connect(widget, "enter-notify-event", G_CALLBACK(spectrum_selector_enter), NULL);
   g_signal_connect(widget, "leave-notify-event", G_CALLBACK(spectrum_selector_leave), NULL);
   g_signal_connect(widget, "focus-in-event", G_CALLBACK(spectrum_selector_focus), NULL);
   g_signal_connect(widget, "focus-out-event", G_CALLBACK(spectrum_selector_focus), NULL);
   if (g_object_class_find_property(G_OBJECT_GET_CLASS(widget), "popup-shown")) {
      g_signal_connect(widget, "notify::popup-shown", G_CALLBACK(spectrum_selector_popup), NULL);
   }
   g_signal_connect(widget, "notify::has-focus", G_CALLBACK(spectrum_selector_popup), NULL);
   gtk_widget_set_opacity(widget, 0.36);
}

static void af_corner_zoom(GtkButton *button, gpointer data) {
   spectrum_panel_t *p = data;
   bool inward = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "rr-zoom-in"));
   unsigned limit = af_limit(p);
   unsigned current = MIN(p->preferred_span_hz, limit);
   unsigned next = inward ? MAX(RR_AF_VIEW_MIN_HZ, current / 2) :
                            MIN(limit, current * 2);
   if (next == current || next > limit) {
      return;
   }
   af_view_set_span(p, next);
}

static gboolean af_snapshot_save(spectrum_panel_t *p) {
   rr_local_bridge_ui_state_t local = {0};
   gboolean has_local = rrclient_local_bridge_ui_state(&local) && local.connected;
   /* A source-specific AF tap is not necessarily the active local SDR.
    * Do not mislabel a remote stream with the active receiver's grid. */
   gboolean local_source = has_local && p->source_mode != 'S' && p->source_mode != 'G';
   const char *receiver = p->source_mode == 'S' && p->source_id[0] ? p->source_id :
                          p->source_mode == 'G' && p->source_id[0] ? p->source_id :
                          local_source && local.receiver_name[0] ? local.receiver_name :
                          p->room && *p->room ? p->room : "AF-Mix";
   const char *mode = local_source && local.mode[0] ? local.mode :
                      rr_cat_property(NULL, "mode", NULL);
   char *saved = NULL;
   gboolean ok = waterfall_snapshot_export(p->drawing, "AF",
                    local_source ? local.frequency_hz : 0,
                    mode, receiver, local_source ? (local.receiver_grid[0] ? local.receiver_grid :
                                            local.receiver_location) : NULL, &saved);
   if (!ok) Log(LOG_WARN, "gtk.waterfall", "AF waterfall snapshot unavailable (widget hidden or save failed)");
   g_free(saved);
   return ok;
}
static void af_snapshot_clicked(GtkButton *button, gpointer data) {
   (void)button;
   af_snapshot_save(data);
}
GtkWidget *rr_gtk_spectrum_panel_new(const char *server, const char *room) {
   spectrum_panel_t *p = g_new0(spectrum_panel_t, 1);
   p->server = g_strdup(server ? server : "");
   p->room = g_strdup(room ? room : "");
   af_viewers = g_list_append(af_viewers, p);
   waterfall_script_enable();
   /* Like RF: the waterfall owns the entire panel. Controls overlay its
    * surface and do not reserve a separate toolbar row. */
   GtkWidget *overlay = gtk_overlay_new();
   g_object_set_data_full(G_OBJECT(overlay), "rr-spectrum", p, destroy_panel);
   p->source_mode = 'M';
   p->fft_rate_hz = RR_AF_SAMPLE_RATE;
   p->max_hz = RR_AF_MAX_HZ;
   p->style = waterfall_pref("waterfall.af.style", 0, G_N_ELEMENTS(af_styles) - 1);
   p->gain_setting_key = af_gain_key(p);
   p->exaggeration_key=waterfall_view_key(p->gain_setting_key,"af","exaggeration");
   p->exaggeration=waterfall_exaggeration_load(p->exaggeration_key);
   p->dimension_setting_key=waterfall_view_key(p->gain_setting_key,"af","dimension");
   p->dimension=waterfall_pref(p->dimension_setting_key,0,1);
   p->perspective_angle_key=waterfall_view_key(p->gain_setting_key,"af","3d-angle");
   p->perspective_height_key=waterfall_view_key(p->gain_setting_key,"af","3d-height");
   p->perspective_angle=waterfall_pref(p->perspective_angle_key,1,2);
   p->perspective_height=waterfall_pref(p->perspective_height_key,1,2);
   p->perspective_depth_key=waterfall_view_key(p->gain_setting_key,"af","3d-depth");
   p->perspective_depth=waterfall_pref(p->perspective_depth_key,2,2);
   p->perspective_quality_key=waterfall_view_key(p->gain_setting_key,"af","3d-complexity");
   p->perspective_quality=waterfall_pref(p->perspective_quality_key,WATERFALL_3D_AUTO,WATERFALL_3D_AUTO);
   af_view_settings_load(p);
   p->palette_setting_key = waterfall_palette_key(p->gain_setting_key, "af");
   waterfall_origin_load(&p->origin_2d_key,&p->origin_2d,p->gain_setting_key,"af","origin-2d",WF_ORIGIN_TOP);
   waterfall_origin_load(&p->origin_3d_key,&p->origin_3d,p->gain_setting_key,"af","origin-3d",WF_ORIGIN_BOTTOM);
   waterfall_history_scale_load(&p->history_scale_key,&p->history_scale,p->gain_setting_key,"af");
   p->palette_index = waterfall_palette_load(p->palette_setting_key, "waterfall.af.palette", AF_STEREO_PALETTE);
   p->display_gain_db = waterfall_gain_load(p->gain_setting_key, "ui.waterfall.af.gain-db", -40.0, 60.0);

   p->drawing = waterfall_drawing_new();
   GtkWidget *input = af_input_new(p->drawing, p);
   gtk_widget_set_tooltip_text(input, "AF waterfall: drag to pan, Ctrl+double-click fullscreen; Escape restores");
   gtk_widget_set_size_request(p->drawing, -1, 80);
   gtk_widget_set_vexpand(p->drawing, TRUE);
   gtk_widget_set_hexpand(p->drawing, TRUE);
   gtk_widget_set_vexpand(overlay, TRUE);
   gtk_container_add(GTK_CONTAINER(overlay), input);

   p->source = gtk_combo_box_text_new();
   spectrum_selector_fade(p->source);
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "stereo", "Stereo L/R");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "mixed", "Mixed (heard)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "left", "Left (heard)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), "right", "Right (heard)");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->source), "mixed");
   gtk_widget_set_tooltip_text(p->source, "Select final speaker channels or an individual graph stream (before routing)");
   gtk_widget_set_halign(p->source, GTK_ALIGN_START);
   gtk_widget_set_valign(p->source, GTK_ALIGN_START);
   gtk_widget_set_margin_top(p->source, 30);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->source);

   /* Keep the two compact controls at the right edge in separate rows.
    * At narrow widths they remain accessible instead of forcing the
    * floating AF panel wider than the waterfall. */
   GtkWidget *gain_row = gtk_event_box_new();
   gtk_event_box_set_visible_window(GTK_EVENT_BOX(gain_row), FALSE);
   GtkWidget *gain_contents = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
   gtk_container_add(GTK_CONTAINER(gain_row), gain_contents);
   GtkWidget *gain_label = gtk_label_new("Gain");
   gtk_box_pack_start(GTK_BOX(gain_contents), gain_label, FALSE, FALSE, 0);
   p->gain = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -40.0, 60.0, 1.0);
   gtk_widget_set_size_request(p->gain, 94, -1);
   gtk_range_set_value(GTK_RANGE(p->gain), p->display_gain_db);
   gtk_scale_set_draw_value(GTK_SCALE(p->gain), FALSE);
   gtk_widget_set_tooltip_text(gain_row, "AF display gain in dB; does not change received audio or RF gain");
   gtk_box_pack_start(GTK_BOX(gain_contents), p->gain, FALSE, FALSE, 0);
   gtk_widget_set_halign(gain_row, GTK_ALIGN_END);
   gtk_widget_set_valign(gain_row, GTK_ALIGN_START);
   gtk_widget_set_margin_top(gain_row, 27);
   gtk_widget_set_margin_end(gain_row, 3);
   spectrum_selector_fade(gain_row);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), gain_row);

   GtkWidget *af_zoom_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   GtkWidget *af_zoom_out = gtk_button_new_with_label("−");
   GtkWidget *af_zoom_in = gtk_button_new_with_label("+");
   gtk_widget_set_tooltip_text(af_zoom_out, "Zoom AF waterfall out");
   gtk_widget_set_tooltip_text(af_zoom_in, "Zoom AF waterfall in");
   g_object_set_data(G_OBJECT(af_zoom_in), "rr-zoom-in", GINT_TO_POINTER(1));
   gtk_box_pack_start(GTK_BOX(af_zoom_controls), af_zoom_out, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(af_zoom_controls), af_zoom_in, FALSE, FALSE, 0);
   gtk_widget_set_halign(af_zoom_controls, GTK_ALIGN_END);
   gtk_widget_set_valign(af_zoom_controls, GTK_ALIGN_END);
   gtk_widget_set_margin_end(af_zoom_controls, 4);
   /* Lift above the bottom frequency/legend strip. */
   gtk_widget_set_margin_bottom(af_zoom_controls, 36);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), af_zoom_controls);
   GtkWidget *camera = waterfall_camera_button();
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), camera);
   g_signal_connect(camera, "clicked", G_CALLBACK(af_snapshot_clicked), p);
   g_signal_connect(af_zoom_out, "clicked", G_CALLBACK(af_corner_zoom), p);
   g_signal_connect(af_zoom_in, "clicked", G_CALLBACK(af_corner_zoom), p);

   g_signal_connect(p->source, "changed", G_CALLBACK(source_changed), p);
   g_signal_connect(p->gain, "value-changed", G_CALLBACK(gain_changed), p);
   p->af_result_token = event_on_message_domain_token(RRCLIENT_AF_SPECTRUM_RESULT, af_result_event, p, "gtk");
   p->streams_token = event_on_message_domain_token(RRCLIENT_AUDIO_SNAPSHOT_RESULT, source_snapshot, p, "gtk");
   p->timer = g_timeout_add(250, update, p);

   return overlay;
}

/* RF rows arrive on the GTK event domain with an explicit local VFO identity. */
typedef struct {
   GtkWidget *drawing;
   GtkWidget *enabled;
   GtkWidget *gain;
   GtkWidget *fullscreen, *fullscreen_drawing;
   GtkWidget *hover_widget;
   GtkWidget *vfo_select;
   char selected_vfo;   /* 0 = Follow Active */
   char *member;
   char *zoom_setting_key; /* Stable per waterfall, not per SDR or VFO. */
   char *gain_setting_key;
   char *palette_setting_key, *history_scale_key;
   char *origin_2d_key, *origin_3d_key;
   unsigned origin_2d, origin_3d, history_scale;
   bool grouped, group_ready, owner_required;
   rrclient_vfo_panel_state_t group_state;
   rrclient_vfo_panel_target_t click_target;
   char remote_id[256]; /* nonempty = remote server RF source */
   rr_event_token_t remote_row_token, remote_catalog_token;
   rr_event_token_t local_sdr_row_token, local_sdr_catalog_token;
   bool selector_refreshing;
   double hover_x, hover_y;
   double display_gain_db, exaggeration;
   char *exaggeration_key;
   bool rf_enabled;
   unsigned palette_index, style, dimension, perspective_angle, perspective_height,
            perspective_depth, perspective_quality;
   waterfall_auto_quality_t auto_quality;
   char *dimension_setting_key, *perspective_angle_key, *perspective_height_key,
        *perspective_depth_key, *perspective_quality_key;
   unsigned zoom;             /* Effective upstream native receiver zoom. */
   bool zoom_initialized;
   double zoom_fraction;      /* Local fractional display crop, < 1 octave. */
   double preferred_zoom;     /* Independent viewer preference, 0..6 octaves. */
   double pan_hz, drag_x, drag_pan_hz;
   bool dragging, drag_moved;
   guint click_timer;
   uint64_t click_hz;
   char click_vfo;
   gint64 recenter_at;
   uint64_t recenter_low_hz, recenter_high_hz;
   uint64_t last_confirmed_hz; /* recenters only on actual frequency changes */
   rr_bridge_spectrum_row rows[RF_HISTORY];
   bool vfo_boundary[RF_HISTORY];
   char last_vfo;
   unsigned head, count;
   gint64 received_at, drawn_at, last_retry_at;
   guint draw_timer, recovery_timer;
   rr_event_token_t token, caps_token, vfo_token;
} rf_strip_t;
/* The RF waterfall owns its zoom setting. Switching VFOs, disconnecting,
 * or replacing a receiver must never overwrite the viewer's preference.
 * Named panels have stable keys; unnamed standalones use their creation
 * ordinal, preserving independent zoom when more than one is present. */
static GList *rf_viewers;
static void waterfall_queue_all_viewers(void) {
   for(GList *it=af_viewers;it;it=it->next) {
      spectrum_panel_t *p=it->data;
      waterfall_gpu_queue(p->drawing);
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
   for(GList *it=rf_viewers;it;it=it->next) {
      rf_strip_t *p=it->data;
      waterfall_gpu_queue(p->drawing);
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
}
static char *rf_zoom_member_key(const char *member) {
   char *id = g_compute_checksum_for_string(G_CHECKSUM_SHA256, member, -1);
   char *key = g_strdup_printf("ui.waterfall.rf.zoom.%s", id);
   g_free(id);
   return key;
}
/* Reuse a free standalone slot on both creation and member rebinding. */
static char *rf_zoom_standalone_key(const rf_strip_t *self) {
   for (unsigned slot = 0; ; slot++) {
      char *key = g_strdup_printf("ui.waterfall.rf.zoom.standalone.%u", slot);
      gboolean used = FALSE;
      for (GList *it = rf_viewers; it; it = it->next) {
         const rf_strip_t *other = it->data;
         if (other != self && !g_strcmp0(other->zoom_setting_key, key)) {
            used = TRUE;
            break;
         }
      }
      if (!used) return key;
      g_free(key);
   }
}
static void rf_zoom_setting_load(rf_strip_t *p) {
   char *saved = rrclient_database_setting_get(p->zoom_setting_key);
   p->preferred_zoom = rr_rf_zoom_decode(saved, p->preferred_zoom);
   g_free(saved);
   p->zoom = (unsigned)floor(p->preferred_zoom);
   p->zoom_fraction = p->preferred_zoom - p->zoom;
}
static void rf_zoom_setting_init(rf_strip_t *p) {
   /* A useful 4x default when no saved preference exists. Never reset to
    * wide simply because a source/receiver is not connected yet. */
   p->preferred_zoom = 2.;
   if (p->member && *p->member)
      p->zoom_setting_key = rf_zoom_member_key(p->member);
   else
      p->zoom_setting_key = rf_zoom_standalone_key(p);
   rf_zoom_setting_load(p);
}
static void rf_zoom_setting_save(const rf_strip_t *p) {
   if (!p->zoom_setting_key) return;
   char *value = rr_rf_zoom_encode(p->preferred_zoom);
   rrclient_database_setting_set(p->zoom_setting_key, value);
   g_free(value);
}
static void rf_zoom_apply_local_bounds(rf_strip_t *p, unsigned min_zoom,
                                       unsigned max_zoom) {
   rr_rf_zoom_local_levels(p->preferred_zoom, min_zoom, max_zoom,
                           &p->zoom, &p->zoom_fraction);
}
/* Keep selection separate from the room's tuning focus. Manual selection never changes which VFO is active for CAT or audio. */
static char rf_selected_vfo(const rf_strip_t *p) {
   if ((p->grouped || p->owner_required) && !p->group_ready) return 0;
   if (p->remote_id[0]) {
      return 0;
   }

   if (p->selected_vfo) {
      return p->selected_vfo;
   }
   rr_local_bridge_ui_state_t active = {0};
   rrclient_local_bridge_ui_state(&active);

   return active.vfo;
}

static gboolean rf_selected_state(const rf_strip_t *p, rr_local_bridge_ui_state_t *state) {
   char vfo = rf_selected_vfo(p);

   return vfo >= 'A' && vfo <= 'Z' && rrclient_local_bridge_ui_state_vfo(vfo, state) && state->waterfall;
}

static void rf_update_rtl_interest(void) {
   bool wanted = false;
   for (GList *it = rf_viewers; it; it = it->next) {
      rf_strip_t *p = it->data;
      if (p->rf_enabled && !strcmp(p->remote_id, "local:rrsdr")) {
         wanted = true;
         break;
      }
   }
   rrclient_sdr_local_waterfall_enable(wanted);
}
static bool rf_request(const rf_strip_t *p, bool enabled, unsigned zoom, uint64_t center) {
   /* rf_enabled is a DISPLAY switch, not the bridge's W/F acquisition
    * switch. Callers including selector refresh and zoom initialization used
    * to send enabled=false while unchecked; that closes the Kiwi waterfall
    * socket and can cause the SND audio channel to be reallocated. */
   if (!enabled) {
      return true;
   }
   char vfo = rf_selected_vfo(p);
   return vfo >= 'A' && vfo <= 'Z' && rrclient_local_bridge_request_waterfall_vfo(vfo, true, zoom, center);
}

static void rf_clear_history(rf_strip_t *p) {
   /* A queued tune must not fire after changing the displayed VFO/source. */
   if (p->click_timer) {
      g_source_remove(p->click_timer);
      p->click_timer = 0;
   }
   p->dragging = p->drag_moved = false;
   p->head = p->count = 0;
   p->received_at = 0;
   p->last_vfo = 0;
   /* Transient source history can be cleared without forgetting the user's
    * zoom selection on this specific waterfall widget. */
   p->pan_hz = 0;
   p->last_confirmed_hz = 0;
   p->zoom_initialized = false;
   waterfall_gpu_queue(p->drawing);
}

/* For grouped RF displays select only a spectrum published by the owning
 * receiver. A missing or ambiguous match is blank, never a random receiver.
 * Group membership is not an audio routing decision. */
static void rf_sync_group(rf_strip_t *p) {
   bool grouped = gtk_tuning_rf_bound(p->member);
   bool was_grouped = p->grouped;
   if (!grouped) {
      if (p->owner_required) {
         if (was_grouped || p->selected_vfo || p->remote_id[0] || p->group_ready) {
            p->grouped = p->group_ready = false;
            p->selected_vfo = 0;
            p->remote_id[0] = 0;
            memset(&p->group_state, 0, sizeof(p->group_state));
            rf_clear_history(p);
            rf_update_rtl_interest();
         }
         p->selector_refreshing = true;
         if (g_strcmp0(gtk_combo_box_get_active_id(GTK_COMBO_BOX(p->vfo_select)), "unbound")) {
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p->vfo_select));
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->vfo_select), "unbound", "Choose a VFO or tuning group");
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->vfo_select), "unbound");
         }
         p->selector_refreshing = false;
         gtk_widget_set_sensitive(p->vfo_select, FALSE);
         return;
      }
      if (was_grouped) {
         p->grouped = p->group_ready = false;
         memset(&p->group_state, 0, sizeof(p->group_state));
         p->selected_vfo = 0;
         p->remote_id[0] = 0;
         rf_clear_history(p);
         rf_update_rtl_interest();
      }
      gtk_widget_set_sensitive(p->vfo_select, TRUE);
      return;
   }
   rrclient_vfo_panel_state_t state = {0};
   bool online = gtk_tuning_rf_state(p->member, &state);
   char remote[256] = "";
   char local = 0;
   if (online && state.local) {
      rr_local_bridge_ui_state_t bridge = {0};
      if (rrclient_local_bridge_ui_state_vfo(state.target.vfo, &bridge) && bridge.waterfall)
         local = state.target.vfo;
   } else if (online) {
      rr_remote_rf_source_t sources[RR_REMOTE_RF_SOURCES_MAX] = {0};
      size_t count = rrclient_media_remote_rf_snapshot(sources, G_N_ELEMENTS(sources));
      unsigned matches = 0;
      for (size_t i = 0; i < count && i < G_N_ELEMENTS(sources); i++) {
         const char *separator = strrchr(sources[i].id, '|');
         size_t n = separator ? (size_t)(separator - sources[i].id) : 0;
         if (!separator || strlen(state.target.profile) != n || strncmp(sources[i].id, state.target.profile, n) ||
             !sources[i].joined || strcmp(sources[i].room, state.target.room) ||
             (sources[i].vfo && sources[i].vfo != state.target.vfo)) continue;
         g_strlcpy(remote, sources[i].id, sizeof(remote));
         matches++;
      }
      if (matches != 1) remote[0] = 0;
   }
   bool ready = online && (local || remote[0]);
   bool target_changed = !was_grouped || p->group_ready != ready || p->selected_vfo != local ||
      strcmp(p->remote_id, remote) || strcmp(p->group_state.target.profile, state.target.profile) ||
      strcmp(p->group_state.target.room, state.target.room) || strcmp(p->group_state.target.uuid, state.target.uuid) ||
      p->group_state.target.vfo != state.target.vfo;
   bool frequency_changed = p->group_state.frequency != state.frequency;
   p->grouped = true;
   p->group_ready = ready;
   p->group_state = state;
   if (frequency_changed) {
      waterfall_gpu_queue(p->drawing);
      if (p->fullscreen_drawing) waterfall_gpu_queue(p->fullscreen_drawing);
   }
   if (target_changed) {
      p->selected_vfo = local;
      g_strlcpy(p->remote_id, remote, sizeof(p->remote_id));
      rf_clear_history(p);
      rf_update_rtl_interest();
   }
   gtk_widget_set_sensitive(p->vfo_select, FALSE);
   p->selector_refreshing = true;
   if (target_changed) {
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p->vfo_select));
      char *label = online ? g_strdup_printf("%s / %s — VFO %c%s", state.target.profile[0] ? state.target.profile : "Local",
                      state.target.room, state.target.vfo, ready ? "" : " (no RF source)") : g_strdup("Tuning group — target unavailable");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(p->vfo_select), label);
      g_free(label);
      gtk_combo_box_set_active(GTK_COMBO_BOX(p->vfo_select), 0);
   }
   p->selector_refreshing = false;
}
static void rf_vfo_changed(GtkComboBox *combo, gpointer data) {
   rf_strip_t *p = data;

   if (p->selector_refreshing || p->grouped) {
      return;
   }
   const char *id = gtk_combo_box_get_active_id(combo);
   char requested = id && id[0] >= 'A' && id[0] <= 'Z' && !id[1] ? id[0] : 0;
   char remote[256] = {0};

   if (id && g_str_has_prefix(id, "remote:")) {
      g_strlcpy(remote, id + 7, sizeof(remote));
   } else if (id && !strcmp(id, "rtl")) {
      g_strlcpy(remote, "local:rrsdr", sizeof(remote));
   }

   if (requested == p->selected_vfo && !strcmp(remote, p->remote_id)) {
      return;
   }
   p->selected_vfo = requested;
   g_strlcpy(p->remote_id, remote, sizeof(p->remote_id));
   rf_update_rtl_interest();
   rf_clear_history(p);

   if (p->remote_id[0]) {
      /* Remote RF streams use the full logical display zoom, not only
       * the local receiver's fractional zoom. */
      p->zoom_initialized = true;
   } else {
      rr_local_bridge_ui_state_t state = {0};

      if (rf_selected_state(p, &state)) {
         rf_zoom_apply_local_bounds(p, state.min_zoom, state.max_zoom);
         p->zoom_initialized = rf_request(p, p->rf_enabled, p->zoom, 0);
      }
   }
   waterfall_gpu_queue(p->drawing);
}

static void rf_refresh_selector(rf_strip_t *p) {
   rf_sync_group(p);
   if (p->grouped || p->owner_required) return;
   char was = p->selected_vfo;
   char was_remote[sizeof(p->remote_id)];
   g_strlcpy(was_remote, p->remote_id, sizeof(was_remote));
   p->selector_refreshing = true;
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p->vfo_select));
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->vfo_select), "follow", "Follow Active (local)");
   bool kept_local = false, kept_remote = false;
   bool any_local = false;

   for (char v = 'A'; v <= 'Z'; v++) {
      rr_local_bridge_ui_state_t state = {0};

      if (!rrclient_local_bridge_ui_state_vfo(v, &state) || !state.waterfall) {
         continue;
      }
      char id[2] = {v, 0};
      char label[24];
      g_snprintf(label, sizeof(label), "Local VFO %c", v);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->vfo_select), id, label);
      any_local = true;

      if (was == v) {
         kept_local = true;
      }
   }

   /* The directly attached RTL-SDR has one shared hardware RF source;
    * it is not a Kiwi virtual VFO or a separate source for each DDC slice. */
   if (rrclient_sdr_local_running()) {
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->vfo_select), "rtl", "Local RTL-SDR (hardware RF)");
      if (!strcmp(was_remote, "local:rrsdr")) {
         kept_remote = true;
      }
   }

   rr_remote_rf_source_t sources[RR_REMOTE_RF_SOURCES_MAX] = {0};
   size_t count = rrclient_media_remote_rf_snapshot(sources, G_N_ELEMENTS(sources));
   char first_remote[256] = {0};

   for (size_t i = 0; i < count && i < G_N_ELEMENTS(sources); i++) {
      if (!sources[i].joined || !sources[i].id[0]) {
         continue;
      }
      char id[sizeof(sources[i].id) + 8], label[256];
      g_snprintf(id, sizeof(id), "remote:%s", sources[i].id);
      const char *separator = strchr(sources[i].id, '|');
      int profile_length = separator ? (int)(separator - sources[i].id) : 0;
      g_snprintf(label, sizeof(label), "%.*s: %s (%s)", profile_length, sources[i].id, sources[i].name, sources[i].room);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->vfo_select), id, label);

      if (!first_remote[0]) {
         g_strlcpy(first_remote, sources[i].id, sizeof(first_remote));
      }

      if (!strcmp(was_remote, sources[i].id)) {
         kept_remote = true;
      }
   }

   if (was_remote[0] && !kept_remote) {
      p->remote_id[0] = 0;
      rf_clear_history(p);
   }

   if (was && !kept_local) {
      p->selected_vfo = 0;
      rf_clear_history(p);
   }

   if (!p->remote_id[0] && !any_local && rrclient_sdr_local_running()) {
      g_strlcpy(p->remote_id, "local:rrsdr", sizeof(p->remote_id));
      p->selected_vfo = 0;
      rf_clear_history(p);
   }
   if (!p->remote_id[0] && !any_local && first_remote[0]) {
      g_strlcpy(p->remote_id, first_remote, sizeof(p->remote_id));
      p->selected_vfo = 0;
      rf_clear_history(p);
   }

   if (p->remote_id[0]) {
      char id[sizeof(p->remote_id) + 8];
      if (!strcmp(p->remote_id, "local:rrsdr")) {
         g_strlcpy(id, "rtl", sizeof(id));
      } else {
         g_snprintf(id, sizeof(id), "remote:%s", p->remote_id);
      }
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->vfo_select), id);
   } else {
      char id[2] = {p->selected_vfo, 0};
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->vfo_select), p->selected_vfo ? id : "follow");
   }
   p->selector_refreshing = false;
}

/* A Kiwi W/F connection may become ready after audio and capability negotiation. Do not leave an enabled viewer blank indefinitely if no RF rows arrive;
 * reassert interest at a bounded rate. */
static gboolean rf_recover_stream(gpointer user) {
   rf_strip_t *p = user;

   if (!p->rf_enabled || p->remote_id[0] || (!gtk_widget_get_mapped(p->drawing) && (!p->fullscreen_drawing || !gtk_widget_get_mapped(p->fullscreen_drawing)))) {
      /* Don't issue repeated Kiwi waterfall recovery requests while
       * the RF display is hidden or its parent tab is minimized. */
      return G_SOURCE_CONTINUE;
   }
   rr_local_bridge_ui_state_t state = {0};

   if (!rf_selected_state(p, &state)) {
      return G_SOURCE_CONTINUE;
   }
   gint64 now = g_get_monotonic_time();

   if (p->received_at && now - p->received_at <= G_GINT64_CONSTANT(3000000)) {
      return G_SOURCE_CONTINUE;
   }

   if (!p->last_retry_at || now - p->last_retry_at >= G_GINT64_CONSTANT(10000000)) {
      unsigned zoom = CLAMP(p->zoom, state.min_zoom, state.max_zoom);
      rf_request(p, TRUE, zoom, 0);
      p->last_retry_at = now;
   }
   waterfall_gpu_queue(p->drawing);

   return G_SOURCE_CONTINUE;
}

static gboolean rf_draw_later(gpointer user) {
   rf_strip_t *p = user;
   p->draw_timer = 0;
   if (gtk_widget_get_mapped(p->drawing)) {
      waterfall_gpu_queue(p->drawing);
   }
   if (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }

   return G_SOURCE_REMOVE;
}

static void rf_row(const char *, const void *, size_t, rrconn_t *, void *);
static void rf_row_message(const rr_event_message_t *message, void *user) {
   rf_row(RR_BRIDGE_SPECTRUM_EVENT, message->payload, message->length, NULL, user);
}

static void rf_row(const char *event, const void *data, size_t len, rrconn_t *connection, void *user) {
   (void)event;
   (void)connection;
   rf_strip_t *p = user;

   if (p->remote_id[0] || !p->rf_enabled || len != sizeof(rr_bridge_spectrum_event) || !data) {
      return;
   }
   const rr_bridge_spectrum_event *packet = data;
   const rr_bridge_spectrum_row *row = &packet->row;
   char vfo = packet->vfo;

   if (vfo != rf_selected_vfo(p) || !rr_bridge_spectrum_valid(row)) {
      return;
   }
   if (spectrum_profile_enabled()) {
      spectrum_rf_received++;
   }
   p->vfo_boundary[p->head] = p->last_vfo && p->last_vfo != vfo;
   p->last_vfo = vfo;
   p->rows[p->head] = *row;
   p->head = (p->head + 1) % G_N_ELEMENTS(p->rows);
   p->count = MIN(p->count + 1, G_N_ELEMENTS(p->rows));
   p->received_at = g_get_monotonic_time();

   if (p->recenter_at && (row->low_hz != p->recenter_low_hz || row->high_hz != p->recenter_high_hz)) {
      p->recenter_at = 0;
      p->pan_hz = 0;
      p->drag_x = p->hover_x;
      p->drag_pan_hz = 0;
   }

   if (!p->draw_timer && (gtk_widget_get_mapped(p->drawing) || (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)))) {
      p->draw_timer = g_timeout_add(100, rf_draw_later, p);
   }
}

/* The client verifies the originating server, subscribed stream, version, sample bounds and room authorization before emitting this GTK-domain row. Never
 * confuse another server's rig A with a local bridge's rig A. */
static void rf_remote_row(const char *event, const void *data, size_t len, rrconn_t *connection, void *user) {
   (void)event;
   (void)connection;
   rf_strip_t *p = user;

   if (!p->rf_enabled || !p->remote_id[0] || !data || len != sizeof(rr_remote_rf_row_t)) {
      return;
   }
   const rr_remote_rf_row_t *packet = data;

   if (strcmp(packet->id, p->remote_id) || !rr_bridge_spectrum_valid(&packet->row)) {
      return;
   }
   if (spectrum_profile_enabled()) {
      spectrum_rf_received++;
   }
   p->vfo_boundary[p->head] = false;
   p->rows[p->head] = packet->row;
   p->head = (p->head + 1) % G_N_ELEMENTS(p->rows);
   p->count = MIN(p->count + 1, G_N_ELEMENTS(p->rows));
   p->received_at = g_get_monotonic_time();

   if (!p->draw_timer && (gtk_widget_get_mapped(p->drawing) || (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)))) {
      p->draw_timer = g_timeout_add(100, rf_draw_later, p);
   }
}

static void rf_local_sdr_row_message(const rr_event_message_t *message, void *user) {
   rf_strip_t *p = user;
   if (!p->rf_enabled || strcmp(p->remote_id, "local:rrsdr") || !message || !message->payload || message->length != sizeof(rr_bridge_spectrum_row)) {
      return;
   }
   const rr_bridge_spectrum_row *row = message->payload;
   if (!rr_bridge_spectrum_valid(row)) {
      return;
   }
   if (spectrum_profile_enabled()) {
      spectrum_rf_received++;
   }
   p->vfo_boundary[p->head] = false;
   p->rows[p->head] = *row;
   p->head = (p->head + 1) % G_N_ELEMENTS(p->rows);
   p->count = MIN(p->count + 1, G_N_ELEMENTS(p->rows));
   p->received_at = g_get_monotonic_time();
   if (!p->draw_timer && (gtk_widget_get_mapped(p->drawing) || (p->fullscreen_drawing && gtk_widget_get_mapped(p->fullscreen_drawing)))) {
      p->draw_timer = g_timeout_add(100, rf_draw_later, p);
   }
}
static void rf_caps_changed(const char *event, const void *data, size_t len, rrconn_t *connection, void *user);
static void rf_remote_catalog(const char *event, const char *data, rrconn_t *connection, void *user) {
   (void)event;
   (void)data;
   (void)connection;
   rf_strip_t *p = user;
   rf_caps_changed(NULL, NULL, 0, NULL, p);
   waterfall_gpu_queue(p->drawing);
}

/* Fractional display crop between backend zoom steps. Both pixels and scale/marker must use these same frequency bounds. */
static void rf_view_bounds(const rf_strip_t *p, const rr_bridge_spectrum_row *row, double *low, double *high) {
   *low = row->low_hz;
   *high = row->high_hz;
   double full = *high - *low;

   if (full <= 0) {
      return;
   }
   double span = full / exp2(p->remote_id[0] ?
                                    p->preferred_zoom : p->zoom_fraction);
   rr_local_bridge_ui_state_t bridge_state = {0};
   double center = rf_selected_state(p, &bridge_state) ? (double)bridge_state.frequency_hz : (*low + *high) / 2;
   double start = CLAMP(center - span / 2 + p->pan_hz, *low, *high - span);
   *low = start;
   *high = start + span;
}

/* Perspective RF uses the original receiver power rows. Each ridge maps
 * the current display crop into that row's own frequency limits, so zoom,
 * pan and receiver changes do not silently shift old samples. */
static void rf_draw_perspective(cairo_t *cr,rf_strip_t *p,
                                double low,double high,int width,int height) {
   const unsigned columns=waterfall_3d_columns(width,waterfall_3d_quality(p->perspective_quality,&p->auto_quality));
   const unsigned stride=waterfall_3d_row_stride(waterfall_3d_quality(p->perspective_quality,&p->auto_quality));
   const unsigned max_rows[]={32,128,RF_HISTORY};
   const double depth_ratios[]={.40,.57,.70};
   const double projected_depth=height*depth_ratios[MIN(p->perspective_angle,2)];
   const unsigned depth=waterfall_3d_visible_rows(p->count,
              max_rows[MIN(p->perspective_depth,2)],projected_depth);
   const unsigned ridges=waterfall_3d_drawn_rows(depth,stride);
   const double lean[]={.055,.12,.20};
   const double slopes[]={.40,.57,.70};
   const double peaks[]={.23,.36,.49};
   const double side=MAX(5.,width*.012);
   const double skew=width*lean[MIN(p->perspective_angle,2)];
   const double retreat=height*slopes[MIN(p->perspective_angle,2)];
   const double span_width=MAX(1.,width-skew-side*2.);
   const double floor_y=height-5.;
   const double amplitude=height*peaks[MIN(p->perspective_height,2)];
   double values[257];
   cairo_save(cr);
   cairo_rectangle(cr,0,0,width,height);
   cairo_clip(cr);
   cairo_set_antialias(cr,CAIRO_ANTIALIAS_BEST);
   cairo_set_source_rgba(cr,.42,.62,.75,.20);
   cairo_set_line_width(cr,1.);
   for(unsigned i=0;i<=6;i++) {
      const double d=i/6.;
      cairo_move_to(cr,side+d*skew,floor_y-d*retreat);
      cairo_line_to(cr,side+d*skew+span_width,floor_y-d*retreat);
   }
   for(unsigned i=0;i<=8;i++) {
      const double x=side+span_width*i/8.;
      cairo_move_to(cr,x,floor_y);
      cairo_line_to(cr,x+skew,floor_y-retreat);
   }
   cairo_stroke(cr);
   for(int ridge=(int)ridges-1;ridge>=0;ridge--) {
      const unsigned age=(unsigned)ridge*stride;
      const unsigned index=(p->head+G_N_ELEMENTS(p->rows)-1-age)%
                            G_N_ELEMENTS(p->rows);
      const rr_bridge_spectrum_row *row=&p->rows[index];
      const double fraction=MIN(1.,age*WATERFALL_3D_ROW_PX/MAX(1.,retreat));
      const double x0=side+skew*fraction;
      const double baseline=floor_y-retreat*fraction;
      const double scale=amplitude*(1.-fraction*.38);
      const double row_span=(double)row->high_hz-row->low_hz;
      for(unsigned i=0;i<=columns;i++) {
         const double hz=low+(high-low)*i/columns;
         const double bin_index=row_span>0. ?
            (hz-row->low_hz)*RR_BRIDGE_SPECTRUM_BINS/row_span-.5 : -1.;
         double strength=0.;
         if(bin_index>=0. && bin_index<RR_BRIDGE_SPECTRUM_BINS) {
            /* Peak-preserving reduction when several RF bins share a
             * screen column, linear interpolation only when magnified. */
            const double half=(high-low)*RR_BRIDGE_SPECTRUM_BINS/
                                MAX(1.,row_span)/columns*.5;
            const int first=MAX(0,(int)ceil(bin_index-half));
            const int last=MIN(RR_BRIDGE_SPECTRUM_BINS-1,
                               (int)floor(bin_index+half));
            double power=0.;
            if(first<=last) {
               for(int b=first;b<=last;b++)
                  power=MAX(power,(double)row->power[b]);
            } else {
               const unsigned a=(unsigned)bin_index;
               const unsigned b=MIN(a+1,RR_BRIDGE_SPECTRUM_BINS-1);
               const double t=bin_index-a;
               power=row->power[a]*(1.-t)+row->power[b]*t;
            }
            strength=CLAMP(power/255.+p->display_gain_db/80.,0.,1.);
         }
         values[i]=waterfall_exaggerate(strength,p->exaggeration);
      }
      for(unsigned i=0;i<columns;i++) {
         const double x1=x0+span_width*i/columns;
         const double x2=x0+span_width*(i+1)/columns;
         const uint32_t rgb=palette_pixel(MAX(values[i],values[i+1]),
                                           p->palette_index);
         cairo_new_path(cr);
         cairo_move_to(cr,x1,baseline);
         cairo_line_to(cr,x1,baseline-values[i]*scale);
         cairo_line_to(cr,x2,baseline-values[i+1]*scale);
         cairo_line_to(cr,x2,baseline);
         cairo_close_path(cr);
         const double light=CLAMP(.78-(values[i+1]-values[i])*.72,.52,1.12);
         cairo_set_source_rgba(cr,
            CLAMP(((rgb>>16)&255)/255.*light,0.,1.),
            CLAMP(((rgb>>8)&255)/255.*light,0.,1.),
            CLAMP((rgb&255)/255.*light,0.,1.),.27+.48*(1.-fraction));
         cairo_fill(cr);
      }
      cairo_new_path(cr);
      for(unsigned i=0;i<=columns;i++) {
         const double x=x0+span_width*i/columns;
         const double y=baseline-values[i]*scale;
         if(i==0)cairo_move_to(cr,x,y);
         else cairo_line_to(cr,x,y);
      }
      if(age==0) {
         cairo_set_source_rgba(cr,0.,0.,0.,.85);
         cairo_set_line_width(cr,3.6);
         cairo_stroke_preserve(cr);
         cairo_set_source_rgba(cr,.90,.97,1.,1.);
         cairo_set_line_width(cr,1.8);
      } else {
         cairo_set_source_rgba(cr,.76,.92,1.,.24+.58*(1.-fraction));
         cairo_set_line_width(cr,.75);
      }
      cairo_stroke(cr);
      /* RF rows can span different VFOs. Preserve the existing boundary
       * marker as an explicit ridge break rather than blending spectra. */
      if(p->vfo_boundary[index]) {
         cairo_set_source_rgba(cr,1.,.7,.25,.9);
         cairo_move_to(cr,x0,baseline+1.);
         cairo_line_to(cr,x0+span_width,baseline+1.);
         cairo_set_line_width(cr,1.4);
         cairo_stroke(cr);
      }
   }
   cairo_restore(cr);
}

#ifdef RR_WATERFALL_GPU_GL
typedef struct {
   const spectrum_panel_t *af;
   const rf_strip_t *rf;
   double low,high,half_bin;
} waterfall_gpu_source_t;
static double waterfall_gpu_af_sample(const void *user,unsigned age,
                                       unsigned col,unsigned columns) {
   const waterfall_gpu_source_t *src=user;
   const spectrum_panel_t *p=src->af;
   const unsigned index=(p->head+HISTORY-1-age)%HISTORY;
   const double bin=af_fractional_bin(p,
      (double)col*(columns-1)/columns,columns);
   return waterfall_exaggerate(level(af_pixel_db(p->rows[index],bin,src->half_bin),
                p->display_gain_db),p->exaggeration);
}
static double waterfall_gpu_rf_sample(const void *user,unsigned age,
                                       unsigned col,unsigned columns) {
   const waterfall_gpu_source_t *src=user;
   const rf_strip_t *p=src->rf;
   const unsigned index=(p->head+G_N_ELEMENTS(p->rows)-1-age)%
                         G_N_ELEMENTS(p->rows);
   const rr_bridge_spectrum_row *row=&p->rows[index];
   const double span=(double)row->high_hz-row->low_hz;
   if(span<=0.)return 0.;
   const double hz=src->low+(src->high-src->low)*col/columns;
   const double bin=(hz-row->low_hz)*RR_BRIDGE_SPECTRUM_BINS/span-.5;
   if(bin<0. || bin>=RR_BRIDGE_SPECTRUM_BINS)return 0.;
   const double half=(src->high-src->low)*RR_BRIDGE_SPECTRUM_BINS/
                      span/columns*.5;
   double power;
   if(half>.5) {
      const int first=MAX(0,(int)ceil(bin-half));
      const int last=MIN(RR_BRIDGE_SPECTRUM_BINS-1,(int)floor(bin+half));
      power=row->power[(unsigned)bin];
      for(int i=first;i<=last;i++)
         power=MAX(power,(double)row->power[i]);
   } else {
      const unsigned i=(unsigned)bin;
      const unsigned j=MIN(i+1,RR_BRIDGE_SPECTRUM_BINS-1);
      const double part=bin-i;
      power=row->power[i]*(1.-part)+row->power[j]*part;
   }
   return waterfall_exaggerate(CLAMP(power/255.+p->display_gain_db/80.,0.,1.),p->exaggeration);
}
static gboolean waterfall_gpu_rf_boundary(const void *user,unsigned age) {
   const rf_strip_t *p=((const waterfall_gpu_source_t *)user)->rf;
   const unsigned index=(p->head+G_N_ELEMENTS(p->rows)-1-age)%
                         G_N_ELEMENTS(p->rows);
   return p->vfo_boundary[index];
}
static gboolean waterfall_gpu_render(GtkGLArea *area,GdkGLContext *context,
                                     gpointer unused) {
   (void)context;(void)unused;
   if(gtk_gl_area_get_error(area)) {
      waterfall_gpu_context_check(area);
      return TRUE;
   }
   const gboolean is_rf=GPOINTER_TO_INT(
      g_object_get_data(G_OBJECT(area),"rr-wf-rf"));
   void *owner=g_object_get_data(G_OBJECT(area),"rr-wf-owner");
   if(!owner)return TRUE;
   GtkWidget *drawing=g_object_get_data(G_OBJECT(area),"rr-wf-drawing");
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   /* Initialize the actual GL context before inspecting data or 3D
    * preference. The old path returned with !count and never marked the
    * renderer ready, leaving GPU-only 3D permanently stuck in 2D. */
   const gboolean was_ready=state && state->ready;
   const gboolean was_failed=state && state->failed;
   if(!state || !rr_wf_gl_init(area,state)) {
      if(drawing && state && state->failed && !was_failed)
         gtk_widget_queue_draw(drawing);
      return TRUE;
   }
   if(!was_ready && drawing)
      gtk_widget_queue_draw(drawing);
   const unsigned origin=GPOINTER_TO_INT(
      g_object_get_data(G_OBJECT(area),"rr-wf-rf")) ?
      waterfall_origin_active(((rf_strip_t *)owner)->dimension,
         ((rf_strip_t *)owner)->origin_2d,((rf_strip_t *)owner)->origin_3d) :
      waterfall_origin_active(((spectrum_panel_t *)owner)->dimension,
         ((spectrum_panel_t *)owner)->origin_2d,((spectrum_panel_t *)owner)->origin_3d);
   const rr_waterfall_geometry geom=spectrum_geometry(GTK_WIDGET(area),
                                                      origin>=WF_ORIGIN_LEFT);
   waterfall_gpu_source_t source={0};
   rr_wf_gl_scene_t scene={0};
   scene.source=&source;
   scene.plot_height=geom.plot_height;
   scene.row_pitch_px=WATERFALL_3D_ROW_PX;
   scene.horizontal=geom.horizontal;
   scene.reverse_time=waterfall_origin_reverse_3d(origin);
   if(is_rf) {
      rf_strip_t *p=owner;
      if(p->dimension!=1 || !p->rf_enabled ||
         !p->count || g_get_monotonic_time()-p->received_at>3000000)
         return TRUE; /* Software path covers inactive or rotated views. */
      const rr_bridge_spectrum_row *row=
         &p->rows[(p->head+G_N_ELEMENTS(p->rows)-1)%G_N_ELEMENTS(p->rows)];
      source.rf=p;
      rf_view_bounds(p,row,&source.low,&source.high);
      const unsigned quality=waterfall_3d_quality(p->perspective_quality,&p->auto_quality);
      const unsigned maximum[]={32,128,RF_HISTORY};
      const double ratios[]={.40,.57,.70};
      const double projected_depth=geom.plot_height*ratios[MIN(p->perspective_angle,2)];
      const unsigned visible=waterfall_3d_visible_rows(p->count,
                   maximum[MIN(p->perspective_depth,2)],projected_depth);
      scene.row_step=waterfall_3d_row_stride(quality);
      scene.rows=waterfall_3d_drawn_rows(visible,scene.row_step);
      scene.columns=waterfall_3d_columns(geom.width,quality);
      scene.sample=waterfall_gpu_rf_sample;
      scene.boundary=waterfall_gpu_rf_boundary;
      scene.palette=p->palette_index;
      scene.angle=p->perspective_angle;
      scene.peak_height=p->perspective_height;
   } else {
      spectrum_panel_t *p=owner;
      if(p->dimension!=1 || !p->count)return TRUE;
      source.af=p;
      const unsigned quality=waterfall_3d_quality(p->perspective_quality,&p->auto_quality);
      const unsigned columns=waterfall_3d_columns(geom.width,quality);
      source.half_bin=fabs(af_fractional_bin(p,1.,columns)-
                           af_fractional_bin(p,0.,columns))*.5;
      const unsigned maximum[]={48,160,HISTORY};
      const double ratios[]={.40,.57,.70};
      const double projected_depth=geom.plot_height*ratios[MIN(p->perspective_angle,2)];
      const unsigned visible=waterfall_3d_visible_rows(p->count,
                   maximum[MIN(p->perspective_depth,2)],projected_depth);
      scene.row_step=waterfall_3d_row_stride(quality);
      scene.rows=waterfall_3d_drawn_rows(visible,scene.row_step);
      scene.columns=columns;
      scene.sample=waterfall_gpu_af_sample;
      scene.palette=p->palette_index==AF_STEREO_PALETTE?0:p->palette_index;
      scene.angle=p->perspective_angle;
      scene.peak_height=p->perspective_height;
   }
   const gint64 started_us=g_get_monotonic_time();
   const gboolean success=rr_wf_gl_draw(area,&scene,palette_pixel);
   /* GL submission is asynchronous. Sync only one in twelve Auto frames
    * to include actual GPU completion in the measured budget. */
   if(success) {
      waterfall_auto_quality_t *adaptive=is_rf ?
         &((rf_strip_t *)owner)->auto_quality :
         &((spectrum_panel_t *)owner)->auto_quality;
      const unsigned setting=is_rf ?
         ((rf_strip_t *)owner)->perspective_quality :
         ((spectrum_panel_t *)owner)->perspective_quality;
      if(setting==WATERFALL_3D_AUTO && !(++adaptive->gpu_frames%12)) {
         glFinish();
         if(waterfall_3d_quality_sample(setting,adaptive,
                        g_get_monotonic_time()-started_us))
            waterfall_gpu_queue(drawing);
      }
   }
   return TRUE;
}
#endif
static gboolean rf_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
   gint64 draw_started_us = g_get_monotonic_time();
   rf_strip_t *p = data;
   const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
   int w = g.width, h = g.height;
   const gboolean gpu=waterfall_perspective_enabled(p->dimension,waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d),
                      widget) && waterfall_gpu_active(widget);
   if(!gpu) {
      cairo_set_source_rgb(cr, .06, .08, .11);
      cairo_paint(cr);
   }

   if (!p->rf_enabled || !p->count || g_get_monotonic_time() - p->received_at > 3000000) {
      if (p->rf_enabled) {
         cairo_set_source_rgb(cr, .72, .77, .82);
         cairo_set_font_size(cr, 12 * spectrum_ui_scale());
         cairo_move_to(cr, 12, 24);
         cairo_show_text(cr, "Waiting for RF spectrum data...");
      }

      return FALSE;
   }
   if (w < 8 || h < 8) return FALSE;
   int plot_h = g.plot_height;
   /* Keep fixed vertical time resolution; only copy visible history. */
   const double row_pitch=waterfall_2d_pitch(p->history_scale,p->count,plot_h,32);
   int depth = MIN((int)p->count,
                   MAX(1,(int)ceil(plot_h/row_pitch)));
   const rr_bridge_spectrum_row *latest = &p->rows[(p->head + G_N_ELEMENTS(p->rows) - 1) % G_N_ELEMENTS(p->rows)];
   double view_low, view_high;
   rf_view_bounds(p, latest, &view_low, &view_high);
   spectrum_geometry_begin(cr, &g);
   if(waterfall_perspective_enabled(p->dimension,waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d),widget)) {
      if(!gpu) {
         cairo_save(cr);
         if(waterfall_origin_reverse_3d(p->origin_3d)) {
            cairo_translate(cr,0.,plot_h);
            cairo_scale(cr,1.,-1.);
         }
         rf_draw_perspective(cr,p,view_low,view_high,w,plot_h);
         cairo_restore(cr);
      }
   } else {
   /* Build one tightly packed ARGB32 image; avoid thousands of Cairo state changes/fills on the audio client's GTK main thread. */
   cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, RR_BRIDGE_SPECTRUM_BINS, depth);

   if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(surface);

      return FALSE;
   }
   unsigned char *pixels = cairo_image_surface_get_data(surface);
   int stride = cairo_image_surface_get_stride(surface);

   for (int y = 0; y < depth; y++) {
      unsigned index = (p->head + G_N_ELEMENTS(p->rows) - 1 - y) % G_N_ELEMENTS(p->rows);
      uint32_t *dest = (uint32_t *)(pixels + y * stride);

      for (unsigned x = 0; x < RR_BRIDGE_SPECTRUM_BINS; x++) {
         double hz = view_low + (view_high - view_low) * (x + .5) / RR_BRIDGE_SPECTRUM_BINS;
         double span = (double)p->rows[index].high_hz - p->rows[index].low_hz;
         int bin = span > 0 ? (int)((hz - p->rows[index].low_hz) * RR_BRIDGE_SPECTRUM_BINS / span) : -1;
         dest[x] = bin >= 0 && bin < RR_BRIDGE_SPECTRUM_BINS
                      ? palette_pixel(waterfall_exaggerate(CLAMP(p->rows[index].power[bin] / 255.0 + p->display_gain_db / 80.0, 0.0, 1.0),p->exaggeration), p->palette_index)
                      : 0xff0d1621u;
      }

      if (p->vfo_boundary[index]) {
         for (unsigned x = 0; x < RR_BRIDGE_SPECTRUM_BINS; x++) {
            dest[x] = 0xffe640;
         }
      }
   }

   cairo_surface_mark_dirty(surface);
   cairo_save(cr);
   if(waterfall_origin_reverse_2d(waterfall_origin_active(p->dimension,p->origin_2d,p->origin_3d))) {
      cairo_translate(cr,0.,plot_h);
      cairo_scale(cr,1.,-1.);
   }
   cairo_scale(cr, (double)w / RR_BRIDGE_SPECTRUM_BINS,
                  row_pitch);
   cairo_set_source_surface(cr, surface, 0, 0);
   cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
   cairo_paint(cr);
   cairo_restore(cr);
   cairo_surface_destroy(surface);
   }
   /* Tune marker is display-only. The frequency and RF span come from generic bridge state/rows, never Kiwi-specific arithmetic. */
   rr_local_bridge_ui_state_t marker_state = {0};
   uint64_t tuned_hz = 0;

   if (p->grouped && p->group_ready) {
      tuned_hz = p->group_state.frequency;
   } else if (rf_selected_state(p, &marker_state)) {
      tuned_hz = marker_state.frequency_hz;
   }

   if (tuned_hz && tuned_hz >= view_low && tuned_hz <= view_high) {
      double x = ((double)tuned_hz - view_low) * (w - 1) / (view_high - view_low);
      cairo_save(cr);
      cairo_set_source_rgba(cr, 1.0, .16, .14, .98);
      cairo_set_line_width(cr, 1.0);
      cairo_move_to(cr, x + .5, 0);
      cairo_line_to(cr, x + .5, plot_h);
      cairo_stroke(cr);
      cairo_move_to(cr, x, plot_h - 1);
      cairo_line_to(cr, x - 5, plot_h - 8);
      cairo_line_to(cr, x + 5, plot_h - 8);
      cairo_close_path(cr);
      cairo_fill(cr);
      cairo_restore(cr);
   }
   /* Scale follows bridge-provided actual RF bounds, not the selected zoom or a client-side approximation of Kiwi's tuning state. */
   double low = view_low / 1e6, high = view_high / 1e6;
   cairo_set_source_rgba(cr, 0, 0, 0, .80);
   cairo_rectangle(cr, 0, plot_h, w, h - plot_h);
   cairo_fill(cr);
   cairo_set_source_rgb(cr, .95, .96, .98);
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
   cairo_set_font_size(cr, SPECTRUM_AXIS_FONT * spectrum_ui_scale());

   /* Narrow RF panels show fewer labels, but still cover the full RF span. */
   int tick_intervals = spectrum_tick_intervals(w);
   for (int tick = 0; tick <= tick_intervals; tick++) {
      double x = (w - 1.) * tick / tick_intervals;
      double mhz = low + (high - low) * tick / tick_intervals;
      char label[40];
      snprintf(label, sizeof(label), "%.3f", mhz);
      spectrum_axis_label(cr, &g, x, label);
   }

   if (p->hover_widget == widget && rr_waterfall_plot_contains(&g, p->hover_x, p->hover_y) && view_high > view_low && w > 1) {
      double x = rr_waterfall_frequency_x(&g, p->hover_x, p->hover_y);
      double freq = (view_low + (view_high - view_low) * x / (w - 1)) / 1e6;
      char label[48];
      snprintf(label, sizeof(label), "%.6f MHz", freq);
      spectrum_hover_label(cr, &g, x, label);
   }

   cairo_restore(cr);
   if(waterfall_perspective_enabled(p->dimension,waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d),widget) && !gpu &&
      waterfall_3d_quality_sample(p->perspective_quality,&p->auto_quality,
                                  g_get_monotonic_time()-draw_started_us))
      waterfall_gpu_queue(widget);
   spectrum_profile_draw("RF", &spectrum_rf_perf, draw_started_us);
   return FALSE;
}

static gboolean rf_hover(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   rf_strip_t *p = data;

   if (p->hover_widget && p->hover_widget != widget) {
      gtk_widget_queue_draw(p->hover_widget);
   }
   p->hover_widget = widget;
   p->hover_x = event->x;
   p->hover_y = event->y;

   if (p->dragging && (event->state & GDK_BUTTON1_MASK) && p->count) {
      const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
      const double x = rr_waterfall_frequency_x(&g, event->x, event->y);
      if (fabs(x - p->drag_x) > 4.) {
         p->drag_moved = true;
      }
      if (!p->drag_moved) {
         gtk_widget_queue_draw(widget);
         return FALSE;
      }
      int width = g.width;
      const rr_bridge_spectrum_row *row = &p->rows[(p->head + G_N_ELEMENTS(p->rows) - 1) % G_N_ELEMENTS(p->rows)];
      double full = (double)row->high_hz - row->low_hz;
      double span = full / exp2(p->remote_id[0] ?
                                       p->preferred_zoom : p->zoom_fraction);

      if (width > 1 && full > 0) {
         double wanted = p->drag_pan_hz - (x - p->drag_x) * span / (width - 1);
         rr_local_bridge_ui_state_t bridge_state = {0};
         double center = rf_selected_state(p, &bridge_state) ? (double)bridge_state.frequency_hz : (row->low_hz + row->high_hz) / 2.;
         double base = center - span / 2.;
         double min_pan = (double)row->low_hz - base;
         double max_pan = (double)row->high_hz - span - base;
         p->pan_hz = CLAMP(wanted, min_pan, max_pan);
         /* Crossing the current W/F data edge requests a new RF window. Throttle commands until the bridge delivers rows at the new center. */
         gint64 now = g_get_monotonic_time();

         if (wanted != p->pan_hz && (!p->recenter_at || now - p->recenter_at > 300000) &&
             (!p->recenter_at || row->low_hz != p->recenter_low_hz || row->high_hz != p->recenter_high_hz)) {
            double overflow = wanted - p->pan_hz;
            double new_center = CLAMP((row->low_hz + row->high_hz) / 2. + overflow, full / 2., 30000000. - full / 2.);

            if (rf_request(p, p->rf_enabled, p->zoom, (uint64_t)(new_center + .5))) {
               p->recenter_at = now;
               p->recenter_low_hz = row->low_hz;
               p->recenter_high_hz = row->high_hz;
            }
         }
      }
   }
   gtk_widget_queue_draw(widget);

   return FALSE;
}

static gboolean rf_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
   rf_strip_t *p = data;
   (void)event;

   if (p->hover_widget == widget) {
      p->hover_widget = NULL;
   }
   gtk_widget_queue_draw(widget);

   return FALSE;
}

static void rf_gain_changed(GtkRange *range, gpointer data) {
   rf_strip_t *p = data;
   p->display_gain_db = gtk_range_get_value(range);
   waterfall_gain_save(p->gain_setting_key, p->display_gain_db);
   waterfall_gpu_queue(p->drawing);
}

/* Only copied, immutable bridge fields may be read by GTK. */
static gboolean rf_ui_caps(const rf_strip_t *p, unsigned *min_zoom, unsigned *max_zoom) {
   rr_local_bridge_ui_state_t state = {0};

   if (p->remote_id[0]) {
      if (min_zoom) {
         *min_zoom = 0;
      }

      if (max_zoom) {
         *max_zoom = 6;
      }

      return TRUE;
   }

   if (!rf_selected_state(p, &state)) {
      return FALSE;
   }

   if (min_zoom) {
      *min_zoom = state.min_zoom;
   }

   if (max_zoom) {
      *max_zoom = state.max_zoom;
   }

   return TRUE;
}

static void rf_caps_changed(const char *event, const void *data, size_t len, rrconn_t *connection, void *user) {
   (void)event;
   (void)data;
   (void)len;
   (void)connection;
   rf_strip_t *p = user;
   char before = p->last_vfo;
   rf_refresh_selector(p);
   rf_update_rtl_interest();
   if (before && before != rf_selected_vfo(p)) {
      rf_clear_history(p);
   }
   unsigned min_zoom, max_zoom;
   bool available = rf_ui_caps(p, &min_zoom, &max_zoom);
   gtk_widget_set_visible(p->enabled, available || p->remote_id[0]);
   gtk_widget_set_visible(p->gain, available || p->remote_id[0]);

   if (p->remote_id[0]) {
      p->zoom_initialized = true;

      return;
   }

   /* Observe the receiver's confirmed VFO state, not the tentative
    * frequency edit. Recenter only on a real change: unchanged events
    * must not override deliberate manual RF panning. */
   rr_local_bridge_ui_state_t tuned = {0};
   if (available && rf_selected_state(p, &tuned) && tuned.frequency_hz) {
      if (p->last_confirmed_hz && tuned.frequency_hz != p->last_confirmed_hz) {
         p->pan_hz = 0;
         p->recenter_at = 0;
         unsigned native = CLAMP(p->zoom, min_zoom, max_zoom);
         rf_request(p, p->rf_enabled, native, tuned.frequency_hz);
         waterfall_gpu_queue(p->drawing);
         if (p->fullscreen_drawing) waterfall_gpu_queue(p->fullscreen_drawing);
      }
      p->last_confirmed_hz = tuned.frequency_hz;
   } else {
      p->last_confirmed_hz = 0;
   }

   if (available) {
      /* Upstream zoom limits affect only this receiver's effective clock,
       * never the viewer's saved preference. Reapply a previously clipped
       * zoom when a more capable SDR reconnects or becomes selected. */
      unsigned native;
      double fraction;
      rr_rf_zoom_local_levels(p->preferred_zoom, min_zoom, max_zoom,
                              &native, &fraction);
      if (!p->zoom_initialized || p->zoom != native ||
          fabs(p->zoom_fraction - fraction) > 0.00001) {
         if (rf_request(p, p->rf_enabled, native, 0)) {
            p->zoom = native;
            p->zoom_fraction = fraction;
            p->zoom_initialized = true;
         } else {
            p->zoom_initialized = false;
         }
      }
   }

   if (!available) {
      p->zoom_initialized = false;
   }
}

static void rf_toggle(GtkToggleButton *button, gpointer data) {
   rf_strip_t *p = data;
   p->rf_enabled = gtk_toggle_button_get_active(button);
   rf_update_rtl_interest();

   /* This checkbox controls the viewer, not the receiver's lifetime.
    * Disabling upstream W/F closes Kiwi's independent WebSocket and can
    * make some receivers briefly drop/reallocate the SND audio channel.
    * Leave acquisition running; simply stop painting/accumulating rows.
    * Re-enabling reapplies the requested center/zoom. */
   if (p->rf_enabled && !p->remote_id[0]) {
      rf_request(p, true, p->zoom, 0);
   }

   if (!p->rf_enabled) {
      p->count = 0;
      p->head = 0;
   }
   waterfall_gpu_queue(p->drawing);

   if (p->fullscreen_drawing) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
}

static gboolean rf_scroll(GtkWidget *widget, GdkEventScroll *event, gpointer data) {
   rf_strip_t *p = data;
   int delta = 0;

   if (event->direction == GDK_SCROLL_UP) {
      delta = 1;
   } else if (event->direction == GDK_SCROLL_DOWN) {
      delta = -1;
   } else if (event->direction == GDK_SCROLL_SMOOTH) {
      if (event->delta_y < 0) {
         delta = 1;
      } else if (event->delta_y > 0) {
         delta = -1;
      }
   }

   if (!delta) {
      return FALSE;
   }

   if (p->remote_id[0]) {
      /* Crop the received RF bins without changing the server's shared acquisition window (other subscribers may be listening). */
      p->preferred_zoom = CLAMP(p->preferred_zoom + delta * .20, 0., 6.);
      rf_zoom_setting_save(p);
      p->pan_hz = 0;
      waterfall_gpu_queue(p->drawing);

      if (p->fullscreen_drawing) {
         waterfall_gpu_queue(p->fullscreen_drawing);
      }

      return TRUE;
   }
   unsigned min_zoom, max_zoom;

   if (!rf_ui_caps(p, &min_zoom, &max_zoom)) {
      return FALSE;
   }
   double current = (double)p->zoom + p->zoom_fraction;
   double requested = CLAMP(current + delta * .20, (double)min_zoom, (double)max_zoom);
   /* A temporarily limited receiver must not erase the saved zoom merely
    * because the user scrolls against an unavailable end stop. */
   if (fabs(requested - current) < 0.00001) return TRUE;
   unsigned native = (unsigned)floor(requested);
   double fraction = requested - native;
   bool native_changed = native != p->zoom;

   if (native != p->zoom) {
      if (!rf_request(p, p->rf_enabled, native, 0)) {
         return TRUE;
      }
      p->zoom = native;
   }
   p->zoom_fraction = fraction;
   p->preferred_zoom = requested;
   rf_zoom_setting_save(p);

   if (native_changed || fraction == 0) {
      p->pan_hz = 0;
   }
   waterfall_gpu_queue(p->drawing);

   if (p->fullscreen_drawing) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }

   return TRUE;
}

static void rf_fullscreen_closed(GtkWidget *widget, gpointer user) {
   rf_strip_t *p = user;
   (void)widget;
   p->fullscreen = NULL;

   if (p->hover_widget == p->fullscreen_drawing) {
      p->hover_widget = NULL;
   }
   p->fullscreen_drawing = NULL;
   p->dragging = false;
}

/* Schedule only a real single-click release. GTK sends the double-click
 * press after the first release; defer CAT tuning until it can be cancelled. */
static gboolean rf_single_tune(gpointer user) {
   rf_strip_t *p = user;
   p->click_timer = 0;
   if (p->grouped) {
      rf_sync_group(p);
      const rrclient_vfo_panel_target_t *a = &p->click_target, *b = &p->group_state.target;
      if (p->group_ready && p->group_state.tunable && !p->group_state.transmitting &&
          a->vfo == b->vfo && !strcmp(a->profile, b->profile) && !strcmp(a->room, b->room) && !strcmp(a->uuid, b->uuid)) {
         rrclient_vfo_panel_control_t request = {.target = *a, .action = RR_VFO_PANEL_FREQUENCY, .number = p->click_hz};
         event_emit_message(&(rr_event_message_t){.name = RRCLIENT_VFO_PANEL_CONTROL, .payload = &request, .length = sizeof(request)});
      }
      return G_SOURCE_REMOVE;
   }
   if (p->click_vfo >= 'A' && p->click_vfo <= 'Z' && rrclient_local_bridge_request_tune(RR_LOCAL_TUNE_FREQUENCY, p->click_vfo, p->click_hz, NULL)) {
      /* Match the display to the exact spectrum VFO that was clicked,
       * without changing active room/VFO selection. */
      vfo_controls_local_spectrum_tuned(p->click_vfo, p->click_hz);
   }
   return G_SOURCE_REMOVE;
}
static gboolean rf_release(GtkWidget *widget, GdkEventButton *event, gpointer user) {
   rf_strip_t *p = user;
   if (event->button != GDK_BUTTON_PRIMARY || !p->dragging) {
      return FALSE;
   }
   p->dragging = false;
   const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
   const double x = rr_waterfall_frequency_x(&g, event->x, event->y);
   if (fabs(x - p->drag_x) > 4.) {
      p->drag_moved = true;
   }
   if (p->drag_moved || (p->remote_id[0] && !p->grouped) ||
       (p->grouped && (!p->group_ready || !p->group_state.tunable || p->group_state.transmitting)) ||
       !p->rf_enabled || !p->count || event->state & GDK_CONTROL_MASK) {
      return TRUE;
   }
   int width = g.width;
   if (width < 2 || !rr_waterfall_plot_contains(&g, event->x, event->y)) {
      return TRUE;
   }
   const rr_bridge_spectrum_row *row = &p->rows[(p->head + G_N_ELEMENTS(p->rows) - 1) % G_N_ELEMENTS(p->rows)];
   double low, high;
   rf_view_bounds(p, row, &low, &high);
   if (high <= low) {
      return TRUE;
   }
   p->click_vfo = rf_selected_vfo(p);
   p->click_target = p->group_state.target;
   p->click_hz = (uint64_t)(low + (high - low) * CLAMP(x, 0., width - 1.) / (width - 1) + .5);
   if (p->click_timer) {
      g_source_remove(p->click_timer);
   }
   gint delay = 250;
   GtkSettings *settings = gtk_widget_get_settings(widget);
   if (settings) {
      g_object_get(settings, "gtk-double-click-time", &delay, NULL);
   }
   p->click_timer = g_timeout_add(MAX(150, delay + 20), rf_single_tune, p);
   return TRUE;
}

static void rf_zoom_activate(GtkCheckMenuItem *item, gpointer data) {
   if (!gtk_check_menu_item_get_active(item)) {
      return;
   }
   rf_strip_t *p = g_object_get_data(G_OBJECT(item), "rf-panel");
   unsigned zoom = GPOINTER_TO_UINT(data);

   if (p->remote_id[0]) {
      p->preferred_zoom = CLAMP((double)zoom, 0., 6.);
   } else {
      if (!rf_request(p, p->rf_enabled, zoom, 0)) {
         return;
      }
      p->zoom = zoom;
      p->zoom_fraction = 0;
      p->preferred_zoom = (double)zoom;
   }
   p->pan_hz = 0;
   rf_zoom_setting_save(p);
   waterfall_gpu_queue(p->drawing);

   if (p->fullscreen_drawing) {
      waterfall_gpu_queue(p->fullscreen_drawing);
   }
}

/* Fullscreen wiring refers to the click handler defined below. */
static gboolean rf_click(GtkWidget *widget, GdkEventButton *event, gpointer user);

static void rf_fullscreen_toggle(rf_strip_t *p) {
   if (p->fullscreen) {
      gtk_widget_destroy(p->fullscreen);
      return;
   }
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   p->fullscreen = window;
   gtk_window_set_title(GTK_WINDOW(window), "RustyRig RF Waterfall");
   GtkWidget *drawing = waterfall_drawing_new();
   p->fullscreen_drawing = drawing;
   gtk_widget_add_events(drawing, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_POINTER_MOTION_MASK |
                                     GDK_LEAVE_NOTIFY_MASK);
   gtk_container_add(GTK_CONTAINER(window), waterfall_gpu_surface(drawing,p,TRUE));
   g_signal_connect(window, "destroy", G_CALLBACK(rf_fullscreen_closed), p);
   g_signal_connect(window, "key-press-event", G_CALLBACK(spectrum_fullscreen_key), NULL);
   g_signal_connect(drawing, "draw", G_CALLBACK(rf_draw), p);
   g_signal_connect(drawing, "button-press-event", G_CALLBACK(rf_click), p);
   g_signal_connect(drawing, "button-release-event", G_CALLBACK(rf_release), p);
   g_signal_connect(drawing, "motion-notify-event", G_CALLBACK(rf_hover), p);
   g_signal_connect(drawing, "leave-notify-event", G_CALLBACK(rf_leave), p);
   g_signal_connect(drawing, "scroll-event", G_CALLBACK(rf_scroll), p);
   gtk_widget_show_all(window);
   gtk_window_fullscreen(GTK_WINDOW(window));
   gtk_window_present(GTK_WINDOW(window));
}
static void rf_fullscreen_menu_activate(GtkMenuItem *item,gpointer user) {
   (void)item;
   rf_fullscreen_toggle((rf_strip_t *)user);
}

static gboolean rf_context_menu(GdkEventButton *event, rf_strip_t *p) {
   if (event->type != GDK_BUTTON_PRESS || event->button != 3) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   gtk_tuning_group_menu_append(menu, p->member);
   GtkWidget *palette_item = gtk_menu_item_new_with_label("Color palette");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(palette_item), waterfall_palette_menu(p->palette_index, &p->palette_index, p->palette_setting_key, p->drawing, &p->fullscreen_drawing, FALSE));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), palette_item);
   GtkWidget *dimension_item=gtk_menu_item_new_with_label("Waterfall view (2D / 3D)");
   const char *const dimensions[]={"2D Waterfall","3D Perspective Waterfall"};
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(dimension_item),
      waterfall_menu(dimensions,G_N_ELEMENTS(dimensions),p->dimension,
                     &p->dimension,p->dimension_setting_key,
                     p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),dimension_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),waterfall_exaggeration_item(&p->exaggeration,p->exaggeration_key,p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),waterfall_gpu_policy_menu());
   /* Keep 3D settings discoverable even in 2D mode. The parent items
    * remain visible but insensitive until perspective rendering is selected. */
   {
      GtkWidget *angle=gtk_menu_item_new_with_label("3D viewing angle");
      const char *const angles[]={"Shallow","Standard","Deep"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(angle),
         waterfall_menu(angles,G_N_ELEMENTS(angles),p->perspective_angle,
                        &p->perspective_angle,p->perspective_angle_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),angle);
      gtk_widget_set_sensitive(angle,p->dimension==1);
      GtkWidget *height=gtk_menu_item_new_with_label("3D peak height");
      const char *const heights[]={"Low","Normal","High"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(height),
         waterfall_menu(heights,G_N_ELEMENTS(heights),p->perspective_height,
                        &p->perspective_height,p->perspective_height_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),height);
      gtk_widget_set_sensitive(height,p->dimension==1);
      GtkWidget *history=gtk_menu_item_new_with_label("3D history depth");
      const char *const depths[]={"Short","Medium","Long"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(history),
         waterfall_menu(depths,G_N_ELEMENTS(depths),p->perspective_depth,
                        &p->perspective_depth,p->perspective_depth_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),history);
      gtk_widget_set_sensitive(history,p->dimension==1);
      GtkWidget *quality=gtk_menu_item_new_with_label("3D complexity");
      const char *const qualities[]={"Potato (fastest)","Low","Balanced","High detail","Auto (adaptive)"};
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(quality),
         waterfall_menu(qualities,G_N_ELEMENTS(qualities),p->perspective_quality,
                        &p->perspective_quality,p->perspective_quality_key,
                        p->drawing,&p->fullscreen_drawing));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),quality);
      gtk_widget_set_sensitive(quality,p->dimension==1);
      if(p->dimension==1 && p->perspective_quality==WATERFALL_3D_AUTO) {
         const char *const levels[]={"Potato","Low","Balanced","High detail"};
         char *label=g_strdup_printf("Auto currently: %s",
            levels[waterfall_3d_quality(p->perspective_quality,&p->auto_quality)]);
         GtkWidget *status=gtk_menu_item_new_with_label(label);
         gtk_widget_set_sensitive(status,FALSE);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),status);
         g_free(label);
      }
   }

   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_origin_menu(&p->origin_2d,p->origin_2d_key,
                            "2D origin",p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_origin_menu(&p->origin_3d,p->origin_3d_key,
                            "3D origin",p->drawing,&p->fullscreen_drawing));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),
      waterfall_history_scale_menu(&p->history_scale,p->history_scale_key,
                                   p->drawing,&p->fullscreen_drawing));
   GtkWidget *zoom_item = gtk_menu_item_new_with_label("Zoom");
   GtkWidget *zoom_menu = gtk_menu_new();
   GSList *group = NULL;
   unsigned min_zoom, max_zoom;

   if (rf_ui_caps(p, &min_zoom, &max_zoom)) {
      for (unsigned z = min_zoom; z <= max_zoom && z - min_zoom < 32; z++) {
         char label[32];
         g_snprintf(label, sizeof(label), p->remote_id[0] ? "Display zoom %u" : "Receiver level %u", z);
         GtkWidget *item = gtk_radio_menu_item_new_with_label(group, label);
         group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
         g_object_set_data(G_OBJECT(item), "rf-panel", p);
         gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), p->remote_id[0] ? z == (unsigned)round(p->preferred_zoom) : z == p->zoom);
         g_signal_connect(item, "activate", G_CALLBACK(rf_zoom_activate), GUINT_TO_POINTER(z));
         gtk_menu_shell_append(GTK_MENU_SHELL(zoom_menu), item);
      }
   } else {
      GtkWidget *item = gtk_menu_item_new_with_label("Receiver zoom unavailable");
      gtk_widget_set_sensitive(item, FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(zoom_menu), item);
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(zoom_item), zoom_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_item);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
   GtkWidget *full=gtk_menu_item_new_with_label(
      p->fullscreen?"Exit Full Screen":"Full Screen");
   gtk_widget_set_tooltip_text(full,"Toggle full-screen RF waterfall (Escape to exit).");
   g_signal_connect(full,"activate",G_CALLBACK(rf_fullscreen_menu_activate),p);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),full);
   gtk_widget_show_all(menu);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);

   return TRUE;
}

static gboolean rf_click(GtkWidget *widget, GdkEventButton *event, gpointer user) {
   rf_strip_t *p = user;
   if (rf_context_menu(event, p)) {
      return TRUE;
   }
   if (event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   if (event->state & GDK_CONTROL_MASK) {
      p->dragging = p->drag_moved = false;
      if (p->click_timer) {
         g_source_remove(p->click_timer);
         p->click_timer = 0;
      }
      if (event->type == GDK_2BUTTON_PRESS) rf_fullscreen_toggle(p);
      return TRUE;
   }
   const rr_waterfall_geometry g = spectrum_geometry(widget, waterfall_origin_flow(p->dimension,p->origin_2d,p->origin_3d));
   const double x = CLAMP(rr_waterfall_frequency_x(&g, event->x, event->y), 0., MAX(0., g.width - 1.));
   if (event->type == GDK_BUTTON_PRESS) {
      p->dragging = p->drag_moved = false;
      if (!rr_waterfall_plot_contains(&g, event->x, event->y)) return TRUE;
      p->dragging = true;
      p->drag_x = x;
      p->drag_pan_hz = p->pan_hz;
      return TRUE;
   }
   if (event->type != GDK_2BUTTON_PRESS) {
      return FALSE;
   }
   p->dragging = false;
   p->drag_moved = false;
   if (p->click_timer) {
      g_source_remove(p->click_timer);
      p->click_timer = 0;
   }

   /* Unmodified double-click zooms the RF display but never tunes CAT. */
   {
      if (!p->rf_enabled || !p->count) {
         return TRUE;
      }
      int width = g.width;
      if (width < 2 || !rr_waterfall_plot_contains(&g, event->x, event->y)) {
         return TRUE;
      }
      const rr_bridge_spectrum_row *row = &p->rows[(p->head + G_N_ELEMENTS(p->rows) - 1) % G_N_ELEMENTS(p->rows)];
      double low, high;
      rf_view_bounds(p, row, &low, &high);
      if (high <= low) {
         return TRUE;
      }
      double hz = low + (high - low) * x / (width - 1);
      int direction = (event->state & GDK_SHIFT_MASK) ? -1 : 1;
      const double before = p->zoom + p->zoom_fraction;
      if (p->remote_id[0]) {
         double next = CLAMP(p->preferred_zoom + direction, 0., 6.);
         double span = ((double)row->high_hz - row->low_hz) / exp2(next);
         double center = ((double)row->low_hz + row->high_hz) / 2.;
         p->preferred_zoom = next;
         p->pan_hz = hz - span * x / (width - 1) - (center - span / 2.);
      } else {
         unsigned min_zoom, max_zoom;
         if (rf_ui_caps(p, &min_zoom, &max_zoom)) {
            int target = CLAMP((int)p->zoom + direction, (int)min_zoom, (int)max_zoom);
            if (direction < 0 && p->zoom_fraction > 0.) {
               p->zoom_fraction = 0.;
               p->pan_hz = 0.;
            } else if (target != (int)p->zoom) {
               if (rf_request(p, p->rf_enabled, (unsigned)target, (uint64_t)(hz + .5))) {
                  p->zoom = (unsigned)target;
                  p->zoom_fraction = 0.;
                  p->pan_hz = 0.;
               }
            } else if (direction > 0) {
               double next = CLAMP(p->zoom_fraction + .4, 0., .99);
               double span = ((double)row->high_hz - row->low_hz) / exp2(next);
               rr_local_bridge_ui_state_t state = {0};
               double center = rf_selected_state(p, &state) ? (double)state.frequency_hz : ((double)row->low_hz + row->high_hz) / 2.;
               p->zoom_fraction = next;
               p->pan_hz = hz - span * x / (width - 1) - (center - span / 2.);
            }
         }
      }
      if (!p->remote_id[0] &&
          fabs(before - (p->zoom + p->zoom_fraction)) > 0.00001)
         p->preferred_zoom = p->zoom + p->zoom_fraction;
      rf_zoom_setting_save(p);
      waterfall_gpu_queue(p->drawing);
      if (p->fullscreen_drawing) {
         waterfall_gpu_queue(p->fullscreen_drawing);
      }
      return TRUE;
   }
}

static void rf_destroy(gpointer data) {
   rf_strip_t *p = data;

   if (p->fullscreen) {
      gtk_widget_destroy(p->fullscreen);
   }

   if (p->click_timer) {
      g_source_remove(p->click_timer);
   }
   if (p->draw_timer) {
      g_source_remove(p->draw_timer);
   }

   if (p->recovery_timer) {
      g_source_remove(p->recovery_timer);
   }

   if (p->token) {
      event_off_token(p->token);
   }

   if (p->caps_token) {
      event_off_token(p->caps_token);
   }

   if (p->vfo_token) {
      event_off_token(p->vfo_token);
   }

   if (p->remote_row_token) {
      event_off_token(p->remote_row_token);
   }

   if (p->remote_catalog_token) {
      event_off_token(p->remote_catalog_token);
   }
   if (p->local_sdr_row_token) {
      event_off_token(p->local_sdr_row_token);
   }
   if (p->local_sdr_catalog_token) {
      event_off_token(p->local_sdr_catalog_token);
   }
   rf_viewers = g_list_remove(rf_viewers, p);
   rf_update_rtl_interest();
   rf_zoom_setting_save(p);
   g_free(p->zoom_setting_key);
   g_free(p->gain_setting_key);
   g_free(p->exaggeration_key);
   g_free(p->palette_setting_key);
   g_free(p->origin_2d_key);
   g_free(p->origin_3d_key);
   g_free(p->history_scale_key);
   g_free(p->dimension_setting_key);
   g_free(p->perspective_angle_key);
   g_free(p->perspective_height_key);
   g_free(p->perspective_depth_key);
   g_free(p->perspective_quality_key);
   g_free(p->member);
   g_free(p);
}

static void rf_corner_zoom(GtkButton *button, gpointer data) {
   rf_strip_t *p = data;
   GdkEventScroll event = {0};
   event.direction = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "rr-zoom-in")) ? GDK_SCROLL_UP : GDK_SCROLL_DOWN;
   rf_scroll(p->drawing, &event, p);
}

static gboolean rf_snapshot_save(rf_strip_t *p) {
   rr_local_bridge_ui_state_t local = {0};
   gboolean has_local = rf_selected_state(p, &local);
   char remote_name[160] = "";
   if (!has_local && p->remote_id[0]) {
      rr_remote_rf_source_t sources[RR_REMOTE_RF_SOURCES_MAX] = {0};
      size_t count = rrclient_media_remote_rf_snapshot(sources, G_N_ELEMENTS(sources));
      for (size_t i = 0; i < count; i++) {
         if (!strcmp(sources[i].id, p->remote_id)) {
            g_strlcpy(remote_name, sources[i].name[0] ? sources[i].name :
                      sources[i].room, sizeof(remote_name));
            break;
         }
      }
   }
   const char *receiver = has_local && local.receiver_name[0] ? local.receiver_name :
                          remote_name[0] ? remote_name :
                          p->remote_id[0] ? p->remote_id :
                          p->member && *p->member ? p->member : "RF-Receiver";
   const char *mode = has_local && local.mode[0] ? local.mode : "Unknown";
   guint64 frequency = has_local ? local.frequency_hz :
                       p->group_ready ? p->group_state.frequency : 0;
   if (!frequency && p->count) {
      const rr_bridge_spectrum_row *row =
         &p->rows[(p->head + G_N_ELEMENTS(p->rows) - 1) % G_N_ELEMENTS(p->rows)];
      frequency = (row->low_hz + row->high_hz) / 2;
   }
   char *saved = NULL;
   gboolean ok = waterfall_snapshot_export(p->drawing, "RF", frequency,
                    mode, receiver, has_local ? (local.receiver_grid[0] ? local.receiver_grid :
                                            local.receiver_location) : NULL, &saved);
   if (!ok) Log(LOG_WARN, "gtk.waterfall", "RF waterfall snapshot unavailable (widget hidden or save failed)");
   g_free(saved);
   return ok;
}
static void rf_snapshot_clicked(GtkButton *button, gpointer data) {
   (void)button;
   rf_snapshot_save(data);
}
GtkWidget *rr_gtk_rf_spectrum_new_for_member(const char *member) {
   rf_strip_t *p = g_new0(rf_strip_t, 1);
   p->owner_required = member && *member;
   p->member = g_strdup(member);
   rf_viewers = g_list_append(rf_viewers, p);
   waterfall_script_enable();
   p->rf_enabled = true;
   /* Restore one preferred RF zoom for this waterfall before subscribing
    * to any receiver; newly constructed viewers begin at 4x, not 1x. */
   rf_zoom_setting_init(p);
   p->gain_setting_key = g_strdup_printf("ui.waterfall.rf.gain.%s",
      p->zoom_setting_key + strlen("ui.waterfall.rf.zoom."));
   p->exaggeration_key=waterfall_view_key(p->gain_setting_key,"rf","exaggeration");
   p->exaggeration=waterfall_exaggeration_load(p->exaggeration_key);
   p->display_gain_db = waterfall_gain_load(p->gain_setting_key, "ui.waterfall.rf.gain-db", -40.0, 40.0);
   p->palette_setting_key = waterfall_palette_key(p->gain_setting_key, "rf");
   waterfall_origin_load(&p->origin_2d_key,&p->origin_2d,p->gain_setting_key,"rf","origin-2d",WF_ORIGIN_TOP);
   waterfall_origin_load(&p->origin_3d_key,&p->origin_3d,p->gain_setting_key,"rf","origin-3d",WF_ORIGIN_BOTTOM);
   waterfall_history_scale_load(&p->history_scale_key,&p->history_scale,p->gain_setting_key,"rf");
   p->palette_index = waterfall_palette_load(p->palette_setting_key, "waterfall.rf.palette", G_N_ELEMENTS(palettes) - 1);
   p->style = waterfall_pref("waterfall.rf.style", 0, G_N_ELEMENTS(rf_styles) - 1);
   p->dimension_setting_key=waterfall_view_key(p->gain_setting_key,"rf","dimension");
   p->perspective_angle_key=waterfall_view_key(p->gain_setting_key,"rf","3d-angle");
   p->perspective_height_key=waterfall_view_key(p->gain_setting_key,"rf","3d-height");
   p->dimension=waterfall_pref(p->dimension_setting_key,0,1);
   p->perspective_angle=waterfall_pref(p->perspective_angle_key,1,2);
   p->perspective_height=waterfall_pref(p->perspective_height_key,1,2);
   p->perspective_depth_key=waterfall_view_key(p->gain_setting_key,"rf","3d-depth");
   p->perspective_depth=waterfall_pref(p->perspective_depth_key,2,2);
   p->perspective_quality_key=waterfall_view_key(p->gain_setting_key,"rf","3d-complexity");
   p->perspective_quality=waterfall_pref(p->perspective_quality_key,WATERFALL_3D_AUTO,WATERFALL_3D_AUTO);
   GtkWidget *overlay = gtk_overlay_new();
   GtkWidget *drawing = waterfall_drawing_new();
   p->drawing = drawing;
   /* A default drawing height is useful, but a 320px hard minimum prevents
    * resizing the RF panel when docked beside the VFO. */
   gtk_widget_set_size_request(drawing, 160, 82);
   gtk_widget_set_vexpand(drawing, TRUE);
   gtk_widget_set_vexpand(overlay, TRUE);
   gtk_widget_add_events(drawing, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_SCROLL_MASK |
                                     GDK_SMOOTH_SCROLL_MASK);
   gtk_widget_set_tooltip_text(
      drawing,
      "RF waterfall: click to tune, drag to pan, double-click to zoom in, Shift+double-click to zoom out, Ctrl+double-click fullscreen; Escape restores");
   gtk_container_add(GTK_CONTAINER(overlay), waterfall_gpu_surface(drawing,p,TRUE));
   p->vfo_select = gtk_combo_box_text_new();
   spectrum_selector_fade(p->vfo_select);
   gtk_widget_set_tooltip_text(p->vfo_select, "Follow the active receiver or pin an RF-capable VFO");
   gtk_widget_set_halign(p->vfo_select, GTK_ALIGN_START);
   gtk_widget_set_valign(p->vfo_select, GTK_ALIGN_START);
   gtk_widget_set_margin_top(p->vfo_select, 30);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->vfo_select);
   p->enabled = gtk_check_button_new();
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->enabled), TRUE);
   gtk_widget_set_tooltip_text(p->enabled, "Show RF waterfall");
   gtk_widget_set_halign(p->enabled, GTK_ALIGN_END);
   gtk_widget_set_valign(p->enabled, GTK_ALIGN_START);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->enabled);
   p->gain = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -40, 40, 1);
   gtk_range_set_value(GTK_RANGE(p->gain), p->display_gain_db);
   gtk_scale_set_draw_value(GTK_SCALE(p->gain), FALSE);
   gtk_widget_set_size_request(p->gain, 105, -1);
   gtk_widget_set_halign(p->gain, GTK_ALIGN_END);
   gtk_widget_set_valign(p->gain, GTK_ALIGN_START);
   /* Position below the enable checkbox, away from RF axis tick labels. */
   gtk_widget_set_margin_top(p->gain, 24);
   gtk_widget_set_tooltip_text(p->gain, "RF waterfall display gain (dB); does not alter receiver gain");
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->gain);
   GtkWidget *rf_zoom_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   GtkWidget *rf_zoom_out = gtk_button_new_with_label("−");
   GtkWidget *rf_zoom_in = gtk_button_new_with_label("+");
   gtk_widget_set_tooltip_text(rf_zoom_out, "Zoom RF waterfall out");
   gtk_widget_set_tooltip_text(rf_zoom_in, "Zoom RF waterfall in");
   g_object_set_data(G_OBJECT(rf_zoom_in), "rr-zoom-in", GINT_TO_POINTER(1));
   gtk_box_pack_start(GTK_BOX(rf_zoom_controls), rf_zoom_out, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(rf_zoom_controls), rf_zoom_in, FALSE, FALSE, 0);
   gtk_widget_set_halign(rf_zoom_controls, GTK_ALIGN_END);
   gtk_widget_set_valign(rf_zoom_controls, GTK_ALIGN_END);
   gtk_widget_set_margin_end(rf_zoom_controls, 4);
   /* Avoid covering the bottom RF legend and scale labels. */
   gtk_widget_set_margin_bottom(rf_zoom_controls, 36);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), rf_zoom_controls);
   GtkWidget *camera = waterfall_camera_button();
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), camera);
   g_signal_connect(camera, "clicked", G_CALLBACK(rf_snapshot_clicked), p);
   g_signal_connect(rf_zoom_out, "clicked", G_CALLBACK(rf_corner_zoom), p);
   g_signal_connect(rf_zoom_in, "clicked", G_CALLBACK(rf_corner_zoom), p);
   g_object_set_data_full(G_OBJECT(overlay), "rr-rf-spectrum", p, rf_destroy);
   g_signal_connect(drawing, "draw", G_CALLBACK(rf_draw), p);
   g_signal_connect(drawing, "scroll-event", G_CALLBACK(rf_scroll), p);
   g_signal_connect(drawing, "button-press-event", G_CALLBACK(rf_click), p);
   g_signal_connect(drawing, "button-release-event", G_CALLBACK(rf_release), p);
   g_signal_connect(drawing, "motion-notify-event", G_CALLBACK(rf_hover), p);
   g_signal_connect(drawing, "leave-notify-event", G_CALLBACK(rf_leave), p);
   g_signal_connect(p->vfo_select, "changed", G_CALLBACK(rf_vfo_changed), p);
   g_signal_connect(p->enabled, "toggled", G_CALLBACK(rf_toggle), p);
   g_signal_connect(p->gain, "value-changed", G_CALLBACK(rf_gain_changed), p);
   p->recovery_timer = g_timeout_add_seconds(2, rf_recover_stream, p);
   p->token = event_on_message_domain_token(RR_BRIDGE_SPECTRUM_EVENT, rf_row_message, p, "gtk");
   p->caps_token = event_on_binary_domain_token("client.local-bridge.capabilities", rf_caps_changed, p, "gtk");
   p->vfo_token = event_on_binary_domain_token("client.local-bridge.vfo", rf_caps_changed, p, "gtk");
   p->remote_row_token = event_on_binary_domain_token(RR_REMOTE_RF_ROW_EVENT, rf_remote_row, p, "gtk");
   p->local_sdr_row_token = event_on_message_domain_token(RRCLIENT_LOCAL_SDR_RF_ROW, rf_local_sdr_row_message, p, "gtk");
   p->local_sdr_catalog_token = event_on_domain_token(RRCLIENT_LOCAL_SDR_RF_CHANGED, rf_remote_catalog, p, "gtk");
   p->remote_catalog_token = event_on_domain_token(RR_REMOTE_RF_SOURCE_CHANGED, rf_remote_catalog, p, "gtk");
   rf_caps_changed(NULL, NULL, 0, NULL, p);

   return overlay;
}

GtkWidget *rr_gtk_rf_spectrum_new(void) {
   return rr_gtk_rf_spectrum_new_for_member(NULL);
}

/* RustyScript method calls are dispatched to the GTK domain, so no
 * VM/core worker dereferences live GTK objects. Select the named panel
 * member when provided, otherwise the first mapped viewer of the type. */
static rr_event_token_t waterfall_script_token;
static void waterfall_script_snapshot(const char *event, const char *payload,
                                      rrconn_t *connection, void *user) {
   (void)event;
   (void)connection;
   (void)user;
   if (!payload || (strncmp(payload, "AF", 2) && strncmp(payload, "RF", 2))) return;
   const char *member = payload[2] == ':' ? payload + 3 : "";
   gboolean af = !strncmp(payload, "AF", 2);
   GList *list = af ? af_viewers : rf_viewers;
   for (GList *it = list; it; it = it->next) {
      if (af) {
         spectrum_panel_t *p = it->data;
         if (member[0] && g_strcmp0(member, p->member)) continue;
         if (!gtk_widget_get_mapped(p->drawing)) continue;
         af_snapshot_save(p);
         return;
      }
      rf_strip_t *p = it->data;
      if (member[0] && g_strcmp0(member, p->member)) continue;
      if (!gtk_widget_get_mapped(p->drawing)) continue;
      rf_snapshot_save(p);
      return;
   }
   Log(LOG_WARN, "gtk.waterfall", "%s snapshot requested but no matching visible waterfall is available", af ? "AF" : "RF");
}
static void waterfall_script_enable(void) {
   if (!waterfall_script_token)
      waterfall_script_token = event_on_domain_token(
         RR_WATERFALL_SNAPSHOT_REQUEST, waterfall_script_snapshot, NULL, "gtk");
}

/* The script snapshot bridge is global rather than attached to a single
 * viewer widget. Release its GTK event subscription before module unload. */
void rr_gtk_spectrum_events_shutdown(void) {
   if (waterfall_script_token) {
      event_off_token(waterfall_script_token);
      waterfall_script_token = NULL;
   }
}
void rr_gtk_spectrum_set_member(GtkWidget *view, const char *member) {
   if (!view) return;
   spectrum_panel_t *af = g_object_get_data(G_OBJECT(view), "rr-spectrum");
   rf_strip_t *rf = g_object_get_data(G_OBJECT(view), "rr-rf-spectrum");
   if (af && g_strcmp0(af->member, member)) {
      /* A docked AF view receives its permanent member identity after
       * construction. Restore this viewer's own gain and frequency view. */
      g_free(af->member);
      af->member = g_strdup(member);
      g_free(af->gain_setting_key);
      g_free(af->exaggeration_key);
      af->gain_setting_key = af_gain_key(af);
      af->exaggeration_key=waterfall_view_key(af->gain_setting_key,"af","exaggeration");
      af->exaggeration=waterfall_exaggeration_load(af->exaggeration_key);
      af_view_settings_load(af);
      g_free(af->dimension_setting_key);
      g_free(af->perspective_angle_key);
      g_free(af->perspective_height_key);
      g_free(af->perspective_depth_key);
      g_free(af->perspective_quality_key);
      af->dimension_setting_key=waterfall_view_key(af->gain_setting_key,"af","dimension");
      af->perspective_angle_key=waterfall_view_key(af->gain_setting_key,"af","3d-angle");
      af->perspective_height_key=waterfall_view_key(af->gain_setting_key,"af","3d-height");
      af->dimension=waterfall_pref(af->dimension_setting_key,0,1);
      af->perspective_angle=waterfall_pref(af->perspective_angle_key,1,2);
      af->perspective_height=waterfall_pref(af->perspective_height_key,1,2);
      af->perspective_depth_key=waterfall_view_key(af->gain_setting_key,"af","3d-depth");
      af->perspective_depth=waterfall_pref(af->perspective_depth_key,2,2);
      af->perspective_quality_key=waterfall_view_key(af->gain_setting_key,"af","3d-complexity");
      af->perspective_quality=waterfall_pref(af->perspective_quality_key,WATERFALL_3D_AUTO,WATERFALL_3D_AUTO);
      g_free(af->palette_setting_key);
      af->palette_setting_key = waterfall_palette_key(af->gain_setting_key, "af");
      waterfall_origin_load(&af->origin_2d_key,&af->origin_2d,af->gain_setting_key,"af","origin-2d",WF_ORIGIN_TOP);
      waterfall_origin_load(&af->origin_3d_key,&af->origin_3d,af->gain_setting_key,"af","origin-3d",WF_ORIGIN_BOTTOM);
      waterfall_history_scale_load(&af->history_scale_key,&af->history_scale,af->gain_setting_key,"af");
      af->palette_index = waterfall_palette_load(af->palette_setting_key, "waterfall.af.palette", AF_STEREO_PALETTE);
      af->display_gain_db = waterfall_gain_load(af->gain_setting_key,
                                                "ui.waterfall.af.gain-db", -40.0, 60.0);
      gtk_range_set_value(GTK_RANGE(af->gain), af->display_gain_db);
      af_view_redraw(af);
   }
   if (rf && g_strcmp0(rf->member, member)) {
      /* A floating panel may be created before its permanent member ID is
       * assigned. Rebind the preference key to the stable member identity
       * instead of continuing to use the transient standalone ordinal. */
      rf_zoom_setting_save(rf);
      g_free(rf->member);
      rf->member = g_strdup(member);
      g_free(rf->zoom_setting_key);
      rf->zoom_setting_key = member && *member ?
         rf_zoom_member_key(member) : rf_zoom_standalone_key(rf);
      rf_zoom_setting_load(rf);
      g_free(rf->gain_setting_key);
      g_free(rf->exaggeration_key);
      rf->gain_setting_key = g_strdup_printf("ui.waterfall.rf.gain.%s",
         rf->zoom_setting_key + strlen("ui.waterfall.rf.zoom."));
      g_free(rf->palette_setting_key);
      rf->exaggeration_key=waterfall_view_key(rf->gain_setting_key,"rf","exaggeration");
      rf->exaggeration=waterfall_exaggeration_load(rf->exaggeration_key);
      rf->palette_setting_key = waterfall_palette_key(rf->gain_setting_key, "rf");
      waterfall_origin_load(&rf->origin_2d_key,&rf->origin_2d,rf->gain_setting_key,"rf","origin-2d",WF_ORIGIN_TOP);
      waterfall_origin_load(&rf->origin_3d_key,&rf->origin_3d,rf->gain_setting_key,"rf","origin-3d",WF_ORIGIN_BOTTOM);
      waterfall_history_scale_load(&rf->history_scale_key,&rf->history_scale,rf->gain_setting_key,"rf");
      rf->palette_index = waterfall_palette_load(rf->palette_setting_key, "waterfall.rf.palette", G_N_ELEMENTS(palettes) - 1);
      g_free(rf->dimension_setting_key);
      g_free(rf->perspective_angle_key);
      g_free(rf->perspective_height_key);
      g_free(rf->perspective_depth_key);
      g_free(rf->perspective_quality_key);
      rf->dimension_setting_key=waterfall_view_key(rf->gain_setting_key,"rf","dimension");
      rf->perspective_angle_key=waterfall_view_key(rf->gain_setting_key,"rf","3d-angle");
      rf->perspective_height_key=waterfall_view_key(rf->gain_setting_key,"rf","3d-height");
      rf->dimension=waterfall_pref(rf->dimension_setting_key,0,1);
      rf->perspective_angle=waterfall_pref(rf->perspective_angle_key,1,2);
      rf->perspective_height=waterfall_pref(rf->perspective_height_key,1,2);
      rf->perspective_depth_key=waterfall_view_key(rf->gain_setting_key,"rf","3d-depth");
      rf->perspective_depth=waterfall_pref(rf->perspective_depth_key,2,2);
      rf->perspective_quality_key=waterfall_view_key(rf->gain_setting_key,"rf","3d-complexity");
      rf->perspective_quality=waterfall_pref(rf->perspective_quality_key,WATERFALL_3D_AUTO,WATERFALL_3D_AUTO);
      rf->display_gain_db = waterfall_gain_load(rf->gain_setting_key,
                                                "ui.waterfall.rf.gain-db", -40.0, 40.0);
      gtk_range_set_value(GTK_RANGE(rf->gain), rf->display_gain_db);
      rf->zoom_initialized = false;
      rf_refresh_selector(rf);
      rf_caps_changed(NULL, NULL, 0, NULL, rf);
      waterfall_gpu_queue(rf->drawing);
      if (rf->fullscreen_drawing) waterfall_gpu_queue(rf->fullscreen_drawing);
   }
}
void rr_gtk_spectrum_refresh_group(GtkWidget *view) {
   if (!view) return;
   rf_strip_t *rf = g_object_get_data(G_OBJECT(view), "rr-rf-spectrum");
   if (rf && (rf->owner_required || rf->grouped || gtk_tuning_rf_bound(rf->member))) rf_refresh_selector(rf);
}

void rr_gtk_spectrum_bind_af_input(GtkWidget *view, const char *block) {
   spectrum_panel_t *p = view ? g_object_get_data(G_OBJECT(view), "rr-spectrum") : NULL;
   if (!p || !block || !*block) return;
   if (!p->member || !*p->member) {
      char *identity = g_strdup_printf("graph-af:%s", block);
      rr_gtk_spectrum_set_member(view, identity);
      g_free(identity);
   }
   p->graph_owned = true;
   p->source_mode = 'G';
   g_strlcpy(p->source_id, block, sizeof(p->source_id));
   p->head = p->count = 0;
   p->af_pending = false;
   p->source_refreshing = true;
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p->source));
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(p->source), block, "Graph audio input");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(p->source), block);
   gtk_widget_set_sensitive(p->source, FALSE);
   gtk_widget_set_tooltip_text(p->source, "Connect PCM L/R in Routing. Auto follows the actual input sample rate (16/44.1/48 kHz); fixed mode accepts only matching PCM.");
   p->source_refreshing = false;
}
void rr_gtk_spectrum_require_rf_owner(GtkWidget *view) {
   rf_strip_t *p = view ? g_object_get_data(G_OBJECT(view), "rr-rf-spectrum") : NULL;
   if (!p) return;
   p->owner_required = true;
   rf_refresh_selector(p);
}


/* Debug actions inspect existing surfaces without clearing any FFT history.
 * Return a human-readable report for dialogs even if INFO logs are filtered. */
#ifdef RR_WATERFALL_GPU_GL
static void waterfall_gl_stats_surface(GString *report,const char *kind,GtkWidget *drawing) {
   if(!drawing)return;
   GtkWidget *area=g_object_get_data(G_OBJECT(drawing),"rr-wf-gl-area");
   if(!area) {
      g_string_append_printf(report,"%s: no GL area (software override or absent surface)\n",kind);
      return;
   }
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   const GError *error=gtk_gl_area_get_error(GTK_GL_AREA(area));
   g_string_append_printf(report,
       "%s: realized=%s mapped=%s ready=%s failed=%s\n"
       "  renderer=%s context attempts=%" G_GUINT64_FORMAT
       " shader attempts=%" G_GUINT64_FORMAT " GPU frames=%" G_GUINT64_FORMAT "\n"
       "  offscreen ancestor=%s context error=%s\n",
       kind,gtk_widget_get_realized(area)?"yes":"no",
       gtk_widget_get_mapped(area)?"yes":"no",
       state&&state->ready&&!error?"yes":"no",(error||(state&&state->failed))?"yes":"no",
       state&&state->renderer[0]?state->renderer:"not probed",
       state?state->context_attempts:0,state?state->init_attempts:0,state?state->frames:0,
       waterfall_gl_offscreen(area)?"yes":"no",error?error->message:"none");
}
static void waterfall_gl_retry_surface(GtkWidget *drawing) {
   if(!drawing)return;
   GtkWidget *area=g_object_get_data(G_OBJECT(drawing),"rr-wf-gl-area");
   if(!area)return;
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   if(!state)return;
   const gboolean realized=gtk_widget_get_realized(area);
   const gboolean mapped=gtk_widget_get_mapped(area);
   if (mapped) gtk_widget_unmap(area);
   if (realized) gtk_widget_unrealize(area); /* release via unrealize signal */
   gtk_gl_area_set_error(GTK_GL_AREA(area),NULL);
   state->failed=FALSE;
   state->ready=FALSE;
   state->renderer[0]=0;
   g_object_set_data(G_OBJECT(area),"rr-wf-error-logged",NULL);
   if (realized) gtk_widget_realize(area);
   if (mapped && !gtk_widget_get_mapped(area)) gtk_widget_map(area);
   waterfall_gpu_queue(drawing);
}
#endif
/* Report the active AF/RF viewer state without GL calls or log noise. */
unsigned rr_gtk_waterfall_gl_status(void) {
#ifdef RR_WATERFALL_GPU_GL
   if (!g_strcmp0(g_getenv("RR_WATERFALL_SOFTWARE"), "1"))
      return 3;
   gboolean have_surface = FALSE;
   gboolean failed = FALSE;
   for (guint kind = 0; kind < 2; kind++) {
      GList *viewers = kind ? rf_viewers : af_viewers;
      for (GList *it = viewers; it; it = it->next) {
         GtkWidget *drawing = kind ?
            ((rf_strip_t *)it->data)->drawing :
            ((spectrum_panel_t *)it->data)->drawing;
         GtkWidget *area = drawing ?
            g_object_get_data(G_OBJECT(drawing), "rr-wf-gl-area") : NULL;
         if (!GTK_IS_GL_AREA(area))
            continue;
         have_surface = TRUE;
         rr_wf_gl_state_t *state =
            g_object_get_data(G_OBJECT(area), "rr-wf-gl-state");
         if (state && state->ready && state->frames)
            return 2;
         if ((state && state->failed) || gtk_gl_area_get_error(GTK_GL_AREA(area)))
            failed = TRUE;
      }
   }
   return failed ? 3 : have_surface ? 1 : 1;
#else
   return 0;
#endif
}
char *rr_gtk_waterfall_gl_stats(void) {
   GString *report=g_string_new(NULL);
#ifdef RR_WATERFALL_GPU_GL
   const char *override=g_getenv("RR_WATERFALL_SOFTWARE");
   g_string_append_printf(report,
       "OpenGL compiled=yes libepoxy=yes\nRR_WATERFALL_SOFTWARE=%s\nGPU-only-3D=%s\n",
       override?override:"unset",waterfall_3d_requires_gpu()?"yes":"no");
   GdkDisplay *display=gdk_display_get_default();
   g_string_append_printf(report,"GTK=%u.%u.%u GDK backend=%s\nGDK_BACKEND=%s GDK_GL=%s\n",
       gtk_get_major_version(),gtk_get_minor_version(),gtk_get_micro_version(),
       display?G_OBJECT_TYPE_NAME(display):"none",
       g_getenv("GDK_BACKEND")?g_getenv("GDK_BACKEND"):"unset",
       g_getenv("GDK_GL")?g_getenv("GDK_GL"):"unset");
   guint af=0,rf=0;
   for(GList *it=af_viewers;it;it=it->next) {
      spectrum_panel_t *p=it->data;
      waterfall_gl_stats_surface(report,"AF",p->drawing);
      waterfall_gl_stats_surface(report,"AF fullscreen",p->fullscreen_drawing);
      af++;
   }
   for(GList *it=rf_viewers;it;it=it->next) {
      rf_strip_t *p=it->data;
      waterfall_gl_stats_surface(report,"RF",p->drawing);
      waterfall_gl_stats_surface(report,"RF fullscreen",p->fullscreen_drawing);
      rf++;
   }
   g_string_append_printf(report,"Viewers: AF=%u RF=%u\n",af,rf);
#else
   g_string_append(report,
       "OpenGL compiled=no (check USE_OPENGL and pkg-config epoxy at build time)\n");
#endif
   Log(LOG_INFO,"gtk.waterfall.debug","OpenGL stats:\n%s",report->str);
   return g_string_free(report,FALSE);
}
void rr_gtk_waterfall_gl_reinitialize(void) {
#ifdef RR_WATERFALL_GPU_GL
   if(!g_strcmp0(g_getenv("RR_WATERFALL_SOFTWARE"),"1")) {
      Log(LOG_WARN,"gtk.waterfall.debug",
          "OpenGL retry unavailable: RR_WATERFALL_SOFTWARE=1 (unset and restart)");
      return;
   }
   for(GList *it=af_viewers;it;it=it->next) {
      spectrum_panel_t *p=it->data;
      waterfall_gl_retry_surface(p->drawing);
      waterfall_gl_retry_surface(p->fullscreen_drawing);
   }
   for(GList *it=rf_viewers;it;it=it->next) {
      rf_strip_t *p=it->data;
      waterfall_gl_retry_surface(p->drawing);
      waterfall_gl_retry_surface(p->fullscreen_drawing);
   }
   Log(LOG_INFO,"gtk.waterfall.debug",
       "OpenGL reinitialization requested for existing waterfall viewers; buffered history retained");
   char *report=rr_gtk_waterfall_gl_stats();
   g_free(report);
#else
   Log(LOG_WARN,"gtk.waterfall.debug",
       "OpenGL reinitialization unavailable: support was not compiled");
#endif
}
