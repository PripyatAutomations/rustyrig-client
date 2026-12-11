/* Native Windows has inet_pton/inet_ntop in ws2tcpip.h. */
#ifndef RRCLIENT_WIN_ARPA_INET_H
#define RRCLIENT_WIN_ARPA_INET_H
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include_next <arpa/inet.h>
#endif
#endif
