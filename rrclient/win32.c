//
// rrclient/win32.c
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#include <stdbool.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/ui.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
/* Native GUI launch: make the installed resources available without cmd.exe
 * or an MSYS2 shell, regardless of Explorer's working directory. */
void rrclient_windows_gui_startup(void) {
   char exe[32768];
   DWORD len = GetModuleFileNameA(NULL, exe, sizeof(exe));
   if (!len || len >= sizeof(exe)) return;
   char *slash = strrchr(exe, '\\');
   if (!slash) return;
   *slash = '\0'; /* ...\\bin */
   char *bin = _strdup(exe);
   if (!bin) return;
   slash = strrchr(exe, '\\');
   if (!slash) {
      free(bin);
      return;
   }
   *slash = '\0'; /* installation root */
   SetCurrentDirectoryA(exe);

   const char *original_path = getenv("PATH");
   size_t plen = strlen(bin) + (original_path ? strlen(original_path) : 0) + 2;
   char *path = malloc(plen);
   if (path) {
      snprintf(path, plen, "%s;%s", bin, original_path ? original_path : "");
      _putenv_s("PATH", path);
      free(path);
   }
   size_t rootlen = strlen(exe);
   char *value = malloc(rootlen + 128);
   if (value) {
      snprintf(value, rootlen + 128, "%s\\lib\\gstreamer-1.0", exe);
      _putenv_s("GST_PLUGIN_SYSTEM_PATH_1_0", value);
      snprintf(value, rootlen + 128, "%s\\libexec\\gstreamer-1.0\\gst-plugin-scanner.exe", exe);
      _putenv_s("GST_PLUGIN_SCANNER", value);
      snprintf(value, rootlen + 128, "%s\\share\\glib-2.0\\schemas", exe);
      _putenv_s("GSETTINGS_SCHEMA_DIR", value);
      /* GTK3's theme loader needs the relocatable installation data root.
       * Set these before gtk_init(); otherwise the preference changes but
       * GTK falls back to the unthemed/Adwaita appearance. */
      _putenv_s("GTK_DATA_PREFIX", exe);
      snprintf(value, rootlen + 128, "%s\\share", exe);
      _putenv_s("XDG_DATA_DIRS", value);
      /* Native libcurl/OpenSSL was built with an MSYS2-specific CA path.
       * The installer places the same trusted CA bundle under our data
       * directory. Do not override an administrator-provided CA choice. */
      snprintf(value, rootlen + 128, "%s\\share\\ca-certificates\\ca-bundle.crt", exe);
      if (GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES) {
         if (!getenv("SSL_CERT_FILE")) _putenv_s("SSL_CERT_FILE", value);
         if (!getenv("CURL_CA_BUNDLE")) _putenv_s("CURL_CA_BUNDLE", value);
      }
      free(value);
   }
   free(bin);

   /* Only the explicitly named debug launcher uses a visible console. */
   if (getenv("RUSTYRIG_DEBUG_CONSOLE")) {
      if (AttachConsole(ATTACH_PARENT_PROCESS)) {
         freopen("CONOUT$", "w", stdout);
         freopen("CONOUT$", "w", stderr);
      }
      return;
   }

   const char *local = getenv("LOCALAPPDATA");
   if (!local || !*local) return;
   size_t n = strlen(local) + 64;
   char *logs = malloc(n);
   if (!logs) return;
   snprintf(logs, n, "%s\\RustyRig", local);
   CreateDirectoryA(logs, NULL);
   snprintf(logs, n, "%s\\RustyRig\\logs", local);
   CreateDirectoryA(logs, NULL);
   snprintf(logs, n, "%s\\RustyRig\\logs\\client-console.log", local);
   freopen(logs, "a", stdout);
   freopen(logs, "a", stderr);
   free(logs);
}

void disable_console_quick_edit(void) {
   HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
   DWORD mode = 0;

   if (!GetConsoleMode(hStdin, &mode)) {
      return;
   }
   // Remove QuickEdit and Insert modes
   mode &= ~(ENABLE_QUICK_EDIT_MODE | ENABLE_INSERT_MODE);
   SetConsoleMode(hStdin, mode);
}

bool win32_init(void) {
   return false;
}

char *strndup(const char *s, size_t n) {
   if (!s || n < 0) {
      return NULL;
   }
   size_t len = strnlen(s, n);

   char *result = (char *)malloc(len + 1);

   if (!result) {
      return NULL;
   }
   memcpy(result, s, len);
   result[len] = '\0';

   return result;
}

char *strcasestr(const char *haystack, const char *needle) {
   if (!*needle) {
      return (char *)haystack;
   }

   if (!haystack) {
      return NULL;
   }

   for (; *haystack; haystack++) {
      const char *h = haystack;
      const char *n = needle;

      while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) {
         h++;
         n++;
      }

      if (!*n) {
         return (char *)haystack;
      }
   }

   return NULL;
}

bool is_windows_dark_mode(void) {
   DWORD value = 1;
   DWORD size = sizeof(DWORD);
   HKEY hKey;

   if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
      if (RegQueryValueExA(hKey, "AppsUseLightTheme", NULL, NULL, (LPBYTE)&value, &size) != ERROR_SUCCESS) {
         value = 1;
      }
      RegCloseKey(hKey);
   }

   return value == 0; // 0 means dark mode}
}

#endif // _WIN32
