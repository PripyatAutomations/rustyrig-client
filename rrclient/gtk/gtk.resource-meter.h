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
#include <rrclient/memory.trend.h>
#include <rrclient/database.h>
#include <rrclient/process.roles.h>
#include <rrclient/resource.meter.layout.h>
/* Some standalone GUI fixtures do not link the client core. */
extern rr_client_process_role_t rrclient_process_role_lookup(pid_t, uint64_t)
   __attribute__((weak));

/* Compact graph retains 2 min; expanded graph can show 10 min. */
#define RR_RESOURCE_HISTORY 600
#define RR_RESOURCE_COMPACT_HISTORY 120
typedef enum {
   RR_METER_UI, RR_METER_AUDIO, RR_METER_NETWORK, RR_METER_SCRIPT,
   RR_METER_CLIENT, RR_METER_BRIDGE, RR_METER_SDR,
   RR_METER_FWDSP, RR_METER_MODEM, RR_METER_OTHER, RR_METER_TYPES
} RRResourceType;
static const char *const rr_meter_names[RR_METER_TYPES] = {
   "UI", "Audio", "Net", "Script",
   "Client / RSS", "rrbridge", "rrsdr", "fwdsp/LV2", "Modems", "Other"
};
/* Process identity never changes between themes. On a light background
 * use darker, saturated colors; on dark backgrounds use brighter accents. */
static const double rr_meter_colors_dark[RR_METER_TYPES][3] = {
   {.18,.79,.94}, /* UI: cyan */        {.48,.88,.28}, /* Audio: lime */
   {1.,.62,.18},  /* Network: amber */  {.70,.48,1.},  /* Script: violet */
   {.72,.75,.79}, /* Client other */    {.23,.56,1.},  /* rrbridge: blue */
   {1.,.82,.24},  /* SDR: yellow */     {1.,.44,.71},  /* fwdsp: pink */
   {1.,.30,.36},  /* Modems: red */     {.33,.75,.66}  /* Other: teal */
};
static const double rr_meter_colors_light[RR_METER_TYPES][3] = {
   {.00,.43,.62}, {.23,.55,.02}, {.66,.34,.00}, {.42,.18,.66},
   {.36,.40,.44}, {.02,.26,.72}, {.66,.48,.00}, {.67,.16,.42},
   {.68,.08,.15}, {.02,.43,.36}
};
/* gtk-theme-name and prefer-dark-theme are only hints; user GTK CSS may
 * override both. Resolve contrast from the effective text color instead. */
static gboolean rr_meter_light_theme(GtkWidget *widget) {
   GdkRGBA foreground = {0};
   gtk_style_context_get_color(gtk_widget_get_style_context(widget),
                               GTK_STATE_FLAG_NORMAL, &foreground);
   return .2126 * foreground.red + .7152 * foreground.green +
          .0722 * foreground.blue < .53;
}
static void rr_meter_color(GtkWidget *widget, unsigned type, GdkRGBA *color) {
   const double (*palette)[3] = rr_meter_light_theme(widget) ?
       rr_meter_colors_light : rr_meter_colors_dark;
   *color = (GdkRGBA) {palette[type][0], palette[type][1], palette[type][2], 1.};
}
static gboolean rr_meter_legend_swatch(GtkWidget *widget, cairo_t *cr, gpointer data) {
   unsigned type = GPOINTER_TO_UINT(data) - 1;
   if (type >= RR_METER_TYPES) return FALSE;
   GdkRGBA color;
   rr_meter_color(widget, type, &color);
   gdk_cairo_set_source_rgba(cr, &color);
   cairo_rectangle(cr, 1., 2., 10., 10.);
   cairo_fill(cr);
   return FALSE;
}
static void rr_meter_style_updated(GtkWidget *widget, gpointer data) {
   (void)widget;
   if (GTK_IS_WIDGET(data)) gtk_widget_queue_draw(GTK_WIDGET(data));
}
typedef struct {
   gint64 timestamp_us;
   double cpu[RR_METER_TYPES];
   double rss_mib[RR_METER_TYPES];
   guint thread_count[RR_METER_TYPES];
} RRResourcePoint;
typedef struct {
   pid_t pid, ppid;
   guint64 ticks, rss_pages, start_ticks;
   char name[64];
   gboolean descendant;
} RRResourceProcess;
typedef struct {
   RRFloatPanel *panel;
   GtkWidget *canvas, *label, *trend_label, *capture, *scale_mode, *menu, *legend;
   GtkWidget *history_window, *history_canvas, *history_totals;
   GtkWidget *legend_buttons[2][RR_METER_TYPES];
   gboolean series_visible[RR_METER_TYPES];
   gboolean legend_ready, visibility_initialized;
   unsigned history_zoom; /* 0: both, 1: CPU, 2: RAM */
   GtkWidget *legend_labels[RR_METER_TYPES];
   guint legend_density, legend_columns;
   guint timer, used, next;
   RRResourcePoint points[RR_RESOURCE_HISTORY];
   /* Previous per-PID totals, not aggregated class totals. A new helper
    * must not inject its lifetime CPU ticks as an instantaneous spike. */
   GHashTable *previous_processes;
   gint64 previous_at;
   gint64 last_trend_at;
   rr_memory_trend_t memory_trend;
} RRResourceMeter;
static RRResourceMeter rr_resource_meter;
/* Registration does not allocate widgets or start sampling. The operator
 * explicitly opens the diagnostic meter before any collector is created. */
static GtkOverlay *rr_resource_meter_overlay;
static GtkNotebook *rr_resource_meter_tabs;
/* A hidden category is excluded from chart stacking/scaling, but remains
 * sampled and included in the all-process totals. */
static gboolean rr_meter_series_enabled(const RRResourceMeter *m, unsigned type) {
   return type < RR_METER_TYPES && (!m->legend_ready || m->series_visible[type]);
}
static void rr_meter_legend_toggled(GtkToggleButton *button, gpointer user_data) {
   RRResourceMeter *m = &rr_resource_meter;
   unsigned type = GPOINTER_TO_UINT(user_data) - 1;
   if (type >= RR_METER_TYPES) return;
   gboolean active = gtk_toggle_button_get_active(button);
   m->series_visible[type] = active;
   /* The swatch and name are the toggle; dim disabled series instead of
    * drawing a redundant checkbox indicator. */
   for (unsigned view = 0; view < 2; view++) {
      GtkWidget *other = m->legend_buttons[view][type];
      if (other && other != GTK_WIDGET(button) &&
          gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(other)) != active)
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(other), active);
   }
   for (unsigned view = 0; view < 2; view++) {
      GtkWidget *item = m->legend_buttons[view][type];
      if (GTK_IS_WIDGET(item))
         gtk_widget_set_opacity(item, active ? 1. : .45);
   }
   if (m->canvas) gtk_widget_queue_draw(m->canvas);
   if (m->history_canvas) gtk_widget_queue_draw(m->history_canvas);
}
static GtkWidget *rr_meter_legend_button(unsigned type, unsigned view) {
   RRResourceMeter *m = &rr_resource_meter;
   GtkWidget *button = gtk_toggle_button_new();
   /* Entire swatch + name is clickable. GtkToggleButton has no checkbox;
    * its pressed state is conveyed by the series opacity and chart. */
   GtkStyleContext *style = gtk_widget_get_style_context(button);
   gtk_style_context_add_class(style, "rr-meter-legend-toggle");
   GtkCssProvider *css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(css,
      ".rr-meter-legend-toggle { min-width: 0; min-height: 0;"
      " padding: 1px 2px; margin: 0; border: 0; box-shadow: none;"
      " background: transparent; background-image: none; }"
      ".rr-meter-legend-toggle:checked { background: transparent;"
      " background-image: none; box-shadow: none; }", -1, NULL);
   gtk_style_context_add_provider(style, GTK_STYLE_PROVIDER(css),
                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(css);
   gtk_widget_set_halign(button, GTK_ALIGN_START);
   gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
   gtk_widget_set_hexpand(button, FALSE);
   GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   GtkWidget *swatch = gtk_drawing_area_new();
   gtk_widget_set_size_request(swatch, 12, 14);
   g_signal_connect(swatch, "draw", G_CALLBACK(rr_meter_legend_swatch), GUINT_TO_POINTER(type + 1));
   GtkWidget *label = gtk_label_new(rr_meter_names[type]);
   if (!view) {
      m->legend_labels[type] = label;
      /* Compact view always retains a name beside its color swatch. */
   }
   gtk_box_pack_start(GTK_BOX(row), swatch, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(button), row);
   gchar *tip = g_strdup_printf("%s: toggle this category in both graphs (totals remain unchanged)",
                                  rr_meter_names[type]);
   gtk_widget_set_tooltip_text(button, tip);
   g_free(tip);
   const gboolean enabled = rr_meter_series_enabled(m, type);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), enabled);
   gtk_widget_set_opacity(button, enabled ? 1. : .45);
   m->legend_buttons[view][type] = button;
   g_signal_connect(button, "toggled", G_CALLBACK(rr_meter_legend_toggled), GUINT_TO_POINTER(type + 1));
   return button;
}
static void rr_meter_update_history_totals(RRResourceMeter *m) {
   if (!GTK_IS_LABEL(m->history_totals)) return;
   if (!m->used) {
      gtk_label_set_text(GTK_LABEL(m->history_totals), "CPU / RAM totals: awaiting sample");
      return;
   }
   const RRResourcePoint *last = &m->points[(m->next + RR_RESOURCE_HISTORY - 1) % RR_RESOURCE_HISTORY];
   const guint first_index = (m->next + RR_RESOURCE_HISTORY - m->used) % RR_RESOURCE_HISTORY;
   const RRResourcePoint *first = &m->points[first_index];
   double cpu = 0., rss = 0., baseline = 0.;
   for (unsigned i = 0; i < RR_METER_TYPES; i++) {
      cpu += last->cpu[i];
      rss += last->rss_mib[i];
      baseline += first->rss_mib[i];
   }
   char summary[192];
   g_snprintf(summary, sizeof(summary),
              "Total CPU: %.1f%%   Total RSS: %.1f MiB   RSS change (history): %+.1f MiB",
              cpu, rss, rss - baseline);
   gtk_label_set_text(GTK_LABEL(m->history_totals), summary);
}

typedef struct {
   guint64 ticks, start_ticks;
} RRResourcePrevCPU;
static void rr_resource_cpu_accumulate(RRResourceMeter *m,
                                       GHashTable *current, RRResourceProcess *p,
                                       RRResourceType type, guint64 delta_ticks[RR_METER_TYPES]) {
   RRResourcePrevCPU *prev = m->previous_processes ?
      g_hash_table_lookup(m->previous_processes, GINT_TO_POINTER(p->pid)) : NULL;
   if (m->previous_at && prev && prev->start_ticks == p->start_ticks &&
       p->ticks >= prev->ticks)
      delta_ticks[type] += p->ticks - prev->ticks;
   RRResourcePrevCPU *snapshot = g_new(RRResourcePrevCPU, 1);
   *snapshot = (RRResourcePrevCPU){p->ticks, p->start_ticks};
   g_hash_table_replace(current, GINT_TO_POINTER(p->pid), snapshot);
}

/* Readable RSS steps: 256 MiB, 512 MiB, 1 GiB, 2 GiB, etc. */
static double rr_meter_ram_ceiling(double usage_mib) {
   double ceiling = 256.;
   while (ceiling < usage_mib * 1.1 && ceiling < 1024. * 1024. * 1024.)
      ceiling *= 2.;
   return ceiling;
}
static double rr_meter_cpu_ceiling(double usage_percent) {
   double ceiling = 100.;
   while (ceiling < usage_percent * 1.05 && ceiling < 102400.)
      ceiling += 100.;
   return ceiling;
}
static double rr_meter_host_ram_mib(void) {
   long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
   return pages > 0 && size > 0 ? (double)pages * size / 1048576. : 0.;
}
static double rr_meter_host_cpu_percent(void) {
   long count = sysconf(_SC_NPROCESSORS_ONLN);
   return count > 0 ? 100. * count : 100.;
}
static gboolean rr_meter_system_scale(const RRResourceMeter *meter) {
   return meter->scale_mode &&
       gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(meter->scale_mode));
}
static void rr_meter_scale_changed(GtkCheckMenuItem *selector, gpointer unused) {
   (void)unused;
   rrclient_database_setting_set("ui.resource-meter.scale",
      gtk_check_menu_item_get_active(selector) ? "system" : "auto");
   if (rr_resource_meter.canvas)
      gtk_widget_queue_draw(rr_resource_meter.canvas);
}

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
   const char *start = strchr(line, '(');
   if (start && end > start + 1) {
      size_t length = MIN((size_t)(end - start - 1), sizeof(out->name) - 1);
      memcpy(out->name, start + 1, length);
      out->name[length] = 0;
   }
   unsigned field = 3;
   guint64 utime = 0, stime = 0;
   char *save = NULL;
   for (char *tok = strtok_r(end + 2, " ", &save); tok; tok = strtok_r(NULL, " ", &save), field++) {
      if (field == 4) out->ppid = (pid_t)g_ascii_strtoll(tok, NULL, 10);
      if (field == 14) utime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 15) stime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 22) out->start_ticks = g_ascii_strtoull(tok, NULL, 10);
      if (field == 24) {
         gint64 rss = g_ascii_strtoll(tok, NULL, 10);
         out->rss_pages = rss > 0 ? (guint64)rss : 0;
         out->ticks = utime + stime;
         return TRUE;
      }
   }
   return FALSE;
}
/* Per-thread CPU is real /proc/<pid>/task/<tid>/stat accounting.
 * Names are advisory labels; unknown threads remain in Client other, rather
 * than misclassifying all GLib worker threads as GTK or network threads. */
static gboolean rr_resource_read_task_stat(pid_t pid, pid_t tid, RRResourceProcess *out) {
   char path[128], line[4096];
   g_snprintf(path, sizeof(path), "/proc/%ld/task/%ld/stat", (long)pid, (long)tid);
   FILE *file = fopen(path, "r");
   if (!file) return FALSE;
   gboolean ok = fgets(line, sizeof(line), file) != NULL;
   fclose(file);
   if (!ok) return FALSE;
   char *end = strrchr(line, ')');
   if (!end || end[1] != ' ') return FALSE;
   memset(out, 0, sizeof(*out));
   out->pid = tid;
   const char *name = strchr(line, '(');
   if (name && end > name + 1) {
      size_t n = MIN((size_t)(end - name - 1), sizeof(out->name)-1);
      memcpy(out->name, name + 1, n);
   }
   unsigned field = 3;
   guint64 utime = 0, stime = 0;
   char *save = NULL;
   for (char *tok = strtok_r(end + 2, " ", &save); tok; tok = strtok_r(NULL, " ", &save), ++field) {
      if (field == 14) utime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 15) stime = g_ascii_strtoull(tok, NULL, 10);
      if (field == 22) { out->start_ticks = g_ascii_strtoull(tok, NULL, 10);
                         out->ticks = utime + stime; return TRUE; }
   }
   return FALSE;
}
static RRResourceType rr_resource_thread_role(pid_t pid, const RRResourceProcess *thread) {
   if (thread->pid == pid) return RR_METER_UI; /* main GTK thread */
   char *name = g_ascii_strdown(thread->name, -1);
   RRResourceType role = RR_METER_CLIENT;
   if (strstr(name, "audio") || strstr(name, "pcm") ||
       strstr(name, "pulse") || strstr(name, "alsa") || strstr(name, "sound") ||
       strstr(name, "gst") || strstr(name, "fwdsp"))
      role = RR_METER_AUDIO;
   else if (strstr(name, "script") || strstr(name, "macro") ||
            strstr(name, "rustyscript") || strstr(name, "rrs-vm"))
      role = RR_METER_SCRIPT;
   else if (strstr(name, "network") || strstr(name, "websocket") ||
            strstr(name, "rrproto") || strstr(name, "wss") ||
            strstr(name, "socket") || strstr(name, "http") ||
            strstr(name, "curl"))
      role = RR_METER_NETWORK;
   g_free(name);
   return role;
}
static void rr_resource_client_threads(RRResourceMeter *m, GHashTable *current,
                                       const RRResourceProcess *self,
                                       guint64 ticks[RR_METER_TYPES],
                                       guint counts[RR_METER_TYPES]) {
   char path[80];
   g_snprintf(path, sizeof(path), "/proc/%ld/task", (long)self->pid);
   DIR *dir = opendir(path);
   if (!dir) {
      rr_resource_cpu_accumulate(m, current, (RRResourceProcess *)self, RR_METER_CLIENT, ticks);
      counts[RR_METER_CLIENT]++;
      return;
   }
   struct dirent *entry;
   guint seen = 0;
   while ((entry = readdir(dir))) {
      if (!g_ascii_isdigit(entry->d_name[0])) continue;
      char *end = NULL;
      long tid = strtol(entry->d_name, &end, 10);
      if (!end || *end || tid <= 0) continue;
      RRResourceProcess thread;
      if (!rr_resource_read_task_stat(self->pid, (pid_t)tid, &thread)) continue;
      RRResourceType role = rr_resource_thread_role(self->pid, &thread);
      rr_resource_cpu_accumulate(m, current, &thread, role, ticks);
      counts[role]++;
      ++seen;
   }
   closedir(dir);
   if (!seen) {
      rr_resource_cpu_accumulate(m, current, (RRResourceProcess *)self,
                                 RR_METER_CLIENT, ticks);
      counts[RR_METER_CLIENT]++;
   }
}
/* Unknown workers remain in Other instead of disappearing from totals. */
static RRResourceType rr_resource_type(const char *name) {
   if (!name) return RR_METER_OTHER;
   /* Only classify workers the client actually starts. Substring matches
    * against generic words like "bridge" or "audio" can accidentally absorb
    * unrelated commands launched by scripts. */
   if (g_str_has_prefix(name, "rrbridge")) return RR_METER_BRIDGE;
   if (g_str_has_prefix(name, "rrsdr")) return RR_METER_SDR;
   /* LV2 GStreamer pipelines execute within fwdsp processes; they are not
    * distinct child PIDs and cannot be split out using /proc accounting. */
   if (g_str_has_prefix(name, "fwdsp")) return RR_METER_FWDSP;
   if (g_str_has_prefix(name, "rrmodem-")) return RR_METER_MODEM;
   return RR_METER_OTHER;
}
/* Number of threads (not processes) in a child; /proc/status is a
 * single cheap read, unlike walking /proc/PID/task for every helper. */
static guint rr_meter_process_thread_count(pid_t pid) {
   char path[64], line[128];
   g_snprintf(path, sizeof(path), "/proc/%ld/status", (long)pid);
   FILE *fp = fopen(path, "r");
   if (!fp) return 0;
   guint count = 0;
   while (fgets(line, sizeof(line), fp)) {
      if (g_str_has_prefix(line, "Threads:")) {
         count = (guint)g_ascii_strtoull(line + 8, NULL, 10);
         break;
      }
   }
   fclose(fp);
   return count;
}
static gboolean rr_resource_family(RRResourceMeter *m,
                                    guint64 ticks[RR_METER_TYPES],
                                    guint64 pages[RR_METER_TYPES],
                                    guint counts[RR_METER_TYPES]) {
   RRResourceProcess self;
   if (!rr_resource_read_stat(getpid(), &self)) return FALSE;
   memset(ticks, 0, sizeof(guint64) * RR_METER_TYPES);
   memset(pages, 0, sizeof(guint64) * RR_METER_TYPES);
   memset(counts, 0, sizeof(guint) * RR_METER_TYPES);
   pages[RR_METER_CLIENT] = self.rss_pages;
   GHashTable *current = g_hash_table_new_full(
      g_direct_hash, g_direct_equal, NULL, g_free);
   rr_resource_client_threads(m, current, &self, ticks, counts);

   DIR *dir = opendir("/proc");
   if (!dir) {
      if (m->previous_processes) g_hash_table_destroy(m->previous_processes);
      m->previous_processes = current;
      return TRUE;
   }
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
   /* Index PIDs once. The old nested full-array search ran O(N^2)
    * per pass, every second, on the GTK core context. A hash lookup keeps
    * this walk bounded by the process count and ancestor depth. */
   GHashTable *by_pid = g_hash_table_new(g_direct_hash, g_direct_equal);
   for (guint i = 0; i < rows->len; i++) {
      RRResourceProcess *p = &g_array_index(rows, RRResourceProcess, i);
      g_hash_table_insert(by_pid, GINT_TO_POINTER(p->pid), p);
   }
   for (guint i = 0; i < rows->len; i++) {
      RRResourceProcess *p = &g_array_index(rows, RRResourceProcess, i);
      pid_t ancestor = p->ppid;
      guint depth = 0;
      while (ancestor > 0 && ancestor != self.pid && depth++ < rows->len) {
         RRResourceProcess *parent = g_hash_table_lookup(
            by_pid, GINT_TO_POINTER(ancestor));
         if (!parent || parent->pid == parent->ppid) break;
         ancestor = parent->ppid;
      }
      p->descendant = ancestor == self.pid;
   }
   g_hash_table_destroy(by_pid);
   for (guint i = 0; i < rows->len; ++i) {
      const RRResourceProcess *p = &g_array_index(rows, RRResourceProcess, i);
      if (!p->descendant) continue;
      RRResourceType type = rr_resource_type(p->name);
      if (rrclient_process_role_lookup) {
         rr_client_process_role_t registered =
            rrclient_process_role_lookup(p->pid, p->start_ticks);
         switch (registered) {
            case RR_CLIENT_PROCESS_BRIDGE: type = RR_METER_BRIDGE; break;
            case RR_CLIENT_PROCESS_SDR: type = RR_METER_SDR; break;
            case RR_CLIENT_PROCESS_FWDSP: type = RR_METER_FWDSP; break;
            case RR_CLIENT_PROCESS_MODEM: type = RR_METER_MODEM; break;
            case RR_CLIENT_PROCESS_OTHER: type = RR_METER_OTHER; break;
            default: break; /* Discover unregistered workers by executable. */
         }
      }
      rr_resource_cpu_accumulate(m, current, (RRResourceProcess *)p, type, ticks);
      pages[type] += p->rss_pages;
      counts[type] += rr_meter_process_thread_count(p->pid);
   }
   g_array_free(rows, TRUE);
   if (m->previous_processes) g_hash_table_destroy(m->previous_processes);
   m->previous_processes = current;
   return TRUE;
}
static gboolean rr_resource_meter_sample(gpointer unused) {
   (void)unused;
   RRResourceMeter *m = &rr_resource_meter;
   if (!m->panel ||
       (!gtk_widget_get_mapped(rr_floating_panel_widget(m->panel)) &&
        (!m->history_window || !gtk_widget_get_mapped(m->history_window))) ||
       !gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(m->capture))) {
      /* Reset the delta baseline: reopening must not manufacture a CPU spike. */
      m->previous_at = 0;
      return G_SOURCE_CONTINUE;
   }
   guint64 ticks[RR_METER_TYPES], pages[RR_METER_TYPES];
   guint counts[RR_METER_TYPES];
   if (!rr_resource_family(m, ticks, pages, counts)) return G_SOURCE_CONTINUE;
   gint64 now = g_get_monotonic_time();
   long hz = sysconf(_SC_CLK_TCK);
   long page_size = sysconf(_SC_PAGESIZE);
   if (hz <= 0 || page_size <= 0) return G_SOURCE_CONTINUE;
   RRResourcePoint point = {.timestamp_us = now};
   double seconds = m->previous_at && now > m->previous_at ?
                    (now - m->previous_at) / 1000000. : 0.;
   for (unsigned i = 0; i < RR_METER_TYPES; i++) {
      point.rss_mib[i] = pages[i] * (double)page_size / 1048576.;
      point.thread_count[i] = counts[i];
      if (seconds > 0.)
         point.cpu[i] = 100. * ticks[i] / ((double)hz * seconds);
   }
   m->previous_at = now;
   /* Every 15 seconds, retain a client-only RSS baseline across 15 minutes.
    * Child processes may come and go; their RSS is charted but never used
    * to infer a persistent leak in the client. */
   if (!m->last_trend_at || now - m->last_trend_at >= 15 * G_USEC_PER_SEC) {
      rr_memory_trend_add(&m->memory_trend, point.rss_mib[RR_METER_CLIENT]);
      m->last_trend_at = now;
      double growth = 0.;
      rr_memory_trend_result_t trend = rr_memory_trend_check(&m->memory_trend, &growth);
      char summary[180];
      if (trend == RR_MEMORY_SUSTAINED_GROWTH) {
         g_snprintf(summary, sizeof(summary),
                    "Possible sustained client RSS growth: +%.1f MiB; check caches and allocations.", growth);
      } else if (trend == RR_MEMORY_STEP) {
         g_snprintf(summary, sizeof(summary),
                    "Memory increased by %.1f MiB, mostly in a step (possibly cache or new buffers).", growth);
      } else {
         g_snprintf(summary, sizeof(summary),
                    "Memory trend: stable or insufficient history (%u/60 samples, 15s spacing).",
                    m->memory_trend.used);
      }
      gtk_widget_set_tooltip_text(m->trend_label, summary);
       if (trend == RR_MEMORY_SUSTAINED_GROWTH)
          g_snprintf(summary, sizeof(summary), "RSS rising: +%.1f MiB", growth);
       else if (trend == RR_MEMORY_STEP)
          g_snprintf(summary, sizeof(summary), "RSS step: +%.1f MiB", growth);
       else
          g_snprintf(summary, sizeof(summary), "RSS trend: %u/60 samples", m->memory_trend.used);
       gtk_label_set_text(GTK_LABEL(m->trend_label), summary);
   }
   m->points[m->next] = point;
   m->next = (m->next + 1) % RR_RESOURCE_HISTORY;
   if (m->used < RR_RESOURCE_HISTORY) m->used++;
   double total_cpu = 0., total_ram = 0.;
   for (unsigned i = 0; i < RR_METER_TYPES; i++) {
      total_cpu += point.cpu[i];
      total_ram += point.rss_mib[i];
   }
   char label[160];
   g_snprintf(label, sizeof(label), "CPU %.0f%%   RAM %.0f MiB   (10 min / 1 Hz)",
              total_cpu, total_ram);
   gtk_widget_set_tooltip_text(m->label, label);
   if (gtk_widget_get_allocated_width(m->canvas) < 230)
      g_snprintf(label, sizeof(label), "CPU %.0f%% · RAM %.0fM", total_cpu, total_ram);
   gtk_label_set_text(GTK_LABEL(m->label), label);
   rr_meter_update_history_totals(m);
   gtk_widget_queue_draw(m->canvas);
   if (m->history_canvas) gtk_widget_queue_draw(m->history_canvas);
   return G_SOURCE_CONTINUE;
}
static gboolean rr_resource_meter_draw(GtkWidget *widget, cairo_t *cr, gpointer unused) {
   (void)unused;
   RRResourceMeter *m = &rr_resource_meter;
   double width = gtk_widget_get_allocated_width(widget);
   double height = gtk_widget_get_allocated_height(widget);
   if (width < 24 || height < 60) return FALSE;
   const double left = 7., span = width - 14.;
   const unsigned zoom = widget == m->history_canvas ? m->history_zoom : 0;
   const double chart_h = MAX(24., zoom ? height - 38. : (height - 45.) / 2.);
   const double cpu_top = 17., ram_top = zoom == 2 ? 17. : cpu_top + chart_h + 25.;
   cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr, 10.);
   GdkRGBA foreground;
   gtk_style_context_get_color(gtk_widget_get_style_context(widget),
                               GTK_STATE_FLAG_NORMAL, &foreground);
   gdk_cairo_set_source_rgba(cr, &foreground);
   if (zoom != 2) {
      cairo_move_to(cr, left, 11);
      cairo_show_text(cr, width < 230. ? "CPU" : "CPU  (100% = one core)");
   }
   if (zoom != 1) {
      cairo_move_to(cr, left, zoom == 2 ? 11. : ram_top - 5);
      cairo_show_text(cr, width < 230. ? "RAM" : "Resident RAM  (MiB)");
   }
   guint visible = widget == m->canvas ?
       MIN(m->used, RR_RESOURCE_COMPACT_HISTORY) : m->used;
   double max_cpu = 0., max_ram = 0.;
   for (guint i = 0; i < visible; ++i) {
      guint pos = (m->next + RR_RESOURCE_HISTORY - visible + i) % RR_RESOURCE_HISTORY;
      const RRResourcePoint *p = &m->points[pos];
      double cpu = 0., ram = 0.;
      for (unsigned type = 0; type < RR_METER_TYPES; ++type) {
         if (!rr_meter_series_enabled(m, type)) continue;
         cpu += p->cpu[type];
         ram += p->rss_mib[type];
      }
      max_cpu = MAX(max_cpu, cpu);
      max_ram = MAX(max_ram, ram);
   }
   if (rr_meter_system_scale(m)) {
      /* Host-wide limits may dwarf an idle client; never clip if the
       * observed sum includes a rare transient exceeding the limit. */
      max_cpu = MAX(MAX(100., max_cpu), rr_meter_host_cpu_percent());
      max_ram = MAX(MAX(256., max_ram), rr_meter_host_ram_mib());
   } else {
      max_cpu = rr_meter_cpu_ceiling(max_cpu);
      max_ram = rr_meter_ram_ceiling(max_ram);
   }
   /* Show numeric ceilings even in the compact view. */
   char limit[80];
   cairo_set_font_size(cr, 9.);
   g_snprintf(limit, sizeof(limit), "%.0f%%", max_cpu);
   cairo_text_extents_t extent;
   cairo_text_extents(cr, limit, &extent);
   gdk_cairo_set_source_rgba(cr, &foreground);
   if (zoom != 2) {
      cairo_move_to(cr, MAX(left, width - 8. - extent.width), 11.);
      cairo_show_text(cr, limit);
   }
   if (max_ram >= 1024.)
      g_snprintf(limit, sizeof(limit), "%.1f GiB", max_ram / 1024.);
   else
      g_snprintf(limit, sizeof(limit), "%.0f MiB", max_ram);
   cairo_text_extents(cr, limit, &extent);
   if (zoom != 1) {
      cairo_move_to(cr, MAX(left, width - 8. - extent.width), zoom == 2 ? 11. : ram_top - 5.);
      cairo_show_text(cr, limit);
   }
   cairo_set_source_rgba(cr, foreground.red, foreground.green,
                         foreground.blue, .07);
   if (zoom != 2) cairo_rectangle(cr, left, cpu_top, span, chart_h);
   if (zoom != 1) cairo_rectangle(cr, left, ram_top, span, chart_h);
   cairo_fill(cr);
   cairo_set_source_rgba(cr, foreground.red, foreground.green,
                         foreground.blue, .16);
   cairo_set_line_width(cr, .6);
   for (int i = 1; i < 4; ++i) {
      double offset = chart_h * i / 4.;
      if (zoom != 2) {
         cairo_move_to(cr, left, cpu_top + offset);
         cairo_line_to(cr, left + span, cpu_top + offset);
      }
      if (zoom != 1) {
         cairo_move_to(cr, left, ram_top + offset);
         cairo_line_to(cr, left + span, ram_top + offset);
      }
   }
   cairo_stroke(cr);
   const double bw = span / (widget == m->canvas ?
                                 RR_RESOURCE_COMPACT_HISTORY : RR_RESOURCE_HISTORY);
   for (guint i = 0; i < visible; ++i) {
      guint pos = (m->next + RR_RESOURCE_HISTORY - visible + i) % RR_RESOURCE_HISTORY;
      const RRResourcePoint *p = &m->points[pos];
      const double x = left + span - (visible - i) * bw;
      double cpu_bottom = cpu_top + chart_h, ram_bottom = ram_top + chart_h;
      for (unsigned type = 0; type < RR_METER_TYPES; ++type) {
         if (!rr_meter_series_enabled(m, type)) continue;
         double cpu_height = MIN(cpu_bottom - cpu_top, chart_h * p->cpu[type] / max_cpu);
         double ram_height = MIN(ram_bottom - ram_top, chart_h * p->rss_mib[type] / max_ram);
         GdkRGBA color;
         rr_meter_color(widget, type, &color);
         gdk_cairo_set_source_rgba(cr, &color);
         if (zoom != 2 && cpu_height > 0.) {
            cairo_rectangle(cr, x, cpu_bottom - cpu_height, MAX(1., bw), cpu_height);
            cairo_fill(cr);
            cpu_bottom -= cpu_height;
         }
         if (zoom != 1 && ram_height > 0.) {
            cairo_rectangle(cr, x, ram_bottom - ram_height, MAX(1., bw), ram_height);
            cairo_fill(cr);
            ram_bottom -= ram_height;
         }
      }
   }
   return FALSE;
}
/* Each column corresponds to one 1Hz sample; hovering reports all
 * categories rather than leaving the legend's colors to guesswork. */
static gboolean rr_resource_meter_tooltip(GtkWidget *widget, gint x, gint y,
                                         gboolean keyboard, GtkTooltip *tooltip, gpointer unused) {
   (void)keyboard; (void)unused;
   RRResourceMeter *m=&rr_resource_meter;
   const double w=gtk_widget_get_allocated_width(widget);
   const double h=gtk_widget_get_allocated_height(widget);
   const guint visible=widget==m->canvas ? MIN(m->used,RR_RESOURCE_COMPACT_HISTORY) : m->used;
   if (!visible || w<24 || h<60 || x<7 || x>=w-7) return FALSE;
   const unsigned zoom=widget==m->history_canvas ? m->history_zoom : 0;
   const double chart_h=MAX(24.,zoom ? h-38. : (h-45.)/2.);
   const double ram_top=zoom==2 ? 17. : 17.+chart_h+25.;
   gboolean cpu=zoom==1 || (zoom==0 && y>=17 && y<17+chart_h);
   gboolean ram=zoom==2 || (zoom==0 && y>=ram_top && y<ram_top+chart_h);
   if ((!cpu && !ram) || y<17 || (ram && y>=ram_top+chart_h)) return FALSE;
   /* Bars are right-aligned, with unused history on the left. */
   const guint capacity=widget==m->canvas ? RR_RESOURCE_COMPACT_HISTORY : RR_RESOURCE_HISTORY;
   const double col=(w-14.)/capacity;
   gint offset=(gint)floor(((double)x-7.)/col) - (gint)(capacity-visible);
   if (offset<0 || (guint)offset>=visible) return FALSE;
   guint index=(m->next+RR_RESOURCE_HISTORY-visible+(guint)offset)%RR_RESOURCE_HISTORY;
   const RRResourcePoint *p=&m->points[index];
   double total=0.;
   for (unsigned t=0;t<RR_METER_TYPES;t++) total+=cpu?p->cpu[t]:p->rss_mib[t];
   GString *info=g_string_new(cpu?"CPU by category":"Resident RAM by category");
   for (unsigned t=0;t<RR_METER_TYPES;t++) {
      double val=cpu?p->cpu[t]:p->rss_mib[t];
      if (val<=0. && !p->thread_count[t]) continue;
      g_string_append_printf(info,"\n%s: %.1f%s (%.1f%% of total; %u thr)%s",
         rr_meter_names[t],val,cpu?"%":" MiB",total>0.?100.*val/total:0.,
         p->thread_count[t],rr_meter_series_enabled(m,t)?"":" [hidden]");
   }
   g_string_append_printf(info,"\nTotal: %.1f%s",total,cpu?"%":" MiB");
   gtk_tooltip_set_text(tooltip,info->str);
   g_string_free(info,TRUE);
   return TRUE;
}
static gboolean rr_resource_meter_history_press(GtkWidget *widget,GdkEventButton *event,gpointer unused) {
   (void)unused;
   if (event->type!=GDK_2BUTTON_PRESS || event->button!=GDK_BUTTON_PRIMARY) return FALSE;
   RRResourceMeter *m=&rr_resource_meter;
   if (m->history_zoom) {
      m->history_zoom=0;
   } else {
      double h=gtk_widget_get_allocated_height(widget);
      double chart_h=MAX(24.,(h-45.)/2.);
      if (event->y>=17. && event->y<=17.+chart_h) m->history_zoom=1;
      else if (event->y>=17.+chart_h+25. && event->y<=17.+2.*chart_h+25.) m->history_zoom=2;
      else return FALSE;
   }
   gtk_widget_queue_draw(widget);
   return TRUE;
}
/* No periodic callback when both presentations are hidden or collection
 * was disabled. A visibility transition restarts with a fresh CPU delta. */
static void rr_resource_meter_sync_sampling(void) {
   RRResourceMeter *m=&rr_resource_meter;
   const gboolean visible=m->panel && m->capture &&
      gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(m->capture)) &&
      ((gtk_widget_get_mapped(rr_floating_panel_widget(m->panel))) ||
       (m->history_window && gtk_widget_get_mapped(m->history_window)));
   if(visible && !m->timer) {
      m->previous_at=0;
      m->timer=g_timeout_add_seconds(1,rr_resource_meter_sample,NULL);
   } else if(!visible && m->timer) {
      g_source_remove(m->timer);
      m->timer=0;
      m->previous_at=0;
   }
}
static void rr_resource_meter_visibility_changed(GtkWidget *widget,gpointer unused) {
   (void)widget;(void)unused;
   rr_resource_meter_sync_sampling();
}
static void rr_resource_meter_capture_changed(GtkCheckMenuItem *button, gpointer unused) {
   (void)button; (void)unused;
   rr_resource_meter.previous_at=0;
   rr_resource_meter_sync_sampling();
}
/* Share one history buffer between compact and full views. */
static void rr_resource_meter_history_destroy(GtkWidget *widget, gpointer unused) {
   (void)widget; (void)unused;
   rr_resource_meter.history_window = NULL;
   rr_resource_meter.history_canvas = NULL;
   rr_resource_meter.history_totals = NULL;
   memset(rr_resource_meter.legend_buttons[1], 0, sizeof(rr_resource_meter.legend_buttons[1]));
   rr_resource_meter_sync_sampling();
}
static void rr_resource_meter_show_history(void) {
   RRResourceMeter *m = &rr_resource_meter;
   if (m->history_window) {
      gtk_window_present(GTK_WINDOW(m->history_window));
      return;
   }
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   m->history_window = window;
   gtk_window_set_title(GTK_WINDOW(window), "RustyRig - CPU and RAM history");
   gtk_window_set_default_size(GTK_WINDOW(window), 1100, 580);
   gtk_window_set_resizable(GTK_WINDOW(window), TRUE);
   GtkWidget *parent = m->canvas ? gtk_widget_get_toplevel(m->canvas) : NULL;
   if (GTK_IS_WINDOW(parent))
      gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(parent));
   GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
   gtk_container_set_border_width(GTK_CONTAINER(box), 8);
   gtk_container_add(GTK_CONTAINER(window), box);
   GtkWidget *caption = gtk_label_new("Client CPU by thread role and child processes | "
      "RAM by process (thread RSS not additive) | 10-minute history at 1 Hz");
   gtk_label_set_xalign(GTK_LABEL(caption), 0.);
   gtk_box_pack_start(GTK_BOX(box), caption, FALSE, FALSE, 0);
   m->history_totals = gtk_label_new("CPU / RAM totals: awaiting sample");
   gtk_label_set_xalign(GTK_LABEL(m->history_totals), 0.);
   gtk_box_pack_start(GTK_BOX(box), m->history_totals, FALSE, FALSE, 0);
   rr_meter_update_history_totals(m);
   GtkWidget *legend = gtk_flow_box_new();
   gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(legend), GTK_SELECTION_NONE);
   gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(legend), 1);
   gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(legend), RR_METER_TYPES);
   gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(legend), FALSE);
   gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(legend), 1);
   gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(legend), 3);
   for (unsigned i=0; i<RR_METER_TYPES; ++i)
      gtk_flow_box_insert(GTK_FLOW_BOX(legend), rr_meter_legend_button(i, 1), -1);
   gtk_box_pack_start(GTK_BOX(box), legend, FALSE, FALSE, 0);
   m->history_canvas = gtk_drawing_area_new();
   gtk_widget_set_size_request(m->history_canvas, 480, 280);
   gtk_widget_set_hexpand(m->history_canvas, TRUE);
   gtk_widget_set_vexpand(m->history_canvas, TRUE);
   gtk_box_pack_start(GTK_BOX(box), m->history_canvas, TRUE, TRUE, 0);
   g_signal_connect(m->history_canvas, "draw", G_CALLBACK(rr_resource_meter_draw), NULL);
   gtk_widget_add_events(m->history_canvas, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(m->history_canvas, "button-press-event", G_CALLBACK(rr_resource_meter_history_press), NULL);
   gtk_widget_set_has_tooltip(m->history_canvas, TRUE);
   g_signal_connect(m->history_canvas, "query-tooltip", G_CALLBACK(rr_resource_meter_tooltip), NULL);
   gtk_widget_set_tooltip_text(caption, "Double-click CPU or RAM to expand; double-click again to restore both charts.");
   g_signal_connect(window, "destroy", G_CALLBACK(rr_resource_meter_history_destroy), NULL);
   g_signal_connect(window,"map",G_CALLBACK(rr_resource_meter_visibility_changed),NULL);
   g_signal_connect(window,"unmap",G_CALLBACK(rr_resource_meter_visibility_changed),NULL);
   gtk_widget_show_all(window);
   rr_resource_meter_sync_sampling();
}
/* Context options belong to the chart, not to its minimum window geometry. */
static gboolean rr_resource_meter_button_press(GtkWidget *widget, GdkEventButton *event,
                                               gpointer unused) {
   (void)widget; (void)unused;
   if (event->type == GDK_2BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY) {
      rr_resource_meter_show_history();
      return TRUE;
   }
   if (event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_SECONDARY)
      return FALSE;
   gtk_menu_popup_at_pointer(GTK_MENU(rr_resource_meter.menu), (GdkEvent *)event);
   return TRUE;
}
static void rr_resource_meter_long_press(GtkGestureLongPress *gesture, double x,
                                         double y, gpointer unused) {
   (void)gesture; (void)x; (void)y;
   GtkWidget *widget = GTK_IS_WIDGET(unused) ? GTK_WIDGET(unused) : NULL;
   if (widget && gtk_widget_get_realized(widget) &&
       GTK_IS_MENU(rr_resource_meter.menu)) {
      /* A gesture has no current button event; a NULL pointer event causes
       * gtk_menu_popup_at_pointer() to warn and choose an invalid rect. */
      gtk_menu_popup_at_widget(GTK_MENU(rr_resource_meter.menu), widget,
                               GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST,
                               NULL);
   }
}
/* The floating meter must not be dominated by ten one-per-line controls.
 * Use an explicit grid for predictable packing even in narrow sidebars,
 * rather than relying on GtkFlowBox's theme-dependent natural cell width.
 * GTK allocations and CSS pixel sizes here are logical units: GTK itself
 * applies the monitor's scale factor (including HiDPI). */
static void rr_resource_meter_layout(GtkWidget *widget, GtkAllocation *allocation,
                                      gpointer unused) {
   (void)widget; (void)unused;
   RRResourceMeter *m = &rr_resource_meter;
   if (!GTK_IS_GRID(m->legend) || allocation->width <= 0) return;

   const rr_meter_legend_plan_t plan =
      rr_meter_legend_plan((unsigned)allocation->width);
   const guint density = plan.density, columns = plan.columns;
   if (density == m->legend_density && columns == m->legend_columns)
      return;
   m->legend_density = density;
   m->legend_columns = columns;

   static const char *const compact[RR_METER_TYPES] = {
      "UI", "Aud", "Net", "Scr", "Cli", "Br", "SDR",
      "DSP", "Mod", "Oth"
   };
   for (guint i = 0; i < RR_METER_TYPES; i++) {
      GtkWidget *label = m->legend_labels[i];
      if (!GTK_IS_LABEL(label)) continue;
      gtk_label_set_text(GTK_LABEL(label),
                         density == 3 ? rr_meter_names[i] : compact[i]);
      gtk_widget_show(label);
   }
   /* Reflow existing named toggles without rebuilding them: their
    * signal handlers, state, and enlarged-window synchronization survive. */
   for (guint i = 0; i < RR_METER_TYPES; i++) {
      GtkWidget *item = m->legend_buttons[0][i];
      if (!GTK_IS_WIDGET(item)) continue;
      g_object_ref(item);
      gtk_container_remove(GTK_CONTAINER(m->legend), item);
   }
   for (guint i = 0; i < RR_METER_TYPES; i++) {
      GtkWidget *item = m->legend_buttons[0][i];
      if (!GTK_IS_WIDGET(item)) continue;
      gtk_grid_attach(GTK_GRID(m->legend), item,
                      (gint)(i % columns), (gint)(i / columns), 1, 1);
      gtk_widget_show(item);
      g_object_unref(item);
   }
}
/* Presets offer discoverable sizing; freehand border resizing remains
 * available and all dimensions use the floating panel's persisted state. */
static void rr_resource_meter_size_activate(GtkMenuItem *item,gpointer user) {
   (void)item;
   static const gint sizes[][2]={{208,248},{320,340},{480,480}};
   guint choice=GPOINTER_TO_UINT(user);
   if(choice>=G_N_ELEMENTS(sizes) || !rr_resource_meter.panel)return;
   rr_floating_panel_set_dimensions(rr_resource_meter.panel,
                                    sizes[choice][0],sizes[choice][1]);
   if(rr_resource_meter.canvas)
      gtk_widget_queue_draw(rr_resource_meter.canvas);
}
static GtkWidget *rr_resource_meter_size_menu(void) {
   GtkWidget *root=gtk_menu_item_new_with_label("Meter size");
   GtkWidget *submenu=gtk_menu_new();
   static const char *const labels[]={
      "Compact (208 × 248)","Medium (320 × 340)","Large (480 × 480)"};
   for(guint i=0;i<G_N_ELEMENTS(labels);i++) {
      GtkWidget *item=gtk_menu_item_new_with_label(labels[i]);
      g_signal_connect(item,"activate",
                       G_CALLBACK(rr_resource_meter_size_activate),
                       GUINT_TO_POINTER(i));
      gtk_menu_shell_append(GTK_MENU_SHELL(submenu),item);
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(root),submenu);
   return root;
}
static void rr_resource_meter_create(GtkOverlay *overlay, GtkNotebook *tabs) {
   RRResourceMeter *m = &rr_resource_meter;
   if (m->panel) return;
   m->panel = rr_floating_panel_new(overlay, tabs, "process-meter", "CPU/RAM");
   if (!m->panel) return;
   /* Begin with all categories visible. Preserve visibility when the
    * floating panel is recreated within the same client session. */
   if (!m->visibility_initialized) {
      for (unsigned i=0;i<RR_METER_TYPES;i++) m->series_visible[i] = TRUE;
      m->visibility_initialized = TRUE;
   }
   GtkWidget *body = rr_floating_panel_body(m->panel);
   GtkWidget *legend = gtk_grid_new();
   m->legend = legend;
   gtk_grid_set_row_spacing(GTK_GRID(legend), 2);
   gtk_grid_set_column_spacing(GTK_GRID(legend), 3);
   /* 5x2 swatches by default, then reflow on allocated width. */
   for (unsigned i = 0; i < RR_METER_TYPES; ++i)
      gtk_grid_attach(GTK_GRID(legend), rr_meter_legend_button(i, 0),
                      (gint)(i % 5), (gint)(i / 5), 1, 1);
   m->legend_ready = TRUE;
   gtk_box_pack_start(GTK_BOX(body), legend, FALSE, FALSE, 0);
   g_signal_connect(body, "size-allocate", G_CALLBACK(rr_resource_meter_layout), NULL);
   m->menu = gtk_menu_new();
   m->scale_mode = gtk_check_menu_item_new_with_label("Scale to system CPU / RAM");
   gtk_widget_set_tooltip_text(m->scale_mode,
      "Unchecked: auto-scale to measured usage; checked: total cores and physical RAM.");
   char *saved_scale = rrclient_database_setting_get("ui.resource-meter.scale");
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(m->scale_mode),
                                  !g_strcmp0(saved_scale, "system"));
   g_free(saved_scale);
   g_signal_connect(m->scale_mode, "toggled", G_CALLBACK(rr_meter_scale_changed), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(m->menu), m->scale_mode);
   GtkWidget *size_item=rr_resource_meter_size_menu();
   gtk_widget_set_tooltip_text(size_item,
      "Choose a starting size, then drag any floating-panel edge or corner.");
   gtk_menu_shell_append(GTK_MENU_SHELL(m->menu),size_item);
   m->canvas = gtk_drawing_area_new();
   gtk_widget_set_size_request(m->canvas, 36, 94);
   gtk_widget_set_vexpand(m->canvas, TRUE);
   gtk_widget_set_hexpand(m->canvas, TRUE);
   gtk_widget_set_halign(m->canvas, GTK_ALIGN_FILL);
   gtk_box_pack_start(GTK_BOX(body), m->canvas, TRUE, TRUE, 0);
   g_signal_connect(m->canvas, "draw", G_CALLBACK(rr_resource_meter_draw), NULL);
   gtk_widget_set_has_tooltip(m->canvas, TRUE);
   g_signal_connect(m->canvas, "query-tooltip", G_CALLBACK(rr_resource_meter_tooltip), NULL);
   gtk_widget_add_events(m->canvas, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(m->canvas, "button-press-event",
                    G_CALLBACK(rr_resource_meter_button_press), NULL);
   GtkGesture *hold = gtk_gesture_long_press_new(m->canvas);
   g_signal_connect(hold, "pressed", G_CALLBACK(rr_resource_meter_long_press), m->canvas);
   /* Query-tooltip reports the selected history sample and its categories. */
   /* Re-evaluate the effective GTK theme immediately after style changes. */
   g_signal_connect(m->canvas, "style-updated",
                    G_CALLBACK(rr_meter_style_updated), legend);
   m->label = gtk_label_new("CPU / RAM: awaiting sample");
   gtk_widget_set_tooltip_text(m->label,
      "Resident memory (RSS), not live allocation count. RustyScript memory is "
      "included within the client; child RSS can double-count shared pages.");
   gtk_label_set_xalign(GTK_LABEL(m->label), 0.);
   gtk_label_set_ellipsize(GTK_LABEL(m->label), PANGO_ELLIPSIZE_END);
   gtk_label_set_max_width_chars(GTK_LABEL(m->label), 18);
   gtk_widget_set_hexpand(m->label, TRUE);
   gtk_widget_set_halign(m->label, GTK_ALIGN_FILL);
   gtk_box_pack_start(GTK_BOX(body), m->label, FALSE, FALSE, 0);
   m->trend_label = gtk_label_new("Memory trend: collecting 15-minute RSS baseline");
   gtk_label_set_line_wrap(GTK_LABEL(m->trend_label), FALSE);
   gtk_label_set_ellipsize(GTK_LABEL(m->trend_label), PANGO_ELLIPSIZE_END);
   gtk_label_set_max_width_chars(GTK_LABEL(m->trend_label), 18);
   gtk_widget_set_hexpand(m->trend_label, TRUE);
   gtk_widget_set_halign(m->trend_label, GTK_ALIGN_FILL);
   gtk_label_set_xalign(GTK_LABEL(m->trend_label), 0.);
   gtk_widget_set_tooltip_text(m->trend_label,
      "Trend detects repeated RSS growth, not allocations leaked. Cache warmup and "
      "allocator retention may grow RSS without leaking.");
   gtk_box_pack_start(GTK_BOX(body), m->trend_label, FALSE, FALSE, 0);
   m->capture = gtk_check_menu_item_new_with_label("Collect while visible (1 Hz)");
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(m->capture), TRUE);
   gtk_menu_shell_append(GTK_MENU_SHELL(m->menu), m->capture);
   g_signal_connect(m->capture, "toggled", G_CALLBACK(rr_resource_meter_capture_changed), NULL);
   gtk_widget_show_all(m->menu);
   /* The meter is a global diagnostic overlay: switching tabs, rooms or
    * servers must not hide it. The user may still hide or dock it. */
   rr_floating_panel_set_all_views(m->panel, TRUE);
   /* Auto-fit starts at the controls' natural size while retaining all
    * eight resize grips. The first border drag switches to manually sized
    * geometry, so the user can enlarge the charts and dock the panel. */
   /* Use manually resizable geometry from the outset. Auto-fit erases
    * saved dimensions on every startup and makes a narrow dock fight its
    * content requisition. Reuse explicit user sizing when available. */
   rr_floating_panel_set_never_scroll(m->panel);
   rr_floating_panel_set_default_dimensions(m->panel, 208, 248);
   rr_floating_panel_set_resizable(m->panel, TRUE);
   rr_floating_panel_set_content_fill_width(m->panel, TRUE);
   rr_floating_panel_set_initial_bottom_right(m->panel, 32, 46);
   gtk_widget_show_all(body);
   /* Hide redundant compact toggles. Double-click the chart for the
    * expanded history window, where the series legend remains available. */
   gtk_widget_hide(legend);
   gtk_widget_set_no_show_all(legend, TRUE);
   gtk_widget_set_no_show_all(rr_floating_panel_widget(m->panel), TRUE);
   GtkWidget *frame=rr_floating_panel_widget(m->panel);
   g_signal_connect(frame,"map",G_CALLBACK(rr_resource_meter_visibility_changed),NULL);
   g_signal_connect(frame,"unmap",G_CALLBACK(rr_resource_meter_visibility_changed),NULL);
   /* No collector is started by creating the optional diagnostics panel. */
}
static void rr_resource_meter_init(GtkOverlay *overlay, GtkNotebook *tabs) {
   rr_resource_meter_overlay=overlay;
   rr_resource_meter_tabs=tabs;
}
static void rr_resource_meter_show(void) {
   if(!rr_resource_meter.panel &&
      rr_resource_meter_overlay && rr_resource_meter_tabs)
      rr_resource_meter_create(rr_resource_meter_overlay,rr_resource_meter_tabs);
   if(rr_resource_meter.panel) {
      /* The old eager construction relied on main-window startup to clear
       * this flag. In lazy mode the very first explicit show must do it. */
      gtk_widget_set_no_show_all(
         rr_floating_panel_widget(rr_resource_meter.panel),FALSE);
      rr_floating_panel_present(rr_resource_meter.panel);
      rr_resource_meter_sync_sampling();
   }
}
static void rr_resource_meter_stop(void) {
   RRResourceMeter *m = &rr_resource_meter;
   if (m->timer) g_source_remove(m->timer);
   m->timer = 0;
   if (m->history_window) gtk_widget_destroy(m->history_window);
   rr_resource_meter_overlay=NULL;
   rr_resource_meter_tabs=NULL;
   m->panel = NULL;
   m->canvas = m->label = m->trend_label = m->capture = m->scale_mode = m->menu = m->legend = NULL;
   memset(m->legend_labels, 0, sizeof(m->legend_labels));
   memset(m->legend_buttons, 0, sizeof(m->legend_buttons));
   m->legend_ready = FALSE;
   m->legend_density = m->legend_columns = 0;
   m->previous_at = 0;
   if (m->previous_processes) g_hash_table_destroy(m->previous_processes);
   m->previous_processes = NULL;
   m->used = m->next = 0;
   m->last_trend_at = 0;
   memset(&m->memory_trend, 0, sizeof(m->memory_trend));
}
#endif /* Linux and feature enabled */
#endif /* header */
