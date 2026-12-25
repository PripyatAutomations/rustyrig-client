// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_GTK_SERVER_ROUTING_H
#define RR_GTK_SERVER_ROUTING_H
#include <gtk/gtk.h>
#include <librustyaxe/core.h>
#include <librustyrig/block.registry.h>
const rr_block_property_provider_t *gtk_server_routing_property_provider(const char *id);
void *gtk_server_routing_property_owner(const char *id);
gboolean gtk_server_routing_property_can_write(const char *id);
void gtk_server_routing_property_changed(const char *id);
gboolean gtk_server_routing_apply_staged(void);
/* Generic descriptor-driven editor; no block-family logic in this UI. */
/* Explicit editor ownership; never resolve the same ID against the other graph. */
gboolean gtk_block_properties_dialog(const char *id, GtkWidget *parent);
gboolean gtk_server_block_properties_dialog(const char *id, GtkWidget *parent);
/* Used when creating a block before its instance has been registered. */
gboolean gtk_block_properties_edit(const rr_block_property_provider_t *provider,
                                   void *owner, const char *id, GtkWidget *parent);
/* Shared text-only file chooser for patchbay layouts and graph documents. */
gboolean rr_gtk_patchbay_file_dialog(gboolean save, const char *kind, gchar **contents);
void gtk_server_routing_auto_highlight_sync(gboolean enabled);
/* Clear pending graph/backend/delete requests rejected by the transport. */
void gtk_server_routing_admin_send_failed(const char *profile, const char *command, const char *reason);
GtkWidget *gtk_server_routing_page(void);
/* Host pages live in the same outer notebook as *LOCAL*. Until the live
 * graph controller is instance-scoped, one Remote editor body is reparented
 * into the selected host page; never duplicate stateful GTK controllers. */
void gtk_server_routing_bind_host_tabs(GtkNotebook *tabs, GtkWidget *launcher_page);
gboolean gtk_server_routing_is_host_page(GtkWidget *page);
void gtk_server_routing_open_dialog(void);
GtkWidget *gtk_server_pipelines_page(void);
GtkWidget *gtk_server_routing_server_selector(void);
/* Open the graph editor for a direct profile or a signed mesh owner. */
gboolean gtk_server_routing_open_target(const char *profile, const char *owner, const char *label);
/* Open the owning host and focus an exact stable block ID if its graph is cached. */
gboolean gtk_server_routing_focus_block(const char *profile, const char *owner,
                                        const char *label, const char *block_id);
gboolean gtk_server_routing_result(const char *table, const char *action, dict *row, const char *profile);
#endif
