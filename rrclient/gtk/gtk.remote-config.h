/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_GTK_REMOTE_CONFIG_H
#define RRCLIENT_GTK_REMOTE_CONFIG_H
#include <gtk/gtk.h>
#include <librustyaxe/core.h>
/* Server-owned settings catalog, never the local rrclient configuration. */
GtkWidget *gtk_remote_config_page(void);
gboolean gtk_remote_config_result(const char *table,const char *action,
                                  dict *row,const char *profile);
#endif
