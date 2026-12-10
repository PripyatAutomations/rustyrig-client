/* SPDX-License-Identifier: GPL-2.0-only
 * Optional, low-overhead client/child CPU and resident-memory meter.
 * Uses Linux /proc; never instruments malloc or runs on an audio thread.
 * Compile with -DRR_DISABLE_RESOURCE_METER to omit the feature entirely. */
#ifndef RRCLIENT_GTK_RESOURCE_METER_H
#define RRCLIENT_GTK_RESOURCE_METER_H
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
#include <gtk/gtk.h>
#include <dirent.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <rrclient/gtk/gtk.floating-panel.h>

#define RR_RESOURCE_HISTORY 120
typedef struct {
   gint64 timestamp_us;
   double cpu_self, cpu_children;
   double rss_self_mib, rss_children_mib;
} RRResourcePoint;
typedef struct {
   pid_t pid, ppid;
   guint64 ticks, rss_pages;
   gboolean descendant;
} RRResourceProcess;
typedef struct {
   RRFloatPanel *panel;
   GtkWidget *canvas, *label, *capture;
   guint timer, used, next;
   RRResourcePoint points[RR_RESOURCE_HISTORY];
   guint64 previous_self_ticks, previous_child_ticks;
   gint64 previous_at;
} RRResourceMeter;
static RRResourceMeter rr_resource_meter;

/* /proc/PID/stat contains a parenthesized command which may have spaces or
 * parentheses. Parse only after the final ')' and consume numbered fields. */
static gboolean rr_resource_read_stat(pid_t pid, RRResourceProcess *out) {
   char path[64], line[4096];
   g_snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
   FILE *file = fopen(path, "r");
   if (!file) return FALSE;
   gboolean ok = fgets(line, sizeof(line), file) != NULL;
   fclose(file);
   if (!ok) return FALSE;
   char *end = strrchr(line, ')');
   if (!end || end[1] != ' ') return FALSE;
   memset(out, 0, sizeof(*out));
   out->pid = pid;
   unsigned field = 3;
   guint64 utime = 0, stime = 0;
   char *save = NULL;
   for (char *tok = strtok_r(end + 2, " ", &save); tok; tok = strtok_r(NULL, " ", &save), field++) {
      if (field == 4) out->ppid = (pid_t)g_ascii_strtoll(tok, NULL, 10);
      if (field == 14) utime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 15) stime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 24) {
         gint64 rss = g_ascii_strtoll(tok, NULL, 10);
         out->rss_pages = rss > 0 ? (guint64)rss : 0;
         out->ticks = utime + stime;
         return TRUE;
      }
   }
   return FALSE;
}
static gboolean rr_resource_family(guint64 *self_ticks, guint64 *child_ticks,
                                   guint64 *self_pages, guint64 *child_pages) {
   RRResourceProcess self;
   if (!rr_resource_read_stat(getpid(), &self)) return FALSE;
   *self_ticks = self.ticks;
   *self_pages = self.rss_pages;
   *child_ticks = *child_pages = 0;

   DIR *dir = opendir("/proc");
   if (!dir) return TRUE; /* Keep the client sample even if /proc is restricted. */
   GArray *rows = g_array_new(FALSE, FALSE, sizeof(RRResourceProcess));
   struct dirent *entry;
   while ((entry = readdir(dir))) {
      if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
      char *end = NULL;
      long number = strtol(entry->d_name, &end, 10);
      if (!end || *end || number <= 0 || number == (long)self.pid) continue;
      RRResourceProcess row;
      if (rr_resource_read_stat((pid_t)number, &row)) g_array_append_val(rows, row);
   }
   closedir(dir);
   /* Resolve nested descendants, not merely children with PPID==getpid().
    * The fixed-point walk terminates after at most descendant-depth passes. */
   gboolean changed;
   do {
      changed = FALSE;
      for (guint i = 0; i < rows->len; ++i) {
         RRResourceProcess *p = &g_array_index(rows, RRResourceProcess, i);
         if (p->descendant) continue;
         gboolean parent_found = p->ppid == self.pid;
         for (guint j = 0; !parent_found && j < rows->len; ++j) {
            const RRResourceProcess *other = &g_array_index(rows, RRResourceProcess, j);
            if (other->pid == p->ppid && other->descendant) parent_found = TRUE;
         }
         if (parent_found) {
            p->descendant = TRUE;
            changed = TRUE;
         }
      }
   } while (changed);
   for (guint i = 0; i < rows->len; ++i) {
      const RRResourceProcess *p = &g_array_index(rows, RRResourceProcess, i);
      if (!p->descendant) continue;
      *child_ticks += p->ticks;
      *child_pages += p->rss_pages;
   }
   g_array_free(rows, TRUE);
   return TRUE;
}
static gboolean rr_resource_meter_sample(gpointer unused) {
   (void)unused;
   RRResourceMeter *m = &rr_resource_meter;
   if (!m->panel || !gtk_widget_get_mapped(rr_floating_panel_widget(m->panel)) ||
       !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(m->capture))) {
      /* Reset the delta baseline: reopening must not manufacture a CPU spike. */
      m->previous_at = 0;
      return G_SOURCE_CONTINUE;
   }
   guint64 self_ticks = 0, child_ticks = 0, self_pages = 0, child_pages = 0;
   if (!rr_resource_family(&self_ticks, &child_ticks, &self_pages, &child_pages))
      return G_SOURCE_CONTINUE;
   gint64 now = g_get_monotonic_time();
   long hz = sysconf(_SC_CLK_TCK);
   long page = sysconf(_SC_PAGESIZE);
   if (hz <= 0 || page <= 0) return G_SOURCE_CONTINUE;
   RRResourcePoint point = {.timestamp_us = now};
   point.rss_self_mib = self_pages * (double)page / 1048576.;
   point.rss_children_mib = child_pages * (double)page / 1048576.;
   if (m->previous_at && now > m->previous_at) {
      const double seconds = (now - m->previous_at) / 1000000.;
      if (self_ticks >= m->previous_self_ticks)
         point.cpu_self = 100. * (self_ticks - m->previous_self_ticks) / ((double)hz * seconds);
      if (child_ticks >= m->previous_child_ticks)
         point.cpu_children = 100. * (child_ticks - m->previous_child_ticks) / ((double)hz * seconds);
   }
   m->previous_self_ticks = self_ticks;
   m->previous_child_ticks = child_ticks;
   m->previous_at = now;
   m->points[m->next] = point;
   m->next = (m->next + 1) % RR_RESOURCE_HISTORY;
   if (m->used < RR_RESOURCE_HISTORY) m->used++;
   char label[160];
   g_snprintf(label, sizeof(label), "CPU %.0f%% + %.0f%% child   RAM %.0f + %.0f MiB",
              point.cpu_self, point.cpu_children, point.rss_self_mib, point.rss_children_mib);
   gtk_label_set_text(GTK_LABEL(m->label), label);
   gtk_widget_queue_draw(m->canvas);
   return G_SOURCE_CONTINUE;
}
static gboolean rr_resource_meter_draw(GtkWidget *widget, cairo_t *cr, gpointer unused) {
   (void)unused;
   RRResourceMeter *m = &rr_resource_meter;
   double width = gtk_widget_get_allocated_width(widget);
   double height = gtk_widget_get_allocated_height(widget);
   if (width < 24 || height < 60) return FALSE;
   const double left = 7., span = width - 14.;
   const double chart_h = MAX(24., (height - 45.) / 2.);
   const double cpu_top = 17., ram_top = cpu_top + chart_h + 25.;
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr, 10.);
   cairo_set_source_rgb(cr, .80, .85, .91);
   cairo_move_to(cr, left, 11);
   cairo_show_text(cr, "CPU  (100% = one core)");
   cairo_move_to(cr, left, ram_top - 5);
   cairo_show_text(cr, "Resident RAM  (MiB)");
   double max_cpu = 100., max_ram = 1.;
   for (guint i = 0; i < m->used; ++i) {
      const RRResourcePoint *p = &m->points[i];
      max_cpu = MAX(max_cpu, p->cpu_self + p->cpu_children);
      max_ram = MAX(max_ram, p->rss_self_mib + p->rss_children_mib);
   }
   cairo_set_source_rgba(cr, .45, .48, .54, .18);
   cairo_rectangle(cr, left, cpu_top, span, chart_h);
   cairo_rectangle(cr, left, ram_top, span, chart_h);
   cairo_fill(cr);
   const double bw = span / RR_RESOURCE_HISTORY;
   for (guint i = 0; i < m->used; ++i) {
      guint pos = (m->next + RR_RESOURCE_HISTORY - m->used + i) % RR_RESOURCE_HISTORY;
      const RRResourcePoint *p = &m->points[pos];
      const double x = left + span - (m->used - i) * bw;
      const double cpu_self_h = MIN(chart_h, chart_h * p->cpu_self / max_cpu);
      const double cpu_child_h = MIN(chart_h - cpu_self_h, chart_h * p->cpu_children / max_cpu);
      const double ram_self_h = MIN(chart_h, chart_h * p->rss_self_mib / max_ram);
      const double ram_child_h = MIN(chart_h - ram_self_h, chart_h * p->rss_children_mib / max_ram);
      cairo_set_source_rgb(cr, .27, .77, .94); /* client CPU */
      cairo_rectangle(cr, x, cpu_top + chart_h - cpu_self_h, MAX(1., bw), cpu_self_h);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, .97, .65, .28); /* child CPU */
      cairo_rectangle(cr, x, cpu_top + chart_h - cpu_self_h - cpu_child_h, MAX(1., bw), cpu_child_h);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, .42, .81, .46); /* client RAM */
      cairo_rectangle(cr, x, ram_top + chart_h - ram_self_h, MAX(1., bw), ram_self_h);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, .78, .53, .94); /* child RAM */
      cairo_rectangle(cr, x, ram_top + chart_h - ram_self_h - ram_child_h, MAX(1., bw), ram_child_h);
      cairo_fill(cr);
   }
   return FALSE;
}
static void rr_resource_meter_capture_changed(GtkToggleButton *button, gpointer unused) {
   (void)button; (void)unused;
   rr_resource_meter.previous_at = 0;
}
static void rr_resource_meter_init(GtkOverlay *overlay, GtkNotebook *tabs) {
   RRResourceMeter *m = &rr_resource_meter;
   if (m->panel) return;
   m->panel = rr_floating_panel_new(overlay, tabs, "process-meter", "CPU / RAM");
   if (!m->panel) return;
   GtkWidget *body = rr_floating_panel_body(m->panel);
   GtkWidget *legend = gtk_label_new("CPU: blue client / amber children    RAM: green client / purple children");
   gtk_label_set_line_wrap(GTK_LABEL(legend), TRUE);
   gtk_label_set_xalign(GTK_LABEL(legend), 0.);
   gtk_box_pack_start(GTK_BOX(body), legend, FALSE, FALSE, 0);
   m->canvas = gtk_drawing_area_new();
   gtk_widget_set_size_request(m->canvas, 320, 172);
   gtk_box_pack_start(GTK_BOX(body), m->canvas, TRUE, TRUE, 0);
   g_signal_connect(m->canvas, "draw", G_CALLBACK(rr_resource_meter_draw), NULL);
   m->label = gtk_label_new("CPU / RAM: awaiting sample");
   gtk_widget_set_tooltip_text(m->label,
      "Resident memory (RSS), not live allocation count. RustyScript memory is "
      "included within the client; child RSS can double-count shared pages.");
   gtk_label_set_xalign(GTK_LABEL(m->label), 0.);
   gtk_box_pack_start(GTK_BOX(body), m->label, FALSE, FALSE, 0);
   m->capture = gtk_check_button_new_with_label("Collect while visible (1 Hz)");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(m->capture), TRUE);
   gtk_box_pack_start(GTK_BOX(body), m->capture, FALSE, FALSE, 0);
   g_signal_connect(m->capture, "toggled", G_CALLBACK(rr_resource_meter_capture_changed), NULL);
   rr_floating_panel_set_default_dimensions(m->panel, 370, 270);
   rr_floating_panel_set_initial_bottom_right(m->panel, 32, 46);
   gtk_widget_show_all(body);
   gtk_widget_set_no_show_all(rr_floating_panel_widget(m->panel), TRUE);
   /* The timer is cheap when hidden: no procfs reads or history writes. */
   m->timer = g_timeout_add_seconds(1, rr_resource_meter_sample, NULL);
}
static void rr_resource_meter_show(void) {
   if (rr_resource_meter.panel) {
      rr_floating_panel_present(rr_resource_meter.panel);
      rr_resource_meter_sample(NULL);
   }
}
static void rr_resource_meter_stop(void) {
   RRResourceMeter *m = &rr_resource_meter;
   if (m->timer) g_source_remove(m->timer);
   m->timer = 0;
   m->panel = NULL;
   m->canvas = m->label = m->capture = NULL;
   m->previous_at = 0;
   m->used = m->next = 0;
}
#endif /* Linux and feature enabled */
#endif /* header */
