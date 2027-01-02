// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* Shared in-client floating panel chrome; no radio-specific dependencies. */
#include <math.h>
#include "gtk.toolbar-icons.h"
#include <stdio.h>
#include "gtk.floating-panel.h"
#include "gtk.panel-dock-push.h"
#include "gtk.profile.h"
#include "gtk.tabs.h"
#include "gtk.scale-container.h"
#include <rrclient/database.h>
#include <librustyaxe/config.h>

struct rr_floating_panel {
   GtkWidget *frame, *scrim, *body, *header, *compact_drag_handle, *scale_wrapper, *panel_scale_wrapper, *content_scroller, *header_scale_wrapper, *panel_layout_box, *title,
      *title_hit, *roll, *minimize, *restore_tab, *menu, *close_button, *menu_close, *menu_on_top, *menu_minimize, *menu_button, *compact_menu_button, *face_overlay, *menu_shrinkwrap, *resize_grip;
   GtkWidget *resize_targets[8];
   GtkWidget *min_width_widget;
   GtkWidget *script_zoom_scale, *script_opacity_scale, *menu_maximize, *menu_show_graph;
   gboolean fit_content, content_sized, require_shrinkwrap, floating_only, never_scroll, all_views;
   gboolean resize_from_content; /* opt-in natural sizing with resize grips */
   gboolean content_fill_width; /* Graphs fill width even in shrinkwrap mode. */
   gboolean maximize_enabled, maximized;
   gint restore_x, restore_y, restore_width, restore_height;
   unsigned property_mask, property_values, property_baseline;
   gboolean property_baseline_valid;
   gint zoom;
   void (*zoom_callback)(double, gpointer);
   gpointer zoom_data;
   GtkOverlay *overlay, *home_overlay;
   GtkNotebook *tabs;
   char *id, *chat_room, *chat_server;
   gboolean room_hidden;
   gboolean rolled, minimized, dragging, resizing, resizable, closable, minimizable, modal, modal_grabbed, pinned;
   gboolean temporarily_hidden; /* never persisted, never a minimize */
   gboolean temporary_override; /* explicit user request while panels are masked */
   gboolean explicitly_hidden;  /* close/hide must not be undone by show_all */
   gint saved_width, saved_height, opacity;
   gint64 stack_rank; /* persisted presentation order */
   guint max_restored_percent; /* 0 means no extra cap */
   gint dock_edge;             /* -1 floating, 0 left, 1 right, 2 top, 3 bottom */
   gint float_x, float_y, dock_x, dock_y;
   gint dock_width, dock_height; /* -1 means size to natural contents */
   gboolean dock_forced_resizable;
   guint layout_bucket; /* viewport-width class, not exact pixels */
   gboolean saved_minimized, saved_hidden, loaded_state, ever_shown, restoring_state, last_saved_valid;
   rrclient_window_state_t last_saved;
   void (*on_close)(gpointer);
   gpointer close_data;
   void (*on_properties)(GtkWidget *, gpointer);
   gpointer properties_data;
   void (*on_show_graph)(const char *, gpointer);
   char *graph_identity;
   gpointer graph_data;
   void (*on_response)(RRFloatPanel *, gint, gpointer);
   gpointer response_data;
   GCallback title_click_callback;
   gpointer title_click_data;
   guint32 title_press_time;
   gboolean title_moved;
   gboolean snap_disabled, dock_disabled, initial_positioned, initial_centered, initial_center_pending;
   gboolean rooted_workspace; /* Lives in its own tab overlay, not chat/global. */
   gboolean initial_position_requested, initial_bottom_right;
   gint initial_x, initial_y;
   gint grab_x, grab_y; /* Pointer position relative to panel during a drag. */
   gboolean dock_drop_positioned;
   gulong overlay_allocate_handler;
   gulong shrinkwrap_toggled_handler;
   double drag_x, drag_y, drag_pending_x, drag_pending_y, resize_x, resize_y;
   guint drag_tick_id;
   gboolean drag_pending;
   int resize_width, resize_height, resize_start_x, resize_start_y;
   guint resize_edges;
   gint resize_dock_extent, resize_leaf_extent, resize_region_extent;
   int start_x, start_y;
   int snap_x, snap_y;
   gboolean snapped_x, snapped_y;
};

/* Window State repair helpers are defined below the public panel API. */
static unsigned panel_property_bits(const RRFloatPanel *p);
static void panel_property_overrides(RRFloatPanel *p);

typedef struct panel_position {
   int x, y;
} panel_position_t;

/* All panel geometry is owned by the GTK thread. The inset is a soft magnetic edge: drag beyond SNAP_RELEASE to reach the actual viewport edge. */
static int panel_config_pixels(const char *key, int fallback) {
   const char *value = cfg_get(key);
   if (!value || !*value) return fallback;
   char *end = NULL;
   gint64 n = g_ascii_strtoll(value, &end, 10);
   return end && !*end && n >= 0 && n <= 256 ? (int)n : fallback;
}
#define SNAP_DISTANCE (panel_config_pixels("ui.gtk.panel.snap-distance", 12))
#define SNAP_RELEASE (MAX(SNAP_DISTANCE, panel_config_pixels("ui.gtk.panel.snap-release", 26)))
#define PANEL_GAP 12
static GList *floating_panels;
static gint64 latest_stack_rank;
static guint panel_hide_reasons;

static void panel_stack_rank_save(RRFloatPanel *p) {
   if (!p || !p->id || p->modal) return;
   char *key = g_strdup_printf("ui.panel.stack.%s", p->id);
   char value[32];
   g_snprintf(value, sizeof(value), "%" G_GINT64_FORMAT, p->stack_rank);
   rrclient_database_setting_set(key, value);
   g_free(key);
}
/* App chrome has priority over every floating/pinned panel in the
 * main overlay. Do not reorder modal faces in other workspaces. */
static void panel_keep_app_toolbar_above(GtkOverlay *overlay) {
   if (!GTK_IS_OVERLAY(overlay)) return;
   GtkWidget *edge = g_object_get_data(G_OBJECT(overlay), "rr-app-toolbar-edge");
   if (GTK_IS_WIDGET(edge) && gtk_widget_get_parent(edge) == GTK_WIDGET(overlay)) {
      gtk_overlay_reorder_overlay(overlay, edge, -1);
   }
   GtkWidget *toolbar = g_object_get_data(G_OBJECT(overlay), "rr-app-toolbar-shell");
   if (GTK_IS_WIDGET(toolbar) &&
       gtk_widget_get_parent(toolbar) == GTK_WIDGET(overlay))
      gtk_overlay_reorder_overlay(overlay, toolbar, -1);
   /* MDI dialogs use an overlay directly, not an RRFloatPanel. Preserve
    * their modal layer during ordinary/pinned panel stacking, including
    * asynchronous panel creation while a properties dialog is open.
    * Existing order among nested dialogs is authoritative. */
   GList *children = gtk_container_get_children(GTK_CONTAINER(overlay));
   for (GList *it = children; it; it = it->next) {
      GtkWidget *child = GTK_WIDGET(it->data);
      if (gtk_widget_get_visible(child) &&
          g_object_get_data(G_OBJECT(child), "rr-mdi-dialog-shade")) {
         gtk_overlay_reorder_overlay(overlay, child, -1);
      }
   }
   g_list_free(children);
}
static void panel_stack_rank_raise(RRFloatPanel *p) {
   if (!p || p->modal) return;
   latest_stack_rank = MAX(latest_stack_rank + 1, g_get_real_time());
   p->stack_rank = latest_stack_rank;
   panel_stack_rank_save(p);
}
static gint panel_stack_compare(gconstpointer lhs, gconstpointer rhs) {
   const RRFloatPanel *a = lhs, *b = rhs;
   if (a->pinned != b->pinned) return a->pinned ? 1 : -1;
   return (a->stack_rank > b->stack_rank) - (a->stack_rank < b->stack_rank);
}
/* Restore within the current overlay or dock section only. Modal and
 * pinned layers retain their own stacking policy. */
static void panel_stack_restore(RRFloatPanel *p) {
   if (!p || !p->frame || p->modal) return;
   GtkWidget *parent = gtk_widget_get_parent(p->frame);
   if (!GTK_IS_OVERLAY(parent) && !GTK_IS_FIXED(parent)) return;
   GList *children = gtk_container_get_children(GTK_CONTAINER(parent));
   GList *sorted = NULL;
   for (GList *it = children; it; it = it->next)
      for (GList *q = floating_panels; q; q = q->next) {
         RRFloatPanel *candidate = q->data;
         if (candidate->frame == it->data && !candidate->modal) {
            sorted = g_list_append(sorted, candidate);
            break;
         }
      }
   g_list_free(children);
   sorted = g_list_sort(sorted, panel_stack_compare);
   if (GTK_IS_OVERLAY(parent)) {
      for (GList *it = sorted; it; it = it->next) {
         RRFloatPanel *q = it->data;
         gtk_overlay_reorder_overlay(GTK_OVERLAY(parent), q->frame, -1);
      }
      /* Modal scrims and faces must remain above ordinary overlays. */
      for (GList *it = floating_panels; it; it = it->next) {
         RRFloatPanel *q = it->data;
         if (q->modal && q->frame && gtk_widget_get_parent(q->frame) == parent &&
             gtk_widget_get_visible(q->frame)) {
            if (q->scrim && gtk_widget_get_visible(q->scrim))
               gtk_overlay_reorder_overlay(GTK_OVERLAY(parent), q->scrim, -1);
            gtk_overlay_reorder_overlay(GTK_OVERLAY(parent), q->frame, -1);
         }
      }
      panel_keep_app_toolbar_above(GTK_OVERLAY(parent));
   } else if (g_list_length(sorted) > 1) {
      GList *actual = gtk_container_get_children(GTK_CONTAINER(parent));
      GList *ordered = sorted;
      gboolean reordered = FALSE;
      for (GList *it = actual; it && ordered; it = it->next) {
         RRFloatPanel *candidate = NULL;
         for (GList *q = sorted; q; q = q->next)
            if (((RRFloatPanel *)q->data)->frame == it->data) {
               candidate = q->data;
               break;
            }
         if (candidate && candidate != ordered->data) {
            reordered = TRUE;
            break;
         }
         if (candidate) ordered = ordered->next;
      }
      g_list_free(actual);
      if (reordered)
         for (GList *it = sorted; it; it = it->next) {
            RRFloatPanel *q = it->data;
            gboolean visible = gtk_widget_get_visible(q->frame);
            g_object_ref(q->frame);
            gtk_container_remove(GTK_CONTAINER(parent), q->frame);
            gtk_fixed_put(GTK_FIXED(parent), q->frame, q->dock_x, q->dock_y);
            if (visible) gtk_widget_show(q->frame);
            g_object_unref(q->frame);
         }
   }
   g_list_free(sorted);
}
static char *panel_active_view;
/* Include the room identity where applicable so a panel can be enabled
 * for one chat room but not every room on the same server. */
static char *panel_view_name(GtkWidget *page) {
   if (!GTK_IS_WIDGET(page)) {
      return g_strdup("main");
   }
   GtkWidget *parent = gtk_widget_get_parent(page);
   const char *server = g_object_get_data(G_OBJECT(page), "rr-chat-server");
   const char *room = g_object_get_data(G_OBJECT(page), "rr-chat-name");
   if (room && *room) {
      return g_strdup_printf("room:%s:%s", server ? server : "", room);
   }
   if (GTK_IS_NOTEBOOK(parent)) {
      const char *title = gtk_notebook_get_tab_label_text(GTK_NOTEBOOK(parent), page);
      if (title && *title) {
         return g_strdup_printf("tab:%s", title);
      }
      return g_strdup_printf("page:%d", gtk_notebook_page_num(GTK_NOTEBOOK(parent), page));
   }
   return g_strdup("main");
}
/* Persist a reversible registry of visited notebook views. Visibility and
 * geometry keys intentionally use SHA-256 hashes, so they cannot otherwise
 * be enumerated after a tab or room closes. The registry holds identities,
 * never GTK widget pointers, and allows editing dormant views. */
#define PANEL_KNOWN_VIEW_PREFIX "ui.panel.known-view."
static void panel_view_remember(const char *view) {
   if(!view || !*view)return;
   char *hash=g_compute_checksum_for_string(G_CHECKSUM_SHA256,view,-1);
   char *key=g_strconcat(PANEL_KNOWN_VIEW_PREFIX,hash,NULL);
   char *saved=rrclient_database_setting_get(key);
   if(g_strcmp0(saved,view))
      rrclient_database_setting_set(key,view);
   g_free(saved);g_free(key);g_free(hash);
}
static void panel_known_view_collect(const char *key,const char *value,
                                      void *user) {
   (void)key;
   GPtrArray *views=user;
   if(value && *value && !strchr(value,'\n'))
      g_ptr_array_add(views,g_strdup(value));
}
static gint panel_known_view_compare(gconstpointer a,gconstpointer b) {
   return g_strcmp0(*(const char *const *)a,*(const char *const *)b);
}
static GPtrArray *panel_known_views(void) {
   GPtrArray *views=g_ptr_array_new_with_free_func(g_free);
   rrclient_database_setting_foreach_prefix(PANEL_KNOWN_VIEW_PREFIX,
                                            panel_known_view_collect,views);
   g_ptr_array_sort(views,panel_known_view_compare);
   return views;
}
static const char *panel_view_display_name(const char *view) {
   if(g_str_has_prefix(view,"tab:"))return view+4;
   if(g_str_has_prefix(view,"room:"))return view+5;
   return view;
}
/* An explicit visibility selection turns the legacy implicit-all rule into
 * an allowlist. The 'all' choice is a template for tabs created later. */
static char *panel_view_pref_named(const char *id,const char *view) {
   char *identity=g_strdup_printf("%s/%s",view?view:"main",id?id:"");
   char *hash=g_compute_checksum_for_string(G_CHECKSUM_SHA256,identity,-1);
   char *key=g_strdup_printf("ui.panel.view-visible.%s",hash);
   g_free(hash);g_free(identity);
   return key;
}
static char *panel_visibility_mode_key(const char *id) {
   return g_strdup_printf("ui.panel.visibility-mode.%s",id?id:"");
}
static gboolean panel_visibility_custom(const char *id) {
   char *key=panel_visibility_mode_key(id);
   char *value=rrclient_database_setting_get(key);
   gboolean custom=value && !strcmp(value,"custom");
   g_free(value);g_free(key);
   return custom;
}
static gboolean panel_view_allowed(const RRFloatPanel *p,const char *view) {
   if(!p)return TRUE;
   /* Explicit tab overrides take precedence over All tabs; new tabs still
    * inherit that default until individually unchecked. */
   char *key=panel_view_pref_named(p->id,view);
   char *value=rrclient_database_setting_get(key);
   const gboolean visible=value ? !strcmp(value,"true") :
      (p->all_views || !panel_visibility_custom(p->id));
   g_free(value);g_free(key);
   return visible;
}
static char *panel_view_pref(const char *id) {
   char *identity = g_strdup_printf("%s/%s", panel_active_view ? panel_active_view : "main", id ? id : "");
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
   char *key = g_strdup_printf("ui.panel.view-visible.%s", hash);
   g_free(identity);
   g_free(hash);
   return key;
}
gboolean rr_floating_panel_visible_in_view(const char *id) {
   if (!id || !*id) {
      return TRUE;
   }
   for (GList *it=floating_panels;it;it=it->next) {
      const RRFloatPanel *p=it->data;
      if(!g_strcmp0(p->id,id))
         return panel_view_allowed(p,panel_active_view);
   }
   char *key=panel_view_pref(id);
   char *saved=rrclient_database_setting_get(key);
   gboolean visible=saved ? !strcmp(saved,"true") :
      !panel_visibility_custom(id);
   g_free(saved);g_free(key);
   return visible;
}

/* Chat workspace: four independent edge regions and a central content region. */
enum { RR_DOCK_LEFT, RR_DOCK_RIGHT, RR_DOCK_TOP, RR_DOCK_BOTTOM, RR_DOCK_COUNT };
typedef struct rr_chat_docks {
   GtkWidget *root, *center, *region[RR_DOCK_COUNT];
   GtkWidget *divider[RR_DOCK_COUNT], *junction[4];
   gboolean horizontal_corner[4]; /* NW, NE, SW, SE */
   gint drag_handle, drag_extent;
   gdouble drag_root_x, drag_root_y;
   gboolean drag_corner, drag_moved;
   GtkWidget *line[RR_DOCK_COUNT], *scroll[RR_DOCK_COUNT], *slot[RR_DOCK_COUNT];
   GtkWidget *section_root[RR_DOCK_COUNT];
   GPtrArray *sections[RR_DOCK_COUNT];
   gint extent[RR_DOCK_COUNT];
   gboolean collapsed[RR_DOCK_COUNT], user_collapsed[RR_DOCK_COUNT];
   guint width_bucket;
   char *scope;
} RRChatDocks;
static RRChatDocks *active_chat_docks, *shared_chat_docks;
static char *active_chat_room, *active_chat_server;
static void panel_dock_attach(RRFloatPanel *p, RRChatDocks *dock, gint edge);
static void panel_dock_attach_slot(RRFloatPanel *p, RRChatDocks *dock, gint edge, GtkWidget *slot);
static void panel_dock_detach(RRFloatPanel *p, gint root_x, gint root_y);
static void panel_dock_glow(RRChatDocks *d, gboolean dragging, gint target);
static gint panel_dock_hit(RRChatDocks *d, gint x_root, gint y_root);
static void panel_resize_targets_visibility(RRFloatPanel *p);
static void panel_chrome(RRFloatPanel *p);
static void panel_on_top_changed(GtkToggleButton *button, gpointer data);
static void panel_restore(GtkButton *button, gpointer data);
static void panel_view_snapshot(RRFloatPanel *p,const char *view);
static void panel_dock_size_save(RRFloatPanel *p);
static void panel_dock_coords_save(RRFloatPanel *p);
static void panel_dock_save(RRFloatPanel *p) {
   if (!p || p->modal) {
      return;
   }
   char *key = g_strdup_printf("ui.panel.dock.%s", p->id);
   const char *name = p->dock_edge == 0 ? "left" : p->dock_edge == 1 ? "right" : p->dock_edge == 2 ? "top" : p->dock_edge == 3 ? "bottom" : "";
   rrclient_database_setting_set(key, name);
   g_free(key);
   panel_view_snapshot(p,panel_active_view);
}

static const char *dock_edge_name(guint edge) {
   static const char *names[] = {"left", "right", "top", "bottom"};

   return names[edge];
}

static guint dock_width_bucket(gint width, guint previous) {
   if (previous == 1 && width < 800) {
      return 1;
   }

   if (previous == 2 && width >= 720 && width < 1450) {
      return 2;
   }

   if (previous == 3 && width >= 1370) {
      return 3;
   }

   return width < 760 ? 1 : width < 1410 ? 2 : 3;
}

static const char *dock_width_name(guint bucket) {
   return bucket == 1 ? "compact" : bucket == 2 ? "half" : "wide";
}

/* Stable profile + conversation identity; names may contain separators. */
static char *dock_scope(const char *server, const char *room) {
   if (!server || !room || !*room) {
      return NULL;
   }
   char *identity = g_strdup_printf("%zu:%s%s", strlen(server), server, room);
   char *scope = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
   g_free(identity);
   return scope;
}

static char *dock_extent_key(const RRChatDocks *d, guint edge, guint bucket) {
   if (d && d->scope) {
      return g_strdup_printf("ui.chat.workspace.%s.%s.%s.size", d->scope, dock_edge_name(edge), dock_width_name(bucket));
   }
   return g_strdup_printf("ui.chat.dock.%s.%s.size", dock_edge_name(edge), dock_width_name(bucket));
}

static char *dock_collapsed_key(const RRChatDocks *d, guint edge, guint bucket) {
   if (d && d->scope) {
      return g_strdup_printf("ui.chat.workspace.%s.%s.%s.collapsed", d->scope, dock_edge_name(edge), dock_width_name(bucket));
   }
   return g_strdup_printf("ui.chat.dock.%s.%s.collapsed", dock_edge_name(edge), dock_width_name(bucket));
}

/* Older global arrangements are defaults, not overwritten by tab edits. */
static char *dock_read(const RRChatDocks *d, guint edge, guint bucket, gboolean collapse) {
   char *key = collapse ? dock_collapsed_key(d, edge, bucket) : dock_extent_key(d, edge, bucket);
   char *value = rrclient_database_setting_get(key);
   g_free(key);
   if (!value && d && d->scope) {
      key = collapse ? dock_collapsed_key(NULL, edge, bucket) : dock_extent_key(NULL, edge, bucket);
      value = rrclient_database_setting_get(key);
      g_free(key);
   }
   return value;
}

/* The workspace owns geometry; resizing one edge never reparents another. */
static void dock_edge_set_extent(RRChatDocks *d, guint edge, gint extent) {
   (void)edge;
   (void)extent;
   if (d->root) {
      gtk_widget_queue_resize(d->root);
   }
}

/* A dock with no visible contents must never reserve its stored width or height. User collapse preference survives temporary room/page hiding. */
static void dock_edge_refresh(RRChatDocks *d, guint edge) {
   if (!d || edge >= RR_DOCK_COUNT) {
      return;
   }
   gboolean occupied = d->sections[edge]->len > 1;
   for (guint i = 0; !occupied && i < d->sections[edge]->len; i++) {
      GtkWidget *slot = g_ptr_array_index(d->sections[edge], i);
      GList *children = gtk_container_get_children(GTK_CONTAINER(slot));
      for (GList *it = children; it; it = it->next) {
         if (gtk_widget_get_visible(it->data)) {
            occupied = TRUE;
            break;
         }
      }
      g_list_free(children);
   }
   d->collapsed[edge] = d->user_collapsed[edge] || !occupied;
   gtk_widget_set_visible(d->section_root[edge], !d->collapsed[edge]);
   dock_edge_set_extent(d, edge, d->collapsed[edge] ? 12 : d->extent[edge]);
}

static void dock_workspace_refresh(RRChatDocks *d) {
   if (!d) {
      return;
   }

   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      dock_edge_refresh(d, edge);
   }
}

static gboolean dock_edge_line_press(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)unused;

   if (event->type != GDK_2BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   RRChatDocks *d = g_object_get_data(G_OBJECT(widget), "rr-docks");
   guint edge = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "rr-dock-edge")) - 1;

   if (!d || edge >= RR_DOCK_COUNT) {
      return FALSE;
   }
   d->user_collapsed[edge] = !d->user_collapsed[edge];
   char *key = dock_collapsed_key(d, edge, d->width_bucket ? d->width_bucket : 2);
   rrclient_database_setting_set(key, d->user_collapsed[edge] ? "true" : "false");
   g_free(key);
   dock_edge_refresh(d, edge);

   return TRUE;
}

static void dock_workspace_allocation(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
   (void)widget;
   RRChatDocks *d = data;

   if (!d || allocation->width < 320) {
      return;
   }
   guint next = dock_width_bucket(allocation->width, d->width_bucket);

   if (next == d->width_bucket) {
      return;
   }
   d->width_bucket = next;

   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      char *saved = dock_read(d, edge, next, FALSE);
      if (!saved) {
         char *legacy = g_strdup_printf("ui.chat.dock.%s.size", dock_edge_name(edge));
         saved = rrclient_database_setting_get(legacy);
         g_free(legacy);
      }
      d->extent[edge] = saved && *saved ? CLAMP(atoi(saved), 40, 1400) : (edge < 2 ? 230 : 108);
      g_free(saved);
      saved = dock_read(d, edge, next, TRUE);
      d->user_collapsed[edge] = saved && !strcmp(saved, "true");
      g_free(saved);
      dock_edge_refresh(d, edge);
   }
}

/* Geometry is independent of child requisitions, just as a GtkPaned with
 * shrink enabled is. A GtkFixed subclass retains normal GTK child ownership,
 * focus traversal and drawing while allocating the five regions explicitly. */
typedef struct {
   GtkFixed parent;
} RRWorkspace;
typedef struct {
   GtkFixedClass parent;
} RRWorkspaceClass;
G_DEFINE_TYPE(RRWorkspace, rr_workspace, GTK_TYPE_FIXED)

static void workspace_preferred(GtkWidget *widget, gint *minimum, gint *natural) {
   (void)widget;
   if (minimum) {
      *minimum = 32;
   }
   if (natural) {
      *natural = 320;
   }
}

static void workspace_child(GtkWidget *child, const GtkAllocation *outer, gint x, gint y, gint width, gint height) {
   GtkAllocation allocation = {outer->x + x, outer->y + y, MAX(1, width), MAX(1, height)};
   gtk_widget_size_allocate(child, &allocation);
   /* GTK children may retain a previous/natural clip when their parent is
    * a custom GtkFixed allocator. The current viewport is authoritative:
    * never let the center paint beneath an expanded dock. */
   gtk_widget_set_clip(child, &allocation);
}

/* Reserve the chat composer and tab strip even when GtkNotebook reports a
 * minimal scrolled-page height. The requested dock extents remain intact. */
static gint workspace_center_min_height(RRChatDocks *d, gint preferred,
                                         gint viewport_height) {
   gint reserved = MAX(200, preferred + 18);
   /* GtkNotebook's reported minimum deliberately ignores oversized pages.
    * The active chat composer and wrapped tab strip must instead remain
    * usable even when an upper or lower dock requests almost all space. */
   GtkWidget *notebook = d && d->root ?
      g_object_get_data(G_OBJECT(d->root), "rr-workspace-notebook") : NULL;
   if (GTK_IS_NOTEBOOK(notebook)) {
      GtkWidget *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook),
                       gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook)));
      GtkWidget *chat = page ?
         g_object_get_data(G_OBJECT(page), "rr-chat-box") : NULL;
      GtkWidget *composer = chat ?
         g_object_get_data(G_OBJECT(chat), "rr-chat-composer") : NULL;
      if (GTK_IS_WIDGET(composer)) {
         gint composer_min = 0, tab_height = 0;
         gtk_widget_get_preferred_height(composer, &composer_min, NULL);
         GtkWidget *strip = g_object_get_data(G_OBJECT(notebook),
                                             "rr-tab-strip-widget");
         if (GTK_IS_WIDGET(strip) && gtk_widget_get_visible(strip)) {
            tab_height = gtk_widget_get_allocated_height(strip);
            tab_height = MAX(32, tab_height);
            tab_height = MIN(tab_height, viewport_height / 3);
         }
         reserved = MAX(reserved, composer_min + tab_height + 96);
      }
   }
   return MIN(viewport_height, reserved);
}

static void workspace_allocate(GtkWidget *widget, GtkAllocation *allocation) {
   gtk_widget_set_allocation(widget, allocation);
   /* GtkFixed normally manages its clip during size_allocate. Our custom
    * allocator must do the same: otherwise dragging a dock divider changes
    * the child allocations but leaves chat/log/notebook painting clipped to
    * the previous viewport. */
   gtk_widget_set_clip(widget, allocation);
   RRChatDocks *d = g_object_get_data(G_OBJECT(widget), "rr-docks");
   if (!d) {
      return;
   }
   gint w = allocation->width, h = allocation->height;
   if (panel_hide_reasons & RR_FLOATING_HIDE_TAB) {
      workspace_child(d->center, allocation, 0, 0, w, h);
      return;
   }
   gint l = d->collapsed[0] ? 12 : d->extent[0];
   gint r = d->collapsed[1] ? 12 : d->extent[1];
   gint t = d->collapsed[2] ? 12 : d->extent[2];
   gint b = d->collapsed[3] ? 12 : d->extent[3];
   /* Saved dock extents are preferred sizes, never a minimum on the
    * center. When the upper dock expands, the main notebook must receive
    * the viewport height minus the actual dock extents. Only compress
    * docks if they would leave the center too small for a usable handle.
    * No temporary clamp is ever written back to the saved extents. */
   gint horizontal = MAX(2, w - MIN(80, w / 3));
   /* The main notebook has a composer (entry + Send) and a tab strip.
    * Those are usable controls, not spillable transcript content. Honor
    * the GTK-derived minimum where possible when the top dock expands.
    * Natural chat/history height is intentionally NOT a constraint. */
   gint min_center = 0;
   if (gtk_widget_get_visible(d->center)) {
      gtk_widget_get_preferred_height(d->center, &min_center, NULL);
   }
   /* The center's GTK minimum is often just the notebook viewport: it
    * excludes the active room's tab strip, composer and voice controls.
    * In particular the 112px fallback allowed a tall top dock to push
    * Send/Listen/PTT below the clipped page. Reserve a genuine chat
    * viewport before allocating the discretionary dock space. */
   /* The visible center is inset on BOTH edges by divider grab areas.
    * Reserve those 18 px before distributing discretionary height to
    * top/bottom docks; otherwise a large dock clips the chat composer. */
   const gint center_inset = 9;
   min_center = workspace_center_min_height(d, min_center, h);
   gint vertical = MAX(0, h - min_center - 2 * center_inset);
   if (l + r > horizontal) {
      l = MAX(1, l * horizontal / (l + r));
      r = MAX(1, horizontal - l);
   }
   if (t + b > vertical) {
      t = MAX(1, t * vertical / (t + b));
      b = MAX(1, vertical - t);
   }
   gint cw = MAX(1, w - l - r), ch = MAX(1, h - t - b);
   gboolean nw = d->horizontal_corner[0], ne = d->horizontal_corner[1];
   gboolean sw = d->horizontal_corner[2], se = d->horizontal_corner[3];
   /* The dock splitters occupy 12px centered on each region boundary.
    * Inset the main content past their grab area so the notebook/chat never
    * renders beneath the movement bars. This is only a visual allocation
    * margin; saved dock extents and splitter hit targets stay unchanged. */
   const gint inset_x = MIN(center_inset, MAX(0, (cw - 1) / 2));
   const gint inset_y = MIN(center_inset, MAX(0, (ch - 1) / 2));
   /* Allocate the main content using the exact remaining viewport. Reflow
    * notebook/chat children on both growth and shrink, rather than using
    * their old requisition or the saved height of the upper dock. */
   workspace_child(d->center, allocation, l + inset_x, t + inset_y, cw - 2 * inset_x, ch - 2 * inset_y);
   workspace_child(d->region[0], allocation, 0, nw ? t : 0, l, h - (nw ? t : 0) - (sw ? b : 0));
   workspace_child(d->region[1], allocation, w - r, ne ? t : 0, r, h - (ne ? t : 0) - (se ? b : 0));
   workspace_child(d->region[2], allocation, nw ? 0 : l, 0, w - (nw ? 0 : l) - (ne ? 0 : r), t);
   workspace_child(d->region[3], allocation, sw ? 0 : l, h - b, w - (sw ? 0 : l) - (se ? 0 : r), b);
   /* A generous centered grab region remains reachable when a dock is
    * squeezed to its minimum. Keep it above the region children. */
   workspace_child(d->divider[0], allocation, l - 6, t, 12, ch);
   workspace_child(d->divider[1], allocation, w - r - 6, t, 12, ch);
   workspace_child(d->divider[2], allocation, l, t - 6, cw, 12);
   workspace_child(d->divider[3], allocation, l, h - b - 6, cw, 12);
   for (guint i = 0; i < 4; i++) {
      workspace_child(d->junction[i], allocation, (i & 1 ? w - r : l) - 6, (i & 2 ? h - b : t) - 6, 12, 12);
   }
}

static void rr_workspace_class_init(RRWorkspaceClass *klass) {
   GtkWidgetClass *widget = GTK_WIDGET_CLASS(klass);
   widget->get_preferred_width = workspace_preferred;
   widget->get_preferred_height = workspace_preferred;
   widget->size_allocate = workspace_allocate;
}

static void rr_workspace_init(RRWorkspace *workspace) {
   gtk_widget_set_has_window(GTK_WIDGET(workspace), FALSE);
}

static char *dock_corner_key(RRChatDocks *d, guint corner) {
   const char *names[] = {"nw", "ne", "sw", "se"};
   if (d->scope) {
      return g_strdup_printf("ui.chat.workspace.%s.corner-%s", d->scope, names[corner]);
   }
   return g_strdup_printf("ui.chat.dock.corner-%s", names[corner]);
}

static void dock_corner_save(RRChatDocks *d, guint corner) {
   char *key = dock_corner_key(d, corner);
   rrclient_database_setting_defer(key, d->horizontal_corner[corner] ? "horizontal" : "vertical");
   g_free(key);
}

static gboolean workspace_handle_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRChatDocks *d = data;
   gboolean corner = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "rr-junction"));
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "rr-handle-index"));
   if (event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   if (event->type == GDK_2BUTTON_PRESS) {
      d->drag_handle = -1;
      if (corner) {
         d->horizontal_corner[index] = !d->horizontal_corner[index];
         dock_corner_save(d, index);
         gtk_widget_queue_resize(d->root);
      } else {
         dock_edge_line_press(d->line[index], event, NULL);
      }
      return TRUE;
   }
   if (event->type != GDK_BUTTON_PRESS) {
      return FALSE;
   }
   d->drag_handle = index;
   d->drag_corner = corner;
   d->drag_moved = FALSE;
   d->drag_root_x = event->x_root;
   d->drag_root_y = event->y_root;
   d->drag_extent = index < 2 ? gtk_widget_get_allocated_width(d->region[index]) : gtk_widget_get_allocated_height(d->region[index]);
   return TRUE;
}

static gboolean workspace_handle_motion(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   (void)widget;
   RRChatDocks *d = data;
   if (d->drag_handle < 0 || !(event->state & GDK_BUTTON1_MASK)) {
      return FALSE;
   }
   guint index = d->drag_handle;
   gdouble dx = event->x_root - d->drag_root_x;
   gdouble dy = event->y_root - d->drag_root_y;
   if (!d->drag_moved && MAX(fabs(dx), fabs(dy)) < 8.) {
      return TRUE;
   }
   d->drag_moved = TRUE;
   if (d->drag_corner) {
      d->horizontal_corner[index] = fabs(dx) >= fabs(dy);
   } else {
      gint delta = index < 2 ? (gint)dx : (gint)dy;
      if (index == RR_DOCK_RIGHT || index == RR_DOCK_BOTTOM) {
         delta = -delta;
      }
      /* A dock collapsed to its minimum is still draggable. Restore it on
       * outward motion, rather than trapping the pointer at a 12px strip. */
      if (d->user_collapsed[index] && delta > 0) {
         d->user_collapsed[index] = FALSE;
         char *key = dock_collapsed_key(d, index, d->width_bucket ? d->width_bucket : 2);
         rrclient_database_setting_defer(key, "false");
         g_free(key);
         dock_edge_refresh(d, index);
      }
      if (!d->collapsed[index]) {
         gint baseline = MAX(40, d->drag_extent);
         d->extent[index] = CLAMP(baseline + delta, 40, 1400);
      }
   }
   /* The workspace's requisition is intentionally constant. Reallocate its
    * actual child rectangles, not merely their preferred sizes. */
   gtk_widget_queue_allocate(d->root);
   gtk_widget_queue_draw(d->root);
   return TRUE;
}

static gboolean workspace_handle_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   RRChatDocks *d = data;
   if (event->button != GDK_BUTTON_PRIMARY || d->drag_handle < 0) {
      return FALSE;
   }
   guint index = d->drag_handle;
   d->drag_handle = -1;
   if (d->drag_moved) {
      if (d->drag_corner) {
         dock_corner_save(d, index);
      } else if (!d->collapsed[index]) {
         char *key = dock_extent_key(d, index, d->width_bucket ? d->width_bucket : 2);
         char *value = g_strdup_printf("%d", d->extent[index]);
         rrclient_database_setting_defer(key, value);
         g_free(value);
         g_free(key);
      }
   }
   return TRUE;
}

/* The workspace divider is an input-only resize affordance: advertise
 * the drag axis before the user clicks, including when the dock is folded. */
static gboolean dock_resize_cursor(GtkWidget *widget, GdkEventCrossing *event, gpointer unused) {
   (void)unused;
   GdkWindow *window = gtk_widget_get_window(widget);
   if (!window) return FALSE;
   const gboolean corner = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "rr-junction"));
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "rr-handle-index"));
   const char *name = corner ? "move" : index < 2 ? "ew-resize" : "ns-resize";
   GdkCursor *cursor = event->type == GDK_ENTER_NOTIFY
      ? gdk_cursor_new_from_name(gdk_window_get_display(window), name) : NULL;
   gdk_window_set_cursor(window, cursor);
   if (cursor) g_object_unref(cursor);
   return FALSE;
}

static GtkWidget *workspace_handle(RRChatDocks *d, guint index, gboolean corner) {
   GtkWidget *handle = gtk_event_box_new();
   gtk_style_context_add_class(gtk_widget_get_style_context(handle), corner ? "rr-dock-junction" : "rr-chat-dock-line");
   gtk_widget_set_tooltip_text(handle, corner ? "Drag horizontally for full-width horizontal dock; vertically for taller side dock. Double-click to toggle."
                                              : "Drag to resize; double-click to collapse or restore.");
   g_object_set_data(G_OBJECT(handle), "rr-junction", GINT_TO_POINTER(corner));
   g_object_set_data(G_OBJECT(handle), "rr-handle-index", GUINT_TO_POINTER(index));
   gtk_widget_add_events(handle, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                 GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
   g_signal_connect(handle, "enter-notify-event", G_CALLBACK(dock_resize_cursor), NULL);
   g_signal_connect(handle, "leave-notify-event", G_CALLBACK(dock_resize_cursor), NULL);
   g_signal_connect(handle, "button-press-event", G_CALLBACK(workspace_handle_press), d);
   g_signal_connect(handle, "motion-notify-event", G_CALLBACK(workspace_handle_motion), d);
   g_signal_connect(handle, "button-release-event", G_CALLBACK(workspace_handle_release), d);
   gtk_fixed_put(GTK_FIXED(d->root), handle, 0, 0);
   gtk_widget_show(handle);
   return handle;
}

static void dock_edge_style(void) {
   static gboolean installed = FALSE;

   if (installed) {
      return;
   }
   installed = TRUE;
   GtkCssProvider *css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(css,
                                   ".rr-chat-dock-paned > separator { min-width: 4px; min-height: 4px; }"
                                   ".rr-chat-dock-line { background-color: alpha(@theme_fg_color,.10);"
                                   " border: 1px solid alpha(@theme_fg_color,.25); border-radius: 3px; }"
                                   ".rr-chat-dock-line.rr-dock-drag { background-color: rgba(0,190,240,.24);"
                                   " border: 1px solid #22d6ff; }"
                                   ".rr-chat-dock-line.rr-dock-target { background-color: rgba(0,190,240,.55);"
                                   " border: 2px solid #22d6ff; }"
                                   ".rr-dock-junction { background-color: @theme_bg_color; border: 1px solid @theme_fg_color; border-radius: 3px; }"
                                   ".rr-dock-junction:hover { background-color: @theme_selected_bg_color; }"
                                   ".rr-chat-dock-region.rr-dock-target { background-color: rgba(34,214,255,.12); }"
                                   ".rr-floating-panel.rr-dock-drag { border: 2px solid #22d6ff; }"
                                   ".rr-chat-docking { border: 1px solid rgba(34,214,255,.55); }",
                                   -1, NULL);
   gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(css);
}

/* The dock viewport owns its size.  Neither saved dimensions nor the
 * natural requisition of a panel may enlarge it.  In particular a long
 * userlist row must never make a side panel grow on roster updates. */
static void dock_slot_constrain(GtkWidget *viewport, GtkAllocation *allocation, gpointer unused) {
   (void)unused;
   if (allocation->width < 20 || allocation->height < 20) {
      return;
   }
   GtkWidget *slot = g_object_get_data(G_OBJECT(viewport), "rr-dock-slot");
   if (!GTK_IS_FIXED(slot)) {
      return;
   }
   GList *children = gtk_container_get_children(GTK_CONTAINER(slot));
   for (GList *it = children; it; it = it->next) {
      GtkWidget *frame = it->data;
      RRFloatPanel *p = g_object_get_data(G_OBJECT(frame), "rr-float-owner");
      if (!p || p->dock_edge < 0 || p->dragging || p->resizing || !gtk_widget_get_visible(frame)) {
         continue;
      }
      /* A bad saved offset must not hide the left edge (and its resize
       * target) outside a non-scrolling dock. */
      gint x = CLAMP(p->dock_x, 0, MAX(0, allocation->width - 100));
      gint y = CLAMP(p->dock_y, 0, MAX(0, allocation->height - 48));
      if (x != p->dock_x || y != p->dock_y) {
         p->dock_x = x;
         p->dock_y = y;
         gtk_fixed_move(GTK_FIXED(slot), frame, x, y);
         panel_dock_coords_save(p);
      }
      gint max_w = MAX(90, allocation->width - x - 4);
      gint max_h = MAX(48, allocation->height - y - 4);
      gint natural_w = 220;
      if (p->dock_width <= 0 && !g_str_has_prefix(p->id, "userlist-")) {
         GtkRequisition natural;
         gtk_widget_get_preferred_size(frame, NULL, &natural);
         natural_w = natural.width;
      }
      /* Content-sized controls must never get a requested width from the
       * dock.  GtkFixed gives them their natural requisition, recalculated
       * when their zoom changes.  Clamping their size request to the viewport
       * made the Volume panel snap to its dock width at every allocation. */
      if (p->content_sized) {
         gint req_w = -1, req_h = -1;
         gtk_widget_get_size_request(frame, &req_w, &req_h);
         if (req_w != -1 || req_h != -1) {
            gtk_widget_set_size_request(frame, -1, -1);
         }
         continue;
      }
      gint desired_w = p->dock_width > 0 ? p->dock_width : MAX(100, MIN(natural_w, max_w));
      /* Do not reapply expanded height while rolled up. */
      gint desired_h = !p->rolled && p->dock_height > 0 ? p->dock_height : -1;
      gint width = CLAMP(desired_w, 90, max_w);
      gint height = desired_h > 0 ? CLAMP(desired_h, 48, max_h) : -1;
      gint req_w = -1, req_h = -1;
      gtk_widget_get_size_request(frame, &req_w, &req_h);
      if (req_w != width || req_h != height) {
         gtk_widget_set_size_request(frame, width, height);
      }
      /* A temporary viewport allocation (including the first pass after
       * growing a dock) must not overwrite the user's preferred size. */
   }
   g_list_free(children);
}

/* Each leaf is an ordinary dock canvas. Splitting reparents its wrapper,
 * never the panels inside it. A stable leaf ID follows the original canvas. */
static gboolean dock_section_menu(GtkWidget *widget, GdkEventButton *event, gpointer data);
static GtkWidget *dock_section_new(RRChatDocks *d, guint edge, guint id) {
   GtkWidget *slot = gtk_fixed_new();
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   GtkWidget *surface = gtk_event_box_new();
   gtk_event_box_set_visible_window(GTK_EVENT_BOX(surface), FALSE);
   gtk_container_add(GTK_CONTAINER(surface), slot);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 1);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 1);
   gtk_container_add(GTK_CONTAINER(scroll), surface);
   g_object_set_data(G_OBJECT(slot), "rr-docks", d);
   g_object_set_data(G_OBJECT(slot), "rr-dock-edge", GUINT_TO_POINTER(edge + 1));
   g_object_set_data(G_OBJECT(slot), "rr-section-id", GUINT_TO_POINTER(id + 1));
   g_object_set_data(G_OBJECT(slot), "rr-section-scroll", scroll);
   g_object_set_data(G_OBJECT(scroll), "rr-dock-slot", slot);
   g_signal_connect(scroll, "size-allocate", G_CALLBACK(dock_slot_constrain), NULL);
   gtk_widget_add_events(surface, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(surface, "button-press-event", G_CALLBACK(dock_section_menu), slot);
   gtk_widget_show_all(scroll);
   g_ptr_array_add(d->sections[edge], slot);
   return scroll;
}

static char *dock_tree_key(RRChatDocks *d, guint edge) {
   return g_strdup_printf("ui.chat.workspace.%s.%s.sections", d->scope ? d->scope : "global", dock_edge_name(edge));
}

static void dock_tree_encode(GtkWidget *widget, GString *out) {
   if (GTK_IS_PANED(widget)) {
      GtkPaned *pane = GTK_PANED(widget);
      gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(pane)) == GTK_ORIENTATION_HORIZONTAL;
      gint size = horizontal ? gtk_widget_get_allocated_width(widget) : gtk_widget_get_allocated_height(widget);
      gint ratio = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "rr-section-ratio"));
      if (size > 20 && gtk_widget_get_mapped(widget)) {
         ratio = CLAMP(gtk_paned_get_position(pane) * 1000 / size, 50, 950);
      }
      g_string_append_printf(out, "%c%d(", horizontal ? 'H' : 'V', ratio ? ratio : 500);
      dock_tree_encode(gtk_paned_get_child1(pane), out);
      g_string_append_c(out, ',');
      dock_tree_encode(gtk_paned_get_child2(pane), out);
      g_string_append_c(out, ')');
   } else {
      GtkWidget *slot = g_object_get_data(G_OBJECT(widget), "rr-dock-slot");
      g_string_append_printf(out, "L%u", GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(slot), "rr-section-id")) - 1);
   }
}

static void dock_tree_save(RRChatDocks *d, guint edge) {
   GString *out = g_string_new(NULL);
   dock_tree_encode(d->section_root[edge], out);
   char *key = dock_tree_key(d, edge);
   rrclient_database_setting_defer(key, out->str);
   g_free(key);
   g_string_free(out, TRUE);
}

static void dock_split_allocate(GtkWidget *widget, GtkAllocation *allocation, gpointer unused) {
   (void)unused;
   gint size = gtk_orientable_get_orientation(GTK_ORIENTABLE(widget)) == GTK_ORIENTATION_HORIZONTAL ? allocation->width : allocation->height;
   if (size > 20 && !g_object_get_data(G_OBJECT(widget), "rr-section-sized")) {
      gint ratio = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "rr-section-ratio"));
      g_object_set_data(G_OBJECT(widget), "rr-section-sized", GINT_TO_POINTER(1));
      gtk_paned_set_position(GTK_PANED(widget), size * ratio / 1000);
   }
}

static gboolean dock_split_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRChatDocks *d = data;
   if (event->button == GDK_BUTTON_PRIMARY) {
      guint edge = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "rr-dock-edge")) - 1;
      dock_tree_save(d, edge);
   }
   return FALSE;
}

static GtkWidget *dock_split_pane(RRChatDocks *d, guint edge, gboolean horizontal, gint ratio) {
   GtkWidget *pane = gtk_paned_new(horizontal ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
   gtk_paned_set_wide_handle(GTK_PANED(pane), TRUE);
   g_object_set_data(G_OBJECT(pane), "rr-dock-edge", GUINT_TO_POINTER(edge + 1));
   g_object_set_data(G_OBJECT(pane), "rr-section-ratio", GINT_TO_POINTER(ratio));
   gtk_widget_add_events(pane, GDK_BUTTON_RELEASE_MASK);
   g_signal_connect(pane, "size-allocate", G_CALLBACK(dock_split_allocate), NULL);
   g_signal_connect(pane, "button-release-event", G_CALLBACK(dock_split_release), d);
   gtk_widget_show(pane);
   return pane;
}

/* Validate the complete serialized tree before allocating any GTK objects.
 * At most four nested splits and sixteen leaves per edge. */
static gboolean dock_tree_validate(const char **cursor, guint depth, guint *seen) {
   char kind = *(*cursor)++;
   if (kind != 'L' && kind != 'H' && kind != 'V') {
      return FALSE;
   }
   if (!g_ascii_isdigit(**cursor)) {
      return FALSE;
   }
   char *end;
   guint64 n = g_ascii_strtoull(*cursor, &end, 10);
   *cursor = end;
   if (kind == 'L') {
      if (n >= 16 || (*seen & (1u << n))) {
         return FALSE;
      }
      *seen |= 1u << n;
      return TRUE;
   }
   if (depth >= 4 || n < 50 || n > 950 || **cursor != '(') {
      return FALSE;
   }
   ++*cursor;
   if (!dock_tree_validate(cursor, depth + 1, seen) || **cursor != ',') {
      return FALSE;
   }
   ++*cursor;
   if (!dock_tree_validate(cursor, depth + 1, seen) || **cursor != ')') {
      return FALSE;
   }
   ++*cursor;
   return TRUE;
}

static GtkWidget *dock_tree_decode(RRChatDocks *d, guint edge, const char **cursor) {
   char kind = *(*cursor)++;
   char *end;
   guint n = (guint)g_ascii_strtoull(*cursor, &end, 10);
   *cursor = end;
   if (kind == 'L') {
      return dock_section_new(d, edge, n);
   }
   GtkWidget *pane = dock_split_pane(d, edge, kind == 'H', n);
   ++*cursor;
   GtkWidget *first = dock_tree_decode(d, edge, cursor);
   ++*cursor;
   GtkWidget *second = dock_tree_decode(d, edge, cursor);
   ++*cursor;
   gtk_paned_pack1(GTK_PANED(pane), first, TRUE, TRUE);
   gtk_paned_pack2(GTK_PANED(pane), second, TRUE, TRUE);
   return pane;
}

static void dock_section_split(GtkMenuItem *item, gpointer data) {
   GtkWidget *slot = data;
   RRChatDocks *d = g_object_get_data(G_OBJECT(slot), "rr-docks");
   guint edge = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(slot), "rr-dock-edge")) - 1;
   guint direction = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rr-split-direction"));
   GtkWidget *old = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
   GtkWidget *parent = gtk_widget_get_parent(old);
   guint depth = 0, used = 0;
   for (GtkWidget *w = parent; GTK_IS_PANED(w); w = gtk_widget_get_parent(w)) {
      depth++;
   }
   if (depth >= 4 || d->sections[edge]->len >= 16) {
      return;
   }
   for (guint i = 0; i < d->sections[edge]->len; i++) {
      GtkWidget *leaf = g_ptr_array_index(d->sections[edge], i);
      used |= 1u << (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(leaf), "rr-section-id")) - 1);
   }
   guint id = 0;
   while (used & (1u << id)) {
      id++;
   }
   gboolean first = GTK_IS_PANED(parent) && gtk_paned_get_child1(GTK_PANED(parent)) == old;
   GtkWidget *pane = dock_split_pane(d, edge, direction >= 2, 500);
   GtkWidget *empty = dock_section_new(d, edge, id);
   g_object_ref(old);
   gtk_container_remove(GTK_CONTAINER(parent), old);
   if (direction == 0 || direction == 2) {
      gtk_paned_pack1(GTK_PANED(pane), empty, TRUE, TRUE);
      gtk_paned_pack2(GTK_PANED(pane), old, TRUE, TRUE);
   } else {
      gtk_paned_pack1(GTK_PANED(pane), old, TRUE, TRUE);
      gtk_paned_pack2(GTK_PANED(pane), empty, TRUE, TRUE);
   }
   g_object_unref(old);
   if (GTK_IS_PANED(parent)) {
      if (first) {
         gtk_paned_pack1(GTK_PANED(parent), pane, TRUE, TRUE);
      } else {
         gtk_paned_pack2(GTK_PANED(parent), pane, TRUE, TRUE);
      }
   } else {
      d->section_root[edge] = pane;
      gtk_box_pack_start(GTK_BOX(parent), pane, TRUE, TRUE, 0);
      if (edge == RR_DOCK_LEFT || edge == RR_DOCK_TOP) {
         gtk_box_reorder_child(GTK_BOX(parent), pane, 0);
      }
   }
   gtk_widget_set_no_show_all(d->section_root[edge], TRUE);
   gtk_widget_show(pane);
   dock_edge_refresh(d, edge);
   dock_tree_save(d, edge);
}

static gboolean dock_section_menu(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   GtkWidget *slot = data;
   /* Do not steal context menus from a panel or its descendants. */
   GtkWidget *target = gtk_get_event_widget((GdkEvent *)event);
   if (event->button != GDK_BUTTON_SECONDARY || event->type != GDK_BUTTON_PRESS || (target != widget && target != slot)) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   const char *labels[] = {"Split Up", "Split Down", "Split Left", "Split Right"};
   for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
      GtkWidget *item = gtk_menu_item_new_with_label(labels[i]);
      g_object_set_data(G_OBJECT(item), "rr-split-direction", GUINT_TO_POINTER(i));
      g_signal_connect(item, "activate", G_CALLBACK(dock_section_split), slot);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   }
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   return TRUE;
}

static void dock_edge_create(RRChatDocks *d, guint edge) {
   GtkWidget *region = gtk_box_new(edge < 2 ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, 0);
   gtk_style_context_add_class(gtk_widget_get_style_context(region), "rr-chat-dock-region");
   GtkWidget *line = gtk_event_box_new();
   gtk_widget_set_size_request(line, edge < 2 ? 5 : -1, edge < 2 ? -1 : 5);
   gtk_widget_set_tooltip_text(line, "Drop a panel here to dock. Double-click to collapse/restore; drag the divider to resize.");
   gtk_widget_add_events(line, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
   g_object_set_data(G_OBJECT(line), "rr-junction", GINT_TO_POINTER(FALSE));
   g_object_set_data(G_OBJECT(line), "rr-handle-index", GUINT_TO_POINTER(edge));
   g_signal_connect(line, "enter-notify-event", G_CALLBACK(dock_resize_cursor), NULL);
   g_signal_connect(line, "leave-notify-event", G_CALLBACK(dock_resize_cursor), NULL);
   g_object_set_data(G_OBJECT(line), "rr-docks", d);
   g_object_set_data(G_OBJECT(line), "rr-dock-edge", GUINT_TO_POINTER(edge + 1));
   g_signal_connect(line, "button-press-event", G_CALLBACK(dock_edge_line_press), NULL);
   gtk_style_context_add_class(gtk_widget_get_style_context(line), "rr-chat-dock-line");
   d->sections[edge] = g_ptr_array_new();
   char *tree_key = dock_tree_key(d, edge);
   char *saved = rrclient_database_setting_get(tree_key);
   g_free(tree_key);
   const char *cursor = saved;
   guint seen = 0;
   GtkWidget *tree;
   if (saved && *saved && dock_tree_validate(&cursor, 0, &seen) && !*cursor && (seen & 1)) {
      cursor = saved;
      tree = dock_tree_decode(d, edge, &cursor);
   } else {
      tree = dock_section_new(d, edge, 0);
   }
   g_free(saved);
   for (guint i = 0; i < d->sections[edge]->len; i++) {
      GtkWidget *slot = g_ptr_array_index(d->sections[edge], i);
      if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(slot), "rr-section-id")) == 1) {
         d->slot[edge] = slot;
         d->scroll[edge] = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
      }
   }
   d->section_root[edge] = tree;
   if (edge == RR_DOCK_RIGHT || edge == RR_DOCK_BOTTOM) {
      gtk_box_pack_start(GTK_BOX(region), line, FALSE, FALSE, 0);
   }
   gtk_box_pack_start(GTK_BOX(region), tree, TRUE, TRUE, 0);
   if (edge == RR_DOCK_LEFT || edge == RR_DOCK_TOP) {
      gtk_box_pack_end(GTK_BOX(region), line, FALSE, FALSE, 0);
   }
   gtk_widget_set_hexpand(region, TRUE);
   gtk_widget_set_vexpand(region, TRUE);
   gtk_widget_show_all(region);
   gtk_widget_set_no_show_all(tree, TRUE);
   gtk_widget_hide(tree);
   d->region[edge] = region;
   d->line[edge] = line;
   d->collapsed[edge] = TRUE;
   char *key = g_strdup_printf("ui.chat.dock.%s.size", dock_edge_name(edge));
   char *val = rrclient_database_setting_get(key);
   d->extent[edge] = val && *val ? CLAMP(atoi(val), 40, 1400) : (edge < 2 ? 230 : 108);
   g_free(val);
   g_free(key);
}

static void dock_workspace_destroy(GtkWidget *widget, gpointer data) {
   (void)widget;
   RRChatDocks *d = data;

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;

      if (p->frame && p->dock_edge >= 0 && gtk_widget_is_ancestor(p->frame, d->root) && !gtk_widget_in_destruction(GTK_WIDGET(p->overlay))) {
         /* Closing a chat tab must not erase its saved docking preference. */
         gint edge = p->dock_edge;
         panel_dock_detach(p, -1, -1);
         p->dock_edge = edge;
         panel_dock_save(p);
      }
   }

   if (shared_chat_docks == d) {
      shared_chat_docks = NULL;
   }
   if (active_chat_docks == d) {
      active_chat_docks = NULL;
      g_clear_pointer(&active_chat_room, g_free);
      g_clear_pointer(&active_chat_server, g_free);
   }
}

static void dock_workspace_free(gpointer data) {
   RRChatDocks *d = data;
   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      g_ptr_array_unref(d->sections[edge]);
   }
   g_free(d->scope);
   g_free(d);
}

GtkWidget *rr_floating_panel_chat_workspace(GtkWidget *chat, GtkWidget *page) {
   if (!GTK_IS_WIDGET(chat) || !GTK_IS_WIDGET(page)) {
      return chat;
   }
   RRChatDocks *d = g_new0(RRChatDocks, 1);
   d->scope = dock_scope(g_object_get_data(G_OBJECT(page), "rr-chat-server"), g_object_get_data(G_OBJECT(page), "rr-chat-name"));
   dock_edge_style();

   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      dock_edge_create(d, edge);
   }

   d->root = g_object_new(rr_workspace_get_type(), NULL);
   d->center = chat;
   d->drag_handle = -1;
   g_object_set_data(G_OBJECT(d->root), "rr-docks", d);
   gtk_widget_set_hexpand(d->root, TRUE);
   gtk_widget_set_vexpand(d->root, TRUE);
   gtk_fixed_put(GTK_FIXED(d->root), chat, 0, 0);
   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      gtk_fixed_put(GTK_FIXED(d->root), d->region[edge], 0, 0);
   }
   for (guint edge = 0; edge < RR_DOCK_COUNT; edge++) {
      d->divider[edge] = workspace_handle(d, edge, FALSE);
   }
   for (guint corner = 0; corner < 4; corner++) {
      char *key = dock_corner_key(d, corner);
      char *saved = rrclient_database_setting_get(key);
      g_free(key);
      if (!saved && d->scope) {
         RRChatDocks global = {0};
         key = dock_corner_key(&global, corner);
         saved = rrclient_database_setting_get(key);
         g_free(key);
      }
      d->horizontal_corner[corner] = saved && !strcmp(saved, "horizontal");
      g_free(saved);
      d->junction[corner] = workspace_handle(d, corner, TRUE);
   }
   g_signal_connect(d->root, "size-allocate", G_CALLBACK(dock_workspace_allocation), d);

   g_object_set_data_full(G_OBJECT(page), "rr-chat-docks", d, dock_workspace_free);
   g_signal_connect(page, "destroy", G_CALLBACK(dock_workspace_destroy), d);

   return d->root;
}

GtkWidget *rr_floating_panel_main_workspace(GtkWidget *content, GtkWidget *notebook) {
   GtkWidget *root = rr_floating_panel_chat_workspace(content, notebook);
   g_object_set_data(G_OBJECT(root), "rr-workspace-notebook", notebook);
   shared_chat_docks = g_object_get_data(G_OBJECT(notebook), "rr-chat-docks");
   active_chat_docks = shared_chat_docks;
   return root;
}

static gboolean panel_room_matches(RRFloatPanel *p) {
   if (!p->chat_room) {
      return TRUE;
   }

   return active_chat_docks && !g_strcmp0(p->chat_room, active_chat_room) && !g_strcmp0(p->chat_server, active_chat_server);
}

static void panel_room_visibility(RRFloatPanel *p) {
   if (!p->chat_room || !p->frame) {
      return;
   }
   p->room_hidden = !panel_room_matches(p);

   if (p->room_hidden) {
      gtk_widget_hide(p->frame);
   } else if (!p->minimized && !p->explicitly_hidden && !p->temporarily_hidden && rr_floating_panel_visible_in_view(p->id) &&
              !((panel_hide_reasons & ~RR_FLOATING_HIDE_TAB) &&
                !p->temporary_override &&
                (g_strcmp0(p->id, "client-recordings") ||
                 (panel_hide_reasons & RR_FLOATING_HIDE_MANUAL)))) {
      gtk_widget_show(p->frame);
   }

   if (p->dock_edge >= 0 && active_chat_docks && gtk_widget_is_ancestor(p->frame, active_chat_docks->root)) {
      dock_workspace_refresh(active_chat_docks);
   }
}

void rr_floating_panel_chat_activate(GtkWidget *page) {
   RRChatDocks *d = page ? g_object_get_data(G_OBJECT(page), "rr-chat-docks") : NULL;
   if (shared_chat_docks) {
      d = shared_chat_docks;
   }
   active_chat_docks = d;
   const char *room = page ? g_object_get_data(G_OBJECT(page), "rr-chat-name") : NULL;
   if (room || !shared_chat_docks) {
      g_free(active_chat_room);
      g_free(active_chat_server);
      active_chat_room = g_strdup(room);
      active_chat_server = page ? g_strdup(g_object_get_data(G_OBJECT(page), "rr-chat-server")) : NULL;
   }

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;

      if (p->dock_edge >= 0 && d && panel_room_matches(p) && !p->modal) {
         panel_dock_attach(p, d, p->dock_edge);
      }
      panel_room_visibility(p);
   }

   if (d) {
      dock_workspace_refresh(d);
   }
}

void rr_floating_panel_set_chat_room(RRFloatPanel *p, const char *server, const char *room) {
   if (!p) {
      return;
   }
   g_free(p->chat_room);
   g_free(p->chat_server);
   p->chat_room = room && *room ? g_strdup(room) : NULL;
   p->chat_server = p->chat_room ? g_strdup(server ? server : "") : NULL;
   panel_room_visibility(p);
}

void rr_floating_panel_default_dock(RRFloatPanel *p, guint edge) {
   if (!p || edge >= RR_DOCK_COUNT || p->modal) {
      return;
   }
   char *key = g_strdup_printf("ui.panel.dock.%s", p->id);
   char *saved = rrclient_database_setting_get(key);

   if (!saved) {
      p->dock_edge = edge;
      panel_dock_save(p);
   }
   g_free(saved);
   g_free(key);
}

static void panel_dock_glow(RRChatDocks *d, gboolean dragging, gint target) {
   if (!d) {
      return;
   }
   GtkStyleContext *workspace = gtk_widget_get_style_context(d->root);

   if (dragging) {
      gtk_style_context_add_class(workspace, "rr-chat-docking");
   } else {
      gtk_style_context_remove_class(workspace, "rr-chat-docking");
   }

   for (guint i = 0; i < RR_DOCK_COUNT; i++) {
      GtkStyleContext *ctx = gtk_widget_get_style_context(d->line[i]);
      GtkStyleContext *region_ctx = gtk_widget_get_style_context(d->region[i]);

      if (dragging) {
         gtk_style_context_add_class(ctx, "rr-dock-drag");
      } else {
         gtk_style_context_remove_class(ctx, "rr-dock-drag");
      }

      if (dragging && target == (gint)i) {
         gtk_style_context_add_class(ctx, "rr-dock-target");
         gtk_style_context_add_class(region_ctx, "rr-dock-target");
      } else {
         gtk_style_context_remove_class(ctx, "rr-dock-target");
         gtk_style_context_remove_class(region_ctx, "rr-dock-target");
      }
   }
}

static gboolean panel_dock_contains(RRChatDocks *d, guint edge, gint x_root, gint y_root);

static gint panel_dock_hit(RRChatDocks *d, gint x_root, gint y_root) {
   if (!d || (panel_hide_reasons & RR_FLOATING_HIDE_TAB) || !gtk_widget_get_realized(d->root)) {
      return -1;
   }
   GtkWidget *overlay = gtk_widget_get_toplevel(d->root);
   GdkWindow *win = gtk_widget_get_window(overlay);

   if (!win) {
      return -1;
   }
   gint origin_x = 0, origin_y = 0, root_x = 0, root_y = 0;
   gdk_window_get_origin(win, &origin_x, &origin_y);

   if (!gtk_widget_translate_coordinates(d->root, overlay, 0, 0, &root_x, &root_y)) {
      return -1;
   }
   gint x = x_root - origin_x - root_x, y = y_root - origin_y - root_y;
   gint w = gtk_widget_get_allocated_width(d->root);
   gint h = gtk_widget_get_allocated_height(d->root);

   if (x < 0 || y < 0 || x >= w || y >= h) {
      return -1;
   }
   /* The entire visible dock is a target, not just a narrow edge strip.
    * Prefer a region over edge proximity so crossing dock-to-dock works. */
   for (gint i = 0; i < RR_DOCK_COUNT; i++) {
      if (panel_dock_contains(d, i, x_root, y_root)) {
         return i;
      }
   }
   gint margin = CLAMP(MIN(w, h) / 9, 26, 55);
   gint distances[] = {x, w - x, y, h - y};
   gint best = -1, best_dist = margin + 1;

   for (gint i = 0; i < RR_DOCK_COUNT; i++) {
      if (distances[i] < best_dist) {
         best_dist = distances[i];
         best = i;
      }
   }

   return best;
}

static void dock_hide_if_empty(GtkWidget *slot) {
   if (!GTK_IS_FIXED(slot)) {
      return;
   }
   RRChatDocks *d = g_object_get_data(G_OBJECT(slot), "rr-docks");
   guint edge = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(slot), "rr-dock-edge")) - 1;
   if (d && edge < RR_DOCK_COUNT) {
      dock_edge_refresh(d, edge);
   }
}

static void dock_reveal_panel(RRFloatPanel *p) {
   if (!p || p->dock_edge < 0 || !GTK_IS_WIDGET(p->frame)) {
      return;
   }
   GtkWidget *slot = gtk_widget_get_parent(p->frame);

   if (!GTK_IS_FIXED(slot)) {
      return;
   }
   RRChatDocks *d = g_object_get_data(G_OBJECT(slot), "rr-docks");

   if (!d) {
      return;
   }
   guint edge = p->dock_edge;
   d->collapsed[edge] = FALSE;
   d->user_collapsed[edge] = FALSE;
   char *key = dock_collapsed_key(d, edge, d->width_bucket ? d->width_bucket : 2);
   rrclient_database_setting_set(key, "false");
   g_free(key);
   gtk_widget_show(d->section_root[edge]);
   dock_edge_set_extent(d, edge, d->extent[edge]);
}

static void panel_dock_size_save(RRFloatPanel *p) {
   if (!p || p->dock_edge < 0) {
      return;
   }
   char *key = g_strdup_printf("ui.panel.dock.size.%s", p->id);
   char *value = g_strdup_printf("%d,%d", p->dock_width, p->dock_height);
   rrclient_database_setting_defer(key, value);
   g_free(key);
   g_free(value);
   panel_view_snapshot(p,panel_active_view);
}

static void panel_dock_coords_save(RRFloatPanel *p) {
   if (!p || !p->id || p->dock_edge < 0) {
      return;
   }
   char *key = g_strdup_printf("ui.panel.dock.position.%s", p->id);
   char *val = g_strdup_printf("%d,%d", p->dock_x, p->dock_y);
   rrclient_database_setting_defer(key, val);
   g_free(val);
   g_free(key);
   panel_view_snapshot(p,panel_active_view);
}

static gboolean panel_dock_contains(RRChatDocks *d, guint edge, gint x_root, gint y_root) {
   if (!d || edge >= RR_DOCK_COUNT || !gtk_widget_get_realized(d->root)) {
      return FALSE;
   }
   GtkWidget *top = gtk_widget_get_toplevel(d->root);
   GdkWindow *win = gtk_widget_get_window(top);

   if (!win) {
      return FALSE;
   }
   gint ox = 0, oy = 0, rx = 0, ry = 0;
   gdk_window_get_origin(win, &ox, &oy);

   if (!gtk_widget_translate_coordinates(d->region[edge], top, 0, 0, &rx, &ry)) {
      return FALSE;
   }
   gint x = x_root - ox - rx, y = y_root - oy - ry;

   return x >= 0 && y >= 0 && x < gtk_widget_get_allocated_width(d->region[edge]) && y < gtk_widget_get_allocated_height(d->region[edge]);
}

static char *panel_section_key(RRFloatPanel *p, RRChatDocks *d, gint edge) {
   return g_strdup_printf("ui.chat.workspace.%s.%s.panel-section.%s", d->scope ? d->scope : "global", dock_edge_name(edge), p->id);
}

static void panel_dock_attach(RRFloatPanel *p, RRChatDocks *d, gint edge) {
   if (!p || !d || edge < 0 || edge >= RR_DOCK_COUNT) {
      return;
   }
   GtkWidget *slot = d->slot[edge];
   char *key = panel_section_key(p, d, edge);
   char *saved = rrclient_database_setting_get(key);
   g_free(key);
   guint id = saved ? (guint)g_ascii_strtoull(saved, NULL, 10) : 0;
   g_free(saved);
   for (guint i = 0; i < d->sections[edge]->len; i++) {
      GtkWidget *candidate = g_ptr_array_index(d->sections[edge], i);
      if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(candidate), "rr-section-id")) == id + 1) {
         slot = candidate;
         break;
      }
   }
   panel_dock_attach_slot(p, d, edge, slot);
}

static void panel_dock_attach_slot(RRFloatPanel *p, RRChatDocks *d, gint edge, GtkWidget *slot) {
   if (!p || !p->frame || !d || edge < 0 || edge >= RR_DOCK_COUNT || p->modal || p->floating_only) {
      return;
   }
   if (gtk_widget_get_parent(p->frame) == slot) {
      return;
   }

   if (p->dock_edge < 0) {
      p->float_x = gtk_widget_get_margin_start(p->frame);
      p->float_y = gtk_widget_get_margin_top(p->frame);
   }
   GList *existing = gtk_container_get_children(GTK_CONTAINER(slot));
   gint count = g_list_length(existing);
   g_list_free(existing);
   GtkWidget *parent = gtk_widget_get_parent(p->frame);
   g_object_ref(p->frame);

   if (GTK_IS_CONTAINER(parent)) {
      gtk_container_remove(GTK_CONTAINER(parent), p->frame);
   }
   dock_hide_if_empty(parent);
   gtk_widget_set_margin_start(p->frame, 0);
   gtk_widget_set_margin_top(p->frame, 0);
   gtk_widget_set_halign(p->frame, GTK_ALIGN_START);
   gtk_widget_set_valign(p->frame, GTK_ALIGN_START);
   /* Keep the same floating chrome and size, not a dock-filling child. */
   /* A freshly docked control uses the exact natural size of its label and content. No old floating geometry and no artificial 230x100 padding. Only a
    * user-driven dock resize installs explicit dimensions. */
   gtk_widget_set_size_request(p->frame, p->content_sized ? -1 : (p->dock_width > 0 ? p->dock_width : -1),
                               p->content_sized || p->rolled ? -1 : (p->dock_height > 0 ? p->dock_height : -1));

   if (count && !p->dock_drop_positioned && !p->dock_x && !p->dock_y) {
      if (edge < 2) {
         p->dock_y = count * 116;
      } else {
         p->dock_x = count * 246;
      }
   }
   gtk_fixed_put(GTK_FIXED(slot), p->frame, p->dock_x, p->dock_y);
   g_object_set_data(G_OBJECT(p->frame), "rr-float-owner", p);
   g_object_unref(p->frame);
   p->dock_edge = edge;
   p->dock_drop_positioned = FALSE;
   /* Snap guides belong to the floating overlay coordinate system. */
   p->snapped_x = p->snapped_y = FALSE;

   /* Reparenting must not make natural-sized controls resizable. */
   if (!p->resizable && !p->content_sized) {
      p->resizable = TRUE;
      p->dock_forced_resizable = TRUE;
   }
   panel_resize_targets_visibility(p);

   if (!p->minimized && !p->explicitly_hidden && !p->temporarily_hidden && !p->room_hidden) {
      gtk_widget_show(p->frame);
   }
   dock_edge_refresh(d, edge);
   panel_dock_save(p);
   panel_stack_restore(p);
}

static void panel_dock_detach(RRFloatPanel *p, gint root_x, gint root_y) {
   if (!p || !p->frame || p->dock_edge < 0) {
      return;
   }
   panel_dock_coords_save(p);
   GtkWidget *parent = gtk_widget_get_parent(p->frame);

   if (!GTK_IS_CONTAINER(parent)) {
      return;
   }
   g_object_ref(p->frame);
   gtk_container_remove(GTK_CONTAINER(parent), p->frame);
   dock_hide_if_empty(parent);
   gtk_overlay_add_overlay(p->overlay, p->frame);
   gtk_widget_set_halign(p->frame, GTK_ALIGN_START);
   gtk_widget_set_valign(p->frame, GTK_ALIGN_START);
   gtk_widget_set_size_request(p->frame, p->content_sized ? -1 : (p->saved_width > 1 ? p->saved_width : -1),
                               p->content_sized || p->rolled ? -1 : (p->saved_height > 1 ? p->saved_height : -1));
   gint x = p->float_x, y = p->float_y;

   if (root_x >= 0 && root_y >= 0) {
      GdkWindow *win = gtk_widget_get_window(GTK_WIDGET(p->overlay));
      gint ox = 0, oy = 0;

      if (win) {
         gdk_window_get_origin(win, &ox, &oy);
      }
      x = MAX(0, root_x - ox - p->grab_x);
      y = MAX(0, root_y - oy - p->grab_y);
   }
   gtk_widget_set_margin_start(p->frame, x);
   gtk_widget_set_margin_top(p->frame, y);
   g_object_unref(p->frame);
   p->dock_edge = -1;
   /* On reparenting, clear guides from the previous coordinate system. */
   p->snapped_x = p->snapped_y = FALSE;

   if (p->dock_forced_resizable) {
      p->resizable = FALSE;
      p->dock_forced_resizable = FALSE;
      panel_resize_targets_visibility(p);
   }
   panel_dock_save(p);
   panel_keep_app_toolbar_above(p->overlay);

   if (!p->minimized && !p->explicitly_hidden && !p->room_hidden) {
      gtk_widget_show(p->frame);
   }
}

/* Hide only panels actually visible on entry. The transient bit is kept separately from persisted minimized/rolled/closed state. Never hide modal dialogs, and
 * prevent a parent show_all() from exposing a panel while its hiding reason is still active. */
static void panel_temporary_visibility(RRFloatPanel *p) {
   if (!p || !p->frame || p->modal) {
      return;
   }

   /* A view's explicit visibility checklist now owns tab selection.
    * The old tab mask must not override a checked tab. Manual and modal
    * hiding still apply independently of the visibility template. */
   guint effective_hide = panel_hide_reasons & ~RR_FLOATING_HIDE_TAB;
   /* Context help is a user-invoked overlay, not an ordinary workspace
    * widget. Pages that hide panels must still permit Alt+? to open it. */
   gboolean is_help = !g_strcmp0(p->id, "client-help");
   gboolean view_hidden = !is_help && !rr_floating_panel_visible_in_view(p->id);
   if ((effective_hide & RR_FLOATING_HIDE_MODAL) || view_hidden ||
       (!is_help && effective_hide && !p->temporary_override && !p->rooted_workspace)) {
      if (!p->minimized && gtk_widget_get_visible(p->frame)) {
         p->temporarily_hidden = TRUE;
      }
      gtk_widget_set_no_show_all(p->frame, TRUE);

      if (p->temporarily_hidden) {
         gtk_widget_hide(p->frame);
      }
   } else {
      gtk_widget_set_no_show_all(p->frame, p->minimized || p->explicitly_hidden);

      if (p->temporarily_hidden) {
         p->temporarily_hidden = FALSE;

         if (!p->minimized && !p->explicitly_hidden) {
            gtk_widget_show(p->frame);
         }
      }
   }
}

/* Per-view presentation snapshots never duplicate the underlying GTK panel.
 * No snapshot means the existing global layout is its initial template. */
static char *panel_view_layout_key(const RRFloatPanel *p,const char *view) {
   char *identity=g_strdup_printf("%s/%s",view?view:"main",p->id);
   char *hash=g_compute_checksum_for_string(G_CHECKSUM_SHA256,identity,-1);
   char *key=g_strdup_printf("%s@view.%s",p->id,hash);
   g_free(hash);g_free(identity);
   return key;
}
static void panel_view_snapshot(RRFloatPanel *p,const char *view) {
   if(!p || p->modal || !p->frame || p->restoring_state ||
      !p->ever_shown || !view)return;
   rrclient_window_state_t state={
      .x=p->dock_edge>=0?p->float_x:gtk_widget_get_margin_start(p->frame),
      .y=p->dock_edge>=0?p->float_y:gtk_widget_get_margin_top(p->frame),
      .width=p->saved_width,.height=p->saved_height,
      .zoom=p->zoom,.opacity=p->opacity,.rolled=p->rolled,
      .minimized=p->minimized,.pinned=p->pinned,
      .hidden=p->explicitly_hidden,
      .flag_mask=p->property_mask,.flag_values=p->property_values
   };
   char *key=panel_view_layout_key(p,view);
   (void)rrclient_database_window_save(key,&state);
   char *dock_key=g_strdup_printf("%s.dock",key);
   char *dock=g_strdup_printf("%d,%d,%d,%d,%d",p->dock_edge,
      p->dock_x,p->dock_y,p->dock_width,p->dock_height);
   rrclient_database_setting_set(dock_key,dock);
   g_free(dock);g_free(dock_key);g_free(key);
}
static void panel_view_set_face_visible(RRFloatPanel *p,const char *view) {
   if(!p || !p->frame)return;
   const guint mask=panel_hide_reasons & ~RR_FLOATING_HIDE_TAB;
   const gboolean allowed=panel_view_allowed(p,view) &&
      !p->room_hidden && !p->explicitly_hidden && !p->minimized &&
      (!mask || p->rooted_workspace);
   if(allowed)
      gtk_widget_show(p->frame);
   else
      gtk_widget_hide(p->frame);
}
static void panel_view_restore(RRFloatPanel *p,const char *view) {
   if(!p || p->modal || !p->frame || !view || p->rooted_workspace)return;
   char *key=panel_view_layout_key(p,view);
   rrclient_window_state_t state={0};
   const gboolean found=rrclient_database_window_load(key,&state);
   char *dock_key=g_strdup_printf("%s.dock",key);
   char *dock=rrclient_database_setting_get(dock_key);
   g_free(dock_key);g_free(key);
   if(!found) {
      /* A new tab inherits current geometry but must not create a new
       * presentation event. An unopened Volume panel stays unopened; a
       * manually hidden panel cannot reappear solely from tab switching. */
      gtk_widget_set_no_show_all(p->frame,
         p->explicitly_hidden || p->minimized || !p->ever_shown);
      if(!p->ever_shown)gtk_widget_hide(p->frame);
      else panel_view_set_face_visible(p,view);
      g_free(dock);
      return;
   }
   p->restoring_state=TRUE;
   const gint old_zoom=p->zoom;
   p->zoom=CLAMP(state.zoom,-100,100);
   p->opacity=CLAMP(state.opacity,30,100);
   gtk_widget_set_opacity(p->frame,p->opacity/100.);
   if(p->script_zoom_scale)
      gtk_range_set_value(GTK_RANGE(p->script_zoom_scale),p->zoom);
   if(p->script_opacity_scale)
      gtk_range_set_value(GTK_RANGE(p->script_opacity_scale),p->opacity);
   if(p->panel_scale_wrapper && p->zoom!=old_zoom)
      rr_scale_container_set_zoom(p->panel_scale_wrapper,
         MAX(.10,1.+p->zoom/100.));
   p->rolled=state.rolled;
   if(state.minimized && !p->restore_tab && p->minimizable) {
      const char *title=p->title?gtk_label_get_text(GTK_LABEL(p->title)):NULL;
      p->restore_tab=gtk_tabs_panel_restore_add(p->tabs,
          title&&*title?title:p->id,G_CALLBACK(panel_restore),p);
   } else if(!state.minimized && p->restore_tab) {
      gtk_tabs_panel_restore_remove(p->restore_tab);
      p->restore_tab=NULL;
   }
   p->minimized=state.minimized && p->restore_tab!=NULL;
   p->explicitly_hidden=state.hidden;
   gtk_widget_set_no_show_all(p->frame,p->explicitly_hidden || p->minimized);
   p->pinned=state.pinned;
   if(p->menu_on_top) {
      /* Match the toggled signal and user data without casting a C
       * function pointer to gpointer (invalid under -Wpedantic). */
      const guint toggled=g_signal_lookup("toggled",GTK_TYPE_TOGGLE_BUTTON);
      const GSignalMatchType match=G_SIGNAL_MATCH_ID|G_SIGNAL_MATCH_DATA;
      g_signal_handlers_block_matched(p->menu_on_top,match,toggled,
                                      0,NULL,NULL,p);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_on_top),p->pinned);
      g_signal_handlers_unblock_matched(p->menu_on_top,match,toggled,
                                        0,NULL,NULL,p);
   }
   p->saved_width=CLAMP(state.width,0,8192);
   p->saved_height=CLAMP(state.height,0,8192);
   p->property_mask=state.flag_mask&RR_WINDOW_FLAG_ALL;
   p->property_values=state.flag_values&RR_WINDOW_FLAG_ALL;
   panel_property_overrides(p);
   gint edge=-1,dx=0,dy=0,dw=-1,dh=-1;
   if(dock && sscanf(dock,"%d,%d,%d,%d,%d",&edge,&dx,&dy,&dw,&dh)==5 &&
      edge>=-1 && edge<RR_DOCK_COUNT && !p->floating_only) {
      p->dock_x=MAX(0,dx);p->dock_y=MAX(0,dy);
      p->dock_width=dw;p->dock_height=dh;
      if(edge>=0 && active_chat_docks) {
         panel_dock_attach(p,active_chat_docks,edge);
         GtkWidget *parent=gtk_widget_get_parent(p->frame);
         if(GTK_IS_FIXED(parent))
            gtk_fixed_move(GTK_FIXED(parent),p->frame,p->dock_x,p->dock_y);
      } else if(edge<0 && p->dock_edge>=0)
         panel_dock_detach(p,-1,-1);
   }
   g_free(dock);
   p->float_x=MAX(0,state.x);p->float_y=MAX(0,state.y);
   if(p->dock_edge<0) {
      gtk_widget_set_margin_start(p->frame,p->float_x);
      gtk_widget_set_margin_top(p->frame,p->float_y);
      if(!p->content_sized)
         gtk_widget_set_size_request(p->frame,
             p->saved_width>1?p->saved_width:-1,
             p->rolled?-1:(p->saved_height>1?p->saved_height:-1));
   }
   panel_chrome(p);
   gtk_widget_queue_resize(p->frame);
   p->last_saved_valid=FALSE;
   p->restoring_state=FALSE;
   panel_view_set_face_visible(p,view);
}
void rr_floating_panels_view_changed(GtkWidget *page) {
   char *name = panel_view_name(page);
   if (!g_strcmp0(name, panel_active_view)) {
      g_free(name);
      return;
   }
   for(GList *it=floating_panels;it;it=it->next)
      panel_view_snapshot(it->data,panel_active_view);
   g_free(panel_active_view);
   panel_active_view = name;
   panel_view_remember(name);
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *panel = it->data;
      if (!panel || panel->modal) {
         continue;
      }
      /* Explicit presentation on another view should not leak through
       * its tab-wide visibility mask after switching views. */
      panel->temporary_override = FALSE;
      panel_view_restore(panel,panel_active_view);
      panel_temporary_visibility(panel);
      panel_room_visibility(panel);
   }
}
void rr_floating_panels_set_hidden(guint reason, gboolean hidden) {
   const guint supported = RR_FLOATING_HIDE_MANUAL | RR_FLOATING_HIDE_TAB | RR_FLOATING_HIDE_MODAL;
   reason &= supported;

   if (!reason) {
      return;
   }
   guint next = hidden ? panel_hide_reasons | reason : panel_hide_reasons & ~reason;

   if (next == panel_hide_reasons) {
      return;
   }
   panel_hide_reasons = next;

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;
      panel_temporary_visibility(p);

      if (p->chat_room && p->room_hidden && p->frame) {
         gtk_widget_hide(p->frame);
      }
   }

   if (active_chat_docks) {
      RRChatDocks *d = active_chat_docks;
      gboolean show = !(panel_hide_reasons & RR_FLOATING_HIDE_TAB);
      for (guint i = 0; i < RR_DOCK_COUNT; i++) {
         gtk_widget_set_no_show_all(d->region[i], !show);
         gtk_widget_set_no_show_all(d->divider[i], !show);
         gtk_widget_set_no_show_all(d->junction[i], !show);
         gtk_widget_set_visible(d->region[i], show);
         gtk_widget_set_visible(d->divider[i], show);
         gtk_widget_set_visible(d->junction[i], show);
      }
      dock_workspace_refresh(d);
      gtk_widget_queue_resize(d->root);
   }
}

gboolean rr_floating_panels_hidden(guint reason) {
   return (panel_hide_reasons & reason) != 0;
}

static GHashTable *panel_positions(GtkOverlay *overlay) {
   GHashTable *positions = g_object_get_data(G_OBJECT(overlay), "rr-panel-positions");

   if (!positions) {
      positions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
      g_object_set_data_full(G_OBJECT(overlay), "rr-panel-positions", positions, (GDestroyNotify)g_hash_table_destroy);
   }

   return positions;
}

static void panel_position_save(RRFloatPanel *p, int x, int y) {
   panel_position_t *position = g_new(panel_position_t, 1);
   position->x = x;
   position->y = y;
   g_hash_table_replace(panel_positions(p->overlay), g_strdup(p->id), position);
}

static void panel_state_save(RRFloatPanel *p);
static void panel_maximize_apply(RRFloatPanel *p);
static void panel_hard_bounds(RRFloatPanel *p, int width, int height, int *min_x, int *min_y, int *max_x, int *max_y);
/* Width classes are intentionally coarse; small resize changes should not switch arrangements. Layout data lives in the existing window_states table under a
 * per-class ID, so no schema migration is needed. */
static guint panel_width_class(gint width, guint previous) {
   if (previous == 1 && width < 800) {
      return 1;
   }

   if (previous == 2 && width >= 720 && width < 1450) {
      return 2;
   }

   if (previous == 3 && width >= 1370) {
      return 3;
   }

   return width < 760 ? 1 : width < 1410 ? 2 : 3;
}

static char *panel_layout_id(const RRFloatPanel *p, guint bucket) {
   static const char *names[] = {"", "compact", "half", "wide"};

   return g_strdup_printf("%s@%s", p->id, names[CLAMP(bucket, 1u, 3u)]);
}

static void panel_layout_apply(RRFloatPanel *p, guint bucket) {
   rrclient_window_state_t saved = {0};
   char *key = panel_layout_id(p, bucket);
   gboolean found = rrclient_database_window_load(key, &saved);
   g_free(key);

   if (found) {
      int max_w = MAX(200, gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay)) - 24);
      int max_h = MAX(160, gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay)) - 24);
      if (p->max_restored_percent) {
         max_w = MIN(max_w, MAX(200, gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay)) * (int)p->max_restored_percent / 100));
         max_h = MIN(max_h, MAX(160, gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay)) * (int)p->max_restored_percent / 100));
      }
      /* Only geometry is size-specific. The panel's visibility, user zoom, opacity, and pin status are shared across viewport sizes. */
      p->saved_width = p->content_sized ? 0 : CLAMP(saved.width, 0, max_w);
      p->saved_height = p->content_sized ? 0 : CLAMP(saved.height, 0, max_h);
      int x0, y0, x1, y1;
      panel_hard_bounds(p, MAX(1, p->saved_width), MAX(1, p->saved_height), &x0, &y0, &x1, &y1);
      int x = CLAMP(saved.x, x0, x1), y = CLAMP(saved.y, y0, y1);
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);
      panel_position_save(p, x, y);
   } else if (p->ever_shown) {
      /* A wide saved frame cannot stay 1200px wide in a half-width window. */
      p->saved_width = MIN(p->saved_width, MAX(200, gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay)) - 24));
      p->saved_height = MIN(p->saved_height, MAX(160, gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay)) - 24));
      /* First visit to a size class: keep current arrangement where it fits and constrain off-screen panels instead of losing them. */
      int w = MAX(1, gtk_widget_get_allocated_width(p->frame));
      int h = MAX(1, gtk_widget_get_allocated_height(p->frame));
      int x0, y0, x1, y1;
      panel_hard_bounds(p, w, h, &x0, &y0, &x1, &y1);
      int x = CLAMP(gtk_widget_get_margin_start(p->frame), x0, x1);
      int y = CLAMP(gtk_widget_get_margin_top(p->frame), y0, y1);
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);
      panel_position_save(p, x, y);
   }

   if (p->ever_shown && !p->rolled && p->resizable && !p->content_sized) {
      gtk_widget_set_size_request(p->frame, p->saved_width > 1 ? p->saved_width : -1, p->saved_height > 1 ? p->saved_height : -1);
   }
   p->last_saved_valid = FALSE;
}

static void panel_layout_sync(RRFloatPanel *p) {
   if (!p || p->dock_edge >= 0 || p->modal || !p->frame || p->dragging || p->resizing) {
      return;
   }
   if (p->ever_shown && (!gtk_widget_get_mapped(p->frame) || p->temporarily_hidden || p->room_hidden))
      return;
   GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(p->overlay));
   gint width = gtk_widget_get_allocated_width(GTK_IS_WINDOW(top) ? top : GTK_WIDGET(p->overlay));

   if (width < 320) {
      return;
   }
   guint next = panel_width_class(width, p->layout_bucket);

   if (next == p->layout_bucket) {
      return;
   }

   if (p->layout_bucket && p->ever_shown) {
      panel_state_save(p);
   }
   p->layout_bucket = next;
   /* On startup the base window_state is the most recently saved geometry.
    * Historical @compact/@half/@wide entries can be stale (or recorded on
    * another DPI). Do not let them override that base record during the
    * first allocation. Per-width profiles still apply to later live
    * viewport class changes. */
   if (!p->ever_shown && p->loaded_state) {
      return;
   }
   p->restoring_state = TRUE;
   panel_layout_apply(p, next);
   p->restoring_state = FALSE;
}

/* Persist expanded dimensions, never the collapsed title-bar height. */
static void panel_state_save(RRFloatPanel *p) {
   if (!p || !p->frame || p->maximized || p->dock_edge >= 0 || p->restoring_state || !p->ever_shown || p->modal || p->temporarily_hidden ||
       !p->initial_positioned || p->room_hidden) {
      return;
   }
   gint w = gtk_widget_get_allocated_width(p->frame);
   gint h = gtk_widget_get_allocated_height(p->frame);
   gint requested_w = -1, requested_h = -1;
   gtk_widget_get_size_request(p->frame, &requested_w, &requested_h);

   if (!p->rolled && !p->minimized) {
      if (requested_w > 1) {
         p->saved_width = requested_w;
      } else if (w > 1) {
         p->saved_width = w;
      }

      if (requested_h > 1) {
         p->saved_height = requested_h;
      } else if (h > 1) {
         p->saved_height = h;
      }
   }
   if (p->content_sized) {
      p->saved_width = p->saved_height = 0;
   }
   rrclient_window_state_t state = {.x = gtk_widget_get_margin_start(p->frame),
                                    .y = gtk_widget_get_margin_top(p->frame),
                                    .width = p->saved_width,
                                    .height = p->saved_height,
                                    .zoom = p->zoom,
                                    .opacity = p->opacity,
                                    .rolled = p->rolled,
                                    .minimized = p->minimized,
                                    .pinned = p->pinned,
                                    .hidden = p->explicitly_hidden,
                                    .flag_mask = p->property_mask,
                                    .flag_values = p->property_values};

   panel_view_snapshot(p,panel_active_view);

   if (p->last_saved_valid && p->last_saved.x == state.x && p->last_saved.y == state.y && p->last_saved.width == state.width &&
       p->last_saved.height == state.height && p->last_saved.zoom == state.zoom && p->last_saved.opacity == state.opacity &&
       p->last_saved.rolled == state.rolled && p->last_saved.minimized == state.minimized && p->last_saved.pinned == state.pinned &&
       p->last_saved.hidden == state.hidden && p->last_saved.flag_mask == state.flag_mask && p->last_saved.flag_values == state.flag_values) {
      return;
   }

   gboolean ok = rrclient_database_window_save(p->id, &state);

   if (p->layout_bucket) {
      char *key = panel_layout_id(p, p->layout_bucket);
      ok = rrclient_database_window_save(key, &state) && ok;
      g_free(key);
   }

   if (ok) {
      p->last_saved = state;
      p->last_saved_valid = TRUE;
   }
}

void rr_floating_panel_set_reserved_widgets(GtkOverlay *overlay, GtkWidget *upper, GtkWidget *upper_extra, GtkWidget *lower, gint right_inset) {
   if (!GTK_IS_OVERLAY(overlay)) {
      return;
   }
   g_object_set_data(G_OBJECT(overlay), "rr-panel-upper-reserve", upper);
   g_object_set_data(G_OBJECT(overlay), "rr-panel-upper-extra-reserve", upper_extra);
   g_object_set_data(G_OBJECT(overlay), "rr-panel-lower-reserve", lower);
   g_object_set_data(G_OBJECT(overlay), "rr-panel-right-inset", GINT_TO_POINTER(MAX(0, right_inset)));
}

static gboolean panel_widget_vertical_bounds(GtkOverlay *overlay, GtkWidget *widget, int *top, int *bottom) {
   if (!GTK_IS_WIDGET(widget) || !gtk_widget_get_visible(widget)) {
      return FALSE;
   }
   int y = 0;

   if (!gtk_widget_translate_coordinates(widget, GTK_WIDGET(overlay), 0, 0, NULL, &y)) {
      return FALSE;
   }
   int height = gtk_widget_get_allocated_height(widget);

   if (height <= 0) {
      return FALSE;
   }
   *top = y;
   *bottom = y + height;

   return TRUE;
}

static void panel_bounds(RRFloatPanel *p, int panel_width, int panel_height, int *min_x, int *min_y, int *max_x, int *max_y) {
   int overlay_width = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
   int overlay_height = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));
   int upper = 0, lower = 0, widget_top, widget_bottom;
   GtkOverlay *overlay = p->overlay;
   GtkWidget *reserved[] = {g_object_get_data(G_OBJECT(overlay), "rr-panel-upper-reserve"),
                            g_object_get_data(G_OBJECT(overlay), "rr-panel-upper-extra-reserve")};

   for (size_t i = 0; i < G_N_ELEMENTS(reserved); i++) {
      if (panel_widget_vertical_bounds(overlay, reserved[i], &widget_top, &widget_bottom)) {
         upper = MAX(upper, widget_bottom);
      }
   }

   GtkWidget *bottom_widget = g_object_get_data(G_OBJECT(overlay), "rr-panel-lower-reserve");

   if (panel_widget_vertical_bounds(overlay, bottom_widget, &widget_top, &widget_bottom)) {
      lower = overlay_height - widget_top;
   }

   int right_inset = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(overlay), "rr-panel-right-inset"));
   *min_x = PANEL_GAP;
   *min_y = upper + PANEL_GAP;
   *max_x = MAX(*min_x, overlay_width - right_inset - panel_width - PANEL_GAP);
   *max_y = MAX(*min_y, overlay_height - lower - panel_height - PANEL_GAP);
}

/* Unlike the soft (PANEL_GAP) placement guides, these are the real limits. Reserve the toolbar/tab strips but allow panels to touch them. */
static void panel_hard_bounds(RRFloatPanel *p, int width, int height, int *min_x, int *min_y, int *max_x, int *max_y) {
   int soft_min_x, soft_min_y, soft_max_x, soft_max_y;
   panel_bounds(p, width, height, &soft_min_x, &soft_min_y, &soft_max_x, &soft_max_y);
   int overlay_w = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
   int overlay_h = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));
   int right_inset = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->overlay), "rr-panel-right-inset"));
   /* Treat the window's right and bottom boundaries as hard limits. When compact layouts leave too little room for normal panel insets, sacrifice the inset
    * before ever placing the frame offscreen. */
   *max_x = MAX(0, overlay_w - right_inset - width);
   *max_y = MAX(0, MIN(overlay_h - height, soft_max_y + PANEL_GAP));
   *min_x = MIN(MAX(0, soft_min_x - PANEL_GAP), *max_x);
   *min_y = MIN(MAX(0, soft_min_y - PANEL_GAP), *max_y);
}

static void panel_add_candidate(GArray *positions, int position, int minimum, int limit) {
   if (position < minimum || position > limit) {
      return;
   }

   for (guint i = 0; i < positions->len; i++) {
      if (g_array_index(positions, int, i) == position) {
         return;
      }
   }

   g_array_append_val(positions, position);
}

static gboolean panel_position_clear(RRFloatPanel *p, int x, int y, int width, int height) {
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;

      if (q == p || q->overlay != p->overlay || q->minimized || q->modal || q->explicitly_hidden || !q->initial_positioned) {
         continue;
      }
      GtkRequisition natural;
      gtk_widget_get_preferred_size(q->frame, NULL, &natural);
      int qw = MAX(gtk_widget_get_allocated_width(q->frame), natural.width);
      int qh = MAX(gtk_widget_get_allocated_height(q->frame), natural.height);
      int qx = gtk_widget_get_margin_start(q->frame);
      int qy = gtk_widget_get_margin_top(q->frame);

      if (x < qx + qw + PANEL_GAP && x + width + PANEL_GAP > qx && y < qy + qh + PANEL_GAP && y + height + PANEL_GAP > qy) {
         return FALSE;
      }
   }

   return TRUE;
}

static gboolean panel_place_initial(RRFloatPanel *p) {
   int overlay_width = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
   int overlay_height = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));

   /* A 1x1/provisional overlay allocation is not a real viewport. Placing here clamps restored x/y to the origin and persists the incorrect coordinates, losing
    * the user's prior placement. */
   if (overlay_width < 320 || overlay_height < 240) {
      return FALSE;
   }

   GtkRequisition natural;
   gtk_widget_get_preferred_size(p->frame, NULL, &natural);
   int panel_width = gtk_widget_get_allocated_width(p->frame);
   int panel_height = gtk_widget_get_allocated_height(p->frame);

   if (panel_width <= 1) {
      panel_width = natural.width;
   }

   if (panel_height <= 1) {
      panel_height = natural.height;
   }
   int min_x, min_y, max_x, max_y;
   panel_bounds(p, panel_width, panel_height, &min_x, &min_y, &max_x, &max_y);

   if (p->initial_centered) {
      int x = CLAMP((overlay_width - panel_width) / 2, min_x, max_x);
      int y = CLAMP((overlay_height - panel_height) / 2, min_y, max_y);
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);

      return TRUE;
   }

   if (p->initial_bottom_right && !p->loaded_state) {
      p->initial_x = MAX(0, overlay_width - panel_width - p->initial_x);
      p->initial_y = MAX(0, overlay_height - panel_height - p->initial_y);
      p->initial_bottom_right = FALSE;
   }
   /* New compact controls receive a preferred non-overlapping location, but their persisted window state always has precedence. */
   if (p->initial_position_requested && !p->loaded_state) {
      int x = CLAMP(p->initial_x, min_x, max_x);
      int y = CLAMP(p->initial_y, min_y, max_y);

      if (panel_position_clear(p, x, y, panel_width, panel_height)) {
         gtk_widget_set_margin_start(p->frame, x);
         gtk_widget_set_margin_top(p->frame, y);
         panel_position_save(p, x, y);

         return TRUE;
      }
   }
   panel_position_t *saved = g_hash_table_lookup(panel_positions(p->overlay), p->id);

   if (saved && p->loaded_state) {
      /* A user-positioned panel is restored at its exact saved margins. Do not clamp using provisional GTK requisitions: compact controls can report a larger
       * size during startup, shifting them left/up and immediately persisting that accidental relocation. */
      gtk_widget_set_margin_start(p->frame, saved->x);
      gtk_widget_set_margin_top(p->frame, saved->y);

      return TRUE;
   }

   if (saved) {
      int hard_min_x, hard_min_y, hard_max_x, hard_max_y;
      panel_hard_bounds(p, panel_width, panel_height, &hard_min_x, &hard_min_y, &hard_max_x, &hard_max_y);
      int x = CLAMP(saved->x, hard_min_x, hard_max_x);
      int y = CLAMP(saved->y, hard_min_y, hard_max_y);

      if (panel_position_clear(p, x, y, panel_width, panel_height)) {
         gtk_widget_set_margin_start(p->frame, x);
         gtk_widget_set_margin_top(p->frame, y);
         panel_position_save(p, x, y);

         return TRUE;
      }
   }

   GArray *xs = g_array_new(FALSE, FALSE, sizeof(int));
   GArray *ys = g_array_new(FALSE, FALSE, sizeof(int));
   panel_add_candidate(xs, min_x, min_x, max_x);
   panel_add_candidate(xs, max_x, min_x, max_x);
   panel_add_candidate(ys, min_y, min_y, max_y);
   panel_add_candidate(ys, max_y, min_y, max_y);

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;

      if (q == p || q->overlay != p->overlay || q->minimized || q->modal || q->explicitly_hidden || !q->initial_positioned) {
         continue;
      }
      GtkRequisition q_natural;
      gtk_widget_get_preferred_size(q->frame, NULL, &q_natural);
      int qw = MAX(gtk_widget_get_allocated_width(q->frame), q_natural.width);
      int qh = MAX(gtk_widget_get_allocated_height(q->frame), q_natural.height);
      int qx = gtk_widget_get_margin_start(q->frame);
      int qy = gtk_widget_get_margin_top(q->frame);
      panel_add_candidate(xs, qx + qw + PANEL_GAP, min_x, max_x);
      panel_add_candidate(xs, qx - panel_width - PANEL_GAP, min_x, max_x);
      panel_add_candidate(ys, qy + qh + PANEL_GAP, min_y, max_y);
      panel_add_candidate(ys, qy - panel_height - PANEL_GAP, min_y, max_y);
   }

   /* Choose a free placement nearest the desired initial coordinates. */
   gboolean placed = FALSE;
   int best_x = min_x, best_y = min_y;
   gint64 best_score = G_MAXINT64;
   int preferred_x = p->initial_position_requested ? CLAMP(p->initial_x, min_x, max_x) : min_x;
   int preferred_y = p->initial_position_requested ? CLAMP(p->initial_y, min_y, max_y) : min_y;

   for (guint yi = 0; yi < ys->len; yi++) {
      int y = g_array_index(ys, int, yi);

      for (guint xi = 0; xi < xs->len; xi++) {
         int x = g_array_index(xs, int, xi);

         if (!panel_position_clear(p, x, y, panel_width, panel_height)) {
            continue;
         }
         gint64 dx = (gint64)x - preferred_x;
         gint64 dy = (gint64)y - preferred_y;
         gint64 score = dx * dx + dy * dy;

         if (!placed || score < best_score) {
            best_score = score;
            best_x = x;
            best_y = y;
            placed = TRUE;
         }
      }
   }

   if (placed) {
      gtk_widget_set_margin_start(p->frame, best_x);
      gtk_widget_set_margin_top(p->frame, best_y);
      panel_position_save(p, best_x, best_y);
   }

   g_array_free(xs, TRUE);
   g_array_free(ys, TRUE);

   /* If no non-overlapping location fits, use a deterministic fallback rather than leaving every widget at the frame's default (12,12). */
   if (!placed) {
      guint offset = g_list_index(floating_panels, p);
      int x = CLAMP(preferred_x + (int)(offset % 5) * 24, min_x, max_x);
      int y = CLAMP(preferred_y + (int)(offset % 7) * 24, min_y, max_y);
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);
      panel_position_save(p, x, y);
   }

   return TRUE;
}

/* The preferred size used during show() can differ from the first real GTK allocation (notably for the Server Picker tree). Center once more with the actual
 * allocation, before allowing the user to drag the panel freely. */
/* New compact panels may be initialized while the Routing tab is hidden. Finish initial placement on the overlay's first usable allocation. */
/* Never permit floating panel geometry to escape the visible workspace.
 * This is applied after GTK knows its real allocation, not just when reading
 * persisted dimensions: CSS, per-panel zoom and monitor changes can all
 * expand a widget after it was restored. Docked panels are handled by their
 * own scrollable GtkFixed and full-screen is a separate explicit mode. */
static void panel_enforce_viewport(RRFloatPanel *p) {
   if (!p || p->dock_edge >= 0 || p->modal || p->dragging || p->resizing || !p->frame || !GTK_IS_OVERLAY(p->overlay)) {
      return;
   }
   if (!gtk_widget_get_mapped(p->frame) || p->temporarily_hidden || p->room_hidden)
      return;
   int ow = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
   int oh = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));
   if (ow < 160 || oh < 120) {
      return; /* ignore provisional GTK allocations */
   }
   int right = MAX(0, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->overlay), "rr-panel-right-inset")));
   int max_w = MAX(1, ow - right - 12), max_h = MAX(1, oh - 12);
   /* The cap must apply to the actual GTK allocation, not only to the
    * saved size_request. At startup an expanding child or layout reflow
    * can enlarge the frame beyond that request. Keep the restore cap until
    * the operator explicitly drags a resize handle. */
   if (p->max_restored_percent && p->loaded_state && !p->content_sized) {
      max_w = MIN(max_w, MAX(160, ow * (int)p->max_restored_percent / 100));
      max_h = MIN(max_h, MAX(120, oh * (int)p->max_restored_percent / 100));
   }
   double panel_scale = MAX(.10, 1.0 + p->zoom / 100.0);
   int request_w = -1, request_h = -1;
   gtk_widget_get_size_request(p->frame, &request_w, &request_h);
   int allocated_w = gtk_widget_get_allocated_width(p->frame);
   int allocated_h = gtk_widget_get_allocated_height(p->frame);
   /* Explicit user geometry is authoritative. A stale allocation from
    * another tab or a HiDPI reflow is not a new resize request. */
   int width = request_w > 1 ? request_w : allocated_w;
   int height = request_h > 1 ? request_h : allocated_h;
   if (p->rolled) {
      /* An unrolled allocation is stale here. The hidden scroller must not
       * contribute size to viewport enforcement or saved geometry. */
      gint header_min = 0, header_nat = 0;
      gtk_widget_get_preferred_height(p->header_scale_wrapper, &header_min, &header_nat);
      height = MAX(1, (gint)ceil(header_nat * panel_scale) + 8);
   } else if (p->content_sized && p->content_scroller) {
      /* Measure real child requisition rather than an old saved rectangle.
       * Keep natural sizing until the controls exceed the viewport. */
      gint child_min_w = 0, child_nat_w = 0, child_min_h = 0, child_nat_h = 0;
      gtk_widget_get_preferred_width(p->scale_wrapper, &child_min_w, &child_nat_w);
      /* Wrapped content needs measuring at its actual available width. */
      gint fit_w = MAX(1, MIN(child_nat_w, (gint)floor((max_w - 24) / panel_scale)));
      gtk_widget_get_preferred_height_for_width(p->scale_wrapper, fit_w, &child_min_h, &child_nat_h);
      gint header_min = 0, header_nat = 0, header_min_w = 0, header_nat_w = 0;
      gtk_widget_get_preferred_height(p->header_scale_wrapper, &header_min, &header_nat);
      gtk_widget_get_preferred_width(p->header_scale_wrapper, &header_min_w, &header_nat_w);
      /* Use child/header natural requisitions, not current allocation:
       * the current allocation may already be a viewport cap. */
      /* The compact VFO has a small painted face and no resize grips.
       * Do not add the generic 24-pixel safety allowance to both axes. */
      const gboolean compact_vfo=!strcmp(p->id,"rig-vfo");
      const gint face_allowance=compact_vfo ? 8 : 24;
      int needed_w = MAX(24, (gint)ceil(MAX(child_nat_w, header_nat_w) * panel_scale) + face_allowance);
      int needed_h = MAX(24, (gint)ceil((child_nat_h + header_nat) * panel_scale) + face_allowance);
      gboolean overflow_w = needed_w > max_w;
      gboolean overflow_h = needed_h > max_h;
      GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(p->content_scroller);
      gboolean can_scroll = !p->never_scroll;
      gtk_scrolled_window_set_propagate_natural_width(scroll, !overflow_w);
      gtk_scrolled_window_set_propagate_natural_height(scroll, !overflow_h);
      gtk_scrolled_window_set_policy(scroll, can_scroll && overflow_w ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER,
                                     can_scroll && overflow_h ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER);
      if (overflow_w || overflow_h) {
         gint target_w = MIN(needed_w, max_w), target_h = MIN(needed_h, max_h);
         if (request_w != target_w || request_h != target_h) {
            gtk_widget_set_size_request(p->frame, target_w, target_h);
         }
         width = target_w;
         height = target_h;
      } else {
         /* A monitor resize can restore full shrinkwrap; do not let the
          * previous capped allocation immediately reinstate a stale size. */
         if (request_w > 1 || request_h > 1) {
            gtk_widget_set_size_request(p->frame, -1, -1);
         }
         width = needed_w;
         height = needed_h;
      }
      /* No-scroll windows are still kept on-screen, even if that means
       * contents cannot all fit; the operator explicitly disabled scrolling. */
   }
   if (width > max_w || height > max_h) {
      /* Compact/content-sized controls usually use natural dimensions,
       * but even they must scroll rather than escape a smaller monitor. */
      /* For natural-sized panels, per-axis scrollbar policy was determined
       * above. Never override the explicit no-scroll flag here. */
      /* A size request is a minimum, not a maximum in GTK3; the
       * scrolled content also prevents its natural size from forcing
       * the panel larger than the visible workspace. */
      int w = MIN(width, max_w), h = MIN(height, max_h);
      gtk_widget_set_size_request(p->frame, w, h);
      if (!p->rolled && !p->content_sized) {
         p->saved_width = w;
         p->saved_height = h;
      }
   }
   int x = gtk_widget_get_margin_start(p->frame);
   int y = gtk_widget_get_margin_top(p->frame);
   int w = MIN(MAX(1, width), max_w);
   int h = MIN(MAX(1, height), max_h);
   int nx = CLAMP(x, 0, MAX(0, ow - right - w));
   int ny = CLAMP(y, 0, MAX(0, oh - h));
   if (x != nx) {
      gtk_widget_set_margin_start(p->frame, nx);
   }
   if (y != ny) {
      gtk_widget_set_margin_top(p->frame, ny);
   }
   if (x != nx || y != ny) {
      panel_position_save(p, nx, ny);
   }
}

static void panel_overlay_allocation(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
   static gint64 since_us;
   static guint calls;
   if (rr_gtk_profile_enabled()) {
      gint64 now = g_get_monotonic_time();
      if (!since_us) {
         since_us = now;
      }
      calls++;
      if (now - since_us > 5000000) {
         char summary[80];
         g_snprintf(summary, sizeof(summary), "size_allocate_calls=%u per_5s", calls);
         rr_gtk_profile_metric("floating-panels", summary);
         calls = 0;
         since_us = now;
      }
   }
   (void)widget;
   RRFloatPanel *p = data;

   if (!p->frame || (p->ever_shown && (!gtk_widget_get_mapped(p->frame) || p->temporarily_hidden || p->room_hidden)))
      return;
   if (p->maximized) {
      panel_maximize_apply(p);
      return;
   }
   if (allocation->width >= 320 && allocation->height >= 240) {
      panel_layout_sync(p);
      if (p->ever_shown) {
         panel_enforce_viewport(p);
      }
   }

   if (p->dock_edge >= 0 || !p->ever_shown || p->initial_positioned || allocation->width < 320 || allocation->height < 240) {
      return;
   }
   p->initial_positioned = panel_place_initial(p);

   if (p->initial_positioned && !p->initial_center_pending) {
      panel_state_save(p);
   }
}

static void panel_initial_allocation(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;

   if (p->dock_edge >= 0 || p->maximized) {
      return;
   }
   panel_enforce_viewport(p);

   /* A resized, zoomed or reflowed VFO must not retain a position that leaves its right edge behind the notebook/overlay boundary. */
   if (p->min_width_widget && !p->dragging && !p->resizing && gtk_widget_get_visible(p->frame) && allocation->width > 1) {
      int overlay_w = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
      int inset = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->overlay), "rr-panel-right-inset"));

      if (overlay_w > 1) {
         int x = gtk_widget_get_margin_start(p->frame);
         int max_x = MAX(0, overlay_w - inset - allocation->width);

         if (x > max_x) {
            gtk_widget_set_margin_start(p->frame, max_x);
            panel_position_save(p, max_x, gtk_widget_get_margin_top(p->frame));
         }
      }
   }

   if (!p->initial_center_pending || !p->initial_positioned || p->dragging || !gtk_widget_get_visible(p->frame) || allocation->width <= 1 ||
       allocation->height <= 1) {
      return;
   }
   int width = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
   int height = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));

   if (width <= 1 || height <= 1) {
      return;
   }
   p->initial_center_pending = FALSE;
   int min_x, min_y, max_x, max_y;
   panel_bounds(p, allocation->width, allocation->height, &min_x, &min_y, &max_x, &max_y);
   int x = CLAMP((width - allocation->width) / 2, min_x, max_x);
   int y = CLAMP((height - allocation->height) / 2, min_y, max_y);
   gtk_widget_set_margin_start(p->frame, x);
   gtk_widget_set_margin_top(p->frame, y);
   panel_position_save(p, x, y);
   /* Save the *actual* centered coordinates, not the provisional position calculated before the panel's tree and controls were allocated. */
   panel_state_save(p);
}

static int panel_snap_axis(RRFloatPanel *p, int raw, int other_raw, gboolean horizontal, int minimum, int limit) {
   gboolean *engaged = horizontal ? &p->snapped_x : &p->snapped_y;
   int *anchor = horizontal ? &p->snap_x : &p->snap_y;

   if (*engaged) {
      if (*anchor >= minimum && *anchor <= limit && abs(raw - *anchor) <= SNAP_RELEASE) {
         return *anchor;
      }
      *engaged = FALSE;
   }
   int width = gtk_widget_get_allocated_width(p->frame);
   int height = gtk_widget_get_allocated_height(p->frame);
   int own_size = horizontal ? width : height;
   int own_perp = horizontal ? height : width;
   int closest = SNAP_DISTANCE + 1, candidate = raw;

   /* The ordinary 12px inset is a snap guide, not a hard wall. */
   if (abs(raw - minimum) <= SNAP_DISTANCE) {
      closest = abs(raw - minimum);
      candidate = minimum;
   }

   if (abs(raw - limit) < closest) {
      closest = abs(raw - limit);
      candidate = limit;
   }

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;

      /* Docked panels use GtkFixed coordinates relative to their own dock,
       * not overlay coordinates. Never snap a floating panel to them. */
      if (q == p || q->overlay != p->overlay || q->dock_edge >= 0 || gtk_widget_get_parent(q->frame) != GTK_WIDGET(p->overlay) || q->minimized || q->modal ||
          !gtk_widget_get_visible(q->frame)) {
         continue;
      }
      int x = gtk_widget_get_margin_start(q->frame);
      int y = gtk_widget_get_margin_top(q->frame);
      int qw = gtk_widget_get_allocated_width(q->frame);
      int qh = gtk_widget_get_allocated_height(q->frame);
      int perp = horizontal ? y : x;
      int perp_size = horizontal ? qh : qw;

      /* Edges need overlapping projections; never force non-overlap. */
      if (other_raw + own_perp <= perp || other_raw >= perp + perp_size) {
         continue;
      }
      int edge = horizontal ? x : y;
      int size = horizontal ? qw : qh;
      int possibilities[] = {edge - own_size, edge + size, edge, edge + size - own_size};

      for (size_t i = 0; i < G_N_ELEMENTS(possibilities); i++) {
         int target = possibilities[i];

         if (target < minimum || target > limit) {
            continue;
         }
         int distance = abs(raw - target);

         if (distance < closest) {
            closest = distance;
            candidate = target;
         }
      }
   }

   if (closest <= SNAP_DISTANCE) {
      *engaged = TRUE;
      *anchor = candidate;

      return candidate;
   }

   return raw;
}

/* Dock guides use GtkFixed coordinates, not the main floating overlay.
 * Overlap is permitted: snap suggests an alignment, it never reflows a peer. */
static int panel_dock_snap_axis(RRFloatPanel *p, int raw, int other_raw, gboolean horizontal, int viewport_size) {
   gboolean *engaged = horizontal ? &p->snapped_x : &p->snapped_y;
   int *anchor = horizontal ? &p->snap_x : &p->snap_y;
   if (*engaged) {
      if (abs(raw - *anchor) <= SNAP_RELEASE) {
         return *anchor;
      }
      *engaged = FALSE;
   }

   GtkWidget *slot = gtk_widget_get_parent(p->frame);
   int own_size = horizontal ? gtk_widget_get_allocated_width(p->frame) : gtk_widget_get_allocated_height(p->frame);
   int own_perp = horizontal ? gtk_widget_get_allocated_height(p->frame) : gtk_widget_get_allocated_width(p->frame);
   int closest = SNAP_DISTANCE + 1;
   int candidate = raw;
   int guides[] = {0, MAX(0, viewport_size - own_size)};
   for (guint i = 0; i < G_N_ELEMENTS(guides); i++) {
      int distance = abs(raw - guides[i]);
      if (distance < closest) {
         closest = distance;
         candidate = guides[i];
      }
   }

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;
      if (q == p || q->dock_edge != p->dock_edge || !q->frame || gtk_widget_get_parent(q->frame) != slot || q->minimized || !gtk_widget_get_visible(q->frame)) {
         continue;
      }
      int other = horizontal ? q->dock_y : q->dock_x;
      int other_size = horizontal ? gtk_widget_get_allocated_height(q->frame) : gtk_widget_get_allocated_width(q->frame);
      if (other_raw + own_perp <= other || other_raw >= other + other_size) {
         continue;
      }
      int edge = horizontal ? q->dock_x : q->dock_y;
      int size = horizontal ? gtk_widget_get_allocated_width(q->frame) : gtk_widget_get_allocated_height(q->frame);
      int targets[] = {edge - own_size, edge + size, edge, edge + size - own_size};
      for (guint i = 0; i < G_N_ELEMENTS(targets); i++) {
         if (targets[i] < 0) {
            continue;
         }
         int distance = abs(raw - targets[i]);
         if (distance < closest) {
            closest = distance;
            candidate = targets[i];
         }
      }
   }

   if (closest <= SNAP_DISTANCE) {
      *engaged = TRUE;
      *anchor = candidate;
      return candidate;
   }
   return raw;
}

static void panel_drag_position(RRFloatPanel *p, double x_root, double y_root) {
   if (p->dock_edge >= 0 && GTK_IS_FIXED(gtk_widget_get_parent(p->frame))) {
      GtkWidget *slot = gtk_widget_get_parent(p->frame);
      GtkWidget *scroll = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
      gint available_w = scroll ? gtk_widget_get_allocated_width(scroll) : 0;
      gint available_h = scroll ? gtk_widget_get_allocated_height(scroll) : 0;
      gint raw_x = MAX(0, p->start_x + (gint)(x_root - p->drag_x));
      gint raw_y = MAX(0, p->start_y + (gint)(y_root - p->drag_y));
      gint x = raw_x, y = raw_y;

      /* The scrolled GtkFixed can grow beyond the dock viewport. Do not clamp
       * the user's position to the *visible* width/height or auto-avoid overlaps. */
      if (p->snap_disabled) {
         p->snapped_x = p->snapped_y = FALSE;
      } else {
         x = panel_dock_snap_axis(p, raw_x, raw_y, TRUE, available_w);
         y = panel_dock_snap_axis(p, raw_y, x, FALSE, available_h);
      }

      if (x != p->dock_x || y != p->dock_y) {
         p->dock_x = x;
         p->dock_y = y;
         gtk_fixed_move(GTK_FIXED(gtk_widget_get_parent(p->frame)), p->frame, x, y);
      }

      return;
   }
   int min_x, min_y, max_x, max_y;
   int width = gtk_widget_get_allocated_width(p->frame);
   int height = gtk_widget_get_allocated_height(p->frame);
   panel_bounds(p, width, height, &min_x, &min_y, &max_x, &max_y);
   int hard_min_x, hard_min_y, hard_max_x, hard_max_y;
   panel_hard_bounds(p, width, height, &hard_min_x, &hard_min_y, &hard_max_x, &hard_max_y);
   /* Keep pointer travel unbounded while testing the release threshold. Clamping first would make a 12px inset impossible to break free of when SNAP_RELEASE is
    * 26px. */
   int raw_x = p->start_x + (int)(x_root - p->drag_x);
   int raw_y = p->start_y + (int)(y_root - p->drag_y);
   int x = raw_x, y = raw_y;

   if (p->snap_disabled) {
      p->snapped_x = p->snapped_y = FALSE;
   } else {
      x = panel_snap_axis(p, raw_x, raw_y, TRUE, min_x, max_x);
      y = panel_snap_axis(p, raw_y, x, FALSE, min_y, max_y);
   }
   x = CLAMP(x, hard_min_x, hard_max_x);
   y = CLAMP(y, hard_min_y, hard_max_y);

   /* Avoid queuing GTK layout when the pointer has not changed the resulting position (e.g. while held against a snap guide). */
   if (gtk_widget_get_margin_start(p->frame) != x) {
      gtk_widget_set_margin_start(p->frame, x);
   }

   if (gtk_widget_get_margin_top(p->frame) != y) {
      gtk_widget_set_margin_top(p->frame, y);
   }
}

/* GtkOverlay paints children in overlay order. Raise the selected panel rather than merely presenting the containing desktop window. */
/* A pinned floating panel remains above ordinary panels. Pinned panels may
 * raise above one another on activation; modal scrims/dialogs always win. */
static void panel_raise(RRFloatPanel *p) {
   if (!p || !p->overlay || !p->frame) return;
   panel_stack_rank_raise(p);
   /* Docked panels are GtkFixed children, not GtkOverlay overlays.
    * Reinsert the same widget at its saved dock coordinates so GTK paints
    * it last (on top) within that dock section. Keep a reference across
    * removal, exactly as the dock attach/detach paths already do. This is
    * called from idle after the press event, never during dispatch. */
   GtkWidget *parent = gtk_widget_get_parent(p->frame);
   if (!p->modal && p->dock_edge >= 0 && GTK_IS_FIXED(parent)) {
      /* A no-op raise must not unparent the active editor. */
      GList *children = gtk_container_get_children(GTK_CONTAINER(parent));
      GList *last = g_list_last(children);
      gboolean already_top = last && last->data == p->frame;
      g_list_free(children);
      if (already_top) {
         return;
      }
      GtkWidget *top = gtk_widget_get_toplevel(p->frame);
      GtkWidget *focus = GTK_IS_WINDOW(top) ? gtk_window_get_focus(GTK_WINDOW(top)) : NULL;
      if (focus && (focus == p->frame || gtk_widget_is_ancestor(focus, p->frame))) {
         g_object_ref(focus);
      } else {
         focus = NULL;
      }
      gint x = p->dock_x, y = p->dock_y;
      gboolean visible = gtk_widget_get_visible(p->frame);
      g_object_ref(p->frame);
      gtk_container_remove(GTK_CONTAINER(parent), p->frame);
      gtk_fixed_put(GTK_FIXED(parent), p->frame, x, y);
      if (visible) {
         gtk_widget_show(p->frame);
      }
      if (focus) {
         if (!gtk_widget_in_destruction(focus) && gtk_widget_is_sensitive(focus) &&
             gtk_widget_get_mapped(focus) && gtk_widget_get_toplevel(focus) == top) {
            gtk_widget_grab_focus(focus);
         }
         g_object_unref(focus);
      }
      g_object_unref(p->frame);
      gtk_widget_queue_draw(parent);
      return;
   }
   if (!p->modal && parent == GTK_WIDGET(p->overlay))
      gtk_overlay_reorder_overlay(p->overlay, p->frame, -1);

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;
      if (q != p && q->pinned && !q->minimized && !q->modal &&
          q->overlay == p->overlay &&
          gtk_widget_get_parent(q->frame) == GTK_WIDGET(q->overlay) &&
          gtk_widget_get_visible(q->frame))
         gtk_overlay_reorder_overlay(q->overlay, q->frame, -1);
   }
   if (p->pinned && !p->modal &&
       gtk_widget_get_parent(p->frame) == GTK_WIDGET(p->overlay))
      gtk_overlay_reorder_overlay(p->overlay, p->frame, -1);

   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;
      if (q->modal && q->overlay == p->overlay &&
          gtk_widget_get_parent(q->frame) == GTK_WIDGET(q->overlay) &&
          gtk_widget_get_visible(q->frame)) {
         if (q->scrim && gtk_widget_get_visible(q->scrim))
            gtk_overlay_reorder_overlay(q->overlay, q->scrim, -1);
         gtk_overlay_reorder_overlay(q->overlay, q->frame, -1);
      }
   }
   panel_keep_app_toolbar_above(p->overlay);
}

/* Ordered overlay stacking, with modal faces above every ordinary panel.
 * "front/back" move to the extreme in the panel's pin class, while
 * "raise/lower" move by exactly one eligible sibling. */
static gboolean panel_stack(RRFloatPanel *p, const char *action) {
   if (!p || !p->frame || !p->overlay || p->modal || !action) return FALSE;
   if (p->dock_edge >= 0) panel_dock_detach(p,-1,-1);
   if (gtk_widget_get_parent(p->frame) != GTK_WIDGET(p->overlay)) return FALSE;
   /* We only include live panel faces, not GtkOverlay internals/scrims. */
   GPtrArray *peers=g_ptr_array_new();
   GList *children=gtk_container_get_children(GTK_CONTAINER(p->overlay));
   for(GList *it=children;it;it=it->next) {
      for(GList *q=floating_panels;q;q=q->next) {
         RRFloatPanel *candidate=q->data;
         if(candidate && candidate->frame==it->data && !candidate->modal &&
            candidate->pinned==p->pinned &&
            gtk_widget_get_visible(candidate->frame)) {
            g_ptr_array_add(peers,candidate);
            break;
         }
      }
   }
   g_list_free(children);
   guint pos=peers->len;
   for(guint i=0;i<peers->len;i++) if (g_ptr_array_index(peers,i)==p) {
      pos=i;
      break;
   }
   if (pos==peers->len) {
      g_ptr_array_unref(peers);
      return FALSE;
   }
   gint target=(gint)pos;
   if(!strcmp(action,"front")) target=(gint)peers->len-1;
   else if(!strcmp(action,"back")) target=0;
   else if(!strcmp(action,"raise")) target=MIN((gint)peers->len-1,target+1);
   else if(!strcmp(action,"lower")) target=MAX(0,target-1);
   else {g_ptr_array_unref(peers);return FALSE;}
   if(target!=(gint)pos) {
      RRFloatPanel *other=g_ptr_array_index(peers,(guint)target);
      /* Reorder relative to the target sibling, ignoring non-panel overlays. */
      GList *all=gtk_container_get_children(GTK_CONTAINER(p->overlay));
      gint index=g_list_index(all,other->frame);
      g_list_free(all);
      if(index>=0) gtk_overlay_reorder_overlay(p->overlay,p->frame,
                                                target>(gint)pos ? index : MAX(0,index));
   }
   g_ptr_array_unref(peers);
   /* Reestablish the modal and pinned layers after any ordinary movement. */
   for(GList *it=floating_panels;it;it=it->next) {
      RRFloatPanel *q=it->data;
      if(q && q->pinned && !q->modal && q->overlay==p->overlay &&
         gtk_widget_get_parent(q->frame)==GTK_WIDGET(p->overlay) &&
         gtk_widget_get_visible(q->frame) && !p->pinned)
         gtk_overlay_reorder_overlay(p->overlay,q->frame,-1);
   }
   for(GList *it=floating_panels;it;it=it->next) {
      RRFloatPanel *q=it->data;
      if(q && q->modal && q->overlay==p->overlay &&
         gtk_widget_get_parent(q->frame)==GTK_WIDGET(p->overlay) &&
         gtk_widget_get_visible(q->frame)) {
         if(q->scrim && gtk_widget_get_visible(q->scrim))
            gtk_overlay_reorder_overlay(p->overlay,q->scrim,-1);
         gtk_overlay_reorder_overlay(p->overlay,q->frame,-1);
      }
   }
   /* Preserve the operator's explicit relative stacking changes. */
   GList *new_order = gtk_container_get_children(GTK_CONTAINER(p->overlay));
   gint64 rank = MAX(latest_stack_rank + 1, g_get_real_time());
   for (GList *it = new_order; it; it = it->next)
      for (GList *q = floating_panels; q; q = q->next) {
         RRFloatPanel *candidate = q->data;
         if (candidate->frame == it->data && !candidate->modal) {
            candidate->stack_rank = rank++;
            panel_stack_rank_save(candidate);
            break;
         }
      }
   latest_stack_rank = rank;
   g_list_free(new_order);
   panel_keep_app_toolbar_above(p->overlay);
   panel_state_save(p);
   return TRUE;
}
/* Presses are observed in capture phase before the target control gets
 * the event. Reordering GtkOverlay children synchronously here can move
 * the event's GdkWindow/gesture target while GTK is still dispatching it.
 * Defer the raise to idle and coalesce repeated press notifications. Hold
 * the frame, not RRFloatPanel, so a destroyed panel cannot be dereferenced. */
static gboolean panel_raise_after_event(gpointer data) {
   GtkWidget *frame = GTK_WIDGET(data);
   g_object_set_data(G_OBJECT(frame), "rr-panel-raise-pending", NULL);
   if (!gtk_widget_in_destruction(frame) && gtk_widget_get_mapped(frame)) {
      for (GList *it = floating_panels; it; it = it->next) {
         RRFloatPanel *p = it->data;
         if (p && p->frame == frame) {
            panel_raise(p);
            break;
         }
      }
   }
   return G_SOURCE_REMOVE;
}
static void panel_raise_later(RRFloatPanel *p) {
   if (!p || !p->frame || gtk_widget_in_destruction(p->frame) || g_object_get_data(G_OBJECT(p->frame), "rr-panel-raise-pending")) {
      return;
   }
   g_object_set_data(G_OBJECT(p->frame), "rr-panel-raise-pending", GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, panel_raise_after_event, g_object_ref(p->frame), (GDestroyNotify)g_object_unref);
}
static void panel_raise_gesture(GtkGestureMultiPress *gesture, gint n_press, gdouble x, gdouble y, gpointer data) {
   (void)gesture;
   (void)x;
   (void)y;
   RRFloatPanel *p=data;
   if (!p || !p->frame) return;
   if (n_press>=2) panel_raise_later(p);
   else {
      gtk_widget_set_can_focus(p->frame,TRUE);
      gtk_widget_grab_focus(p->frame);
   }
}

static void panel_modal_release(RRFloatPanel *p) {
   if (p->modal_grabbed) {
      /* GTK may already remove a grab when the widget is unmapped.
       * Never emit a GTK critical by removing it a second time. */
      if (p->frame && GTK_IS_WIDGET(p->frame) && gtk_widget_has_grab(p->frame)) {
         gtk_grab_remove(p->frame);
      }
      p->modal_grabbed = FALSE;
   }

   if (p->scrim) {
      /* Hiding the scrim is not enough: another panel can call
       * gtk_widget_show_all() on the shared overlay and resurrect an
       * input-catching, effectively invisible full-window event box. */
      gtk_widget_set_no_show_all(p->scrim, TRUE);
      gtk_widget_hide(p->scrim);
   }
}

/* A defensive check for callers that bypass rr_floating_panel_hide() and
 * unmap/destroy a modal frame directly. Run only on the GTK thread; this
 * preserves mapped legitimate modals and does not remove unrelated grabs. */
void rr_floating_panels_repair_modal_input(void) {
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;
      if (!p || !p->scrim) {
         continue;
      }
      gboolean mapped = p->frame && gtk_widget_get_mapped(p->frame);
      gboolean stuck_scrim = gtk_widget_get_visible(p->scrim) && (!p->modal || !mapped);
      gboolean stuck_grab = p->modal_grabbed && !mapped;
      if (!stuck_scrim && !stuck_grab) {
         continue;
      }
      /* Recovery is expected in the watchdog regression fixture; report it
       * without treating successfully recovered state as a fatal GTK warning. */
      g_log("RustyRig-GTK", G_LOG_LEVEL_MESSAGE, "Recovering orphaned modal input overlay: panel=%s scrim=%d grab=%d frame-mapped=%d", p->id ? p->id : "?",
            stuck_scrim, p->modal_grabbed, mapped);
      panel_modal_release(p);
   }
}

static gboolean panel_modal_key(GtkWidget *widget, GdkEventKey *event, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;

   if (p->modal && event->keyval == GDK_KEY_Escape) {
      rr_floating_panel_response(p, GTK_RESPONSE_CANCEL);

      return TRUE;
   }

   return FALSE;
}

/* Paint the backdrop with a clear cutout for the associated modal.
 * GtkOverlay's GdkWindow stacking can differ from widget paint order on
 * some GTK3 backends; a solid CSS scrim may otherwise shade the dialog
 * itself. Keep the event box fullscreen to block background interaction. */
static void panel_scrim_modal_moved(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
   (void)widget;
   (void)allocation;
   RRFloatPanel *p = data;
   if (p && p->modal && p->scrim && gtk_widget_get_visible(p->scrim)) {
      gtk_widget_queue_draw(p->scrim);
   }
}

static gboolean panel_scrim_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
   RRFloatPanel *p = data;
   GtkAllocation area;
   gtk_widget_get_allocation(widget, &area);
   cairo_save(cr);
   cairo_set_source_rgba(cr, 0., 0., 0., .45);
   cairo_rectangle(cr, 0., 0., area.width, area.height);
   if (p && p->modal && p->frame && gtk_widget_get_mapped(p->frame)) {
      gint x = 0, y = 0;
      if (gtk_widget_translate_coordinates(p->frame, widget, 0, 0, &x, &y)) {
         cairo_rectangle(cr, x, y, gtk_widget_get_allocated_width(p->frame), gtk_widget_get_allocated_height(p->frame));
         cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
      }
   }
   cairo_fill(cr);
   cairo_restore(cr);
   return FALSE;
}

static gboolean panel_scrim_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   (void)event;
   (void)data;

   return TRUE;
}

static void panel_drag_cancel_tick(RRFloatPanel *p);
static void panel_minimize(GtkButton *button, gpointer data);
static void panel_roll(GtkButton *button, gpointer data);
static void panel_close(GtkButton *button, gpointer data);
/* An explicit reset button avoids interpreting slider drags as a double
 * click, especially in a narrow docked panel's popover. */
static void panel_zoom_reset(GtkButton *button, gpointer data) {
   (void)button;
   gtk_range_set_value(GTK_RANGE(data), 0);
}

static gint panel_minimum_width(RRFloatPanel *p) {
   if (!p->min_width_widget) {
      return 100;
   }
   gint minimum = 0, natural = 0;
   gtk_widget_get_preferred_width(p->min_width_widget, &minimum, &natural);

   /* Respect the unchanged frequency entry's natural width and zoom; the
    * compact VFO panel needs only a small extra allowance for its chrome. */
   double scale = MAX(.10, 1.0 + p->zoom / 100.0);
   return MAX(24, (gint)ceil(MAX(minimum, natural) * scale) + 12);
}

/* Zoom and panel geometry update live. The settings popover is independently
 * anchored to a fixed toplevel rectangle while open. */
static void panel_zoom_apply(RRFloatPanel *p, gint old_zoom, gint old_width, gint old_height) {
   double old_scale = MAX(.10, 1.0 + old_zoom / 100.0);
   double scale = MAX(.10, 1.0 + p->zoom / 100.0);
   /* Do not alter child widgets: the outer render/input transform is the
    * sole owner of zoom. In particular custom Cairo content must not get
    * another compensating per-widget scale. */
   if (p->panel_scale_wrapper)
      rr_scale_container_set_zoom(p->panel_scale_wrapper, scale);

   if (!p->content_sized && p->resizable && !p->rolled && old_width > 1 && old_height > 1) {
      gint min_w = p->dock_edge >= 0 ? MAX(24, (gint)round(90. * scale)) : panel_minimum_width(p);
      gint min_h = p->dock_edge >= 0 ? MAX(20, (gint)round(48. * scale))
                                     : MAX(28, (gint)round(100. * scale));
      gint max_w, max_h;
      if (p->dock_edge >= 0) {
         /* The dock's GtkFixed is scrollable; do not cap user sizes to
          * the visible dock when applying zoom. */
         max_w = max_h = 8192;
      } else {
         max_w = MAX(min_w, gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay)) - gtk_widget_get_margin_start(p->frame) - 12);
         max_h = MAX(min_h, gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay)) - gtk_widget_get_margin_top(p->frame) - 12);
      }
      gint width = CLAMP((gint)round(old_width * scale / old_scale), min_w, max_w);
      gint height = CLAMP((gint)round(old_height * scale / old_scale), min_h, max_h);
      gtk_widget_set_size_request(p->frame, width, height);
      if (p->dock_edge >= 0) {
         p->dock_width = width;
         p->dock_height = height;
         panel_dock_size_save(p);
      }
   } else if ((!p->resizable || p->content_sized) && !p->rolled) {
      gtk_widget_set_size_request(p->frame, -1, -1);
   }
   gtk_widget_queue_resize(p->frame);
   if (p->dock_edge < 0) {
      panel_enforce_viewport(p);
   }
   panel_state_save(p);
}

static void panel_zoom_changed(GtkRange *range, gpointer data) {
   RRFloatPanel *p = data;
   gint old_zoom = p->zoom;
   gint width = -1, height = -1;
   gtk_widget_get_size_request(p->frame, &width, &height);
   if (width <= 1) width = gtk_widget_get_allocated_width(p->frame);
   if (height <= 1) height = gtk_widget_get_allocated_height(p->frame);
   p->zoom = (gint)gtk_range_get_value(range);
   if (p->zoom == old_zoom) return;
   panel_zoom_apply(p, old_zoom, width, height);
   panel_view_snapshot(p,panel_active_view);
}

static void panel_opacity_changed(GtkRange *range, gpointer data) {
   RRFloatPanel *p = data;
   p->opacity = (gint)gtk_range_get_value(range);
   gtk_widget_set_opacity(p->frame, p->opacity / 100.0);
   panel_state_save(p);
   panel_view_snapshot(p,panel_active_view);
}

static void panel_on_top_changed(GtkToggleButton *button, gpointer data) {
   RRFloatPanel *p = data;
   rr_floating_panel_set_pinned(p, gtk_toggle_button_get_active(button));
}

static void panel_shrinkwrap_changed(GtkToggleButton *button, gpointer data) {
   RRFloatPanel *p = data;
   if (!p || !p->frame) {
      return;
   }
   gboolean enabled = gtk_toggle_button_get_active(button);
   if (enabled) {
      rr_floating_panel_set_content_sized(p);
   } else if (p->content_sized) {
      /* Return to a manually resizable panel at its current displayed size.
       * Never reinstate oversized geometry from an earlier session. */
      gint w = gtk_widget_get_allocated_width(p->frame);
      gint h = gtk_widget_get_allocated_height(p->frame);
      rr_floating_panel_set_dimensions(p, MAX(160, w), MAX(100, h));
   }
   char *key = g_strdup_printf("ui.panel.shrinkwrap.%s", p->id);
   rrclient_database_setting_set(key, enabled ? "true" : "false");
   g_free(key);
}

/* A one-shot raise never changes dock membership or panel properties. */
static void panel_bring_front_activate(GtkMenuItem *item, gpointer data) {
   (void)item;
   panel_raise_later(data);
}
/* A menu activation or double-click must return to GTK before starting
 * a nested modal loop. Keep the frame referenced rather than retaining a
 * potentially deleted panel or a control's borrowed properties data. */
static gboolean panel_properties_after_event(gpointer data) {
   GtkWidget *frame = GTK_WIDGET(data);
   if (!gtk_widget_in_destruction(frame) && gtk_widget_get_mapped(frame) &&
       !gtk_grab_get_current()) {
      for (GList *it = floating_panels; it; it = it->next) {
         RRFloatPanel *p = it->data;
         if (p && p->frame == frame && p->on_properties) {
            p->on_properties(frame, p->properties_data);
            break;
         }
      }
   }
   g_object_set_data(G_OBJECT(frame), "rr-panel-properties-pending", NULL);
   return G_SOURCE_REMOVE;
}
void rr_floating_panel_request_properties(RRFloatPanel *p) {
   if (!p || !p->frame || !p->on_properties || p->modal ||
       gtk_widget_in_destruction(p->frame) ||
       g_object_get_data(G_OBJECT(p->frame), "rr-panel-properties-pending")) {
      return;
   }
   g_object_set_data(G_OBJECT(p->frame), "rr-panel-properties-pending", GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, panel_properties_after_event,
                   g_object_ref(p->frame), (GDestroyNotify)g_object_unref);
}
void rr_floating_panel_set_graph_callback(RRFloatPanel *p,
      void (*callback)(const char *, gpointer),const char *identity,gpointer data) {
   if(!p)return;
   p->on_show_graph=callback;
   g_free(p->graph_identity);
   p->graph_identity=identity && *identity ? g_strdup(identity) : NULL;
   p->graph_data=data;
   if(p->menu_show_graph) {
      gtk_widget_set_visible(p->menu_show_graph,
          callback!=NULL && p->graph_identity!=NULL);
   }
}
static void panel_show_graph_activate(GtkMenuItem *item,gpointer data) {
   (void)item;
   RRFloatPanel *p=data;
   if(p && p->on_show_graph && p->graph_identity)
      p->on_show_graph(p->graph_identity,p->graph_data);
}
static void panel_properties_activate(GtkMenuItem *item, gpointer data) {
   (void)item;
   rr_floating_panel_request_properties(data);
}

gboolean rr_floating_panel_popup_context_menu(RRFloatPanel *p, GdkEventButton *event) {
   if (!p || p->modal || !p->frame || !event || event->type != GDK_BUTTON_PRESS ||
       event->button != GDK_BUTTON_SECONDARY) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   if(p->on_show_graph && p->graph_identity) {
      GtkWidget *show=gtk_menu_item_new_with_label("Show in graph");
      g_signal_connect(show,"activate",
                       G_CALLBACK(panel_show_graph_activate),p);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),show);
   }
   if (p->on_properties) {
      GtkWidget *properties = gtk_menu_item_new_with_label("Properties");
      g_signal_connect(properties, "activate", G_CALLBACK(panel_properties_activate), p);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), properties);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
   }
   GtkWidget *bring = gtk_menu_item_new_with_label("Bring to Front");
   g_signal_connect(bring, "activate", G_CALLBACK(panel_bring_front_activate), p);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), bring);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   return TRUE;
}
static gboolean panel_context_menu(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRFloatPanel *p = data;
   if (!p || p->modal || !p->frame || event->type != GDK_BUTTON_PRESS ||
       event->button != GDK_BUTTON_SECONDARY)
      return FALSE;
   /* Leave context menus on real content controls alone. This menu is for
    * the empty panel face and title/drag chrome. */
   GtkWidget *target = gtk_get_event_widget((GdkEvent *)event);
   if (target && target != widget && target != p->frame &&
       target != p->header && target != p->title_hit &&
       target != p->panel_layout_box && target != p->body &&
       target != p->panel_scale_wrapper && target != p->content_scroller)
      return FALSE;
   return rr_floating_panel_popup_context_menu(p, event);
}
static void panel_stack_menu_activate(GtkMenuItem *item,gpointer data) {
   RRFloatPanel *p=data;
   const char *action=g_object_get_data(G_OBJECT(item),"rr-stack-action");
   if(p && action) panel_stack(p,action);
}
static GtkWidget *panel_stack_menu(RRFloatPanel *p) {
   GtkWidget *menu=gtk_menu_new();
   const char *labels[]={"Send to Back","Bring to Front","Raise","Lower"};
   const char *actions[]={"back","front","raise","lower"};
   for(guint i=0;i<G_N_ELEMENTS(labels);i++) {
      GtkWidget *item=gtk_menu_item_new_with_label(labels[i]);
      g_object_set_data(G_OBJECT(item),"rr-stack-action",(gpointer)actions[i]);
      g_signal_connect(item,"activate",G_CALLBACK(panel_stack_menu_activate),p);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   }
   gtk_widget_show_all(menu);
   return menu;
}
static void panel_menu_action(GtkButton *button, gpointer data) {
   RRFloatPanel *p = data;
   const char *action = g_object_get_data(G_OBJECT(button), "rr-action");
   gtk_popover_popdown(GTK_POPOVER(p->menu));

   if (!g_strcmp0(action, "minimize")) {
      panel_minimize(NULL, p);
   } else if (!g_strcmp0(action, "roll")) {
      panel_roll(NULL, p);
   } else if (!g_strcmp0(action, "maximize")) {
      rr_floating_panel_toggle_maximize(p);
   } else if (!g_strcmp0(action, "reset-size")) {
      /* A shrinkwrapped panel already follows the control requisitions:
       * reset must not force arbitrary 240x200 geometry onto it. */
      if (p->content_sized) {
         gtk_widget_set_size_request(p->frame, -1, -1);
         gtk_widget_queue_resize(p->frame);
         return;
      }
      /* Recover from stale/corrupt oversized layouts without manual DB
       * edits.  Explicit dimensions override a previously saved width and
       * are persisted immediately for both floating and docked panels. */
      const gint width = 240, height = 200;
      p->saved_width = width;
      p->saved_height = height;
      gtk_widget_set_size_request(p->frame, width, height);
      if (p->dock_edge >= 0) {
         /* A stale dock offset can leave the reset panel partially offscreen. */
         p->dock_x = p->dock_y = 0;
         GtkWidget *slot = gtk_widget_get_parent(p->frame);
         if (GTK_IS_FIXED(slot)) {
            gtk_fixed_move(GTK_FIXED(slot), p->frame, 0, 0);
         }
         p->dock_width = width;
         p->dock_height = height;
         panel_dock_coords_save(p);
         panel_dock_size_save(p);
      } else {
         p->last_saved_valid = FALSE;
         panel_state_save(p);
      }
   } else if (!g_strcmp0(action, "show-graph")) {
      if(p->on_show_graph && p->graph_identity)
         p->on_show_graph(p->graph_identity,p->graph_data);
   } else if (!g_strcmp0(action, "close")) {
      panel_close(NULL, p);
   }
}

/* GtkPopover registration belongs to the GtkWindow containing its anchor.
 * A panel can move between the overlay and multiple chat docks.  Attach
 * only once the menu button is mapped into its current window, and detach
 * before GTK unmaps/reparents that button.  Hold our own reference so
 * detaching never destroys the settings contents. */
static void panel_menu_button_map(GtkWidget *button, gpointer data) {
   RRFloatPanel *p = data;
   if (p->menu && GTK_IS_WINDOW(gtk_widget_get_toplevel(button))) {
      GtkWidget *roll_action = g_object_get_data(G_OBJECT(p->menu), "rr-roll-action");
      if (GTK_IS_BUTTON(roll_action))
         gtk_button_set_label(GTK_BUTTON(roll_action),
                              p->rolled ? "Roll Down" : "Roll Up");
      gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), p->menu);
   }
}

static void panel_menu_button_unmap(GtkWidget *button, gpointer data) {
   RRFloatPanel *p = data;
   if (p->menu && gtk_menu_button_get_popover(GTK_MENU_BUTTON(button))) {
      gtk_popover_popdown(GTK_POPOVER(p->menu));
      gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), NULL);
   }
}

/* The destination menu moves the existing live panel, rather than creating
 * another viewer or stealing a radio/audio subscription. Only panel-owned
 * notebook pages are destinations: ordinary Status/Chat/Routing tab widgets
 * are not GTK overlays and must never be reparented behind the user's back. */
typedef struct {
   RRFloatPanel *panel;
   GtkOverlay *target;
   gboolean new_tab;
   gboolean home;
   gint dock_edge; /* -1 = floating or tab, otherwise a dock edge */
} PanelSendRequest;

static void panel_send_cleanup_empty_tab(RRFloatPanel *p, GtkOverlay *old) {
   if (!old || !g_object_get_data(G_OBJECT(old), "rr-panel-tab")) return;
   for (GList *l = floating_panels; l; l = l->next) {
      RRFloatPanel *other = l->data;
      if (other != p && other->overlay == old) return;
   }
   GtkWidget *parent = gtk_widget_get_parent(GTK_WIDGET(old));
   if (GTK_IS_NOTEBOOK(parent)) {
      gint index = gtk_notebook_page_num(GTK_NOTEBOOK(parent), GTK_WIDGET(old));
      if (index >= 0) gtk_notebook_remove_page(GTK_NOTEBOOK(parent), index);
   }
}

static void panel_send_activate(GtkMenuItem *item, gpointer data) {
   (void)item;
   PanelSendRequest *request = data;
   RRFloatPanel *p = request->panel;
   if (!p || p->modal || !p->frame || !p->tabs) return;
   GtkOverlay *target = request->home ? p->home_overlay : request->target;
   if (request->new_tab) {
      GtkWidget *overlay = gtk_overlay_new();
      GtkWidget *base = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
      gtk_widget_set_hexpand(base, TRUE);
      gtk_widget_set_vexpand(base, TRUE);
      gtk_container_add(GTK_CONTAINER(overlay), base);
      g_object_set_data(G_OBJECT(overlay), "rr-panel-tab", GINT_TO_POINTER(1));
      GtkWidget *label = gtk_label_new(gtk_label_get_text(GTK_LABEL(p->title)));
      gint index = gtk_notebook_append_page(p->tabs, overlay, label);
      gtk_notebook_set_tab_reorderable(p->tabs, overlay, TRUE);
      gtk_widget_show_all(overlay);
      target = GTK_OVERLAY(overlay);
      gtk_notebook_set_current_page(p->tabs, index);
   }
   if (!GTK_IS_OVERLAY(target)) return;
   GtkOverlay *previous = p->overlay;
   if (p->menu) gtk_popover_popdown(GTK_POPOVER(p->menu));
   if (request->home && p->dock_edge >= 0)
      panel_dock_detach(p, -1, -1);
   if (target != p->overlay && !rr_floating_panel_root_overlay(p, target)) {
      if (request->new_tab) panel_send_cleanup_empty_tab(p, target);
      return;
   }
   if (request->home) {
      p->rooted_workspace = FALSE;
      p->floating_only = FALSE;
   }
   if (request->dock_edge >= 0 && active_chat_docks && !p->floating_only)
      panel_dock_attach(p, active_chat_docks, request->dock_edge);
   gtk_widget_show(p->frame);
   if (previous != p->overlay) panel_send_cleanup_empty_tab(p, previous);
}

static void panel_send_add(GtkWidget *menu, RRFloatPanel *p, const char *label,
                           GtkOverlay *target, gboolean new_tab, gboolean home, gint dock_edge) {
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   PanelSendRequest *request = g_new0(PanelSendRequest, 1);
   *request = (PanelSendRequest){.panel=p,.target=target,.new_tab=new_tab,
                                  .home=home,.dock_edge=dock_edge};
   g_object_set_data_full(G_OBJECT(item), "rr-send", request, g_free);
   g_signal_connect(item, "activate", G_CALLBACK(panel_send_activate), request);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

static void panel_send_menu_show(GtkWidget *menu, RRFloatPanel *p) {
   GList *children = gtk_container_get_children(GTK_CONTAINER(menu));
   for (GList *l = children; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
   g_list_free(children);

   GtkWidget *panel_item = gtk_menu_item_new_with_label("Panels");
   GtkWidget *panel_menu = gtk_menu_new();
   panel_send_add(panel_menu, p, "Floating panels", p->home_overlay, FALSE, TRUE, -1);
   if (active_chat_docks) {
      static const char *labels[] = {"Dock left", "Dock right", "Dock top", "Dock bottom"};
      for (gint edge = 0; edge < RR_DOCK_COUNT; edge++) {
         panel_send_add(panel_menu, p, labels[edge], p->home_overlay, FALSE, TRUE, edge);
      }
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(panel_item), panel_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), panel_item);

   GtkWidget *tab_item = gtk_menu_item_new_with_label("Tab");
   GtkWidget *tab_menu = gtk_menu_new();
   panel_send_add(tab_menu, p, "New tab", NULL, TRUE, FALSE, -1);
   gint n = gtk_notebook_get_n_pages(p->tabs);
   for (gint i = 0; i < n; i++) {
      GtkWidget *page = gtk_notebook_get_nth_page(p->tabs, i);
      if (!GTK_IS_OVERLAY(page) || !g_object_get_data(G_OBJECT(page), "rr-panel-tab")) continue;
      const char *title = gtk_notebook_get_tab_label_text(p->tabs, page);
      panel_send_add(tab_menu, p, title ? title : "Panel tab", GTK_OVERLAY(page), FALSE, FALSE, -1);
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(tab_item), tab_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), tab_item);
   gtk_widget_show_all(menu);
}

typedef struct {RRFloatPanel *p;char *view;} PanelViewChoice;
static void panel_view_choice_free(gpointer value) {
   PanelViewChoice *c=value;g_free(c->view);g_free(c);
}
static void panel_visibility_refresh(RRFloatPanel *p) {
   p->temporary_override=FALSE;
   panel_temporary_visibility(p);
   panel_room_visibility(p);
}
static void panel_visibility_mode(RRFloatPanel *p,gboolean all) {
   char *key=panel_visibility_mode_key(p->id);
   rrclient_database_setting_set(key,all?"all":"custom");
   g_free(key);
   p->all_views=all;
}
static void panel_visibility_set_known(RRFloatPanel *p,gboolean selected) {
   /* Batch operations include the remembered inactive tabs, so the menu
    * does not silently leave stale visibility selections behind. */
   GPtrArray *known=panel_known_views();
   for(guint i=0;i<known->len;i++) {
      const char *view=g_ptr_array_index(known,i);
      char *key=panel_view_pref_named(p->id,view);
      rrclient_database_setting_set(key,selected?"true":"false");
      g_free(key);
   }
   g_ptr_array_unref(known);
   for(gint i=0;i<gtk_notebook_get_n_pages(p->tabs);i++) {
      GtkWidget *page=gtk_notebook_get_nth_page(p->tabs,i);
      char *view=panel_view_name(page);
      panel_view_remember(view);
      char *key=panel_view_pref_named(p->id,view);
      rrclient_database_setting_set(key,selected?"true":"false");
      g_free(key);g_free(view);
   }
}
/* A visibility checklist is an editing surface, not a command menu:
 * GtkMenuShell dismisses on activation, including checkbox activation.
 * GtkPopover with ordinary GtkToggleButtons instead stays up until the
 * user presses Escape or clicks outside. Both normal and compact "..."
 * panel chrome use this same popover. */
static void panel_visibility_sync(GtkWidget *popover,RRFloatPanel *p);
static void panel_visibility_all_toggled(GtkToggleButton *item,gpointer data) {
   if(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item),"rr-visibility-sync")))
      return;
   RRFloatPanel *p=data;
   const gboolean all=gtk_toggle_button_get_active(item);
   if(all) {
      panel_visibility_mode(p,TRUE);
      panel_visibility_set_known(p,TRUE);
   } else {
      /* Preserve present choices before turning off inherited All tabs. */
      GPtrArray *known=panel_known_views();
      for(guint i=0;i<known->len;i++) {
         const char *view=g_ptr_array_index(known,i);
         gboolean enabled=panel_view_allowed(p,view);
         char *key=panel_view_pref_named(p->id,view);
         rrclient_database_setting_set(key,enabled?"true":"false");
         g_free(key);
      }
      g_ptr_array_unref(known);
      for(gint i=0;i<gtk_notebook_get_n_pages(p->tabs);i++) {
         GtkWidget *page=gtk_notebook_get_nth_page(p->tabs,i);
         char *view=panel_view_name(page);
         gboolean enabled=panel_view_allowed(p,view);
         char *key=panel_view_pref_named(p->id,view);
         rrclient_database_setting_set(key,enabled?"true":"false");
         g_free(key);g_free(view);
      }
      panel_visibility_mode(p,FALSE);
   }
   /* Visibility edits persist now; actual hide waits until dismissal
    * so deselecting the current tab cannot destroy this popover. */
   panel_visibility_sync(gtk_widget_get_ancestor(GTK_WIDGET(item),GTK_TYPE_POPOVER),p);
}
static void panel_visibility_tab_toggled(GtkToggleButton *item,gpointer data) {
   if(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item),"rr-visibility-sync")))
      return;
   PanelViewChoice *choice=data;
   RRFloatPanel *p=choice->p;
   /* A per-view override is allowed even under an All tabs template. */
   char *key=panel_view_pref_named(p->id,choice->view);
   rrclient_database_setting_set(key,
      gtk_toggle_button_get_active(item)?"true":"false");
   g_free(key);
   /* Visibility edits persist now; actual hide waits until dismissal
    * so deselecting the current tab cannot destroy this popover. */
   panel_visibility_sync(gtk_widget_get_ancestor(GTK_WIDGET(item),GTK_TYPE_POPOVER),p);
}
static void panel_visibility_batch(GtkButton *item,gpointer data) {
   RRFloatPanel *p=data;
   gboolean enabled=GPOINTER_TO_INT(g_object_get_data(
      G_OBJECT(item),"rr-visible"))!=0;
   panel_visibility_mode(p,FALSE);
   panel_visibility_set_known(p,enabled);
   if(!enabled) {
      /* Keep the active panel visible so its editing popover survives. */
      GtkWidget *page=gtk_notebook_get_nth_page(p->tabs,
         gtk_notebook_get_current_page(p->tabs));
      char *view=page?panel_view_name(page):
         g_strdup(panel_active_view?panel_active_view:"main");
      char *key=panel_view_pref_named(p->id,view);
      rrclient_database_setting_set(key,"true");
      g_free(key);
      g_free(view);
   }
   /* Visibility edits persist now; actual hide waits until dismissal
    * so deselecting the current tab cannot destroy this popover. */
   panel_visibility_sync(gtk_widget_get_ancestor(GTK_WIDGET(item),GTK_TYPE_POPOVER),p);
}
static void panel_visibility_sync(GtkWidget *popover,RRFloatPanel *p) {
   if(!GTK_IS_POPOVER(popover))return;
   GtkWidget *box=gtk_bin_get_child(GTK_BIN(popover));
   if(!GTK_IS_CONTAINER(box))return;
   GList *children=gtk_container_get_children(GTK_CONTAINER(box));
   for(GList *it=children;it;it=it->next) {
      GtkWidget *widget=it->data;
      if(!GTK_IS_TOGGLE_BUTTON(widget))continue;
      PanelViewChoice *choice=g_object_get_data(G_OBJECT(widget),"rr-panel-view-choice");
      gboolean selected=choice?panel_view_allowed(p,choice->view):
         !panel_visibility_custom(p->id);
      /* Avoid GLib's by-function API here: its gpointer callback parameter
       * triggers ISO C function-pointer/object-pointer diagnostics under
       * -Wpedantic. The callbacks use this per-widget sync guard instead. */
      g_object_set_data(G_OBJECT(widget),"rr-visibility-sync",GINT_TO_POINTER(1));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget),selected);
      g_object_set_data(G_OBJECT(widget),"rr-visibility-sync",NULL);
   }
   g_list_free(children);
}
static void panel_visibility_popover_closed(GtkPopover *popover,gpointer data) {
   (void)popover;
   /* Escape and outside-click both commit and apply the edited state. */
   panel_visibility_refresh(data);
}
static void panel_visibility_menu_show(GtkWidget *popover,gpointer data) {
   RRFloatPanel *p=data;
   GtkWidget *box=gtk_bin_get_child(GTK_BIN(popover));
   if(!GTK_IS_BOX(box))return;
   GList *children=gtk_container_get_children(GTK_CONTAINER(box));
   for(GList *it=children;it;it=it->next)
      gtk_widget_destroy(GTK_WIDGET(it->data));
   g_list_free(children);
   gboolean all=!panel_visibility_custom(p->id);
   GtkWidget *all_entry=gtk_check_button_new_with_label(
      "All tabs (including new tabs)");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(all_entry),all);
   g_signal_connect(all_entry,"toggled",
      G_CALLBACK(panel_visibility_all_toggled),p);
   gtk_box_pack_start(GTK_BOX(box),all_entry,FALSE,FALSE,0);
   GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
   GtkWidget *yes=gtk_button_new_with_label("Select all known tabs");
   GtkWidget *no=gtk_button_new_with_label("Unselect others");
   g_object_set_data(G_OBJECT(yes),"rr-visible",GINT_TO_POINTER(1));
   g_signal_connect(yes,"clicked",G_CALLBACK(panel_visibility_batch),p);
   g_signal_connect(no,"clicked",G_CALLBACK(panel_visibility_batch),p);
   gtk_box_pack_start(GTK_BOX(actions),yes,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(actions),no,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(box),actions,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(box),gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
                      FALSE,FALSE,3);
   GHashTable *active=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   for(gint i=0;i<gtk_notebook_get_n_pages(p->tabs);i++) {
      GtkWidget *page=gtk_notebook_get_nth_page(p->tabs,i);
      char *view=panel_view_name(page);
      panel_view_remember(view);
      g_hash_table_add(active,g_strdup(view));
      const char *title=gtk_notebook_get_tab_label_text(p->tabs,page);
      GtkWidget *entry=gtk_check_button_new_with_label(
         title&&*title?title:view);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(entry),
         panel_view_allowed(p,view));
      PanelViewChoice *choice=g_new0(PanelViewChoice,1);
      choice->p=p;choice->view=view;
      g_object_set_data_full(G_OBJECT(entry),"rr-panel-view-choice",
         choice,panel_view_choice_free);
      g_signal_connect(entry,"toggled",
         G_CALLBACK(panel_visibility_tab_toggled),choice);
      gtk_box_pack_start(GTK_BOX(box),entry,FALSE,FALSE,0);
   }
   GPtrArray *known=panel_known_views();
   gboolean has_inactive=FALSE;
   for(guint i=0;i<known->len;i++) {
      const char *view=g_ptr_array_index(known,i);
      if(g_hash_table_contains(active,view))continue;
      if(!has_inactive) {
         gtk_box_pack_start(GTK_BOX(box),
            gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),FALSE,FALSE,3);
         has_inactive=TRUE;
      }
      char *label=g_strdup_printf("%s (inactive)",
                                  panel_view_display_name(view));
      GtkWidget *entry=gtk_check_button_new_with_label(label);
      g_free(label);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(entry),
                                   panel_view_allowed(p,view));
      PanelViewChoice *choice=g_new0(PanelViewChoice,1);
      choice->p=p;choice->view=g_strdup(view);
      g_object_set_data_full(G_OBJECT(entry),"rr-panel-view-choice",
         choice,panel_view_choice_free);
      g_signal_connect(entry,"toggled",
         G_CALLBACK(panel_visibility_tab_toggled),choice);
      gtk_box_pack_start(GTK_BOX(box),entry,FALSE,FALSE,0);
   }
   g_ptr_array_unref(known);
   g_hash_table_unref(active);
   gtk_widget_show_all(box);
}
static void panel_menu_add_action(RRFloatPanel *p, GtkWidget *box, const char *label, const char *action) {
   GtkWidget *button = gtk_button_new_with_label(label);
   gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
   g_object_set_data(G_OBJECT(button), "rr-action", (gpointer)action);
   g_signal_connect(button, "clicked", G_CALLBACK(panel_menu_action), p);
   gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
}

static void panel_chrome(RRFloatPanel *p) {
   if (!p || !p->frame) {
      return;
   }

   /* Hide the actual scroller when shaded: its min-content-height (80px)
    * remains a layout requirement even if only its child is hidden.
    * Prevent show_all() from redisplaying it until roll-down. */
   gboolean expanded = !p->rolled && !p->minimized;
   if (p->content_scroller) {
      gtk_widget_set_no_show_all(p->content_scroller, !expanded);
      gtk_widget_set_visible(p->content_scroller, expanded);
      if (expanded) {
         /* Reallocation is essential after an overlay/notebook changed
          * while this scroller was unmapped. GTK3 may otherwise reuse its
          * rolled-up zero-height allocation and paint an empty viewport. */
         gtk_widget_queue_resize(p->content_scroller);
         if (p->body) gtk_widget_queue_resize(p->body);
         gtk_widget_queue_draw(p->content_scroller);
      }
   }
   /* Compact widgets normally keep the header hidden. When rolled up,
    * the face (including its overflow button) disappears, so expose the
    * header overflow to leave a way to roll down again. */
   if (p->compact_menu_button && p->header) {
      gtk_widget_set_no_show_all(p->header, !p->rolled);
      gtk_widget_set_visible(p->header, p->rolled);
   }
   /* The resize grip belongs to the expanded panel only. */
   panel_resize_targets_visibility(p);

   if (p->minimized) {
      gtk_widget_hide(p->frame);
   }
   GtkWidget *roll_icon = gtk_button_get_image(GTK_BUTTON(p->roll));

   if (roll_icon) {
      rr_icon_set(roll_icon, p->rolled ? "rolldown" : "rollup");
   }
   gtk_widget_set_tooltip_text(p->roll, p->rolled ? "Roll down panel" : "Roll up panel");
   if (p->menu) {
      GtkWidget *roll_action = g_object_get_data(G_OBJECT(p->menu), "rr-roll-action");
      if (GTK_IS_BUTTON(roll_action))
         gtk_button_set_label(GTK_BUTTON(roll_action),
                              p->rolled ? "Roll Down" : "Roll Up");
   }
}

void rr_floating_panel_restore(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   p->minimized = FALSE;
   p->saved_hidden = FALSE;
   p->explicitly_hidden = FALSE;
   gtk_widget_set_no_show_all(p->frame, FALSE);

   if (p->restore_tab) {
      gtk_tabs_panel_restore_remove(p->restore_tab);
      p->restore_tab = NULL;
   }
   gtk_widget_show(p->frame);
   dock_reveal_panel(p);
   panel_raise(p);
   panel_chrome(p);
   panel_state_save(p);
   panel_temporary_visibility(p);
   panel_room_visibility(p);
}

static void panel_restore(GtkButton *button, gpointer data) {
   (void)button;
   rr_floating_panel_restore(data);
}

static void panel_minimize(GtkButton *button, gpointer data) {
   (void)button;
   RRFloatPanel *p = data;

   if (p->minimized || !p->minimizable) {
      return;
   }
   panel_state_save(p); /* capture full-size geometry before hiding */
   /* The persistent ID may contain a script-owner namespace; the user's
    * restore tab must use the display title, not that internal identifier. */
   const char *title = p->title ? gtk_label_get_text(GTK_LABEL(p->title)) : NULL;
   p->restore_tab = gtk_tabs_panel_restore_add(p->tabs, title && *title ? title : p->id, G_CALLBACK(panel_restore), p);

   if (!p->restore_tab) {
      return;
   }
   p->minimized = TRUE;
   p->temporarily_hidden = FALSE;
   p->temporary_override = FALSE;
   p->explicitly_hidden = FALSE;
   gtk_widget_set_no_show_all(p->frame, TRUE);
   panel_chrome(p);

   if (p->dock_edge >= 0 && GTK_IS_FIXED(gtk_widget_get_parent(p->frame))) {
      dock_hide_if_empty(gtk_widget_get_parent(p->frame));
   }
   panel_state_save(p);
   panel_view_snapshot(p,panel_active_view);
}

/* First-show-rolled panels have never allocated their content subtree.
 * Do one additional layout pass after the roll click finishes and GTK has
 * remapped the scroller. Never keep an RRFloatPanel pointer in an idle
 * source: a floating window can be destroyed during this dispatch. */
static gboolean panel_unroll_relayout_idle(gpointer data) {
   GtkWidget *frame=GTK_WIDGET(data);
   if(!gtk_widget_in_destruction(frame) && gtk_widget_get_mapped(frame)) {
      GtkWidget *content=g_object_get_data(G_OBJECT(frame),
                                            "rr-panel-unroll-scroller");
      if(GTK_IS_WIDGET(content) && gtk_widget_get_visible(content)) {
         gtk_widget_queue_resize(content);
         GtkWidget *child=gtk_bin_get_child(GTK_BIN(content));
         if(child) gtk_widget_queue_resize(child);
         gtk_widget_queue_resize(frame);
         gtk_widget_queue_draw(content);
      }
   }
   g_object_set_data(G_OBJECT(frame),"rr-panel-unroll-pending",NULL);
   return G_SOURCE_REMOVE;
}
static void panel_unroll_relayout(RRFloatPanel *p) {
   if(!p || !p->frame || !p->content_scroller ||
      g_object_get_data(G_OBJECT(p->frame),"rr-panel-unroll-pending")) return;
   g_object_set_data(G_OBJECT(p->frame),"rr-panel-unroll-scroller",
                     p->content_scroller);
   g_object_set_data(G_OBJECT(p->frame),"rr-panel-unroll-pending",
                     GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,panel_unroll_relayout_idle,
                   g_object_ref(p->frame),(GDestroyNotify)g_object_unref);
}
static void panel_roll(GtkButton *button, gpointer data) {
   (void)button;
   RRFloatPanel *p = data;

   if (p->modal) {
      return;
   }

   if (!p->rolled) {
      /* Preserve the visible titlebar width as well as expanded geometry. A rolled panel only collapses vertically. */
      gint width = gtk_widget_get_allocated_width(p->frame);
      panel_state_save(p);

      if (width > 1) {
         p->saved_width = width;
      }
   }
   p->rolled = !p->rolled;
   /* Chrome visibility must change BEFORE requesting geometry. Otherwise
    * GTK still measures the visible scroller and retains the expanded
    * height even when the frame's height request is cleared. */
   panel_chrome(p);
   gtk_widget_set_size_request(
      p->frame, p->content_sized ? -1 : (p->dock_edge >= 0 && p->dock_width > 0 ? p->dock_width : (p->saved_width > 1 ? p->saved_width : -1)),
      p->content_sized || p->rolled ? -1 : (p->dock_edge >= 0 && p->dock_height > 0 ? p->dock_height : (p->saved_height > 1 ? p->saved_height : -1)));
   gtk_widget_queue_resize(p->frame);

   if (!p->rolled) {
      /* Re-establish layout and stacking *after* the roll click finishes.
       * Immediate overlay reordering can reparent/remap a scrolled tree
       * while GTK is still dispatching the header press. */
      panel_raise_later(p);
      panel_unroll_relayout(p);
      gtk_widget_queue_resize(p->frame);
      gtk_widget_queue_draw(p->frame);
   }
   panel_state_save(p);
   panel_view_snapshot(p,panel_active_view);
}

void rr_floating_panel_hide(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   /* A hidden modal must not retain its GTK grab or full-window scrim.
    * Modal prompts can be hidden without being destroyed. */
   panel_modal_release(p);
   /* An explicit close/hide must not be undone by leaving Status/Log. */
   p->temporarily_hidden = FALSE;
   p->temporary_override = FALSE;
   p->explicitly_hidden = TRUE;
   gtk_widget_set_no_show_all(p->frame, TRUE);
   panel_drag_cancel_tick(p);
   p->dragging = FALSE;

   if (p->restore_tab) {
      gtk_tabs_panel_restore_remove(p->restore_tab);
      p->restore_tab = NULL;
   }
   p->minimized = FALSE;
   panel_state_save(p);
   panel_view_snapshot(p,panel_active_view);
   gtk_widget_hide(p->frame);

   if (active_chat_docks) {
      dock_workspace_refresh(active_chat_docks);
   }

   if (p->dock_edge >= 0 && GTK_IS_FIXED(gtk_widget_get_parent(p->frame))) {
      dock_hide_if_empty(gtk_widget_get_parent(p->frame));
   }
}

static void panel_close(GtkButton *button, gpointer data) {
   (void)button;
   RRFloatPanel *p = data;

   if (p && p->closable) {
      if (p->on_close) {
         p->on_close(p->close_data);
      } else {
         rr_floating_panel_hide(p);
      }
   }
}
/* The first click must NOT open the popover immediately: GtkPopover
 * grabs input on presentation, so the second click otherwise never
 * reaches the menu button. Defer only the single-click menu action until
 * the configured GTK double-click interval has expired. */
#define PANEL_MENU_CLICK_TIMER "rr-panel-menu-click-timer"
#define PANEL_MENU_DOUBLE_DONE "rr-panel-menu-double-done"
static gboolean panel_menu_open_delayed(gpointer data) {
   GtkWidget *button=GTK_WIDGET(data);
   g_object_set_data(G_OBJECT(button),PANEL_MENU_CLICK_TIMER,NULL);
   if(!gtk_widget_in_destruction(button) && gtk_widget_get_mapped(button))
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button),TRUE);
   return G_SOURCE_REMOVE;
}
/* Closing from a mouse press can destroy the widget currently dispatching
 * the event. Hold its frame and resolve the live owner at idle time. */
static gboolean panel_menu_double_close_idle(gpointer data) {
   GtkWidget *frame=GTK_WIDGET(data);
   if(!gtk_widget_in_destruction(frame)) {
      for(GList *it=floating_panels;it;it=it->next) {
         RRFloatPanel *p=it->data;
         if(p && p->frame==frame) {
            panel_close(NULL,p);
            break;
         }
      }
   }
   return G_SOURCE_REMOVE;
}
static gboolean panel_menu_double_press(GtkWidget *widget,
                                        GdkEventButton *event,gpointer data) {
   RRFloatPanel *p=data;
   if(!p || !event || event->button!=GDK_BUTTON_PRIMARY)return FALSE;
   if(event->type!=GDK_BUTTON_PRESS && event->type!=GDK_2BUTTON_PRESS)
      return FALSE;
   /* Swallow the extra PRESS GTK can send alongside 2BUTTON_PRESS;
    * it must not enqueue another single-click popover. */
   if(g_object_get_data(G_OBJECT(widget),PANEL_MENU_DOUBLE_DONE))
      return TRUE;
   guint pending=GPOINTER_TO_UINT(
      g_object_get_data(G_OBJECT(widget),PANEL_MENU_CLICK_TIMER));
   if(pending) {
      g_source_remove(pending);
      g_object_set_data(G_OBJECT(widget),PANEL_MENU_CLICK_TIMER,NULL);
   }
   if(event->type==GDK_2BUTTON_PRESS) {
      g_object_set_data(G_OBJECT(widget),PANEL_MENU_DOUBLE_DONE,
                        GINT_TO_POINTER(1));
      if(p->closable) {
         if(GTK_IS_POPOVER(p->menu))
            gtk_popover_popdown(GTK_POPOVER(p->menu));
         g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,panel_menu_double_close_idle,
            g_object_ref(p->frame),(GDestroyNotify)g_object_unref);
      }
      return TRUE;
   }
   if(!pending) {
      gint delay=400;
      GtkSettings *settings=gtk_widget_get_settings(widget);
      if(settings)
         g_object_get(settings,"gtk-double-click-time",&delay,NULL);
      guint id=g_timeout_add_full(G_PRIORITY_DEFAULT,
         CLAMP(delay,150,1000),panel_menu_open_delayed,
         g_object_ref(widget),(GDestroyNotify)g_object_unref);
      g_object_set_data(G_OBJECT(widget),PANEL_MENU_CLICK_TIMER,
                        GUINT_TO_POINTER(id));
   }
   return TRUE;
}
static gboolean panel_menu_double_release(GtkWidget *widget,
                                          GdkEventButton *event,gpointer data) {
   (void)data;
   if(event && event->button==GDK_BUTTON_PRIMARY &&
      g_object_get_data(G_OBJECT(widget),PANEL_MENU_DOUBLE_DONE)) {
      g_object_set_data(G_OBJECT(widget),PANEL_MENU_DOUBLE_DONE,NULL);
      return TRUE;
   }
   /* PRESS was handled here rather than by GtkButton; let the ordinary
    * release finish without activating GtkMenuButton a second time. */
   return event && event->button==GDK_BUTTON_PRIMARY;
}
static void panel_menu_button_unrealize_cancel(GtkWidget *widget,gpointer unused) {
   (void)unused;
   guint pending=GPOINTER_TO_UINT(
      g_object_get_data(G_OBJECT(widget),PANEL_MENU_CLICK_TIMER));
   if(pending) {
      g_source_remove(pending);
      g_object_set_data(G_OBJECT(widget),PANEL_MENU_CLICK_TIMER,NULL);
   }
}
static void panel_menu_double_click_bind(GtkWidget *button,RRFloatPanel *p) {
   gtk_widget_add_events(button,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK);
   g_signal_connect(button,"button-press-event",
                    G_CALLBACK(panel_menu_double_press),p);
   g_signal_connect(button,"button-release-event",
                    G_CALLBACK(panel_menu_double_release),p);
   g_signal_connect(button,"unrealize",
                    G_CALLBACK(panel_menu_button_unrealize_cancel),NULL);
}

/* A dock is armed by intentionally pushing the panel's unbounded drag
 * position beyond the workspace's hard edge. Do not also require the
 * pointer to be inside the dock viewport: at the top/sides that viewport
 * can be outside the reachable pointer area before the push completes.
 * The visible floating frame remains clamped by panel_drag_position(). */
#define DOCK_PUSH_DISTANCE (panel_config_pixels("ui.gtk.panel.dock-push-distance", 4))
static gint panel_drag_dock_target(RRFloatPanel *p, RRChatDocks *d, gint root_x, gint root_y) {
   if (!d || p->dock_disabled || (panel_hide_reasons & RR_FLOATING_HIDE_TAB) ||
       !gtk_widget_get_mapped(d->root)) return -1;
   /* Already docked panels retain their direct dock-region hit behavior. */
   if (p->dock_edge >= 0) return panel_dock_hit(d, root_x, root_y);
   int x0, y0, x1, y1;
   panel_hard_bounds(p, gtk_widget_get_allocated_width(p->frame),
                     gtk_widget_get_allocated_height(p->frame), &x0, &y0, &x1, &y1);
   int raw_x = p->start_x + (int)(root_x - p->drag_x);
   int raw_y = p->start_y + (int)(root_y - p->drag_y);
   return rr_panel_dock_push_edge(raw_x, raw_y, x0, y0, x1, y1, DOCK_PUSH_DISTANCE);
}

/* GTK margin changes invalidate overlay layout. Process only the latest pointer sample once per frame rather than relayout on every motion event. */
static gboolean panel_drag_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
   (void)widget;
   (void)clock;
   RRFloatPanel *p = data;

   if (!p->dragging) {
      return G_SOURCE_REMOVE;
   }

   if (p->drag_pending) {
      p->drag_pending = FALSE;
      panel_drag_position(p, p->drag_pending_x, p->drag_pending_y);

      if (active_chat_docks && !p->modal && !p->floating_only) {
         gint edge = panel_drag_dock_target(p, active_chat_docks, (gint)p->drag_pending_x, (gint)p->drag_pending_y);
         panel_dock_glow(active_chat_docks, TRUE, edge);
      }
   }

   return G_SOURCE_CONTINUE;
}

static void panel_drag_cancel_tick(RRFloatPanel *p) {
   if (p->drag_tick_id && p->frame) {
      gtk_widget_remove_tick_callback(p->frame, p->drag_tick_id);
      p->drag_tick_id = 0;
   }
   p->drag_pending = FALSE;
}

/* The header event box is also an ancestor of the chrome buttons.
 * Those controls own their button events, not the panel drag controller. */
static gboolean panel_header_control_hit(RRFloatPanel *p, GtkWidget *handle, const GdkEventButton *event) {
   GtkWidget *controls[] = {p->roll, p->menu_button, p->close_button};
   for (guint i = 0; i < G_N_ELEMENTS(controls); i++) {
      GtkWidget *control = controls[i];
      gint x = 0, y = 0;
      if (!control || !gtk_widget_get_visible(control) || !gtk_widget_translate_coordinates(handle, control, (gint)event->x, (gint)event->y, &x, &y)) {
         continue;
      }
      if (x >= 0 && y >= 0 && x < gtk_widget_get_allocated_width(control) && y < gtk_widget_get_allocated_height(control)) {
         return TRUE;
      }
   }
   return FALSE;
}

static gboolean drag_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;

   if (event->type == GDK_BUTTON_PRESS) {
      gtk_widget_set_can_focus(p->frame,TRUE);
      gtk_widget_grab_focus(p->frame);
   }
   if (widget == p->header && panel_header_control_hit(p, widget, event)) {
      return FALSE; /* Let GTK's actual button handle the press. */
   }

   if (event->button == GDK_BUTTON_SECONDARY)
      return panel_context_menu(widget, event, p);
   if (event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }

   /* Title-bar double-click restores a rolled panel and puts it in front. The same drag_press is used by both the normal title handle and the optional
    * clickable VFO title, so this works for every floating panel. Do not start a drag or invoke the title's single-click action. */
   if (event->type == GDK_2BUTTON_PRESS && !p->modal) {
      p->dragging = FALSE;
      panel_drag_cancel_tick(p);
      if (p->rolled) panel_roll(NULL, p);
      panel_raise_later(p);
      return TRUE;
   }

   if (event->type != GDK_BUTTON_PRESS) {
      return TRUE;
   }
   /* Single click focuses; a genuine drag or double-click raises. */

   if (active_chat_docks && !p->modal && !p->floating_only) {
      gtk_style_context_add_class(gtk_widget_get_style_context(p->frame), "rr-dock-drag");
      panel_dock_glow(active_chat_docks, TRUE, -1);
   }
   p->dragging = TRUE;
   p->drag_x = event->x_root;
   p->drag_y = event->y_root;
   p->grab_x = p->grab_y = 0;
   gtk_widget_translate_coordinates(widget, p->frame, (gint)event->x, (gint)event->y, &p->grab_x, &p->grab_y);
   p->start_x = p->dock_edge >= 0 ? p->dock_x : gtk_widget_get_margin_start(p->frame);
   p->start_y = p->dock_edge >= 0 ? p->dock_y : gtk_widget_get_margin_top(p->frame);
   p->snap_disabled = (event->state & GDK_SHIFT_MASK) != 0;
   p->dock_disabled = (event->state & (GDK_MOD1_MASK | GDK_SHIFT_MASK)) != 0;
   p->snapped_x = p->snapped_y = FALSE;
   panel_drag_cancel_tick(p);
   p->drag_tick_id = gtk_widget_add_tick_callback(p->frame, panel_drag_tick, p, NULL);

   return TRUE;
}

static gboolean drag_move(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;

   if (!p->dragging) {
      return FALSE;
   }
   p->snap_disabled = (event->state & GDK_SHIFT_MASK) != 0;
   /* Alt prevents docking but keeps the normal snap guides. */
   p->dock_disabled = (event->state & (GDK_MOD1_MASK | GDK_SHIFT_MASK)) != 0;

   /* Do not undock for incidental motion across a dock's narrow viewport.
    * Require an intentional excursion beyond its edge before reparenting.
    * GTK can lose the button-release event once the title is clipped. */
   if (p->dock_edge >= 0 && active_chat_docks && !panel_dock_contains(active_chat_docks, p->dock_edge, (gint)event->x_root, (gint)event->y_root)) {
      GtkWidget *region = active_chat_docks->region[p->dock_edge];
      GtkWidget *top = gtk_widget_get_toplevel(region);
      GdkWindow *win = gtk_widget_get_window(top);
      gint ox = 0, oy = 0, rx = 0, ry = 0;
      if (win) {
         gdk_window_get_origin(win, &ox, &oy);
      }
      gboolean far_outside = FALSE;
      if (win && gtk_widget_translate_coordinates(region, top, 0, 0, &rx, &ry)) {
         gint px = (gint)event->x_root - ox - rx;
         gint py = (gint)event->y_root - oy - ry;
         far_outside = px < -SNAP_RELEASE || py < -SNAP_RELEASE || px >= gtk_widget_get_allocated_width(region) + SNAP_RELEASE ||
                       py >= gtk_widget_get_allocated_height(region) + SNAP_RELEASE;
      }
      if (far_outside) {
         panel_dock_detach(p, (gint)event->x_root, (gint)event->y_root);
         p->start_x = gtk_widget_get_margin_start(p->frame);
         p->start_y = gtk_widget_get_margin_top(p->frame);
         p->drag_x = event->x_root;
         p->drag_y = event->y_root;
      }
   }
   if (fabs(event->x_root-p->drag_x)>6. || fabs(event->y_root-p->drag_y)>6.)
      panel_raise_later(p);
   p->drag_pending_x = event->x_root;
   p->drag_pending_y = event->y_root;
   p->drag_pending = TRUE;

   return TRUE;
}

static GtkWidget *dock_section_at(RRChatDocks *d, gint edge, gint root_x, gint root_y) {
   for (guint i = 0; i < d->sections[edge]->len; i++) {
      GtkWidget *slot = g_ptr_array_index(d->sections[edge], i);
      GtkWidget *scroll = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
      GtkWidget *top = gtk_widget_get_toplevel(scroll);
      GdkWindow *win = gtk_widget_get_window(top);
      gint ox, oy, x, y;
      if (!win || !gtk_widget_get_mapped(scroll) || !gtk_widget_translate_coordinates(scroll, top, 0, 0, &x, &y)) {
         continue;
      }
      gdk_window_get_origin(win, &ox, &oy);
      if (root_x >= ox + x && root_y >= oy + y && root_x < ox + x + gtk_widget_get_allocated_width(scroll) &&
          root_y < oy + y + gtk_widget_get_allocated_height(scroll)) {
         return slot;
      }
   }
   return d->slot[edge];
}

/* A user drop is relative to where they grabbed the title, not the
 * destination dock's origin or the existing automatic placement pattern. */
static void panel_dock_drop_at(RRFloatPanel *p, RRChatDocks *d, gint edge, gint root_x, gint root_y) {
   if (!p || !d || edge < 0 || edge >= RR_DOCK_COUNT) {
      return;
   }
   GtkWidget *slot = dock_section_at(d, edge, root_x, root_y);
   GtkWidget *top = gtk_widget_get_toplevel(slot);
   GdkWindow *win = gtk_widget_get_window(top);
   gint ox = 0, oy = 0, sx = 0, sy = 0;
   if (win) {
      gdk_window_get_origin(win, &ox, &oy);
   }
   if (!win) {
      return;
   }
   if (!gtk_widget_translate_coordinates(slot, top, 0, 0, &sx, &sy)) {
      /* The target slot may be unmapped when its dock is collapsed.
       * The visible region still provides a reliable destination origin. */
      GtkWidget *region = d->region[edge];
      if (!gtk_widget_translate_coordinates(region, top, 0, 0, &sx, &sy)) {
         return;
      }
      if (edge == RR_DOCK_RIGHT) {
         sx += gtk_widget_get_allocated_width(d->line[edge]);
      } else if (edge == RR_DOCK_BOTTOM) {
         sy += gtk_widget_get_allocated_height(d->line[edge]);
      }
   }
   /* Pointer coordinates refer to the visible dock viewport. Account for
    * its scroll position, but never drop the header outside the viewport:
    * GtkFixed otherwise expands its scrollable surface and the title/bar
    * can disappear above a top dock after dropping. */
   GtkWidget *scroll = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
   GtkAdjustment *hadj = GTK_IS_SCROLLED_WINDOW(scroll) ? gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll)) : NULL;
   GtkAdjustment *vadj = GTK_IS_SCROLLED_WINDOW(scroll) ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)) : NULL;
   gint visible_w = GTK_IS_WIDGET(scroll) ? gtk_widget_get_allocated_width(scroll) : 0;
   gint visible_h = GTK_IS_WIDGET(scroll) ? gtk_widget_get_allocated_height(scroll) : 0;
   gint local_x = root_x - ox - sx - p->grab_x;
   gint local_y = root_y - oy - sy - p->grab_y;
   p->dock_x = MAX(0, local_x + (hadj ? (gint)gtk_adjustment_get_value(hadj) : 0));
   p->dock_y = MAX(0, local_y + (vadj ? (gint)gtk_adjustment_get_value(vadj) : 0));
   if (visible_w > 100) {
      p->dock_x = MIN(p->dock_x, (gint)(hadj ? gtk_adjustment_get_value(hadj) : 0) + visible_w - 100);
   }
   if (visible_h > 60) {
      p->dock_y = MIN(p->dock_y, (gint)(vadj ? gtk_adjustment_get_value(vadj) : 0) + visible_h - 60);
   }
   p->dock_drop_positioned = TRUE;
   panel_dock_attach_slot(p, d, edge, slot);
   /* When the dock is expanded for the first time, GTK can retain a
    * scrolled offset from its prior child. Reveal the dropped header. */
   if (GTK_IS_SCROLLED_WINDOW(scroll)) {
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
      if (v) {
         gtk_adjustment_clamp_page(v, p->dock_y, p->dock_y + 60);
      }
      if (h) {
         gtk_adjustment_clamp_page(h, p->dock_x, p->dock_x + 100);
      }
   }
   char *key = panel_section_key(p, d, edge);
   char *value = g_strdup_printf("%u", GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(slot), "rr-section-id")) - 1);
   rrclient_database_setting_defer(key, value);
   g_free(key);
   g_free(value);
   p->dock_drop_positioned = FALSE;
   panel_dock_coords_save(p);
}

static gboolean drag_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;

   if (event->button != GDK_BUTTON_PRIMARY || !p->dragging) {
      return FALSE;
   }
   p->dragging = FALSE;
   panel_drag_cancel_tick(p);
   p->snap_disabled = (event->state & GDK_SHIFT_MASK) != 0;
   p->dock_disabled = (event->state & (GDK_MOD1_MASK | GDK_SHIFT_MASK)) != 0;
   panel_drag_position(p, event->x_root, event->y_root);
   gint edge = active_chat_docks && !p->modal && !p->floating_only && !p->dock_disabled
                  ? panel_drag_dock_target(p, active_chat_docks, (gint)event->x_root, (gint)event->y_root)
                  : -1;

   if (!p->dock_disabled && p->dock_edge >= 0 && active_chat_docks &&
       panel_dock_contains(active_chat_docks, p->dock_edge, (gint)event->x_root, (gint)event->y_root)) {
      edge = p->dock_edge;
   }

   if (active_chat_docks) {
      panel_dock_glow(active_chat_docks, FALSE, -1);
   }
   gtk_style_context_remove_class(gtk_widget_get_style_context(p->frame), "rr-dock-drag");

   if (p->dock_edge >= 0) {
      if (edge >= 0) {
         if (edge != p->dock_edge || gtk_widget_get_parent(p->frame) != dock_section_at(active_chat_docks, edge, (gint)event->x_root, (gint)event->y_root)) {
            panel_dock_drop_at(p, active_chat_docks, edge, (gint)event->x_root, (gint)event->y_root);
         }
         panel_dock_coords_save(p);
      } else {
         panel_dock_detach(p, (gint)event->x_root, (gint)event->y_root);
         panel_position_save(p, gtk_widget_get_margin_start(p->frame), gtk_widget_get_margin_top(p->frame));
         panel_state_save(p);
      }
   } else if (edge >= 0) {
      panel_dock_drop_at(p, active_chat_docks, edge, (gint)event->x_root, (gint)event->y_root);
   } else {
      panel_position_save(p, gtk_widget_get_margin_start(p->frame), gtk_widget_get_margin_top(p->frame));
      panel_state_save(p);
   }

   if (p->compact_drag_handle) {
      GdkWindow *window = gtk_widget_get_window(p->compact_drag_handle);

      if (window) {
         gdk_window_set_cursor(window, NULL);
      }
   }

   return TRUE;
}

enum { PANEL_RESIZE_LEFT = 1, PANEL_RESIZE_RIGHT = 2, PANEL_RESIZE_TOP = 4, PANEL_RESIZE_BOTTOM = 8 };

/* Eight invisible input-only overlays, layered above panel content.  This
 * keeps interactive children functional except for the narrow edge hit area.
 * Coordinates are relative to the frame's current parent (overlay or dock). */
static gboolean panel_resize_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRFloatPanel *p = data;
   if (!p->resizable || p->rolled || p->minimized || event->button != GDK_BUTTON_PRIMARY || event->type != GDK_BUTTON_PRESS) {
      return FALSE;
   }
   p->resize_edges = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "rr-resize-edges"));
   if (!p->resize_edges) {
      return FALSE;
   }
   /* Dragging a border switches auto-fit to persistent manual geometry. */
   if (p->content_sized && p->resize_from_content) {
      gint w = gtk_widget_get_allocated_width(p->frame);
      gint h = gtk_widget_get_allocated_height(p->frame);
      rr_floating_panel_set_dimensions(p, CLAMP(w, 60, 4096), CLAMP(h, 60, 4096));
      char *key = g_strdup_printf("ui.panel.shrinkwrap.%s", p->id);
      rrclient_database_setting_set(key, "false");
      g_free(key);
   }
   p->resizing = TRUE;
   /* Keep the active resize handle as the GTK event target while its
    * geometry changes under the pointer (notably on AF waterfalls). */
   gtk_grab_add(widget);
   p->snapped_x = p->snapped_y = FALSE;
   p->resize_x = event->x_root;
   p->resize_y = event->y_root;
   p->resize_width = gtk_widget_get_allocated_width(p->frame);
   p->resize_height = gtk_widget_get_allocated_height(p->frame);
   p->resize_start_x = p->dock_edge >= 0 ? p->dock_x : gtk_widget_get_margin_start(p->frame);
   p->resize_start_y = p->dock_edge >= 0 ? p->dock_y : gtk_widget_get_margin_top(p->frame);
   p->resize_dock_extent = p->resize_leaf_extent = p->resize_region_extent = 0;
   if (p->dock_edge >= 0) {
      GtkWidget *slot = gtk_widget_get_parent(p->frame);
      RRChatDocks *d = g_object_get_data(G_OBJECT(slot), "rr-docks");
      GtkWidget *scroll = g_object_get_data(G_OBJECT(slot), "rr-section-scroll");
      if (d && scroll) {
         gint edge = p->dock_edge;
         gboolean horizontal = edge < 2;
         p->resize_dock_extent = d->extent[edge];
         p->resize_leaf_extent = horizontal ? gtk_widget_get_allocated_width(scroll) : gtk_widget_get_allocated_height(scroll);
         p->resize_region_extent = horizontal ? gtk_widget_get_allocated_width(d->region[edge]) : gtk_widget_get_allocated_height(d->region[edge]);
      }
   }
   panel_raise_later(p);
   return TRUE;
}

/* Magnetic guides for a dragged resize edge. Only align to another panel
 * when their projections overlap; never snap to unrelated distant widgets.
 * The viewport is the boundary, not the potentially oversized GtkFixed. */
static gint panel_resize_snap(RRFloatPanel *p, GtkWidget *area, gint raw, gint other_start, gint other_size, gboolean horizontal, gint boundary) {
   gboolean *engaged = horizontal ? &p->snapped_x : &p->snapped_y;
   gint *anchor = horizontal ? &p->snap_x : &p->snap_y;
   if (p->snap_disabled) {
      *engaged = FALSE;
      return raw;
   }
   if (*engaged && abs(raw - *anchor) <= SNAP_RELEASE) {
      return *anchor;
   }
   *engaged = FALSE;
   gint closest = SNAP_DISTANCE + 1, target = raw;
   gint guides[] = {0, boundary};
   for (guint i = 0; i < G_N_ELEMENTS(guides); i++) {
      gint delta = abs(raw - guides[i]);
      if (delta < closest) {
         closest = delta;
         target = guides[i];
      }
   }
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *q = it->data;
      if (q == p || !q->frame || gtk_widget_get_parent(q->frame) != area || !gtk_widget_get_visible(q->frame) || q->minimized) {
         continue;
      }
      gint cross = horizontal ? (q->dock_edge >= 0 ? q->dock_y : gtk_widget_get_margin_top(q->frame))
                              : (q->dock_edge >= 0 ? q->dock_x : gtk_widget_get_margin_start(q->frame));
      gint cross_size = horizontal ? gtk_widget_get_allocated_height(q->frame) : gtk_widget_get_allocated_width(q->frame);
      if (other_start >= cross + cross_size || cross >= other_start + other_size) {
         continue;
      }
      gint edge = horizontal ? (q->dock_edge >= 0 ? q->dock_x : gtk_widget_get_margin_start(q->frame))
                             : (q->dock_edge >= 0 ? q->dock_y : gtk_widget_get_margin_top(q->frame));
      gint size = horizontal ? gtk_widget_get_allocated_width(q->frame) : gtk_widget_get_allocated_height(q->frame);
      gint candidates[] = {edge, edge + size};
      for (guint i = 0; i < G_N_ELEMENTS(candidates); i++) {
         gint delta = abs(raw - candidates[i]);
         if (delta < closest) {
            closest = delta;
            target = candidates[i];
         }
      }
   }
   if (closest <= SNAP_DISTANCE) {
      *anchor = target;
      *engaged = TRUE;
      return target;
   }
   return raw;
}

static gboolean panel_resize_to(RRFloatPanel *p, double x_root, double y_root, gboolean disable_snap) {
   if (!p || !p->resizing || !p->frame) {
      return FALSE;
   }
   GtkWidget *area = p->dock_edge >= 0 ? gtk_widget_get_parent(p->frame) : GTK_WIDGET(p->overlay);
   if (!area) {
      return FALSE;
   }
   gint area_w = gtk_widget_get_allocated_width(area);
   gint area_h = gtk_widget_get_allocated_height(area);
   RRChatDocks *dock = NULL;
   GtkWidget *leaf = NULL;
   if (p->dock_edge >= 0) {
      dock = g_object_get_data(G_OBJECT(area), "rr-docks");
      leaf = g_object_get_data(G_OBJECT(area), "rr-section-scroll");
      if (leaf) {
         area_w = gtk_widget_get_allocated_width(leaf);
         area_h = gtk_widget_get_allocated_height(leaf);
      }
   } else {
      area_w -= GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->overlay), "rr-panel-right-inset"));
   }
   area_w = MAX(1, area_w);
   area_h = MAX(1, area_h);
   gint min_w = p->dock_edge >= 0 ? 90 : panel_minimum_width(p);
   gint min_h = p->dock_edge >= 0 ? 48 : 90;
   gint x = p->resize_start_x, y = p->resize_start_y;
   gint w = p->resize_width, h = p->resize_height;
   gint dx = (gint)(x_root - p->resize_x), dy = (gint)(y_root - p->resize_y);
   /* Shift bypasses magnetic alignment without affecting the size limits. */
   p->snap_disabled = disable_snap;
   if (p->resize_edges & PANEL_RESIZE_LEFT) {
      w = CLAMP(p->resize_width - dx, min_w, MAX(min_w, p->resize_width + p->resize_start_x));
      x = p->resize_start_x + p->resize_width - w;
   } else if (p->resize_edges & PANEL_RESIZE_RIGHT) {
      w = CLAMP(p->resize_width + dx, min_w, MAX(min_w, area_w - p->resize_start_x - 8));
   }
   if (p->resize_edges & PANEL_RESIZE_TOP) {
      h = CLAMP(p->resize_height - dy, min_h, MAX(min_h, p->resize_height + p->resize_start_y));
      y = p->resize_start_y + p->resize_height - h;
   } else if (p->resize_edges & PANEL_RESIZE_BOTTOM) {
      h = CLAMP(p->resize_height + dy, min_h, MAX(min_h, area_h - p->resize_start_y - 8));
   }
   if (p->resize_edges & (PANEL_RESIZE_LEFT | PANEL_RESIZE_RIGHT)) {
      gint edge = panel_resize_snap(p, area, (p->resize_edges & PANEL_RESIZE_LEFT) ? x : x + w, y, h, TRUE, area_w);
      if (p->resize_edges & PANEL_RESIZE_LEFT) {
         gint right = x + w;
         x = CLAMP(edge, 0, right - min_w);
         w = right - x;
      } else {
         w = CLAMP(edge - x, min_w, MAX(min_w, area_w - x));
      }
   }
   if (p->resize_edges & (PANEL_RESIZE_TOP | PANEL_RESIZE_BOTTOM)) {
      gint edge = panel_resize_snap(p, area, (p->resize_edges & PANEL_RESIZE_TOP) ? y : y + h, x, w, FALSE, area_h);
      if (p->resize_edges & PANEL_RESIZE_TOP) {
         gint bottom = y + h;
         y = CLAMP(edge, 0, bottom - min_h);
         h = bottom - y;
      } else {
         h = CLAMP(edge - y, min_h, MAX(min_h, area_h - y));
      }
   }
   /* The inward-facing edge of a docked widget may pull its entire
    * containing dock wider/taller. Compute from the press geometry, not
    * the changing allocation, so repeated motion/release is idempotent.
    * A split leaf gets a proportional share of the enlarged region. */
   if (dock && leaf && p->resize_leaf_extent > 0 && p->resize_region_extent > 0) {
      gint edge = p->dock_edge;
      gboolean horizontal = edge < 2;
      gboolean reverse = edge == RR_DOCK_RIGHT || edge == RR_DOCK_BOTTOM;
      guint inward = edge == RR_DOCK_LEFT    ? PANEL_RESIZE_RIGHT
                     : edge == RR_DOCK_RIGHT ? PANEL_RESIZE_LEFT
                     : edge == RR_DOCK_TOP   ? PANEL_RESIZE_BOTTOM
                                             : PANEL_RESIZE_TOP;
      if (p->resize_edges & inward) {
         gint start = horizontal ? p->resize_start_x : p->resize_start_y;
         gint initial = horizontal ? p->resize_width : p->resize_height;
         gint minimum = horizontal ? min_w : min_h;
         gint delta = horizontal ? dx : dy;
         gint wanted = MAX(minimum, initial + (reverse ? -delta : delta));
         gint needed = reverse ? MAX(0, wanted - initial - start) : MAX(0, start + wanted + 4 - p->resize_leaf_extent);
         gint opposite = edge ^ 1;
         gint total = horizontal ? gtk_widget_get_allocated_width(dock->root) : gtk_widget_get_allocated_height(dock->root);
         gint other = dock->collapsed[opposite] ? 12 : dock->extent[opposite];
         gint center = horizontal ? MIN(120, total / 2) : MIN(100, total / 2);
         gint limit = MAX(p->resize_dock_extent, MIN(1400, total - center - other));
         gint growth = (gint)(((gint64)needed * p->resize_region_extent + p->resize_leaf_extent - 1) / p->resize_leaf_extent);
         gint extent = MIN(limit, p->resize_dock_extent + growth);
         gint available_growth = (gint)(((gint64)(extent - p->resize_dock_extent) * p->resize_leaf_extent) / p->resize_region_extent);
         if (dock->extent[edge] != extent) {
            dock->extent[edge] = extent;
            gtk_widget_queue_resize(dock->root);
         }
         if (needed || extent != p->resize_dock_extent || reverse) {
            gint size = MIN(wanted, reverse ? initial + start + available_growth : MAX(minimum, p->resize_leaf_extent + available_growth - start - 4));
            gint pos = reverse ? MAX(0, start + initial - size) : start;
            if (horizontal) {
               x = pos;
               w = size;
            } else {
               y = pos;
               h = size;
            }
         }
      }
   }
   gtk_widget_set_size_request(p->frame, w, h);
   if (p->dock_edge >= 0 && GTK_IS_FIXED(area)) {
      if (x != p->dock_x || y != p->dock_y) {
         gtk_fixed_move(GTK_FIXED(area), p->frame, x, y);
      }
      p->dock_x = x;
      p->dock_y = y;
   } else {
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);
   }
   return TRUE;
}

static gboolean panel_resize_release(GtkWidget *widget, GdkEventButton *event, gpointer data);

static gboolean panel_resize_move(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   RRFloatPanel *p = data;
   if (!p->resizing) {
      return FALSE;
   }
   /* If GTK missed the button release, finish the resize instead of
    * leaving the next pointer motion permanently resizing this panel. */
   if (!(event->state & GDK_BUTTON1_MASK)) {
      GdkEventButton release = {0};
      release.button = GDK_BUTTON_PRIMARY;
      release.x_root = event->x_root;
      release.y_root = event->y_root;
      release.state = event->state;
      return panel_resize_release(widget, &release, data);
   }
   return panel_resize_to(p, event->x_root, event->y_root, (event->state & GDK_SHIFT_MASK) != 0);
}

static gboolean panel_resize_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   RRFloatPanel *p = data;
   if (!p->resizing || event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   panel_resize_to(p, event->x_root, event->y_root, (event->state & GDK_SHIFT_MASK) != 0);
   p->resizing = FALSE;
   if (gtk_widget_has_grab(widget)) {
      gtk_grab_remove(widget);
   }
   /* A deliberate manual resize supersedes the monitor-restore cap. */
   if (p->dock_edge < 0) {
      p->max_restored_percent = 0;
   }
   gint w = -1, h = -1;
   gtk_widget_get_size_request(p->frame, &w, &h);
   if (p->dock_edge >= 0) {
      p->dock_width = w;
      p->dock_height = h;
      panel_dock_size_save(p);
      panel_dock_coords_save(p);
      GtkWidget *slot = gtk_widget_get_parent(p->frame);
      RRChatDocks *d = g_object_get_data(G_OBJECT(slot), "rr-docks");
      if (d && p->resize_dock_extent && d->extent[p->dock_edge] != p->resize_dock_extent) {
         char *key = dock_extent_key(d, p->dock_edge, d->width_bucket ? d->width_bucket : 2);
         char *value = g_strdup_printf("%d", d->extent[p->dock_edge]);
         rrclient_database_setting_defer(key, value);
         g_free(value);
         g_free(key);
      }
   } else {
      panel_position_save(p, gtk_widget_get_margin_start(p->frame), gtk_widget_get_margin_top(p->frame));
      panel_state_save(p);
   }
   return TRUE;
}

static gboolean panel_resize_cursor_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
   (void)widget;
   /* Invisible GtkEventBox uses an input-only event window. The widget's
    * normal GdkWindow may be shared with the whole panel: changing that
    * cursor would incorrectly affect all of its contents. */
   if (!event->window) {
      return FALSE;
   }
   GdkCursor *cursor = gdk_cursor_new_from_name(gdk_window_get_display(event->window), data);
   if (cursor) {
      gdk_window_set_cursor(event->window, cursor);
      g_object_unref(cursor);
   }
   return FALSE;
}

static gboolean panel_resize_cursor_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
   (void)widget;
   (void)data;
   if (event->window) {
      gdk_window_set_cursor(event->window, NULL);
   }
   return FALSE;
}

static void panel_resize_targets_create(RRFloatPanel *p, GtkOverlay *overlay) {
   const struct {
      guint edges;
      GtkAlign horizontal, vertical;
      gint width, height;
      const char *cursor;
   } targets[] = {{PANEL_RESIZE_LEFT, GTK_ALIGN_START, GTK_ALIGN_FILL, 7, -1, "w-resize"},
                  {PANEL_RESIZE_RIGHT, GTK_ALIGN_END, GTK_ALIGN_FILL, 7, -1, "e-resize"},
                  {PANEL_RESIZE_TOP, GTK_ALIGN_FILL, GTK_ALIGN_START, -1, 7, "n-resize"},
                  {PANEL_RESIZE_BOTTOM, GTK_ALIGN_FILL, GTK_ALIGN_END, -1, 7, "s-resize"},
                  {PANEL_RESIZE_LEFT | PANEL_RESIZE_TOP, GTK_ALIGN_START, GTK_ALIGN_START, 12, 12, "nw-resize"},
                  {PANEL_RESIZE_RIGHT | PANEL_RESIZE_TOP, GTK_ALIGN_END, GTK_ALIGN_START, 12, 12, "ne-resize"},
                  {PANEL_RESIZE_LEFT | PANEL_RESIZE_BOTTOM, GTK_ALIGN_START, GTK_ALIGN_END, 12, 12, "sw-resize"},
                  {PANEL_RESIZE_RIGHT | PANEL_RESIZE_BOTTOM, GTK_ALIGN_END, GTK_ALIGN_END, 12, 12, "se-resize"}};
   for (guint i = 0; i < G_N_ELEMENTS(targets); i++) {
      GtkWidget *hit = gtk_event_box_new();
      gtk_event_box_set_visible_window(GTK_EVENT_BOX(hit), FALSE);
      gtk_event_box_set_above_child(GTK_EVENT_BOX(hit), TRUE);
      gtk_widget_set_halign(hit, targets[i].horizontal);
      gtk_widget_set_valign(hit, targets[i].vertical);
      gtk_widget_set_size_request(hit, targets[i].width, targets[i].height);
      gtk_widget_add_events(hit, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
      g_object_set_data(G_OBJECT(hit), "rr-resize-edges", GUINT_TO_POINTER(targets[i].edges));
      g_signal_connect(hit, "button-press-event", G_CALLBACK(panel_resize_press), p);
      g_signal_connect(hit, "motion-notify-event", G_CALLBACK(panel_resize_move), p);
      g_signal_connect(hit, "button-release-event", G_CALLBACK(panel_resize_release), p);
      g_signal_connect(hit, "enter-notify-event", G_CALLBACK(panel_resize_cursor_enter), (gpointer)targets[i].cursor);
      g_signal_connect(hit, "leave-notify-event", G_CALLBACK(panel_resize_cursor_leave), NULL);
      gtk_overlay_add_overlay(overlay, hit);
      gtk_overlay_set_overlay_pass_through(overlay, hit, FALSE);
      gtk_widget_set_no_show_all(hit, TRUE);
      gtk_widget_hide(hit);
      p->resize_targets[i] = hit;
   }
}

static void panel_resize_targets_visibility(RRFloatPanel *p) {
   gboolean visible = p->resizable && !p->rolled && !p->minimized && !p->maximized;
   for (guint i = 0; i < G_N_ELEMENTS(p->resize_targets); i++) {
      if (p->resize_targets[i]) {
         gtk_widget_set_visible(p->resize_targets[i], visible);
      }
   }
}

static RRFloatPanel *panel_new_internal(GtkOverlay *overlay, GtkNotebook *tabs, const char *id, const char *title, gboolean native_surface) {
   if (!GTK_IS_OVERLAY(overlay) || !GTK_IS_NOTEBOOK(tabs) || !id || !*id) {
      return NULL;
   }
   RRFloatPanel *p = g_new0(RRFloatPanel, 1);
   p->overlay = overlay;
   p->home_overlay = overlay;
   p->tabs = tabs;
   p->id = g_strdup(id);
   char *visibility_key=panel_visibility_mode_key(id);
   char *visibility_mode=rrclient_database_setting_get(visibility_key);
   p->all_views=visibility_mode && !strcmp(visibility_mode,"all");
   g_free(visibility_mode);g_free(visibility_key);
   p->dock_edge = -1;
   char *dock_key = g_strdup_printf("ui.panel.dock.%s", id);
   char *stored_edge = rrclient_database_setting_get(dock_key);

   if (!g_strcmp0(stored_edge, "left")) {
      p->dock_edge = RR_DOCK_LEFT;
   } else if (!g_strcmp0(stored_edge, "right")) {
      p->dock_edge = RR_DOCK_RIGHT;
   } else if (!g_strcmp0(stored_edge, "top")) {
      p->dock_edge = RR_DOCK_TOP;
   } else if (!g_strcmp0(stored_edge, "bottom")) {
      p->dock_edge = RR_DOCK_BOTTOM;
   }
   g_free(stored_edge);
   g_free(dock_key);
   p->dock_width = p->dock_height = -1;
   char *size_key = g_strdup_printf("ui.panel.dock.size.%s", id);
   char *dock_size = rrclient_database_setting_get(size_key);

   if (dock_size && sscanf(dock_size, "%d,%d", &p->dock_width, &p->dock_height) != 2) {
      p->dock_width = p->dock_height = -1;
   }
   g_free(dock_size);
   g_free(size_key);
   char *position_key = g_strdup_printf("ui.panel.dock.position.%s", id);
   char *position = rrclient_database_setting_get(position_key);

   if (position) {
      sscanf(position, "%d,%d", &p->dock_x, &p->dock_y);
   }
   g_free(position);
   g_free(position_key);
   floating_panels = g_list_prepend(floating_panels, p);
   char *stack_key = g_strdup_printf("ui.panel.stack.%s", id);
   char *stack_value = rrclient_database_setting_get(stack_key);
   /* A legacy panel has no z-order yet. Preserve stable construction
    * order beneath panels explicitly raised by the operator. */
   p->stack_rank = stack_value && *stack_value ?
                   g_ascii_strtoll(stack_value, NULL, 10) : 0;
   latest_stack_rank = MAX(latest_stack_rank, p->stack_rank);
   g_free(stack_value);
   g_free(stack_key);
   p->closable = TRUE;
   p->minimizable = TRUE;
   p->opacity = 100;
   rrclient_window_state_t stored = {0};

   /* Ephemeral connecting dialogs must not inherit previous sign-on geometry,
    * minimized/hidden state or zoom from a reused sequential panel ID. */
   if (!g_str_has_prefix(id, "connecting-") && rrclient_database_window_load(id, &stored)) {
      /* A saved location is always authoritative, including (12,12). Automatic non-overlap placement is only for unsaved panels. */
      p->loaded_state = TRUE;
      p->saved_width = CLAMP(stored.width, 0, 8192);
      p->saved_height = CLAMP(stored.height, 0, 8192);
      p->zoom = CLAMP(stored.zoom, -100, 100);
      p->opacity = CLAMP(stored.opacity, 30, 100);
      p->rolled = stored.rolled;
      p->saved_minimized = stored.minimized;
      p->saved_hidden = stored.hidden;
      p->explicitly_hidden = stored.hidden;
      p->pinned = stored.pinned;
      p->property_mask = stored.flag_mask & RR_WINDOW_FLAG_ALL;
      p->property_values = stored.flag_values & RR_WINDOW_FLAG_ALL;
      panel_position_save(p, stored.x, stored.y);
      p->float_x = stored.x;
      p->float_y = stored.y;
   }
   p->scrim = gtk_event_box_new();
   /* The scrim must never be revealed by a parent gtk_widget_show_all(). A non-modal scrim covers the notebook and silently eats tab clicks. */
   gtk_widget_set_no_show_all(p->scrim, TRUE);
   gtk_widget_set_halign(p->scrim, GTK_ALIGN_FILL);
   gtk_widget_set_valign(p->scrim, GTK_ALIGN_FILL);
   gtk_widget_set_hexpand(p->scrim, TRUE);
   gtk_widget_set_vexpand(p->scrim, TRUE);
   gtk_widget_add_events(p->scrim, GDK_BUTTON_PRESS_MASK);
   GtkCssProvider *scrim_css = gtk_css_provider_new();
   /* The scrim draw handler clips out the modal faceplate. */
   gtk_css_provider_load_from_data(scrim_css, ".rr-modal-scrim { background-color: transparent; }", -1, NULL);
   gtk_style_context_add_class(gtk_widget_get_style_context(p->scrim), "rr-modal-scrim");
   gtk_style_context_add_provider(gtk_widget_get_style_context(p->scrim), GTK_STYLE_PROVIDER(scrim_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(scrim_css);
   g_signal_connect(p->scrim, "draw", G_CALLBACK(panel_scrim_draw), p);
   g_signal_connect(p->scrim, "button-press-event", G_CALLBACK(panel_scrim_press), p);
   gtk_overlay_add_overlay(overlay, p->scrim);
   gtk_widget_hide(p->scrim);
   p->frame = gtk_frame_new(NULL);
   g_object_set_data(G_OBJECT(p->frame), "rr-live-panel-geometry", GINT_TO_POINTER(1));
   gtk_widget_set_no_show_all(p->frame, p->explicitly_hidden);
   /* Chat tab destruction may destroy a dock child before its panel owner. */
   g_object_add_weak_pointer(G_OBJECT(p->frame), (gpointer *)&p->frame);
   gtk_widget_set_opacity(p->frame, p->opacity / 100.0);
   gtk_frame_set_shadow_type(GTK_FRAME(p->frame), GTK_SHADOW_NONE);
   /* The scaler paints the content into an offscreen surface. Give its
    * native enclosing frame a real visible outline too, independent of
    * the offscreen face/theme border color. */
   GtkCssProvider *outer_css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(outer_css,
      ".rr-floating-panel { border: 1px solid alpha(@theme_fg_color, 0.65); border-radius: 4px; background-color: @theme_bg_color; }",
      -1, NULL);
   gtk_style_context_add_provider(gtk_widget_get_style_context(p->frame),
      GTK_STYLE_PROVIDER(outer_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(outer_css);
   /* The visible panel face is INSIDE RRScaleBin, including its border
    * and padding. The positioning frame itself contributes no chrome. */
   gtk_style_context_add_class(gtk_widget_get_style_context(p->frame), "rr-floating-panel");
   gtk_widget_set_halign(p->frame, GTK_ALIGN_START);
   gtk_widget_set_valign(p->frame, GTK_ALIGN_START);
   gtk_widget_set_margin_start(p->frame, 12);
   gtk_widget_set_margin_top(p->frame, 12);
   gtk_overlay_add_overlay(overlay, p->frame);
   panel_keep_app_toolbar_above(overlay);
   p->overlay_allocate_handler = g_signal_connect(overlay, "size-allocate", G_CALLBACK(panel_overlay_allocation), p);
   g_signal_connect(p->frame, "size-allocate", G_CALLBACK(panel_initial_allocation), p);
   g_signal_connect(p->frame, "size-allocate", G_CALLBACK(panel_scrim_modal_moved), p);
   /* Capture clicks from all descendants, including sliders, buttons, lists and scrolled content. A bubbling frame handler misses consumed events. */
   GtkGesture *raise_gesture = gtk_gesture_multi_press_new(p->frame);
   gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(raise_gesture), 0);
   gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(raise_gesture), GTK_PHASE_CAPTURE);
   g_signal_connect(raise_gesture, "pressed", G_CALLBACK(panel_raise_gesture), p);
   g_object_set_data_full(G_OBJECT(p->frame), "rr-panel-raise-gesture", raise_gesture, g_object_unref);
   g_signal_connect(p->frame, "key-press-event", G_CALLBACK(panel_modal_key), p);
   gtk_widget_add_events(p->frame, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(p->frame, "button-press-event", G_CALLBACK(panel_context_menu), p);
   /* The resize grip floats over the content instead of reserving a dedicated row below it. Keep the overlay inside the panel frame. */
   GtkWidget *panel_overlay = gtk_overlay_new();
   p->face_overlay=panel_overlay;
   GtkCssProvider *face_css = gtk_css_provider_new();
   gtk_widget_set_name(panel_overlay, "rr-scaled-panel-face");
   /* The face must be opaque at 100% panel opacity. Transparency is
    * controlled exclusively by the per-panel opacity setting, not by
    * an additional alpha factor on the background. */
   gtk_css_provider_load_from_data(face_css,
      "#rr-scaled-panel-face { background-color: @theme_bg_color; border: 1px solid alpha(@theme_fg_color, 0.45); border-radius: 3px; padding: 2px; }"
      "#rr-scaled-panel-face.rr-panel-solid-face { background-color: @theme_bg_color; }",
      -1, NULL);
   if (!strcmp(id, "rig-vfo"))
      gtk_style_context_add_class(gtk_widget_get_style_context(panel_overlay), "rr-panel-solid-face");
   gtk_style_context_add_provider(gtk_widget_get_style_context(panel_overlay),
      GTK_STYLE_PROVIDER(face_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(face_css);
   GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
   p->panel_layout_box = panel;
   gtk_container_add(GTK_CONTAINER(panel_overlay), panel);
   /* GtkGLArea cannot create a context inside GDK_WINDOW_OFFSCREEN.
    * Keep GL-capable panels on the normal GDK window hierarchy, even at
    * non-default zoom. Their zoom changes panel geometry, not a Cairo
    * transform of the child widgets. Other panels retain RRScaleBin. */
   GtkWidget *face = panel_overlay;
   if (!native_surface) {
      p->panel_scale_wrapper = rr_scale_container_new(panel_overlay);
      face = p->panel_scale_wrapper;
   }
   gtk_widget_set_hexpand(face, TRUE);
   gtk_widget_set_vexpand(face, TRUE);
   gtk_container_add(GTK_CONTAINER(p->frame), face);
   GtkWidget *handle = gtk_event_box_new();
   GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   p->header = handle;
   /* Header styling must follow GTK at runtime: Dark/Light changes are
    * common while a panel is docked, floated or rolled up. Keep its title
    * and overflow control high-contrast without hard-coded dark chrome. */
   static gsize title_css_installed=0;
   if(g_once_init_enter(&title_css_installed)) {
      GtkCssProvider *title_css=gtk_css_provider_new();
      gtk_css_provider_load_from_data(title_css,
         ".rr-floating-panel-titlebar { background-color:shade(@theme_bg_color,0.94);"
         " color:@theme_fg_color;"
         " border-bottom:1px solid alpha(@theme_fg_color,0.20);"
         " border-radius:3px 3px 0 0; }"
         ".rr-floating-panel-titlebar label,"
         ".rr-floating-panel-titlebar button { color:@theme_fg_color; }",
         -1,NULL);
      GdkScreen *screen=gtk_widget_get_screen(p->frame);
      if(!screen)screen=gdk_screen_get_default();
      if(screen)
         gtk_style_context_add_provider_for_screen(screen,
            GTK_STYLE_PROVIDER(title_css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
      g_object_unref(title_css);
      g_once_init_leave(&title_css_installed,1);
   }
   gtk_style_context_add_class(gtk_widget_get_style_context(handle),
                               "rr-floating-panel-titlebar");
   gtk_container_add(GTK_CONTAINER(handle), header);
   p->header_scale_wrapper = handle; /* unscaled child of the single panel transform */
   gtk_box_pack_start(GTK_BOX(panel), handle, FALSE, FALSE, 0);
   gtk_widget_add_events(handle, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
   g_signal_connect(handle, "button-press-event", G_CALLBACK(drag_press), p);
   g_signal_connect(handle, "motion-notify-event", G_CALLBACK(drag_move), p);
   g_signal_connect(handle, "button-release-event", G_CALLBACK(drag_release), p);
   gtk_widget_set_tooltip_text(handle, "Drag to move panel; hold Shift to disable snapping");
   /* Roll-up, Close and Minimize live in the overflow menu so
    * small widget headers have room for their titles and controls. */
   p->roll = rr_icon_button("rollup");
   g_signal_connect(p->roll, "clicked", G_CALLBACK(panel_roll), p);
   gtk_widget_set_tooltip_text(p->roll, "Roll up panel");
   /* GtkMenuButton owns the popover toggle. Reparenting a GtkPopover
    * during a GtkButton::clicked handler made this menu fail to open. */
   GtkWidget *menu_button = gtk_menu_button_new();
   p->menu_button = menu_button;
   panel_menu_double_click_bind(menu_button,p);
   p->close_button = rr_icon_button("close");
   g_signal_connect(p->close_button, "clicked", G_CALLBACK(panel_close), p);
   gtk_widget_set_tooltip_text(p->close_button, "Close panel");
   gtk_button_set_image(GTK_BUTTON(menu_button), rr_icon_new("menu"));
   gtk_button_set_relief(GTK_BUTTON(menu_button), GTK_RELIEF_NONE);
   /* The overflow button is the only visible header control; all other
    * window actions remain available in its menu. */
   GtkCssProvider *chrome_css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(chrome_css, ".rr-panel-chrome-button { padding: 0 2px; min-height: 0; min-width: 0; }", -1, NULL);
   GtkWidget *chrome_buttons[] = {p->roll, menu_button, p->close_button};

   for (size_t i = 0; i < G_N_ELEMENTS(chrome_buttons); i++) {
      GtkWidget *button = chrome_buttons[i];
      GtkWidget *glyph = gtk_button_get_image(GTK_BUTTON(button));

      if (GTK_IS_IMAGE(glyph)) {
         gtk_image_set_pixel_size(GTK_IMAGE(glyph), 12);
      }
      gtk_widget_set_size_request(button, 18, 18);
      GtkStyleContext *style = gtk_widget_get_style_context(button);
      gtk_style_context_add_class(style, "rr-panel-chrome-button");
      gtk_style_context_add_provider(style, GTK_STYLE_PROVIDER(chrome_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   }

   g_object_unref(chrome_css);
   gtk_widget_set_tooltip_text(menu_button,
      "Panel settings; double-click to close/hide");
   gtk_box_pack_end(GTK_BOX(header), menu_button, FALSE, FALSE, 0);
   /* Keep the legacy roll widget available internally, but never show it. */
   gtk_widget_set_no_show_all(p->roll, TRUE);
   /* Keep settings alive across dock/undock; the map/unmap handlers
    * attach the popover to the button only within a valid toplevel. */
   p->menu = g_object_ref_sink(gtk_popover_new(NULL));
   g_signal_connect(menu_button, "map", G_CALLBACK(panel_menu_button_map), p);
   g_signal_connect(menu_button, "unmap", G_CALLBACK(panel_menu_button_unmap), p);
   GtkWidget *settings = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
   gtk_container_set_border_width(GTK_CONTAINER(settings), 10);
   gtk_container_add(GTK_CONTAINER(p->menu), settings);
   GtkWidget *label = gtk_label_new("Zoom");
   gtk_widget_set_halign(label, GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(settings), label, FALSE, FALSE, 0);
   GtkWidget *zoom = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -100, 100, 5);
   gtk_range_set_value(GTK_RANGE(zoom), p->zoom);
   gtk_widget_set_tooltip_text(zoom, native_surface ?
      "Resize the native-rendered panel; controls remain at native scale" :
      "0 = 100% normal size; -100 = minimum (10%); +100 = 200%");
   gtk_scale_set_value_pos(GTK_SCALE(zoom), GTK_POS_RIGHT);
   gtk_widget_set_size_request(zoom, 170, -1);
   gtk_box_pack_start(GTK_BOX(settings), zoom, FALSE, FALSE, 0);
   g_signal_connect(zoom, "value-changed", G_CALLBACK(panel_zoom_changed), p);
   p->script_zoom_scale = zoom;
   GtkWidget *zoom_reset = gtk_button_new_with_label("Reset zoom (100%)");
   gtk_button_set_relief(GTK_BUTTON(zoom_reset), GTK_RELIEF_NONE);
   gtk_box_pack_start(GTK_BOX(settings), zoom_reset, FALSE, FALSE, 0);
   g_signal_connect(zoom_reset, "clicked", G_CALLBACK(panel_zoom_reset), zoom);
   label = gtk_label_new("Opacity");
   gtk_widget_set_halign(label, GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(settings), label, FALSE, FALSE, 0);
   GtkWidget *opacity = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 30, 100, 5);
   gtk_range_set_value(GTK_RANGE(opacity), p->opacity);
   gtk_scale_set_value_pos(GTK_SCALE(opacity), GTK_POS_RIGHT);
   gtk_box_pack_start(GTK_BOX(settings), opacity, FALSE, FALSE, 0);
   g_signal_connect(opacity, "value-changed", G_CALLBACK(panel_opacity_changed), p);
   p->script_opacity_scale = opacity;
   p->menu_on_top = gtk_check_button_new_with_label("Always on Top");
   gtk_widget_set_tooltip_text(p->menu_on_top, "Keep this panel above other non-modal floating panels in RustyRig");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_on_top), p->pinned);
   g_signal_connect(p->menu_on_top, "toggled", G_CALLBACK(panel_on_top_changed), p);
   gtk_box_pack_start(GTK_BOX(settings), p->menu_on_top, FALSE, FALSE, 0);
   if (!p->modal) {
      GtkWidget *send = gtk_menu_button_new();
      gtk_button_set_label(GTK_BUTTON(send), "Send to ▸");
      gtk_button_set_relief(GTK_BUTTON(send), GTK_RELIEF_NONE);
      GtkWidget *destinations = gtk_menu_new();
      gtk_menu_button_set_popup(GTK_MENU_BUTTON(send), destinations);
      g_signal_connect(destinations, "show", G_CALLBACK(panel_send_menu_show), p);
      gtk_box_pack_start(GTK_BOX(settings), send, FALSE, FALSE, 0);
      GtkWidget *visibility=gtk_menu_button_new();
      gtk_button_set_label(GTK_BUTTON(visibility),"Visibility ▸");
      gtk_button_set_relief(GTK_BUTTON(visibility),GTK_RELIEF_NONE);
      GtkWidget *visibility_popover=gtk_popover_new(visibility);
      gtk_popover_set_position(GTK_POPOVER(visibility_popover),GTK_POS_BOTTOM);
      GtkWidget *visibility_list=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
      gtk_container_set_border_width(GTK_CONTAINER(visibility_list),8);
      gtk_container_add(GTK_CONTAINER(visibility_popover),visibility_list);
      gtk_menu_button_set_popover(GTK_MENU_BUTTON(visibility),visibility_popover);
      g_signal_connect(visibility_popover,"show",
         G_CALLBACK(panel_visibility_menu_show),p);
      g_signal_connect(visibility_popover,"closed",
         G_CALLBACK(panel_visibility_popover_closed),p);
      gtk_box_pack_start(GTK_BOX(settings),visibility,FALSE,FALSE,0);
      GtkWidget *stack=gtk_menu_button_new();
      gtk_button_set_label(GTK_BUTTON(stack),"Stacking ▸");
      gtk_button_set_relief(GTK_BUTTON(stack),GTK_RELIEF_NONE);
      gtk_menu_button_set_popup(GTK_MENU_BUTTON(stack),panel_stack_menu(p));
      gtk_box_pack_start(GTK_BOX(settings),stack,FALSE,FALSE,0);
   }
   /* Keep Bring to Front under Stacking only; the separate button was
    * a duplicate of the same action in this panel menu. */
   panel_menu_add_action(p, settings, p->rolled ? "Roll Down" : "Roll Up", "roll");
   GList *roll_controls = gtk_container_get_children(GTK_CONTAINER(settings));
   g_object_set_data(G_OBJECT(p->menu), "rr-roll-action",
                     g_list_last(roll_controls)->data);
   g_list_free(roll_controls);
   /* Also available in right-click chrome; registered only for panels
    * with a genuine graph element, never for unrelated utility dialogs. */
   panel_menu_add_action(p, settings, "Show in graph", "show-graph");
   GList *graph_controls=gtk_container_get_children(GTK_CONTAINER(settings));
   p->menu_show_graph=g_list_last(graph_controls)->data;
   g_list_free(graph_controls);
   gtk_widget_set_no_show_all(p->menu_show_graph,TRUE);
   gtk_widget_hide(p->menu_show_graph);
   panel_menu_add_action(p, settings, "Reset panel size", "reset-size");
   p->menu_maximize = gtk_button_new_with_label("Maximize");
   gtk_button_set_relief(GTK_BUTTON(p->menu_maximize), GTK_RELIEF_NONE);
   g_object_set_data(G_OBJECT(p->menu_maximize), "rr-action", (gpointer) "maximize");
   g_signal_connect(p->menu_maximize, "clicked", G_CALLBACK(panel_menu_action), p);
   gtk_box_pack_start(GTK_BOX(settings), p->menu_maximize, FALSE, FALSE, 0);
   gtk_widget_set_no_show_all(p->menu_maximize, TRUE);
   gtk_widget_hide(p->menu_maximize);
   p->menu_shrinkwrap = gtk_check_button_new_with_label("Shrinkwrap to contents");
   gtk_widget_set_tooltip_text(p->menu_shrinkwrap, "Follow the natural size of visible controls as they are added, removed or resized");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_shrinkwrap), p->content_sized);
   p->shrinkwrap_toggled_handler = g_signal_connect(p->menu_shrinkwrap, "toggled", G_CALLBACK(panel_shrinkwrap_changed), p);
   gtk_box_pack_start(GTK_BOX(settings), p->menu_shrinkwrap, FALSE, FALSE, 0);
   p->menu_minimize = gtk_button_new_with_label("Minimize to tabs");
   gtk_button_set_relief(GTK_BUTTON(p->menu_minimize), GTK_RELIEF_NONE);
   g_object_set_data(G_OBJECT(p->menu_minimize), "rr-action", (gpointer) "minimize");
   g_signal_connect(p->menu_minimize, "clicked", G_CALLBACK(panel_menu_action), p);
   gtk_box_pack_start(GTK_BOX(settings), p->menu_minimize, FALSE, FALSE, 0);
   p->menu_close = gtk_button_new_with_label("Close panel");
   gtk_button_set_relief(GTK_BUTTON(p->menu_close), GTK_RELIEF_NONE);
   g_object_set_data(G_OBJECT(p->menu_close), "rr-action", (gpointer) "close");
   g_signal_connect(p->menu_close, "clicked", G_CALLBACK(panel_menu_action), p);
   gtk_box_pack_start(GTK_BOX(settings), p->menu_close, FALSE, FALSE, 0);
   /* This popover is deliberately detached while the panel is constructed.
    * gtk_widget_show_all(p->frame) does not traverse it, and GtkMenuButton
    * only shows the popover shell when toggled. Show its contents explicitly. */
   gtk_widget_show_all(settings);
   p->title = gtk_label_new(title ? title : id);

   if (!strcmp(id, "rig-vfo")) {
      /* A long rig/room name must not dictate the width of the VFO panel. */
      gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_END);
      gtk_label_set_width_chars(GTK_LABEL(p->title), 1);
      gtk_label_set_max_width_chars(GTK_LABEL(p->title), 17);
   }

   if (!strcmp(id, "RX Audio Routing")) {
      gtk_widget_set_margin_start(p->title, 8);
   }
   p->title_hit = gtk_event_box_new();
   gtk_container_add(GTK_CONTAINER(p->title_hit), p->title);
   gtk_box_pack_start(GTK_BOX(header), p->title_hit, TRUE, TRUE, 0);
   p->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
   p->scale_wrapper = p->body; /* native children are scaled as a complete subtree */
   /* A manually resized panel gives its content the additional space;
    * GTK controls capable of expanding or wrapping can reflow naturally. */
   gtk_widget_set_hexpand(p->scale_wrapper, TRUE);
   gtk_widget_set_vexpand(p->scale_wrapper, TRUE);
   /* The title/header always stays outside the scrollable region. Unlike
    * gtk_widget_set_size_request, GtkScrolledWindow provides an actual
    * size boundary when content reports a huge natural requisition. */
   p->content_scroller = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->content_scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   /* Keep an unsized new panel usable without inheriting the child widget's
    * unbounded natural size (e.g. a newly created RF waterfall). */
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(p->content_scroller), 160);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->content_scroller), 80);
   gtk_widget_set_hexpand(p->content_scroller, TRUE);
   gtk_widget_set_vexpand(p->content_scroller, TRUE);
   gtk_container_add(GTK_CONTAINER(p->content_scroller), p->scale_wrapper);
   gtk_box_pack_start(GTK_BOX(panel), p->content_scroller, TRUE, TRUE, 0);
   /* Content is populated by the caller after panel construction; apply saved zoom when the panel is actually shown, not to an empty body. */
   /* Invisible edge/corner hit targets provide resize from every side.
    * No resize glyph or extra border graphics are drawn. */
   panel_resize_targets_create(p, GTK_OVERLAY(panel_overlay));
   gtk_widget_show_all(p->frame);
   gtk_widget_hide(p->frame);
   /* Restore saved stacking without treating construction as an operator
    * request to raise this panel above its previously frontmost peers. */
   panel_stack_restore(p);

   return p;
}

RRFloatPanel *rr_floating_panel_new(GtkOverlay *overlay, GtkNotebook *tabs, const char *id, const char *title) {
   return panel_new_internal(overlay, tabs, id, title, FALSE);
}
RRFloatPanel *rr_floating_panel_new_native(GtkOverlay *overlay, GtkNotebook *tabs, const char *id, const char *title) {
   return panel_new_internal(overlay, tabs, id, title, TRUE);
}

/* Stable-ID panel lookup; no GtkWidget or RRFloatPanel pointer crosses the
 * scripting boundary. All calls happen on the GTK owner thread. */
static RRFloatPanel *script_panel_by_id(const char *id) {
   if (!id || !*id) {
      return NULL;
   }
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;
      if (p && p->id && !strcmp(id, p->id)) {
         return p;
      }
   }
   return NULL;
}
gboolean rr_floating_panel_capabilities(const char *id, unsigned *enabled) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || !enabled) {
      return FALSE;
   }
   *enabled = panel_property_bits(p);
   return TRUE;
}
gboolean rr_floating_panel_apply_capabilities(const char *id, unsigned mask, unsigned values) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || p->modal) {
      return FALSE;
   }
   unsigned cleared = p->property_mask & ~(mask & RR_WINDOW_FLAG_ALL);
   /* Window-state editor saves the authoritative copy before reaching here.
    * Avoid a synchronous panel geometry/resize callback overwriting it. */
   gboolean restoring = p->restoring_state;
   p->restoring_state = TRUE;
   if (cleared && p->property_baseline_valid) {
      p->property_mask = cleared;
      p->property_values = p->property_baseline;
      panel_property_overrides(p);
   }
   p->property_mask = mask & RR_WINDOW_FLAG_ALL;
   p->property_values = values & RR_WINDOW_FLAG_ALL;
   panel_property_overrides(p);
   p->restoring_state = restoring;
   panel_resize_targets_visibility(p);
   gtk_widget_queue_resize(p->frame);
   return TRUE;
}
static const char *script_location(const RRFloatPanel *p) {
   switch (p->dock_edge) {
      case RR_DOCK_LEFT:
         return "W";
      case RR_DOCK_RIGHT:
         return "E";
      case RR_DOCK_TOP:
         return "N";
      case RR_DOCK_BOTTOM:
         return "S";
      default:
         return "M";
   }
}
static gint script_edge(const char *location) {
   if (!location || strlen(location) != 1) {
      return -2;
   }
   switch (g_ascii_toupper(*location)) {
      case 'W':
         return RR_DOCK_LEFT;
      case 'E':
         return RR_DOCK_RIGHT;
      case 'N':
         return RR_DOCK_TOP;
      case 'S':
         return RR_DOCK_BOTTOM;
      case 'M':
         return -1;
      default:
         return -2;
   }
}
void rr_floating_panel_foreach(RRFloatPanelVisitor visit, gpointer user) {
   if (!visit) {
      return;
   }
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;
      if (!p || p->modal || !p->frame || !p->id) {
         continue;
      }
      gboolean visible = !p->explicitly_hidden && !p->minimized && rr_floating_panel_visible_in_view(p->id) && gtk_widget_get_visible(p->frame);
      /* Temporarily masked panels remain logically visible in the manager. */
      if (p->temporarily_hidden && !p->explicitly_hidden && !p->minimized && rr_floating_panel_visible_in_view(p->id)) {
         visible = TRUE;
      }
      visit(p->id, p->title ? gtk_label_get_text(GTK_LABEL(p->title)) : p->id, visible, script_location(p), user);
   }
}
void rr_floating_panel_set_visible_in_page(const char *id, gboolean visible,
                                            GtkWidget *page) {
   RRFloatPanel *panel=script_panel_by_id(id);
   if(!panel || panel->modal || !GTK_IS_WIDGET(page) ||
      !GTK_IS_NOTEBOOK(panel->tabs) ||
      gtk_notebook_page_num(panel->tabs,page)<0)return;
   /* Always update the tab that owned the click, never a later selection.
    * Preserve All tabs as the default for other views. */
   char *view=panel_view_name(page);
   char *key=panel_view_pref_named(id,view);
   rrclient_database_setting_set(key,visible?"true":"false");
   panel_view_remember(view);
   g_free(key);g_free(view);
   GtkWidget *current=gtk_notebook_get_nth_page(panel->tabs,
      gtk_notebook_get_current_page(panel->tabs));
   if(current!=page)return;
   if(visible) {
      if(panel->explicitly_hidden || panel->minimized)
         rr_floating_panel_present(panel);
      else {
         panel_temporary_visibility(panel);
         panel_room_visibility(panel);
      }
   } else {
      /* A tab-local hide does not turn into a global close/minimize. */
      panel->temporary_override=FALSE;
      panel_temporary_visibility(panel);
      panel_room_visibility(panel);
   }
}
void rr_floating_panel_set_visible_in_view(const char *id, gboolean visible) {
   RRFloatPanel *panel=script_panel_by_id(id);
   if(!panel || !GTK_IS_NOTEBOOK(panel->tabs))return;
   GtkWidget *page=gtk_notebook_get_nth_page(panel->tabs,
      gtk_notebook_get_current_page(panel->tabs));
   if(page)rr_floating_panel_set_visible_in_page(id,visible,page);
}
void rr_floating_panels_show_in_page(const char *const *ids,
                                     gsize count, gboolean only_here,
                                     GtkWidget *page) {
   if(!ids || !count || !GTK_IS_WIDGET(page))return;
   /* Do not resolve the tab again when the modal dialog closes. The user
    * may have switched pages while it was open, and the current page may
    * no longer be the one that initiated this operation. */
   for(gsize i=0;i<count;i++) {
      RRFloatPanel *p=script_panel_by_id(ids[i]);
      if(!p || p->modal || !GTK_IS_NOTEBOOK(p->tabs) ||
         gtk_notebook_page_num(p->tabs,page)<0)
         continue; /* A closed tab must not become some unrelated view. */
      char *view=panel_view_name(page);
      panel_view_remember(view);
      if(only_here) {
         panel_visibility_mode(p,FALSE);
         panel_visibility_set_known(p,FALSE);
      }
      char *key=panel_view_pref_named(p->id,view);
      rrclient_database_setting_set(key,"true");
      g_free(key);
      const gboolean active=gtk_notebook_get_nth_page(p->tabs,
         gtk_notebook_get_current_page(p->tabs))==page;
      g_free(view);
      /* Apply in the originating tab only. If it is no longer selected,
       * preserve the membership change for when the tab is revisited,
       * without presenting the panel over the user's new active tab. */
      if(active) {
         rr_floating_panel_present(p);
         panel_visibility_refresh(p);
      }
   }
}
void rr_floating_panels_show_in_current_view(const char *const *ids,
                                              gsize count, gboolean only_here) {
   if(!ids || !count)return;
   for(gsize i=0;i<count;i++) {
      RRFloatPanel *p=script_panel_by_id(ids[i]);
      if(!p || p->modal || !GTK_IS_NOTEBOOK(p->tabs))continue;
      GtkWidget *page=gtk_notebook_get_nth_page(p->tabs,
         gtk_notebook_get_current_page(p->tabs));
      if(page)rr_floating_panels_show_in_page(&ids[i],1,only_here,page);
   }
}
gboolean rr_floating_panel_visible_named(const char *id) {
   RRFloatPanel *p = script_panel_by_id(id);
   return p && !p->explicitly_hidden && !p->minimized && rr_floating_panel_visible_in_view(id) && (gtk_widget_get_visible(p->frame) || p->temporarily_hidden);
}
gboolean rr_floating_panel_rolled_named(const char *id) {
   RRFloatPanel *p = script_panel_by_id(id);
   return p && !p->modal && p->rolled;
}

gboolean rr_floating_panel_reveal_named(const char *id) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || p->modal) {
      return FALSE;
   }
   rr_floating_panel_set_visible_in_view(id, TRUE);
   rr_floating_panel_present(p);
   if (p->rolled) {
      panel_roll(NULL, p);
   }
   return TRUE;
}

gboolean rr_floating_panel_set_visible_named(const char *id, gboolean visible) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || p->modal) {
      return FALSE;
   }
   if (visible) {
      rr_floating_panel_present(p);
   } else {
      rr_floating_panel_hide(p);
   }
   return TRUE;
}
gboolean rr_floating_panel_find_match(const char *pattern, const char *location, char **id, char **title, char **where) {
   if (id) {
      *id = NULL;
   }
   if (title) {
      *title = NULL;
   }
   if (where) {
      *where = NULL;
   }
   if (!pattern || !*pattern) {
      return FALSE;
   }
   gint edge = -3;
   if (location && *location && strcmp(location, "*")) {
      edge = script_edge(location);
      if (edge == -2) {
         return FALSE;
      }
   }
   /* Exact ID lookup takes priority over title-regexp search. */
   RRFloatPanel *exact = script_panel_by_id(pattern);
   GRegex *regex = NULL;
   if (!exact) {
      GError *error = NULL;
      regex = g_regex_new(pattern, G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, &error);
      if (!regex) {
         Log(LOG_WARN, "scripting", "Invalid panel title regex '%s': %s", pattern, error ? error->message : "unknown regex error");
         g_clear_error(&error);
         return FALSE;
      }
   }
   RRFloatPanel *found = NULL;
   for (GList *it = floating_panels; it; it = it->next) {
      RRFloatPanel *p = it->data;
      if (!p || p->modal || !p->frame) {
         continue;
      }
      if (edge != -3 && p->dock_edge != edge) {
         continue;
      }
      const char *text = p->title && GTK_IS_LABEL(p->title) ? gtk_label_get_text(GTK_LABEL(p->title)) : p->id;
      if (exact ? (exact == p) : g_regex_match(regex, text ? text : "", 0, NULL)) {
         found = p;
         break;
      }
   }
   if (regex) {
      g_regex_unref(regex);
   }
   if (!found) {
      return FALSE;
   }
   if (id) {
      *id = g_strdup(found->id);
   }
   if (title) {
      *title = g_strdup(found->title ? gtk_label_get_text(GTK_LABEL(found->title)) : found->id);
   }
   if (where) {
      *where = g_strdup(script_location(found));
   }
   return TRUE;
}
gboolean rr_floating_panel_stack_named(const char *id,const char *action) {
   if(!id || !*id) return FALSE;
   for(GList *it=floating_panels;it;it=it->next) {
      RRFloatPanel *p=it->data;
      if(p && !g_strcmp0(p->id,id)) return panel_stack(p,action);
   }
   return FALSE;
}

gboolean rr_floating_panel_move_named(const char *id, const char *location, gint x, gint y) {
   RRFloatPanel *p = script_panel_by_id(id);
   /* T is a top-center floating placement based on the actual overlay.
    * Unlike raw coordinates it works after a window resize or DPI change. */
   if (location && !g_ascii_strcasecmp(location, "T")) {
      if (!p || p->modal || x != -1 || y != -1) {
         return FALSE;
      }
      rr_floating_panel_present(p);
      GtkRequisition minimum, natural;
      gtk_widget_get_preferred_size(p->frame, &minimum, &natural);
      gint width = gtk_widget_get_allocated_width(p->frame);
      gint height = gtk_widget_get_allocated_height(p->frame);
      if (width <= 1) {
         width = MAX(1, natural.width);
      }
      if (height <= 1) {
         height = MAX(1, natural.height);
      }
      gint overlay_width = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
      if (overlay_width <= 1) {
         return FALSE;
      }
      gint min_x, min_y, max_x, max_y;
      panel_bounds(p, width, height, &min_x, &min_y, &max_x, &max_y);
      gint centered_x = CLAMP((overlay_width - width) / 2, min_x, max_x);
      /* Moving from a dock must return to the main overlay first.
       * Present again after detaching so this panel is raised above peers. */
      if (!rr_floating_panel_move_named(id, "M", centered_x, min_y)) {
         return FALSE;
      }
      rr_floating_panel_present(p);
      return TRUE;
   }
   gint edge = script_edge(location);
   if (!p || p->modal || edge == -2 || (p->floating_only && edge >= 0) || x < -1 || y < -1 || (x == -1) != (y == -1)) {
      return FALSE;
   }
   if (edge >= 0 && (!active_chat_docks || p->room_hidden)) {
      return FALSE;
   }
   if (x == -1) {
      /* Reuse the most recently saved coordinates for this destination type. */
      x = edge < 0 ? p->float_x : p->dock_x;
      y = edge < 0 ? p->float_y : p->dock_y;
   }
   if (edge == -1) {
      if (p->dock_edge >= 0) {
         panel_dock_detach(p, -1, -1);
      }
      p->float_x = x;
      p->float_y = y;
      gtk_widget_set_margin_start(p->frame, x);
      gtk_widget_set_margin_top(p->frame, y);
      panel_position_save(p, x, y);
      p->initial_positioned = TRUE;
      panel_state_save(p);
   } else {
      p->dock_x = x;
      p->dock_y = y;
      p->dock_drop_positioned = TRUE;
      if (p->dock_edge >= 0 && p->dock_edge != edge) {
         panel_dock_detach(p, -1, -1);
      }
      panel_dock_attach(p, active_chat_docks, edge);
      GtkWidget *slot = active_chat_docks->slot[edge];
      if (gtk_widget_get_parent(p->frame) == slot) {
         gtk_fixed_move(GTK_FIXED(slot), p->frame, x, y);
         p->dock_edge = edge;
         panel_dock_coords_save(p);
         panel_dock_save(p);
         dock_workspace_refresh(active_chat_docks);
      } else {
         return FALSE;
      }
      p->dock_drop_positioned = FALSE;
   }
   return TRUE;
}
gboolean rr_floating_panel_zoom_named(const char *id, gint percent) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || p->modal || percent < 10 || percent > 200) {
      return FALSE;
   }
   if (!GTK_IS_RANGE(p->script_zoom_scale)) {
      return FALSE;
   }
   gtk_range_set_value(GTK_RANGE(p->script_zoom_scale), percent - 100);
   return TRUE;
}
gboolean rr_floating_panel_opacity_named(const char *id, gint percent) {
   RRFloatPanel *p = script_panel_by_id(id);
   if (!p || p->modal || percent < 30 || percent > 100) {
      return FALSE;
   }
   if (!GTK_IS_RANGE(p->script_opacity_scale)) {
      return FALSE;
   }
   gtk_range_set_value(GTK_RANGE(p->script_opacity_scale), percent);
   return TRUE;
}

void rr_floating_panel_set_title(RRFloatPanel *p, const char *title) {
   if (p && p->title) {
      const char *label=title ? title : p->id;
      if (g_strcmp0(gtk_label_get_text(GTK_LABEL(p->title)), label)) {
         gtk_label_set_text(GTK_LABEL(p->title), label);
      }
      /* Compact VFO headers ellipsize long site/room identifiers. Keep
       * their full text accessible without allocating extra width. */
      if (!strcmp(p->id,"rig-vfo"))
         gtk_widget_set_tooltip_text(p->title, label);
   }
}

/* Title clicks and drags share the same surface. Start a normal panel drag on press, and activate the title only on release without movement. */
static gboolean panel_title_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRFloatPanel *p = data;

   if (event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }

   if (event->type == GDK_2BUTTON_PRESS) {
      p->title_moved = TRUE; /* suppress VFO single-click callback */

      return drag_press(widget, event, p);
   }
   gtk_widget_set_can_focus(p->frame,TRUE);
   gtk_widget_grab_focus(p->frame);
   p->title_press_time = event->time;
   p->title_moved = FALSE;

   return drag_press(widget, event, p);
}

static gboolean panel_title_move(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
   RRFloatPanel *p = data;

   if (!p->dragging) {
      return FALSE;
   }

   if (fabs(event->x_root - p->drag_x) >= 6.0 || fabs(event->y_root - p->drag_y) >= 6.0) {
      p->title_moved = TRUE;
   }

   /* A brief press belongs to VFO selection. Hold before moving the floating panel so ordinary clicks cannot accidentally reposition it. */
   if ((guint32)(event->time - p->title_press_time) < 220) {
      return TRUE;
   }

   return drag_move(widget, event, p);
}

static gboolean panel_title_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   RRFloatPanel *p = data;
   gboolean click = event->button == GDK_BUTTON_PRIMARY && !p->title_moved && p->dragging && (guint32)(event->time - p->title_press_time) < 220 &&
                    fabs(event->x_root - p->drag_x) < 6.0 && fabs(event->y_root - p->drag_y) < 6.0;
   drag_release(widget, event, p);

   if (click && p->title_click_callback) {
      gboolean (*callback)(GtkWidget *, GdkEventButton *, gpointer) = (gboolean (*)(GtkWidget *, GdkEventButton *, gpointer))p->title_click_callback;
      callback(widget, event, p->title_click_data);
   }

   return TRUE;
}

void rr_floating_panel_set_title_click(RRFloatPanel *p, GCallback callback, gpointer data) {
   if (!p || !p->title_hit || !callback) {
      return;
   }
   p->title_click_callback = callback;
   p->title_click_data = data;
   gtk_widget_set_name(p->title_hit, "rr-vfo-panel-chooser");
   /* Use GTK's theme border color rather than the much brighter text color. A thin outline and subtle hover fill identify the clickable title. */
   GtkCssProvider *chooser_css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(chooser_css,
                                   "#rr-vfo-panel-chooser { border: 1px solid @borders; border-radius: 3px; } "
                                   "#rr-vfo-panel-chooser:hover { background-color: alpha(currentColor, 0.08); }",
                                   -1, NULL);
   gtk_style_context_add_provider(gtk_widget_get_style_context(p->title_hit), GTK_STYLE_PROVIDER(chooser_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(chooser_css);
   gtk_widget_add_events(p->title_hit, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
   gtk_widget_set_tooltip_text(p->title_hit, "Click to choose VFO; drag to move panel; hold Shift to disable snapping");
   g_signal_connect(p->title_hit, "button-press-event", G_CALLBACK(panel_title_press), p);
   g_signal_connect(p->title_hit, "motion-notify-event", G_CALLBACK(panel_title_move), p);
   g_signal_connect(p->title_hit, "button-release-event", G_CALLBACK(panel_title_release), p);
}

GtkWidget *rr_floating_panel_body(RRFloatPanel *p) {
   return p ? p->body : NULL;
}

GtkWidget *rr_floating_panel_widget(RRFloatPanel *p) {
   return p ? p->frame : NULL;
}

gboolean rr_floating_panel_is_minimized(const RRFloatPanel *p) {
   return p && p->minimized;
}

void rr_floating_panel_set_initial_position(RRFloatPanel *p, gint x, gint y) {
   /* Used as a fallback when a legacy saved compact position overlaps. */
   if (!p || p->ever_shown) {
      return;
   }
   p->initial_position_requested = TRUE;
   p->initial_x = MAX(0, x);
   p->initial_y = MAX(0, y);
   p->initial_centered = FALSE;
}

void rr_floating_panel_set_initial_bottom_right(RRFloatPanel *p, gint right_gap, gint bottom_gap) {
   if (!p || p->ever_shown || p->loaded_state) {
      return;
   }
   p->initial_position_requested = TRUE;
   p->initial_bottom_right = TRUE;
   p->initial_x = MAX(0, right_gap);
   p->initial_y = MAX(0, bottom_gap);
   p->initial_centered = FALSE;
}
void rr_floating_panel_set_initial_centered(RRFloatPanel *p, gboolean centered) {
   if (!p) {
      return;
   }
   p->initial_centered = centered && (!p->loaded_state || p->modal);
   p->initial_positioned = FALSE;
   p->initial_center_pending = p->initial_centered;
}
void rr_floating_panel_center_on_next_show(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   /* A picker is intentionally centered on each opening. Unlike the usual
    * initial-placement hint, saved window coordinates do not override it.
    * Final allocation re-centers after size constraints/reflow. */
   p->initial_centered = TRUE;
   p->initial_positioned = FALSE;
   p->initial_center_pending = TRUE;
}

/* The baseline is the behavior chosen by the panel implementation
 * before any user override. An unset bit always means this baseline, so
 * restoring Default is not the same as forcing Off. */
static unsigned panel_property_bits(const RRFloatPanel *p) {
   return (p->resizable ? RR_WINDOW_FLAG_RESIZABLE : 0u) | (p->closable ? RR_WINDOW_FLAG_CLOSABLE : 0u) | (p->minimizable ? RR_WINDOW_FLAG_MINIMIZABLE : 0u) |
          (p->floating_only ? RR_WINDOW_FLAG_FLOATING : 0u) | (p->content_sized ? RR_WINDOW_FLAG_SHRINKWRAP : 0u) |
          (!p->never_scroll ? RR_WINDOW_FLAG_SCROLLBARS : 0u);
}
/* Apply operator property overrides only after callers have configured
 * their normal capability defaults. A clear mask bit inherits those defaults.
 * Modal state remains owned by dialog control flow, never by this editor. */
static void panel_property_overrides(RRFloatPanel *p) {
   if (!p || !p->property_mask || p->modal) {
      return;
   }
   unsigned mask = p->property_mask, values = p->property_values;
   if (mask & RR_WINDOW_FLAG_FLOATING) {
      if (values & RR_WINDOW_FLAG_FLOATING) {
         rr_floating_panel_set_floating_only(p);
      } else {
         p->floating_only = FALSE;
      }
   }
   if (mask & RR_WINDOW_FLAG_SHRINKWRAP) {
      gboolean want = (values & RR_WINDOW_FLAG_SHRINKWRAP) != 0;
      if (want && !p->content_sized) {
         rr_floating_panel_set_content_sized(p);
      } else if (!want && p->content_sized) {
         gint w = MAX(240, p->saved_width), h = MAX(180, p->saved_height);
         rr_floating_panel_set_dimensions(p, w, h);
      }
   }
   if (mask & RR_WINDOW_FLAG_RESIZABLE) {
      rr_floating_panel_set_resizable(p, (values & RR_WINDOW_FLAG_RESIZABLE) != 0);
   }
   if (mask & RR_WINDOW_FLAG_CLOSABLE) {
      rr_floating_panel_set_closable(p, (values & RR_WINDOW_FLAG_CLOSABLE) != 0);
   }
   if (mask & RR_WINDOW_FLAG_MINIMIZABLE) {
      rr_floating_panel_set_minimizable(p, (values & RR_WINDOW_FLAG_MINIMIZABLE) != 0);
   }
   if (mask & RR_WINDOW_FLAG_SCROLLBARS && p->content_scroller) {
      p->never_scroll = !(values & RR_WINDOW_FLAG_SCROLLBARS);
      /* Content-sized panels choose whether scrollbars are needed at
       * allocation time. Do not let their shrinkwrap setting override the
       * explicit user's Scrollbars flag. */
      if (!p->content_sized || p->never_scroll) {
         gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->content_scroller), p->never_scroll ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC,
                                        p->never_scroll ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC);
      }
   }
}
void rr_floating_panel_show(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   /* The default is content-sized for every non-resizable panel. Apply
    * this before restoring geometry, including panels that never called
    * set_resizable(FALSE) explicitly. */
   if (!p->resizable && !p->content_sized) {
      rr_floating_panel_set_content_sized(p);
   }
   if (!p->property_baseline_valid) {
      p->property_baseline = panel_property_bits(p);
      p->property_baseline_valid = TRUE;
      /* Explicit menu choice wins over ordinary constructor defaults.
       * Modal prompts and no-scroll artwork retain their owner policy. */
      if (!p->modal && !p->never_scroll) {
         char *key = g_strdup_printf("ui.panel.shrinkwrap.%s", p->id);
         char *saved = rrclient_database_setting_get(key);
         if (!g_strcmp0(saved, "true") && !p->content_sized) {
            rr_floating_panel_set_content_sized(p);
         } else if (!g_strcmp0(saved, "false") && p->content_sized) {
            rrclient_window_state_t geometry = {0};
            rrclient_database_window_load(p->id, &geometry);
            rr_floating_panel_set_dimensions(p, CLAMP(geometry.width, 240, 4096),
                                             CLAMP(geometry.height, 160, 4096));
         }
         g_free(saved);
         g_free(key);
      }
   }
   panel_property_overrides(p);
   /* Some utility panels require content-driven geometry even when an old
    * saved preference or capability override requests manual dimensions. */
   if (p->require_shrinkwrap && !p->content_sized)
      rr_floating_panel_set_content_sized(p);
   if (p->minimized) {
      return;
   }
   /* Honor an explicitly hidden saved panel on its first automatic show.
    * Subsequent user-facing show/present requests reopen it normally. */
   if (p->saved_hidden) {
      p->saved_hidden = FALSE;
      p->explicitly_hidden = TRUE;
      gtk_widget_set_no_show_all(p->frame, TRUE);
      gtk_widget_hide(p->frame);
      return;
   }

   if (!p->pinned && !p->floating_only && p->dock_edge >= 0 && active_chat_docks && panel_room_matches(p)) {
      panel_dock_attach(p, active_chat_docks, p->dock_edge);
   }
   /* Explicit reopening wins over close, but not over active temporary suppression; panel_temporary_visibility() reapplies it below. */
   p->explicitly_hidden = FALSE;
   gtk_widget_set_no_show_all(p->frame, FALSE);

   gboolean first_show = !p->ever_shown;
   if (first_show) {
      /* On first show choose the saved layout for this approximate width. */
      panel_layout_sync(p);
      p->restoring_state = TRUE;

      if (!p->content_sized && p->dock_edge < 0 && p->loaded_state && (p->saved_width > 1 || p->saved_height > 1)) {
         int overlay_w = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
         int overlay_h = gtk_widget_get_allocated_height(GTK_WIDGET(p->overlay));
         int max_w = MAX(200, overlay_w - 24), max_h = MAX(120, overlay_h - 24);
         if (p->max_restored_percent && overlay_w >= 320 && overlay_h >= 240) {
            max_w = MIN(max_w, MAX(200, overlay_w * (int)p->max_restored_percent / 100));
            max_h = MIN(max_h, MAX(120, overlay_h * (int)p->max_restored_percent / 100));
         }
         int width = p->saved_width > 1 ? MIN(p->saved_width, max_w) : -1;
         int height = !p->rolled && p->saved_height > 1 ? MIN(p->saved_height, max_h) : -1;
         gtk_widget_set_size_request(p->frame, width, height);
         if (p->max_restored_percent && overlay_w >= 320 && overlay_h >= 240) {
            int x = CLAMP(gtk_widget_get_margin_start(p->frame), 0, MAX(0, overlay_w - MAX(1, width) - 12));
            int y = CLAMP(gtk_widget_get_margin_top(p->frame), 0, MAX(0, overlay_h - MAX(1, height) - 12));
            gtk_widget_set_margin_start(p->frame, x);
            gtk_widget_set_margin_top(p->frame, y);
            panel_position_save(p, x, y);
         }
      }
      p->ever_shown = TRUE;
   }
   gtk_widget_show_all(p->frame);

   /* Children are often added after construction; their natural geometry
    * remains unchanged as the parent is scaled on first presentation. */
   if (p->panel_scale_wrapper)
      rr_scale_container_set_zoom(p->panel_scale_wrapper, MAX(.10, 1.0 + p->zoom / 100.0));

   if (!p->initial_positioned) {
      p->initial_positioned = p->dock_edge >= 0 ? TRUE : panel_place_initial(p);

      if (p->initial_positioned && p->initial_center_pending) {
         gtk_widget_queue_resize(p->frame);
      }
   }
   panel_chrome(p);

   if (p->rolled && !p->content_sized) {
      gtk_widget_set_size_request(p->frame, p->dock_edge >= 0 ? (p->dock_width > 0 ? p->dock_width : -1) : (p->saved_width > 1 ? p->saved_width : -1), -1);
   }
   if (first_show && !p->modal)
      panel_stack_restore(p);
   else
      panel_raise(p);
   if (p->modal) {
      gtk_widget_set_can_focus(p->frame, TRUE);
      gtk_widget_grab_focus(p->frame);
      /* Keep no-show-all active even while shown. Modal scrims must
       * appear only by explicit show, never an ancestor show_all(). */
      gtk_widget_show(p->scrim);
      gtk_overlay_reorder_overlay(p->overlay, p->scrim, -1);
      gtk_overlay_reorder_overlay(p->overlay, p->frame, -1);
      panel_keep_app_toolbar_above(p->overlay);
      /* Ensure the scrim cutout is recalculated after centering/resizing. */
      gtk_widget_queue_draw(p->scrim);
      if (!p->modal_grabbed) {
         gtk_grab_add(p->frame);
         p->modal_grabbed = TRUE;
      }
   }
   p->restoring_state = FALSE;

   if (p->saved_minimized && p->minimizable) {
      p->saved_minimized = FALSE;
      panel_minimize(NULL, p);
   }

   /* The first GTK allocation still needs to center this panel at its final size. Persist only after panel_initial_allocation completes. */
   if (!p->initial_center_pending) {
      panel_state_save(p);
   }
   panel_temporary_visibility(p);
   panel_room_visibility(p);

   if (active_chat_docks) {
      dock_workspace_refresh(active_chat_docks);
   }
}

void rr_floating_panel_present(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   /* This is a direct UI request, unlike an automatic panel refresh. Honor it without clearing Status/Log or manual visibility masks for any unrelated panel.
    */
   p->temporary_override = TRUE;
   p->temporarily_hidden = FALSE;
   rr_floating_panel_restore(p);
   rr_floating_panel_show(p);
}

void rr_floating_panel_destroy(RRFloatPanel *p) {
   if (!p) {
      return;
   }
   panel_drag_cancel_tick(p);
   p->dragging = FALSE;
   panel_modal_release(p);
   /* Every panel adds a separate overlay backdrop; release it with the
    * frame rather than leaving an invisible overlay behind on dismissal. */
   if (p->scrim) {
      gtk_widget_destroy(p->scrim);
      p->scrim = NULL;
   }

   floating_panels = g_list_remove(floating_panels, p);

   if (p->overlay_allocate_handler) {
      g_signal_handler_disconnect(p->overlay, p->overlay_allocate_handler);
      p->overlay_allocate_handler = 0;
   }

   if (p->maximized) {
      rr_floating_panel_toggle_maximize(p);
   }
   if (p->frame && p->ever_shown && p->initial_positioned) {
      panel_state_save(p);

      if (p->dock_edge < 0) {
         panel_position_save(p, gtk_widget_get_margin_start(p->frame), gtk_widget_get_margin_top(p->frame));
      }
   }

   if (p->restore_tab) {
      gtk_tabs_panel_restore_remove(p->restore_tab);
   }

   /* The measurement widget may outlive its panel; never leave a weak pointer targeting freed panel storage. */
   if (p->min_width_widget) {
      g_object_remove_weak_pointer(G_OBJECT(p->min_width_widget), (gpointer *)&p->min_width_widget);
   }
   p->min_width_widget = NULL;

   if (p->frame) {
      GtkWidget *parent = gtk_widget_get_parent(p->frame);
      gboolean docked = p->dock_edge >= 0 && GTK_IS_FIXED(parent);
      g_object_remove_weak_pointer(G_OBJECT(p->frame), (gpointer *)&p->frame);
      gtk_widget_destroy(p->frame);
      p->frame = NULL;

      if (docked) {
         dock_hide_if_empty(parent);
      }
   }
   /* The settings popover has one owner reference independent of the menu
    * button, allowing safe detach/reattach throughout the panel's lifetime. */
   if (p->menu) {
      gtk_widget_destroy(p->menu);
      g_object_unref(p->menu);
      p->menu = NULL;
   }
   g_free(p->chat_room);
   g_free(p->chat_server);
   g_free(p->graph_identity);
   g_free(p->id);
   g_free(p);
}

void rr_floating_panel_default_pinned(RRFloatPanel *p, gboolean pinned) {
   /* Existing saved user preference (including false) always takes priority. */
   if (!p || p->loaded_state) return;
   rr_floating_panel_set_pinned(p, pinned);
}

void rr_floating_panel_set_pinned(RRFloatPanel *p, gboolean pinned) {
   if (!p) {
      return;
   }
   p->pinned = !!pinned;
   /* An in-dock panel cannot be stacked above overlay windows. Detach
    * explicitly pinned panels into the floating overlay before raising. */
   if (p->pinned && p->dock_edge >= 0 && !p->modal)
      panel_dock_detach(p,-1,-1);

   if (p->menu_on_top && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(p->menu_on_top)) != p->pinned) {
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_on_top), p->pinned);
   }
   panel_raise(p);
   panel_state_save(p);
}

void rr_floating_panel_set_minimizable(RRFloatPanel *p, gboolean minimizable) {
   if (!p) {
      return;
   }
   p->minimizable = !!minimizable;

   if (!p->minimizable && p->minimized) {
      rr_floating_panel_restore(p);
   }

   if (p->minimize) {
      gtk_widget_set_no_show_all(p->minimize, !p->minimizable);
      gtk_widget_set_visible(p->minimize, p->minimizable);
   }

   if (p->menu_minimize) {
      gtk_widget_set_no_show_all(p->menu_minimize, !p->minimizable);
      gtk_widget_set_visible(p->menu_minimize, p->minimizable);
   }
}

void rr_floating_panel_set_compact(RRFloatPanel *p, GtkWidget *drag_handle) {
   if (!p || !p->header) {
      return;
   }
   /* Every compact panel keeps its shared settings/Visibility popover.
    * Overlaying a small menu button avoids stealing width from controls
    * such as CV SELECT and keeps the normal panel header hidden. */
   if (!p->compact_menu_button && GTK_IS_OVERLAY(p->face_overlay)) {
      GtkWidget *menu=gtk_menu_button_new();
      p->compact_menu_button=menu;
      gtk_button_set_image(GTK_BUTTON(menu),rr_icon_new("menu"));
      gtk_button_set_relief(GTK_BUTTON(menu),GTK_RELIEF_NONE);
      gtk_widget_set_tooltip_text(menu,
         "Widget settings and visibility; double-click to close/hide");
      gtk_widget_set_halign(menu,GTK_ALIGN_END);
      gtk_widget_set_valign(menu,GTK_ALIGN_START);
      gtk_widget_set_size_request(menu,18,18);
      GtkCssProvider *css=gtk_css_provider_new();
      gtk_css_provider_load_from_data(css,
          ".rr-panel-compact-menu {padding:0 2px;min-width:0;min-height:0;}",
          -1,NULL);
      GtkStyleContext *style=gtk_widget_get_style_context(menu);
      gtk_style_context_add_class(style,"rr-panel-compact-menu");
      gtk_style_context_add_provider(style,GTK_STYLE_PROVIDER(css),
                                     GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
      g_object_unref(css);
      gtk_overlay_add_overlay(GTK_OVERLAY(p->face_overlay),menu);
      panel_menu_double_click_bind(menu,p);
      g_signal_connect(menu,"map",G_CALLBACK(panel_menu_button_map),p);
      g_signal_connect(menu,"unmap",G_CALLBACK(panel_menu_button_unmap),p);
      gtk_widget_show(menu);
   }
   /* no_show_all is essential: other tabs call gtk_widget_show_all() on their parent overlay and must not resurrect compact chrome. */
   gtk_widget_set_no_show_all(p->header, !p->rolled);
   gtk_widget_set_visible(p->header, p->rolled);
   gtk_style_context_add_class(gtk_widget_get_style_context(p->frame), "rr-compact-panel");
   GtkCssProvider *css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(css, ".rr-floating-panel.rr-compact-panel { padding: 2px; border-radius: 3px; }", -1, NULL);
   gtk_style_context_add_provider(gtk_widget_get_style_context(p->frame), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(css);
   p->saved_width = p->saved_height = 0;
   p->last_saved_valid = FALSE;
   gtk_widget_set_size_request(p->frame, -1, -1);

   if (drag_handle) {
      p->compact_drag_handle = drag_handle;
      gtk_widget_add_events(drag_handle, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_BUTTON_RELEASE_MASK);
      g_signal_connect(drag_handle, "button-press-event", G_CALLBACK(drag_press), p);
      g_signal_connect(drag_handle, "motion-notify-event", G_CALLBACK(drag_move), p);
      g_signal_connect(drag_handle, "button-release-event", G_CALLBACK(drag_release), p);
      gtk_widget_set_tooltip_text(drag_handle, "Drag this label to move the control");
   }
}

/* Controls own both dimensions; never restore stale manually sized geometry.
 * Zoom still scales the child hierarchy and its natural request. */
/* Use the existing reserved toolbar/tab-strip metadata, not screen geometry.
 * Maximized geometry remains ephemeral: normal placement is saved before entry. */
static void panel_maximize_apply(RRFloatPanel *p) {
   if (!p || !p->maximized || !p->frame || !GTK_IS_OVERLAY(p->overlay)) {
      return;
   }
   GtkWidget *overlay = GTK_WIDGET(p->overlay);
   gint width = gtk_widget_get_allocated_width(overlay);
   gint height = gtk_widget_get_allocated_height(overlay);
   if (width < 160 || height < 100) {
      return;
   }
   gint top = 0, bottom = height, from, to;
   GtkWidget *upper[] = {g_object_get_data(G_OBJECT(overlay), "rr-panel-upper-reserve"), g_object_get_data(G_OBJECT(overlay), "rr-panel-upper-extra-reserve")};
   for (guint i = 0; i < G_N_ELEMENTS(upper); i++) {
      if (panel_widget_vertical_bounds(p->overlay, upper[i], &from, &to)) {
         top = MAX(top, to);
      }
   }
   GtkWidget *lower = g_object_get_data(G_OBJECT(overlay), "rr-panel-lower-reserve");
   if (panel_widget_vertical_bounds(p->overlay, lower, &from, &to)) {
      bottom = MIN(bottom, from);
   }
   gint right = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(overlay), "rr-panel-right-inset"));
   gint w = MAX(100, width - MAX(0, right));
   gint h = MAX(60, bottom - top);
   if (gtk_widget_get_margin_start(p->frame) != 0) {
      gtk_widget_set_margin_start(p->frame, 0);
   }
   if (gtk_widget_get_margin_top(p->frame) != top) {
      gtk_widget_set_margin_top(p->frame, top);
   }
   gint req_w = -1, req_h = -1;
   gtk_widget_get_size_request(p->frame, &req_w, &req_h);
   if (req_w != w || req_h != h) {
      gtk_widget_set_size_request(p->frame, w, h);
   }
}
void rr_floating_panel_enable_maximize(RRFloatPanel *p, gboolean enabled) {
   if (!p) {
      return;
   }
   if (!enabled && p->maximized) {
      rr_floating_panel_toggle_maximize(p);
   }
   p->maximize_enabled = !!enabled;
   if (p->menu_maximize) {
      gtk_widget_set_no_show_all(p->menu_maximize, !enabled);
      gtk_widget_set_visible(p->menu_maximize, enabled);
   }
}
gboolean rr_floating_panel_is_maximized(const RRFloatPanel *p) {
   return p && p->maximized;
}
void rr_floating_panel_toggle_maximize(RRFloatPanel *p) {
   if (!p || !p->maximize_enabled || !p->frame || p->dock_edge >= 0) {
      return;
   }
   if (!p->maximized) {
      /* Capture the visible normal size and position, including user resizing. */
      panel_state_save(p);
      p->restore_x = gtk_widget_get_margin_start(p->frame);
      p->restore_y = gtk_widget_get_margin_top(p->frame);
      p->restore_width = gtk_widget_get_allocated_width(p->frame);
      p->restore_height = gtk_widget_get_allocated_height(p->frame);
      gint rw = -1, rh = -1;
      gtk_widget_get_size_request(p->frame, &rw, &rh);
      if (rw > 1) {
         p->restore_width = rw;
      }
      if (rh > 1) {
         p->restore_height = rh;
      }
      p->maximized = TRUE;
      if (p->menu_maximize) {
         gtk_button_set_label(GTK_BUTTON(p->menu_maximize), "Restore");
      }
      panel_maximize_apply(p);
   } else {
      p->maximized = FALSE;
      if (p->menu_maximize) {
         gtk_button_set_label(GTK_BUTTON(p->menu_maximize), "Maximize");
      }
      gtk_widget_set_size_request(p->frame, MAX(160, p->restore_width), MAX(100, p->restore_height));
      gtk_widget_set_margin_start(p->frame, MAX(0, p->restore_x));
      gtk_widget_set_margin_top(p->frame, MAX(0, p->restore_y));
      p->saved_width = p->restore_width;
      p->saved_height = p->restore_height;
      p->last_saved_valid = FALSE;
      panel_state_save(p);
   }
   panel_resize_targets_visibility(p);
   gtk_widget_queue_resize(p->frame);
}

void rr_floating_panel_set_dimensions(RRFloatPanel *p, gint width, gint height) {
   if (!p || !p->frame || p->require_shrinkwrap ||
       width < 60 || height < 60 || width > 4096 || height > 4096) {
      return;
   }
   p->content_sized = FALSE;
   p->resizable = TRUE;
   if (p->menu_shrinkwrap && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(p->menu_shrinkwrap))) {
      g_signal_handler_block(p->menu_shrinkwrap, p->shrinkwrap_toggled_handler);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_shrinkwrap), FALSE);
      g_signal_handler_unblock(p->menu_shrinkwrap, p->shrinkwrap_toggled_handler);
   }
   if (p->content_scroller) {
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->content_scroller), p->never_scroll ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC,
                                     p->never_scroll ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC);
      gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(p->content_scroller), FALSE);
      gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(p->content_scroller), FALSE);
      gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(p->content_scroller), 160);
      gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->content_scroller), 80);
   }
   if (p->header_scale_wrapper) {
      gtk_widget_set_hexpand(p->header_scale_wrapper, TRUE);
      gtk_widget_set_vexpand(p->header_scale_wrapper, FALSE);
      gtk_widget_set_halign(p->header_scale_wrapper, GTK_ALIGN_FILL);
      gtk_widget_set_valign(p->header_scale_wrapper, GTK_ALIGN_START);
   }
   if (p->scale_wrapper) {
      gtk_widget_set_hexpand(p->scale_wrapper, TRUE);
      gtk_widget_set_vexpand(p->scale_wrapper, TRUE);
      gtk_widget_set_halign(p->scale_wrapper, GTK_ALIGN_FILL);
      gtk_widget_set_valign(p->scale_wrapper, GTK_ALIGN_FILL);
   }
   if (p->body) {
      gtk_widget_set_hexpand(p->body, TRUE);
      gtk_widget_set_vexpand(p->body, TRUE);
      gtk_widget_set_halign(p->body, GTK_ALIGN_FILL);
   }
   p->saved_width = width;
   p->saved_height = height;
   p->last_saved_valid = FALSE;
   gtk_widget_set_size_request(p->frame, width, height);
   panel_resize_targets_visibility(p);
   gtk_widget_queue_resize(p->frame);
   panel_state_save(p);
}

void rr_floating_panel_cap_restored_size(RRFloatPanel *p, guint percent) {
   if (!p || p->ever_shown) {
      return;
   }
   p->max_restored_percent = CLAMP(percent, 50u, 95u);
}

/* Reject unusably small persisted geometry for complex panels without
 * discarding sensible user-resized dimensions. The viewport cap is still
 * applied at presentation time on smaller displays. */
void rr_floating_panel_set_minimum_restored_dimensions(RRFloatPanel *p, gint width, gint height) {
   if (!p || p->ever_shown || width < 60 || height < 60)
      return;
   if (p->loaded_state && p->saved_width >= width && p->saved_height >= height)
      return;
   gint target_w = MAX(width, p->saved_width);
   gint target_h = MAX(height, p->saved_height);
   rr_floating_panel_set_dimensions(p, target_w, target_h);
}

void rr_floating_panel_set_default_dimensions(RRFloatPanel *p, gint width, gint height) {
   if (!p || p->content_sized || (p->loaded_state && p->saved_width > 1 && p->saved_height > 1)) {
      return;
   }
   rr_floating_panel_set_dimensions(p, width, height);
}

void rr_floating_panel_set_never_scroll(RRFloatPanel *p) {
   if (!p || !p->content_scroller) {
      return;
   }
   p->never_scroll = TRUE;
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->content_scroller), GTK_POLICY_NEVER, GTK_POLICY_NEVER);
}

void rr_floating_panel_set_content_fill_width(RRFloatPanel *p, gboolean enabled) {
   if (!p) {
      return;
   }
   p->content_fill_width = enabled;
   if (p->content_sized) {
      gtk_widget_set_hexpand(p->scale_wrapper, enabled);
      gtk_widget_set_halign(p->scale_wrapper, enabled ? GTK_ALIGN_FILL : GTK_ALIGN_START);
      gtk_widget_set_hexpand(p->body, enabled);
      gtk_widget_set_halign(p->body, enabled ? GTK_ALIGN_FILL : GTK_ALIGN_START);
   }
   gtk_widget_queue_resize(p->frame);
}

void rr_floating_panel_require_shrinkwrap(RRFloatPanel *p) {
   if (!p) return;
   p->require_shrinkwrap = TRUE;
   p->resize_from_content = FALSE;
   rr_floating_panel_set_content_sized(p);
   if (p->menu_shrinkwrap)
      gtk_widget_set_sensitive(p->menu_shrinkwrap, FALSE);
}

void rr_floating_panel_set_auto_fit(RRFloatPanel *p) {
   if (!p || p->require_shrinkwrap) return;
   p->resize_from_content = TRUE;
   rr_floating_panel_set_content_sized(p);
}

void rr_floating_panel_set_content_sized(RRFloatPanel *p) {
   if (!p || !p->frame) {
      return;
   }
   p->content_sized = TRUE;
   p->resizable = p->resize_from_content && !p->require_shrinkwrap;
   if (p->menu_shrinkwrap && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(p->menu_shrinkwrap))) {
      /* Avoid recursively applying policy during the sync signal. */
      g_signal_handler_block(p->menu_shrinkwrap, p->shrinkwrap_toggled_handler);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->menu_shrinkwrap), TRUE);
      g_signal_handler_unblock(p->menu_shrinkwrap, p->shrinkwrap_toggled_handler);
   }
   if (p->content_scroller) {
      /* No manual-window minimum in shrinkwrap mode: a small indicator
       * or button should not acquire an empty 160x80 content region. */
      gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(p->content_scroller), -1);
      gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->content_scroller), -1);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->content_scroller), GTK_POLICY_NEVER, GTK_POLICY_NEVER);
      /* Allocation switches an overflowing axis to automatic scrolling
       * only when the Scrollbars flag permits it. */
      gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(p->content_scroller), TRUE);
      gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(p->content_scroller), TRUE);
   }
   /* Do not let the zoom wrapper/body absorb spare dock width: the
    * contents' natural requisition determines the whole panel size. */
   /* Fill the content-sized panel width: its titlebar controls must stay
    * at the far right rather than following the header natural width. */
   gtk_widget_set_hexpand(p->header_scale_wrapper, TRUE);
   gtk_widget_set_vexpand(p->header_scale_wrapper, FALSE);
   gtk_widget_set_halign(p->header_scale_wrapper, GTK_ALIGN_FILL);
   gtk_widget_set_valign(p->header_scale_wrapper, GTK_ALIGN_START);
   gtk_widget_set_hexpand(p->scale_wrapper, p->content_fill_width);
   gtk_widget_set_vexpand(p->scale_wrapper, FALSE);
   gtk_widget_set_halign(p->scale_wrapper, p->content_fill_width ? GTK_ALIGN_FILL : GTK_ALIGN_START);
   gtk_widget_set_valign(p->scale_wrapper, GTK_ALIGN_START);
   gtk_widget_set_hexpand(p->body, p->content_fill_width);
   gtk_widget_set_vexpand(p->body, FALSE);
   gtk_widget_set_halign(p->body, p->content_fill_width ? GTK_ALIGN_FILL : GTK_ALIGN_START);
   p->saved_width = p->saved_height = 0;
   p->dock_width = p->dock_height = -1;
   p->last_saved_valid = FALSE;
   gtk_widget_set_size_request(p->frame, -1, -1);
   panel_resize_targets_visibility(p);
   gtk_widget_queue_resize(p->frame);
   panel_state_save(p);
}

/* Utility windows stay in the main overlay, even if an old layout docked them. */
/* Attach an existing panel to a tab-specific overlay without recreating
 * its controls or exposing GTK pointers to the script runtime. */
gboolean rr_floating_panel_root_overlay(RRFloatPanel *p, GtkOverlay *target) {
   if (!p || !p->frame || !GTK_IS_OVERLAY(target) || p->modal) {
      return FALSE;
   }
   if (p->overlay == target) {
      p->rooted_workspace = TRUE;
      return TRUE;
   }
   if (p->dock_edge >= 0) {
      panel_dock_detach(p, -1, -1);
   }
   p->dock_edge = -1;
   p->floating_only = TRUE;
   p->rooted_workspace = TRUE;
   p->temporarily_hidden = FALSE;
   if (p->restore_tab) {
      gtk_tabs_panel_restore_remove(p->restore_tab);
      p->restore_tab = NULL;
   }
   p->minimized = FALSE;
   if (p->overlay_allocate_handler) {
      g_signal_handler_disconnect(p->overlay, p->overlay_allocate_handler);
      p->overlay_allocate_handler = 0;
   }
   GtkWidget *frame = p->frame;
   GtkWidget *scrim = p->scrim;
   g_object_ref(frame);
   g_object_ref(scrim);
   GtkWidget *parent = gtk_widget_get_parent(frame);
   if (GTK_IS_CONTAINER(parent)) {
      gtk_container_remove(GTK_CONTAINER(parent), frame);
   }
   parent = gtk_widget_get_parent(scrim);
   if (GTK_IS_CONTAINER(parent)) {
      gtk_container_remove(GTK_CONTAINER(parent), scrim);
   }
   p->overlay = target;
   gtk_overlay_add_overlay(target, scrim);
   gtk_overlay_add_overlay(target, frame);
   panel_keep_app_toolbar_above(target);
   g_object_unref(scrim);
   g_object_unref(frame);
   p->overlay_allocate_handler = g_signal_connect(target, "size-allocate", G_CALLBACK(panel_overlay_allocation), p);
   gtk_widget_set_halign(frame, GTK_ALIGN_START);
   gtk_widget_set_valign(frame, GTK_ALIGN_START);
   gtk_widget_set_margin_start(frame, MAX(0, p->float_x));
   gtk_widget_set_margin_top(frame, MAX(0, p->float_y));
   panel_position_save(p, p->float_x, p->float_y);
   return TRUE;
}

void rr_floating_panel_set_floating_only(RRFloatPanel *p) {
   if (!p || !p->frame) {
      return;
   }
   if (p->dock_edge >= 0) {
      if (GTK_IS_FIXED(gtk_widget_get_parent(p->frame))) {
         panel_dock_detach(p, -1, -1);
      }
      p->dock_edge = -1;
      panel_dock_save(p);
   }
   p->floating_only = TRUE;
   rr_floating_panel_set_pinned(p, TRUE);
}

void rr_floating_panel_set_all_views(RRFloatPanel *p, gboolean all_views) {
   if (!p) return;
   /* Panel constructors may request a default, but persisted visibility
    * preferences must win when a user has explicitly edited the checklist. */
   char *key=panel_visibility_mode_key(p->id);
   char *mode=rrclient_database_setting_get(key);
   p->all_views=mode ? !strcmp(mode,"all") : all_views;
   g_free(mode);g_free(key);
   panel_temporary_visibility(p);
}

void rr_floating_panel_set_resizable(RRFloatPanel *p, gboolean resizable) {
   if (!p || p->require_shrinkwrap) {
      return;
   }
   if (!resizable) {
      /* No resize handles means the widget must always fit its own controls.
       * In particular, discard stale tiny window_state dimensions. */
      rr_floating_panel_set_content_sized(p);
      return;
   }
   if (p->content_sized) {
      /* Explicitly enabling resizing reverses automatic shrinkwrap. */
      gint width = MAX(240, gtk_widget_get_allocated_width(p->frame));
      gint height = MAX(160, gtk_widget_get_allocated_height(p->frame));
      rr_floating_panel_set_dimensions(p, width, height);
   }
   p->resizable = TRUE;
   panel_resize_targets_visibility(p);
}

void rr_floating_panel_set_min_width_widget(RRFloatPanel *p, GtkWidget *widget) {
   if (!p) {
      return;
   }

   if (p->min_width_widget) {
      g_object_remove_weak_pointer(G_OBJECT(p->min_width_widget), (gpointer *)&p->min_width_widget);
   }
   p->min_width_widget = widget;

   if (widget) {
      g_object_add_weak_pointer(G_OBJECT(widget), (gpointer *)&p->min_width_widget);
   }
}

void rr_floating_panel_reset_saved_size(RRFloatPanel *p) {
   if (!p || p->ever_shown) {
      return;
   }

   /* Old vertical volume panel could occupy 300+ pixels in height. Leave already compact and user-adjusted geometry alone. */
   if (p->saved_height <= 220 && p->saved_width <= 290) {
      return;
   }
   p->saved_width = 0;
   p->saved_height = 0;
   p->last_saved_valid = FALSE;
}

void rr_floating_panel_fit_content(RRFloatPanel *p) {
   if (!p || !p->frame || p->resizing || p->rolled) {
      return;
   }

   /* Only establish a compact default. Once shown, a manual resize must survive tab changes rather than being reset on every VFO activation. */
   if ((p->ever_shown && p->fit_content) || (p->loaded_state && p->saved_width > 1)) {
      return;
   }
   p->fit_content = TRUE;
   gtk_widget_set_size_request(p->frame, -1, -1);

   if (p->min_width_widget) {
      gint minimum = 0;
      gtk_widget_get_preferred_width(p->frame, &minimum, NULL);
      gint overlay_w = gtk_widget_get_allocated_width(GTK_WIDGET(p->overlay));
      gint inset = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->overlay), "rr-panel-right-inset"));
      /* FlowBox's natural width packs several controls in one row. Use its one-column minimum instead; users can widen it themselves. */
      gint width = panel_minimum_width(p);

      /* During initial map the overlay may momentarily be only a few pixels wide. Never persist such a transient width as panel state. */
      if (overlay_w > inset + 200) {
         width = MIN(width, overlay_w - inset);
      }
      gtk_widget_set_size_request(p->frame, MAX(panel_minimum_width(p), width), -1);
   }
   gtk_widget_queue_resize(p->frame);
}

void rr_floating_panel_set_zoom_callback(RRFloatPanel *p, void (*callback)(double, gpointer), gpointer user) {
   if (!p) {
      return;
   }
   p->zoom_callback = callback;
   p->zoom_data = user;

   /* Existing canvas callbacks initialize unscaled native content.
    * Subsequent panel zoom is applied by RRScaleBin alone; notifying
    * children with the panel scale would double-zoom custom drawings. */
   if (callback) callback(1.0, user);
}

void rr_floating_panel_set_closable(RRFloatPanel *p, gboolean closable) {
   if (!p) {
      return;
   }
   p->closable = closable;

   if (p->close_button) {
      gtk_widget_set_no_show_all(p->close_button, !closable);
   }

   if (p->menu_close) {
      gtk_widget_set_no_show_all(p->menu_close, !closable);
   }

   if (p->close_button) {
      gtk_widget_set_visible(p->close_button, closable);
   }

   if (p->menu_close) {
      gtk_widget_set_visible(p->menu_close, closable);
   }
}

void rr_floating_panel_set_close_callback(RRFloatPanel *p, void (*callback)(gpointer), gpointer data) {
   if (!p) {
      return;
   }
   p->on_close = callback;
   p->close_data = data;
}

void rr_floating_panel_set_properties_callback(RRFloatPanel *p, void (*callback)(GtkWidget *, gpointer), gpointer data) {
   if (!p) {
      return;
   }
   p->on_properties = callback;
   p->properties_data = data;
}

void rr_floating_panel_set_modal(RRFloatPanel *p, gboolean modal) {
   if (!p || p->modal == modal) {
      return;
   }

   if (!modal) {
      panel_modal_release(p);
   }
   p->modal = modal;
   gtk_widget_set_no_show_all(p->roll, modal);
   gtk_widget_set_visible(p->roll, !modal);

   if (modal) {
      p->rolled = FALSE;
      p->minimized = FALSE;
      panel_chrome(p);
   }
}

void rr_floating_panel_set_response_callback(RRFloatPanel *p, void (*callback)(RRFloatPanel *, gint, gpointer), gpointer data) {
   if (!p) {
      return;
   }
   p->on_response = callback;
   p->response_data = data;
}

void rr_floating_panel_response(RRFloatPanel *p, gint response) {
   if (!p) {
      return;
   }

   if (p->on_response) {
      p->on_response(p, response, p->response_data);
   } else {
      rr_floating_panel_hide(p);
   }
}

static void panel_response_clicked(GtkButton *button, gpointer data) {
   RRFloatPanel *p = data;
   rr_floating_panel_response(p, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "rr-response")));
}

GtkWidget *rr_floating_panel_add_response(RRFloatPanel *p, GtkWidget *box, const char *label, gint response) {
   if (!p || !GTK_IS_BOX(box)) {
      return NULL;
   }
   GtkWidget *button = gtk_button_new_with_label(label);
   g_object_set_data(G_OBJECT(button), "rr-response", GINT_TO_POINTER(response));
   g_signal_connect(button, "clicked", G_CALLBACK(panel_response_clicked), p);
   gtk_box_pack_end(GTK_BOX(box), button, FALSE, FALSE, 0);

   return button;
}
