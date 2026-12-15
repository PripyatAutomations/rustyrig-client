/* SPDX-License-Identifier: GPL-2.0-only
 * Client-owned patchbay Flow registry, independent of canvas presentation. */
#ifndef RRCLIENT_GTK_PATCHBAY_FLOWS_STORE_H
#define RRCLIENT_GTK_PATCHBAY_FLOWS_STORE_H
#include <glib.h>
typedef struct {
   char id[48],name[96];
   GPtrArray *members; /* owned strings */
} routing_flow_t;
extern GPtrArray *routing_flows;
extern guint routing_flow_next;
void routing_flows_load(void);
void routing_flows_save(void);
routing_flow_t *routing_flow_find(const char *id);
#endif
