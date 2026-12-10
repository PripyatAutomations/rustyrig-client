// SPDX-License-Identifier: GPL-2.0-only
/* Core-owned client subprocess classification for diagnostics.
 * Registration is optional; an unknown PID falls back to its executable.
 * Linux process start ticks protect against stale or recycled PIDs. */
#ifndef RRCLIENT_PROCESS_ROLES_H
#define RRCLIENT_PROCESS_ROLES_H
#include <sys/types.h>
#include <stdint.h>
typedef enum {
   RR_CLIENT_PROCESS_UNREGISTERED = 0,
   RR_CLIENT_PROCESS_BRIDGE,
   RR_CLIENT_PROCESS_SDR,
   RR_CLIENT_PROCESS_FWDSP,
   RR_CLIENT_PROCESS_MODEM,
   RR_CLIENT_PROCESS_OTHER
} rr_client_process_role_t;
void rrclient_process_role_add(pid_t pid, rr_client_process_role_t role);
void rrclient_process_role_remove(pid_t pid);
rr_client_process_role_t rrclient_process_role_lookup(pid_t pid, uint64_t process_start_ticks);
#endif
