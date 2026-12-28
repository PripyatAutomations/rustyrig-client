/* SPDX-License-Identifier: GPL-2.0-only
 * Client RustyScript read-only graph snapshot and path tracing. */
#ifndef RRCLIENT_SCRIPT_GRAPH_H
#define RRCLIENT_SCRIPT_GRAPH_H
#include <rrscript/host.h>

void rrclient_script_graph_init(void);
void rrclient_script_graph_shutdown(void);
rrs_value_t *native_routing_graph(rrs_vm_t *vm, int argc, const rrs_value_t *const args[], void *user);
rrs_value_t *native_routing_graph_origins(rrs_vm_t *vm, int argc, const rrs_value_t *const args[], void *user);
rrs_value_t *native_pcm_provenance(rrs_vm_t *vm, int argc, const rrs_value_t *const args[], void *user);
rrs_value_t *native_routing_graph_select(rrs_vm_t *vm, int argc, const rrs_value_t *const args[], void *user);
rrs_value_t *native_routing_trace(rrs_vm_t *vm, int argc, const rrs_value_t *const args[], void *user);
#endif
