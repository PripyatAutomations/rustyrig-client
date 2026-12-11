/* SPDX-License-Identifier: MIT
 * Native Win64 GTK-only build. The Unix terminal backend requires POSIX
 * termios, controlling tty and curses. Keep the core's historic optional
 * terminal hooks link-compatible without starting a fake terminal UI.
 * The main program MUST refuse TUI fallback on Windows.
 *
 * No GUI/remote-audio functions are implemented here: this only provides
 * unavailable terminal entry points. Gtk3 has its own real frontend DLL.
 */
#ifdef _WIN32
#include <librustyui/tui.h>
#include <librustyui/tui.workspace.h>
#include <librustyui/form.h>
#include <librustyui/canvas.h>
#include <librustyui/theme.h>
#include <librustyaxe/dict.h>
#include <windows.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool tui_is_enabled = false, tui_over_ssh = false;
int tui_redraw_defer_count = 0;
char input_buf[TUI_INPUTLEN];
int tui_input_len = 0, tui_cursor_pos = 0;
bool (*tui_input_blocked_cb)(const char *) = NULL;
bool (*tui_readline_cb)(const char *) = NULL;

/* Security-sensitive wipe should never optimize away on the UCRT backend. */
void explicit_bzero(void *bytes, size_t length) {
   if (bytes && length) SecureZeroMemory(bytes, length);
}

bool tui_init(void) { return false; }
bool tui_fini(void) { return true; }
bool tui_set_rl_cb(bool (*cb)(int, char **)) { (void)cb; return false; }
void tui_set_key_dispatcher(tui_key_dispatcher_t cb, void *data) { (void)cb; (void)data; }
bool tui_update_status(tui_window_t *w, const char *fmt, ...) { (void)w; (void)fmt; return false; }
void tui_redraw_screen(void) {}
void tui_redraw_request(void) {}
bool tui_redraw_if_pending(void) { return false; }
void tui_redraw_topline(void) {}
void tui_redraw_statusline(void) {}
void tui_redraw_clock(void) {}
void tui_render_lock(void) {}
void tui_render_unlock(void) {}
void tui_set_topline_renderer(char *(*cb)(tui_window_t *)) { (void)cb; }
void tui_set_prompt_renderer(const char *(*cb)(tui_window_t *)) { (void)cb; }
bool tui_is_over_ssh(void) { return false; }
void tui_redraw_defer(void) { ++tui_redraw_defer_count; }
void tui_redraw_flush(void) { tui_redraw_defer_count = 0; }
bool tui_register_completion_provider(tui_completion_provider_t cb) { (void)cb; return false; }
bool tui_unregister_completion_provider(tui_completion_provider_t cb) { (void)cb; return false; }
void tui_set_completion_handler(bool (*cb)(tui_window_t *)) { (void)cb; }
void tui_set_completion_describer(tui_completion_describer_t cb) { (void)cb; }
void completion_free(char **matches) {
   if (!matches) return;
   for (size_t i = 0; matches[i]; i++) free(matches[i]);
   free(matches);
}
int tui_rows(void) { return 0; }
int tui_cols(void) { return 0; }
void tui_print(tui_window_t *win, const char *fmt, ...) { (void)win; (void)fmt; }
void tui_vprint(tui_window_t *win, const char *fmt, va_list ap) { (void)win; (void)fmt; (void)ap; }
void tui_set_shared_input_history(bool shared) { (void)shared; }

tui_window_t *tui_window_find(const char *title) { (void)title; return NULL; }
tui_window_t *tui_window_create(const char *title) { (void)title; return NULL; }
tui_window_t *tui_active_window(void) { return NULL; }
tui_window_t *tui_window_focus_id(int id) { (void)id; return NULL; }
tui_window_t *tui_window_focus(const char *title) { (void)title; return NULL; }
bool tui_window_destroy(tui_window_t *win) { (void)win; return false; }
bool tui_clear_scrollback(tui_window_t *win) { (void)win; return false; }

bool rrui_tui_open(rrui_form_t *form) { (void)form; return false; }
void rrui_tui_close(rrui_form_t *form) { (void)form; }
bool rrui_tui_modal_active(void) { return false; }
bool rrui_tui_tab_attach(tui_window_t *win, rrui_form_t *form) { (void)win; (void)form; return false; }
void rrui_tui_tab_detach(tui_window_t *win) { (void)win; }
bool rrui_tui_panel_open(rrui_form_t *form, rrui_rect_t at) { (void)form; (void)at; return false; }
bool rrui_tui_panel_focused(const rrui_form_t *form) { (void)form; return false; }
bool rrui_tui_tile_open(rrui_form_t *form, int height, int weight) {
   (void)form; (void)height; (void)weight; return false;
}
void rrui_tui_tile_width(int width) { (void)width; }
int rrui_tui_tile_width_get(void) { return 0; }
int rrui_tui_tile_weight_get(const rrui_form_t *form) { (void)form; return 0; }
void rrui_tui_tile_weight_set(rrui_form_t *form, int weight) { (void)form; (void)weight; }
void rrui_tui_tile_visible(rrui_form_t *form, bool visible) { (void)form; (void)visible; }
void rrui_tui_sidebar_policy(rrui_tui_sidebar_policy_fn cb) { (void)cb; }
void rrui_tui_theme_set(const rrui_theme_t *theme) { (void)theme; }
void rrui_canvas_draw(const rrui_canvas_t *canvas, int row, int col) {
   (void)canvas; (void)row; (void)col;
}

/* This formatting helper is used in TUI-only display code. Return owned
 * text rather than NULL so an accidentally invoked formatter stays safe. */
char *tui_render_string(dict *values, const char *title, const char *fmt, ...) {
   (void)values; (void)title;
   if (!fmt) return g_strdup("");
   va_list ap;
   va_start(ap, fmt);
   char *result = g_strdup_vprintf(fmt, ap);
   va_end(ap);
   return result;
}
#endif
