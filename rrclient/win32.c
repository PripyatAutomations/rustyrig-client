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

#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/ui.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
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
