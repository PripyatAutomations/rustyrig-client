/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_SCRIPT_RACKBAY_H
#define RRCLIENT_SCRIPT_RACKBAY_H
#include <rrscript/host.h>
rrs_value_t *native_rackbay(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *userdata);
rrs_value_t *native_rackbay_midi(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *unused);
#endif
