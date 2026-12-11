/* Native Windows equivalents for POSIX reentrant time conversion.
 * UCRT's secure variants use (output, input), unlike POSIX.
 * Only used in Win64 builds; do not alter the POSIX API elsewhere. */
#ifndef RRCLIENT_WIN32_TIME_H
#define RRCLIENT_WIN32_TIME_H
#ifdef _WIN32
#include <winsock2.h>
#include <time.h>
#include <process.h>
#include <fcntl.h>
#include <io.h>
/* CRT descriptors use _O_NOINHERIT, the native equivalent of FD_CLOEXEC. */
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
/* _commit() flushes an open CRT file descriptor to the storage device. */
#ifndef fsync
#define fsync _commit
#endif
static inline struct tm *rrclient_win_localtime_r(const time_t *timestamp, struct tm *output) {
   return localtime_s(output, timestamp) == 0 ? output : NULL;
}
static inline struct tm *rrclient_win_gmtime_r(const time_t *timestamp, struct tm *output) {
   return gmtime_s(output, timestamp) == 0 ? output : NULL;
}
#define localtime_r rrclient_win_localtime_r
#define gmtime_r rrclient_win_gmtime_r
#ifndef getpid
#define getpid _getpid
#endif
#endif
#endif
