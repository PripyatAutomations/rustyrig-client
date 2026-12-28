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
/* Controller graph presentation groups configured lines by chip, without
 * changing the server's stable per-line identities or Boolean link storage.
 * Iteration order is the order of first appearance in a snapshot. */
guint srvgpio_controller_count(void);
const char *srvgpio_controller_chip(guint controller);
const srvgpio_block_t *srvgpio_controller_line(guint controller,guint line_index);
guint srvgpio_controller_lines(guint controller);
guint srvgpio_controller_index(const char *chip);
guint srvgpio_controller_port_count(guint controller);
gboolean srvgpio_controller_port_decode(guint controller,guint port,
                                       const srvgpio_block_t **line,guint *line_pin);
guint srvgpio_controller_port_for_line(guint controller,const char *line_id,guint line_pin);
void srvgpio_controller_move(guint controller,double x,double y);
void srvgpio_model_ensure(void);
void srvgpio_model_apply(const char *action, dict *row);
#endif
