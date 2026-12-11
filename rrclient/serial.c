//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef _WIN32
#include <grp.h>
#include <termios.h>
#else
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <stdint.h>
#endif
#include <glib.h>
#include <rrclient/serial.h>
#include <librustyaxe/core.h>

struct rr_serial {
   char *name, *path, *slave;
   int fd, keeper;
   bool restore, file;
   rr_serial_output_policy_t output_policy;
   rr_serial_settings_t file_settings;
   struct termios original;
   GIOChannel *channel;
   guint input, output;
   GByteArray *pending;
   size_t buffer_limit;
   rr_serial_receive_fn receive;
   void *user;
   struct rr_serial *next;
};
static rr_serial_t *ports;

#ifdef _WIN32
static gboolean serial_win_read_timer(gpointer user);
static gboolean serial_win_write_timer(gpointer user);
/* Open the reparse point itself, never its target. Mirrors Unix O_NOFOLLOW
 * without making the dangerous global substitution O_NOFOLLOW=0. */
static int serial_win_secure_append(const char *path) {
   gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
   if (!wide) {
      errno = EINVAL;
      return -1;
   }
   HANDLE handle = CreateFileW((LPCWSTR)wide, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
   g_free(wide);
   if (handle == INVALID_HANDLE_VALUE) {
      errno = EACCES;
      return -1;
   }
   FILE_ATTRIBUTE_TAG_INFO attributes = {0};
   if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)) ||
       (attributes.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
      CloseHandle(handle);
      errno = EACCES;
      return -1;
   }
   int fd = _open_osfhandle((intptr_t)handle, _O_APPEND | _O_WRONLY | _O_BINARY | _O_NOINHERIT);
   if (fd < 0) {
      CloseHandle(handle);
   }
   return fd;
}
#endif

const char *rr_serial_name(const rr_serial_t *p) {
   return p ? p->name : NULL;
}

const char *rr_serial_path(const rr_serial_t *p) {
   return p ? p->path : NULL;
}

int rr_serial_fd(const rr_serial_t *p) {
   return p ? p->fd : -1;
}

rr_serial_t *rr_serial_find(const char *name) {
   for (rr_serial_t *p = ports; p; p = p->next) {
      if (name && !strcmp(name, p->name)) {
         return p;
      }
   }

   return NULL;
}

void rr_serial_foreach(rr_serial_visit_fn visit, void *user) {
   if (visit) {
      for (rr_serial_t *p = ports; p; p = p->next) {
         visit(p, user);
      }
   }
}

static gboolean writable(GIOChannel *channel, GIOCondition condition, gpointer user) {
   (void)channel;
   rr_serial_t *p = user;

   if (condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) {
      errno = EIO;
      goto failed;
   }
   while (p->pending->len) {
      ssize_t count = write(p->fd, p->pending->data, p->pending->len);

      if (count > 0) {
         g_byte_array_remove_range(p->pending, 0, count);
      } else if (count < 0 && errno == EINTR) {
         continue;
      } else if (count < 0 && errno == EAGAIN) {
         return G_SOURCE_CONTINUE;
      } else {
         goto failed;
      }
   }
   p->output = 0;

   return G_SOURCE_REMOVE;
failed:
   Log(LOG_WARN, "serial", "Write failed for %s (%s): %s", p->name, p->path, strerror(errno));
   g_byte_array_set_size(p->pending, 0);
   p->output = 0;

   return G_SOURCE_REMOVE;
}

#ifdef _WIN32
static gboolean serial_win_write_timer(gpointer user) {
   return writable(NULL, G_IO_OUT, user);
}
#endif

bool rr_serial_set_output_policy(rr_serial_t *p, rr_serial_output_policy_t policy) {
   if (!p || policy < RR_SERIAL_OUTPUT_ORDERED || policy > RR_SERIAL_OUTPUT_DROP) {
      return false;
   }
   p->output_policy = policy;

   return true;
}

bool rr_serial_write(rr_serial_t *p, const char *data, size_t len) {
   if (p && p->output_policy == RR_SERIAL_OUTPUT_LATEST) {
      return rr_serial_write_latest(p, data, len);
   }

   if (p && p->output_policy == RR_SERIAL_OUTPUT_DROP && p->pending && p->pending->len) {
      return false; /* Drop new update; leave queued bytes untouched. */
   }

   if (!p || !data || !p->pending || len > p->buffer_limit || p->pending->len > p->buffer_limit - len) {
      return false;
   }
   g_byte_array_append(p->pending, (const guint8 *)data, len);

   if (!p->output && p->pending->len) {
#ifdef _WIN32
      p->output = g_timeout_add(10, serial_win_write_timer, p);
#else
      p->output = g_io_add_watch(p->channel, G_IO_OUT | G_IO_ERR | G_IO_HUP, writable, p);
#endif
   }

   return true;
}

bool rr_serial_write_latest(rr_serial_t *p, const char *data, size_t len) {
   if (!p || !data || len > p->buffer_limit) {
      return false;
   }

   /* PTY masters can have an internal keeper slave open even without a consumer. Drop bytes sitting in the kernel output queue, along with our own deferred
    * writes, before publishing the current GPS fix. */
#ifndef _WIN32
   if (p->keeper >= 0 && tcflush(p->fd, TCOFLUSH) < 0) {
      return false;
   }
#endif
   g_byte_array_set_size(p->pending, 0);
   rr_serial_output_policy_t old = p->output_policy;
   p->output_policy = RR_SERIAL_OUTPUT_ORDERED;
   bool ok = rr_serial_write(p, data, len);
   p->output_policy = old;

   return ok;
}

static gboolean readable(GIOChannel *channel, GIOCondition condition, gpointer user) {
   (void)channel;
   rr_serial_t *p = user;
   char buffer[512];

   // Drain buffered data before processing hangup; avoid an idle HUP spin.
   for (unsigned batch = 0; batch < 32; batch++) {
      ssize_t count = read(p->fd, buffer, sizeof(buffer));

      if (count > 0) {
         p->receive(p, buffer, count, p->user);

         if (!p->input) {
            return G_SOURCE_REMOVE;
         }
         continue;
      }

      if (count < 0 && errno == EINTR) {
         continue;
      }

      if (count < 0 && errno == EAGAIN && !(condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL))) {
         return G_SOURCE_CONTINUE;
      }
#ifdef _WIN32
      /* A Win32 COM port in immediate-return mode reports zero available
       * bytes rather than the Unix nonblocking EAGAIN. */
      if (count == 0 && !(condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL))) {
         return G_SOURCE_CONTINUE;
      }
#endif
      p->input = 0;

      return G_SOURCE_REMOVE;
   }

   return G_SOURCE_CONTINUE;
}

#ifdef _WIN32
static gboolean serial_win_read_timer(gpointer user) {
   rr_serial_t *p = user;
   intptr_t native = _get_osfhandle(p->fd);
   if (native == -1) {
      p->input = 0;
      return G_SOURCE_REMOVE;
   }
   COMSTAT status = {0};
   DWORD error = 0;
   if (!ClearCommError((HANDLE)native, &error, &status)) {
      Log(LOG_WARN, "serial", "COM port %s disconnected", p->path);
      p->input = 0;
      return G_SOURCE_REMOVE;
   }
   if (!status.cbInQue) {
      return G_SOURCE_CONTINUE;
   }
   return readable(NULL, G_IO_IN, user);
}
#endif

void rr_serial_read_enabled(rr_serial_t *p, bool enabled) {
   if (!p || p->file) {
      return;
   }

   if (!enabled && p->input) {
      g_source_remove(p->input);
      p->input = 0;
   } else if (enabled && !p->input) {
#ifdef _WIN32
      p->input = g_timeout_add(10, serial_win_read_timer, p);
#else
      p->input = g_io_add_watch(p->channel, G_IO_IN | G_IO_ERR | G_IO_HUP, readable, p);
#endif
   }
}

bool rr_serial_set_buffer_limit(rr_serial_t *p, size_t bytes) {
   if (!p || bytes < 1024 || bytes > 1048576 || p->pending->len > bytes) {
      return false;
   }
   p->buffer_limit = bytes;

   return true;
}

size_t rr_serial_pending_bytes(const rr_serial_t *p) {
   return p ? p->pending->len : 0;
}

bool rr_serial_get_settings(const rr_serial_t *p, rr_serial_settings_t *settings) {
   if (p && p->file && settings) {
      *settings = p->file_settings;

      return true;
   }

   return p && rr_serial_settings_read(p->keeper >= 0 ? p->keeper : p->fd, settings);
}

bool rr_serial_set_settings(rr_serial_t *p, const rr_serial_settings_t *settings) {
   if (p && p->file && settings) {
      p->file_settings = *settings;

      return true;
   }

   return p && rr_serial_settings_apply(p->keeper >= 0 ? p->keeper : p->fd, settings);
}

void rr_serial_close(rr_serial_t *p) {
   if (!p) {
      return;
   }

   rr_serial_t **link = &ports;
   while (*link && *link != p) {
      link = &(*link)->next;
   }

   if (*link) {
      *link = p->next;
   }

   if (p->input) {
      g_source_remove(p->input);
   }

   if (p->output) {
      g_source_remove(p->output);
   }

   if (p->channel) {
      g_io_channel_unref(p->channel);
   }

#ifdef _WIN32
   if (p->restore && p->fd >= 0) {
      rr_serial_device_close(p->fd, &p->original);
      p->fd = -1;
   }
#else
   if (p->restore) {
      tcsetattr(p->fd, TCSANOW, &p->original);
   }
#endif

   if (p->fd >= 0) {
      close(p->fd);
   }

   if (p->keeper >= 0) {
      close(p->keeper);
   }

#ifndef _WIN32
   if (p->slave && p->path) {
      char target[256];
      ssize_t len = readlink(p->path, target, sizeof(target) - 1);

      if (len >= 0) {
         target[len] = '\0';

         if (!strcmp(target, p->slave)) {
            unlink(p->path);
         }
      }
   }
#endif

   if (p->pending) {
      g_byte_array_unref(p->pending);
   }
   free(p->name);
   free(p->path);
   free(p->slave);
   free(p);
}

void rr_serial_shutdown(void) {
   while (ports) {
      rr_serial_close(ports);
   }
}

rr_serial_t *rr_serial_open(const char *name, bool pty, const char *path, unsigned baud, rr_serial_receive_fn receive, void *user) {
   if (!name || !*name || !path || !*path || !receive || rr_serial_find(name)) {
      errno = EINVAL;

      return NULL;
   }
   rr_serial_t *p = calloc(1, sizeof(*p));

   if (!p) {
      return NULL;
   }
   p->fd = p->keeper = -1;
   p->name = strdup(name);
   p->path = strdup(path);

   if (!p->name || !p->path) {
      goto failed;
   }
   int settings_fd;

#ifdef _WIN32
   if (pty) {
      Log(LOG_WARN, "serial", "%s: Unix PTYs are not available on Win64; configure a real COM port or virtual COM driver", name);
      errno = ENOTSUP;
      goto failed;
   }
   rr_serial_settings_t line = {.baud = baud, .bits = 8, .parity = 'n', .stops = 1};
   p->fd = rr_serial_device_open(path, &line, &p->original);
   if (p->fd < 0) goto failed;
   p->restore = true;
#else
   if (pty) {
      /* A prior unclean exit can leave $HOME/dev/ttyCAT0 (or another PTY link) pointing at a slave that no longer exists. Remove only a dangling symbolic link.
       * Never replace a regular file, device, directory, or a symlink whose target is still accessible. */
      struct stat st;

      if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode)) {
         if (stat(path, &st) != 0 && errno == ENOENT) {
            if (unlink(path) != 0) {
               goto failed;
            }
            Log(LOG_INFO, "serial", "%s: removed stale PTY symlink %s", name, path);
         }
      }
      char slave[128];
      rr_serial_settings_t line = {.baud = baud, .bits = 8, .parity = 'n', .stops = 1};
      p->fd = rr_serial_pty_open(path, &line, &p->keeper, slave, sizeof(slave));

      if (p->fd < 0) {
         goto failed;
      }
      /* The symlink's permissions do not control access to the PTY. Group the actual slave device so local loggers can use ttyCAT/ttyGPS. */
      struct group group_entry, *access_group = NULL;
      char group_buffer[16384];
      int group_error = getgrnam_r("rruser", &group_entry, group_buffer, sizeof(group_buffer), &access_group);

      if (!group_error && access_group) {
         if (fchown(p->keeper, (uid_t)-1, access_group->gr_gid) || fchmod(p->keeper, 0660)) {
            Log(LOG_WARN, "serial", "%s: cannot grant rruser group access to %s: %s (join the rruser group and log in again)", name, slave, strerror(errno));
         }
      } else if (group_error) {
         Log(LOG_WARN, "serial", "%s: cannot look up rruser group: %s; %s remains owner-only", name, strerror(group_error), slave);
      } else {
         Log(LOG_WARN, "serial", "%s: rruser group not found; %s remains owner-only", name, slave);
      }
      settings_fd = p->keeper;
      p->slave = strdup(slave);

      if (!p->slave) {
         unlink(path);
         goto failed;
      }
   } else {
      p->fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);

      if (p->fd < 0) {
         goto failed;
      }
      settings_fd = p->fd;
   }
   struct termios settings;

   if (tcgetattr(settings_fd, &settings)) {
      goto failed;
   }

   if (!pty) {
      p->original = settings;
      p->restore = true;
   }
   rr_serial_settings_t line = {.baud = baud, .bits = 8, .parity = 'n', .stops = 1};

   if (!rr_serial_settings_apply(settings_fd, &line)) {
      goto failed;
   }
#endif
   p->pending = g_byte_array_new();
   p->buffer_limit = 8192;
   p->receive = receive;
   p->user = user;
#ifdef _WIN32
   /* Windows COM CRT descriptors cannot be registered as GLib sockets;
    * read only after ClearCommError reports queued input. */
   p->input = g_timeout_add(10, serial_win_read_timer, p);
#else
   p->channel = g_io_channel_unix_new(p->fd);
   p->input = g_io_add_watch(p->channel, G_IO_IN | G_IO_ERR | G_IO_HUP, readable, p);
#endif
   p->next = ports;
   ports = p;

   return p;
failed: {
   int error = errno;
   rr_serial_close(p);
   errno = error;

   return NULL;
}
}

rr_serial_t *rr_serial_open_file(const char *name, const char *path) {
   if (!name || !*name || !path || !*path || rr_serial_find(name)) {
      errno = EINVAL;

      return NULL;
   }
#ifdef _WIN32
   int fd = serial_win_secure_append(path);
#else
   int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_NOCTTY, 0600);
#endif

   if (fd < 0) {
      return NULL;
   }
   struct stat status;

   if (fstat(fd, &status) || !S_ISREG(status.st_mode)) {
      close(fd);
      errno = EINVAL;

      return NULL;
   }
   rr_serial_t *p = calloc(1, sizeof(*p));

   if (!p) {
      close(fd);

      return NULL;
   }
   p->fd = fd;
   p->keeper = -1;
   p->file = true;
   p->name = strdup(name);
   p->path = strdup(path);

   if (!p->name || !p->path) {
      rr_serial_close(p);

      return NULL;
   }
   p->pending = g_byte_array_new();
   p->buffer_limit = 8192;
   p->file_settings = (rr_serial_settings_t){.baud = 9600, .bits = 8, .parity = 'n', .stops = 1};
#ifndef _WIN32
   p->channel = g_io_channel_unix_new(fd);
#endif
   p->next = ports;
   ports = p;

   return p;
}
