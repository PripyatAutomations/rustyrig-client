/* WSAPoll is the native socket poll API on Windows Vista and later. */
#ifndef RRCLIENT_WIN_POLL_H
#define RRCLIENT_WIN_POLL_H
#ifdef _WIN32
#include <winsock2.h>
#define poll WSAPoll
#else
#include_next <poll.h>
#endif
#endif
