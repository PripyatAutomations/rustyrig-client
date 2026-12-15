/* SPDX-License-Identifier: GPL-2.0-only
 * Internal native-binding utility interface, not installed. */
#ifndef RRCLIENT_SCRIPT_INTERNAL_H
#define RRCLIENT_SCRIPT_INTERNAL_H
#include <stdbool.h>
#include <rrscript/host.h>
bool script_gui_owner(char owner[32], rrs_vm_t *vm);
bool native_routing_number(const rrs_value_t *value, double *out);
#endif
