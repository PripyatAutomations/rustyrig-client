#include <rrclient/gtk.status-log.h>
// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <rrclient/connection.state.h>
#include "gtk.toolbar-icons.h"
#include "gtk.tree-style.h"
// Resource manager presentation. State and actions belong to the common client.
// Part of rustyrig-fw; MIT license without mongoose, GPL when built with it.
#include <gtk/gtk.h>
#include <sys/stat.h>
#include <librustyaxe/maidenhead.h>
#include <librustyaxe/transport.h>
#include <librrprotocol/rrprotocol.h>
#include <stdlib.h>
#include <stdio.h>
#include <rrclient/objects.h>
#include <rrclient/connman.h>
#include <rrclient/cmd.h>
#include <rrclient/media.h>
#include <rrclient/rooms.h>
#include <rrclient/irc.stats.h>
#include <rrclient/userlist.h>
#include <rrclient/sercom.h>
#include <rrclient/wsjtx.h>
#include <rrclient/gtk/gtk.core.h>
#include "gtk.catalog.h"
#include "gtk.catalog.internal.h"
#include "gtk.control-panel.h"
#include "gtk.serial.h"
#include "gtk.server-routing.h"
#include "gtk.scripts.h"
#include "gtk.audio-routing.h"
#include <rrclient/logic.model.h>
#include <rrclient/signal.gate.h>
#include <librustyrig/block.registry.h>
#ifdef RR_HAVE_GSTREAMER
#include <gst/gst.h>
#endif
#include <rrclient/database.h>
#include <librustyrig/compound.graph.h>
#include "gtk.admin.command.h"

resource_browser *browser;
/* A lifecycle acknowledgement belongs to the actual destination UUID, not
 * the local profile/next-hop name shown in the connection manager. */
void gtk_resources_server_lifecycle_result(const char *profile, const char *owner,
                                           const char *operation) {
   if (!operation || (strcmp(operation, "restart") && strcmp(operation, "shutdown"))) {
      return;
   }
   gchar *message = g_strdup_printf(
      "rrserver %s acknowledged by node %s (via %s). The connection may close.",
      operation, owner && *owner ? owner : "unknown",
      profile && *profile ? profile : "unknown");
   if (browser && GTK_IS_LABEL(browser->status)) {
      gtk_label_set_text(GTK_LABEL(browser->status), message);
   }
   Log(LOG_INFO, "gtk.catalog", "%s", message);
   g_free(message);
}

extern GtkWidget *main_notebook;
extern void gtk_admin_open_control_on_server(const char *profile, const char *name);
extern void gtk_admin_open_resource(const char *profile, const char *kind, const char *name);
static rr_event_token_t show_token, row_token, open_token, changed_tokens[5], action_reply_token, detail_reply_token, property_token, status_token;
static rr_event_token_t irc_row_token, irc_complete_token;
static void resource_selection(GtkTreeSelection *selection, gpointer data);
static gboolean resource_tick(gpointer data);
static void resource_refresh(resource_branch *branch);
static void resource_local_plugins_project(void);
/* Same primary Find entry as other views; no network actions. */
static gboolean resource_find_hotkey(GtkWidget *widget,GdkEventKey *event,gpointer unused) {
   (void)widget;(void)unused;
   if(!browser || !GTK_IS_WIDGET(browser->search)) return FALSE;
   if((event->state & GDK_CONTROL_MASK) && !(event->state & (GDK_MOD1_MASK|GDK_SUPER_MASK)) &&
      (event->keyval==GDK_KEY_f || event->keyval==GDK_KEY_F)) {
      gtk_widget_grab_focus(browser->search);
      gtk_editable_select_region(GTK_EDITABLE(browser->search),0,-1);
      return TRUE;
   }
   return FALSE;
}

/* Keep Explorer controls visually consistent with the other compact toolbars.
 * Apply CSS only to these buttons, never to the application-wide GTK theme. */
static void resource_compact_button(GtkWidget *button) {
   static GtkCssProvider *css=NULL;
   if(!css) {
      css=gtk_css_provider_new();
      gtk_css_provider_load_from_data(css,
         "button { padding: 2px 6px; min-height: 22px; min-width: 0px; }", -1, NULL);
   }
   gtk_style_context_add_provider(gtk_widget_get_style_context(button),
      GTK_STYLE_PROVIDER(css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}


GtkTreePath *resource_view_path(GtkTreePath *child_path) {
   if (!child_path || !browser) {
      return NULL;
   }

   if (!browser->filter) {
      return gtk_tree_path_copy(child_path);
   }

   return gtk_tree_model_filter_convert_child_path_to_path(browser->filter, child_path);
}

static void branch_free(gpointer data) {
   resource_branch *branch = data;
   g_hash_table_destroy(branch->irc_rows);

   if (branch->expanded) {
      g_hash_table_destroy(branch->expanded);
   }
   g_free(branch->profile);
   g_free(branch->domain);
   g_free(branch->direct_uuid);

   if (branch->inventory) {
      g_ptr_array_free(branch->inventory, TRUE);
   }

   if (branch->pending_inventory) {
      g_ptr_array_free(branch->pending_inventory, TRUE);
   }
   g_free(branch->request);
   g_free(branch->selection);
   g_free(branch->subscription);
   g_free(branch);
}

char *resource_display_utf8(const char *value) {
   if (!value) {
      return g_strdup("");
   }

   if (g_utf8_validate(value, -1, NULL)) {
      return g_strdup(value);
   }
   static gboolean warned = FALSE;

   if (!warned) {
      g_printerr("Resource Explorer: invalid UTF-8 display metadata (substituting replacement characters)\n");
      warned = TRUE;
   }

   return g_utf8_make_valid(value, -1);
}

/* GPS fixes take precedence over Maidenhead grid centers. When only a locator is available, mark the resulting coordinates as approximate. */
char *resource_location_details(const char *coords, const char *grid, gboolean compact) {
   char formatted[192];

   if (!rr_location_format(coords, grid, compact, formatted, sizeof(formatted))) {
      return g_strdup("");
   }

   return g_strdup(formatted);
}

void resource_set_string(GtkTreeIter *iter, int column, const char *value) {
   char *old = NULL;
   gtk_tree_model_get(GTK_TREE_MODEL(browser->store), iter, column, &old, -1);

   if (g_strcmp0(old, value)) {
      char *safe = resource_display_utf8(value);
      gtk_tree_store_set(browser->store, iter, column, safe, -1);
      g_free(safe);
   }
   g_free(old);
}

static resource_branch *resource_branch_get(const char *profile) {
   resource_branch *branch = g_hash_table_lookup(browser->branches, profile);

   if (branch) {
      return branch;
   }
   branch = g_new0(resource_branch, 1);
   branch->profile = g_strdup(profile);
   branch->irc_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)gtk_tree_row_reference_free);
   /* Display topology is domain -> nodes, regardless of the relay route. */
   gtk_tree_store_insert_before(browser->store, &branch->domain_root, NULL, &browser->local_root);
   gtk_tree_store_set(browser->store, &branch->domain_root, NAME, "Domain (discovering…)", KIND, "domain", PROFILE, "", STATE, "Discovering", -1);
   gtk_tree_store_append(browser->store, &branch->root, &branch->domain_root);
   gtk_tree_store_set(browser->store, &branch->root, NAME, profile, KIND, "server", PROFILE, profile, -1);
   branch->root_valid = true;
   g_hash_table_insert(browser->branches, branch->profile, branch);

   return branch;
}

/* IRC has no mesh identity. Show only registered IRC connections under a single root, never as an unresolved RustyRig domain. */
static resource_branch *resource_irc_branch_get(const char *profile) {
   resource_branch *branch = g_hash_table_lookup(browser->branches, profile);

   if (branch) {
      return branch;
   }

   if (!browser->irc_root_valid) {
      gtk_tree_store_insert_before(browser->store, &browser->irc_root, NULL, &browser->local_root);
      gtk_tree_store_set(browser->store, &browser->irc_root, NAME, "IRC Servers", KIND, "irc-servers", STATE, "Connected IRC networks", -1);
      browser->irc_root_valid = true;
   }

   branch = g_new0(resource_branch, 1);
   branch->profile = g_strdup(profile);
   branch->irc = true;
   branch->irc_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)gtk_tree_row_reference_free);
   branch->domain_root = browser->irc_root;
   gtk_tree_store_append(browser->store, &branch->root, &browser->irc_root);
   gtk_tree_store_set(browser->store, &branch->root, NAME, profile, KIND, "server", PROFILE, profile, STATE, "Connected (IRC)", -1);
   branch->root_valid = true;
   g_hash_table_insert(browser->branches, branch->profile, branch);

   /* Reveal the category when the first IRC server connects. */
   GtkTreePath *child_path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &browser->irc_root);
   GtkTreePath *visible = resource_view_path(child_path);

   if (visible) {
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), visible, FALSE);
      gtk_tree_path_free(visible);
   }
   gtk_tree_path_free(child_path);

   return branch;
}

/* Remove a connection's presentation without disturbing another profile in the same RustyRig domain or the other connected IRC servers. */
static void resource_branch_remove(resource_branch *branch) {
   if (!branch) {
      return;
   }
   char *profile = g_strdup(branch->profile);
   char *domain = g_strdup(branch->domain);

   if (branch->irc) {
      gtk_tree_store_remove(browser->store, &branch->root);
      g_hash_table_remove(browser->branches, profile);

      if (browser->irc_root_valid && !gtk_tree_model_iter_has_child(GTK_TREE_MODEL(browser->store), &browser->irc_root)) {
         gtk_tree_store_remove(browser->store, &browser->irc_root);
         browser->irc_root_valid = false;
      }
   } else if (!domain) {
      gtk_tree_store_remove(browser->store, &branch->domain_root);
      g_hash_table_remove(browser->branches, profile);
   } else {
      gboolean shared = FALSE;
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, browser->branches);
      while (g_hash_table_iter_next(&it, NULL, &value)) {
         resource_branch *other = value;

         if (other != branch && !g_strcmp0(other->domain, domain)) {
            shared = TRUE;
            break;
         }
      }
      g_hash_table_remove(browser->branches, profile);

      if (shared) {
         resource_domain_rebuild(domain);
      } else {
         GtkTreeIter *root = g_hash_table_lookup(browser->domains, domain);

         if (root) {
            gtk_tree_store_remove(browser->store, root);
         }
         g_hash_table_remove(browser->domains, domain);
      }
   }
   g_free(domain);
   g_free(profile);
}

/* Domain identity comes from the authenticated server's inventory, never the transport address or the route through the mesh. Until known, each profile has a
 * separate provisional domain row. */

/* Domain changes on reconnect must never move the old domain's other nodes. Keep a shared root per verified domain and discard unused old roots. */
void resource_domain_assign(resource_branch *branch, const char *identity) {
   /* DNS domains are case-insensitive, and a terminal dot is equivalent. Unknown identities remain isolated by profile until verified. */
   gboolean known = identity && *identity;
   char *domain = known ? g_ascii_strdown(identity, -1) : g_strdup_printf("unknown-profile:%s", branch->profile);

   if (known) {
      gsize len = strlen(domain);
      while (len && domain[len - 1] == '.') {
         domain[--len] = 0;
      }

      if (!len) {
         g_free(domain);
         domain = g_strdup_printf("unknown-profile:%s", branch->profile);
         known = FALSE;
      }
   }

   if (branch->domain && !g_strcmp0(branch->domain, domain)) {
      g_free(domain);

      return;
   }
   char *previous = g_strdup(branch->domain);
   GtkTreeIter *existing = g_hash_table_lookup(browser->domains, domain);

   if (existing) {
      if (!previous) {
         gtk_tree_store_remove(browser->store, &branch->domain_root);
      }
      branch->domain_root = *existing;
   } else {
      if (previous) {
         /* The previous domain may be shared; never reuse its GTK row. */
         gtk_tree_store_insert_before(browser->store, &branch->domain_root, NULL, &browser->local_root);
         gtk_tree_store_set(browser->store, &branch->domain_root, KIND, "domain", PROFILE, "", -1);
      }
      GtkTreeIter *root = g_new(GtkTreeIter, 1);
      *root = branch->domain_root;
      g_hash_table_insert(browser->domains, g_strdup(domain), root);
      resource_set_string(root, NAME, known ? domain : "Unknown domain");
      resource_set_string(root, STATE, known ? "Mesh domain" : "Domain unavailable");
   }
   branch->root_valid = false;
   g_free(branch->domain);
   branch->domain = domain;

   if (previous) {
      gboolean still_used = FALSE;
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, browser->branches);
      while (g_hash_table_iter_next(&it, NULL, &value)) {
         resource_branch *other = value;

         if (other != branch && !g_strcmp0(other->domain, previous)) {
            still_used = TRUE;
            break;
         }
      }

      if (still_used) {
         resource_domain_rebuild(previous);
      } else {
         GtkTreeIter *old_root = g_hash_table_lookup(browser->domains, previous);

         if (old_root) {
            gtk_tree_store_remove(browser->store, old_root);
         }
         g_hash_table_remove(browser->domains, previous);
      }
      g_free(previous);
   }
}

/* Expansion is keyed by stable resource identity and ancestry, not row numbers: sorting and a fresh inventory can change every GtkTreePath. */
static char *resource_row_key(GtkTreeModel *model, GtkTreeIter *iter, const char *parent) {
   char *kind = NULL, *uuid = NULL, *name = NULL;
   gtk_tree_model_get(model, iter, KIND, &kind, UUID, &uuid, NAME, &name, -1);
   const char *identity = uuid && *uuid ? uuid : name ? name : "";
   char *key = g_strdup_printf("%s/%s:%s", parent, kind ? kind : "", identity);
   g_free(kind);
   g_free(uuid);
   g_free(name);

   return key;
}

static void resource_expansion_walk(GtkTreeIter *parent, const char *prefix, GHashTable *expanded, bool restore) {
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   GtkTreeIter child;

   for (gboolean more = gtk_tree_model_iter_children(model, &child, parent); more; more = gtk_tree_model_iter_next(model, &child)) {
      char *key = resource_row_key(model, &child, prefix);
      GtkTreePath *child_path = gtk_tree_model_get_path(model, &child);
      GtkTreePath *path = resource_view_path(child_path);

      if (restore) {
         if (path && g_hash_table_contains(expanded, key)) {
            gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), path, FALSE);
         }
      } else if (path && gtk_tree_view_row_expanded(GTK_TREE_VIEW(browser->tree), path)) {
         g_hash_table_add(expanded, g_strdup(key));
      }
      resource_expansion_walk(&child, key, expanded, restore);

      if (path) {
         gtk_tree_path_free(path);
      }
      gtk_tree_path_free(child_path);
      g_free(key);
   }
}

void resource_expansion_save(resource_branch *branch) {
   if (branch->expanded) {
      g_hash_table_destroy(branch->expanded);
   }
   branch->expanded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   /* Include the branch root itself, which can also be manually collapsed. */
   GtkTreePath *child_path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &branch->domain_root);
   GtkTreePath *path = resource_view_path(child_path);
   gtk_tree_path_free(child_path);

   if (path && gtk_tree_view_row_expanded(GTK_TREE_VIEW(browser->tree), path)) {
      g_hash_table_add(branch->expanded, g_strdup("@root"));
   }

   if (path) {
      gtk_tree_path_free(path);
   }
   resource_expansion_walk(&branch->domain_root, branch->profile, branch->expanded, false);
}

/* Expand the useful topology on first load, leaving extensive configuration branches closed until explicitly requested. */
static void resource_collapse_settings(GtkTreeIter *parent) {
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   GtkTreeIter child;

   for (gboolean more = gtk_tree_model_iter_children(model, &child, parent); more; more = gtk_tree_model_iter_next(model, &child)) {
      resource_collapse_settings(&child);
      char *kind = NULL, *name = NULL;
      gtk_tree_model_get(model, &child, KIND, &kind, NAME, &name, -1);
      gboolean settings = !g_strcmp0(kind, "rig-menu") || !g_strcmp0(kind, "rig-menu-group") || (!g_strcmp0(kind, "group") && !g_strcmp0(name, "Controls"));

      if (settings) {
         GtkTreePath *child_path = gtk_tree_model_get_path(model, &child);
         GtkTreePath *path = resource_view_path(child_path);

         if (path) {
            gtk_tree_view_collapse_row(GTK_TREE_VIEW(browser->tree), path);
            gtk_tree_path_free(path);
         }
         gtk_tree_path_free(child_path);
      }
      g_free(kind);
      g_free(name);
   }
}

/* First opening a site may reveal its ordinary topology, but must not
 * recursively enumerate hundreds of factory records or initialize local
 * plugin registries. Saved user expansion still takes precedence. */
static void resource_expand_default_tree(GtkTreeIter *parent, guint depth) {
   if(depth>8) return;
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   GtkTreeIter child;
   for(gboolean more=gtk_tree_model_iter_children(model,&child,parent);more;
       more=gtk_tree_model_iter_next(model,&child)) {
      gchar *kind=NULL,*name=NULL;
      gtk_tree_model_get(model,&child,KIND,&kind,NAME,&name,-1);
      gboolean close_group=!g_strcmp0(kind,"catalog-plugins") ||
         !g_strcmp0(kind,"catalog-local-gst-group") ||
         !g_strcmp0(kind,"catalog-plugin") ||
         !g_strcmp0(kind,"catalog-gst-batch") ||
         !g_strcmp0(kind,"rig-menu") ||
         !g_strcmp0(kind,"rig-menu-group") ||
         (!g_strcmp0(kind,"group") && !g_strcmp0(name,"Controls"));
      if(!close_group && gtk_tree_model_iter_has_child(model,&child)) {
         GtkTreePath *raw=gtk_tree_model_get_path(model,&child);
         GtkTreePath *visible=resource_view_path(raw);
         if(visible) {
            gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree),visible,FALSE);
            gtk_tree_path_free(visible);
         }
         gtk_tree_path_free(raw);
         resource_expand_default_tree(&child,depth+1);
      }
      g_free(kind);g_free(name);
   }
}
void resource_expansion_restore(resource_branch *branch) {
   GtkTreePath *child_path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &branch->domain_root);
   GtkTreePath *path = resource_view_path(child_path);
   gtk_tree_path_free(child_path);

   if (!path) {
      return;
   }

   /* Reset this branch before replaying saved state. Expanding only the saved paths is not enough: GTK can retain expanded paths as tree rows are replaced
    * during an inventory refresh. */
   gtk_tree_view_collapse_row(GTK_TREE_VIEW(browser->tree), path);

   if (!branch->expanded) {
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), path, FALSE);
      resource_expand_default_tree(&branch->domain_root,0);
      resource_collapse_settings(&branch->domain_root);
   } else if (g_hash_table_contains(branch->expanded, "@root")) {
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), path, FALSE);
      resource_expansion_walk(&branch->domain_root, branch->profile, branch->expanded, true);
   }
   gtk_tree_path_free(path);
}

gboolean resource_restore_scroll(gpointer unused) {
   resource_browser *view = unused;

   if (!view || browser != view) {
      return G_SOURCE_REMOVE;
   }
   view->scroll_idle = 0;

   if (!view->scroll_saved) {
      return G_SOURCE_REMOVE;
   }
   GtkAdjustment *adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(browser->tree));
   double maximum = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj);
   gtk_adjustment_set_value(adj, CLAMP(browser->scroll_y, gtk_adjustment_get_lower(adj), MAX(gtk_adjustment_get_lower(adj), maximum)));
   browser->scroll_saved = false;

   return G_SOURCE_REMOVE;
}

void resource_schedule_restore_scroll(void) {
   if (browser && !browser->scroll_idle) {
      browser->scroll_idle = g_idle_add(resource_restore_scroll, browser);
   }
}

static void resource_destroy(GtkWidget *widget, gpointer data) {
   (void)widget;
   resource_browser *view = data;

   if (view->search_timer) {
      g_source_remove(view->search_timer);
      view->search_timer=0;
   }
   g_free(view->search_folded);
   if(view->filter_cache) g_hash_table_destroy(view->filter_cache);
   if (view->timer) {
      g_source_remove(view->timer);
      view->timer = 0;
   }

   if (view->zebra_idle) {
      g_source_remove(view->zebra_idle);
      view->zebra_idle = 0;
   }

   if (view->scroll_idle) {
      g_source_remove(view->scroll_idle);
      view->scroll_idle = 0;
   }

   /* A pending restore callback consults the global browser. Keep the pointer cleared before any child widgets are finalized. */
   if (browser == view) {
      browser = NULL;
   }
   g_hash_table_destroy(view->local_rows);
   g_hash_table_destroy(view->branches);
   g_hash_table_destroy(view->domains);
   g_hash_table_destroy(view->health_events);
   g_hash_table_destroy(view->health_last);
   g_hash_table_destroy(view->property_snapshots);
   g_hash_table_destroy(view->enabled_kinds);
   g_ptr_array_free(view->type_checks, TRUE);
   g_hash_table_destroy(view->zebra_positions);
   g_object_unref(view->filter);
   g_object_unref(view->store);
   g_free(view);
}

struct attachment_match {
   const char *profile, *service;
   char name[64], state[64];
};
static void resource_find_attachment(rr_serial_t *port, void *data) {
   struct attachment_match *match = data;
   rr_sercom_info_t info;

   if (match->name[0] || !rr_sercom_info(rr_serial_name(port), &info) || strcmp(info.service, match->service)) {
      return;
   }
   const char *profile = *info.profile ? info.profile : rrclient_selected_server();

   if (!profile || strcmp(profile, match->profile)) {
      return;
   }
   strlcpy(match->name, info.name, sizeof(match->name));
   strlcpy(match->state, info.state, sizeof(match->state));
}

/* Row status is read only from the owned core snapshot stored with the row. */
static void resource_update_rows(resource_branch *branch, GtkTreeIter *parent) {
   GtkTreeIter iter;
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);

   for (gboolean more = gtk_tree_model_iter_children(model, &iter, parent); more; more = gtk_tree_model_iter_next(model, &iter)) {
      char *kind, *uuid, *room, *service, *state, *snapshot_text;
      gtk_tree_model_get(model, &iter, KIND, &kind, UUID, &uuid, ROOM, &room, SERVICE, &service, SERVER_STATE, &state, CLIENT_SNAPSHOT, &snapshot_text, -1);
      /* Catalog diagnostics are immutable client-side projections of a
       * completed inventory, not live service status rows. Do not rewrite
       * their measured counters as generic "Discovered" state. */
      if(kind && g_str_has_prefix(kind,"catalog")) {
         g_free(kind);g_free(uuid);g_free(room);g_free(service);
         g_free(state);g_free(snapshot_text);
         continue;
      }
      dict *snapshot = snapshot_text ? json2dict(snapshot_text) : NULL;
      const char *availability = state && *state ? state : "Discovered";
      char ours[256] = "", binding[64] = "";
      bool joined = branch->online && dict_get_bool(snapshot, "client.room.joined", false);

      if (!branch->online) {
         availability = "Server offline";
      } else if ((!strcmp(kind, "rig") || !strcmp(kind, "vfo"))) {
         if (dict_get_bool(snapshot, "client.object.online.known", false)) {
            availability = dict_get_bool(snapshot, "client.object.online.value", false) ? "Online" : "Offline";
         } else if (dict_get_bool(snapshot, "client.object.frequency.present", false)) {
            availability = dict_get_bool(snapshot, "client.object.frequency.available", false) ? "Available" : "Unavailable";
         }
      }

      if (kind && (!strcmp(kind, "media") || !strcmp(kind, "gps"))) {
         const char *coordinates = dict_get(snapshot, "client.media.coordinates", "");
         bool channel_present = dict_get_bool(snapshot, "client.media.present", false);
         bool subscribed = dict_get_bool(snapshot, "client.media.subscribed", false);

         if (subscribed && *coordinates) {
            resource_set_string(&iter, COORDINATES, coordinates);

            if (!strcmp(kind, "gps")) {
               char *parent_kind = NULL;
               gtk_tree_model_get(model, parent, KIND, &parent_kind, -1);

               if (!g_strcmp0(parent_kind, "site") || !g_strcmp0(parent_kind, "rig")) {
                  resource_set_string(parent, COORDINATES, coordinates);
               }
               g_free(parent_kind);
            }
         }
         strlcpy(ours, !branch->online ? "Disconnected" : subscribed ? "Subscribed" : "Not subscribed", sizeof(ours));

         if (branch->online && !strcmp(kind, "media")) {
            availability = !room || !*room || joined ? "Available" : "Join room first";
         }

         /* Inventory discovery and live media-channel registration are separate. A remote/relay inventory row can exist before local media metadata. */
         if (branch->online && !channel_present) {
            strlcpy(ours, "Available in server inventory · Not subscribed", sizeof(ours));
         }
      } else if (kind && (!strcmp(kind, "site") || !strcmp(kind, "rig") || !strcmp(kind, "vfo"))) {
         snprintf(ours, sizeof(ours), "%s%s%s", room && *room ? joined ? "Room joined · " : "Room not joined · " : "",
                  "Updates: ", branch->online ? dict_get(snapshot, "client.objects.subscription", "Not subscribed") : "Disconnected");
      } else if (room && *room) {
         strlcpy(ours, joined ? "Joined" : "Not joined", sizeof(ours));

         if (branch->online && !strcmp(kind, "room")) {
            availability = dict_get_bool(snapshot, "client.room.offline", false) ? "Offline" : "Available";
         }
      }

      /* Service identifiers are not all serial endpoints (e.g. display brightness and generic controls). Only CAT/serial rows support a client-side serial
       * attachment. */
      if (kind && (!strcmp(kind, "cat") || !strcmp(kind, "serial")) && service && *service) {
         const char *name = dict_get(snapshot, "client.serial.name", "");
         const char *serial_state = dict_get(snapshot, "client.serial.state", "");

         if (*name) {
            size_t used = strlen(ours);
            snprintf(ours + used, sizeof(ours) - used, "%s%s · %s", used ? " · " : "", serial_state, name);
            strlcpy(binding, name, sizeof(binding));
         } else {
            size_t used = strlen(ours);
            snprintf(ours + used, sizeof(ours) - used, "%sSerial not connected", used ? " · " : "");
         }
      }

      if ((!strcmp(kind, "gps") && (!uuid || !*uuid)) || (!strcmp(kind, "serial") && state && !strcmp(state, "server-local"))) {
         strlcpy(ours, "Server managed", sizeof(ours));
      }
      char *display = g_strdup(availability);

      for (char *p = display; *p; p++) {
         if (*p == '-' || *p == '_') {
            *p = ' ';
         }
      }

      display[0] = g_ascii_toupper(display[0]);
      resource_set_string(&iter, STATE, display);
      g_free(display);
      gboolean previous_joined = FALSE;
      gtk_tree_model_get(model, &iter, JOINED, &previous_joined, -1);

      if (previous_joined != joined) {
         gtk_tree_store_set(browser->store, &iter, JOINED, joined, -1);
      }
      resource_set_string(&iter, OURS, ours);
      resource_set_string(&iter, BINDING, binding);
      g_free(kind);
      g_free(uuid);
      g_free(room);
      g_free(service);
      g_free(state);
      g_free(snapshot_text);
      dict_free(snapshot);
      resource_update_rows(branch, &iter);
   }
}

/* IRC inventory is passive: LIST snapshots and current joined-room rosters. */
static void resource_irc_row(const char *event, const char *payload, rrconn_t *connection, void *unused) {
   (void)event;
   (void)connection;
   (void)unused;

   if (!browser || !payload) {
      return;
   }
   dict *snapshot = json2dict(payload);

   if (!snapshot) {
      return;
   }
   const char *profile = dict_get(snapshot, "profile", "");
   const char *room = dict_get(snapshot, "room", "");

   if (!*profile || !*room) {
      dict_free(snapshot);

      return;
   }
   resource_branch *branch = g_hash_table_lookup(browser->branches, profile);

   /* Status events create the category only for connected IRC profiles. A queued LIST snapshot after disconnect must not resurrect a ghost row. */
   if (!branch || !branch->irc || !branch->online) {
      dict_free(snapshot);

      return;
   }
   GtkTreeIter iter;
   GtkTreeRowReference *reference = g_hash_table_lookup(branch->irc_rows, room);
   gboolean row_exists = FALSE;

   if (reference) {
      GtkTreePath *path = gtk_tree_row_reference_get_path(reference);

      if (path) {
         row_exists = gtk_tree_model_get_iter(GTK_TREE_MODEL(browser->store), &iter, path);
         gtk_tree_path_free(path);
      }
   }

   if (!row_exists) {
      gtk_tree_store_append(browser->store, &iter, &branch->root);
      GtkTreePath *path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &iter);
      reference = gtk_tree_row_reference_new(GTK_TREE_MODEL(browser->store), path);
      gtk_tree_path_free(path);
      g_hash_table_replace(branch->irc_rows, g_strdup(room), reference);
      gtk_tree_store_set(browser->store, &iter, NAME, room, KIND, "irc-channel", ROOM, room, PROFILE, profile, -1);
   }
   bool joined = dict_get_bool(snapshot, "joined", false);
   unsigned listed_users = dict_get_uint(snapshot, "listed-users", 0);
   unsigned users = dict_get_uint(snapshot, "users", 0);
   unsigned opers = dict_get_uint(snapshot, "opers", 0);
   unsigned ops = dict_get_uint(snapshot, "ops", 0);
   unsigned voices = dict_get_uint(snapshot, "voices", 0);
   unsigned regular = dict_get_uint(snapshot, "regular", 0);
   bool listed = dict_get_bool(snapshot, "listed", false);
   bool names_pending = dict_get_bool(snapshot, "names-pending", false);
   unsigned long long duration = g_ascii_strtoull(dict_get(snapshot, "duration", "0"), NULL, 10);
   const char *topic = dict_get(snapshot, "topic", "");
   const char *joined_at = dict_get(snapshot, "joined-at", "Not joined");
   const char *seen = dict_get(snapshot, "seen", "0");
   const char *sent = dict_get(snapshot, "sent", "0");
   const char *highlights = dict_get(snapshot, "highlights", "0");
   char *details =
      joined
         ? g_strdup_printf(
              "Joined: %s (%lluh %llum %llus)\nUsers: %u%s; IRC opers: %u; channel ops: %u; voices: %u; regular: %u\nLines seen: %s; sent: %s; highlights: %s",
              joined_at, duration / 3600, duration / 60 % 60, duration % 60, users, names_pending ? " (NAMES pending)" : "", opers, ops, voices, regular, seen,
              sent, highlights)
         : g_strdup_printf("LIST users: %s%u\nTopic: %s\nSession lines seen: %s; sent: %s; highlights: %s", listed ? "" : "unknown; last count ", listed_users,
                           topic, seen, sent, highlights);
   resource_set_string(&iter, DETAILS, details);
   resource_set_string(&iter, STATE, branch->online ? joined ? "Joined" : listed ? "Available (cached LIST)" : "Previously observed" : "Server offline");
   resource_set_string(&iter, OURS, joined ? "Joined" : "Not joined");
   gboolean was_joined = FALSE;
   gtk_tree_model_get(GTK_TREE_MODEL(browser->store), &iter, JOINED, &was_joined, -1);

   if (was_joined != joined) {
      gtk_tree_store_set(browser->store, &iter, JOINED, joined, -1);
   }
   g_free(details);
   dict_free(snapshot);
}

static void resource_irc_complete(const char *event, const char *payload, rrconn_t *connection, void *unused) {
   (void)event;
   (void)connection;
   (void)unused;

   if (!browser || !payload) {
      return;
   }
   dict *snapshot = json2dict(payload);

   if (!snapshot) {
      return;
   }
   resource_branch *branch = g_hash_table_lookup(browser->branches, dict_get(snapshot, "profile", ""));

   if (branch && branch->irc && branch->online) {
      char *details =
         g_strdup_printf("IRC channels: %u known; %u joined; %u in cached LIST. Counts cover this client session; IRC oper knowledge may be incomplete.",
                         dict_get_uint(snapshot, "total", 0), dict_get_uint(snapshot, "joined", 0), dict_get_uint(snapshot, "listed", 0));
      resource_set_string(&branch->root, DETAILS, details);
      g_free(details);
   }
   dict_free(snapshot);
}

void resource_update_branch(resource_branch *branch) {
   if (!branch || branch->irc) {
      return;
   }
   /* The connected node's own status comes from connection events. Update resource children for all peer nodes, without overwriting that status. */
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   GtkTreeIter node;

   for (gboolean ok = gtk_tree_model_iter_children(model, &node, &branch->domain_root); ok; ok = gtk_tree_model_iter_next(model, &node)) {
      char *profile = NULL;
      gtk_tree_model_get(model, &node, PROFILE, &profile, -1);
      resource_branch *source = profile ? g_hash_table_lookup(browser->branches, profile) : NULL;

      if (source) {
         resource_update_rows(source, &node);
      }
      g_free(profile);
   }
}

/* Keep full inventory UUIDs in the model, but present compact IDs. */
static char *resource_uuid_display(const char *uuid) {
   if (!uuid) {
      return g_strdup("");
   }
   size_t len = strlen(uuid);

   if (len <= 18) {
      return g_strdup(uuid);
   }

   return g_strdup_printf("%.8s..%s", uuid, uuid + len - 8);
}

static void resource_uuid_copy(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *uuid = g_object_get_data(G_OBJECT(item), "resource-full-uuid");

   if (uuid) {
      gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), uuid, -1);
   }
}

/* Inspectors use the existing clipboard path, without executing scripts or edits. */
static void resource_copy_text(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *value = g_object_get_data(G_OBJECT(item), "resource-copy-text");
   if (value)
      gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), value, -1);
}
static void resource_copy_action(GtkWidget *menu, const char *label, const char *value) {
   if (!value || !*value) return;
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   g_object_set_data_full(G_OBJECT(item), "resource-copy-text", g_strdup(value), g_free);
   g_signal_connect(item, "activate", G_CALLBACK(resource_copy_text), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

/* Context navigation deliberately uses a stable block ID, not labels or
 * the current filter path (which may change before the menu is activated). */
static void resource_find_compact_in_routing(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *uuid=g_object_get_data(G_OBJECT(item),"resource-widget-uuid");
   if(uuid && *uuid && !gtk_audio_graph_focus_compact(uuid) &&
      browser && GTK_IS_LABEL(browser->status))
      gtk_label_set_text(GTK_LABEL(browser->status),
         "This widget is not loaded in the current Local Routing editor.");
}
static void resource_edit_in_local_routing(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"resource-block-id");
   if(id && *id && !gtk_audio_graph_edit_block_properties(id) &&
      browser && GTK_IS_LABEL(browser->status))
      gtk_label_set_text(GTK_LABEL(browser->status),
         "Local block properties are unavailable in the current routing snapshot.");
}
static void resource_find_in_local_routing(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"resource-block-id");
   if(!id || !*id) return;
   if(!gtk_audio_graph_focus_block(id) && browser && GTK_IS_LABEL(browser->status))
      gtk_label_set_text(GTK_LABEL(browser->status),
         "Local Routing opened, but this block is not in its current graph snapshot.");
}

typedef struct {
   char *profile, *owner, *label, *id;
} resource_remote_jump_t;
static void resource_remote_jump_free(gpointer data) {
   resource_remote_jump_t *jump=data;
   if(!jump) return;
   g_free(jump->profile);
   g_free(jump->owner);
   g_free(jump->label);
   g_free(jump->id);
   g_free(jump);
}
static void resource_inspect_in_script_console(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   resource_remote_jump_t *target=g_object_get_data(G_OBJECT(item),"resource-script-target");
   if(target && target->id && *target->id)
      gtk_scripts_debug_open_context(target->profile,target->id);
}
static void resource_find_in_remote_routing(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   resource_remote_jump_t *jump=g_object_get_data(G_OBJECT(item),"resource-remote-jump");
   if(!jump || !jump->profile || !jump->id) return;
   if(!gtk_server_routing_focus_block(jump->profile,jump->owner,jump->label,jump->id)
      && browser && GTK_IS_LABEL(browser->status))
      gtk_label_set_text(GTK_LABEL(browser->status),
         "Remote Routing opened or requested; block not yet available in its cached graph.");
}

/* Context actions operate on the clicked subtree only, not other sites. */
static void resource_subtree_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;

   if (!browser) {
      return;
   }
   GtkTreeRowReference *ref = g_object_get_data(G_OBJECT(item), "resource-row");
   GtkTreePath *path = ref ? gtk_tree_row_reference_get_path(ref) : NULL;

   if (!path) {
      return;
   }

   if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "collapse"))) {
      gtk_tree_view_collapse_row(GTK_TREE_VIEW(browser->tree), path);
   } else {
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), path, TRUE);
   }
   gtk_tree_path_free(path);
}

static void resource_subtree_menu_item(GtkWidget *menu, GtkTreeModel *model, GtkTreePath *path, const char *label, gboolean collapse) {
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   GtkTreeRowReference *ref = gtk_tree_row_reference_new(model, path);
   g_object_set_data_full(G_OBJECT(item), "resource-row", ref, (GDestroyNotify)gtk_tree_row_reference_free);
   g_object_set_data(G_OBJECT(item), "collapse", GINT_TO_POINTER(collapse));
   g_signal_connect(item, "activate", G_CALLBACK(resource_subtree_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

typedef struct {
   char profile[128];
   char owner[37]; /* empty for directly connected local server */
   char alias[128];
   char action[24];
} resource_server_command_t;
static void resource_server_command(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const resource_server_command_t *command =
      g_object_get_data(G_OBJECT(item), "rr-server-command");
   if (!command || !*command->profile ||
       !rrclient_connection_state(command->profile)) {
      return;
   }
   if (!strcmp(command->action, "setup")) {
      dict *request = dict_new();
      if (request) {
         dict_add(request, "scope", "server");
         dict_add(request, "profile", command->profile);
         dict_add(request, "owner", command->owner);
         event_emit_dict("client.setup.wizard.open", NULL, request);
         dict_free(request);
      }
      return;
   }
   if (!strcmp(command->action, "routing")) {
      if (!gtk_server_routing_open_target(command->profile, command->owner,
                                           command->alias)) {
         gtk_label_set_text(GTK_LABEL(browser->status),
                            "Unable to open routing for this server. Check your connection or staged changes.");
      }
      return;
   }
   const gboolean restarting = !strcmp(command->action, "restart");
   const gboolean shutting_down = !strcmp(command->action, "shutdown");
   if (!restarting && !shutting_down) {
      return;
   }
   const char *verb = restarting ? "RESTART" : "SHUTDOWN";
   GtkWidget *dialog = gtk_dialog_new_with_buttons(
      restarting ? "Restart rrserver" : "Shut down rrserver",
      resource_parent(), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Confirm", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   char *warning = g_strdup_printf(
      "%s the rrserver PROCESS on %s?\n"
      "This interrupts active users, audio streams and transmissions.\n"
      "Type %s to confirm. It does not power off or reboot the host.",
      restarting ? "Restart" : "Shut down", command->alias, verb);
   if (*command->owner) {
      gchar *detailed = g_strdup_printf("%s\nDestination UUID: %s", warning, command->owner);
      g_free(warning);
      warning = detailed;
   }
   GtkWidget *message = gtk_label_new(warning);
   gtk_label_set_line_wrap(GTK_LABEL(message), TRUE);
   gtk_label_set_xalign(GTK_LABEL(message), 0);
   gtk_container_add(GTK_CONTAINER(content), message);
   GtkWidget *entry = gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(entry), verb);
   gtk_container_add(GTK_CONTAINER(content), entry);
   gtk_widget_show_all(dialog);
   gboolean confirmed = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT &&
                        !strcmp(gtk_entry_get_text(GTK_ENTRY(entry)), verb);
   gtk_widget_destroy(dialog);
   g_free(warning);
   if (!confirmed) {
      return;
   }
   dict *fields = dict_new();
   if (fields && *command->owner) {
      dict_add(fields, "mesh.owner", command->owner);
   }
   gboolean sent = gtk_admin_command_event(browser->status, command->profile,
                           "server-manage", command->action, NULL, fields);
   dict_free(fields);
   if (sent) {
      gtk_label_set_text(GTK_LABEL(browser->status),
                         "Server lifecycle command sent. Await destination acknowledgement.");
   }
}
static void resource_server_menu_action(GtkWidget *menu, const char *title,
                                        const char *action, const char *profile,
                                        const char *owner, const char *alias) {
   GtkWidget *item = gtk_menu_item_new_with_label(title);
   resource_server_command_t *cmd = g_new0(resource_server_command_t, 1);
   g_strlcpy(cmd->profile, profile, sizeof(cmd->profile));
   g_strlcpy(cmd->owner, owner ? owner : "", sizeof(cmd->owner));
   g_strlcpy(cmd->alias, alias ? alias : profile, sizeof(cmd->alias));
   g_strlcpy(cmd->action, action, sizeof(cmd->action));
   g_object_set_data_full(G_OBJECT(item), "rr-server-command", cmd, g_free);
   g_signal_connect(item, "activate", G_CALLBACK(resource_server_command), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}
static gboolean resource_uuid_context(GtkWidget *tree, GdkEventButton *event, gpointer unused) {
   (void)unused;

   if (event->type != GDK_BUTTON_PRESS || event->button != 3) {
      return FALSE;
   }
   GtkTreePath *path = NULL;

   if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), (int)event->x, (int)event->y, &path, NULL, NULL, NULL)) {
      return FALSE;
   }
   GtkTreeIter iter;
   char *uuid = NULL;
   GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));

   if (!gtk_tree_model_get_iter(model, &iter, path)) {
      gtk_tree_path_free(path);

      return FALSE;
   }
   char *kind = NULL, *profile = NULL, *alias = NULL;
   gtk_tree_model_get(model, &iter, UUID, &uuid, KIND, &kind,
                      PROFILE, &profile, NAME, &alias, -1);
   const gboolean has_children = gtk_tree_model_iter_has_child(model, &iter);
   GtkWidget *menu = gtk_menu_new();
   if (kind && (g_str_has_prefix(kind, "catalog-") || !strcmp(kind, "catalog"))) {
      gchar *row_details = NULL, *row_state = NULL;
      gtk_tree_model_get(model, &iter, DETAILS, &row_details, STATE, &row_state, -1);
      gchar *stable_id=NULL;
      gtk_tree_model_get(model,&iter,BINDING,&stable_id,-1);
      resource_copy_action(menu, "Copy ID / name", stable_id&&*stable_id?stable_id:alias);
      if(!g_strcmp0(kind,"catalog-widget") && stable_id && *stable_id) {
         GtkWidget *jump=gtk_menu_item_new_with_label("Find Widget in Routing");
         g_object_set_data_full(G_OBJECT(jump),"resource-widget-uuid",
            g_strdup(stable_id),g_free);
         g_signal_connect(jump,"activate",G_CALLBACK(resource_find_compact_in_routing),NULL);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),jump);
      }
      if(!g_strcmp0(kind,"catalog-control") && stable_id && *stable_id) {
         /* Existing Local Routing Properties is the sole writer, retaining
          * descriptor validation, ownership and persistence. */
         GtkWidget *edit=gtk_menu_item_new_with_label("Edit in Routing Properties");
         g_object_set_data_full(G_OBJECT(edit),"resource-block-id",g_strdup(stable_id),g_free);
         g_signal_connect(edit,"activate",G_CALLBACK(resource_edit_in_local_routing),NULL);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),edit);
      }
      if((!g_strcmp0(kind,"catalog-block") || !g_strcmp0(kind,"catalog-control"))
         && stable_id && *stable_id) {
         GtkWidget *jump=gtk_menu_item_new_with_label("Find in Routing");
         if(!profile || !*profile) {
            g_object_set_data_full(G_OBJECT(jump),"resource-block-id",
               g_strdup(stable_id),g_free);
            g_signal_connect(jump,"activate",G_CALLBACK(resource_find_in_local_routing),NULL);
         } else {
            resource_remote_jump_t *target=g_new0(resource_remote_jump_t,1);
            target->profile=g_strdup(profile);
            target->id=g_strdup(stable_id);
            target->label=g_strdup(profile);
            /* The nearest site ancestor identifies the *owning* node,
             * not the relay profile that transported this catalog. */
            GtkTreeIter ancestor=iter;
            GtkTreeIter parent;
            while(gtk_tree_model_iter_parent(model,&parent,&ancestor)) {
               char *parent_kind=NULL,*parent_uuid=NULL,*parent_name=NULL;
               gtk_tree_model_get(model,&parent,KIND,&parent_kind,
                  UUID,&parent_uuid,NAME,&parent_name,-1);
               if(!g_strcmp0(parent_kind,"site") && parent_uuid &&
                  g_uuid_string_is_valid(parent_uuid)) {
                  resource_branch *source=g_hash_table_lookup(browser->branches,profile);
                  if(!source || g_strcmp0(source->direct_uuid,parent_uuid))
                     target->owner=g_strdup(parent_uuid);
                  g_free(target->label);
                  target->label=g_strdup(parent_name&&*parent_name?parent_name:profile);
                  g_free(parent_kind);g_free(parent_uuid);g_free(parent_name);
                  break;
               }
               g_free(parent_kind);g_free(parent_uuid);g_free(parent_name);
               ancestor=parent;
            }
            g_object_set_data_full(G_OBJECT(jump),"resource-remote-jump",
               target,resource_remote_jump_free);
            g_signal_connect(jump,"activate",G_CALLBACK(resource_find_in_remote_routing),NULL);
         }
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),jump);
      }
      if(!g_strcmp0(kind,"catalog-block") ||
         !g_strcmp0(kind,"catalog-pin") ||
         !g_strcmp0(kind,"catalog-plugin")) {
         const char *id=stable_id&&*stable_id?stable_id:alias;
         if(id && *id) {
            GtkWidget *script=gtk_menu_item_new_with_label("Inspect in Script Console");
            resource_remote_jump_t *target=g_new0(resource_remote_jump_t,1);
            target->id=g_strdup(id);
            target->profile=g_strdup(profile&&*profile?profile:"This Client");
            g_object_set_data_full(G_OBJECT(script),"resource-script-target",
               target,resource_remote_jump_free);
            g_signal_connect(script,"activate",
               G_CALLBACK(resource_inspect_in_script_console),NULL);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu),script);
         }
      }
      g_free(stable_id);
      gchar *path_text = NULL;
      GtkTreeIter raw;
      gtk_tree_model_filter_convert_iter_to_child_iter(browser->filter, &raw, &iter);
      GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
      do {
         gchar *part = NULL;
         gtk_tree_model_get(GTK_TREE_MODEL(browser->store), &raw, NAME, &part, -1);
         g_ptr_array_add(parts, part);
         GtkTreeIter parent;
         if (!gtk_tree_model_iter_parent(GTK_TREE_MODEL(browser->store), &parent, &raw)) break;
         raw = parent;
      } while (TRUE);
      GString *full = g_string_new(NULL);
      for (gint i = (gint)parts->len - 1; i >= 0; i--) {
         if (full->len) g_string_append(full, " > ");
         g_string_append(full, g_ptr_array_index(parts, (guint)i));
      }
      path_text = g_string_free(full, FALSE);
      resource_copy_action(menu, "Copy Explorer path", path_text);
      GString *info = g_string_new(row_details ? row_details : "");
      if (row_state && *row_state) g_string_append_printf(info, "\nStatus: %s", row_state);
      resource_copy_action(menu, "Copy details", info->str);
      if(!g_strcmp0(kind,"catalog-wire") && row_details &&
         (g_str_has_prefix(row_details,"wire audio ") ||
          g_str_has_prefix(row_details,"wire typed "))) {
         gchar **parts=g_strsplit(row_details," · ",2);
         resource_copy_action(menu,"Copy Splice / Wire Reference",parts[0]);
         g_strfreev(parts);
      }
      g_string_free(info, TRUE);
      g_ptr_array_free(parts, TRUE);
      g_free(path_text);
      g_free(row_details);
      g_free(row_state);
   }

   if (has_children) {
      resource_subtree_menu_item(menu, model, path, "Expand this subtree", FALSE);
      resource_subtree_menu_item(menu, model, path, "Collapse this subtree", TRUE);
   }
   gtk_tree_path_free(path);

   /* These are server-node rows in the signed resource tree, not rigs or
    * groups. Direct site identity is on the branch; remote sites carry
    * their own distinct node UUID. */
   const rrconn_t *connection = profile ? rrclient_connection_find(profile) : NULL;
   gboolean can_configure = kind &&
      (!strcmp(kind, "site") || !strcmp(kind, "server")) &&
      connection && connection->is_ws && connection->authenticated &&
      rrclient_connection_state(profile) > 0 &&
      (strcmp(kind, "site") || (uuid && g_uuid_string_is_valid(uuid)));
   if (can_configure) {
      resource_branch *branch = g_hash_table_lookup(browser->branches, profile);
      const char *identity = uuid && g_uuid_string_is_valid(uuid) ? uuid :
                             branch && branch->direct_uuid &&
                             g_uuid_string_is_valid(branch->direct_uuid) ?
                             branch->direct_uuid : "";
      gboolean direct = branch && branch->direct_uuid && *identity &&
                        !strcmp(identity, branch->direct_uuid);
      const char *remote_owner = !direct && *identity ? identity : "";
      GtkWidget *configure = gtk_menu_item_new_with_label("Configure Server");
      GtkWidget *submenu = gtk_menu_new();
      resource_server_menu_action(submenu, "Setup Wizard", "setup",
                                  profile, remote_owner, alias);
      resource_server_menu_action(submenu, "Routing Editor", "routing",
                                  profile, remote_owner, alias);
      GtkWidget *manage = gtk_menu_item_new_with_label("Manage");
      GtkWidget *manage_menu = gtk_menu_new();
      resource_server_menu_action(manage_menu, "Restart", "restart",
                                  profile, remote_owner, alias);
      resource_server_menu_action(manage_menu, "Shutdown", "shutdown",
                                  profile, remote_owner, alias);
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(manage), manage_menu);
      gtk_menu_shell_append(GTK_MENU_SHELL(submenu), manage);
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(configure), submenu);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), configure);
   }
   g_free(kind);
   g_free(profile);
   g_free(alias);

   const gboolean has_uuid = uuid && *uuid;

   if (has_uuid) {
      if (has_children) {
         gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
      }
      GtkWidget *copy = gtk_menu_item_new_with_label("Copy UUID");
      g_object_set_data_full(G_OBJECT(copy), "resource-full-uuid", uuid, g_free);
      g_signal_connect(copy, "activate", G_CALLBACK(resource_uuid_copy), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy);
   } else {
      g_free(uuid);
   }

   GList *menu_children = gtk_container_get_children(GTK_CONTAINER(menu));
   gboolean menu_empty = menu_children == NULL;
   g_list_free(menu_children);
   if (!has_children && !has_uuid && menu_empty) {
      gtk_widget_destroy(menu);

      return FALSE;
   }
   gtk_widget_show_all(menu);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   /* A context event can outlive its originating GdkWindow when the
    * resource tree is refreshed or a tab is switched while opening the
    * menu. gtk_menu_popup_at_pointer() requires a valid event window. */
   if (event->window && GDK_IS_WINDOW(event->window) &&
       !gdk_window_is_destroyed(event->window)) {
      gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   } else if (gtk_widget_get_realized(tree) && gtk_widget_get_window(tree)) {
      gtk_menu_popup_at_widget(GTK_MENU(menu), tree,
                               GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST,
                               NULL);
   } else {
      gtk_widget_destroy(menu);
      return FALSE;
   }

   return TRUE;
}

/* Arrow keys operate on the selected branch in the filtered tree model. Leave normal GTK navigation intact for leaf rows. */
static gboolean resource_tree_arrow(GtkWidget *widget, GdkEventKey *event, gpointer unused) {
   (void)unused;

   if (event->keyval != GDK_KEY_Left && event->keyval != GDK_KEY_Right) {
      return FALSE;
   }

   if (event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) {
      return FALSE;
   }

   GtkTreeView *view = GTK_TREE_VIEW(widget);
   GtkTreePath *path = NULL;
   gtk_tree_view_get_cursor(view, &path, NULL);

   if (!path) {
      return FALSE;
   }

   GtkTreeModel *model = gtk_tree_view_get_model(view);
   GtkTreeIter iter;
   gboolean branch = gtk_tree_model_get_iter(model, &iter, path) && gtk_tree_model_iter_has_child(model, &iter);
   gboolean handled = FALSE;

   if (branch) {
      if (event->keyval == GDK_KEY_Left) {
         if (gtk_tree_view_row_expanded(view, path)) {
            gtk_tree_view_collapse_row(view, path);
         }
         handled = TRUE;
      } else {
         gtk_tree_view_expand_row(view, path, FALSE);
         handled = TRUE;
      }
   }
   gtk_tree_path_free(path);

   return handled;
}

static void resource_row_activated(GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *column, gpointer unused) {
   (void)column;
   (void)unused;
   GtkTreeIter iter;
   GtkTreeModel *model = gtk_tree_view_get_model(view);

   if (!gtk_tree_model_get_iter(model, &iter, path)) {
      return;
   }
   char *kind = NULL, *control = NULL, *profile = NULL, *state = NULL;
   gtk_tree_model_get(model, &iter, KIND, &kind, ACTION, &control, PROFILE, &profile, SERVER_STATE, &state, -1);

   if (!g_strcmp0(kind, "catalog-widget")) {
      gchar *widget_uuid=NULL;
      gtk_tree_model_get(model,&iter,BINDING,&widget_uuid,-1);
      if(widget_uuid && *widget_uuid)
         (void)gtk_audio_graph_focus_compact(widget_uuid);
      g_free(widget_uuid);
   } else if (!g_strcmp0(kind, "catalog-control")) {
      gchar *block_id=NULL;
      gtk_tree_model_get(model,&iter,BINDING,&block_id,-1);
      if(block_id && *block_id) {
         if(!gtk_audio_graph_edit_block_properties(block_id) && browser &&
            GTK_IS_LABEL(browser->status))
            gtk_label_set_text(GTK_LABEL(browser->status),
               "Control owner is absent from the current Local Routing snapshot.");
      }
      g_free(block_id);
   } else if (!g_strcmp0(kind, "cluster-node")) {
      resource_health_jump(model, &iter);
   } else if (!g_strcmp0(kind, "user") || !g_strcmp0(kind, "room")) {
      char *name = NULL;
      gtk_tree_model_get(model, &iter, NAME, &name, -1);
      gtk_admin_open_resource(profile, kind, name);
      g_free(name);
   } else if (!g_strcmp0(kind, "rig-menu-item")) {
      char *name = NULL, *service = NULL;
      gtk_tree_model_get(model, &iter, NAME, &name, SERVICE, &service, -1);
      resource_menu_open(model, &iter, profile, name, service);
      g_free(name);
      g_free(service);
   } else if (g_strcmp0(kind, "rig-control") == 0 && control && *control) {
      char *name = NULL;
      gtk_tree_model_get(model, &iter, NAME, &name, -1);
      resource_rig_control_dialog(model, &iter, profile, name, control);
      g_free(name);
   } else if (g_strcmp0(kind, "control") == 0 && control && *control) {
      if (g_strcmp0(state, "owner-server-only") == 0) {
         gtk_label_set_text(GTK_LABEL(browser->status), "Linked-node control discovered. Routed control requests are not implemented yet.");
      } else {
         gtk_admin_open_control_on_server(profile, control);
      }
   }
   g_free(kind);
   g_free(control);
   g_free(profile);
   g_free(state);
}

static void resource_selection(GtkTreeSelection *selection, gpointer data) {
   (void)data;

   if (!browser) {
      return;
   }
   GtkTreeModel *model;
   GtkTreeIter iter;

   for (unsigned i = 0; i < BUTTONS; i++) {
      gtk_widget_set_sensitive(browser->buttons[i], FALSE);
   }

   if (!gtk_tree_selection_get_selected(selection, &model, &iter)) {
      gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(browser->details)), "Select a resource to inspect its details.", -1);

      return;
   }
   char *profile, *kind, *room, *uuid, *service, *binding, *state, *ours, *details;
   gtk_tree_model_get(model, &iter, PROFILE, &profile, KIND, &kind, ROOM, &room, UUID, &uuid, SERVICE, &service, BINDING, &binding, STATE, &state, OURS, &ours,
                      DETAILS, &details, -1);
   resource_branch *selected_branch = profile ? g_hash_table_lookup(browser->branches, profile) : NULL;
   /* Only a genuine tree selection, not the two-second UI tick, may
    * demand-load a remote inventory. Cached rows remain visible meanwhile. */
   if (GPOINTER_TO_INT(data) && selected_branch && selected_branch->online &&
       !selected_branch->loading && !selected_branch->loaded &&
       !selected_branch->irc && !selected_branch->inventory_push) {
      resource_refresh(selected_branch);
   }
   bool online = selected_branch && selected_branch->online;
   gboolean joined = FALSE;
   gtk_tree_model_get(model, &iter, JOINED, &joined, -1);
   gtk_button_set_label(GTK_BUTTON(browser->buttons[ROOM_BUTTON]), !strcmp(kind, "irc-channel") ? joined ? "Leave channel" : "Join channel"
                                                                   : joined                     ? "Leave room"
                                                                                                : "Join room");
   gtk_widget_set_sensitive(browser->buttons[ROOM_BUTTON], online && room && *room);
   bool media = uuid && *uuid && (!strcmp(kind, "media") || !strcmp(kind, "gps"));
   bool objects = !strcmp(kind, "site") || !strcmp(kind, "rig") || !strcmp(kind, "vfo") || !strcmp(kind, "server");
   bool subscribed = ours && (strstr(ours, "Subscribed") || !strcmp(ours, "Subscribed"));
   gtk_button_set_label(GTK_BUTTON(browser->buttons[SUB_BUTTON]), objects      ? subscribed ? "Stop server object updates" : "Subscribe server object updates"
                                                                  : subscribed ? "Unsubscribe media"
                                                                               : "Subscribe media");
   gtk_widget_set_tooltip_text(browser->buttons[SUB_BUTTON],
                               objects ? "Object updates cover this whole server; media subscriptions are separate." : "Manage the selected stream.");
   gtk_widget_set_sensitive(browser->buttons[SUB_BUTTON], online && (objects || (media && !(ours && strstr(ours, "Not discovered")))));
   bool local_port = !strcmp(kind, "local") || !strcmp(kind, "local-port") || !strcmp(kind, "device");
   gtk_button_set_label(GTK_BUTTON(browser->buttons[SERIAL_BUTTON]), local_port            ? "Configure local port"
                                                                     : binding && *binding ? "Disconnect serial"
                                                                                           : "Connect serial");
   gtk_widget_set_sensitive(browser->buttons[SERIAL_BUTTON],
                            local_port || (binding && *binding) || (online && service && *service && g_ascii_strcasecmp(state ? state : "", "busy")));
   gtk_button_set_label(GTK_BUTTON(browser->buttons[TERMINAL_BUTTON]), "Open Terminal");
   gtk_widget_set_sensitive(browser->buttons[TERMINAL_BUTTON], (!strcmp(kind, "device")) ||
                                                                  (!strcmp(kind, "local-port") && rr_serial_find(binding && *binding ? binding : "")) ||
                                                                  (binding && *binding && rr_serial_find(binding)) || (online && service && *service));
   gtk_button_set_label(GTK_BUTTON(browser->buttons[SERVER_BUTTON]), online ? "Disconnect server" : "Connect server");
   gtk_widget_set_sensitive(browser->buttons[SERVER_BUTTON], profile && *profile);
   GString *text = g_string_new(details ? details : "");
   char *coordinates = NULL;
   gtk_tree_model_get(model, &iter, COORDINATES, &coordinates, -1);

   if (coordinates && *coordinates && g_strcmp0(kind, "rig") && g_strcmp0(kind, "gps")) {
      char *position = resource_location_details(coordinates, NULL, FALSE);

      if (*position) {
         g_string_append_printf(text, "\n%s", position);
      }
      g_free(position);
   }
   g_free(coordinates);
   g_string_append_printf(text, "\nStatus: %s\nYour state: %s", state ? state : "", ours ? ours : "");

   if (profile && *profile) {
      g_string_append_printf(text, "\nServer: %s", profile);
   }

   if (room && *room) {
      g_string_append_printf(text, "\nRoom: %s", room);
   }

   if (uuid && *uuid) {
      char *short_uuid = resource_uuid_display(uuid);
      g_string_append_printf(text, "\nUUID: %s\n\n", short_uuid);
      g_free(short_uuid);

      if (online) {
         dict *request = dict_new();
         dict_add(request, "profile", profile);
         dict_add(request, "uuid", uuid);
         char *json = dict2json(request);

         if (json) {
            event_emit("client.resources.details-request", NULL, json);
            free(json);
         }
         dict_free(request);
      }
   }
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(browser->details));
   GtkTextIter start, end;
   gtk_text_buffer_get_bounds(buffer, &start, &end);
   char *old = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);

   if (strcmp(old, text->str)) {
      gtk_text_buffer_set_text(buffer, text->str, -1);
   }
   g_free(old);
   g_string_free(text, TRUE);
   g_free(profile);
   g_free(kind);
   g_free(room);
   g_free(uuid);
   g_free(service);
   g_free(binding);
   g_free(state);
   g_free(ours);
   g_free(details);
}

struct resource_action {
   const char *action, *value, *name, *device;
};
static void resource_clicked(GtkButton *button, gpointer data) {
   (void)data;
   GtkTreeModel *model;
   GtkTreeIter iter;

   if (!browser || !gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), &model, &iter)) {
      return;
   }
   char *profile, *kind, *room, *uuid, *service, *binding, *ours;
   gtk_tree_model_get(model, &iter, PROFILE, &profile, KIND, &kind, ROOM, &room, UUID, &uuid, SERVICE, &service, BINDING, &binding, OURS, &ours, -1);
   int which = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "resource-action"));
   bool refresh_after = false;
   resource_branch *selected_branch = profile ? g_hash_table_lookup(browser->branches, profile) : NULL;
   bool online = selected_branch && selected_branch->online;

   if (which == TERMINAL_BUTTON) {
      char *endpoint = NULL;

      if (binding && *binding && rr_serial_find(binding)) {
         endpoint = g_strdup(binding);
      } else if (!strcmp(kind, "local-port")) {
         char *name = NULL;
         gtk_tree_model_get(model, &iter, NAME, &name, -1);

         if (name && rr_serial_find(name)) {
            endpoint = g_strdup(name);
         }
         g_free(name);
      } else if (!strcmp(kind, "device")) {
         char *name = NULL, *path = NULL;
         gtk_tree_model_get(model, &iter, NAME, &name, DETAILS, &path, -1);

         if (name && path && rr_sercom_attach(name, "local.raw", path)) {
            endpoint = g_strdup(name);
         }
         g_free(name);
         g_free(path);
      } else if (online && service && *service) {
         endpoint = gtk_serial_attach_named(resource_parent(), profile, service);
      }

      if (endpoint) {
         char *resource_name = NULL;
         gtk_tree_model_get(model, &iter, NAME, &resource_name, -1);
         char *human = NULL;

         if (resource_name && *resource_name) {
            /* Media names are human-readable; UUID service remains internal. */
            if (!strcmp(kind, "media") && g_str_has_suffix(resource_name, ".gps.rx")) {
               human = g_strdup_printf("%.*s.gps-out", (int)(strlen(resource_name) - strlen(".gps.rx")), resource_name);
            } else if (!strcmp(kind, "media") && g_str_has_suffix(resource_name, ".nmea.rx")) {
               human = g_strdup_printf("%.*s.nmea-out", (int)(strlen(resource_name) - strlen(".nmea.rx")), resource_name);
            } else {
               human = g_strdup(resource_name);
            }
         }
         char *label = g_strdup_printf("%s%s%s%s%s", profile && *profile ? profile : "Local", room && *room ? " / " : "", room && *room ? room : "",
                                       human && *human ? " / " : "", human && *human ? human : "");
         gtk_terminal_open_endpoint_labeled(endpoint, label);
         g_free(label);
         g_free(human);
         g_free(resource_name);
         refresh_after = true;
         g_free(endpoint);
      } else {
         gtk_label_set_text(GTK_LABEL(browser->status), "Attach a local endpoint to this resource before opening its terminal.");
      }
   } else if (which == SERVER_BUTTON) {
      if (rrclient_connection_state(profile)) {
         disconnect_server(profile);
      } else {
         connect_server(profile);
      }
   } else if (which == SERIAL_BUTTON && (!strcmp(kind, "local") || !strcmp(kind, "local-port") || !strcmp(kind, "device"))) {
      char *name = NULL;

      if (strcmp(kind, "local")) {
         gtk_tree_model_get(model, &iter, NAME, &name, -1);
      }
      gtk_serial_configure(resource_parent(), name);
      g_free(name);
   } else if (which == SERIAL_BUTTON && binding && *binding) {
      bool ok = rr_sercom_disconnect(binding);
      refresh_after = ok;
      gtk_label_set_text(GTK_LABEL(browser->status), ok ? "Serial endpoint disconnected." : "The serial endpoint is already disconnected.");
   } else if (!online) {
      gtk_label_set_text(GTK_LABEL(browser->status), "Connect to this server before changing its resources.");
   } else if (which == SERIAL_BUTTON && service && *service) {
      refresh_after = gtk_serial_attach(resource_parent(), profile, service);
   } else {
      struct resource_action action = {0};
      bool objects = !strcmp(kind, "site") || !strcmp(kind, "rig") || !strcmp(kind, "vfo") || !strcmp(kind, "server");

      if (which == ROOM_BUTTON) {
         gboolean joined = FALSE;
         gtk_tree_model_get(model, &iter, JOINED, &joined, -1);
         action.action = joined ? "part" : "join";
         action.value = room;
      } else {
         bool subscribed = ours && strstr(ours, "Subscribed");
         action.action = objects ? subscribed ? "objects-unsubscribe" : "objects-subscribe" : subscribed ? "unsubscribe" : "subscribe";
         action.value = uuid;
      }

      if ((action.value && *action.value) || objects) {
         dict *request = dict_new();
         dict_add(request, "profile", profile);
         dict_add(request, "action", action.action ? action.action : "");
         dict_add(request, "value", action.value ? action.value : "");
         dict_add(request, "name", action.name ? action.name : "");
         dict_add(request, "device", action.device ? action.device : "");
         char *json = dict2json(request);

         if (json) {
            event_emit("client.resources.action-request", NULL, json);
            free(json);
            gtk_label_set_text(GTK_LABEL(browser->status), "Sending resource action…");
         }
         dict_free(request);
      }
   }

   /* Actions can change authoritative availability (for example serial busy). Refresh once after the queued command, retaining the selected resource. */
   if (browser && refresh_after && profile && *profile) {
      resource_branch *branch = g_hash_table_lookup(browser->branches, profile);

      if (branch && !branch->inventory_push) {
         resource_refresh(branch);
      }
   }
   g_free(profile);
   g_free(kind);
   g_free(room);
   g_free(uuid);
   g_free(service);
   g_free(binding);
   g_free(ours);

   if (browser) {
      resource_tick(browser);
   }
}

static void resource_refresh(resource_branch *branch) {
   if (!branch || branch->irc || branch->loading) {
      return;
   }
   /* Core checks connection availability. GTK must not read rrconn_t fields or run the connection command dispatch itself. */
   event_emit("client.resources.refresh-request", NULL, branch->profile);
}


/* Stable hierarchical row identity survives model recreation and sibling sorts. */
static gchar *resource_inspector_row_key(GtkTreeModel *model, GtkTreeIter *iter) {
   GString *key = g_string_new(NULL);
   GtkTreeIter at = *iter;
   do {
      gchar *name = NULL, *kind = NULL;
      gtk_tree_model_get(model, &at, NAME, &name, KIND, &kind, -1);
      gchar *segment = g_strdup_printf("/%u:%s:%s", (guint)strlen(kind ? kind : ""),
                                      kind ? kind : "", name ? name : "");
      g_string_prepend(key, segment);
      g_free(segment);
      g_free(name); g_free(kind);
      GtkTreeIter parent;
      if (!gtk_tree_model_iter_parent(model, &parent, &at)) break;
      at = parent;
   } while (TRUE);
   return g_string_free(key, FALSE);
}

static void resource_inspector_save_tree(GtkTreeModel *model, GtkTreeIter *parent,
                                         GHashTable *expanded) {
   GtkTreeIter child;
   for (gboolean ok = gtk_tree_model_iter_children(model, &child, parent); ok;
        ok = gtk_tree_model_iter_next(model, &child)) {
      GtkTreePath *raw = gtk_tree_model_get_path(model, &child);
      GtkTreePath *visible = resource_view_path(raw);
      if (visible && gtk_tree_view_row_expanded(GTK_TREE_VIEW(browser->tree), visible))
         g_hash_table_add(expanded, resource_inspector_row_key(model, &child));
      if (visible) gtk_tree_path_free(visible);
      gtk_tree_path_free(raw);
      resource_inspector_save_tree(model, &child, expanded);
   }
}

static void resource_inspector_restore_tree(GtkTreeModel *model, GtkTreeIter *parent,
                                            GHashTable *expanded, const char *selected) {
   GtkTreeIter child;
   for (gboolean ok = gtk_tree_model_iter_children(model, &child, parent); ok;
        ok = gtk_tree_model_iter_next(model, &child)) {
      gchar *key = resource_inspector_row_key(model, &child);
      GtkTreePath *raw = gtk_tree_model_get_path(model, &child);
      GtkTreePath *visible = resource_view_path(raw);
      if (visible && g_hash_table_contains(expanded, key))
         gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), visible, FALSE);
      if (visible && selected && !strcmp(selected, key))
         gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), visible);
      resource_inspector_restore_tree(model, &child, expanded, selected);
      if (visible) gtk_tree_path_free(visible);
      gtk_tree_path_free(raw);
      g_free(key);
   }
}

typedef struct {
   GPtrArray *entries;
} resource_property_collect_t;
static bool resource_property_collect(const rr_property_descriptor_t *property, void *user) {
   resource_property_collect_t *ctx = user;
   if (!property || !property->name) return TRUE;
   gchar *description = g_strdup_printf("type=%u · %s · %s%s%s%s%s%s%s%s%s",
      (unsigned)property->type, property->readable ? "readable" : "not readable",
      property->writable ? "writable" : "read-only",
      property->unit && *property->unit ? " · unit=" : "",
      property->unit && *property->unit ? property->unit : "",
      property->group && *property->group ? " · group=" : "",
      property->group && *property->group ? property->group : "",
      property->enum_values && *property->enum_values ? " · choices=" : "",
      property->enum_values && *property->enum_values ? property->enum_values : "",
      property->description && *property->description ? " · " : "",
      property->description && *property->description ? property->description : "");
   g_ptr_array_add(ctx->entries, g_strdup(property->name));
   g_ptr_array_add(ctx->entries, description);
   return TRUE;
}
/* Collect descriptor metadata under the provider lease, then release it
 * before touching GTK. No read() calls or remote property requests. */
static void resource_local_graph_properties(GtkTreeIter *block, const char *id) {
   rr_block_property_binding_t binding = {0};
   if (!rr_block_property_access_begin(id, &binding)) return;
   GPtrArray *fields = g_ptr_array_new_with_free_func(g_free);
   resource_property_collect_t ctx = {fields};
   if (binding.provider && binding.provider->foreach)
      binding.provider->foreach(binding.owner, id, resource_property_collect, &ctx);
   rr_block_property_access_end();
   if (fields->len) {
      GtkTreeIter root;
      gtk_tree_store_append(browser->store, &root, block);
      gtk_tree_store_set(browser->store, &root, NAME, "Properties", KIND, "catalog",
                         PROFILE, "", -1);
      for (guint i = 0; i + 1 < fields->len; i += 2) {
         GtkTreeIter child;
         gtk_tree_store_append(browser->store, &child, &root);
         gtk_tree_store_set(browser->store, &child, NAME, g_ptr_array_index(fields, i),
                            KIND, "catalog-stat", PROFILE, "",
                            DETAILS, g_ptr_array_index(fields, i + 1), -1);
      }
   }
   g_ptr_array_free(fields, TRUE);
}

/* This Client -> Controls is a *projection* of the same live local graph.
 * No duplicated values or writable state live in Explorer; edits route to the
 * generic provider-backed Routing Properties dialog. */
typedef struct {
   char *name, *label, *details, *state;
} resource_graph_control_t;
static void resource_graph_control_free(gpointer value) {
   resource_graph_control_t *p=value;
   if(!p) return;
   g_free(p->name); g_free(p->label); g_free(p->details);
   g_free(p->state); g_free(p);
}
static bool resource_graph_control_collect(const rr_property_descriptor_t *p,void *userdata) {
   GPtrArray *items=userdata;
   if(!p || !p->name || !*p->name || (!p->readable && !p->writable))
      return TRUE;
   /* Mirror all scalar, boolean and enum controls, not individual block IDs
    * or a static list of known audio effects. */
   gboolean scalar=p->type==VAL_BOOL || p->type==VAL_INT || p->type==VAL_UINT ||
      p->type==VAL_LONG || p->type==VAL_ULONG ||
      p->type==VAL_LLONG || p->type==VAL_ULLONG ||
      p->type==VAL_FLOAT || p->type==VAL_DOUBLE ||
      (p->type==VAL_STR && p->enum_values && *p->enum_values);
   if(!scalar) return TRUE;
   resource_graph_control_t *entry=g_new0(resource_graph_control_t,1);
   entry->name=g_strdup(p->name);
   entry->label=g_strdup(p->label&&*p->label?p->label:p->name);
   entry->state=g_strdup(p->writable?"Editable":"Read-only");
   entry->details=g_strdup_printf("Property=%s · type=%u · %s%s%s%s%s%s",
      p->name,(unsigned)p->type,
      p->writable?"writable":"read-only",
      p->unit&&*p->unit?" · unit=":"",
      p->unit&&*p->unit?p->unit:"",
      p->enum_values&&*p->enum_values?" · choices=":"",
      p->enum_values&&*p->enum_values?p->enum_values:"",
      p->description&&*p->description?p->description:"");
   g_ptr_array_add(items,entry);
   return TRUE;
}
typedef struct {
   GtkTreeIter root;
   guint count;
   gboolean created;
} resource_compact_projection_t;
static void resource_compact_control_visit(const char *uuid,const char *label,
   const char *kind,const char *source,uint32_t page,void *userdata) {
   resource_compact_projection_t *ctx=userdata;
   if(!ctx->created) return;
   GtkTreeIter row;
   gtk_tree_store_append(browser->store,&row,&ctx->root);
   gchar *details=g_strdup_printf("Widget UUID=%s · kind=%s · source=%s · page=%u",
      uuid,kind?kind:"",source&&*source?source:"unbound",page);
   gchar *name=g_strdup_printf("%s (%s)",label&&*label?label:uuid,
      kind&&*kind?kind:"control");
   gtk_tree_store_set(browser->store,&row,NAME,name,KIND,"catalog-widget",
      BINDING,uuid,PROFILE,"",STATE,source&&*source?"Bound":"Unbound",
      DETAILS,details,-1);
   g_free(name);g_free(details);
   ctx->count++;
}
static void resource_local_graph_controls_project(const rr_audio_graph_snapshot_t *graph) {
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   GtkTreeIter control_root,child;
   gboolean found=FALSE;
   for(gboolean valid=gtk_tree_model_iter_children(model,&child,&browser->local_root);
       valid;valid=gtk_tree_model_iter_next(model,&child)) {
      gchar *kind=NULL,*name=NULL;
      gtk_tree_model_get(model,&child,KIND,&kind,NAME,&name,-1);
      found=!g_strcmp0(kind,"group")&&!g_strcmp0(name,"Controls");
      g_free(kind);g_free(name);
      if (found) {
         control_root=child;
         break;
      }
   }
   if(!found) {
      gtk_tree_store_append(browser->store,&control_root,&browser->local_root);
      gtk_tree_store_set(browser->store,&control_root,NAME,"Controls",
         KIND,"group",DETAILS,"Cached local graph controls. Double-click to edit in Local Routing.",
         PROFILE,"",-1);
   }
   /* A graph revision is not a control-value revision. Refresh only when
    * source identities/port topology change; never rebuild for PCM counters. */
   guint64 hash=G_GUINT64_CONSTANT(14695981039346656037);
   if(graph) {
      guint nodes=MIN(graph->node_count,RR_AUDIO_GRAPH_MAX_NODES);
      guint ports=MIN(graph->typed_port_count,RR_AUDIO_GRAPH_MAX_TYPED_PORTS);
      for(guint i=0;i<nodes;i++)
         for(const unsigned char *p=(const unsigned char*)graph->nodes[i].id;*p;p++)
            hash=(hash^*p)*G_GUINT64_CONSTANT(1099511628211);
      for(guint i=0;i<ports;i++) {
         hash=(hash^graph->typed_ports[i].node)*G_GUINT64_CONSTANT(1099511628211);
         hash=(hash^graph->typed_ports[i].socket_id)*G_GUINT64_CONSTANT(1099511628211);
         hash=(hash^graph->typed_ports[i].signal_type)*G_GUINT64_CONSTANT(1099511628211);
      }
   } else hash=0;
   hash=(hash^gtk_audio_graph_compact_revision())*
      G_GUINT64_CONSTANT(1099511628211);
   if(browser->controls_revision==hash) return;
   browser->controls_revision=hash;
   while(gtk_tree_model_iter_children(model,&child,&control_root))
      gtk_tree_store_remove(browser->store,&child);
   guint count=0, blocks=0;
   if(graph) {
      guint nodes=MIN(graph->node_count,RR_AUDIO_GRAPH_MAX_NODES);
      guint ports=MIN(graph->typed_port_count,RR_AUDIO_GRAPH_MAX_TYPED_PORTS);
      for(guint n=0;n<nodes;n++) {
         const char *id=graph->nodes[n].id;
         GPtrArray *items=g_ptr_array_new_with_free_func(resource_graph_control_free);
         rr_block_property_binding_t binding={0};
         if(rr_block_property_access_begin(id,&binding)) {
            if(binding.provider && binding.provider->foreach)
               binding.provider->foreach(binding.owner,id,resource_graph_control_collect,items);
            rr_block_property_access_end();
         }
         guint control_ports=0;
         for(guint p=0;p<ports;p++)
            if(graph->typed_ports[p].node==n &&
               (graph->typed_ports[p].signal_type==RR_SIGNAL_NUMBER ||
                graph->typed_ports[p].signal_type==RR_SIGNAL_BOOL))
               control_ports++;
         if(!items->len && !control_ports && !g_str_has_prefix(id,"control.")) {
            g_ptr_array_free(items,TRUE);
            continue;
         }
         GtkTreeIter block;
         gtk_tree_store_append(browser->store,&block,&control_root);
         gtk_tree_store_set(browser->store,&block,NAME,id,KIND,"catalog-control",
            BINDING,id,PROFILE,"",STATE,"Local graph",
            DETAILS,"Stable graph control instance. Double-click for its generic Properties.",-1);
         blocks++;
         for(guint i=0;i<items->len;i++) {
            resource_graph_control_t *entry=g_ptr_array_index(items,i);
            GtkTreeIter row;
            gtk_tree_store_append(browser->store,&row,&block);
            gtk_tree_store_set(browser->store,&row,NAME,entry->label,
               KIND,"catalog-control",BINDING,id,ACTION,entry->name,
               PROFILE,"",STATE,entry->state,DETAILS,entry->details,-1);
            count++;
         }
         for(guint p=0;p<ports;p++) {
            const rr_ag_view_port_t *port=&graph->typed_ports[p];
            if(port->node!=n ||
               (port->signal_type!=RR_SIGNAL_NUMBER &&
                port->signal_type!=RR_SIGNAL_BOOL)) continue;
            GtkTreeIter row;
            gtk_tree_store_append(browser->store,&row,&block);
            gchar *name=g_strdup_printf("%s: %s (socket %u)",
               port->output?"Output":"Input",
               *port->label?port->label:"Control",port->socket_id);
            gtk_tree_store_set(browser->store,&row,NAME,name,KIND,"catalog-control",
               BINDING,id,PROFILE,"",STATE,
               port->signal_type==RR_SIGNAL_BOOL?"Boolean":"Numeric",
               DETAILS,port->output?
                  "Graph output signal, not a writable property.":
                  "Graph input control pin; connect a control source in Local Routing.",-1);
            g_free(name);count++;
         }
         g_ptr_array_free(items,TRUE);
      }
   }
   resource_compact_projection_t compact={0};
   gtk_tree_store_append(browser->store,&compact.root,&control_root);
   compact.created=TRUE;
   gtk_tree_store_set(browser->store,&compact.root,NAME,"Routing Widgets",
      KIND,"group",PROFILE,"",
      DETAILS,"Local Routing knobs, sliders, toggles and selectors by stable widget UUID.",-1);
   gtk_audio_graph_compact_foreach(resource_compact_control_visit,&compact);
   if(!compact.count) gtk_tree_store_remove(browser->store,&compact.root);
   gchar *summary=g_strdup_printf("%u graph blocks · %u typed/property entries · %u widgets",
      blocks,count,compact.count);
   gtk_tree_store_set(browser->store,&control_root,STATE,summary,-1);
   g_free(summary);
}

/* Explicit local page metadata; never infer ownership from a display label. */
static guint64 resource_local_page_revision(void) {
   guint64 hash = G_GUINT64_CONSTANT(14695981039346656037);
   for(size_t i=0;i<rr_logic_page_count();i++) {
      rr_page_info_t page={0};
      if(!rr_logic_page_at(i,&page)) continue;
      hash = (hash ^ page.id) * G_GUINT64_CONSTANT(1099511628211);
      const char *fields[]={page.name,page.description};
      for(guint f=0;f<G_N_ELEMENTS(fields);f++)
         for(const unsigned char *p=(const unsigned char *)fields[f];*p;p++)
            hash=(hash ^ *p) * G_GUINT64_CONSTANT(1099511628211);
      gchar *key=g_strdup_printf("audio.graph.page.%u.type",page.id);
      gchar *value=rrclient_database_setting_get(key);
      if(value) for(const unsigned char *p=(const unsigned char *)value;*p;p++)
         hash=(hash ^ *p) * G_GUINT64_CONSTANT(1099511628211);
      g_free(key);g_free(value);
   }
   return hash;
}
static const char *resource_page_kind(const char *value) {
   switch(value?g_ascii_strtoull(value,NULL,10):0) {
      case 1:return "GStreamer";
      case 2:return "GNU Radio";
      case 3:return "LV2";
      default:return "Routing";
   }
}
static GHashTable *resource_local_page_project(GtkTreeIter *routing) {
   GHashTable *owners=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,g_free);
   GtkTreeIter pages;
   gtk_tree_store_append(browser->store,&pages,routing);
   gtk_tree_store_set(browser->store,&pages,NAME,"Pages",KIND,"catalog-graph",
      PROFILE,"",STATE,"Local graph pages",-1);
   guint count=0;
   for(size_t i=0;i<rr_logic_page_count();i++) {
      rr_page_info_t page={0};
      if(!rr_logic_page_at(i,&page)) continue;
      count++;
      gchar *key=g_strdup_printf("audio.graph.page.%u.type",page.id);
      gchar *value=rrclient_database_setting_get(key);
      const char *kind=resource_page_kind(value);
      GtkTreeIter row,*blocks=g_new0(GtkTreeIter,1);
      gtk_tree_store_append(browser->store,&row,&pages);
      gchar *details=g_strdup_printf("Page ID: %u · type: %s%s%s",
         page.id,kind,*page.description?" · ":"",
         page.description);
      gtk_tree_store_set(browser->store,&row,NAME,
         *page.name?page.name:"(unnamed page)",
         KIND,"catalog-graph",STATE,kind,DETAILS,details,PROFILE,"",-1);
      gtk_tree_store_append(browser->store,blocks,&row);
      gtk_tree_store_set(browser->store,blocks,NAME,"Blocks",
         KIND,"catalog",PROFILE,"",-1);
      g_hash_table_replace(owners,GUINT_TO_POINTER(page.id),blocks);
      g_free(details);g_free(value);g_free(key);
   }
   gchar *summary=g_strdup_printf("%u pages",count);
   gtk_tree_store_set(browser->store,&pages,STATE,summary,-1);
   g_free(summary);
   return owners;
}

/* Live local graph inspector. GTK owner thread, borrowed routing snapshot. */
static void resource_local_graph_project(void) {
   if (!browser) return;
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   GHashTable *expanded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   gchar *selected_key = NULL;
   GtkTreeModel *selected_model = NULL;
   GtkTreeIter selected_iter;
   if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)),
                                       &selected_model, &selected_iter)) {
      GtkTreeIter raw_selected;
      gtk_tree_model_filter_convert_iter_to_child_iter(browser->filter,
                                                       &raw_selected, &selected_iter);
      gchar *key = resource_inspector_row_key(model, &raw_selected);
      if (g_str_has_prefix(key, "/5:local:This Client/13:catalog-graph:Routing"))
         selected_key = key;
      else
         g_free(key);
   }
   GtkTreeIter iter;
   for (gboolean ok = gtk_tree_model_iter_children(model, &iter, &browser->local_root);
        ok; ok = gtk_tree_model_iter_next(model, &iter)) {
      char *kind = NULL, *name = NULL;
      gtk_tree_model_get(model, &iter, KIND, &kind, NAME, &name, -1);
      gboolean match = !g_strcmp0(kind, "catalog-graph") && !g_strcmp0(name, "Routing");
      g_free(kind); g_free(name);
      if (match) {
         GtkTreePath *raw = gtk_tree_model_get_path(model, &iter);
         GtkTreePath *visible = resource_view_path(raw);
         if (visible && gtk_tree_view_row_expanded(GTK_TREE_VIEW(browser->tree), visible))
            g_hash_table_add(expanded, resource_inspector_row_key(model, &iter));
         if (visible) gtk_tree_path_free(visible);
         gtk_tree_path_free(raw);
         resource_inspector_save_tree(model, &iter, expanded);
         gtk_tree_store_remove(browser->store, &iter);
         break;
      }
   }
   GtkTreeIter root;
   gtk_tree_store_append(browser->store, &root, &browser->local_root);
   gtk_tree_store_set(browser->store, &root, NAME, "Routing", KIND, "catalog-graph",
                      PROFILE, "", STATE, "Local graph", -1);
   GHashTable *page_owners=resource_local_page_project(&root);
   const rr_audio_graph_snapshot_t *g = gtk_audio_routing_snapshot_view();
   resource_local_graph_controls_project(g);
   if (!g) {
      gtk_tree_store_set(browser->store, &root, STATE, "No snapshot",
         DETAILS, "Open Local Routing, then refresh Explorer.", -1);
      g_hash_table_destroy(page_owners);
      g_hash_table_destroy(expanded);
      g_free(selected_key);
      return;
   }
   guint nodes = MIN(g->node_count, RR_AUDIO_GRAPH_MAX_NODES);
   guint links = MIN(g->link_count, RR_AUDIO_GRAPH_MAX_LINKS);
   guint ports = MIN(g->typed_port_count, RR_AUDIO_GRAPH_MAX_TYPED_PORTS);
   guint wires = MIN(g->typed_wire_count, RR_AUDIO_GRAPH_MAX_TYPED_WIRES);
   gchar *detail = g_strdup_printf("%u blocks · %u PCM links · %u typed pins · %u typed wires",
                                   nodes, links, ports, wires);
   gtk_tree_store_set(browser->store, &root, STATE, detail, -1);
   g_free(detail);
   GtkTreeIter stats, unassigned, connections;
   gboolean have_unassigned=FALSE;
   gtk_tree_store_append(browser->store, &stats, &root);
   detail = g_strdup_printf("Snapshot capacity: %zu bytes; nodes=%u, PCM links=%u, typed ports=%u, typed wires=%u. Excludes runtime buffers and GTK rows.",
                            sizeof(*g), nodes, links, ports, wires);
   gtk_tree_store_set(browser->store, &stats, NAME, "Size and counts", KIND, "catalog-stat",
                      DETAILS, detail, PROFILE, "", -1);
   g_free(detail);
   for (guint n = 0; n < nodes; n++) {
      const rr_ag_view_node_t *node = &g->nodes[n];
      guint page_id=rr_logic_page_of(node->id);
      GtkTreeIter *parent=g_hash_table_lookup(page_owners,GUINT_TO_POINTER(page_id));
      if(!parent) {
         if(!have_unassigned) {
            gtk_tree_store_append(browser->store,&unassigned,&root);
            gtk_tree_store_set(browser->store,&unassigned,
               NAME,"Unassigned / runtime blocks",KIND,"catalog-graph",
               STATE,"No page association",PROFILE,"",-1);
            have_unassigned=TRUE;
         }
         parent=&unassigned;
      }
      GtkTreeIter block;
      gtk_tree_store_append(browser->store, &block, parent);
      gchar *pcm = node->pcm_telemetry_valid ?
         g_strdup_printf("queue=%u ms · dropped=%" G_GUINT64_FORMAT
                         " · starvation=%" G_GUINT64_FORMAT,
                         node->queued_ms, node->dropped_frames, node->starvation_events) :
         g_strdup("PCM telemetry unavailable");
      gchar *queue_range = node->queue_range_valid ?
         g_strdup_printf(" · queue range=%u–%u ms", node->queue_min_ms, node->queue_max_ms) :
         g_strdup(" · queue range unavailable");
      detail = g_strdup_printf("ID=%s · type=%u · health=%u · rate=%u Hz%s · channels=%u · %s%s%s",
                                node->id, (unsigned)node->type, (unsigned)node->health,
                                node->rate_hz, node->rate_requested ? " (requested)" : "",
                                node->channels, pcm, queue_range,
                                node->resampling ? " · resampling" : "");
      g_free(pcm);
      g_free(queue_range);
      gtk_tree_store_set(browser->store, &block, NAME, node->id, KIND, "catalog-block",
                         STATE, node->read_only ? "Read-only" : "Local", DETAILS, detail,
                         BINDING, node->id, PROFILE, "", -1);
      g_free(detail);
      resource_local_graph_properties(&block, node->id);
      GtkTreeIter neighbors;
      gboolean have_neighbors=FALSE;
      for(guint l=0;l<links;l++) {
         const rr_ag_view_link_t *wire=&g->links[l];
         if(wire->src>=nodes || wire->dst>=nodes ||
            (wire->src!=n && wire->dst!=n)) continue;
         if(!have_neighbors) {
            gtk_tree_store_append(browser->store,&neighbors,&block);
            gtk_tree_store_set(browser->store,&neighbors,NAME,"Connected To",
               KIND,"catalog",PROFILE,"",-1);
            have_neighbors=TRUE;
         }
         gboolean outgoing=wire->src==n;
         const char *peer=g->nodes[outgoing?wire->dst:wire->src].id;
         GtkTreeIter edge;
         gtk_tree_store_append(browser->store,&edge,&neighbors);
         gchar *label=g_strdup_printf("%s %s",outgoing?"→":"←",peer);
         gchar *message=g_strdup_printf(
            "wire audio %s > %s · kind=%u · src channels=%u · dst channels=%u%s",
            g->nodes[wire->src].id,g->nodes[wire->dst].id,
            (unsigned)wire->kind,wire->src_channels,wire->dst_channels,
            wire->inactive?" · inactive":"");
         gtk_tree_store_set(browser->store,&edge,NAME,label,
            KIND,"catalog-wire",STATE,wire->inactive?"Inactive":"Connected",
            DETAILS,message,PROFILE,"",-1);
         g_free(label);g_free(message);
      }
      for(guint w=0;w<wires;w++) {
         const rr_ag_view_typed_wire_t *wire=&g->typed_wires[w];
         if(wire->src>=nodes || wire->dst>=nodes ||
            (wire->src!=n && wire->dst!=n)) continue;
         if(!have_neighbors) {
            gtk_tree_store_append(browser->store,&neighbors,&block);
            gtk_tree_store_set(browser->store,&neighbors,NAME,"Connected To",
               KIND,"catalog",PROFILE,"",-1);
            have_neighbors=TRUE;
         }
         gboolean outgoing=wire->src==n;
         const char *peer=g->nodes[outgoing?wire->dst:wire->src].id;
         GtkTreeIter edge;
         gtk_tree_store_append(browser->store,&edge,&neighbors);
         gchar *label=g_strdup_printf("%s %s",outgoing?"→":"←",peer);
         gchar *message=g_strdup_printf(
            "wire typed %s/socket.%u > %s/socket.%u · signal=%u · wire ID=%" G_GUINT64_FORMAT,
            g->nodes[wire->src].id,wire->source_socket,
            g->nodes[wire->dst].id,wire->destination_socket,
            wire->signal_type,wire->wire_id);
         gtk_tree_store_set(browser->store,&edge,NAME,label,
            KIND,"catalog-wire",STATE,"Connected",DETAILS,message,PROFILE,"",-1);
         g_free(label);g_free(message);
      }
      for (guint p = 0; p < ports; p++) {
         const rr_ag_view_port_t *pin = &g->typed_ports[p];
         if (pin->node != n) continue;
         GtkTreeIter row;
         gtk_tree_store_append(browser->store, &row, &block);
         gchar *id = g_strdup_printf("%s/socket.%u", node->id, pin->socket_id);
         detail = g_strdup_printf("Socket=%u · label=%s · %s · signal=%u · rate=%u Hz · mix=%s",
                                  pin->socket_id, pin->label, pin->output ? "OUT" : "IN",
                                  pin->signal_type, pin->rate_hz, pin->allow_mix ? "yes" : "no");
         gtk_tree_store_set(browser->store, &row, NAME, id, KIND, "catalog-pin",
                            STATE, pin->output ? "Output" : "Input", DETAILS, detail,
                            PROFILE, "", -1);
         g_free(id); g_free(detail);
      }
      /* Only advertise PCM pins observed in the real connection topology. */
      for (guint output = 0; output < 2; output++) {
         unsigned mask = 0;
         for (guint l = 0; l < links; l++) {
            const rr_ag_view_link_t *link = &g->links[l];
            if (output && link->src == n) mask |= link->src_channels;
            if (!output && link->dst == n) mask |= link->dst_channels;
         }
         for (unsigned channel = RR_AG_CHANNEL_LEFT; channel <= RR_AG_CHANNEL_RIGHT; channel <<= 1) {
            if (!(mask & channel)) continue;
            char id[160];
            if (!rr_audio_graph_pcm_port_address(node, output, channel, id, sizeof(id))) continue;
            GtkTreeIter row;
            gtk_tree_store_append(browser->store, &row, &block);
            detail = g_strdup_printf("ID=%s · PCM %s · rate=%u Hz · format=%u",
                                     id, output ? "output" : "input",
                                     node->rate_hz, node->sample_format);
            gtk_tree_store_set(browser->store, &row, NAME, id, KIND, "catalog-pin",
                               STATE, output ? "Output" : "Input", DETAILS, detail,
                               PROFILE, "", -1);
            g_free(detail);
         }
      }
   }
   gtk_tree_store_append(browser->store, &connections, &root);
   gtk_tree_store_set(browser->store, &connections, NAME, "Connections",
                      KIND, "catalog", PROFILE, "", -1);
   for (guint l = 0; l < links; l++) {
      const rr_ag_view_link_t *wire = &g->links[l];
      if (wire->src >= nodes || wire->dst >= nodes) continue;
      GtkTreeIter row;
      gtk_tree_store_append(browser->store, &row, &connections);
      detail = g_strdup_printf("%s → %s", g->nodes[wire->src].id, g->nodes[wire->dst].id);
      gchar *info = g_strdup_printf("wire audio %s > %s · kind=%u · source channels=%u · target channels=%u",
                                    g->nodes[wire->src].id,g->nodes[wire->dst].id,
                                    (unsigned)wire->kind, wire->src_channels, wire->dst_channels);
      gtk_tree_store_set(browser->store, &row, NAME, detail, KIND, "catalog-wire",
                         STATE, wire->inactive ? "Inactive" : "Connected",
                         DETAILS, info, PROFILE, "", -1);
      g_free(info); g_free(detail);
   }
   for (guint w = 0; w < wires; w++) {
      const rr_ag_view_typed_wire_t *wire = &g->typed_wires[w];
      if (wire->src >= nodes || wire->dst >= nodes) continue;
      GtkTreeIter row;
      gtk_tree_store_append(browser->store, &row, &connections);
      detail = g_strdup_printf("%s/socket.%u → %s/socket.%u",
                               g->nodes[wire->src].id, wire->source_socket,
                               g->nodes[wire->dst].id, wire->destination_socket);
      gchar *info = g_strdup_printf("wire typed %s/socket.%u > %s/socket.%u · wire ID=%" G_GUINT64_FORMAT " · signal=%u",
                                    g->nodes[wire->src].id,wire->source_socket,
                                    g->nodes[wire->dst].id,wire->destination_socket,
                                    wire->wire_id, wire->signal_type);
      gtk_tree_store_set(browser->store, &row, NAME, detail, KIND, "catalog-wire",
                         STATE, "Connected", DETAILS, info, PROFILE, "", -1);
      g_free(info); g_free(detail);
   }
   /* Diagnose only structural inconsistencies proven by this snapshot.
    * Missing registry metadata is unknown, not evidence of a broken wire. */
   GtkTreeIter issues;
   gtk_tree_store_append(browser->store,&issues,&root);
   gtk_tree_store_set(browser->store,&issues,NAME,"Unresolved Resources",
      KIND,"catalog-graph",PROFILE,"",
      DETAILS,"Read-only structural validation of the cached local snapshot.",-1);
   guint invalid_endpoints=0,missing_sockets=0,invalid_pages=0;
   for(guint l=0;l<links;l++) {
      const rr_ag_view_link_t *wire=&g->links[l];
      if(wire->src<nodes && wire->dst<nodes) continue;
      GtkTreeIter row;
      gtk_tree_store_append(browser->store,&row,&issues);
      gchar *label=g_strdup_printf("PCM link %u",l);
      gchar *message=g_strdup_printf("Invalid node index: source=%u destination=%u (node count=%u)",
         wire->src,wire->dst,nodes);
      gtk_tree_store_set(browser->store,&row,NAME,label,KIND,"catalog-wire",
         STATE,"Invalid endpoint",DETAILS,message,PROFILE,"",-1);
      g_free(label);g_free(message);
      invalid_endpoints++;
   }
   for(guint w=0;w<wires;w++) {
      const rr_ag_view_typed_wire_t *wire=&g->typed_wires[w];
      if(wire->src>=nodes || wire->dst>=nodes) {
         GtkTreeIter row;
         gtk_tree_store_append(browser->store,&row,&issues);
         gchar *label=g_strdup_printf("Typed wire %" G_GUINT64_FORMAT,wire->wire_id);
         gchar *message=g_strdup_printf("Invalid node index: source=%u destination=%u (node count=%u)",
            wire->src,wire->dst,nodes);
         gtk_tree_store_set(browser->store,&row,NAME,label,KIND,"catalog-wire",
            STATE,"Invalid endpoint",DETAILS,message,PROFILE,"",-1);
         g_free(label);g_free(message);
         invalid_endpoints++;
         continue;
      }
      gboolean source_found=FALSE,target_found=FALSE;
      for(guint p=0;p<ports;p++) {
         const rr_ag_view_port_t *port=&g->typed_ports[p];
         if(port->node==wire->src && port->output && port->socket_id==wire->source_socket)
            source_found=TRUE;
         if(port->node==wire->dst && !port->output && port->socket_id==wire->destination_socket)
            target_found=TRUE;
      }
      if(source_found && target_found) continue;
      GtkTreeIter row;
      gtk_tree_store_append(browser->store,&row,&issues);
      gchar *label=g_strdup_printf("Typed wire %" G_GUINT64_FORMAT,wire->wire_id);
      gchar *message=g_strdup_printf("%s/socket.%u → %s/socket.%u · %s%s",
         g->nodes[wire->src].id,wire->source_socket,
         g->nodes[wire->dst].id,wire->destination_socket,
         !source_found?"source socket not registered":" ",
         !target_found?" · target socket not registered":"");
      gtk_tree_store_set(browser->store,&row,NAME,label,KIND,"catalog-wire",
         STATE,"Missing typed socket",DETAILS,message,PROFILE,"",-1);
      g_free(label);g_free(message);
      missing_sockets++;
   }
   for(guint n=0;n<nodes;n++) {
      const rr_ag_view_node_t *node=&g->nodes[n];
      guint page_id=rr_logic_page_of(node->id);
      if(!page_id || g_hash_table_contains(page_owners,GUINT_TO_POINTER(page_id)))
         continue;
      GtkTreeIter row;
      gtk_tree_store_append(browser->store,&row,&issues);
      gchar *message=g_strdup_printf("Block ID=%s references page=%u, which is absent from local page metadata.",
         node->id,page_id);
      gtk_tree_store_set(browser->store,&row,NAME,node->id,KIND,"catalog-block",
         STATE,"Unknown page",DETAILS,message,PROFILE,"",-1);
      g_free(message);
      invalid_pages++;
   }
   gchar *issue_count=g_strdup_printf("%u invalid endpoints · %u missing sockets · %u missing pages",
      invalid_endpoints,missing_sockets,invalid_pages);
   gtk_tree_store_set(browser->store,&issues,STATE,issue_count,-1);
   g_free(issue_count);
   GtkTreePath *root_raw = gtk_tree_model_get_path(model, &root);
   GtkTreePath *root_visible = resource_view_path(root_raw);
   gchar *root_key = resource_inspector_row_key(model, &root);
   if (root_visible && g_hash_table_contains(expanded, root_key))
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), root_visible, FALSE);
   if (root_visible && selected_key && !strcmp(selected_key, root_key))
      gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), root_visible);
   resource_inspector_restore_tree(model, &root, expanded, selected_key);
   g_free(root_key);
   if (root_visible) gtk_tree_path_free(root_visible);
   gtk_tree_path_free(root_raw);
   g_hash_table_destroy(page_owners);
   g_hash_table_destroy(expanded);
   g_free(selected_key);
}

static void resource_refresh_all(GtkButton *button, gpointer data) {
   (void)button;
   (void)data;

   if (!browser) {
      return;
   }

   event_emit("client.resources.status-request", NULL, NULL);
   browser->controls_revision=0; /* Refresh dynamic provider descriptors too. */
   resource_local_plugins_project();
   resource_catalog_local_project(); /* Refresh locally saved IC definitions too. */
   resource_local_graph_project();
   GHashTableIter iter;
   gpointer key, value;
   g_hash_table_iter_init(&iter, browser->branches);
   while (g_hash_table_iter_next(&iter, &key, &value)) {
      resource_refresh(value);
   }
}

static void resource_expand(GtkButton *button, gpointer data) {
   (void)data;

   if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "collapse"))) {
      gtk_tree_view_collapse_all(GTK_TREE_VIEW(browser->tree));
   } else {
      gtk_tree_view_expand_all(GTK_TREE_VIEW(browser->tree));
   }
}

/* Builtin factory descriptors are compile-time catalog metadata, not
 * instantiated graph blocks. Never claim local/remote addon availability
 * from an unloaded module. */
/* GStreamer registry enumeration is local to this process. We never
 * construct plugin elements, inspect live objects, or contact the cluster. */
static void resource_local_gst_factories(GtkTreeIter *plugins) {
   /* Only create collapsible shells. The plugin registry is touched on
    * explicit expansion, never when Explorer opens or the catalog refreshes. */
   const char *names[]={"GStreamer","LV2 (GStreamer provider)"};
   const char *tokens[]={"gst","lv2"};
   for(guint i=0;i<G_N_ELEMENTS(names);i++) {
      GtkTreeIter group,placeholder;
      gtk_tree_store_append(browser->store,&group,plugins);
      gtk_tree_store_set(browser->store,&group,NAME,names[i],
         KIND,"catalog-local-gst-group",STATE,"Expand to enumerate",
         CLIENT_SNAPSHOT,tokens[i],PROFILE,"",-1);
      gtk_tree_store_append(browser->store,&placeholder,&group);
      gtk_tree_store_set(browser->store,&placeholder,NAME,"Expand to inspect local factories",
         KIND,"catalog-placeholder",PROFILE,"",-1);
   }
}
static void resource_local_gst_fill(GtkTreeIter *parent, gboolean want_lv2) {
#ifdef RR_HAVE_GSTREAMER
   if(!gst_is_initialized()) {
      GError *error=NULL;
      gboolean ready=gst_init_check(NULL,NULL,&error);
      if(!ready) {
         gtk_tree_store_set(browser->store,parent,STATE,"Unavailable",
            DETAILS,error?error->message:"GStreamer initialization failed",-1);
         g_clear_error(&error);
         return;
      }
   }
   GList *features=gst_registry_get_feature_list(gst_registry_get(),GST_TYPE_ELEMENT_FACTORY);
   GHashTable *packages=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
   guint count=0;
   for(GList *iter=features;iter;iter=iter->next) {
      GstElementFactory *factory=GST_ELEMENT_FACTORY(iter->data);
      GstPluginFeature *feature=GST_PLUGIN_FEATURE(factory);
      const char *name=gst_plugin_feature_get_name(feature);
      const char *provider=gst_plugin_feature_get_plugin_name(feature);
      gboolean is_lv2=!g_strcmp0(provider,"lv2");
      if(is_lv2!=want_lv2) continue;
      count++;
      GtkTreeIter plugin;
      /* Package groups are assigned after resolving the owning feature. */
      const char *klass=gst_element_factory_get_klass(factory);
      const char *description=gst_element_factory_get_description(factory);
      const char *longname=gst_element_factory_get_longname(factory);
      GstPlugin *owner=provider?gst_registry_find_plugin(gst_registry_get(),provider):NULL;
      const char *version=owner?gst_plugin_get_version(owner):NULL;
      GtkTreeIter *factory_parent=parent;
      if(!want_lv2) {
         const char *package_id=provider&&*provider?provider:"(unknown package)";
         GtkTreeIter *package=g_hash_table_lookup(packages,package_id);
         if(!package) {
            package=g_new(GtkTreeIter,1);
            gtk_tree_store_append(browser->store,package,parent);
            gchar *info=g_strdup_printf("GStreamer plugin: %s · version: %s%s%s",
               package_id,version&&*version?version:"unknown",
               owner&&gst_plugin_get_license(owner)?" · license: ":"",
               owner&&gst_plugin_get_license(owner)?gst_plugin_get_license(owner):"");
            gtk_tree_store_set(browser->store,package,NAME,package_id,
               KIND,"catalog-plugins",STATE,version&&*version?version:"Version unknown",
               DETAILS,info,PROFILE,"",-1);
            g_free(info);
            g_hash_table_insert(packages,g_strdup(package_id),package);
         }
         factory_parent=package;
      }
      gchar *details=g_strdup_printf("Factory ID: %s · provider: %s · version: %s · class: %s · %s",
         name?name:"",provider?provider:"unknown",version&&*version?version:"not advertised",
         klass?klass:"",description?description:"");
      gtk_tree_store_append(browser->store,&plugin,factory_parent);
      gtk_tree_store_set(browser->store,&plugin,NAME,longname&&*longname?longname:name,
         KIND,"catalog-plugin",STATE,"Installed locally",DETAILS,details,
         BINDING,name?name:"",PROFILE,"",-1);
      g_free(details);
      GtkTreeIter field;
#define LOCAL_FACTORY_FIELD(field_name, field_value) do { \
         const char *v=(field_value); \
         if(v&&*v) { \
            gtk_tree_store_append(browser->store,&field,&plugin); \
            gtk_tree_store_set(browser->store,&field,NAME,(field_name), \
               KIND,"catalog-plugin-detail",STATE,v,DETAILS,v,PROFILE,"",-1); \
         } \
      } while(0)
      LOCAL_FACTORY_FIELD("Factory ID",name);
      LOCAL_FACTORY_FIELD("Provider",provider);
      LOCAL_FACTORY_FIELD("Version",version);
      LOCAL_FACTORY_FIELD("Class",klass);
      LOCAL_FACTORY_FIELD("Description",description);
      LOCAL_FACTORY_FIELD("Author",gst_element_factory_get_metadata(factory,GST_ELEMENT_METADATA_AUTHOR));
      LOCAL_FACTORY_FIELD("Documentation",gst_element_factory_get_metadata(factory,GST_ELEMENT_METADATA_DOC_URI));
      if(owner) {
         LOCAL_FACTORY_FIELD("License",gst_plugin_get_license(owner));
         LOCAL_FACTORY_FIELD("Package",gst_plugin_get_package(owner));
         LOCAL_FACTORY_FIELD("Origin",gst_plugin_get_origin(owner));
      }
#undef LOCAL_FACTORY_FIELD
      const GList *pads=gst_element_factory_get_static_pad_templates(factory);
      if(pads) {
         GtkTreeIter pad_group;
         gtk_tree_store_append(browser->store,&pad_group,&plugin);
         gtk_tree_store_set(browser->store,&pad_group,NAME,"Pad templates",
            KIND,"catalog-plugin-detail",PROFILE,"",-1);
         for(const GList *p=pads;p;p=p->next) {
            /* gst_static_caps_get caches parsed caps in this registry-owned template. */
            GstStaticPadTemplate *pad=p->data;
            GtkTreeIter row;
            gtk_tree_store_append(browser->store,&row,&pad_group);
            const char *direction=pad->direction==GST_PAD_SRC?"Output":"Input";
            const char *presence=pad->presence==GST_PAD_ALWAYS?"Always":
               pad->presence==GST_PAD_REQUEST?"Request":"Sometimes";
            GstCaps *caps=gst_static_caps_get(&pad->static_caps);
            gchar *caps_text=caps?gst_caps_to_string(caps):NULL;
            gchar *summary=g_strdup_printf("%s · %s%s%s",
               direction,presence,caps_text?" · caps: ":"",caps_text?caps_text:"");
            gtk_tree_store_set(browser->store,&row,NAME,pad->name_template,
               KIND,"catalog-plugin-detail",STATE,direction,
               DETAILS,summary,PROFILE,"",-1);
            g_free(summary);
            g_free(caps_text);
            if(caps) gst_caps_unref(caps);
         }
      }
      if(owner) gst_object_unref(owner);
   }
   gst_plugin_feature_list_free(features);
   g_hash_table_destroy(packages);
   gchar *summary=g_strdup_printf("%u local factories",count);
   gtk_tree_store_set(browser->store,parent,STATE,summary,-1);
   g_free(summary);
#else
   (void)want_lv2;
   gtk_tree_store_set(browser->store, parent, STATE, "Unavailable",
      DETAILS, "Local GStreamer registry inspection is not enabled in this build. Remote plugin catalogs remain available.", -1);
#endif
}

static void resource_local_plugins_project(void) {
   if(!browser) return;
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   GHashTable *expanded=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   gchar *selected_key=NULL;
   GtkTreeModel *selection_model=NULL;
   GtkTreeIter selection;
   if(gtk_tree_selection_get_selected(
         gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)),
         &selection_model,&selection)) {
      GtkTreeIter raw;
      gtk_tree_model_filter_convert_iter_to_child_iter(browser->filter,&raw,&selection);
      gchar *key=resource_inspector_row_key(model,&raw);
      if(g_str_has_prefix(key,"/5:local:This Client/15:catalog-plugins:Enumerated Plugins"))
         selected_key=key;
      else g_free(key);
   }
   GtkTreeIter old;
   for(gboolean ok=gtk_tree_model_iter_children(model,&old,&browser->local_root);
       ok;ok=gtk_tree_model_iter_next(model,&old)) {
      char *kind=NULL;
      gtk_tree_model_get(model,&old,KIND,&kind,-1);
      gboolean found=!g_strcmp0(kind,"catalog-plugins");
      g_free(kind);
      if(found) {
         GtkTreePath *raw=gtk_tree_model_get_path(model,&old);
         GtkTreePath *visible=resource_view_path(raw);
         if(visible && gtk_tree_view_row_expanded(GTK_TREE_VIEW(browser->tree),visible))
            g_hash_table_add(expanded,resource_inspector_row_key(model,&old));
         if(visible) gtk_tree_path_free(visible);
         gtk_tree_path_free(raw);
         resource_inspector_save_tree(model,&old,expanded);
         gtk_tree_store_remove(browser->store,&old);
         break;
      }
   }
   GtkTreeIter root,core;
   gtk_tree_store_append(browser->store,&root,&browser->local_root);
   gtk_tree_store_set(browser->store,&root,NAME,"Enumerated Plugins",
      KIND,"catalog-plugins",PROFILE,"",STATE,"Local registry",
      DETAILS,"Built-in factory descriptors from the shared core registry. Optional runtime factories appear only when advertised by their owning host.",-1);
   gtk_tree_store_append(browser->store,&core,&root);
   gtk_tree_store_set(browser->store,&core,NAME,"Core",
      KIND,"catalog-plugins",PROFILE,"",-1);
   for(size_t i=0;i<rr_block_builtin_count();i++) {
      const rr_block_descriptor_t *descriptor=rr_block_builtin_at(i);
      if(!descriptor) continue;
      GtkTreeIter item;
      gtk_tree_store_append(browser->store,&item,&core);
      const rr_block_category_info_t *category=rr_block_category_get(descriptor->category);
      gchar *details=g_strdup_printf("Plugin ID: %s · category: %s%s%s · version: not advertised",
         descriptor->plugin_id,
         category?category->label:"Other",
         descriptor->description&&*descriptor->description?" · ":"",
         descriptor->description?descriptor->description:"");
      gtk_tree_store_set(browser->store,&item,NAME,descriptor->label,
         KIND,"catalog-plugin",STATE,"Built-in descriptor",DETAILS,details,
         CLIENT_SNAPSHOT,descriptor->plugin_id,BINDING,descriptor->plugin_id,
         PROFILE,"",-1);
      g_free(details);
      GtkTreeIter field;
      gtk_tree_store_append(browser->store,&field,&item);
      gtk_tree_store_set(browser->store,&field,NAME,"Plugin ID",
         KIND,"catalog-plugin-detail",DETAILS,descriptor->plugin_id,
         STATE,descriptor->plugin_id,PROFILE,"",-1);
      if(category) {
         gtk_tree_store_append(browser->store,&field,&item);
         gtk_tree_store_set(browser->store,&field,NAME,"Category",
            KIND,"catalog-plugin-detail",DETAILS,category->label,
            STATE,category->label,PROFILE,"",-1);
      }
      if(descriptor->description && *descriptor->description) {
         gtk_tree_store_append(browser->store,&field,&item);
         gtk_tree_store_set(browser->store,&field,NAME,"Description",
            KIND,"catalog-plugin-detail",DETAILS,descriptor->description,
            PROFILE,"",-1);
      }
   }
   gchar *count=g_strdup_printf("%zu core descriptors",rr_block_builtin_count());
   gtk_tree_store_set(browser->store,&core,STATE,count,-1);
   gtk_tree_store_set(browser->store,&root,STATE,count,-1);
   g_free(count);
   resource_local_gst_factories(&root);
   GtkTreePath *raw=gtk_tree_model_get_path(model,&root);
   GtkTreePath *visible=resource_view_path(raw);
   gchar *key=resource_inspector_row_key(model,&root);
   if(visible && g_hash_table_contains(expanded,key))
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree),visible,FALSE);
   if(visible && selected_key && !strcmp(selected_key,key))
      gtk_tree_selection_select_path(
         gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)),visible);
   resource_inspector_restore_tree(model,&root,expanded,selected_key);
   g_free(key);
   if(visible) gtk_tree_path_free(visible);
   gtk_tree_path_free(raw);
   g_hash_table_destroy(expanded);
   g_free(selected_key);
}

/* Local compound catalog lives in the client's own database, not in
 * any server inventory. Only its serialized payload is exact; objects
 * created by parsing it and GTK model allocations are not counted here. */
void resource_catalog_local_project(void) {
   if(!browser) return;
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   GtkTreeIter current;
   gboolean exists=FALSE;
   for(gboolean ok=gtk_tree_model_iter_children(model,&current,&browser->local_root);
       ok;ok=gtk_tree_model_iter_next(model,&current)) {
      char *kind=NULL;
      gtk_tree_model_get(model,&current,KIND,&kind,-1);
      exists=!g_strcmp0(kind,"catalog");
      g_free(kind);
      if(exists) break;
   }
   if(exists) gtk_tree_store_remove(browser->store,&current);
   GtkTreeIter root;
   gtk_tree_store_append(browser->store,&root,&browser->local_root);
   gtk_tree_store_set(browser->store,&root,NAME,"Catalog",KIND,"catalog",
      PROFILE,"",STATE,"Local client",DETAILS,"Locally stored compound definitions",-1);
   char *payload=rrclient_database_setting_get("audio.graph.compounds.v1");
   const size_t size=payload?strlen(payload):0;
   char error[256]={0};
   rr_compound_catalog_t *catalog=payload&&*payload?
      rr_compound_catalog_parse(payload,error,sizeof(error)):NULL;
   const size_t count=catalog?rr_compound_catalog_definition_count(catalog):0;
   gchar *summary=g_strdup_printf("%zu definitions · %zu serialized bytes",count,size);
   gtk_tree_store_set(browser->store,&root,STATE,summary,-1);
   g_free(summary);
   GtkTreeIter stats;
   gtk_tree_store_append(browser->store,&stats,&root);
   summary=g_strdup_printf("Serialized payload: %zu bytes (exact). "
      "Memory usage >= %zu bytes; parsed definitions, GTK rows and allocator "
      "overhead not included. Network catalog traffic: 0 for this local DB.",
      size,size);
   gtk_tree_store_set(browser->store,&stats,NAME,"Size and transport",
      KIND,"catalog-stat",DETAILS,summary,PROFILE,"",-1);
   g_free(summary);
   if(payload && *payload && !catalog) {
      gtk_tree_store_set(browser->store,&root,STATE,"Invalid local catalog",
         DETAILS,*error?error:"Could not parse saved compound catalog",-1);
   }
   for(size_t i=0;i<count;i++) {
      const char *name=rr_compound_catalog_definition_at(catalog,i);
      const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,name);
      if(!graph) continue;
      GtkTreeIter definition;
      gtk_tree_store_append(browser->store,&definition,&root);
      const char *domain=rr_compound_graph_page_type(graph)==RR_COMPOUND_PAGE_GSTREAMER?
         "GStreamer":rr_compound_graph_page_type(graph)==RR_COMPOUND_PAGE_GNURADIO?
         "GNU Radio":rr_compound_graph_page_type(graph)==RR_COMPOUND_PAGE_LV2?
         "LV2":"Routing";
      summary=g_strdup_printf("%zu nodes · %zu wires · %zu public pins",
         rr_compound_graph_node_count(graph),rr_compound_graph_wire_count(graph),
         rr_compound_graph_interface_count(graph));
      gtk_tree_store_set(browser->store,&definition,NAME,name,KIND,"catalog-graph",
         STATE,domain,DETAILS,summary,PROFILE,"",-1);
      g_free(summary);
      GtkTreeIter ports,blocks,wires;
      gtk_tree_store_append(browser->store,&ports,&definition);
      gtk_tree_store_set(browser->store,&ports,NAME,"Public pins",
         KIND,"catalog",STATE,"IC boundary",PROFILE,"",-1);
      for(size_t j=0;j<rr_compound_graph_interface_count(graph);j++) {
         rr_compound_interface_view_t pin={0};
         if(!rr_compound_graph_interface_at(graph,j,&pin)) continue;
         GtkTreeIter entry;
         gtk_tree_store_append(browser->store,&entry,&ports);
         summary=g_strdup_printf("%s · signal=%u · rate=%u Hz · mix=%s",
            pin.output?"OUT":"IN",pin.signal_type,pin.rate_hz,
            pin.allow_mix?"yes":"no");
         gtk_tree_store_set(browser->store,&entry,
            NAME,pin.id,KIND,"catalog-pin",STATE,pin.output?"Output":"Input",
            DETAILS,summary,PROFILE,"",-1);
         g_free(summary);
      }
      gtk_tree_store_append(browser->store,&blocks,&definition);
      gtk_tree_store_set(browser->store,&blocks,NAME,"Blocks",
         KIND,"catalog",PROFILE,"",-1);
      for(size_t j=0;j<rr_compound_graph_node_count(graph);j++) {
         rr_compound_node_view_t block={0};
         if(!rr_compound_graph_node_at(graph,j,&block)) continue;
         GtkTreeIter node;
         gtk_tree_store_append(browser->store,&node,&blocks);
         summary=g_strdup_printf("ID: %s · provider: %s · factory: %s%s%s",
            block.instance_id?block.instance_id:"",
            block.provider?block.provider:"",
            block.plugin_id?block.plugin_id:"",
            block.compound?" · definition: ":"",
            block.compound&&block.definition_id?block.definition_id:"");
         gtk_tree_store_set(browser->store,&node,
            NAME,block.instance_id?block.instance_id:"(unnamed)",
            KIND,"catalog-block",STATE,block.provider?block.provider:"",
            DETAILS,summary,PROFILE,"",-1);
         g_free(summary);
         for(size_t k=0;k<rr_compound_graph_port_count(graph);k++) {
            rr_compound_port_view_t pin={0};
            if(!rr_compound_graph_port_at(graph,k,&pin) ||
               g_strcmp0(pin.node_id,block.instance_id)) continue;
            GtkTreeIter entry;
            gtk_tree_store_append(browser->store,&entry,&node);
            summary=g_strdup_printf(
               "%s · signal=%u · rate=%u Hz · mix=%s · block=%s",
               pin.output?"OUT":"IN",pin.signal_type,pin.rate_hz,
               pin.allow_mix?"yes":"no",block.instance_id);
            gtk_tree_store_set(browser->store,&entry,
               NAME,pin.port_id?pin.port_id:"(unnamed)",
               KIND,"catalog-pin",STATE,pin.output?"Output":"Input",
               DETAILS,summary,PROFILE,"",-1);
            g_free(summary);
         }
      }
      gtk_tree_store_append(browser->store,&wires,&definition);
      gtk_tree_store_set(browser->store,&wires,NAME,"Wires",KIND,"catalog",
         PROFILE,"",-1);
      for(size_t j=0;j<rr_compound_graph_wire_count(graph);j++) {
         rr_compound_wire_view_t wire={0};
         if(!rr_compound_graph_wire_at(graph,j,&wire)) continue;
         GtkTreeIter edge;
         gtk_tree_store_append(browser->store,&edge,&wires);
         summary=g_strdup_printf("%s.%s → %s.%s",
            wire.source,wire.output,wire.target,wire.input);
         gtk_tree_store_set(browser->store,&edge,
            NAME,summary,KIND,"catalog-wire",PROFILE,"",
            STATE,"Connected",DETAILS,summary,-1);
         g_free(summary);
      }
   }
   rr_compound_catalog_free(catalog);
   g_free(payload);
}
static gboolean resource_tick(gpointer data) {
   (void)data;

   if (!browser) {
      return G_SOURCE_REMOVE;
   }
   /* Core collects state and emits copy-owned replies on the GTK domain. No iteration of the connection manager or core media objects here. */
   event_emit("client.resources.status-request", NULL, NULL);
   GHashTableIter it;
   gpointer key, value;
   g_hash_table_iter_init(&it, browser->branches);
   while (g_hash_table_iter_next(&it, &key, &value)) {
      resource_branch *branch = value;

      if (branch->loading && (uint64_t)mono_us() - branch->requested_at >= UINT64_C(15000000)) {
         branch->loading = false;
         branch->loaded = true;
         gtk_label_set_text(GTK_LABEL(browser->status), "Resource refresh timed out. Use Refresh all to try again.");
      }

      /* No periodic remote catalog refresh: use last-good cached inventory. */
   }
   guint64 revision = gtk_audio_routing_snapshot_revision() ^ resource_local_page_revision();
   if (browser->local_graph_revision != revision) {
      resource_local_graph_project();
      browser->local_graph_revision = revision;
   }
   resource_local_update();
   resource_health_update();
   resource_selection(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), NULL);

   return G_SOURCE_CONTINUE;
}

/* Catalog factory batches are projected lazily. The signed inventory
 * already holds the names; expanding a batch makes only its own rows. */
static void resource_catalog_expanded(GtkTreeView *view,GtkTreeIter *selected,
                                      GtkTreePath *path,gpointer unused) {
   (void)view;(void)path;(void)unused;
   if(!browser || !selected) return;
   GtkTreeIter iter;
   gtk_tree_model_filter_convert_iter_to_child_iter(browser->filter,&iter,selected);
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   char *kind=NULL,*batch=NULL,*profile=NULL;
   gtk_tree_model_get(model,&iter,KIND,&kind,CLIENT_SNAPSHOT,&batch,
                      PROFILE,&profile,-1);
   if(!g_strcmp0(kind,"catalog-local-gst-group")) {
      GtkTreeIter placeholder;
      if(gtk_tree_model_iter_children(model,&placeholder,&iter)) {
         char *first_kind=NULL;
         gtk_tree_model_get(model,&placeholder,KIND,&first_kind,-1);
         gboolean pending=!g_strcmp0(first_kind,"catalog-placeholder");
         g_free(first_kind);
         if(pending) {
            gtk_tree_store_remove(browser->store,&placeholder);
            resource_local_gst_fill(&iter,!g_strcmp0(batch,"lv2"));
         }
      }
      g_free(kind);g_free(batch);g_free(profile);
      return;
   }
   if(g_strcmp0(kind,"catalog-gst-batch") || !batch || !*batch) {
      g_free(kind);g_free(batch);g_free(profile);
      return;
   }
   GtkTreeIter child;
   if(gtk_tree_model_iter_children(model,&child,&iter)) {
      char *first_kind=NULL;
      gtk_tree_model_get(model,&child,KIND,&first_kind,-1);
      gboolean pending=!g_strcmp0(first_kind,"catalog-placeholder");
      g_free(first_kind);
      if(!pending) {
         g_free(kind);g_free(batch);g_free(profile);
         return;
      }
      gtk_tree_store_remove(browser->store,&child);
   }
   gchar **names=g_strsplit(batch,"\n",-1);
   guint count=0;
   for(guint i=0;names && names[i] && i<48;i++) {
      if(!*names[i]) continue;
      GtkTreeIter factory;
      gtk_tree_store_append(browser->store,&factory,&iter);
      gtk_tree_store_set(browser->store,&factory,
         NAME,names[i],KIND,"catalog-plugin",STATE,"Advertised factory",
         BINDING,names[i],PROFILE,profile?profile:"",
         DETAILS,"GStreamer factory advertised in the retained server catalog. Version and metadata not provided in this batch; not a live executable endpoint.",-1);
      GtkTreeIter field;
      gtk_tree_store_append(browser->store,&field,&factory);
      gtk_tree_store_set(browser->store,&field,NAME,"Factory ID",
         KIND,"catalog-plugin-detail",STATE,names[i],DETAILS,names[i],
         PROFILE,profile?profile:"",-1);
      gtk_tree_store_append(browser->store,&field,&factory);
      gtk_tree_store_set(browser->store,&field,NAME,"Version",
         KIND,"catalog-plugin-detail",STATE,"Not advertised",
         DETAILS,"This batch contains factory names, not per-factory versions.",
         PROFILE,profile?profile:"",-1);
      count++;
   }
   gchar *state=g_strdup_printf("%u factories",count);
   gtk_tree_store_set(browser->store,&iter,STATE,state,-1);
   g_free(state);g_strfreev(names);
   g_free(kind);g_free(batch);g_free(profile);
}
/* Exact GtkTreeModel signal signatures, rather than mismatched callbacks
 * through swapped invocations. Model changes invalidate cached search paths. */
static void resource_filter_row_changed(GtkTreeModel *model,GtkTreePath *path,
                                        GtkTreeIter *iter,gpointer unused) {
   (void)path;(void)iter;(void)unused;
   resource_filter_invalidate(model,NULL);
}
static void resource_filter_row_deleted(GtkTreeModel *model,GtkTreePath *path,
                                        gpointer unused) {
   (void)path;(void)unused;
   resource_filter_invalidate(model,NULL);
}
static void resource_filter_rows_reordered(GtkTreeModel *model,GtkTreePath *path,
                                           GtkTreeIter *iter,gint *order,
                                           gpointer unused) {
   (void)path;(void)iter;(void)order;(void)unused;
   resource_filter_invalidate(model,NULL);
}
static void resource_create(void) {
   if (browser) {
      return;
   }
   browser = g_new0(resource_browser, 1);
   browser->enabled_kinds = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   browser->filter_cache=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   browser->type_checks = g_ptr_array_new();
   browser->zebra_positions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   browser->zebra_dirty = TRUE;
   browser->branches = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, branch_free);
   browser->domains = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   browser->local_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)gtk_tree_row_reference_free);
   browser->health_events = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, resource_health_queue_free);
   browser->health_last = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   browser->property_snapshots = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)dict_free);
   /* Explorer is a persistent main-notebook tool page, selected from the toolbar. Keep its tree and subscriptions alive when another page wins. */
   browser->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   g_object_set_data(G_OBJECT(browser->page), "rr-tab-hidden", GINT_TO_POINTER(1));
   g_object_set_data(G_OBJECT(browser->page), "rr-main-zoom", GINT_TO_POINTER(1));
   GtkWidget *label = gtk_label_new("Explorer");
   gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), browser->page, label);
   gtk_widget_set_no_show_all(label, TRUE);
   gtk_widget_hide(label);
   browser->panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
   gtk_container_set_border_width(GTK_CONTAINER(browser->panel), 6);
   gtk_box_pack_start(GTK_BOX(browser->page), browser->panel, TRUE, TRUE, 0);
   GtkWidget *box = browser->panel;
   /* Explorer remains in the main notebook while hidden. A fixed horizontal toolbar here imposes its full width on every other notebook page. */
   GtkWidget *toolbar = gtk_flow_box_new();
   gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(toolbar), GTK_SELECTION_NONE);
   gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(toolbar), 1);
   gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(toolbar), 20);
   gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(toolbar), 3);
   gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(toolbar), 2);
   gtk_widget_set_halign(toolbar, GTK_ALIGN_FILL);
   gtk_box_pack_start(GTK_BOX(box), toolbar, FALSE, FALSE, 0);
   g_signal_connect(browser->page,"key-press-event",G_CALLBACK(resource_find_hotkey),NULL);
   gtk_container_add(GTK_CONTAINER(toolbar), gtk_label_new("Find:"));
   GtkWidget *search = gtk_search_entry_new();
   browser->search = search;
   g_signal_connect(search, "changed", G_CALLBACK(resource_search_changed), NULL);
   gtk_entry_set_width_chars(GTK_ENTRY(search), 20);
   gtk_entry_set_max_width_chars(GTK_ENTRY(search), 24);
   gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Find block, pin, plugin, page, ID…");
   gtk_widget_set_tooltip_text(search,"Find in cached resources (Ctrl+F). No server requests.");
   gtk_container_add(GTK_CONTAINER(toolbar), search);
   const char *tools[] = {"Refresh all", "Expand all", "Collapse all"};

   for (unsigned i = 0; i < G_N_ELEMENTS(tools); i++) {
      GtkWidget *button = gtk_button_new_with_label(tools[i]);
      resource_compact_button(button);
      gtk_container_add(GTK_CONTAINER(toolbar), button);

      if (!i) {
         g_signal_connect(button, "clicked", G_CALLBACK(resource_refresh_all), NULL);
      } else {
         g_object_set_data(G_OBJECT(button), "collapse", GINT_TO_POINTER(i == 2));
         g_signal_connect(button, "clicked", G_CALLBACK(resource_expand), NULL);
      }
   }

   GtkWidget *types = gtk_menu_button_new();
   resource_compact_button(types);
   gtk_button_set_label(GTK_BUTTON(types), "Explorer Settings");
   gtk_menu_button_set_direction(GTK_MENU_BUTTON(types), GTK_ARROW_DOWN);
   GtkWidget *arrow = rr_icon_new("chevron-down");
   gtk_button_set_image(GTK_BUTTON(types), arrow);
   gtk_button_set_image_position(GTK_BUTTON(types), GTK_POS_RIGHT);
   gtk_button_set_always_show_image(GTK_BUTTON(types), TRUE);
   gtk_widget_set_tooltip_text(types,
      "Choose visible resource, catalog, graph, block, pin, wire and statistics categories");
   GtkWidget *type_popover = gtk_popover_new(types);
   GtkWidget *type_grid = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(type_grid), 3);
   gtk_grid_set_column_spacing(GTK_GRID(type_grid), 12);
   gtk_container_set_border_width(GTK_CONTAINER(type_grid), 10);
   gtk_container_add(GTK_CONTAINER(type_popover), type_grid);
   unsigned count = 0;
   for (const resource_type_choice_t *choice = resource_type_choices; choice->type; ++choice, ++count) {
      gboolean visible = resource_type_pref_get(choice->type, choice->default_visible);
      if (visible) {
         g_hash_table_add(browser->enabled_kinds, g_strdup(choice->type));
      }
      GtkWidget *check = gtk_check_button_new_with_label(choice->label);
      g_object_set_data(G_OBJECT(check), "rr-kind", (gpointer)choice->type);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), visible);
      g_signal_connect(check, "toggled", G_CALLBACK(resource_type_changed), (gpointer)choice->type);
      gtk_grid_attach(GTK_GRID(type_grid), check, count / 10, count % 10, 1, 1);
      g_ptr_array_add(browser->type_checks, check);
   }

   browser->type_toggle_all = gtk_check_button_new_with_label("All / Clear");
   gtk_widget_set_tooltip_text(browser->type_toggle_all, "Select all resource types; when all are selected, clear all.");
   /* GtkGrid coordinates are (column, row). Put the bulk toggle on its own row below both columns, never over the final choices. */
   gtk_widget_set_halign(browser->type_toggle_all, GTK_ALIGN_CENTER);
   gtk_grid_attach(GTK_GRID(type_grid), browser->type_toggle_all, 0, 10, (count + 9) / 10, 1);
   GtkWidget *defaults = gtk_button_new_with_label("Restore Defaults");
   gtk_grid_attach(GTK_GRID(type_grid), defaults, 0, 11, (count + 9) / 10, 1);
   g_signal_connect(defaults, "clicked", G_CALLBACK(resource_type_defaults), NULL);
   g_signal_connect(browser->type_toggle_all, "toggled", G_CALLBACK(resource_type_toggle_all), NULL);
   resource_type_sync_all();
   /* Show the checklist children, but never map the popover at startup.
    * gtk_widget_show_all(type_popover) would make it visible immediately. */
   gtk_widget_show_all(type_grid);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(types), type_popover);
   /* Search, then type filters, before actions, even as the row wraps. */
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar), types, 2);
   GtkWidget *ports = gtk_button_new_with_label("Local ports");
   resource_compact_button(ports);
   gtk_container_add(GTK_CONTAINER(toolbar), ports);
   g_signal_connect(ports, "clicked", G_CALLBACK(resource_local_configure), NULL);
   GtkWidget *files = gtk_button_new_with_label("Files");
   resource_compact_button(files);
   gtk_container_add(GTK_CONTAINER(toolbar), files);
   g_signal_connect(files, "clicked", G_CALLBACK(resource_files), NULL);
   GtkWidget *hint = gtk_label_new("Select a resource to manage your connection");
   gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(hint), 36);
   gtk_container_add(GTK_CONTAINER(toolbar), hint);
   browser->store =
      gtk_tree_store_new(COLUMNS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                         G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_UINT, G_TYPE_STRING);

   for (int field = NAME; field <= DETAILS; field++) {
      gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(browser->store), field, resource_tree_compare, GINT_TO_POINTER(field), NULL);
   }

   /* Invalidate memo on any structural or data change in the source model.
    * Source-row signals are emitted before the filter asks visibility again. */
   g_signal_connect(browser->store,"row-inserted",
      G_CALLBACK(resource_filter_row_changed),NULL);
   g_signal_connect(browser->store,"row-deleted",
      G_CALLBACK(resource_filter_row_deleted),NULL);
   g_signal_connect(browser->store,"row-changed",
      G_CALLBACK(resource_filter_row_changed),NULL);
   g_signal_connect(browser->store,"rows-reordered",
      G_CALLBACK(resource_filter_rows_reordered),NULL);
   gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(browser->store), NAME, GTK_SORT_ASCENDING);
   browser->filter = GTK_TREE_MODEL_FILTER(gtk_tree_model_filter_new(GTK_TREE_MODEL(browser->store), NULL));
   gtk_tree_model_filter_set_visible_func(browser->filter, resource_type_visible, NULL, NULL);
   browser->tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(browser->filter));
   rr_gtk_tree_style(browser->tree);
   gtk_tree_view_set_enable_tree_lines(GTK_TREE_VIEW(browser->tree), TRUE);
   g_signal_connect(browser->tree, "key-press-event", G_CALLBACK(resource_tree_arrow), NULL);
   g_signal_connect_swapped(browser->tree, "row-expanded", G_CALLBACK(resource_zebra_structure_changed), NULL);
   g_signal_connect_swapped(browser->tree, "row-collapsed", G_CALLBACK(resource_zebra_structure_changed), NULL);
   g_signal_connect_swapped(browser->filter, "row-inserted", G_CALLBACK(resource_zebra_structure_changed), NULL);
   g_signal_connect_swapped(browser->filter, "row-deleted", G_CALLBACK(resource_zebra_structure_changed), NULL);
   g_signal_connect_swapped(browser->filter, "rows-reordered", G_CALLBACK(resource_zebra_structure_changed), NULL);
   gtk_tree_view_set_level_indentation(GTK_TREE_VIEW(browser->tree), 0);
   /* This field is our cached, debounced hierarchy filter. GTK's builtin
    * incremental search would otherwise scan the same entire tree on every
    * keystroke *in addition* to our filter and could freeze the UI. */
   gtk_tree_view_set_enable_search(GTK_TREE_VIEW(browser->tree), FALSE);
   const char *titles[] = {"Resource", "Type", "Resource status", "Your connection / subscription", "Details"};

   for (unsigned i = 0; i < G_N_ELEMENTS(titles); i++) {
      int field = (int)i;
      GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
      g_object_set(renderer, "ypad", 3, "ellipsize", PANGO_ELLIPSIZE_END, "single-paragraph-mode", TRUE, NULL);
      GtkTreeViewColumn *column;

      if (i == NAME) {
         column = gtk_tree_view_column_new();
         gtk_tree_view_column_set_title(column, titles[i]);
         GtkCellRenderer *icon = gtk_cell_renderer_pixbuf_new();
         gtk_tree_view_column_pack_start(column, icon, FALSE);
         gtk_tree_view_column_set_cell_data_func(column, icon, resource_icon_cell, NULL, NULL);
         GtkCellRenderer *cat = gtk_cell_renderer_text_new();
         /* The side-view emoji is otherwise tiny and indistinct in a tree row. */
         g_object_set(cat, "scale", 1.65, "scale-set", TRUE, "xpad", 2, NULL);
         gtk_tree_view_column_pack_start(column, cat, FALSE);
         gtk_tree_view_column_set_cell_data_func(column, cat, resource_cat_cell, NULL, NULL);
         gtk_tree_view_column_pack_start(column, renderer, TRUE);
         gtk_tree_view_column_add_attribute(column, renderer, "text", field);
      } else {
         column = gtk_tree_view_column_new_with_attributes(titles[i], renderer, "text", field, NULL);
      }
      gtk_tree_view_column_set_resizable(column, TRUE);

      gtk_tree_view_column_set_cell_data_func(column, renderer, resource_zebra_cell, GINT_TO_POINTER(i), NULL);
      gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
      gtk_tree_view_column_set_fixed_width(column, i == NAME ? 240 : i == KIND ? 95 : i == STATE ? 130 : i == OURS ? 175 : 220);

      if (i == NAME || i == DETAILS) {
         gtk_tree_view_column_set_expand(column, TRUE);
      }
      gtk_tree_view_column_set_min_width(column, 45);

      if (field == DETAILS) {
         gtk_tree_view_column_set_cell_data_func(column, renderer, resource_zebra_cell, GINT_TO_POINTER(DETAILS), NULL);
         g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, "single-paragraph-mode", TRUE, NULL);
         gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
         gtk_tree_view_column_set_fixed_width(column, 220);
      }
      gtk_tree_view_column_set_sort_column_id(column, field);
      gtk_tree_view_append_column(GTK_TREE_VIEW(browser->tree), column);
   }

   gtk_tree_store_append(browser->store, &browser->local_root, NULL);
   gtk_tree_store_set(browser->store, &browser->local_root, NAME, "This Client", KIND, "local", STATE, "Local resources", -1);
   gtk_tree_store_append(browser->store, &browser->serial_root, &browser->local_root);
   gtk_tree_store_set(browser->store, &browser->serial_root, NAME, "Serial Ports", KIND, "serial-folder", STATE, "Local serial endpoints", -1);
   gtk_tree_store_append(browser->store, &browser->network_root, &browser->local_root);
   gtk_tree_store_set(browser->store, &browser->network_root, NAME, "Network Services", KIND, "group", STATE, "Local network services", -1);
   resource_local_plugins_project();
   resource_catalog_local_project();
   resource_local_graph_project();
   browser->local_graph_revision = gtk_audio_routing_snapshot_revision() ^ resource_local_page_revision();
   GtkTreePath *local_path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &browser->local_root);
   GtkTreePath *local_visible = resource_view_path(local_path);

   if (local_visible) {
      gtk_tree_view_expand_row(GTK_TREE_VIEW(browser->tree), local_visible, FALSE);
   }

   if (local_visible) {
      gtk_tree_path_free(local_visible);
   }
   gtk_tree_path_free(local_path);
   GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL), *scroll = gtk_scrolled_window_new(NULL, NULL);
   /* Fixed-width tree columns scroll inside Explorer, never force unrelated chat tabs to inherit their combined minimum. */
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 1);
   gtk_container_add(GTK_CONTAINER(scroll), browser->tree);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 120);
   gtk_paned_pack1(GTK_PANED(paned), scroll, TRUE, TRUE);
   browser->details = gtk_text_view_new();
   gtk_text_view_set_editable(GTK_TEXT_VIEW(browser->details), FALSE);
   gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(browser->details), FALSE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(browser->details), GTK_WRAP_WORD_CHAR);
   gtk_text_view_set_left_margin(GTK_TEXT_VIEW(browser->details), 8);
   GtkWidget *details_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_container_add(GTK_CONTAINER(details_scroll), browser->details);
   /* The text view's natural size must not force the details pane to occupy most of a docked notebook tab. Keep it scrollable and shrinkable. */
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(details_scroll), 60);
   gtk_paned_pack2(GTK_PANED(paned), details_scroll, FALSE, TRUE);
   browser->initial_split_handler = g_signal_connect(paned, "size-allocate", G_CALLBACK(resource_initial_split), NULL);
   gtk_box_pack_start(GTK_BOX(box), paned, TRUE, TRUE, 0);
   GtkWidget *actions = gtk_flow_box_new();
   gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(actions), GTK_SELECTION_NONE);
   gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(actions), 1);
   gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(actions), 20);
   gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(actions), 3);
   gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(actions), 2);
   const char *labels[] = {"Join room", "Subscribe", "Connect serial", "Connect server", "Open Terminal"};

   for (unsigned i = 0; i < BUTTONS; i++) {
      browser->buttons[i] = gtk_button_new_with_label(labels[i]);
      resource_compact_button(browser->buttons[i]);
      gtk_widget_set_sensitive(browser->buttons[i], FALSE);
      g_object_set_data(G_OBJECT(browser->buttons[i]), "resource-action", GINT_TO_POINTER(i));
      g_signal_connect(browser->buttons[i], "clicked", G_CALLBACK(resource_clicked), NULL);
      gtk_container_add(GTK_CONTAINER(actions), browser->buttons[i]);
   }

   gtk_box_pack_start(GTK_BOX(box), actions, FALSE, FALSE, 0);
   browser->status = gtk_label_new("Refresh updates availability. Your connections and subscriptions update automatically.");
   rr_gtk_status_watch(browser->status,"gtk.catalog",LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(browser->status), 0);
   gtk_label_set_line_wrap(GTK_LABEL(browser->status), TRUE);
   gtk_box_pack_start(GTK_BOX(box), browser->status, FALSE, FALSE, 0);
   g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), "changed", G_CALLBACK(resource_selection), GINT_TO_POINTER(1));
   g_signal_connect(browser->tree, "row-activated", G_CALLBACK(resource_row_activated), NULL);
   g_signal_connect(browser->tree, "row-expanded", G_CALLBACK(resource_catalog_expanded), NULL);
   g_signal_connect(browser->tree, "button-press-event", G_CALLBACK(resource_uuid_context), NULL);
   g_signal_connect(browser->page, "destroy", G_CALLBACK(resource_destroy), browser);
   browser->timer = g_timeout_add_seconds(2, resource_tick, browser);
   gtk_widget_show_all(browser->page);
}

static void resource_show(const char *event, const void *data, size_t length, rrconn_t *connection, void *unused) {
   (void)event;
   (void)unused;

   (void)connection;

   if (length != sizeof(rrclient_resource_view_t) || !data) {
      return;
   }
   const rrclient_resource_view_t *request = data;

   if (!memchr(request->profile, 0, sizeof(request->profile)) || !memchr(request->request, 0, sizeof(request->request)) ||
       !memchr(request->kind, 0, sizeof(request->kind))) {
      return;
   }
   const char *profile = request->profile;

   if (!*profile) {
      return;
   }
   resource_create();
   resource_branch *branch = resource_branch_get(profile);
   branch->online = request->online;
   g_clear_pointer(&branch->selection, g_free);
   GtkTreeModel *model;
   GtkTreeIter selected;

   if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), &model, &selected)) {
      char *owner, *kind, *uuid, *name;
      gtk_tree_model_get(model, &selected, PROFILE, &owner, KIND, &kind, UUID, &uuid, NAME, &name, -1);

      if (owner && !strcmp(owner, profile)) {
         branch->selection = g_strdup_printf("%s:%s", kind, uuid && *uuid ? uuid : name);
      }
      g_free(owner);
      g_free(kind);
      g_free(uuid);
      g_free(name);
   }
   /* Subsequent commits from the same watch are pushed changesets, not
    * user-requested or network-initiated full refreshes. */
   branch->quiet_update = branch->loaded && branch->request &&
                          !strcmp(branch->request, request->request);
   g_free(branch->request);
   branch->request = g_strdup(request->request);
   branch->loading = true;

   if (branch->pending_inventory) {
      g_ptr_array_free(branch->pending_inventory, TRUE);
   }
   branch->pending_inventory = g_ptr_array_new_with_free_func(g_free);
   branch->requested_at = mono_us();

   if (!++branch->generation) {
      ++branch->generation;
   }

   /* Keep the previous snapshot visible until the response completes. */
   memset(branch->valid, 0, sizeof(branch->valid));
   branch->local_site_seen = false;
   if (!branch->quiet_update) {
      gtk_label_set_text(GTK_LABEL(browser->status), "Refreshing resources…");
   }
}

/* Resolve explicit inventory ownership independent of contributor emission order. This also handles linked sites whose rows share one connection. */
/* Read-only reverse navigation: graph editor -> cached Explorer instance.
 * Neither projection nor selection manufactures a remote catalog snapshot. */
static gboolean resource_find_cached_block(GtkTreeModel *model,GtkTreeIter *parent,
                                           const char *profile,const char *id,
                                           GtkTreeIter *found) {
   GtkTreeIter row;
   for(gboolean ok=gtk_tree_model_iter_children(model,&row,parent);ok;
       ok=gtk_tree_model_iter_next(model,&row)) {
      gchar *kind=NULL,*binding=NULL,*owner=NULL;
      gtk_tree_model_get(model,&row,KIND,&kind,BINDING,&binding,PROFILE,&owner,-1);
      gboolean match=!g_strcmp0(kind,"catalog-block") &&
         !g_strcmp0(binding,id) && !g_strcmp0(owner,profile);
      g_free(kind);g_free(binding);g_free(owner);
      if (match) {
         *found=row;
         return TRUE;
      }
      if(resource_find_cached_block(model,&row,profile,id,found)) return TRUE;
   }
   return FALSE;
}
gboolean gtk_resources_focus_block(const char *profile,const char *block_id) {
   if(!block_id || !*block_id) return FALSE;
   resource_create();
   if(!browser || !browser->store || !browser->filter) return FALSE;
   resource_present();
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   GtkTreeIter found;
   if(!resource_find_cached_block(model,NULL,profile?profile:"",block_id,&found)) {
      if(GTK_IS_LABEL(browser->status))
         gtk_label_set_text(GTK_LABEL(browser->status),
            "This graph block is not in the cached Explorer inventory.");
      return FALSE;
   }
   /* An existing Find query may hide the target. Set the exact ID as the
    * new local query (the matching resource and its ancestors remain visible). */
   if(GTK_IS_ENTRY(browser->search)) {
      gtk_entry_set_text(GTK_ENTRY(browser->search),block_id);
      resource_search_apply_now();
   }
   GtkTreePath *raw=gtk_tree_model_get_path(model,&found);
   GtkTreePath *visible=resource_view_path(raw);
   gtk_tree_path_free(raw);
   if(!visible) return FALSE;
   gtk_tree_view_expand_to_path(GTK_TREE_VIEW(browser->tree),visible);
   gtk_tree_selection_select_path(
      gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)),visible);
   gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(browser->tree),visible,NULL,TRUE,.5,0.);
   gtk_tree_path_free(visible);
   return TRUE;
}

static void resource_open(const char *event, const char *text, rrconn_t *connection, void *unused) {
   (void)event;
   (void)text;
   (void)connection;
   (void)unused;
   resource_create();
   resource_present();
   /* Opening the view does not discard a live inventory subscription. */
   resource_tick(browser);
}

static void resource_reply(const char *event, const char *payload, rrconn_t *unused_connection, void *unused) {
   (void)unused_connection;
   (void)unused;

   if (!browser || !payload) {
      return;
   }
   dict *reply = json2dict(payload);

   if (!reply) {
      return;
   }
   const char *profile = dict_get(reply, "profile", "");

   if (!strcmp(event, "client.resources.action-result")) {
      bool failed = dict_get_bool(reply, "failed", true);
      gtk_label_set_text(GTK_LABEL(browser->status), failed ? "Unable to send the action. Check the server status tab for details."
                                                            : "Request sent. Your state updates when the server confirms it.");

      if (!failed) {
         resource_branch *branch = g_hash_table_lookup(browser->branches, profile);

         if (branch && !branch->inventory_push) {
            resource_refresh(branch);
         }
      }
   } else {
      GtkTreeModel *model = NULL;
      GtkTreeIter selected;

      if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(browser->tree)), &model, &selected)) {
         char *selected_profile = NULL, *selected_uuid = NULL;
         gtk_tree_model_get(model, &selected, PROFILE, &selected_profile, UUID, &selected_uuid, -1);

         if (!g_strcmp0(profile, selected_profile) && !g_strcmp0(dict_get(reply, "uuid", ""), selected_uuid)) {
            GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(browser->details));
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buffer, &end);
            gtk_text_buffer_insert(buffer, &end, dict_get(reply, "details", ""), -1);
         }
         g_free(selected_profile);
         g_free(selected_uuid);
      }
   }
   dict_free(reply);
}

/* GTK receives only immutable status data; never dereference a core connection. */
static void resource_status(const char *event, const char *payload, rrconn_t *connection, void *unused) {
   (void)event;
   (void)connection;
   (void)unused;

   if (!browser || !payload) {
      return;
   }
   dict *d = json2dict(payload);

   if (!d) {
      return;
   }
   const char *profile = dict_get(d, "profile", "");
   const char *state = dict_get(d, "state", "offline");
   bool authenticated = dict_get_bool(d, "authenticated", false);
   bool irc = !strcmp(dict_get(d, "transport", "ws"), "irc");
   bool connected = authenticated && !strcmp(state, "online");
   resource_branch *branch = *profile ? g_hash_table_lookup(browser->branches, profile) : NULL;

   /* Never manufacture "Domain (discovering…)" for an IRC profile. Its category and row exist only for an authenticated IRC connection. */
   if (branch && branch->irc != irc) {
      resource_branch_remove(branch);
      branch = NULL;
   }

   if (irc && !connected) {
      if (branch) {
         resource_branch_remove(branch);
      }
      dict_free(d);

      return;
   }

   if (!branch && *profile) {
      branch = irc ? resource_irc_branch_get(profile) : resource_branch_get(profile);
   }

   if (branch) {
      bool was_online = branch->online;
      g_free(branch->subscription);
      branch->subscription = g_strdup(dict_get(d, "subscription", "Not subscribed"));
      branch->online = connected;
      branch->inventory_push = connected && dict_get_bool(d, "inventory-push", false);

      if (branch->online && !was_online) {
         branch->loading = false; /* retain cached rows until explicit demand */
      }

      if (was_online && !branch->online && branch->domain) {
         resource_domain_rebuild(branch->domain);
      }

      if (branch->root_valid) {
         /* Multiple profiles can reach the same physical node. */
         gboolean reachable = branch->online;

         if (branch->domain && branch->direct_uuid) {
            GHashTableIter profiles;
            gpointer other_value;
            g_hash_table_iter_init(&profiles, browser->branches);
            while (g_hash_table_iter_next(&profiles, NULL, &other_value)) {
               resource_branch *other = other_value;

               if (other->online && !g_strcmp0(other->domain, branch->domain) && !g_strcmp0(other->direct_uuid, branch->direct_uuid)) {
                  reachable = TRUE;
               }
            }
         }
         resource_set_string(&branch->root, STATE,
                             irc ? (authenticated                  ? "Connected (IRC)"
                                    : !strcmp(state, "connecting") ? "Connecting (IRC)"
                                                                   : "Disconnected (IRC)")
                                 : (reachable                      ? "Connected"
                                    : !strcmp(state, "connecting") ? "Connecting"
                                                                   : "Disconnected"));

         if (reachable || irc) {
            resource_set_string(&branch->root, OURS, irc ? (authenticated ? "Connected" : "Disconnected") : branch->subscription);
         } else {
            resource_set_string(&branch->root, OURS, "");
         }
      }
      resource_update_branch(branch);
   }
   dict_free(d);
}

static void resource_changed(const char *event, const char *text, rrconn_t *connection, void *unused) {
   (void)text;
   (void)unused;

   if (!browser) {
      return;
   }

   if (!strcmp(event, "client.resources.sdr-hardware-changed")) {
      /* Invalidate stale hardware from all online authenticated profiles,
       * including linked nodes. The completed signed snapshot will replace
       * the cache. Cluster Directory is notified immediately to drop old
       * entries while a fresh inventory is in flight. */
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, browser->branches);
      while (g_hash_table_iter_next(&it, NULL, &value)) {
         resource_branch *branch = value;
         if (!branch || !branch->online || branch->irc || branch->inventory_push) {
            continue;
         }
         branch->loaded = false; /* invalidate without automatically refetching */
      }
      event_emit("client.resources.inventory-updated", NULL, NULL);
      return;
   }

   if (!strcmp(event, "client.resources.request-failed")) {
      resource_branch *failed = text ? g_hash_table_lookup(browser->branches, text) : NULL;

      if (failed) {
         failed->loading = false;
         failed->loaded = true;
         gtk_label_set_text(GTK_LABEL(browser->status), "Unable to refresh this server. Reconnect or try Refresh all again.");
      }

      return;
   }

   if (!strcmp(event, "client.explorer.control.result")) {
      char *message = g_strdup_printf("Rig control: %s", text ? text : "unknown result");
      gtk_label_set_text(GTK_LABEL(browser->status), message);
      g_free(message);

      return;
   }
   /* Connection identity is an owned event string, not a core rrconn_t. Connection notifications use "profile|state"; object updates use the bare profile. */
   const char *profile = text;
   char *owned_profile = NULL;
   const char *state = event;

   if (!strcmp(event, "client.resources.connection-state")) {
      const char *split = text ? strrchr(text, '|') : NULL;

      if (!split) {
         return;
      }
      owned_profile = g_strndup(text, split - text);
      profile = owned_profile;
      state = split + 1;
   }
   resource_branch *branch = profile ? g_hash_table_lookup(browser->branches, profile) : NULL;

   if (branch && strcmp(state, "client.objects.changed")) {
      branch->loading = false;
      branch->loaded = false;
   }

   if (branch && branch->irc && (!strcmp(state, "irc.disconnected") || !strcmp(state, "disconnected") || !strcmp(state, "http.error"))) {
      resource_branch_remove(branch);
      gtk_label_set_text(GTK_LABEL(browser->status), "IRC connection offline");
   } else if (branch && (!strcmp(state, "disconnected") || !strcmp(state, "http.error") || !strcmp(state, "auth.error"))) {
      /* Remove only this source, preserving resources still available via another connection to the same mesh domain. */
      branch->online = false;
      branch->inventory_push = false;
      branch->loading = false;
      g_clear_pointer(&branch->request, g_free);
      g_clear_pointer(&branch->pending_inventory, g_ptr_array_unref);

      if (branch->domain) {
         resource_domain_rebuild(branch->domain);
      } else if (branch->root_valid) {
         GtkTreeIter child;
         while (gtk_tree_model_iter_children(GTK_TREE_MODEL(browser->store), &child, &branch->root)) {
            gtk_tree_store_remove(browser->store, &child);
         }
         resource_set_string(&branch->root, STATE, "Disconnected");
         resource_set_string(&branch->root, OURS, "");
      }
      gtk_label_set_text(GTK_LABEL(browser->status), "Connection offline");
   }
   g_free(owned_profile);
}

/* Project real server SDR rooms into the Directory instead of making
 * users find them in Explorer. The server already advertises room identity
 * in its authenticated resource inventory; no inferred receiver URL or
 * synthetic slice name is involved. */
void gtk_resources_foreach_sdr_room(GtkCatalogSdrRoomVisit visit, void *user) {
   if (!visit || !browser || !browser->branches) {
      return;
   }
   GHashTableIter it;
   gpointer value;
   g_hash_table_iter_init(&it, browser->branches);
   while (g_hash_table_iter_next(&it, NULL, &value)) {
      resource_branch *branch = value;
      if (!branch || !branch->online || !branch->loaded || !branch->inventory) {
         continue;
      }
      for (guint i = 0; i < branch->inventory->len; i++) {
         const char *wire = g_ptr_array_index(branch->inventory, i);
         dict *row = wire ? json2dict(wire) : NULL;
         if (!row) {
            continue;
         }
         const char *kind = dict_get(row, "inventory.kind", "");
         const char *room = dict_get(row, "inventory.name", "");
         if (!strcmp(kind, "room") && g_str_has_prefix(room, "#sdr-") && ws_room_name_valid(room)) {
            visit(branch->profile, room, branch->profile, user);
         }
         dict_free(row);
      }
   }
}
/* Public room browser uses only authenticated, complete catalog snapshots.
 * No IRC LIST, and no synchronous inventory request or GTK tree traversal.
 * Room permission is enforced on JOIN by the owning server. */
void gtk_resources_foreach_room(GtkCatalogRoomVisit visit, void *user) {
   if (!visit || !browser || !browser->branches) {
      return;
   }
   GHashTableIter branches;
   gpointer value;
   g_hash_table_iter_init(&branches, browser->branches);
   while (g_hash_table_iter_next(&branches, NULL, &value)) {
      resource_branch *branch = value;
      if (!branch || branch->irc || !branch->online || !branch->loaded || !branch->inventory) {
         continue;
      }
      for (guint i = 0; i < branch->inventory->len; ++i) {
         const char *wire = g_ptr_array_index(branch->inventory, i);
         dict *row = wire ? json2dict(wire) : NULL;
         if (!row) {
            continue;
         }
         const char *room = dict_get(row, "inventory.name", "");
         const char *state = dict_get(row, "inventory.state", "");
         /* Never invite users into known disabled/deleted catalog entries;
          * the owning server still makes the final authorization decision. */
         if (!strcmp(dict_get(row, "inventory.kind", ""), "room") &&
             strcmp(state, "deleted") && strcmp(state, "banned") &&
             strcmp(state, "disabled") && strcmp(state, "unavailable") &&
             ws_room_name_valid(room)) {
            /* The profile is transport routing; labels are informational. */
            const char *site = dict_get(row, "inventory.site", "");
            if (!*site) {
               site = branch->domain ? branch->domain : branch->profile;
            }
            visit(branch->profile, room, site,
                  dict_get(row, "inventory.topic", ""), dict_get(row, "inventory.parent", ""), user);
         }
         dict_free(row);
      }
   }
}
/* Read cached signed node-owned MIDI discovery rows. This works across
 * relay hops without SSH or a new side-channel and does not grant device
 * use or permission to modify the graph. */
void gtk_resources_foreach_midi_device(GtkCatalogMidiVisit visit, void *user) {
   if (!visit || !browser || !browser->branches) {
      return;
   }
   GHashTableIter branches;
   gpointer value;
   g_hash_table_iter_init(&branches, browser->branches);
   while (g_hash_table_iter_next(&branches, NULL, &value)) {
      resource_branch *branch = value;
      if (!branch || !branch->online || !branch->loaded ||
          !branch->inventory) {
         continue;
      }
      for (guint i = 0; i < branch->inventory->len; i++) {
         const char *wire = g_ptr_array_index(branch->inventory, i);
         dict *row = wire ? json2dict(wire) : NULL;
         if (row &&
             !strcmp(dict_get(row, "inventory.kind", ""), "midi-device")) {
            const char *owner = dict_get(row, "inventory.parent", "");
            const char *device = dict_get(row, "inventory.service", "");
            if (g_uuid_string_is_valid(owner) && *device) {
               visit(branch->profile, owner, device,
                     dict_get(row, "inventory.name", ""),
                     dict_get(row, "inventory.backend", ""), user);
            }
         }
         if (row) {
            dict_free(row);
         }
      }
   }
}

/* Receiver Directory may be opened without Explorer. Ask the existing
 * asynchronous resource pipeline for missing snapshots; never fetch public
 * SDR directories or synchronously block GTK here. */
void gtk_resources_ensure_sdr_inventory(void) {
   if (!browser) {
      return;
   }
   event_emit("client.resources.status-request", NULL, NULL);
   GHashTableIter it;
   gpointer value;
   g_hash_table_iter_init(&it, browser->branches);
   while (g_hash_table_iter_next(&it, NULL, &value)) {
      resource_branch *branch = value;
      if (branch && branch->online && !branch->irc && !branch->loading && !branch->loaded) {
         resource_refresh(branch);
      }
   }
}
/* Read only already-delivered inventory. Never issue a network request while
 * opening or rebuilding the SDR directory; use the same signed catalog
 * projection that Explorer already owns. */
void gtk_resources_foreach_sdr_device(GtkCatalogSdrVisit visit, void *user) {
   if (!visit || !browser || !browser->branches) {
      return;
   }
   GHashTableIter iter;
   gpointer value;
   g_hash_table_iter_init(&iter, browser->branches);
   while (g_hash_table_iter_next(&iter, NULL, &value)) {
      resource_branch *branch = value;
      if (!branch || !branch->online || !branch->loaded || !branch->inventory) {
         continue;
      }
      for (guint i = 0; i < branch->inventory->len; i++) {
         const char *wire = g_ptr_array_index(branch->inventory, i);
         dict *row = wire ? json2dict(wire) : NULL;
         if (!row) {
            continue;
         }
         if (!strcmp(dict_get(row, "inventory.kind", ""), "sdr-device")) {
            const char *serial = dict_get(row, "inventory.serial", "");
            const char *name = dict_get(row, "inventory.name", "");
            const char *model = dict_get(row, "inventory.model", "");
            /* Services are children of the actual USB owner node, even when
             * this inventory arrived via an intermediate linked server. */
            const char *owner = dict_get(row, "inventory.parent", "");
            if (*serial && g_uuid_string_is_valid(owner)) {
               /* The connection profile is routing metadata, not the
                * owning server's display identity (e.g. localhost). */
               const char *site_name = "";
               for (guint j = 0; j < branch->inventory->len; j++) {
                  const char *site_wire = g_ptr_array_index(branch->inventory, j);
                  dict *site = site_wire ? json2dict(site_wire) : NULL;
                  if (!site) {
                     continue;
                  }
                  if (!strcmp(dict_get(site, "inventory.kind", ""), "site") && !strcmp(dict_get(site, "inventory.uuid", ""), owner)) {
                     const char *label = dict_get(site, "inventory.name", "");
                     if (*label) {
                        site_name = g_intern_string(label);
                     }
                     dict_free(site);
                     break;
                  }
                  dict_free(site);
               }
               visit(branch->profile, name, serial, model, owner, site_name, user);
            }
         }
         dict_free(row);
      }
   }
}

void gtk_resources_init(void) {
   resource_create();
   show_token = event_on_binary_domain_token(RRCLIENT_RESOURCE_VIEW_EVENT, resource_show, NULL, "gtk");
   row_token = event_on_domain_token("client.resources.row", resource_row, NULL, "gtk");
   open_token = event_on_domain_token("client.resources.open", resource_open, NULL, "gtk");
   status_token = event_on_domain_token("client.resources.status", resource_status, NULL, "gtk");
   action_reply_token = event_on_domain_token("client.resources.action-result", resource_reply, NULL, "gtk");
   detail_reply_token = event_on_domain_token("client.resources.details-result", resource_reply, NULL, "gtk");
   property_token = event_on_domain_token("client.resources.property-result", resource_property_result, NULL, "gtk");
   irc_row_token = event_on_domain_token("client.resources.irc.row", resource_irc_row, NULL, "gtk");
   irc_complete_token = event_on_domain_token("client.resources.irc.complete", resource_irc_complete, NULL, "gtk");
   const char *events[] = {"client.resources.connection-state", "client.objects.changed", "client.explorer.control.result", "client.resources.request-failed",
                           "client.resources.sdr-hardware-changed"};

   for (unsigned i = 0; i < G_N_ELEMENTS(events); i++) {
      changed_tokens[i] = event_on_domain_token(events[i], resource_changed, NULL, "gtk");
   }
}

void gtk_resources_shutdown(void) {
   if (irc_row_token) {
      event_off_token(irc_row_token);
   }

   if (irc_complete_token) {
      event_off_token(irc_complete_token);
   }
   irc_row_token = irc_complete_token = NULL;

   if (status_token) {
      event_off_token(status_token);
   }
   status_token = NULL;

   if (action_reply_token) {
      event_off_token(action_reply_token);
   }

   if (detail_reply_token) {
      event_off_token(detail_reply_token);
   }

   if (property_token) {
      event_off_token(property_token);
   }
   action_reply_token = detail_reply_token = property_token = NULL;

   if (show_token) {
      event_off_token(show_token);
   }

   if (row_token) {
      event_off_token(row_token);
   }

   if (open_token) {
      event_off_token(open_token);
   }

   for (unsigned i = 0; i < G_N_ELEMENTS(changed_tokens); i++) {
      if (changed_tokens[i]) {
         event_off_token(changed_tokens[i]);
      }
      changed_tokens[i] = NULL;
   }

   show_token = row_token = open_token = NULL;

   if (browser) {
      if (browser->zebra_idle) {
         g_source_remove(browser->zebra_idle);
         browser->zebra_idle = 0;
      }
      gtk_widget_destroy(browser->page);
   }
}
