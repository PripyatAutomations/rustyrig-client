/* SPDX-License-Identifier: GPL-2.0-only
 * GTK bug-report capture and review; included once by gtk.window.c.
 * No credential/configuration files are attached implicitly.
 */
#ifndef RR_GTK_BUG_REPORT_IMPL
#define RR_GTK_BUG_REPORT_IMPL
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <errno.h>
#include <string.h>
#ifdef __linux__
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#endif
#include <librustyaxe/core.h>
#ifndef RR_CLIENT_VERSION
#define RR_CLIENT_VERSION "development"
#endif
extern gchar *gtk_bug_report_log_snapshot(void);

typedef struct {
   GtkWidget *dialog, *editor, *preview, *details, *screenshot, *disable_redaction, *sql, *status, *gdb_threads, *gdb_detailed, *gdb_libraries;
   gchar *original;
} RRReport;
static RRReport *rr_report;

static gchar *rr_report_path(const char *folder, const char *filename) {
   gchar *dir = g_build_filename(g_get_user_data_dir(), "rustyrig", folder, NULL);
   if (g_mkdir_with_parents(dir, 0700) != 0) {
      Log(LOG_WARN, "gtk.bug-report", "Unable to create %s: %s", dir, g_strerror(errno));
      g_free(dir);
      return NULL;
   }
   gchar *path = g_build_filename(dir, filename, NULL);
   g_free(dir);
   return path;
}

/* Capture the entire client window, including the client chrome, toolbar
 * and all currently visible docked panels. Other application windows and
 * the desktop are excluded; no desktop-wide screenshot permission needed. */
static gchar *rr_report_main_screenshot(void) {
   if (!GTK_IS_WINDOW(main_window) || !gtk_widget_get_mapped(main_window)) {
      Log(LOG_WARN, "gtk.bug-report", "Main client screenshot unavailable: window is not mapped");
      return NULL;
   }
   GdkWindow *window = gtk_widget_get_window(main_window);
   if (!window) {
      Log(LOG_WARN, "gtk.bug-report", "Main client screenshot unavailable: no GDK window");
      return NULL;
   }
   int w = gdk_window_get_width(window), h = gdk_window_get_height(window);
   if (w <= 0 || h <= 0) {
      Log(LOG_WARN, "gtk.bug-report", "Main client screenshot unavailable: empty window geometry");
      return NULL;
   }
   GdkPixbuf *pixbuf = gdk_pixbuf_get_from_window(window, 0, 0, w, h);
   if (!pixbuf) {
      Log(LOG_WARN, "gtk.bug-report", "Unable to capture main client window pixels");
      return NULL;
   }
   GDateTime *date = g_date_time_new_now_local();
   gchar *stamp = g_date_time_format(date, "%Y-%m-%d %H-%M-%S");
   gchar *filename = g_strdup_printf("%s rrclient main.png", stamp);
   gchar *path = rr_report_path("screenshots", filename);
   for (guint attempt = 1; path && g_file_test(path, G_FILE_TEST_EXISTS) && attempt < 1000; attempt++) {
      g_free(path);
      g_free(filename);
      filename = g_strdup_printf("%s rrclient main %03u.png", stamp, attempt);
      path = rr_report_path("screenshots", filename);
   }
   g_free(filename);
   g_free(stamp);
   g_date_time_unref(date);
   if (path) {
      GError *error = NULL;
      if (!gdk_pixbuf_save(pixbuf, path, "png", &error, NULL)) {
         Log(LOG_WARN, "gtk.bug-report", "Screenshot failed: %s", error ? error->message : "unknown error");
         g_clear_error(&error);
         g_clear_pointer(&path, g_free);
      } else {
         Log(LOG_INFO, "gtk.bug-report", "Saved client screenshot %s", path);
      }
   }
   g_object_unref(pixbuf);
   return path;
}

static gchar *rr_report_replace(const char *input, const char *pattern, const char *placeholder) {
   GError *error = NULL;
   GRegex *re = g_regex_new(pattern, G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, &error);
   if (!re) {
      g_clear_error(&error);
      return g_strdup(input);
   }
   gchar *result = g_regex_replace_literal(re, input, -1, 0, placeholder, 0, &error);
   g_regex_unref(re);
   if (!result) {
      g_clear_error(&error);
      return g_strdup(input);
   }
   return result;
}
static gchar *rr_report_scrub(const char *raw) {
   gchar *text = g_strdup(raw ? raw : "");
   const char *patterns[][2] = {
      { "(?i)\\b(?:password|passwd|access[_-]?token|session[_-]?token|authorization|secret|api[_-]?key)\\s*[:=]\\s*[^,\\s\";]+", "$SECRET" },
      { "(?i)\\b[A-Z0-9._%+-]+@[A-Z0-9.-]+\\.[A-Z]{2,}\\b", "$EMAIL" },
      { "\\b(?:[0-9]{1,3}\\.){3}[0-9]{1,3}\\b", "$IP" },
      { "(?i)\\b(?:https?|wss?|ircs?)://[^\\s\"',;]+", "$SERVER_URL" },
      { "\\b[A-Ra-r]{2}[0-9]{2}(?:[A-Xa-x]{2}(?:[0-9]{2}(?:[A-Xa-x]{2})?)?)?\\b", "$GRID" },
      { "[-+]?[0-9]{1,2}\\.[0-9]{3,}\\s*[,/]\\s*[-+]?[0-9]{1,3}\\.[0-9]{3,}", "$COORD" },
      { "(?i)\\b(?:latitude|longitude|lat|lon|gps|location|city|country)\\s*[:=]\\s*[^,;\\r\\n]+", "$LOCATION" },
      { "\\b[A-Z]{1,2}[0-9][A-Z]{1,4}\\b", "$CALLSIGN" }
   };
   for (guint i = 0; i < G_N_ELEMENTS(patterns); i++) {
      gchar *next = rr_report_replace(text, patterns[i][0], patterns[i][1]);
      g_free(text);
      text = next;
   }
   const char *home = g_get_home_dir();
   if (home && *home) {
      gchar *pattern = g_regex_escape_string(home, -1);
      gchar *next = rr_report_replace(text, pattern, "$HOME");
      g_free(pattern);
      g_free(text);
      text = next;
   }
   const char *user = g_get_user_name();
   if (user && *user) {
      gchar *quoted = g_regex_escape_string(user, -1);
      gchar *pattern = g_strdup_printf("(?<![A-Za-z0-9_])%s(?![A-Za-z0-9_])", quoted);
      gchar *next = rr_report_replace(text, pattern, "$USER");
      g_free(quoted);
      g_free(pattern);
      g_free(text);
      text = next;
   }
   const char *realname = g_get_real_name();
   if (realname && *realname && g_ascii_strcasecmp(realname, "Unknown") &&
       (!user || g_ascii_strcasecmp(realname, user))) {
      gchar *quoted = g_regex_escape_string(realname, -1);
      gchar *next = rr_report_replace(text, quoted, "$USER");
      g_free(quoted);
      g_free(text);
      text = next;
   }
   return text;
}
static gboolean rr_report_sql_line(const char *line) {
   gchar *lower = g_ascii_strdown(line ? line : "", -1);
   gboolean sql = strstr(lower, "sqlite") || strstr(lower, "sql.") ||
                  strstr(lower, "select ") || strstr(lower, "insert into ") ||
                  strstr(lower, "update ") || strstr(lower, "delete from ");
   g_free(lower);
   return sql;
}
static gchar *rr_report_filter_sql(const char *original, gboolean include) {
   if (include) return g_strdup(original ? original : "");
   GString *result = g_string_new("");
   gchar **lines = g_strsplit(original ? original : "", "\n", -1);
   for (guint i = 0; lines[i]; i++) {
      if (rr_report_sql_line(lines[i])) continue;
      g_string_append(result, lines[i]);
      if (lines[i+1]) g_string_append_c(result, '\n');
   }
   g_strfreev(lines);
   return g_string_free(result, FALSE);
}
static gchar *rr_report_preview_text(RRReport *report) {
   gchar *without_sql = rr_report_filter_sql(report->original,
                               gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->sql)));
   if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->disable_redaction)))
      return without_sql;
   /* When SQL inclusion is explicitly enabled, leave those rows
    * verbatim and require manual review. Scrub each contiguous non-SQL
    * region as one batch so thousands of log lines don't trigger a
    * separate regex compilation per line. */
   gchar **lines = g_strsplit(without_sql, "\n", -1);
   GString *out = g_string_new("");
   GString *ordinary = g_string_new("");
   for (guint i = 0; lines[i]; i++) {
      if (rr_report_sql_line(lines[i])) {
         if (ordinary->len) {
            gchar *clean = rr_report_scrub(ordinary->str);
            g_string_append(out, clean);
            g_free(clean);
            g_string_truncate(ordinary, 0);
         }
         g_string_append(out, lines[i]);
         if (lines[i+1]) g_string_append_c(out, '\n');
      } else {
         g_string_append(ordinary, lines[i]);
         if (lines[i+1]) g_string_append_c(ordinary, '\n');
      }
   }
   if (ordinary->len) {
      gchar *clean = rr_report_scrub(ordinary->str);
      g_string_append(out, clean);
      g_free(clean);
   }
   g_string_free(ordinary, TRUE);
   g_strfreev(lines);
   g_free(without_sql);
   return g_string_free(out, FALSE);
}
static void rr_report_preview_reset(GtkToggleButton *toggle, gpointer user) {
   (void)toggle;
   RRReport *report = user;
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(report->preview));
   gchar *text = rr_report_preview_text(report);
   gtk_text_buffer_set_text(buffer, text, -1);
   g_free(text);
   if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->sql)))
      gtk_label_set_text(GTK_LABEL(report->status),
         "WARNING: SQL entries are included verbatim; review them manually. Changing options resets log edits.");
   else
      gtk_label_set_text(GTK_LABEL(report->status),
         "Best-effort redaction only. Review log and screenshot before sharing. Changing options resets edits.");
}
static void rr_report_redact_selection(GtkButton *button, gpointer user) {
   (void)button;
   RRReport *report = user;
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(report->preview));
   GtkTextIter start, end;
   if (!gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) {
      gtk_label_set_text(GTK_LABEL(report->status), "Select the text to redact first.");
      return;
   }
   gtk_text_buffer_delete(buffer, &start, &end);
   gtk_text_buffer_insert(buffer, &start, "$REDACTED", -1);
}
static void rr_report_remove_lines(GtkButton *button, gpointer user) {
   (void)button;
   RRReport *report = user;
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(report->preview));
   GtkTextIter start, end;
   if (!gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) {
      gtk_label_set_text(GTK_LABEL(report->status), "Select one or more log lines to remove.");
      return;
   }
   gtk_text_iter_set_line_offset(&start, 0);
   if (gtk_text_iter_get_line_offset(&end) != 0 && !gtk_text_iter_forward_line(&end))
      gtk_text_iter_forward_to_line_end(&end);
   gtk_text_buffer_delete(buffer, &start, &end);
}
static void rr_report_reload(GtkButton *button, gpointer user) {
   (void)button;
   RRReport *report = user;
   g_free(report->original);
   report->original = gtk_bug_report_log_snapshot();
   rr_report_preview_reset(NULL, report);
}
static void rr_report_closed(GtkWidget *widget, gpointer user) {
   (void)widget;
   RRReport *report = user;
   if (rr_report == report) rr_report = NULL;
   if (report->editor) gtk_widget_destroy(report->editor);
   g_free(report->original);
   g_free(report);
}
static void rr_report_alert(RRReport *report, GtkMessageType type, const char *message) {
   GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(report->dialog), GTK_DIALOG_MODAL,
                                              type, GTK_BUTTONS_CLOSE, "%s", message);
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}
static gboolean rr_report_copy(const char *src, const char *dest) {
   if (!src || !dest) return FALSE;
   GFile *from = g_file_new_for_path(src), *to = g_file_new_for_path(dest);
   GError *error = NULL;
   gboolean ok = g_file_copy(from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, &error);
   if (!ok) Log(LOG_WARN, "gtk.bug-report", "Cannot stage screenshot: %s", error ? error->message : "unknown");
   g_clear_error(&error);
   g_object_unref(from);
   g_object_unref(to);
   return ok;
}

/* A child debugger cannot normally ptrace its parent with Yama enabled.
 * Authorize precisely the GDB PID; a separate watchdog survives the pause
 * when GDB attaches to this process. Never elevate privileges. */
static gboolean rr_report_gdb_snapshot(const gchar *recipe, const gchar *output) {
#ifndef __linux__
   (void)recipe;
   return g_file_set_contents(output, "GDB snapshots are supported on Linux only.\\n", -1, NULL);
#else
   gchar *gdb = g_find_program_in_path("gdb");
   if (!gdb)
      return g_file_set_contents(output,
         "GDB is not installed. Install gdb and matching -dbgsym packages for useful stacks.\\n",
         -1, NULL);
   gchar *file = g_build_filename("/usr/libexec/rustyrig/gdb", recipe, NULL);
   if (!g_file_test(file, G_FILE_TEST_IS_REGULAR)) {
      g_free(file);
      file = g_build_filename("gdb", recipe, NULL);
   }
   if (!g_file_test(file, G_FILE_TEST_IS_REGULAR)) {
      gboolean ok = g_file_set_contents(output, "GDB recipe not installed.\\n", -1, NULL);
      g_free(file);
      g_free(gdb);
      return ok;
   }
   int syncpipe[2];
   if (pipe(syncpipe) != 0) {
      g_free(file);
      g_free(gdb);
      return FALSE;
   }
   char target_pid[32];
   snprintf(target_pid, sizeof(target_pid), "%ld", (long)getpid());
   pid_t debugger = fork();
   if (debugger == 0) {
      close(syncpipe[1]);
      char ready = 0;
      if (read(syncpipe[0], &ready, 1) != 1 || ready != 'R') _exit(125);
      close(syncpipe[0]);
      int out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (out < 0) _exit(126);
      dup2(out, STDOUT_FILENO);
      dup2(out, STDERR_FILENO);
      close(out);
      execl(gdb, gdb, "-q", "-nx", "-nh", "-batch",
            "-iex", "set auto-load off", "-p",
            target_pid, "-x", file, (char *)NULL);
      _exit(127);
   }
   close(syncpipe[0]);
   if (debugger < 0) {
      close(syncpipe[1]);
      g_free(file);
      g_free(gdb);
      return FALSE;
   }
   gboolean permitted = (prctl(PR_SET_PTRACER, (unsigned long)debugger, 0, 0, 0) == 0);
   if (permitted) {
      /* A sibling watchdog is not stopped by debugger attachment. */
      pid_t watchdog = fork();
      if (watchdog == 0) {
         close(syncpipe[1]);
         sleep(8);
         kill(debugger, SIGKILL);
         _exit(0);
      }
      if (watchdog < 0) {
         close(syncpipe[1]);
         waitpid(debugger, NULL, 0);
         prctl(PR_SET_PTRACER, 0, 0, 0, 0);
         g_file_set_contents(output, "Unable to create debugger timeout watchdog.\\n", -1, NULL);
         g_free(file);
         g_free(gdb);
         return TRUE;
      }
      (void)write(syncpipe[1], "R", 1);
      close(syncpipe[1]);
      int status = 0;
      pid_t waited;
      do {
         waited = waitpid(debugger, &status, 0);
      } while (waited < 0 && errno == EINTR);
      prctl(PR_SET_PTRACER, 0, 0, 0, 0);
      if (watchdog > 0) {
         kill(watchdog, SIGTERM);
         waitpid(watchdog, NULL, 0);
      }
   } else {
      close(syncpipe[1]);
      waitpid(debugger, NULL, 0);
      g_file_set_contents(output,
          "Unable to authorize debugger (PR_SET_PTRACER); check ptrace policy.\\n", -1, NULL);
   }
   g_free(file);
   g_free(gdb);
   return TRUE;
#endif
}

static void rr_report_save(GtkButton *button, gpointer user) {
   (void)button;
   RRReport *report = user;
   if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->sql))) {
      GtkWidget *warning = gtk_message_dialog_new(GTK_WINDOW(report->dialog), GTK_DIALOG_MODAL,
         GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL,
         "SQL logs are not automatically redacted.");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(warning),
         "SQL statements may include credentials or private data. Continue only after reviewing and editing the log.");
      gint response = gtk_dialog_run(GTK_DIALOG(warning));
      gtk_widget_destroy(warning);
      if (response != GTK_RESPONSE_OK) return;
   }
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(report->preview));
   GtkTextIter start, end;
   gtk_text_buffer_get_bounds(buffer, &start, &end);
   gchar *log = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
   buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(report->details));
   gtk_text_buffer_get_bounds(buffer, &start, &end);
   gchar *description = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
   GDateTime *date = g_date_time_new_now_local();
   gchar *stamp = g_date_time_format(date, "%Y-%m-%d %H-%M-%S");
   gchar *filename = g_strdup_printf("%s rrclient %s.tgz", stamp, RR_CLIENT_VERSION);
   gchar *archive = rr_report_path("bug-reports", filename);
   for (guint attempt = 1; archive && g_file_test(archive, G_FILE_TEST_EXISTS) && attempt < 1000; attempt++) {
      g_free(archive);
      g_free(filename);
      filename = g_strdup_printf("%s rrclient %s %03u.tgz", stamp, RR_CLIENT_VERSION, attempt);
      archive = rr_report_path("bug-reports", filename);
   }
   gchar *staging = g_dir_make_tmp("rustyrig-bug-report-XXXXXX", NULL);
   gchar *logs = staging ? g_build_filename(staging, "reviewed-log.csv", NULL) : NULL;
   gchar *details = staging ? g_build_filename(staging, "report.txt", NULL) : NULL;
   gchar *image = staging ? g_build_filename(staging, "screenshot.png", NULL) : NULL;
   gchar *screenshot = NULL;
   gchar *trace = staging ? g_build_filename(staging, "gdb-diagnostics.txt", NULL) : NULL;
   const gchar *recipe = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->gdb_detailed)) ? "support-detailed.gdb" :
                         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->gdb_threads)) ? "support-threads.gdb" :
                         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->gdb_libraries)) ? "support-libraries.gdb" : NULL;
   gboolean include_trace = recipe != NULL;
   gboolean include_image = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->screenshot));
   gboolean ok = archive && staging && logs && details;
   if (ok) {
      gchar *metadata = g_strdup_printf("RustyRig client bug report\nVersion: %s\nCreated: %s\nRedaction disabled: %s\nSQL log entries included: %s\nScreenshot included: %s\n\n%s\n",
         RR_CLIENT_VERSION, stamp,
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->disable_redaction)) ? "yes" : "no",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(report->sql)) ? "yes" : "no",
         include_image ? "yes" : "no", description);
      ok = g_file_set_contents(logs, log, -1, NULL) &&
           g_file_set_contents(details, metadata, -1, NULL);
      g_free(metadata);
   }
   if (ok && include_trace) {
      if (!rr_report_gdb_snapshot(recipe, trace))
         g_file_set_contents(trace, "Failed to collect GDB diagnostics.\\n", -1, NULL);
   }
   if (ok && include_image) {
      screenshot = rr_report_main_screenshot();
      ok = screenshot && rr_report_copy(screenshot, image);
   }
   if (ok) {
      /* g_spawn_sync takes gchar **: keep literal arguments in mutable
       * local arrays rather than discarding string-literal constness. */
      gchar command[] = "tar", flags[] = "-czf", directory[] = "-C";
      gchar report_name[] = "report.txt", log_name[] = "reviewed-log.csv";
      gchar image_name[] = "screenshot.png", trace_name[] = "gdb-diagnostics.txt";
      gchar *argv[] = {command, flags, archive, directory, staging,
                       report_name, log_name, NULL, NULL, NULL};
      guint arg = 7;
      if (include_image) argv[arg++] = image_name;
      if (include_trace) argv[arg++] = trace_name;
      gint status = -1;
      GError *error = NULL;
      ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                        NULL, NULL, &status, &error) &&
           g_spawn_check_wait_status(status, &error);
      if (!ok) {
         Log(LOG_WARN, "gtk.bug-report", "Archive creation failed: %s", error ? error->message : "tar exited unsuccessfully");
         g_clear_error(&error);
         g_remove(archive);
      }
   }
   if (ok) {
      Log(LOG_INFO, "gtk.bug-report", "Saved reviewed bug-report archive: %s", archive);
      gchar *msg = g_strdup_printf("Bug report saved:\n%s\n\nReview this archive before sharing it.", archive);
      rr_report_alert(report, GTK_MESSAGE_INFO, msg);
      g_free(msg);
   } else {
      rr_report_alert(report, GTK_MESSAGE_ERROR,
         "Unable to save the bug report. Check the gtk.bug-report log for details.");
   }
   if (logs) g_remove(logs);
   if (details) g_remove(details);
   if (image) g_remove(image);
   if (trace) g_remove(trace);
   if (staging) g_rmdir(staging);
   g_free(screenshot);
   g_free(logs);
   g_free(details);
   g_free(image);
   g_free(trace);
   g_free(staging);
   g_free(archive);
   g_free(filename);
   g_free(stamp);
   g_date_time_unref(date);
   g_free(description);
   g_free(log);
}
static void rr_report_open_editor(GtkButton *button, gpointer user) {
   (void)button;
   RRReport *report = user;
   if (report->editor) {
      gtk_widget_show_all(report->editor);
      gtk_window_present(GTK_WINDOW(report->editor));
   }
}
void rr_gtk_bug_report_open(GtkWidget *item, gpointer unused) {
   (void)item;
   (void)unused;
   if (rr_report) {
      gtk_window_present(GTK_WINDOW(rr_report->dialog));
      return;
   }
   RRReport *report = g_new0(RRReport, 1);
   rr_report = report;
   report->original = gtk_bug_report_log_snapshot();
   report->dialog = gtk_dialog_new_with_buttons("RustyRig Bug Report",
      GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL,
      GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, NULL);
   gtk_window_set_default_size(GTK_WINDOW(report->dialog), 570, 445);
   GtkWidget *body = gtk_dialog_get_content_area(GTK_DIALOG(report->dialog));
   gtk_container_set_border_width(GTK_CONTAINER(body), 10);
   gtk_box_set_spacing(GTK_BOX(body), 6);
   GtkWidget *intro = gtk_label_new(
      "The report stays on this computer until you choose to share it. Review all log lines and the screenshot for private information.");
   gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
   gtk_label_set_xalign(GTK_LABEL(intro), 0);
   gtk_box_pack_start(GTK_BOX(body), intro, FALSE, FALSE, 0);
   report->screenshot = gtk_check_button_new_with_label("Include main client screenshot (may show private chat or station information)");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(report->screenshot), TRUE);
   report->disable_redaction = gtk_check_button_new_with_label("Disable automatic log redaction (unsafe; default off)");
   report->sql = gtk_check_button_new_with_label("Include SQL log lines (not automatically redacted; default off)");
   gtk_box_pack_start(GTK_BOX(body), report->screenshot, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(body), report->disable_redaction, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(body), report->sql, FALSE, FALSE, 0);
   GtkWidget *gdb_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
   gtk_box_pack_start(GTK_BOX(body), gdb_box, FALSE, FALSE, 0);
   gchar *gdb_binary = g_find_program_in_path("gdb");
   GtkWidget *gdb_label = gtk_label_new(gdb_binary ?
      "Optional GDB diagnostics (briefly pauses the client; examine output before sharing):" :
      "GDB missing: install gdb and matching -dbgsym packages for stack traces.");
   gtk_label_set_xalign(GTK_LABEL(gdb_label), 0);
   gtk_label_set_line_wrap(GTK_LABEL(gdb_label), TRUE);
   gtk_box_pack_start(GTK_BOX(gdb_box), gdb_label, FALSE, FALSE, 0);
   report->gdb_threads = gtk_radio_button_new_with_label(NULL, "No GDB diagnostics (default)");
   GSList *group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(report->gdb_threads));
   GtkWidget *none = report->gdb_threads;
   report->gdb_threads = gtk_radio_button_new_with_label(group, "All-thread backtraces");
   group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(report->gdb_threads));
   report->gdb_detailed = gtk_radio_button_new_with_label(group, "Detailed stacks (may contain secrets)");
   group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(report->gdb_detailed));
   report->gdb_libraries = gtk_radio_button_new_with_label(group, "Thread and shared library inventory");
   gtk_box_pack_start(GTK_BOX(gdb_box), none, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(gdb_box), report->gdb_threads, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(gdb_box), report->gdb_detailed, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(gdb_box), report->gdb_libraries, FALSE, FALSE, 0);
   gtk_widget_set_sensitive(gdb_box, gdb_binary != NULL);
   g_free(gdb_binary);
   GtkWidget *label = gtk_label_new("Describe what happened and how to reproduce it:");
   gtk_label_set_xalign(GTK_LABEL(label), 0);
   gtk_box_pack_start(GTK_BOX(body), label, FALSE, FALSE, 0);
   report->details = gtk_text_view_new();
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(report->details), GTK_WRAP_WORD_CHAR);
   GtkWidget *description_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_widget_set_size_request(description_scroll, -1, 85);
   gtk_container_add(GTK_CONTAINER(description_scroll), report->details);
   gtk_box_pack_start(GTK_BOX(body), description_scroll, FALSE, FALSE, 0);
   GtkWidget *edit = gtk_button_new_with_label("Edit Report");
   gtk_widget_set_tooltip_text(edit, "Open the complete log in a separate resizable editor with redact/remove tools");
   gtk_box_pack_start(GTK_BOX(body), edit, FALSE, FALSE, 0);
   report->editor = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   gtk_window_set_title(GTK_WINDOW(report->editor), "RustyRig - Edit Bug Report");
   gtk_window_set_default_size(GTK_WINDOW(report->editor), 960, 650);
   gtk_window_set_transient_for(GTK_WINDOW(report->editor), GTK_WINDOW(report->dialog));
   g_signal_connect(report->editor, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);
   GtkWidget *editor_body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
   gtk_container_set_border_width(GTK_CONTAINER(editor_body), 8);
   gtk_container_add(GTK_CONTAINER(report->editor), editor_body);
   GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   label = gtk_label_new("Review / edit / delete retained log lines:");
   gtk_label_set_xalign(GTK_LABEL(label), 0);
   gtk_box_pack_start(GTK_BOX(toolbar), label, TRUE, TRUE, 0);
   GtkWidget *reload = gtk_button_new_with_label("Reload preview");
   gtk_widget_set_tooltip_text(reload, "Discard edits and load the current log buffer");
   gtk_box_pack_end(GTK_BOX(toolbar), reload, FALSE, FALSE, 0);
   GtkWidget *redact = gtk_button_new_with_label("Redact selection");
   GtkWidget *remove = gtk_button_new_with_label("Remove selected lines");
   gtk_widget_set_tooltip_text(redact, "Replace selected text with $REDACTED");
   gtk_widget_set_tooltip_text(remove, "Delete all log lines touched by the selection");
   gtk_box_pack_end(GTK_BOX(toolbar), remove, FALSE, FALSE, 0);
   gtk_box_pack_end(GTK_BOX(toolbar), redact, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(editor_body), toolbar, FALSE, FALSE, 0);
   report->preview = gtk_text_view_new();
   gtk_text_view_set_monospace(GTK_TEXT_VIEW(report->preview), TRUE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(report->preview), GTK_WRAP_NONE);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_container_add(GTK_CONTAINER(scroll), report->preview);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(editor_body), scroll, TRUE, TRUE, 0);
   report->status = gtk_label_new("");
   gtk_label_set_line_wrap(GTK_LABEL(report->status), TRUE);
   gtk_label_set_xalign(GTK_LABEL(report->status), 0);
   gtk_box_pack_start(GTK_BOX(editor_body), report->status, FALSE, FALSE, 0);
   GtkWidget *save = gtk_button_new_with_label("Save bug report (.tgz)");
   gtk_box_pack_start(GTK_BOX(body), save, FALSE, FALSE, 0);
   g_signal_connect(edit, "clicked", G_CALLBACK(rr_report_open_editor), report);
   g_signal_connect(redact, "clicked", G_CALLBACK(rr_report_redact_selection), report);
   g_signal_connect(remove, "clicked", G_CALLBACK(rr_report_remove_lines), report);
   g_signal_connect(reload, "clicked", G_CALLBACK(rr_report_reload), report);
   g_signal_connect(report->sql, "toggled", G_CALLBACK(rr_report_preview_reset), report);
   g_signal_connect(report->disable_redaction, "toggled", G_CALLBACK(rr_report_preview_reset), report);
   g_signal_connect(save, "clicked", G_CALLBACK(rr_report_save), report);
   g_signal_connect(report->dialog, "response", G_CALLBACK(gtk_widget_destroy), NULL);
   g_signal_connect(report->dialog, "destroy", G_CALLBACK(rr_report_closed), report);
   rr_report_preview_reset(NULL, report);
   gtk_widget_show_all(report->dialog);
}
void rr_gtk_bug_report_screenshot(GtkWidget *widget, gpointer data) {
   (void)widget;
   (void)data;
   gchar *path = rr_report_main_screenshot();
   if (path) {
      Log(LOG_INFO, "gtk.bug-report", "Standalone screenshot saved: %s", path);
      g_free(path);
   }
}
#endif
