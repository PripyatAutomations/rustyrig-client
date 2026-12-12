/* SPDX-License-Identifier: GPL-2.0-only
 * Windows bridge worker: inherit only the four allowed WinSock handles.
 * Do not map sockets into UCRT fd 3/4/5/6: SOCKET != CRT descriptor.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include <glib.h>
#include <librustyaxe/subproc.h>
#include <librustyaxe/net.win32.h>

bool rr_local_bridge_spawn_win32(subproc_t *process, const char *program, const char *config,
                                 const int child_sockets[4]) {
   if (!process || !program || !config || !child_sockets || process->pid > 0)
      return false;
   for (int i = 0; i < 4; i++)
      if (child_sockets[i] < 0 || !SetHandleInformation((HANDLE)(uintptr_t)child_sockets[i],
                HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
         return false;

   SECURITY_ATTRIBUTES sa = {.nLength = sizeof(sa), .bInheritHandle = TRUE};
   HANDLE input = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
   /* Keep worker diagnostics out of a visible console, but do not discard
    * early DLL/config errors. All children append to the same user log. */
   char log_path[MAX_PATH] = {0};
   const char *local = getenv("LOCALAPPDATA");
   if (local && strlen(local) + 50 < sizeof(log_path)) {
      snprintf(log_path, sizeof(log_path), "%s\\RustyRig\\logs\\rrbridge.log", local);
   }
   HANDLE output = log_path[0] ? CreateFileA(log_path, FILE_APPEND_DATA,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
   if (output == INVALID_HANDLE_VALUE)
      output = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
   if (input == INVALID_HANDLE_VALUE || output == INVALID_HANDLE_VALUE) goto failed;
   HANDLE inherited[6] = {
      (HANDLE)(uintptr_t)child_sockets[0], (HANDLE)(uintptr_t)child_sockets[1],
      (HANDLE)(uintptr_t)child_sockets[2], (HANDLE)(uintptr_t)child_sockets[3],
      input, output
   };
   SIZE_T bytes = 0;
   InitializeProcThreadAttributeList(NULL, 1, 0, &bytes);
   LPPROC_THREAD_ATTRIBUTE_LIST attrs = g_malloc0(bytes);
   if (!InitializeProcThreadAttributeList(attrs, 1, 0, &bytes)) {
      g_free(attrs);
      goto failed;
   }
   if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  inherited, sizeof(inherited), NULL, NULL)) {
      DeleteProcThreadAttributeList(attrs);
      g_free(attrs);
      goto failed;
   }
   /* g_shell_quote is POSIX-only. The config path is created by our own
    * temporary-file API, but it may contain spaces on Windows. */
   GString *command = g_string_new(NULL);
   g_string_append_printf(command, "\"%s\" --config \"", program);
   for (const char *p = config; *p; p++) {
      if (*p == '\\' || *p == '"') g_string_append_c(command, '\\');
      g_string_append_c(command, *p);
   }
   g_string_append(command, "\" --bridge local --win-sockets");
   for (int i = 0; i < 4; i++)
      g_string_append_printf(command, " %u", (unsigned)child_sockets[i]);

   STARTUPINFOEXA si = {0};
   si.StartupInfo.cb = sizeof(si);
   si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
   si.StartupInfo.hStdInput = input;
   si.StartupInfo.hStdOutput = output;
   si.StartupInfo.hStdError = output;
   si.lpAttributeList = attrs;
   PROCESS_INFORMATION pi = {0};
   BOOL ok = CreateProcessA(program, command->str, NULL, NULL, TRUE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                             NULL, NULL, &si.StartupInfo, &pi);
   g_string_free(command, TRUE);
   DeleteProcThreadAttributeList(attrs);
   g_free(attrs);
   if (ok) {
      CloseHandle(pi.hThread);
      process->pid = (pid_t)pi.dwProcessId;
      process->native_handle = pi.hProcess;
      process->running = true;
      process->input = process->output = NULL;
      process->error_fd = -1;
   }
   if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
   if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
   for (int i = 0; i < 4; i++)
      SetHandleInformation((HANDLE)(uintptr_t)child_sockets[i], HANDLE_FLAG_INHERIT, 0);
   if (!ok) errno = EIO;
   return ok != FALSE;
failed:
   if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
   if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
   for (int i = 0; i < 4; i++)
      SetHandleInformation((HANDLE)(uintptr_t)child_sockets[i], HANDLE_FLAG_INHERIT, 0);
   errno = EIO;
   return false;
}
#endif
