/* Headless capture backend for the ANSI contract at the TUI draw boundary.
 * Production RustyUI uses ncurses to render cells; redirecting stdout alone
 * no longer captures its output. This mock captures the *real TUI drawing*
 * operations without requiring a controlling terminal in CI. */
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static unsigned renderer_shutdowns;
unsigned rrclient_test_renderer_shutdowns(void) {
   return renderer_shutdowns;
}
bool rrui_render_init(void) {
   return true;
}
void rrui_render_restore_shell(void) {
}
bool rrui_render_curses(void) {
   return false;
}
void rrui_render_resize(int rows, int cols) {
   (void)rows;
   (void)cols;
}
void rrui_render_begin(void) {
}
void rrui_render_end(void) {
   fflush(stdout);
}
void rrui_render_flush(void) {
   fflush(stdout);
}
void rrui_render_fini(void) {
   renderer_shutdowns++;
}
void rrui_render_write(const char *text, size_t length) {
   if (text) {
      fwrite(text, 1, length, stdout);
   }
}
void rrui_render_printf(const char *format, ...) {
   va_list args;
   va_start(args, format);
   vfprintf(stdout, format, args);
   va_end(args);
}
void rrui_render_char(int ch) {
   fputc(ch, stdout);
}
