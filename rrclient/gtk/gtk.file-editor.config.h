/* SPDX-License-Identifier: GPL-2.0-only
 * Client settings list panel, independent of file/script editor windows. */
#ifndef RRCLIENT_GTK_FILE_EDITOR_CONFIG_H
#define RRCLIENT_GTK_FILE_EDITOR_CONFIG_H
#include <gtk/gtk.h>
#include <librustyaxe/config.h>
#include <librustyaxe/core.h>
GtkWidget *rrclient_cfg_editor_panel(GtkWidget **list_out);
GtkWidget *rrclient_cfg_editor_widget(const defconfig_t *definition, const char *value);
void rrclient_cfg_editor_bind_search(GtkWidget *panel, GtkWidget *search);
void rrclient_cfg_api_keys_show(GtkWidget *parent);
gboolean rrclient_cfg_api_keys_result(const char *table,const char *action,
                                      dict *row,const char *profile);
#endif
