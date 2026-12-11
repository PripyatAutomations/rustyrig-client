/* Map POSIX network address includes to native WinSock2 in UCRT64. */
#ifndef RRCLIENT_WIN_NETINET_IN_H
#define RRCLIENT_WIN_NETINET_IN_H
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include_next <netinet/in.h>
#endif
#endif
