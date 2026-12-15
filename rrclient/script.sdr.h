/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_SCRIPT_SDR_H
#define RRCLIENT_SCRIPT_SDR_H
#include <rrscript/host.h>
rrs_value_t *native_sdr_favorite(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *user);
rrs_value_t *native_sdr_args(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *user);
rrs_value_t *native_sdr_manage(rrs_vm_t *vm, int argc, const rrs_value_t *const argv[], void *user);
#endif
