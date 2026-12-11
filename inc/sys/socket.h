/* MinGW/UCRT uses Winsock2 rather than POSIX sys/socket.h. */
#ifndef RRCLIENT_WIN_SYS_SOCKET_H
#define RRCLIENT_WIN_SYS_SOCKET_H
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include_next <sys/socket.h>
#endif
#endif
