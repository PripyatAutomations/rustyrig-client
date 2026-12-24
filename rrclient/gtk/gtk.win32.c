/* Native Windows GTK theme integration.
 * GTK dependencies belong exclusively to the dynamic frontend module. */
#ifdef _WIN32
#include <stdbool.h>
#include <gtk/gtk.h>
#include <gdk/gdkwin32.h>
#include <windows.h>
#include <dwmapi.h>
extern bool is_windows_dark_mode(void);

/* The portable distribution and NSIS installer carry original font faces
 * beside the application. Register them only for this process: no admin
 * rights, global font installation or cleanup of a user's fonts needed. */
void rr_gtk_win32_register_fonts(void) {
   WCHAR exe[32768];
   DWORD len = GetModuleFileNameW(NULL, exe, G_N_ELEMENTS(exe));
   if (!len || len >= G_N_ELEMENTS(exe)) {
      return;
   }
   gchar *path = g_utf16_to_utf8((const gunichar2 *)exe, len, NULL, NULL, NULL);
   if (!path) {
      return;
   }
   gchar *bin = g_path_get_dirname(path);
   gchar *root = g_path_get_dirname(bin);
   gchar *fonts = g_build_filename(root, "share", "rustyrig", "fonts", NULL);
   GDir *dir = g_dir_open(fonts, 0, NULL);
   if (dir) {
      const gchar *name;
      while ((name = g_dir_read_name(dir))) {
         if (!g_str_has_suffix(name, ".ttf")) {
            continue;
         }
         gchar *file = g_build_filename(fonts, name, NULL);
         gunichar2 *wide = g_utf8_to_utf16(file, -1, NULL, NULL, NULL);
         if (wide && !AddFontResourceExW((LPCWSTR)wide, FR_PRIVATE, NULL)) {
            g_warning("Unable to register bundled font: %s", file);
         }
         g_free(wide);
         g_free(file);
      }
      g_dir_close(dir);
   }
   g_free(fonts);
   g_free(root);
   g_free(bin);
   g_free(path);
}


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
