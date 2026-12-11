/* Native Windows GTK theme integration.
 * GTK dependencies belong exclusively to the dynamic frontend module. */
#ifdef _WIN32
#include <stdbool.h>
#include <gtk/gtk.h>
#include <gdk/gdkwin32.h>
#include <windows.h>
#include <dwmapi.h>
extern bool is_windows_dark_mode(void);

void enable_windows_dark_mode_for_gtk_window(GtkWidget *window) {
   if (!window) {
      return;
   }

   if (!gtk_widget_get_realized(window)) {
      return;
   }
   HWND hwnd = GDK_WINDOW_HWND(gtk_widget_get_window(window));

   if (!hwnd) {
      return;
   }
   BOOL use_dark = TRUE;
   // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 or 19 depending on build
   int attr = 20;
   HRESULT hr = DwmSetWindowAttribute(hwnd, attr, &use_dark, sizeof(use_dark));

   if (FAILED(hr)) {
      // Try fallback for older builds
      attr = 19;
      DwmSetWindowAttribute(hwnd, attr, &use_dark, sizeof(use_dark));
   }
}

// Ensure windows dark mode
void win32_check_darkmode(void) {
   if (is_windows_dark_mode()) {
      GtkSettings *settings = gtk_settings_get_default();
      g_object_set(settings, "gtk-theme-name", "Windows10-Dark", "gtk-application-prefer-dark-theme", TRUE, NULL);
   } else {
      GtkSettings *settings = gtk_settings_get_default();
      g_object_set(settings, "gtk-theme-name", "Windows10", "gtk-application-prefer-dark-theme", FALSE, NULL);
   }
}

#endif
