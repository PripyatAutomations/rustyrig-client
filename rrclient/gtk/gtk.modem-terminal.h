// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_GTK_MODEM_TERMINAL_H
#define RR_GTK_MODEM_TERMINAL_H
#include <gtk/gtk.h>
#include <rrclient/local.modem.h>
/* All decoder pages share this close-menu. Clear callbacks affect only the
 * displayed scrollback. Remote slots cannot mutate a local worker. */
typedef void (*rr_gtk_decoder_clear_fn)(GtkWidget *page);
void rr_gtk_decoder_close_menu(GtkButton *button, GtkWidget *page,
   unsigned slot, uint64_t generation, rr_gtk_decoder_clear_fn clear);
void rr_gtk_modem_terminal_init(GtkWidget *notebook);
void rr_gtk_modem_terminal_sync(const rr_local_modem_entry_t *entry);
void rr_gtk_modem_terminal_shutdown(void);
#endif
