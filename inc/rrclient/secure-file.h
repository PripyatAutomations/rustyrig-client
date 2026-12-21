/* SPDX-License-Identifier: GPL-2.0-only
 * Secure file access shared by the client, GTK and TUI.
 * Windows reparse points are never silently accepted as O_NOFOLLOW.
 */
#ifndef RRCLIENT_SECURE_FILE_H
#define RRCLIENT_SECURE_FILE_H
#include <stdbool.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <io.h>
#include <stdint.h>
#include <wchar.h>
#include <glib.h>

/* Get the caller SID without assuming an interactive Explorer session. */
static inline TOKEN_USER *rr_win_current_user(void) {
   HANDLE token = NULL;
   DWORD bytes = 0;
   if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return NULL;
   GetTokenInformation(token, TokenUser, NULL, 0, &bytes);
   TOKEN_USER *user = bytes ? g_malloc0(bytes) : NULL;
   if (!user || !GetTokenInformation(token, TokenUser, user, bytes, &bytes)) {
      g_free(user);
      user = NULL;
   }
   CloseHandle(token);
   return user;
}
static inline bool rr_win_approved_sid(PSID sid, PSID owner) {
   if (EqualSid(sid, owner)) return true;
   struct { WELL_KNOWN_SID_TYPE type; } trusted[] = {
      {WinLocalSystemSid}, {WinBuiltinAdministratorsSid}, {WinCreatorOwnerSid}
   };
   for (unsigned i = 0; i < sizeof(trusted)/sizeof(trusted[0]); i++) {
      BYTE buffer[SECURITY_MAX_SID_SIZE];
      DWORD size = sizeof(buffer);
      if (CreateWellKnownSid(trusted[i].type, NULL, buffer, &size) && EqualSid(sid, buffer))
         return true;
   }
   return false;
}
static inline bool rr_win_private_acl(const gunichar2 *path) {
   TOKEN_USER *user = rr_win_current_user();
   PSECURITY_DESCRIPTOR desc = NULL;
   PSID owner = NULL;
   PACL dacl = NULL;
   bool safe = false;
   if (!user) return false;
   DWORD status = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
                 OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                 &owner, NULL, &dacl, NULL, &desc);
   if (status != ERROR_SUCCESS || !owner || !EqualSid(owner, user->User.Sid) || !dacl)
      goto done;
   safe = true;
   for (DWORD i = 0; i < dacl->AceCount; ++i) {
      void *raw = NULL;
      if (!GetAce(dacl, i, &raw)) {
         safe = false;
         break;
      }
      ACE_HEADER *header = raw;
      if (header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
      if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
         safe = false;
         break;
      }
      ACCESS_ALLOWED_ACE *ace = raw;
      PSID sid = (PSID)&ace->SidStart;
      if (!rr_win_approved_sid(sid, user->User.Sid) &&
          (ace->Mask & (GENERIC_ALL | GENERIC_READ | GENERIC_WRITE |
                        FILE_READ_DATA | FILE_LIST_DIRECTORY | FILE_WRITE_DATA |
                        FILE_APPEND_DATA | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY |
                        FILE_GENERIC_READ | FILE_GENERIC_WRITE |
                        WRITE_DAC | WRITE_OWNER | DELETE))) {
         safe = false;
         break;
      }
   }
done:
   if (desc) LocalFree(desc);
   g_free(user);
   if (!safe) errno = EACCES;
   return safe;
}
static inline bool rr_win_private_path(const char *path, bool directory) {
   if (!path) {
      errno = EINVAL;
      return false;
   }
   gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
   if (!wide) {
      errno = EINVAL;
      return false;
   }
   DWORD attr = GetFileAttributesW((LPCWSTR)wide);
   if (attr == INVALID_FILE_ATTRIBUTES) {
      DWORD error = GetLastError();
      g_free(wide);
      errno = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
      return false;
   }
   bool valid = !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
                !!(attr & FILE_ATTRIBUTE_DIRECTORY) == directory &&
                rr_win_private_acl(wide);
   g_free(wide);
   if (!valid) errno = EACCES;
   return valid;
}
static inline bool rr_secure_file_private(const char *path) {
   return rr_win_private_path(path, false);
}
static inline bool rr_secure_dir_private(const char *path) {
   return rr_win_private_path(path, true);
}
/* Create a protected DACL for newly-created secrets, not a guess based on
 * Unix 0600, which the Windows CRT and FAT/NTFS do not implement. */
static inline PSECURITY_DESCRIPTOR rr_win_new_file_security(void) {
   TOKEN_USER *user = rr_win_current_user();
   if (!user) return NULL;
   LPWSTR sid_string = NULL;
   PSECURITY_DESCRIPTOR desc = NULL;
   if (ConvertSidToStringSidW(user->User.Sid, &sid_string)) {
      wchar_t sddl[512];
      int n = swprintf(sddl, sizeof(sddl)/sizeof(sddl[0]),
                       L"D:P(A;;FA;;;%ls)(A;;FA;;;SY)(A;;FA;;;BA)", sid_string);
      if (n > 0 && (size_t)n < sizeof(sddl)/sizeof(sddl[0])) {
         if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl, SDDL_REVISION_1, &desc, NULL)) desc = NULL;
      }
      LocalFree(sid_string);
   }
   g_free(user);
   return desc;
}
/* Native HANDLE-backed CRT descriptor, including O_EXCL/O_TRUNC/O_APPEND.
 * FILE_FLAG_OPEN_REPARSE_POINT prevents following a final-component symlink.
 * Refuse it even if the caller would otherwise have write permission. */
static inline int rr_secure_open(const char *path, int flags, int mode) {
   (void)mode;
   if (!path) {
      errno = EINVAL;
      return -1;
   }
   gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
   if (!wide) {
      errno = EINVAL;
      return -1;
   }
   DWORD access = (flags & O_RDWR) ? (GENERIC_READ | GENERIC_WRITE) :
                  (flags & O_WRONLY) ? GENERIC_WRITE : GENERIC_READ;
   DWORD creation = (flags & O_CREAT) ?
                    ((flags & O_EXCL) ? CREATE_NEW :
                     (flags & O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS) :
                    (flags & O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
   PSECURITY_DESCRIPTOR descriptor = (flags & O_CREAT) ? rr_win_new_file_security() : NULL;
   if ((flags & O_CREAT) && !descriptor) {
      g_free(wide); errno = EACCES; return -1;
   }
   SECURITY_ATTRIBUTES attrs = {sizeof(attrs), descriptor, FALSE};
   HANDLE handle = CreateFileW((LPCWSTR)wide, access, FILE_SHARE_READ,
                   descriptor ? &attrs : NULL, creation,
                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
   g_free(wide);
   if (descriptor) LocalFree(descriptor);
   if (handle == INVALID_HANDLE_VALUE) {
      DWORD error = GetLastError();
      errno = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? EEXIST :
              error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
      return -1;
   }
   FILE_ATTRIBUTE_TAG_INFO info = {0};
   if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info)) ||
       (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
      CloseHandle(handle);
      errno = EACCES;
      return -1;
   }
   int crt_flags = _O_BINARY | _O_NOINHERIT |
                   ((flags & O_RDWR) ? _O_RDWR : (flags & O_WRONLY) ? _O_WRONLY : _O_RDONLY) |
                   ((flags & O_APPEND) ? _O_APPEND : 0);
   int fd = _open_osfhandle((intptr_t)handle, crt_flags);
   if (fd < 0) CloseHandle(handle);
   return fd;
}
#else
#include <unistd.h>
static inline bool rr_secure_file_private(const char *path) {
   struct stat st;
   if (!path) {
      errno = EINVAL;
      return false;
   }
   if (lstat(path, &st) < 0) return false;
   if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077)) {
      errno = EACCES;
      return false;
   }
   return true;
}
static inline bool rr_secure_dir_private(const char *path) {
   struct stat st;
   if (!path) {
      errno = EINVAL;
      return false;
   }
   if (lstat(path, &st) < 0) return false;
   if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077)) {
      errno = EACCES;
      return false;
   }
   return true;
}
static inline int rr_secure_open(const char *path, int flags, int mode) {
   return open(path, flags | O_NOFOLLOW | O_CLOEXEC, mode);
}
#endif
#endif /* RRCLIENT_SECURE_FILE_H */
