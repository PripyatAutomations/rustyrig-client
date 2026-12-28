/* SPDX-License-Identifier: GPL-2.0-only
 * Remote GPIO inventory model (no hardware or GTK widget operations). */
#ifndef RRCLIENT_GTK_SERVER_GPIO_MODEL_H
#define RRCLIENT_GTK_SERVER_GPIO_MODEL_H
#include <glib.h>
#include <librustyaxe/core.h>

typedef struct {
   char path[256], label[128];
   unsigned lines;
} srvgpio_chip_t;
typedef struct {
   char chip[256], name[128], consumer[128];
   unsigned offset;
   gboolean used;
} srvgpio_line_t;
typedef struct {
   char id[72], chip[256], klass[24], source[24], owner[64], pin_label[64];
   unsigned offset, bias;
   double x,y;
   gboolean moved;
   gboolean output, active_low, safe, online, observed, fault;
   int value;
} srvgpio_block_t;
typedef struct {
   char source[72], target[72];
   unsigned pin;
} srvgpio_link_t;
typedef struct {
   GPtrArray *chips, *lines, *blocks, *links;
} srvgpio_model_t;
extern srvgpio_model_t srvgpio_model;
void srvgpio_model_ensure(void);
void srvgpio_model_apply(const char *action, dict *row);
#endif
