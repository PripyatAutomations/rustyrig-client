#include <rrclient/gtk.status-log.h>
#include <rrclient/gtk/gtk.block-menu.h>
#include "gtk.block-placement.h"
#include <librustyrig/block.registry.h>
#include "gtk.compound-editor.h"
// SPDX-License-Identifier: GPL-2.0-only
#include <librustyui/patchbay.h>
#include <librustyui/patchbay.history.h>
#include <librustyui/gtk.patchbay.history.h>
#include <librustyui/patchbay.group.h>
#include <librustyui/patchbay.menu.h>
#include <librustyui/patchbay.arrange.h>
#include <librustyui/patchbay.style.h>
#include <librustyui/gtk.patchbay.page.h>
#include <librustyui/gtk.patchbay.owner.h>
#include <librustyui/gtk.patchbay.wire-info.h>
#include <librustyui/gtk.patchbay.controls.h>
#include <librustyui/gtk.patchbay.editor.h>
#include <librustyui/gtk.schematic.viewer.h>
#include <librustyui/gtk.schematic.storage.h>
#include <librustyaxe/config.h>
#include <librustyaxe/logger.h>
#include <librustyaxe/event-bus.h>
#include <librustyscript/signal.gate.h>
#include "gtk.toolbar-icons.h"
#include "gtk.graph-toolbar.shared.h"
#include "gtk.typed-factory.menu.h"
static char audio_typed_selected[RR_COMPOUND_NAME_MAX];
#include "gtk.mdi-dialog.h"
#include "gtk.find-block.h"
#include "gtk.wire-labels.h"
#include "gtk.editable-combo.h"
#include "gtk.audio-device-groups.h"
/* Server-owned graph configuration editor. Uses the same validated neutral
 * graph snapshot as the client and the existing admin request transport.
 * Deliberately does not expose a GTK-thread path to physical PTT. */
#include "gtk.server-routing.h"
#include "gtk.serverpick.h"
#include "gtk.confirm.h"
#include "gtk.admin.command.h"
#include "gtk.control-graph.h"
#include "gtk.freqentry.h"
#include "gtk.graph.h"
#include "gtk.audio-routing.h"
#include "gtk.catalog.h"
#include "gtk.scripts.h"
#include "gtk.wire-sag.h"
#include "gtk.canvas-marks.h"
#include <rrclient/database.h>
#include <rrclient/hotkeys.h>
#include "gtk.hotkey.h"
#include <rrclient/rig.group.h>
#include <rrclient/connman.h>
#include <rrclient/rooms.h>
#include <rrclient/control.graph.h>
#include <librustyrig/audio.route.model.h>
#include <librustyrig/message.route.h>
#include <librustyrig/audio.graph.h>
#include <librustyrig/audio.test-generators.h>
#include <rustyrig/audio-device-uri.h>
#include <glib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <float.h>
#include <limits.h>

static GtkWidget *server_entry, *editor, *status, *revision_label, *save_button;
static gulong server_changed_handler;
static void remote_host_restore_selection(gint64 revision);
/* Distinguish user-pinned servers from automatically selected active servers. */
static gboolean server_selector_manual, server_selector_refreshing;
#define RR_SERVER_AUDIO_MODEMS_MAX 64u
#define AUDIO_SELECTION_CAPACITY                                                                                                                               \
   (RR_AUDIO_ROUTE_MAX_RIGS * RR_AUDIO_ROUTE_RIG_BLOCKS + RR_SERVER_AUDIO_MODEMS_MAX * 4u + RR_AUDIO_ROUTE_MAX_SINKS + RR_AUDIO_ROUTE_MAX_CAPTURES +           \
    RR_AUDIO_ROUTE_MAX_TRUNKS * 2u + RR_AUDIO_ROUTE_MAX_TONES + RR_AUDIO_ROUTE_MAX_ADDONS)
/* Host tabs are keyed to the authenticated transport profile and signed
 * mesh owner, never to a mutable server label.
 *
 * Consolidation checklist / next-session handoff:
 *   doc/GRAPH_EDITOR_HANDOFF.md
 *
 * Each host now owns separate GTK widgets and parked graph state, but legacy
 * callbacks still share the active controller. Complete the per-instance
 * callback/backend migration before treating simultaneous editors as done. */
typedef struct {
   char profile[128], owner[64], selector_id[256];
   GtkWidget *page, *tab_widget, *tab_label;
   GtkWidget *canvas, *scroller, *view_stack, *status_label, *revision_label;
   GtkWidget *pages_combo, *zoom_slider, *add_button, *save_button;
   GtkWidget *lock_label, *lock_button, *recovery_button;
   GtkWidget *history_undo, *history_redo, *pages_button;
   char *display_title;
   /* A parked draft is deliberately not a second live graph controller.
    * Restore it only if the server still reports the base revision. */
   char *draft;
   /* Live model ownership moves into this session while its tab is idle. */
   gint64 document_revision;
   gint64 draft_revision;
   unsigned draft_page;
   gboolean view_saved;
   unsigned view_page;
   double view_zoom, view_x, view_y;
   /* Per-host graph model, gestures, selection and history. */
   struct graph_editor_state *editor_state;

   gboolean lock_mine, lock_held, release_after_apply;
   char lock_holder[512];
   gint64 last_lock_request_us;
} remote_host_tab_t;
typedef struct graph_editor_state {
   /* Each editor holds its graph document for its entire tab lifetime. */
   rr_audio_route_document_t *document;
   unsigned active_page;
   double zoom;
   bool dirty;
   gboolean loaded, editable, persistent;
   gint64 server_revision;
   /* An in-flight GET belongs to the source editor. */
   guint fetch_timer, fetch_serial;
   char fetch_profile[128], fetch_owner[64];
   GtkWidget *fetch_status;
   /* One pending Explorer jump per host, never shared across Remote tabs. */
   char *focus_block_id;
   /* PUT transaction metadata always belongs to its submitting editor. */
   char pending_kind[24], pending_profile[128], pending_owner[64];
   gint64 pending_base_revision;
   guint pending_timer;
   char *pending_snapshot, *pending_draft_snapshot;
   gboolean auto_paused_for_rejection;
   gboolean keyboard_move_mode;
   bool selected_nodes[AUDIO_SELECTION_CAPACITY];
   gint64 selection_revision;
   gint drag_node, drag_source, drag_target;
   guint drag_source_pin, drag_target_pin;
   gboolean wire_armed;
   double drag_offset_x, drag_offset_y;
   gboolean marquee_active, marquee_additive, panning;
   double marquee_x0, marquee_y0, marquee_x1, marquee_y1;
   bool marquee_base[AUDIO_SELECTION_CAPACITY];
   GHashTable *marquee_marks_base;
   rrui_patch_view_t patch_view;
   rrui_patch_drag_t patch_drag;
   rrui_patch_group_t *group_controller;
   gboolean rig_title_selection;
   /* Placement is a canvas gesture, not transport-global state. */
   rr_gtk_block_placement_t placement;
   rr_audio_route_document_t *place_backup;
   gboolean place_was_dirty;
   char place_rig_uuid[64];
   /* Server GPIO creation arrives via an asynchronous inventory update. */
   char place_gpio_pending[128], placing_gpio_id[128];
   double placing_gpio_x, placing_gpio_y;
   gboolean add_at_cursor;
   double add_x, add_y;
   rrui_patch_history_t history;
   gboolean ready;
   gint64 revision;
   /* If an external revision conflicts with a parked draft, preserve the
    * old draft timeline without exposing it to the new live document. */
   rrui_patch_history_t conflict_history;
   gboolean conflict_ready;
} graph_editor_state_t;
static graph_editor_state_t graph_editor_fallback = {
   .active_page=1, .zoom=1.,
   .drag_node=-1, .drag_source=-1, .drag_target=-1
};
static graph_editor_state_t *graph_editor_active = &graph_editor_fallback;
static GtkNotebook *remote_host_notebook;
static GtkWidget *remote_host_launcher;
static GPtrArray *remote_host_tabs;
static gboolean remote_host_switching;
static gboolean remote_host_opening;
static GtkWidget *remote_draft_recovery_button;
static void remote_host_tabs_attach(GtkWidget *parent);
static void remote_host_editor_activate(remote_host_tab_t *host);
static void remote_host_editor_build(remote_host_tab_t *host);
/* The shared full-screen/focus controller is defined by the routing UI. */
extern void rr_gtk_routing_focus_attach(GtkWidget *page,GtkWidget *toolbar,GtkWidget *canvas);
static void audio_setup_wizard(GtkButton *button, gpointer unused);
static void advanced_graph_open(GtkButton *button, gpointer unused);
static void audio_page_mapped(GtkWidget *widget, gpointer user);
static void audio_page_unmapped(GtkWidget *widget, gpointer user);
static void remote_host_tabs_sync(void);
static remote_host_tab_t *remote_host_active_session(void);
static void remote_host_park_draft(void);
static void remote_host_restore_draft(gint64 revision);
static void remote_host_save_view(void);
static void remote_host_restore_view(void);
static void remote_host_park_history(void);
static gboolean remote_host_resume_history(gint64 revision);
static void remote_host_lock_tab_update(remote_host_tab_t *host, dict *row);
static void remote_host_tab_dirty_update(remote_host_tab_t *host, gboolean dirty);
static gboolean remote_host_recover_draft(remote_host_tab_t *host);
static void remote_host_recovery_clicked(GtkButton *button, gpointer unused);
static const char *routing_mesh_owner(void);
static gboolean routing_admin_command_event(GtkWidget *label, const char *profile,
                                             const char *command, const char *tail,
                                             const char *target, dict *fields);
static gboolean routing_admin_command_event_owner(GtkWidget *label, const char *profile,
                                                   const char *owner, const char *command,
                                                   const char *tail, const char *target,
                                                   dict *fields);
static GtkWidget *control_preview;
static const char *selected(void);
static gboolean pipeline_result(const char *action, dict *row, const char *profile);
static void set_status(const char *message);
static void rig_visual_menu(GtkWidget *menu, const char *node);
static GtkWidget *audio_append_wire_actions(GtkWidget *menu, guint node);
static void audio_wire_choices_append(GtkWidget *wires, GPtrArray *choices);
static void audio_arrange_menu(GtkWidget *menu);
static void audio_page_menu_append(GtkWidget *menu, const char *id);
static void audio_graph_properties_append(GtkWidget *menu,const char *id);
static void audio_graph_properties_menu(GtkMenuItem *item,gpointer unused);

/* Server PCM graph state is staged in the v5 document, not in local
 * audio-engine widgets. Only an authenticated, revisioned Save mutates rrserver. */
static GtkWidget *audio_canvas, *audio_status, *audio_revision_label, *audio_save_button;
/* Until the controller is instance-owned, a parked host must never dispatch
 * GTK input or draw using another host's rebound graph/controller state. */
static gboolean audio_canvas_is_active(GtkWidget *widget) {
   return widget && widget == audio_canvas;
}
static GtkWidget *server_schematic_window;
static GtkWidget *server_schematic_inline;
static GtkWidget *server_view_stack;
static GtkWidget *server_schematic_copy_button,*server_schematic_export_button,
                 *server_schematic_arrange_button;
static rrui_schematic_viewer_t *server_active_schematic(void) {
   if (!server_view_stack || !server_schematic_inline ||
       gtk_stack_get_visible_child(GTK_STACK(server_view_stack))!=server_schematic_inline)
      return NULL;
   return g_object_get_data(G_OBJECT(server_schematic_inline),"rrui-schematic-viewer");
}
static void server_schematic_copy_inline(GtkButton *button,gpointer unused) {
   (void)unused;
   rrui_schematic_viewer_t *v=server_active_schematic();
   if (v) rrui_schematic_viewer_copy(button,v);
}
static void server_schematic_export_inline(GtkButton *button,gpointer unused) {
   (void)unused;
   rrui_schematic_viewer_t *v=server_active_schematic();
   if (v) rrui_schematic_viewer_export(button,v);
}
static void server_schematic_arrange_inline(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   rrui_schematic_viewer_t *v=server_active_schematic();
   if (v) rrui_schematic_viewer_arrange_activate(item,v);
}
static void server_schematic_toolbar_visible(gboolean visible) {
   GtkWidget *buttons[]={server_schematic_copy_button,server_schematic_export_button,
                          server_schematic_arrange_button};
   for (unsigned i=0;i<G_N_ELEMENTS(buttons);i++) {
      if (!buttons[i]) continue;
      GtkWidget *item=gtk_widget_get_parent(buttons[i]);
      if (item) gtk_widget_set_visible(item,visible);
      gtk_widget_set_visible(buttons[i],visible);
   }
}
static guint server_schematic_refresh_source;
static GtkWidget *audio_add_button, *audio_add_page_button, *audio_edit_page_button;
static void audio_add_controls_update(void);
static GtkWidget *audio_pages_combo;
#define audio_active_page (graph_editor_active->active_page)
#define audio_place_rig_uuid (graph_editor_active->place_rig_uuid)
#define audio_add_at_cursor (graph_editor_active->add_at_cursor)
#define audio_add_x (graph_editor_active->add_x)
#define audio_add_y (graph_editor_active->add_y)
static gboolean audio_page_refilling;
static void audio_size_canvas(void);
static void server_schematic_refresh_schedule(void);
static guint audio_trunk_base(void);
static guint audio_tone_base(void);
static void audio_page_fill(unsigned wanted);
static GtkWidget *audio_zoom_slider;
static gboolean audio_zoom_syncing;
static void audio_zoom_changed(GtkRange *range,gpointer user);
static gboolean audio_snap_enabled;
static gboolean server_auto_place_enabled = TRUE;
static gboolean server_show_inactive_blocks = TRUE;
static void server_show_menu(GtkWidget *menu,gpointer unused);
static const rrui_gtk_patch_menu_extension_t server_show_extension={
   .append=server_show_menu
};
static gboolean server_show_implicit_processing = TRUE;
#define SERVER_SHOW_IMPLICIT_KEY "server.audio.show-implicit-processing"
#define SERVER_SHOW_INACTIVE_KEY "server.audio.show-inactive-blocks"
#define SERVER_AUTO_PLACE_KEY "server.audio.auto-placement"
/* Keep unsaved local graph edits when a new SDR is added/removed remotely. */
static gboolean audio_sdr_refresh_preserve_draft;
static void audio_sdr_refresh_graph(void);
#define audio_zoom (graph_editor_active->zoom)
static RRMarks *server_marks;
static GtkWidget *server_annotation_tools;
static gboolean server_annotations_visible = TRUE;
/* Must precede the annotation persistence helpers. */
static char audio_profile[128];
static char audio_owner[37];
/* Transport profile labels are not identities. Keep this declaration
 * before graph rendering and MESSAGE trunk property editors. */
/* A connection profile is a transport, never a mesh server identity. */
typedef struct {
   char profile[128];
   char owner[37];
   char label[240], selector_id[240];
} routing_mesh_node_t;
static GPtrArray *routing_mesh_nodes;
static gboolean server_selector_online(const char *profile);
/* An active Routing subscription alone may update the top-left transport
 * LED. These are server-observed authenticated probe results, not guesses
 * from saved wiring or an untrusted resource catalog. */
typedef struct {
   guint8 led; /* 1 connected, 2 connecting, 3 disconnected, 4 unwired */
   guint8 audio; /* 0 unknown, 1 off, 2 awaiting, 3 compatible, 4 mismatch, 5 PCM route unwired, 6 invalid, 7 dual-lane pending, 8 partial */
   gint64 observed_us;
} audio_remote_trunk_state_t;
static GHashTable *audio_remote_trunk_states;
/* From the existing subscribed status-media batch. Aggregate across all
 * RPC blocks on this rrserver; never interpret as a client-specific ACK. */
static char audio_rpc_diagnostics[256];
static gint64 audio_rpc_diagnostics_us;
static gboolean audio_rpc_stats_observe(const char *csv) {
   if(!csv || strlen(csv)>192u)return FALSE;
   gchar **v=g_strsplit(csv,",",7);
   guint64 n[6]={0};
   gboolean valid=TRUE;
   for(guint i=0;i<6;i++) {
      if(!v[i] || !*v[i]) {valid=FALSE;break;}
      for(const char *p=v[i];*p;p++)if(!g_ascii_isdigit(*p))valid=FALSE;
      if(!valid)break;
      char *end=NULL;
      n[i]=g_ascii_strtoull(v[i],&end,10);
      if(!end || *end) {valid=FALSE;break;}
   }
   if(v[6])valid=FALSE;
   if(valid) {
      g_snprintf(audio_rpc_diagnostics,sizeof(audio_rpc_diagnostics),
         "Server RPC totals: registered %" G_GUINT64_FORMAT
         " · replies %" G_GUINT64_FORMAT
         " · rejected %" G_GUINT64_FORMAT
         " · timeout %" G_GUINT64_FORMAT
         " · send failed %" G_GUINT64_FORMAT
         " · pending %" G_GUINT64_FORMAT,
         n[0],n[1],n[2],n[3],n[4],n[5]);
      audio_rpc_diagnostics_us=g_get_monotonic_time();
   }
   g_strfreev(v);
   return valid;
}
static const audio_remote_trunk_state_t *audio_remote_trunk_observe(
                                                    const char *block_id) {
   audio_remote_trunk_state_t *state=audio_remote_trunk_states?
      g_hash_table_lookup(audio_remote_trunk_states,block_id):NULL;
   const gint64 now=g_get_monotonic_time();
   return state && now>=state->observed_us &&
      now-state->observed_us<15000000?state:NULL;
}
static void audio_remote_trunk_status_clear(void) {
   audio_rpc_diagnostics[0]=0;
   audio_rpc_diagnostics_us=0;
   if(audio_remote_trunk_states)
      g_hash_table_remove_all(audio_remote_trunk_states);
}
static gboolean audio_remote_trunk_status_observe(const char *batch) {
   if(!batch || strlen(batch)>RR_AUDIO_ROUTE_MAX_ADDONS*100u)return FALSE;
   if(!audio_remote_trunk_states)
      audio_remote_trunk_states=g_hash_table_new_full(g_str_hash,g_str_equal,
                                                      g_free,g_free);
   if(!audio_remote_trunk_states)return FALSE;
   gboolean any=FALSE;
   gchar **entries=g_strsplit(batch,";",RR_AUDIO_ROUTE_MAX_ADDONS+2);
   for(guint i=0;entries && entries[i] && i<RR_AUDIO_ROUTE_MAX_ADDONS;i++) {
      char *eq=strchr(entries[i],'=');
      if(!eq || eq==entries[i] || eq-entries[i]>=64u)continue;
      *eq++=0;
      char *comma=strchr(eq,',');
      if(comma)*comma++=0;
      guint8 led=!strcmp(eq,"connected")?1u:
          !strcmp(eq,"connecting")?2u:
          !strcmp(eq,"disconnected")?3u:
          !strcmp(eq,"unwired")?4u:0u;
      if(!led)continue;
      audio_remote_trunk_state_t *state=g_new0(audio_remote_trunk_state_t,1);
      state->led=led;
      state->audio=comma?(!strcmp(comma,"off")?1u:
          !strcmp(comma,"pending")?2u:
          !strcmp(comma,"compatible")?3u:
          !strcmp(comma,"mismatch")?4u:
          !strcmp(comma,"unwired")?5u:
          !strcmp(comma,"invalid")?6u:
          !strcmp(comma,"dual-pending")?7u:
          !strcmp(comma,"partial")?8u:0u):0u;
      state->observed_us=g_get_monotonic_time();
      g_hash_table_replace(audio_remote_trunk_states,g_strdup(entries[i]),state);
      any=TRUE;
   }
   g_strfreev(entries);
   return any;
}
/* Local presentation state is scoped by immutable mesh identity.
 * Preserve existing profile keys for directly connected servers. */
static const char *audio_view_identity(void) {
   return *audio_owner ? audio_owner : audio_profile;
}
static char *audio_last_status;
static GHashTable *audio_pcm_observations;
static char audio_pcm_identity[128];
static gint64 audio_pcm_received_us;
static void audio_pcm_clear(void) {
   g_clear_pointer(&audio_pcm_observations, g_hash_table_destroy);
   audio_pcm_identity[0] = 0;
   audio_pcm_received_us = 0;
}
static gboolean audio_pcm_parse_counter(const char *s, gboolean *known, guint64 *value) {
   *known = FALSE;
   *value = 0;
   if (!strcmp(s, "-")) {
      return TRUE;
   }
   if (!*s || strspn(s, "0123456789") != strlen(s)) {
      return FALSE;
   }
   errno = 0;
   char *end = NULL;
   guint64 n = g_ascii_strtoull(s, &end, 10);
   if (errno || !end || *end) {
      return FALSE;
   }
   *known = TRUE;
   *value = n;
   return TRUE;
}
static gboolean audio_pcm_observe(const char *batch) {
   if (!batch || strlen(batch) > RR_AUDIO_GRAPH_MAX_NODES * 240u) {
      return FALSE;
   }
   GHashTable *next = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   gchar **entries = g_strsplit(batch, ";", -1);
   gboolean valid = TRUE;
   for (guint i = 0; entries[i]; i++) {
      if (!*entries[i] && !entries[i + 1]) {
         break;
      }
      char *sep = strchr(entries[i], ':');
      char *comma = sep ? strchr(sep + 1, ',') : NULL;
      if (i >= RR_AUDIO_GRAPH_MAX_NODES || !sep || sep == entries[i] ||
          !comma || sep - entries[i] > 84) {
         valid = FALSE;
         break;
      }
      *sep++ = 0;
      *comma++ = 0;
      char *queue = strchr(comma, ',');
      if (queue) *queue++ = 0;
      gsize len = 0;
      guchar *raw = g_base64_decode(entries[i], &len);
      rr_ag_pcm_observation_t *value = g_new0(rr_ag_pcm_observation_t, 1);
      char *encoded = raw ? g_base64_encode(raw, len) : NULL;
      if (!raw || !len || len >= sizeof(value->id) ||
          g_strcmp0(encoded, entries[i]) || memchr(raw, 0, len) ||
          !audio_pcm_parse_counter(sep, &value->input_known, &value->input_frames) ||
          !audio_pcm_parse_counter(comma, &value->output_known, &value->output_frames)) {
         valid = FALSE;
      } else {
         if (queue) {
            gchar **fields = g_strsplit(queue, ",", 6);
            guint64 q=0, drops=0, starves=0, low=0, high=0;
            gboolean qk=FALSE, dk=FALSE, sk=FALSE, lk=FALSE, hk=FALSE;
            valid = g_strv_length(fields) == 5 &&
               audio_pcm_parse_counter(fields[0], &qk, &q) &&
               audio_pcm_parse_counter(fields[1], &dk, &drops) &&
               audio_pcm_parse_counter(fields[2], &sk, &starves) &&
               audio_pcm_parse_counter(fields[3], &lk, &low) &&
               audio_pcm_parse_counter(fields[4], &hk, &high) &&
               qk && dk && sk && lk == hk && q <= G_MAXUINT32 &&
               low <= G_MAXUINT32 && high <= G_MAXUINT32 && (!lk || low <= high);
            if (valid) {
               value->queue_known = TRUE;
               value->queue_range_known = lk;
               value->queued_ms = (guint32)q;
               value->queue_min_ms = (guint32)low;
               value->queue_max_ms = (guint32)high;
               value->dropped_frames = drops;
               value->starvation_events = starves;
            }
            g_strfreev(fields);
         }
         memcpy(value->id, raw, len);
         if (!valid || g_hash_table_contains(next, value->id)) {
            valid = FALSE;
         } else {
            g_hash_table_insert(next, g_strdup(value->id), value);
            value = NULL;
         }
      }
      g_free(raw);
      g_free(encoded);
      g_free(value);
      if (!valid) {
         break;
      }
   }
   g_strfreev(entries);
   if (!valid) {
      g_hash_table_destroy(next);
      return FALSE;
   }
   audio_pcm_clear();
   audio_pcm_observations = next;
   g_strlcpy(audio_pcm_identity, audio_view_identity(), sizeof(audio_pcm_identity));
   audio_pcm_received_us = g_get_monotonic_time();
   return TRUE;
}
static void audio_pcm_apply(rr_gtk_graph_node_t *node, const char *id, gboolean input, gboolean output) {
   if (!node || !id || !*id || !audio_pcm_observations ||
       strcmp(audio_pcm_identity, audio_view_identity()) ||
       g_get_monotonic_time() - audio_pcm_received_us > 30 * G_TIME_SPAN_SECOND) {
      return;
   }
   const rr_ag_pcm_observation_t *r = g_hash_table_lookup(audio_pcm_observations, id);
   if (!r) {
      return;
   }
   if (input && r->input_known) {
      node->pcm_input_frames_known = TRUE;
      node->pcm_input_frames = r->input_frames;
   }
   if (output && r->output_known) {
      node->pcm_output_frames_known = TRUE;
      node->pcm_output_frames = r->output_frames;
   }
   if (r->queue_known) {
      node->pcm_stats_known = TRUE;
      node->pcm_queue_ms = r->queued_ms;
      node->pcm_queue_range_known = r->queue_range_known;
      node->pcm_queue_min_ms = r->queue_min_ms;
      node->pcm_queue_max_ms = r->queue_max_ms;
      node->pcm_dropped_frames = r->dropped_frames;
      node->pcm_underruns = r->starvation_events;
   }
}
static void audio_status_set(const char *message);
/* Route the existing UI status messages to the normal client log, without
 * flooding it with identical progress text on repeated redraw/refresh. */
static void audio_status_set(const char *message) {
   const char *value=message?message:"";
   if (audio_status && GTK_IS_LABEL(audio_status))
      gtk_label_set_text(GTK_LABEL(audio_status),value);
   if (g_strcmp0(audio_last_status,value)) {
      gboolean problem=g_strrstr(value,"Invalid") || g_strrstr(value,"invalid") ||
         g_strrstr(value,"failed") || g_strrstr(value,"Failed") ||
         g_strrstr(value,"rejected") || g_strrstr(value,"Rejected") ||
         g_strrstr(value,"Unable") || g_strrstr(value,"Cannot") ||
         g_strrstr(value,"Could not") || g_strrstr(value,"not active") ||
         g_strrstr(value,"error") || g_strrstr(value,"Error") ||
         g_strrstr(value,"refused") || g_strrstr(value,"Unsupported") ||
         g_strrstr(value,"not staged") || g_strrstr(value,"matching signal");
      Log(problem?LOG_WARN:LOG_DEBUG,"gtk.server-routing",
          "SrvRouting [%s]: %s",*audio_view_identity()?audio_view_identity():"no server",value);
      g_free(audio_last_status);
      audio_last_status=g_strdup(value);
   }
}

/* A queued admin command is not a server acknowledgment. Keep the GTK status
 * tied to a server result and surface a missing reply rather than leaving
 * "awaiting response" on screen forever. */
#define audio_pending_kind (graph_editor_active->pending_kind)
#define audio_pending_profile (graph_editor_active->pending_profile)
#define audio_pending_timer (graph_editor_active->pending_timer)
#define audio_pending_snapshot (graph_editor_active->pending_snapshot)
#define audio_pending_draft_snapshot (graph_editor_active->pending_draft_snapshot)
#define audio_auto_paused_for_rejection (graph_editor_active->auto_paused_for_rejection)
#define audio_loaded (graph_editor_active->loaded)
#define audio_editable (graph_editor_active->editable)
#define audio_persistent (graph_editor_active->persistent)
#define audio_revision (graph_editor_active->server_revision)
#define audio_fetch_timer (graph_editor_active->fetch_timer)
#define audio_fetch_serial (graph_editor_active->fetch_serial)
#define audio_fetch_profile (graph_editor_active->fetch_profile)
#define audio_fetch_owner (graph_editor_active->fetch_owner)
static gboolean server_focus_loaded_block(const char *block_id);
static void audio_focus_finish(const char *message) {
   g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
   audio_status_set(message);
}
static void audio_fetch_stop(void) {
   if (audio_fetch_timer) {
      g_source_remove(audio_fetch_timer);
      audio_fetch_timer = 0;
   }
}
static gboolean audio_fetch_timed_out(gpointer user) {
   graph_editor_state_t *state=user;
   state->fetch_timer=0;
   if (!state->loaded && GTK_IS_LABEL(state->fetch_status)) {
      const gboolean relayed = *state->fetch_owner != '\0';
      gchar *target = relayed ? g_strdup_printf("%s via %s", state->fetch_owner,
                                               state->fetch_profile) :
                               g_strdup(state->fetch_profile);
      gchar *message = g_strdup_printf(
         "PCM graph request to %s timed out after 15 seconds%s%s. %s Then click Refresh.",
         target, state->focus_block_id ? " while looking for " : "",
         state->focus_block_id ? state->focus_block_id : "",
         relayed ? "Check that the relay and destination server are reachable."
                 : "Check that the server is connected and responding.");
      gtk_label_set_text(GTK_LABEL(state->fetch_status), message);
      Log(LOG_WARN, "gtk.server-routing", "%s", message);
      g_free(message);
      g_free(target);
      g_clear_pointer(&state->focus_block_id, g_free);
   }
   return G_SOURCE_REMOVE;
}
/* Display a verified relay rejection at the graph which requested it.
 * Error events are delivered on the GTK domain, not the core worker. */
static void audio_remote_error(const char *event, const char *payload,
                               rrconn_t *connection, void *unused) {
   (void)event;
   (void)connection;
   (void)unused;
   if (!audio_fetch_timer || audio_loaded || !*audio_owner || !*audio_profile)
      return;
   dict *notice = payload ? json2dict(payload) : NULL;
   if (!notice) return;
   const char *profile = dict_get(notice, "profile", "");
   const char *reason = dict_get(notice, "reason", "");
   if (!g_strcmp0(profile, audio_fetch_profile) &&
       !g_strcmp0(profile, audio_profile) &&
       !g_strcmp0(audio_owner, audio_fetch_owner) &&
       !g_strcmp0(selected(), audio_profile) && *reason) {
      audio_fetch_stop();
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      gchar *message = g_strdup_printf("Linked server routing rejected: %s", reason);
      audio_status_set(message);
      g_free(message);
   }
   dict_free(notice);
}
/* The second dialog belongs to one acknowledged Add Rig, never to the
 * first rig in the catalog or a subsequently selected server. */
static char audio_add_card_alias[64], audio_add_card_profile[128];
/* Defer a rig's selected endpoints only for the same rrserver identity. */
static char audio_add_card_owner[37];
static char audio_add_card_uuid[64];
static guint audio_add_card_page, audio_add_card_timer;
static gint64 audio_add_card_deadline;
/* An Add Rig may select existing graph endpoints. Index + identity are
 * checked again after the server acknowledges and publishes its new revision. */
static gint audio_add_capture_choice = -1, audio_add_sink_choice = -1;
static char audio_add_capture_name[256], audio_add_sink_name[256];
static guint audio_add_capture_slot;
static void audio_add_card_clear(void) {
   if (audio_add_card_timer) {
      g_source_remove(audio_add_card_timer);
      audio_add_card_timer = 0;
   }
   audio_add_card_alias[0] = audio_add_card_profile[0] = audio_add_card_uuid[0] = 0;
   audio_add_card_owner[0] = 0;
   audio_add_card_page = 0;
   audio_add_card_deadline = 0;
   audio_add_capture_choice = audio_add_sink_choice = -1;
   audio_add_capture_name[0] = audio_add_sink_name[0] = 0;
   audio_add_capture_slot = 0;
}
static void audio_history_warn_submitted(const char *snapshot, const char *message);
/* Ordinary graph edits are revisioned live by default. Device configuration
 * changes require explicit APPLY; no global live-edit mode switch. */
static gboolean audio_pending_timed_out(gpointer user) {
   graph_editor_state_t *owner=user;
   owner->pending_timer=0;
   /* The sending tab still owns its transaction if another widget is mapped.
    * Only UI refresh/history callbacks still require the active controller. */
   if (owner!=graph_editor_active) {
      if (!strcmp(owner->pending_kind,"routing"))
         owner->auto_paused_for_rejection=TRUE;
      owner->pending_kind[0]=0;
      if (remote_host_tabs) {
         for (guint i=0;i<remote_host_tabs->len;i++) {
            remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
            if (host->editor_state==owner) host->release_after_apply=FALSE;
         }
      }
      g_clear_pointer(&owner->pending_snapshot,g_free);
      g_clear_pointer(&owner->pending_draft_snapshot,g_free);
      return G_SOURCE_REMOVE;
   }
   if (!strcmp(audio_pending_kind, "backend")) {
      audio_add_card_clear();
   }
   if (*audio_pending_kind && audio_status && !g_strcmp0(audio_profile, audio_pending_profile) &&
       !g_strcmp0(selected(), audio_pending_profile)) {
      audio_status_set(
         !g_strcmp0(audio_pending_kind, "delete")
            ? "No rig-delete result from rrserver yet. Refresh the rig inventory before trying again."
            : !g_strcmp0(audio_pending_kind, "backend")
            ? "No rig/backend result from rrserver yet. Check server logs; Refresh to confirm the live rig catalog."
            : "No graph-apply result from rrserver yet. The edit may have been saved; check server logs before retrying Apply.");
   }
   if (!g_strcmp0(audio_pending_kind, "routing") && audio_pending_snapshot &&
       !g_strcmp0(audio_profile, audio_pending_profile) &&
       !g_strcmp0(selected(), audio_pending_profile)) {
      /* An unacknowledged write is neither success nor rejection. Do not
       * automatically issue another CAS PUT against an unknown revision. */
      audio_auto_paused_for_rejection = TRUE;
      audio_history_warn_submitted(audio_pending_draft_snapshot ?
            audio_pending_draft_snapshot : audio_pending_snapshot,
         "Apply acknowledgment timed out; server may have saved this graph. "
         "Automatic Apply paused. Refresh server state before retrying.");
   }
   audio_pending_kind[0] = 0;
   if (owner==graph_editor_active) {
      remote_host_tab_t *host=remote_host_active_session();
      if (host) host->release_after_apply=FALSE;
   }
   g_clear_pointer(&audio_pending_snapshot, g_free);
   g_clear_pointer(&audio_pending_draft_snapshot, g_free);
   return G_SOURCE_REMOVE;
}
static void audio_pending_stop(const char *kind) {
   if (kind && g_strcmp0(kind, audio_pending_kind))
      return;
   if (audio_pending_timer) {
      g_source_remove(audio_pending_timer);
      audio_pending_timer = 0;
   }
   audio_pending_kind[0] = 0;
   g_clear_pointer(&audio_pending_snapshot, g_free);
   g_clear_pointer(&audio_pending_draft_snapshot, g_free);
}
static void audio_pending_start(const char *kind) {
   audio_pending_stop(NULL);
   g_strlcpy(audio_pending_profile, audio_profile, sizeof(audio_pending_profile));
   g_strlcpy(graph_editor_active->pending_owner,audio_owner,
             sizeof(graph_editor_active->pending_owner));
   graph_editor_active->pending_base_revision=audio_revision;
   g_strlcpy(audio_pending_kind, kind, sizeof(audio_pending_kind));
   /* Live hardware/backend reloads may outlast the network round trip.
    * This only affects feedback; the server remains authoritative. */
   audio_pending_timer = g_timeout_add_seconds(15, audio_pending_timed_out,
                                               graph_editor_active);
}
static void server_marks_save(void) {
   if (!server_marks || !*audio_profile) {
      return;
   }
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, audio_view_identity(), -1);
   char *key = g_strdup_printf("server.audio.annotations.%s.page.%u", hash, audio_active_page);
   char *snapshot = rr_marks_dump(server_marks);
   rrclient_database_setting_set(key, snapshot);
   g_free(snapshot);
   g_free(key);
   g_free(hash);
}
static void server_marks_reload(void) {
   if (!server_marks || !*audio_profile) {
      return;
   }
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, audio_view_identity(), -1);
   char *key = g_strdup_printf("server.audio.annotations.%s.page.%u", hash, audio_active_page);
   char *snapshot = rrclient_database_setting_get(key);
   /* Migrate the old single-page server annotation layer to Page 1. */
   if (!snapshot && audio_active_page == 1) {
      char *legacy = g_strdup_printf("server.audio.annotations.%s", hash);
      snapshot = rrclient_database_setting_get(legacy);
      g_free(legacy);
   }
   if (snapshot) {
      (void)rr_marks_load(server_marks, snapshot);
   } else {
      GPtrArray *empty = g_ptr_array_new_with_free_func(rr_mark_free);
      g_ptr_array_unref(server_marks->items);
      server_marks->items = empty;
      server_marks->active = NULL;
   }
   g_free(snapshot);
   g_free(key);
   g_free(hash);
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
static void server_marks_changed(gpointer unused) {
   (void)unused;
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
static void server_annotations_set_visible(gboolean visible) {
   server_annotations_visible = visible;
   if (!visible && server_marks) {
      rr_marks_release(server_marks);
      server_marks->tool = RR_MARK_SELECT;
   }
   rrclient_database_setting_set("server.audio.annotation-tools-visible", visible ? "true" : "false");
}
static void server_mark_edit_label(RRMark *mark) {
   GtkWidget *dialog = gtk_dialog_new_with_buttons(mark->kind == RR_MARK_GROUP ? "Section title" : "Text note", NULL, GTK_DIALOG_MODAL, "_Cancel",
                                                   GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *entry = gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(entry), 240);
   gtk_entry_set_text(GTK_ENTRY(entry), mark->text ? mark->text : "");
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT) {
      rr_marks_checkpoint(server_marks);
      g_free(mark->text);
      mark->text = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
      server_marks_save();
      server_marks_changed(NULL);
   }
   gtk_widget_destroy(dialog);
}
static gboolean server_mark_press(GdkEventButton *event) {
   if (!server_annotations_visible || !server_marks || event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   double x = event->x / audio_zoom, y = event->y / audio_zoom;
   if (event->type == GDK_2BUTTON_PRESS && server_marks->tool == RR_MARK_SELECT) {
      for (gint i = (gint)server_marks->items->len - 1; i >= 0; i--) {
         RRMark *mark = g_ptr_array_index(server_marks->items, i);
         if ((mark->kind == RR_MARK_LABEL || mark->kind == RR_MARK_GROUP) && rr_mark_hit(mark, x, y, 8.)) {
            server_mark_edit_label(mark);
            return TRUE;
         }
      }
   }
   if (event->type != GDK_BUTTON_PRESS) {
      return FALSE;
   }
   gboolean clicked = rr_marks_press(server_marks, x, y, (event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0);
   if (clicked) {
      server_marks_save();
   }
   return clicked;
}
static gboolean server_mark_motion(GdkEventMotion *event) {
   return server_annotations_visible && server_marks && server_marks->dragging &&
          rr_marks_motion(server_marks, event->x / audio_zoom, event->y / audio_zoom, (event->state & GDK_SHIFT_MASK) != 0);
}
static gboolean server_mark_release(GdkEventButton *event) {
   if (!server_annotations_visible || !server_marks || !server_marks->dragging || event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   rr_marks_release(server_marks);
   server_marks_save();
   return TRUE;
}

static GtkWidget *audio_wire_sag_spin;
static gulong audio_wire_sag_handler;
static GtkWidget *audio_shadow_spins[4], *audio_shadows_enabled;
static gboolean audio_shadow_updating;
static void audio_shadows_enabled_toggled(GtkToggleButton *toggle, gpointer unused) {
   (void)unused;
   if (!audio_shadow_updating)
      rr_gtk_routing_shadows_enabled_set(gtk_toggle_button_get_active(toggle));
}
void gtk_server_routing_shadows_enabled_sync(gboolean enabled) {
   audio_shadow_updating = TRUE;
   if (GTK_IS_TOGGLE_BUTTON(audio_shadows_enabled))
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(audio_shadows_enabled), enabled);
   audio_shadow_updating = FALSE;
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
static void audio_wire_sag_changed(GtkSpinButton *, gpointer);
static void audio_shadows_changed(GtkSpinButton *spin, gpointer unused) {
   (void)spin; (void)unused;
   if (audio_shadow_updating) return;
   for (guint i = 0; i < G_N_ELEMENTS(audio_shadow_spins); i++)
      if (!GTK_IS_SPIN_BUTTON(audio_shadow_spins[i])) return;
   rr_gtk_routing_shadows_set(
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_shadow_spins[0])),
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_shadow_spins[1])),
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_shadow_spins[2])),
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_shadow_spins[3])));
}
void gtk_server_routing_shadows_sync(double block_size, double block_offset,
                                     double wire_size, double wire_offset) {
   const double values[4] = {block_size, block_offset, wire_size, wire_offset};
   audio_shadow_updating = TRUE;
   for (guint i = 0; i < G_N_ELEMENTS(values); i++)
      if (GTK_IS_SPIN_BUTTON(audio_shadow_spins[i]) &&
          fabs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_shadow_spins[i])) - values[i]) > .0001)
         gtk_spin_button_set_value(GTK_SPIN_BUTTON(audio_shadow_spins[i]), values[i]);
   audio_shadow_updating = FALSE;
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
/* Called by the single persistent preference, including changes made while
 * the Remote tab is open. Recompute bounds from the shared scaled heights. */
void gtk_server_routing_text_scale_sync(void) {
   audio_size_canvas();
}
static void server_wire_knob_toggled(GtkToggleButton *toggle, gpointer unused) {
   (void)unused;
   gtk_patchbay_wire_knob_set_visible(gtk_toggle_button_get_active(toggle));
}
void gtk_server_routing_wire_sag_sync(double sag) {
   if (!isfinite(sag)) {
      return;
   }
   sag = CLAMP(sag, 0., 240.);
   if (GTK_IS_SPIN_BUTTON(audio_wire_sag_spin) && fabs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(audio_wire_sag_spin)) - sag) > 0.0001) {
      if (audio_wire_sag_handler) {
         g_signal_handler_block(audio_wire_sag_spin, audio_wire_sag_handler);
      }
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(audio_wire_sag_spin), sag);
      if (audio_wire_sag_handler) {
         g_signal_handler_unblock(audio_wire_sag_spin, audio_wire_sag_handler);
      }
   }
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}

typedef struct {
   char id[64], alias[64];
   bool has_rx, has_tx;
   unsigned hq_rate;
   unsigned transport_rx_rate, transport_tx_rate;
   unsigned transport_rx_channels, transport_tx_channels;
   char transport_rx_codec[8], transport_tx_codec[8];
   char backend_type[64], backend_connection[24];
   char backend_version[80], backend_last_error[192], backend_last_reply[32];
   char capture_device[256], playback_device[256];
   char capture_runtime[16], playback_runtime[16];
   char backend_device[256], backend_model[64], backend_baud[24];
   char tci_listen_url[256],tci_listen_cert[256],tci_listen_key[256];
   char tci_ca_file[256],tci_pin_sha256[80];
   guint tci_audio_channels,tci_iq_rate,tci_waterfall_fps;
   gboolean tci_audio_enabled,tci_iq_enabled,tci_tx_resample,tci_insecure_remote;
   char backend_vfos[64];
   char rig_name[128], reconnect_interval[16], state_interval[16], hamlib_timeout[16], flrig_timeout[16], flrig_ptt_max[16], ptt_watchdog[16];
   char audio_rate[16];
   gboolean rx_independent, audio_per_vfo;
   gboolean backend_tx_enabled;
   char record_rx[8], record_tx[8];
   gboolean backend_enabled, room_key_set;
   gboolean network_frames_valid;
   guint64 network_rx_deliveries, network_tx_received;
} rr_server_audio_rig_view_t;
static GPtrArray *audio_rigs;
static GPtrArray *audio_factory_rows;
static char audio_factory_profile[128],audio_factory_owner[64];
static gboolean audio_factory_ready;
/* Live status is never written to the v5 graph or undo history. The server
 * pushes only changed runtime values while SrvRouting is mapped. */
#define SERVER_STATUS_HZ_KEY "server.audio.runtime-status-hz"
static double audio_status_hz = 1.;
static GHashTable *audio_tone_status;
static gint64 audio_tone_status_us;
static guint audio_tone_status_expiry;
static gboolean audio_tone_status_expire(gpointer unused) {
   (void)unused;
   audio_tone_status_expiry = 0;
   audio_tone_status_us = 0;
   if (audio_tone_status) {
      g_hash_table_remove_all(audio_tone_status);
   }
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
   return G_SOURCE_REMOVE;
}
static void audio_tone_status_clear(void) {
   if (audio_tone_status_expiry) {
      g_source_remove(audio_tone_status_expiry);
   }
   audio_tone_status_expire(NULL);
}
static GtkWidget *audio_status_rate_note;
static guint audio_status_rate_timer;
/* The inventory comes from the selected server's rrsdr process, not from
 * GTK's local host. Keep serials as opaque USB identities. */
typedef struct {
   char serial[256], manufacturer[256], product[256];
} server_sdr_device_t;
static GPtrArray *audio_sdr_devices;
static gboolean audio_sdr_pending, audio_sdr_open_on_end;
/* The catalog is owned by rrserver, not by the GTK chooser. A normal Add
 * reads the cached catalog; Scan forces rrsdr --list and republishes it. */
static void audio_sdr_request(gboolean force, gboolean open_dialog) {
   if (!audio_loaded || !*audio_profile) {
      if (audio_status) {
         audio_status_set( "Select a connected server and Refresh routing before scanning RTL-SDRs.");
      }
      return;
   }
   if (audio_sdr_pending) {
      return;
   }
   audio_sdr_pending = TRUE;
   audio_sdr_open_on_end = open_dialog;
   if (!routing_admin_command_event(audio_status, audio_profile, force ? "sdr-devices-rescan" : "sdr-devices-list", "", NULL, NULL)) {
      audio_sdr_pending = FALSE;
      audio_sdr_open_on_end = FALSE;
      audio_status_set( "Could not request the selected server's RTL-SDR catalog.");
   } else {
      audio_status_set( force ? "Scanning server USB RTL-SDR hardware…" : "Reading the server's RTL-SDR hardware catalog…");
   }
}
static void audio_sdr_discover(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   audio_sdr_request(FALSE, TRUE);
}
static void audio_native_plugin_rescan(GtkButton *button,gpointer user) {
   (void)button;(void)user;
   if(!*audio_profile)return;
   if(routing_admin_command_event(audio_status,audio_profile,
                                 "block-plugins-rescan","",NULL,NULL))
      audio_status_set("Requesting server plugin inventory rescan…");
}
static void audio_sdr_rescan(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   /* A manual hardware scan updates the catalog/status, but does not
    * unexpectedly launch the Add dialog. */
   audio_sdr_request(TRUE, FALSE);
}
/* All hardware fields go to the owning server; the GUI never opens USB
 * devices or runs rrsdr locally. A saved source becomes a separate RX-only
 * PCM block on the next graph refresh. */
static GtkWidget *audio_sdr_form_row(GtkWidget *grid, int n, const char *label, GtkWidget *value) {
   GtkWidget *caption = gtk_label_new(label);
   gtk_widget_set_halign(caption, GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid), caption, 0, n, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), value, 1, n, 1, 1);
   gtk_widget_set_hexpand(value, TRUE);
   return value;
}
static void audio_sdr_setup_dialog(void) {
   guint available = audio_sdr_devices ? audio_sdr_devices->len : 0;
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Add remote RTL-SDR receiver", NULL, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Save receiver",
                                                   GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *intro = gtk_label_new(available ? "Choose an RTL-SDR discovered by the connected server. "
                                                "Each 16 kHz RX slice has its own mixer, codec and subscriber transport. "
                                                "For another slice on the same USB stick, choose sdr0.slice1 "
                                                "with identical center frequency, PPM and tuner gain."
                                              : "No RTL-SDR hardware is in this server's catalog. Plug in a receiver "
                                                "or use Scan RTL-SDRs to refresh the physical USB inventory.");
   gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(intro), 56);
   gtk_label_set_xalign(GTK_LABEL(intro), 0.);
   gtk_box_pack_start(GTK_BOX(box), intro, FALSE, FALSE, 8);
   GtkWidget *grid = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
   gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 6);
   GtkWidget *serial = audio_sdr_form_row(grid, 0, "Detected RTL-SDR", gtk_combo_box_text_new());
   for (guint i = 0; i < available; i++) {
      const server_sdr_device_t *device = g_ptr_array_index(audio_sdr_devices, i);
      gchar *label = g_strdup_printf("%s · %s (%s)", device->manufacturer, device->product, device->serial);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial), device->serial, label);
      g_free(label);
   }
   if (available) {
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial), 0);
   }
   GtkWidget *name = audio_sdr_form_row(grid, 1, "Slice name (sdr0, sdr0.slice1…)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(name), "sdr0");
   GtkWidget *center = audio_sdr_form_row(grid, 3, "Hardware center (Hz)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(center), "146520000");
   GtkWidget *tuned = audio_sdr_form_row(grid, 4, "Slice frequency (Hz)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(tuned), "146520000");
   GtkWidget *mode = audio_sdr_form_row(grid, 5, "Demodulation", gtk_combo_box_text_new());
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), "NFM", "NFM");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), "AM", "AM");
   gtk_combo_box_set_active(GTK_COMBO_BOX(mode), 0);
   GtkWidget *ppm = audio_sdr_form_row(grid, 6, "PPM correction", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(ppm), "0");
   GtkWidget *gain = audio_sdr_form_row(grid, 7, "Tuner gain (0.1 dB, -1 = auto)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(gain), "-1");
   GtkWidget *notice = gtk_label_new("The RTL-SDR slice is RX-only and cannot enable PTT. "
                                     "Each slice owns an independent 16 kHz RX mixer, codec and network "
                                     "transport. No physical rig or PTT connection is required.");
   gtk_label_set_line_wrap(GTK_LABEL(notice), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(notice), 56);
   rr_gtk_status_watch(notice,"gtk.srvrouting.slice",LOG_INFO);
   gtk_box_pack_start(GTK_BOX(box), notice, FALSE, FALSE, 8);
   /* The server still validates every field and USB identity. An empty
    * inventory is not proof the hardware is absent. */
   gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, available > 0 && audio_editable);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   while (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT) {
      const char *selected_serial = gtk_combo_box_get_active_id(GTK_COMBO_BOX(serial));
      if (!selected_serial || !*selected_serial) {
         gtk_label_set_text(GTK_LABEL(notice), "Select a discovered RTL-SDR.");
         continue;
      }
      GKeyFile *file = g_key_file_new();
      g_key_file_set_string(file, "sdr", "name", gtk_entry_get_text(GTK_ENTRY(name)));
      g_key_file_set_string(file, "sdr", "serial", selected_serial);
      g_key_file_set_string(file, "sdr", "center_hz", gtk_entry_get_text(GTK_ENTRY(center)));
      g_key_file_set_string(file, "sdr", "tune_hz", gtk_entry_get_text(GTK_ENTRY(tuned)));
      g_key_file_set_string(file, "sdr", "mode", gtk_combo_box_get_active_id(GTK_COMBO_BOX(mode)));
      g_key_file_set_string(file, "sdr", "ppm", gtk_entry_get_text(GTK_ENTRY(ppm)));
      g_key_file_set_string(file, "sdr", "gain", gtk_entry_get_text(GTK_ENTRY(gain)));
      gchar *payload = g_key_file_to_data(file, NULL, NULL);
      g_key_file_unref(file);
      gboolean sent = payload && routing_admin_command_event(audio_status, audio_profile, "sdr-configure", payload, NULL, NULL);
      g_free(payload);
      if (sent) {
         audio_status_set( "RTL-SDR configuration sent; updating graph after server confirmation.");
         break;
      }
      gtk_label_set_text(GTK_LABEL(notice), "Could not submit the SDR configuration to this server.");
   }
   gtk_widget_destroy(dialog);
}
typedef struct {
   char name[32], serial[128], rig_alias[64], mode[8], center[24], tune[24];
   gboolean online, connected;
} server_sdr_status_t;
static GPtrArray *audio_sdr_status_rows;
static void audio_sdr_status_request(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   if (!audio_loaded || !*audio_profile) {
      return;
   }
   if (!routing_admin_command_event(audio_status, audio_profile, "sdr-config-list", "", NULL, NULL) && audio_status) {
      audio_status_set( "Cannot request managed SDR inventory.");
   }
}
static gboolean audio_sdr_status_result(const char *action, dict *row, const char *profile) {
   if (g_strcmp0(profile, audio_profile) || g_strcmp0(selected(), audio_profile)) {
      return TRUE;
   }
   if (!strcmp(action, "begin")) {
      if (!audio_sdr_status_rows) {
         audio_sdr_status_rows = g_ptr_array_new_with_free_func(g_free);
      } else {
         g_ptr_array_set_size(audio_sdr_status_rows, 0);
      }
   } else if (!strcmp(action, "row") && row) {
      if (!audio_sdr_status_rows || audio_sdr_status_rows->len >= 8) {
         return TRUE;
      }
      server_sdr_status_t *item = g_new0(server_sdr_status_t, 1);
      g_strlcpy(item->name, dict_get(row, "name", ""), sizeof(item->name));
      g_strlcpy(item->serial, dict_get(row, "serial", ""), sizeof(item->serial));
      g_strlcpy(item->rig_alias, dict_get(row, "rig_alias", ""), sizeof(item->rig_alias));
      g_strlcpy(item->center, dict_get(row, "center_hz", ""), sizeof(item->center));
      g_strlcpy(item->tune, dict_get(row, "tune_hz", ""), sizeof(item->tune));
      g_strlcpy(item->mode, dict_get(row, "mode", ""), sizeof(item->mode));
      item->online = !strcmp(dict_get(row, "online", "false"), "true");
      item->connected = !strcmp(dict_get(row, "connected", "false"), "true");
      g_ptr_array_add(audio_sdr_status_rows, item);
   } else if (!strcmp(action, "end")) {
      GtkWidget *dialog = gtk_dialog_new_with_buttons("Managed server RTL-SDR receivers", NULL, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE,
                                                      "_Remove selected", GTK_RESPONSE_ACCEPT, NULL);
      GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
      guint n = audio_sdr_status_rows ? audio_sdr_status_rows->len : 0;
      GtkWidget *list = gtk_combo_box_text_new();
      for (guint i = 0; i < n; i++) {
         const server_sdr_status_t *item = g_ptr_array_index(audio_sdr_status_rows, i);
         gchar *label = g_strdup_printf("%s · USB %s · %s %s Hz · %s", item->name, item->serial, item->mode, item->tune,
                                        item->connected ? "Receiving"
                                        : item->online  ? "Connecting"
                                                        : "Offline");
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(list), item->name, label);
         g_free(label);
      }
      if (n) {
         gtk_combo_box_set_active(GTK_COMBO_BOX(list), 0);
      }
      gtk_box_pack_start(GTK_BOX(box), list, FALSE, FALSE, 8);
      GtkWidget *tip = gtk_label_new(n ? "Receiving means this slice is connected and tuned. "
                                         "Its media channel, RX mixer, codec and transport are independent "
                                         "of all rigs; listeners join its SDR room and subscribe to its stream."
                                       : "No server SDR slices are configured. Use Remote RTL-SDR to add one.");
      gtk_label_set_line_wrap(GTK_LABEL(tip), TRUE);
      gtk_box_pack_start(GTK_BOX(box), tip, FALSE, FALSE, 8);
      gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, n > 0 && audio_editable);
      gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
      if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT) {
         const char *name = gtk_combo_box_get_active_id(GTK_COMBO_BOX(list));
         if (name && routing_admin_command_event(audio_status, audio_profile, "sdr-remove", name, NULL, NULL) && audio_status) {
            audio_status_set( "SDR removal requested; graph updates after server confirmation.");
         }
      }
      gtk_widget_destroy(dialog);
   } else if (!strcmp(action, "removed") && audio_status) {
      audio_status_set( "RTL-SDR receiver removed; updating Srv Routing graph…");
      audio_sdr_refresh_graph();
   }
   return TRUE;
}
static gboolean audio_sdr_inventory(const char *action, dict *row, const char *profile) {
   if (g_strcmp0(profile, audio_profile) || g_strcmp0(selected(), audio_profile)) {
      return TRUE;
   }
   if (!g_strcmp0(action, "begin")) {
      if (!audio_sdr_devices) {
         audio_sdr_devices = g_ptr_array_new_with_free_func(g_free);
      } else {
         g_ptr_array_set_size(audio_sdr_devices, 0);
      }
      return TRUE;
   }
   if (!g_strcmp0(action, "device") && row) {
      if (!audio_sdr_devices || audio_sdr_devices->len >= 64) {
         return TRUE;
      }
      const char *serial = dict_get(row, "serial", "");
      if (!*serial || strlen(serial) >= 256) {
         return TRUE;
      }
      server_sdr_device_t *device = g_new0(server_sdr_device_t, 1);
      g_strlcpy(device->serial, serial, sizeof(device->serial));
      g_strlcpy(device->manufacturer, dict_get(row, "manufacturer", ""), sizeof(device->manufacturer));
      g_strlcpy(device->product, dict_get(row, "product", ""), sizeof(device->product));
      g_ptr_array_add(audio_sdr_devices, device);
      return TRUE;
   }
   if (!g_strcmp0(action, "changed")) {
      /* Hotplug updates never open an unsolicited modal dialog. */
      if (!audio_sdr_pending) {
         audio_sdr_request(FALSE, FALSE);
      }
   } else if (!g_strcmp0(action, "end")) {
      audio_sdr_pending = FALSE;
      if (audio_status) {
         gchar *message = g_strdup_printf("%u RTL-SDR device(s) available in server catalog.", audio_sdr_devices ? audio_sdr_devices->len : 0);
         audio_status_set( message);
         g_free(message);
      }
      if (audio_sdr_open_on_end) {
         audio_sdr_setup_dialog();
      }
      audio_sdr_open_on_end = FALSE;
   } else if (!g_strcmp0(action, "error") && row && audio_status) {
      audio_sdr_pending = FALSE;
      const char *message = dict_get(row, "message", "RTL-SDR enumeration failed");
      audio_status_set( message);
      if (audio_sdr_open_on_end) {
         audio_sdr_setup_dialog();
      }
      audio_sdr_open_on_end = FALSE;
   }
   return TRUE;
}
typedef struct {
   char id[128], name[96], rig_uuid[64];
   gboolean online, pcm_output, is_sdr;
   gboolean network_frames_valid;
   guint64 network_rx_deliveries;
   guint32 center_hz, tune_hz;
   unsigned modem_hq_rate, script_pcm_rate;
   gboolean modem_aprs;
   char mode[8];
} rr_server_audio_modem_view_t;
static GPtrArray *audio_modems;
static void audio_modems_clear(void) {
   if (!audio_modems) {
      audio_modems = g_ptr_array_new_with_free_func(g_free);
   } else {
      g_ptr_array_set_size(audio_modems, 0);
   }
}
/* Selected graph nodes are editor-owned and never transmitted as a mutation. */
#define audio_selected_nodes (graph_editor_active->selected_nodes)
#define audio_keyboard_move_mode (graph_editor_active->keyboard_move_mode)
static GHashTable *server_wire_highlights;
static void server_auto_highlight_changed(GtkToggleButton *, gpointer);
static GtkWidget *server_auto_highlight_check;
static gulong server_auto_highlight_handler;
static gboolean server_auto_highlight_enabled;
void gtk_server_routing_auto_highlight_sync(gboolean enabled) {
   server_auto_highlight_enabled = !!enabled;
   if (GTK_IS_TOGGLE_BUTTON(server_auto_highlight_check) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(server_auto_highlight_check)) != !!enabled) {
      if (server_auto_highlight_handler) {
         g_signal_handler_block(server_auto_highlight_check, server_auto_highlight_handler);
      }
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(server_auto_highlight_check), !!enabled);
      if (server_auto_highlight_handler) {
         g_signal_handler_unblock(server_auto_highlight_check, server_auto_highlight_handler);
      }
   }
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
static void server_auto_highlight_changed(GtkToggleButton *toggle, gpointer unused) {
   (void)unused;
   rr_gtk_routing_auto_highlight_set(gtk_toggle_button_get_active(toggle));
}

static GtkWidget *audio_scroller;

/* Shift-drag selects blocks wholly enclosed by the marquee.
 * Ctrl+Shift adds to the current selection, matching Client Routing. */
#define audio_marquee_active (graph_editor_active->marquee_active)
#define audio_marquee_additive (graph_editor_active->marquee_additive)
#define audio_marquee_x0 (graph_editor_active->marquee_x0)
#define audio_marquee_y0 (graph_editor_active->marquee_y0)
#define audio_marquee_x1 (graph_editor_active->marquee_x1)
#define audio_marquee_y1 (graph_editor_active->marquee_y1)
#define audio_marquee_base (graph_editor_active->marquee_base)
#define audio_marquee_marks_base (graph_editor_active->marquee_marks_base)
static void audio_marquee_update(void);
static void audio_marquee_end(void);
#define audio_panning (graph_editor_active->panning)
static double audio_push_threshold = 28.;
static guint audio_obstacle_mode = 2;
static gboolean audio_dock_enabled = TRUE;
static double audio_dock_capture = 18., audio_dock_release = 96., audio_dock_speed = 900.;
static gboolean server_rackbay_view;
static gboolean audio_edge_scroll_enabled = TRUE;
#define audio_patch_view (graph_editor_active->patch_view)
#define audio_patch_drag (graph_editor_active->patch_drag)
#define audio_group_controller (graph_editor_active->group_controller)
/* A title click selects the rig as a unit; the next block-body click must
 * break that implicit group selection without changing explicit multi-select. */
#define audio_rig_title_selection (graph_editor_active->rig_title_selection)
static void server_audio_motion_clear(void);
/* GTK adjustments are viewport adapters; RustyUI owns gesture math. */
static void audio_patch_read_view(void) {
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   rrui_patch_view_init(&audio_patch_view);
   /* Resize clamps the viewport: apply the current zoom first. */
   audio_patch_view.zoom = audio_zoom;
   rrui_patch_view_resize(&audio_patch_view, gtk_adjustment_get_upper(h) / audio_zoom, gtk_adjustment_get_upper(v) / audio_zoom,
                          gtk_adjustment_get_page_size(h), gtk_adjustment_get_page_size(v));
   audio_patch_view.x = gtk_adjustment_get_value(h);
   audio_patch_view.y = gtk_adjustment_get_value(v);
   rrui_patch_view_clamp(&audio_patch_view);
}
static void audio_patch_apply_view(void) {
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   gtk_adjustment_set_value(h, audio_patch_view.x);
   gtk_adjustment_set_value(v, audio_patch_view.y);
}
static void audio_pan_begin(GdkEventButton *event) {
   if (!audio_scroller) {
      return;
   }
   audio_patch_read_view();
   rrui_patch_pointer_down(&audio_patch_drag, &audio_patch_view, event->button, (event->state & GDK_MOD1_MASK) != 0, false, RRUI_PATCH_EMPTY, event->x_root,
                           event->y_root);
   audio_panning = audio_patch_drag.action == RRUI_PATCH_PAN;
}
static void audio_size_canvas(void);

/* Runtime readbacks can arrive before the revisioned graph snapshot and
 * its subsequent rig catalog. Preserve only bounded, session-local state,
 * never in the staged audio document, and apply it when the rig appears.
 * The server also sends a periodic readback heartbeat for lost updates. */
typedef struct {
   char capture[16], playback[16], backend[24];
   gint64 observed_us;
} audio_live_rig_state_t;
static GHashTable *audio_live_rig_states; /* rig UUID -> latest runtime tuple */
static void audio_live_rig_states_clear(void) {
   if (audio_live_rig_states)
      g_hash_table_remove_all(audio_live_rig_states);
}
static const audio_live_rig_state_t *audio_live_rig_state_get(const char *uuid) {
   const audio_live_rig_state_t *state = audio_live_rig_states ?
      g_hash_table_lookup(audio_live_rig_states, uuid) : NULL;
   return state && g_get_monotonic_time() - state->observed_us < 15000000 ?
      state : NULL;
}
static void audio_live_rig_state_observe(const char *id, const char *capture,
                                        const char *playback, const char *backend) {
   if (!audio_live_rig_states)
      audio_live_rig_states = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                   g_free, g_free);
   audio_live_rig_state_t *state = g_new0(audio_live_rig_state_t, 1);
   g_strlcpy(state->capture, capture, sizeof(state->capture));
   g_strlcpy(state->playback, playback, sizeof(state->playback));
   g_strlcpy(state->backend, backend, sizeof(state->backend));
   state->observed_us = g_get_monotonic_time();
   g_hash_table_replace(audio_live_rig_states, g_strdup(id), state);
}
static void audio_rigs_clear(void) {
   server_audio_motion_clear();
   audio_modems_clear();
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   if (server_wire_highlights) {
      g_hash_table_remove_all(server_wire_highlights);
   }
   audio_marquee_active = FALSE;
   g_clear_pointer(&audio_marquee_marks_base, g_hash_table_unref);
   audio_panning = FALSE;
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   if (!audio_rigs) {
      audio_rigs = g_ptr_array_new_with_free_func(g_free);
   } else {
      g_ptr_array_set_size(audio_rigs, 0);
   }
   if (audio_canvas) {
      gtk_widget_set_size_request(audio_canvas, 760, 340);
      gtk_widget_queue_draw(audio_canvas);
   }
}
static void audio_place_new_rig_if_ready(guint index, const char *uuid);
static void audio_rig_update(dict *row) {
   const char *id = dict_get(row, "id", "");
   const char *alias = dict_get(row, "alias", "");
   if (!*id || !*alias || strlen(id) >= 64 || strlen(alias) >= 64) {
      return;
   }
   if (!audio_rigs) {
      audio_rigs_clear();
   }
   for (guint i = 0; i < audio_rigs->len; i++) {
      rr_server_audio_rig_view_t *existing = g_ptr_array_index(audio_rigs, i);
      if (!strcmp(existing->id, id)) {
         /* A repeated inventory row is new authoritative backend metadata,
          * not a duplicate to discard. Keep a newer live status tuple when
          * one arrived between the graph snapshot and this catalog row. */
         const audio_live_rig_state_t *live = audio_live_rig_state_get(id);
         g_strlcpy(existing->backend_type,
                   dict_get(row, "backend_type", existing->backend_type),
                   sizeof(existing->backend_type));
         g_strlcpy(existing->backend_connection,
                   live ? live->backend :
                   dict_get(row, "backend_connection", existing->backend_connection),
                   sizeof(existing->backend_connection));
         g_strlcpy(existing->capture_runtime,
                   live ? live->capture :
                   dict_get(row, "capture_runtime", existing->capture_runtime),
                   sizeof(existing->capture_runtime));
         g_strlcpy(existing->playback_runtime,
                   live ? live->playback :
                   dict_get(row, "playback_runtime", existing->playback_runtime),
                   sizeof(existing->playback_runtime));
         g_strlcpy(existing->backend_version,
                   dict_get(row, "backend_version", existing->backend_version),
                   sizeof(existing->backend_version));
         g_strlcpy(existing->backend_last_error,
                   dict_get(row, "backend_last_error", existing->backend_last_error),
                   sizeof(existing->backend_last_error));
         g_strlcpy(existing->backend_last_reply,
                   dict_get(row, "backend_last_reply", existing->backend_last_reply),
                   sizeof(existing->backend_last_reply));
         existing->backend_enabled = dict_get_bool(row, "backend_enabled", existing->backend_enabled);
         existing->backend_tx_enabled = dict_get_bool(row, "backend_tx_enabled", existing->backend_tx_enabled);
         g_strlcpy(existing->tci_listen_url,dict_get(row,"tci_listen_url",existing->tci_listen_url),
                   sizeof(existing->tci_listen_url));
         g_strlcpy(existing->tci_listen_cert,dict_get(row,"tci_listen_cert",existing->tci_listen_cert),
                   sizeof(existing->tci_listen_cert));
         g_strlcpy(existing->tci_listen_key,dict_get(row,"tci_listen_key",existing->tci_listen_key),
                   sizeof(existing->tci_listen_key));
         g_strlcpy(existing->tci_ca_file,dict_get(row,"tci_ca_file",existing->tci_ca_file),
                   sizeof(existing->tci_ca_file));
         g_strlcpy(existing->tci_pin_sha256,dict_get(row,"tci_pin_sha256",existing->tci_pin_sha256),
                   sizeof(existing->tci_pin_sha256));
         existing->tci_tx_resample=dict_get_bool(row,"tci_tx_resample",TRUE);
         existing->tci_audio_enabled=dict_get_bool(row,"tci_audio_enabled",TRUE);
         existing->tci_iq_enabled=dict_get_bool(row,"tci_iq_enabled",TRUE);
         existing->tci_iq_rate=(guint)dict_get_ulong(row,"tci_iq_rate",48000);
         existing->tci_waterfall_fps=(guint)dict_get_ulong(row,"tci_waterfall_fps",5);
         existing->tci_audio_channels=(guint)dict_get_ulong(row,
                                      "tci_audio_channels",1);
         if(existing->tci_audio_channels!=2u)existing->tci_audio_channels=1u;
         existing->tci_insecure_remote=dict_get_bool(row,"tci_insecure_remote",existing->tci_insecure_remote);
         const char *record_rx = dict_get(row, "record_rx", NULL);
         const char *record_tx = dict_get(row, "record_tx", NULL);
         if (record_rx && record_tx) {
            g_strlcpy(existing->record_rx, record_rx, sizeof(existing->record_rx));
            g_strlcpy(existing->record_tx, record_tx, sizeof(existing->record_tx));
         }
         existing->transport_rx_rate = (unsigned)dict_get_ulong(row, "transport_rx_rate_hz", existing->transport_rx_rate);
         existing->transport_tx_rate = (unsigned)dict_get_ulong(row, "transport_tx_rate_hz", existing->transport_tx_rate);
         existing->transport_rx_channels = (unsigned)dict_get_ulong(row, "transport_rx_channels", existing->transport_rx_channels);
         existing->transport_tx_channels = (unsigned)dict_get_ulong(row, "transport_tx_channels", existing->transport_tx_channels);
         g_strlcpy(existing->transport_rx_codec, dict_get(row, "transport_rx_codec", existing->transport_rx_codec),
                   sizeof(existing->transport_rx_codec));
         g_strlcpy(existing->transport_tx_codec, dict_get(row, "transport_tx_codec", existing->transport_tx_codec),
                   sizeof(existing->transport_tx_codec));
         if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
         return;
      }
   }
   /* Selection indices and persisted v5 positions are bounded by the same
    * shared routing model. Ignore a larger or malformed remote catalog. */
   if (audio_rigs->len >= RR_AUDIO_ROUTE_MAX_RIGS) {
      return;
   }
   rr_server_audio_rig_view_t *view = g_new0(rr_server_audio_rig_view_t, 1);
   g_strlcpy(view->id, id, sizeof(view->id));
   g_strlcpy(view->alias, alias, sizeof(view->alias));
   g_strlcpy(view->backend_type, dict_get(row, "backend_type", "unknown"), sizeof(view->backend_type));
   g_strlcpy(view->backend_connection, dict_get(row, "backend_connection", "connecting"), sizeof(view->backend_connection));
   g_strlcpy(view->backend_version, dict_get(row, "backend_version", ""), sizeof(view->backend_version));
   g_strlcpy(view->backend_last_error, dict_get(row, "backend_last_error", ""), sizeof(view->backend_last_error));
   g_strlcpy(view->backend_last_reply, dict_get(row, "backend_last_reply", "0"), sizeof(view->backend_last_reply));
   g_strlcpy(view->backend_device, dict_get(row, "backend_device", ""), sizeof(view->backend_device));
   g_strlcpy(view->backend_model, dict_get(row, "backend_model", ""), sizeof(view->backend_model));
   g_strlcpy(view->backend_baud, dict_get(row, "backend_baud", "38400"), sizeof(view->backend_baud));
   g_strlcpy(view->tci_listen_url,dict_get(row,"tci_listen_url",""),
             sizeof(view->tci_listen_url));
   g_strlcpy(view->tci_listen_cert,dict_get(row,"tci_listen_cert",""),
             sizeof(view->tci_listen_cert));
   g_strlcpy(view->tci_listen_key,dict_get(row,"tci_listen_key",""),
             sizeof(view->tci_listen_key));
   g_strlcpy(view->tci_ca_file,dict_get(row,"tci_ca_file",""),
             sizeof(view->tci_ca_file));
   g_strlcpy(view->tci_pin_sha256,dict_get(row,"tci_pin_sha256",""),
             sizeof(view->tci_pin_sha256));
   view->tci_tx_resample=dict_get_bool(row,"tci_tx_resample",TRUE);
   view->tci_audio_enabled=dict_get_bool(row,"tci_audio_enabled",TRUE);
   view->tci_iq_enabled=dict_get_bool(row,"tci_iq_enabled",TRUE);
   view->tci_iq_rate=(guint)dict_get_ulong(row,"tci_iq_rate",48000);
   view->tci_waterfall_fps=(guint)dict_get_ulong(row,"tci_waterfall_fps",5);
   view->tci_audio_channels=(guint)dict_get_ulong(row,"tci_audio_channels",1);
   if(view->tci_audio_channels!=2u)view->tci_audio_channels=1u;
   view->tci_insecure_remote=dict_get_bool(row,"tci_insecure_remote",TRUE);
   g_strlcpy(view->backend_vfos, dict_get(row, "backend_vfos", "A B"), sizeof(view->backend_vfos));
   view->backend_tx_enabled = !strcmp(dict_get(row, "backend_tx_enabled", "false"), "true");
   g_strlcpy(view->record_rx, dict_get(row, "record_rx", ""), sizeof(view->record_rx));
   g_strlcpy(view->record_tx, dict_get(row, "record_tx", ""), sizeof(view->record_tx));
   view->backend_enabled = dict_get_bool(row, "backend_enabled", TRUE);
   view->room_key_set = dict_get_bool(row, "room_key_set", FALSE);
   g_strlcpy(view->rig_name, dict_get(row, "rig_name", alias), sizeof(view->rig_name));
   g_strlcpy(view->reconnect_interval, dict_get(row, "reconnect_interval", "30"), sizeof(view->reconnect_interval));
   g_strlcpy(view->state_interval, dict_get(row, "state_interval", "15"), sizeof(view->state_interval));
   g_strlcpy(view->hamlib_timeout, dict_get(row, "hamlib_timeout", "250"), sizeof(view->hamlib_timeout));
   g_strlcpy(view->flrig_timeout, dict_get(row, "flrig_timeout", "2000"), sizeof(view->flrig_timeout));
   g_strlcpy(view->flrig_ptt_max, dict_get(row, "flrig_ptt_max", "300000"), sizeof(view->flrig_ptt_max));
   g_strlcpy(view->ptt_watchdog, dict_get(row, "ptt_watchdog", "300000"), sizeof(view->ptt_watchdog));
   g_strlcpy(view->audio_rate, dict_get(row, "audio_rate", "48000"), sizeof(view->audio_rate));
   view->rx_independent = !strcmp(dict_get(row, "rx_independent", "false"), "true");
   view->audio_per_vfo = !strcmp(dict_get(row, "audio_per_vfo", "false"), "true");
   g_strlcpy(view->capture_device, dict_get(row, "capture_device", ""), sizeof(view->capture_device));
   g_strlcpy(view->playback_device, dict_get(row, "playback_device", ""), sizeof(view->playback_device));
   g_strlcpy(view->capture_runtime, dict_get(row, "capture_runtime", "unknown"), sizeof(view->capture_runtime));
   g_strlcpy(view->playback_runtime, dict_get(row, "playback_runtime", "unknown"), sizeof(view->playback_runtime));
   const audio_live_rig_state_t *latest = audio_live_rig_state_get(id);
   if (latest) {
      g_strlcpy(view->capture_runtime, latest->capture, sizeof(view->capture_runtime));
      g_strlcpy(view->playback_runtime, latest->playback, sizeof(view->playback_runtime));
      g_strlcpy(view->backend_connection, latest->backend, sizeof(view->backend_connection));
   }
   view->has_rx = !strcmp(dict_get(row, "rx_capable", "false"), "true");
   view->has_tx = !strcmp(dict_get(row, "tx_capable", "false"), "true");
   const char *rate = dict_get(row, "device_rate_hz", "0");
   view->hq_rate = (unsigned)g_ascii_strtoull(rate, NULL, 10);
   if (view->hq_rate != 44100 && view->hq_rate != 48000) {
      view->hq_rate = 0;
   }
   view->transport_rx_rate = (unsigned)dict_get_ulong(row, "transport_rx_rate_hz", 0);
   view->transport_tx_rate = (unsigned)dict_get_ulong(row, "transport_tx_rate_hz", 0);
   view->transport_rx_channels = (unsigned)dict_get_ulong(row, "transport_rx_channels", 0);
   view->transport_tx_channels = (unsigned)dict_get_ulong(row, "transport_tx_channels", 0);
   g_strlcpy(view->transport_rx_codec, dict_get(row, "transport_rx_codec", ""),
             sizeof(view->transport_rx_codec));
   g_strlcpy(view->transport_tx_codec, dict_get(row, "transport_tx_codec", ""),
             sizeof(view->transport_tx_codec));
   g_ptr_array_add(audio_rigs, view);
   Log(LOG_INFO, "gtk.server-routing",
       "SrvRouting [%s] rig %s inventory: backend=%s CAT=%s%s",
       audio_profile, view->alias, view->backend_type,
       view->backend_connection, latest ? " (early live readback)" : "");
   audio_size_canvas();
   audio_place_new_rig_if_ready(audio_rigs->len - 1u, view->id);
}
static void audio_modem_update(dict *row) {
   if (!row) {
      return;
   }
   const char *id = dict_get(row, "id", "");
   const char *name = dict_get(row, "name", "");
   const char *rig_uuid = dict_get(row, "rig_uuid", "");
   const gboolean is_sdr = !strcmp(dict_get(row, "kind", ""), "sdr-source");
   if (!*id || !*name || (!is_sdr && !*rig_uuid) || strlen(id) >= 128 || strlen(name) >= 96 || strlen(rig_uuid) >= 64) {
      return;
   }
   if (!audio_modems) {
      audio_modems_clear();
   }
   for (guint i = 0; i < audio_modems->len; i++) {
      rr_server_audio_modem_view_t *item = g_ptr_array_index(audio_modems, i);
      if (!strcmp(item->id, id) && !strcmp(item->rig_uuid, rig_uuid)) {
         item->online = !strcmp(dict_get(row, "online", "false"), "true");
         item->is_sdr = !strcmp(dict_get(row, "kind", ""), "sdr-source");
         item->center_hz = (guint32)g_ascii_strtoull(dict_get(row, "center_hz", "0"), NULL, 10);
         item->tune_hz = (guint32)g_ascii_strtoull(dict_get(row, "tune_hz", "0"), NULL, 10);
         g_strlcpy(item->mode, dict_get(row, "mode", "AM"), sizeof(item->mode));
         item->pcm_output = !strcmp(dict_get(row, "pcm_output_available", "false"), "true");
         item->modem_hq_rate = (unsigned)g_ascii_strtoull(dict_get(row, "modem_hq_rate_hz", "0"), NULL, 10);
         item->script_pcm_rate = (unsigned)g_ascii_strtoull(dict_get(row, "script_pcm_rate_hz", "0"), NULL, 10);
         item->modem_aprs = !strcmp(dict_get(row, "modem_aprs", "false"), "true");
         return;
      }
   }
   if (audio_modems->len >= RR_SERVER_AUDIO_MODEMS_MAX) {
      return;
   }
   rr_server_audio_modem_view_t *item = g_new0(rr_server_audio_modem_view_t, 1);
   g_strlcpy(item->id, id, sizeof(item->id));
   g_strlcpy(item->name, name, sizeof(item->name));
   g_strlcpy(item->rig_uuid, rig_uuid, sizeof(item->rig_uuid));
   item->online = !strcmp(dict_get(row, "online", "false"), "true");
   item->is_sdr = !strcmp(dict_get(row, "kind", ""), "sdr-source");
   item->center_hz = (guint32)g_ascii_strtoull(dict_get(row, "center_hz", "0"), NULL, 10);
   item->tune_hz = (guint32)g_ascii_strtoull(dict_get(row, "tune_hz", "0"), NULL, 10);
   g_strlcpy(item->mode, dict_get(row, "mode", "AM"), sizeof(item->mode));
   item->pcm_output = !strcmp(dict_get(row, "pcm_output_available", "false"), "true");
   item->modem_hq_rate = (unsigned)g_ascii_strtoull(dict_get(row, "modem_hq_rate_hz", "0"), NULL, 10);
   item->script_pcm_rate = (unsigned)g_ascii_strtoull(dict_get(row, "script_pcm_rate_hz", "0"), NULL, 10);
   item->modem_aprs = !strcmp(dict_get(row, "modem_aprs", "false"), "true");
   g_ptr_array_add(audio_modems, item);
   audio_size_canvas();
}
/* The server patchbay shares renderer and typed pin geometry with the client.
 * Persisted v6 PCM connections drive the server runtime. Virtual modem
 * inputs carry PCM only; serial bytes never flow through this audio graph. */
enum {
   SB_RIG,
   SB_RX_HQ,
   SB_RX_SRC,
   SB_RX_16,
   SB_GAIN_CODEC,
   SB_NET_RX,
   SB_GAIN_SERIAL,
   SB_SERIAL,
   SB_NET_TX,
   SB_TX_16,
   SB_TX_SRC,
   SB_TX_HQ,
   SB_COUNT
};
typedef struct {
   const char *name, *title;
   double x, y;
   rr_gtk_graph_io_t io;
} server_block_spec_t;
G_STATIC_ASSERT(SB_COUNT == RR_AUDIO_ROUTE_RIG_BLOCKS);
static const server_block_spec_t server_specs[SB_COUNT] = {{"rig", "Rig controls", 40., 300., RR_GTK_GRAPH_IO_BOTH},
                                                           {"mix.rx.hq", "RX HQ mixer", 390., 40., RR_GTK_GRAPH_IO_BOTH},
                                                           {"resample.rx.lq", "RX HQ → 16k SRC", 740., 40., RR_GTK_GRAPH_IO_BOTH},
                                                           {"mix.rx.lq", "RX 16k mixer", 1090., 40., RR_GTK_GRAPH_IO_BOTH},
                                                           {"gain.codec", "Network RX gain", 1440., 40., RR_GTK_GRAPH_IO_BOTH},
                                                           {"transport.rx", "Network RX", 1790., 40., RR_GTK_GRAPH_IO_SINK},
                                                           {"gain.modem", "Modem gain", 1440., 290., RR_GTK_GRAPH_IO_BOTH},
                                                           {"modem.audio", "Modem audio", 1790., 290., RR_GTK_GRAPH_IO_BOTH},
                                                           {"transport.tx", "Network TX", 40., 560., RR_GTK_GRAPH_IO_SOURCE},
                                                           {"mix.tx.lq", "TX 16k mixer", 390., 560., RR_GTK_GRAPH_IO_BOTH},
                                                           {"resample.tx.hq", "TX 16k → HQ SRC", 740., 560., RR_GTK_GRAPH_IO_BOTH},
                                                           {"mix.tx.hq", "TX HQ mixer", 1090., 560., RR_GTK_GRAPH_IO_BOTH},
};
typedef struct {
   rr_gtk_graph_node_t *nodes;
   rr_gtk_graph_port_t *ports;
   rr_gtk_graph_edge_t *edges;
   gchar **ids, **details, **titles, **port_labels;
   guint count, edge_count;
} server_audio_view_t;
static server_audio_view_t audio_motion_view;
static gboolean audio_motion_view_valid;
static void server_audio_motion_clear(void);
typedef struct {
   char name[256], description[256];
   char card_index[256], channel_map[256], backend[16], uri[288];
   unsigned channels;
} server_pulse_device_t;
typedef struct {
   char name[256], description[256];
} server_pulse_profile_t;
typedef struct {
   char index[256], name[256], description[256], active[256], saved[256];
   gboolean selected;
   GPtrArray *profiles;
} server_pulse_card_t;
static void server_pulse_card_free(gpointer ptr) {
   server_pulse_card_t *card = ptr;
   if (!card) {
      return;
   }
   if (card->profiles) {
      g_ptr_array_unref(card->profiles);
   }
   g_free(card);
}
static GPtrArray *audio_capture_devices, *audio_playback_devices, *audio_cards;
static GtkWidget *audio_device_rows;
/* Open Add Sound Device dialog: refresh its selectors from the selected
 * server's inventory, never from rrclient's local sound hardware. */
static GtkWidget *audio_picker_source, *audio_picker_speaker, *audio_picker_notice;
static gulong audio_picker_source_handler, audio_picker_speaker_handler;
static GtkWidget *audio_picker_source_uri, *audio_picker_speaker_uri;
static void audio_card_device_options(GtkComboBoxText *combo, gboolean capture, const char *active);
static void audio_devices_picker_refresh(const char *message);
static gboolean audio_devices_pending, audio_devices_ready;
static gboolean audio_server_pulse_loaded;
static gboolean audio_devices_refresh_after_pending;
static guint audio_devices_request_serial;
static guint audio_devices_retry_source, audio_devices_retry_count;
static void audio_devices_fetch(GtkButton *button, gpointer user);
static gboolean audio_devices_retry(gpointer unused) {
   (void)unused;
   audio_devices_retry_source = 0;
   if (!audio_loaded || !audio_profile[0] || g_strcmp0(selected(), audio_profile))
      return G_SOURCE_REMOVE;
   if (audio_devices_pending) {
      audio_devices_retry_source = g_timeout_add_seconds(2, audio_devices_retry, NULL);
      return G_SOURCE_REMOVE;
   }
   audio_devices_fetch(NULL, NULL);
   return G_SOURCE_REMOVE;
}
static gboolean audio_devices_request_timeout(gpointer generation) {
   if (audio_devices_pending && audio_devices_request_serial == GPOINTER_TO_UINT(generation)) {
      audio_devices_pending = FALSE;
      audio_devices_ready = FALSE;
      audio_devices_refresh_after_pending = FALSE;
      const char *message = "Server sound device inventory timed out. "
                            "Check the selected server connection and audio modules, then Refresh.";
      if (audio_status) {
         audio_status_set( message);
      }
      if (audio_picker_notice) {
         gtk_label_set_text(GTK_LABEL(audio_picker_notice), message);
      }
   }
   return G_SOURCE_REMOVE;
}
static void audio_devices_clear(void) {
   if (audio_capture_devices) {
      g_ptr_array_set_size(audio_capture_devices, 0);
   }
   if (audio_playback_devices) {
      g_ptr_array_set_size(audio_playback_devices, 0);
   }
   if (audio_cards) {
      g_ptr_array_set_size(audio_cards, 0);
   }
   audio_devices_ready = FALSE;
}
static void audio_devices_fetch(GtkButton *button, gpointer user) {
   (void)button;
   const gboolean rescan = GPOINTER_TO_INT(user) != 0;
   if (audio_devices_pending) {
      return; /* One inventory stream per editor. */
   }
   const char *profile = selected();
   if (!profile || !*profile) {
      return;
   }
   if (!audio_loaded || g_strcmp0(profile, audio_profile)) {
      if (audio_status) {
         audio_status_set( "Refresh this server's routing graph before requesting devices.");
      }
      return;
   }
   audio_devices_pending = TRUE;
   audio_devices_ready = FALSE;
   if (audio_picker_notice) {
      gtk_label_set_text(GTK_LABEL(audio_picker_notice), "Requesting the selected server's ALSA/Pulse/PipeWire devices…");
   }
   if (!routing_admin_command_event(audio_status, profile, rescan ? "audio-devices-rescan" : "audio-devices-list", "", NULL, NULL)) {
      audio_devices_pending = FALSE;
      if (audio_status) {
         audio_status_set("Could not queue the server audio device request. Reopen Remote Routing and retry.");
      }
      if (audio_picker_notice) {
         gtk_label_set_text(GTK_LABEL(audio_picker_notice),
            "Could not queue the server audio device request. Reopen Remote Routing and retry.");
      }
   } else {
      if (audio_status) {
         audio_status_set( "Requesting server ALSA/Pulse/PipeWire sound devices…");
      }
      g_timeout_add_seconds(10, audio_devices_request_timeout, GUINT_TO_POINTER(++audio_devices_request_serial));
   }
}
static server_pulse_card_t *audio_card_by_index(const char *index) {
   if (!audio_cards || !index || !*index) {
      return NULL;
   }
   for (guint i = 0; i < audio_cards->len; i++) {
      server_pulse_card_t *card = g_ptr_array_index(audio_cards, i);
      if (!strcmp(card->index, index)) {
         return card;
      }
   }
   return NULL;
}
static void audio_devices_show_rows(void);
static gboolean audio_devices_result(const char *action, dict *row, const char *profile) {
   if (!audio_profile[0] || g_strcmp0(profile, audio_profile) || g_strcmp0(selected(), audio_profile)) {
      return FALSE;
   }
   if (!strcmp(action, "configured")) {
      if (row && audio_cards) {
         const char *name = dict_get(row, "name", "");
         for (guint i = 0; i < audio_cards->len; i++) {
            server_pulse_card_t *card = g_ptr_array_index(audio_cards, i);
            if (strcmp(card->name, name)) {
               continue;
            }
            card->selected = !strcmp(dict_get(row, "selected", "false"), "true");
            g_strlcpy(card->saved, dict_get(row, "profile", ""), sizeof(card->saved));
            break;
         }
      }
      if (row && audio_status) {
         const gboolean applied = !strcmp(dict_get(row, "applied", "false"), "true");
         gchar *status = g_strdup_printf(applied
                   ? "Applied %s card profile live; server PCM endpoints reconnected without a restart."
                   : "Saved %s card configuration but live PCM reactivation failed. "
                     "Inspect server audio.device logs; retry APPLY or change the profile.",
                   dict_get(row, "name", "server"));
         audio_status_set( status);
         g_free(status);
      }
      return TRUE;
   }
   if (!strcmp(action, "changed")) {
      /* A PipeWire-Pulse card/source/sink hotplug refreshes the open
       * device selector in place; the graph itself is not rewritten. */
      audio_devices_ready = FALSE;
      /* Refresh cached inventory even when only the Add Sound Device
       * selector is open, or the routing page is visible. The previous
       * implementation required Manage Sound Devices to be open. */
      if (audio_devices_pending) {
         audio_devices_refresh_after_pending = TRUE;
      } else if (audio_loaded) {
         audio_devices_fetch(NULL, NULL);
      }
      return TRUE;
   }
   if (!audio_devices_pending) {
      return FALSE;
   }
   if (!strcmp(action, "begin")) {
      audio_devices_clear();
   } else if (!strcmp(action, "row") && row) {
      const char *kind = dict_get(row, "kind", "");
      const char *card_index = dict_get(row, "card_index", "");
      if (!strcmp(kind, "card")) {
         if (*card_index && strlen(card_index) < 256 && !audio_card_by_index(card_index)) {
            if (!audio_cards) {
               audio_cards = g_ptr_array_new_with_free_func(server_pulse_card_free);
            }
            server_pulse_card_t *card = g_new0(server_pulse_card_t, 1);
            g_strlcpy(card->index, card_index, sizeof(card->index));
            g_strlcpy(card->name, dict_get(row, "name", ""), sizeof(card->name));
            g_strlcpy(card->description, dict_get(row, "description", ""), sizeof(card->description));
            g_strlcpy(card->active, dict_get(row, "active_profile", ""), sizeof(card->active));
            g_strlcpy(card->saved, dict_get(row, "saved_profile", ""), sizeof(card->saved));
            card->selected = !strcmp(dict_get(row, "selected", "false"), "true");
            card->profiles = g_ptr_array_new_with_free_func(g_free);
            g_ptr_array_add(audio_cards, card);
         }
      } else if (!strcmp(kind, "profile")) {
         server_pulse_card_t *card = audio_card_by_index(card_index);
         const char *name = dict_get(row, "name", "");
         if (card && *name && strlen(name) < 256) {
            server_pulse_profile_t *item = g_new0(server_pulse_profile_t, 1);
            g_strlcpy(item->name, name, sizeof(item->name));
            g_strlcpy(item->description, dict_get(row, "description", ""), sizeof(item->description));
            g_ptr_array_add(card->profiles, item);
         }
      } else {
         const char *direction = dict_get(row, "direction", "");
         const char *name = dict_get(row, "name", "");
         GPtrArray **list = !strcmp(direction, "capture") ? &audio_capture_devices : !strcmp(direction, "playback") ? &audio_playback_devices : NULL;
         if (list && *name && strlen(name) < 256) {
            if (!*list) {
               *list = g_ptr_array_new_with_free_func(g_free);
            }
            server_pulse_device_t *device = g_new0(server_pulse_device_t, 1);
            g_strlcpy(device->name, name, sizeof(device->name));
            g_strlcpy(device->backend, dict_get(row, "backend", "pulse"), sizeof(device->backend));
            g_strlcpy(device->description, dict_get(row, "description", ""), sizeof(device->description));
            g_strlcpy(device->uri, dict_get(row, "uri", ""), sizeof(device->uri));
            g_strlcpy(device->card_index, card_index, sizeof(device->card_index));
            g_strlcpy(device->channel_map, dict_get(row, "channel_map", ""), sizeof(device->channel_map));
            device->channels = (unsigned)g_ascii_strtoull(dict_get(row, "channels", "0"), NULL, 10);
            g_ptr_array_add(*list, device);
         }
      }
   } else if (!strcmp(action, "end")) {
      audio_devices_pending = FALSE;
      audio_devices_ready = row && !strcmp(dict_get(row, "complete", "false"), "true");
      if (audio_devices_ready) {
         audio_devices_retry_count = 0;
         if (audio_devices_retry_source) {
            g_source_remove(audio_devices_retry_source);
            audio_devices_retry_source = 0;
         }
      } else if (row && !strcmp(dict_get(row, "refreshing", "false"), "true") &&
                 audio_devices_retry_count < 5 && !audio_devices_retry_source) {
         /* Server discovery is asynchronous: an empty first result is not
          * evidence of absent hardware. Query the completed inventory. */
         audio_devices_retry_count++;
         audio_devices_retry_source = g_timeout_add_seconds(2, audio_devices_retry, NULL);
      }
      audio_devices_show_rows();
      const char *message = row ? dict_get(row, "message", "") : "";
      const char *pulse_field = row ? dict_get(row, "pulse_loaded", "") : "";
      const char *alsa_field = row ? dict_get(row, "alsa_loaded", "") : "";
      const gboolean pulse = !strcmp(pulse_field, "true");
      audio_server_pulse_loaded = pulse;
      const gboolean alsa = !strcmp(alsa_field, "true");
      /* A relayed device inventory can contain device rows without host
       * capability flags. Missing flags mean unknown, not unavailable. */
      const char *alsa_state = !*alsa_field ? "not reported" :
          alsa ? "ready" : "unavailable";
      const char *pulse_state = !*pulse_field ? "not reported" :
          pulse ? "ready" : "unavailable";
      const guint inputs = audio_capture_devices ? audio_capture_devices->len : 0;
      const guint outputs = audio_playback_devices ? audio_playback_devices->len : 0;
      guint alsa_devices = 0, pulse_devices = 0;
      for (guint i = 0; audio_capture_devices && i < audio_capture_devices->len; i++) {
         const server_pulse_device_t *d = g_ptr_array_index(audio_capture_devices, i);
         if (!g_ascii_strcasecmp(d->backend, "alsa")) alsa_devices++;
         else if (!g_ascii_strcasecmp(d->backend, "pulse")) pulse_devices++;
      }
      for (guint i = 0; audio_playback_devices && i < audio_playback_devices->len; i++) {
         const server_pulse_device_t *d = g_ptr_array_index(audio_playback_devices, i);
         if (!g_ascii_strcasecmp(d->backend, "alsa")) alsa_devices++;
         else if (!g_ascii_strcasecmp(d->backend, "pulse")) pulse_devices++;
      }
      const char *hint = !audio_devices_ready ?
         (audio_devices_retry_source ? "Scan not complete; retrying automatically." :
                                       "Scan not complete. Click Refresh to retry.") :
         !inputs && !outputs ?
         ((!*alsa_field || alsa || !*pulse_field || pulse) ?
            "No endpoints listed. Check the sound devices and service on the server, not on this client." :
            "Neither server backend loaded. Check the server's ALSA and PulseAudio/PipeWire audio modules.") :
         !inputs ? "No capture inputs listed. Check the server's input device and card profile." :
         !outputs ? "No playback outputs listed. Check the server's output device and card profile." : "";
      gchar *status = g_strdup_printf("%s%sServer audio%s: %u capture, %u playback; "
                                      "ALSA %u (%s), Pulse/PipeWire %u (%s).%s%s",
         message, *message ? " " : "", audio_devices_ready ? "" : " (partial inventory)",
         inputs, outputs, alsa_devices, alsa_state, pulse_devices, pulse_state,
         *hint ? " " : "", hint);
      audio_devices_picker_refresh(status);
      if (audio_status) {
         audio_status_set( status);
      }
      g_free(status);
      /* A completion notification can overtake the end of an older
       * snapshot. Don't discard it merely because that read was pending. */
      if (audio_devices_refresh_after_pending) {
         audio_devices_refresh_after_pending = FALSE;
         audio_devices_fetch(NULL, NULL);
      }
   }
   return TRUE;
}
static void server_card_checked(GtkToggleButton *check, gpointer userdata) {
   GtkWidget *combo = userdata;
   gtk_widget_set_sensitive(combo, gtk_toggle_button_get_active(check));
}
static void audio_device_rows_clear(void) {
   if (!audio_device_rows) {
      return;
   }
   GList *children = gtk_container_get_children(GTK_CONTAINER(audio_device_rows));
   for (GList *it = children; it; it = it->next) {
      gtk_widget_destroy(GTK_WIDGET(it->data));
   }
   g_list_free(children);
}
static void audio_devices_show_rows(void) {
   if (!audio_device_rows) {
      return;
   }
   audio_device_rows_clear();
   for (guint i = 0; audio_cards && i < audio_cards->len; i++) {
      const server_pulse_card_t *card = g_ptr_array_index(audio_cards, i);
      GtkWidget *frame = gtk_frame_new(card->description[0] ? card->description : card->name);
      GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
      gtk_container_set_border_width(GTK_CONTAINER(column), 8);
      gtk_container_add(GTK_CONTAINER(frame), column);
      GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      GtkWidget *check = gtk_check_button_new_with_label("Enable this physical sound card");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), card->selected);
      GtkWidget *mode = gtk_combo_box_text_new();
      gtk_widget_set_size_request(mode, 225, -1);
      gtk_widget_set_tooltip_text(mode, "Pulse card profile (both capture and playback). "
                                        "Changing a profile can replace this card's sinks and sources.");
      gboolean found = FALSE;
      const char *wanted = card->saved[0] ? card->saved : card->active;
      for (guint j = 0; j < card->profiles->len; j++) {
         const server_pulse_profile_t *profile = g_ptr_array_index(card->profiles, j);
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), profile->name, profile->description[0] ? profile->description : profile->name);
         if (!strcmp(profile->name, wanted)) {
            found = TRUE;
         }
      }
      if (!found && *wanted) {
         gchar *label = g_strdup_printf("%s (not currently discovered)", wanted);
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), wanted, label);
         g_free(label);
      }
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(mode), wanted);
      gtk_widget_set_sensitive(mode, card->selected);
      g_signal_connect(check, "toggled", G_CALLBACK(server_card_checked), mode);
      g_object_set_data_full(G_OBJECT(frame), "pa-card-name", g_strdup(card->name), g_free);
      g_object_set_data(G_OBJECT(frame), "pa-check", check);
      g_object_set_data(G_OBJECT(frame), "pa-mode", mode);
      gtk_box_pack_start(GTK_BOX(header), check, TRUE, TRUE, 0);
      gtk_box_pack_end(GTK_BOX(header), mode, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(column), header, FALSE, FALSE, 0);
      for (guint direction = 0; direction < 2; direction++) {
         GPtrArray *list = direction ? audio_playback_devices : audio_capture_devices;
         for (guint j = 0; list && j < list->len; j++) {
            const server_pulse_device_t *device = g_ptr_array_index(list, j);
            if (strcmp(device->card_index, card->index)) {
               continue;
            }
            gchar *label = device->channels ? g_strdup_printf("%s: %s · %u channels%s%s", direction ? "Speakers" : "Microphone",
                                                              device->description[0] ? device->description : device->name, device->channels,
                                                              *device->channel_map ? " · " : "", device->channel_map)
                                            : g_strdup_printf("%s: %s [%s]", direction ? "Speakers" : "Microphone",
                                                              device->description[0] ? device->description : device->name, device->backend);
            GtkWidget *entry = gtk_label_new(label);
            gtk_label_set_xalign(GTK_LABEL(entry), 0);
            gtk_label_set_line_wrap(GTK_LABEL(entry), TRUE);
            gtk_box_pack_start(GTK_BOX(column), entry, FALSE, FALSE, 0);
            gtk_widget_set_tooltip_text(entry, device->name);
            g_free(label);
         }
      }
      gtk_box_pack_start(GTK_BOX(audio_device_rows), frame, FALSE, FALSE, 0);
   }
   /* ALSA PCM names are backend identifiers, not Pulse card profiles. */
   for (unsigned direction = 0; direction < 2; direction++) {
      GPtrArray *devices = direction ? audio_playback_devices : audio_capture_devices;
      GtkWidget *frame = NULL, *column = NULL;
      for (guint i = 0; devices && i < devices->len; i++) {
         server_pulse_device_t *device = g_ptr_array_index(devices, i);
         if (strcmp(device->backend, "alsa")) {
            continue;
         }
         if (!frame) {
            frame = gtk_frame_new(direction ? "ALSA playback PCMs" : "ALSA capture PCMs");
            column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
            gtk_container_set_border_width(GTK_CONTAINER(column), 8);
            gtk_container_add(GTK_CONTAINER(frame), column);
         }
         gchar *description = g_strdup_printf("%s — %s", device->name, device->description[0] ? device->description : device->name);
         GtkWidget *label = gtk_label_new(description);
         gtk_label_set_xalign(GTK_LABEL(label), 0);
         gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
         gtk_box_pack_start(GTK_BOX(column), label, FALSE, FALSE, 0);
         g_free(description);
      }
      if (frame) {
         gtk_box_pack_start(GTK_BOX(audio_device_rows), frame, FALSE, FALSE, 0);
      }
   }
   GtkWidget *tip = gtk_label_new("Selecting a card saves its physical profile on the server. "
                                  "Audio capture and playback still require explicit graph routes. "
                                  "Changes are applied live to the server's audio endpoints; active streams may pause briefly.");
   gtk_label_set_xalign(GTK_LABEL(tip), 0);
   gtk_label_set_line_wrap(GTK_LABEL(tip), TRUE);
   gtk_box_pack_start(GTK_BOX(audio_device_rows), tip, FALSE, FALSE, 5);
   gtk_widget_show_all(audio_device_rows);
}
static void audio_devices_dialog_open(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_loaded || !audio_profile[0]) {
      audio_devices_fetch(NULL, NULL);
      return;
   }
   GtkWidget *top = gtk_widget_get_toplevel(audio_canvas);
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Server Audio Devices", GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL, "_Close",
                                                   GTK_RESPONSE_CLOSE, "_Refresh", GTK_RESPONSE_APPLY, "_Save Selections", GTK_RESPONSE_ACCEPT, NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog), 660, 510);
   GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(content), scroll, TRUE, TRUE, 4);
   audio_device_rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(audio_device_rows), 8);
   gtk_container_add(GTK_CONTAINER(scroll), audio_device_rows);
   audio_devices_show_rows();
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   if (!audio_devices_ready) {
      audio_devices_fetch(NULL, NULL);
   }
   int response;
   while ((response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas)) == GTK_RESPONSE_APPLY) {
      audio_devices_fetch(NULL, NULL);
   }
   if (response == GTK_RESPONSE_ACCEPT && audio_editable) {
      GList *children = gtk_container_get_children(GTK_CONTAINER(audio_device_rows));
      guint sent = 0;
      for (GList *it = children; it; it = it->next) {
         GtkWidget *frame = GTK_WIDGET(it->data);
         const char *name = g_object_get_data(G_OBJECT(frame), "pa-card-name");
         GtkWidget *check = g_object_get_data(G_OBJECT(frame), "pa-check");
         GtkWidget *mode = g_object_get_data(G_OBJECT(frame), "pa-mode");
         if (!name || !check || !mode) {
            continue;
         }
         const gboolean enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check));
         const char *profile = gtk_combo_box_get_active_id(GTK_COMBO_BOX(mode));
         gchar *data = g_strdup_printf("%d|%s", enabled ? 1 : 0, profile ? profile : "");
         if (routing_admin_command_event(audio_status, audio_profile, "audio-card-configure", data, name, NULL)) {
            sent++;
         }
         g_free(data);
      }
      if (audio_status) {
         gchar *msg = g_strdup_printf("Saving %u card selections to the server; restart to "
                                      "activate changed hardware profiles.",
                                      sent);
         audio_status_set( msg);
         g_free(msg);
      }
   }
   audio_device_rows = NULL;
   gtk_widget_destroy(dialog);
}
/* The active document is resolved through its owning editor. No graph
 * document pointer is transferred to or from a global swap slot. */
#define audio_document (graph_editor_active->document)
static rr_audio_page_type_t audio_typed_domain(void) {
   if(audio_document) for(unsigned i=0;i<audio_document->page_count;i++)
      if(audio_document->pages[i].id==audio_active_page)
         return audio_document->pages[i].type;
   return RR_AUDIO_PAGE_ROUTING;
}

/* Lock state is needed by toolbar sensitivity before the lock UI callbacks. */
static gboolean audio_lock_mine, audio_lock_writable, audio_lock_held;
static void audio_add_controls_update(void) {
   const gboolean enabled = audio_loaded && audio_document && (audio_editable || (audio_lock_writable && !audio_lock_held));
   if (audio_add_button)
      gtk_widget_set_sensitive(audio_add_button, enabled);
   if (audio_add_page_button)
      gtk_widget_set_sensitive(audio_add_page_button, enabled);
   if (audio_edit_page_button)
      gtk_widget_set_sensitive(audio_edit_page_button, enabled);
}

static void audio_place_new_gpio_if_ready(void);
#include "gtk.server-gpio.inc"
#include "gtk.server-midi.inc"
static rr_audio_route_document_t *audio_applied_devices;
static gboolean audio_devices_changed(void) {
   const rr_audio_route_document_t *a = audio_applied_devices, *b = audio_document;
   if (!a || !b || a->capture_count != b->capture_count || a->sink_count != b->sink_count) return TRUE;
   for (unsigned i = 0; i < b->capture_count; i++) {
      const rr_audio_route_capture_node_t *x = &a->captures[i], *y = &b->captures[i];
      if (strcmp(x->name,y->name) || x->sample_rate_hz != y->sample_rate_hz ||
          x->channels != y->channels || x->sink_ref != y->sink_ref ||
          x->virtual_slot != y->virtual_slot ||
          x->generator_configured != y->generator_configured ||
          (x->generator_configured &&
           memcmp(x->generator_params,y->generator_params,sizeof(x->generator_params)))) return TRUE;
   }
   for (unsigned i = 0; i < b->sink_count; i++) {
      const rr_audio_route_sink_node_t *x = &a->sinks[i], *y = &b->sinks[i];
      if (strcmp(x->name,y->name) || x->sample_rate_hz != y->sample_rate_hz || x->channels != y->channels) return TRUE;
   }
   for (unsigned i = 0; i < b->rig_count; i++) {
      const rr_audio_route_rig_t *y = &b->rigs[i];
      gboolean found = FALSE;
      for (unsigned j = 0; j < a->rig_count; j++) {
         const rr_audio_route_rig_t *x = &a->rigs[j];
         if (strcmp(x->uuid, y->uuid)) continue;
         found = TRUE;
         if (strcmp(x->capture_device,y->capture_device) || strcmp(x->playback_device,y->playback_device) ||
             strcmp(x->source_endpoint,y->source_endpoint) || strcmp(x->sink_endpoint,y->sink_endpoint) ||
             x->capture_channel != y->capture_channel || x->playback_channels != y->playback_channels ||
             x->playback_left_channel != y->playback_left_channel ||
             x->playback_right_channel != y->playback_right_channel) return TRUE;
         break;
      }
      if (!found && (*y->capture_device || *y->playback_device || *y->source_endpoint ||
                     *y->sink_endpoint || y->capture_channel || y->playback_channels ||
                     y->playback_left_channel || y->playback_right_channel)) return TRUE;
   }
   return FALSE;
}


/* Return a revision suitable for automatic activation. Only device
 * configuration/inventory changes are held for explicit APPLY; all normal
 * routing, page, position, trunk and DSP edits continue to go live.
 * Keep drafts completely untouched. The server still performs full graph
 * validation and revision checks before activating anything. */
static rr_audio_route_document_t *audio_automatic_document(void) {
   if (!audio_document || !audio_applied_devices) return NULL;
   rr_audio_route_document_t *draft =
      g_memdup2(audio_document, sizeof(*audio_document));
   const rr_audio_route_document_t *base = audio_applied_devices;
   if (!draft || !audio_devices_changed()) return draft;
   const gboolean inventory_changed =
      draft->sink_count != base->sink_count ||
      draft->capture_count != base->capture_count;
   if (inventory_changed) {
      /* Edges are index-based; never silently retarget an existing
       * device cable while a card is being added or removed. */
      draft->sink_count = base->sink_count;
      memcpy(draft->sinks, base->sinks, sizeof(draft->sinks));
      draft->capture_count = base->capture_count;
      memcpy(draft->captures, base->captures, sizeof(draft->captures));
      draft->sink_edge_count = base->sink_edge_count;
      memcpy(draft->sink_edges, base->sink_edges, sizeof(draft->sink_edges));
      draft->capture_edge_count = base->capture_edge_count;
      memcpy(draft->capture_edges, base->capture_edges, sizeof(draft->capture_edges));
   } else {
      /* Preserve ordinary layout edits, but keep the last confirmed
       * hardware identity, rate and channel selection. */
      for (unsigned i = 0; i < draft->sink_count; ++i) {
         rr_audio_route_sink_node_t *dst = &draft->sinks[i];
         const rr_audio_route_sink_node_t *src = &base->sinks[i];
         g_strlcpy(dst->name, src->name, sizeof(dst->name));
         dst->sample_rate_hz = src->sample_rate_hz;
         dst->channels = src->channels;
      }
      for (unsigned i = 0; i < draft->capture_count; ++i) {
         rr_audio_route_capture_node_t *dst = &draft->captures[i];
         const rr_audio_route_capture_node_t *src = &base->captures[i];
         g_strlcpy(dst->name, src->name, sizeof(dst->name));
         dst->sample_rate_hz = src->sample_rate_hz;
         dst->channels = src->channels;
         dst->sink_ref = src->sink_ref;
         dst->virtual_slot = src->virtual_slot;
         dst->generator_configured = src->generator_configured;
         memcpy(dst->generator_params, src->generator_params, sizeof(dst->generator_params));
      }
   }
   for (unsigned i = 0; i < draft->rig_count; ++i) {
      rr_audio_route_rig_t *dst = &draft->rigs[i];
      const rr_audio_route_rig_t *src = NULL;
      for (unsigned j = 0; j < base->rig_count; ++j)
         if (!strcmp(dst->uuid, base->rigs[j].uuid)) {
            src = &base->rigs[j];
            break;
         }
      if (src) {
         g_strlcpy(dst->capture_device, src->capture_device, sizeof(dst->capture_device));
         g_strlcpy(dst->playback_device, src->playback_device, sizeof(dst->playback_device));
         g_strlcpy(dst->source_endpoint, src->source_endpoint, sizeof(dst->source_endpoint));
         g_strlcpy(dst->sink_endpoint, src->sink_endpoint, sizeof(dst->sink_endpoint));
         dst->capture_channel = src->capture_channel;
         dst->playback_channels = src->playback_channels;
         dst->playback_left_channel = src->playback_left_channel;
         dst->playback_right_channel = src->playback_right_channel;
      } else {
         /* A new rig is not permission to activate newly selected
          * hardware until the operator explicitly confirms it. */
         dst->capture_device[0] = dst->playback_device[0] = 0;
         dst->source_endpoint[0] = dst->sink_endpoint[0] = 0;
         dst->capture_channel = dst->playback_channels = 0;
         dst->playback_left_channel = dst->playback_right_channel = 0;
      }
   }
   return draft;
}

/* Wiring and drag targets belong to the editor that initiated the gesture. */
#define audio_drag_node (graph_editor_active->drag_node)
#define audio_drag_source (graph_editor_active->drag_source)
#define audio_drag_target (graph_editor_active->drag_target)
#define audio_drag_source_pin (graph_editor_active->drag_source_pin)
#define audio_drag_target_pin (graph_editor_active->drag_target_pin)
#define audio_wire_armed (graph_editor_active->wire_armed)
#define audio_drag_offset_x (graph_editor_active->drag_offset_x)
#define audio_drag_offset_y (graph_editor_active->drag_offset_y)
#define audio_place_backup (graph_editor_active->place_backup)
#define audio_place_was_dirty (graph_editor_active->place_was_dirty)
#define audio_dirty (graph_editor_active->dirty)
#define audio_place (graph_editor_active->placement)
#define audio_place_active (rr_gtk_block_placement_active(&audio_place))
static void audio_place_finish_cb(gpointer unused, gboolean cancel) {
   (void)unused;
   if (graph_editor_active->placing_gpio_id[0] && srvgpio_model.blocks) {
      for (guint i=0;i<srvgpio_model.blocks->len;i++) {
         srvgpio_block_t *gpio=g_ptr_array_index(srvgpio_model.blocks,i);
         if (strcmp(gpio->id,graph_editor_active->placing_gpio_id))continue;
         if(cancel) {
            const guint c=srvgpio_controller_index(gpio->chip);
            if(c!=G_MAXUINT) {
               srvgpio_controller_move(c,graph_editor_active->placing_gpio_x,
                                        graph_editor_active->placing_gpio_y);
               for(guint j=0;j<srvgpio_controller_lines(c);j++) {
                  const srvgpio_block_t *line=srvgpio_controller_line(c,j);
                  if(line) ((srvgpio_block_t *)line)->moved=FALSE;
               }
            }
         } else {
            srvgpio_flush_positions();
         }
         break;
      }
      graph_editor_active->placing_gpio_id[0]=0;
      audio_status_set(cancel ?
         "GPIO position restored; server GPIO configuration remains active." :
         "GPIO positioned; server update requested.");
   }
   audio_drag_node = -1;
   server_audio_motion_clear();
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   if (cancel && audio_document && audio_place_backup) {
      *audio_document = *audio_place_backup;
      audio_dirty = audio_place_was_dirty;
   }
   g_clear_pointer(&audio_place_backup, g_free);
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   audio_size_canvas();
}
static void audio_place_begin(guint node, const rr_audio_route_document_t *before, gboolean was_dirty) {
   if (!audio_canvas || !audio_document || !before || node >= AUDIO_SELECTION_CAPACITY) return;
   rr_gtk_block_placement_end(&audio_place, TRUE);
   audio_place_backup = g_memdup2(before, sizeof(*before));
   if (!audio_place_backup) return;
   audio_place_was_dirty = was_dirty;
   audio_drag_node = (gint)node;
   audio_drag_offset_x = RR_GTK_GRAPH_NODE_W * .5;
   audio_drag_offset_y = RR_GTK_GRAPH_NODE_H * .5;
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   audio_selected_nodes[node] = TRUE;
   rr_gtk_block_placement_begin(&audio_place, audio_canvas, NULL, NULL, audio_place_finish_cb);
   audio_status_set("Move the new block, click to place, or press Escape to cancel.");
}
static void audio_place_new_gpio_if_ready(void) {
   if (!graph_editor_active->place_gpio_pending[0] ||
       !audio_document || !audio_loaded || !GTK_IS_WIDGET(audio_canvas) ||
       !srvgpio_model.blocks || audio_place_active) return;
   const guint base=audio_trunk_base()+audio_document->trunk_count*2u;
   for (guint i=0;i<srvgpio_model.blocks->len;i++) {
      srvgpio_block_t *gpio=g_ptr_array_index(srvgpio_model.blocks,i);
      if (strcmp(gpio->id,graph_editor_active->place_gpio_pending))continue;
      const guint controller=srvgpio_controller_index(gpio->chip);
      const srvgpio_block_t *first=srvgpio_controller_line(controller,0);
      if(!first || strcmp(first->id,gpio->id)) {
         graph_editor_active->place_gpio_pending[0]=0;
         audio_status_set("GPIO line added to existing chip controller.");
         audio_size_canvas();
         return;
      }
      const guint node=base+controller;
      if(node>=AUDIO_SELECTION_CAPACITY) {
         audio_status_set("New GPIO added, but graph selection capacity prevents placement.");
         graph_editor_active->place_gpio_pending[0]=0;
         return;
      }
      graph_editor_active->placing_gpio_x=gpio->x;
      graph_editor_active->placing_gpio_y=gpio->y;
      g_strlcpy(graph_editor_active->placing_gpio_id,gpio->id,
                sizeof(graph_editor_active->placing_gpio_id));
      graph_editor_active->place_gpio_pending[0]=0;
      audio_place_begin(node,audio_document,audio_dirty);
      if(audio_place_active) {
         /* The GPIO is already configured on rrserver: Escape restores its
          * original layout instead of silently mutating hardware state. */
         audio_place.layout_only=TRUE;
         audio_status_set("Move new GPIO and click to place; Esc restores its original position.");
      }
      return;
   }
}
static void audio_place_new_rig_if_ready(guint index, const char *uuid) {
   if (!uuid || !*audio_place_rig_uuid || strcmp(uuid, audio_place_rig_uuid) ||
       !audio_document || !audio_loaded || audio_dirty) return;
   audio_place_rig_uuid[0] = 0;
   guint node = index * SB_COUNT + SB_RIG;
   audio_place_begin(node, audio_document, audio_dirty);
   if (!audio_place_active) return;
   /* The server already committed this rig; Escape restores layout only. */
   audio_place.layout_only = TRUE;
   /* Select the complete default RX/TX/PTT chain; movement retains the
    * relative positions of all blocks in the rig group. */
   for (guint slot = 0; slot < SB_COUNT; slot++) {
      guint member = index * SB_COUNT + slot;
      if (member < AUDIO_SELECTION_CAPACITY)
         audio_selected_nodes[member] = TRUE;
   }
   audio_status_set("Move the new rig chain together; click to place, Esc keeps server layout.");
}

/* Frozen during a block drag: occupied graph bounds + small working margin. */
static gboolean audio_drag_bounded;
static double audio_drag_limit_x = 100000., audio_drag_limit_y = 100000.;
static double audio_drag_extent_h = RR_GTK_GRAPH_NODE_H;
static void audio_drag_edge_scroll(GdkEventMotion *event) {
   if (!audio_scroller || !audio_drag_bounded || !audio_edge_scroll_enabled) {
      return;
   }
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   double vw = gtk_adjustment_get_page_size(h);
   double vh = gtk_adjustment_get_page_size(v);
   double dx = 0., dy = 0.;
   double px = event->x - gtk_adjustment_get_value(h);
   double py = event->y - gtk_adjustment_get_value(v);
   if (px < 0. || py < 0. || px > vw || py > vh) {
      return; /* GTK pointer grab outside the viewport is not edge-panning. */
   }
   rrui_patch_edge_delta(px, py, vw, vh, 48., 18., &dx, &dy);
   double max_x = MAX(0., MIN(gtk_adjustment_get_upper(h) - vw, (audio_drag_limit_x + RR_GTK_GRAPH_NODE_W + 48.) * audio_zoom - vw));
   double max_y = MAX(0., MIN(gtk_adjustment_get_upper(v) - vh, (audio_drag_limit_y + audio_drag_extent_h + 48.) * audio_zoom - vh));
   gtk_adjustment_set_value(h, CLAMP(gtk_adjustment_get_value(h) + dx, 0., max_x));
   gtk_adjustment_set_value(v, CLAMP(gtk_adjustment_get_value(v) + dy, 0., max_y));
}

static double audio_drag_x, audio_drag_y;
/* Bounded graph snapshots make local edits undoable independently of the
 * server's revisioned transaction log. A rejected PUT never becomes an
 * irreversible local operation. */
#define AUDIO_HISTORY_MAX 48
/* Editor state is held by each tab; active aliases are transitional until
 * every GTK callback accepts an explicit GraphEditorState pointer. */
#define audio_history (graph_editor_active->history)
#define audio_history_ready (graph_editor_active->ready)
static rrui_gtk_history_window_t *audio_history_window;
static GtkWidget *audio_history_undo_button, *audio_history_redo_button;
static gboolean audio_history_restoring;
static gboolean audio_history_timer_started;
static void audio_history_refresh(void);
static GtkWidget *audio_lock_label, *audio_lock_button;
static char audio_lock_holder[512];
static gboolean audio_lock_heartbeat_started;
static void audio_save(GtkButton *button, gpointer unused);
static void audio_lock_style(GtkWidget *button) {
   if (!GTK_IS_BUTTON(button)) return;
   static gboolean css_ready;
   if (!css_ready) {
      GtkCssProvider *css=gtk_css_provider_new();
      gtk_css_provider_load_from_data(css,
         ".rr-lock-owned { background-image: none; background-color: #ad3038; color: #fff; }"
         ".rr-lock-free { background-image: none; background-color: #267d4c; color: #fff; }"
         ".rr-lock-busy { background-image: none; background-color: #8c3540; color: #fff; }", -1, NULL);
      GdkScreen *screen=gdk_screen_get_default();
      if (screen) {
         gtk_style_context_add_provider_for_screen(screen,GTK_STYLE_PROVIDER(css),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
         css_ready=TRUE;
      }
      g_object_unref(css);
   }
   GtkStyleContext *ctx=gtk_widget_get_style_context(button);
   gtk_style_context_remove_class(ctx,"rr-lock-owned");
   gtk_style_context_remove_class(ctx,"rr-lock-free");
   gtk_style_context_remove_class(ctx,"rr-lock-busy");
   gtk_style_context_add_class(ctx,audio_lock_mine?"rr-lock-owned":
      audio_lock_held?"rr-lock-busy":"rr-lock-free");
   GtkWidget *icon=gtk_button_get_image(GTK_BUTTON(button));
   if (icon) rr_icon_set(icon,audio_lock_mine?"lock-keyhole":"lock-keyhole-open");
   gchar *tip=g_strdup_printf("%s\n%s",
      audio_lock_mine?"Lease held by this session: click to commit and release":
      audio_lock_held?"Read-only: another session holds the lease":
      "Unlocked: first edit requests the exclusive lease automatically",
      audio_lock_holder[0]?audio_lock_holder:"No current lock holder");
   gtk_widget_set_tooltip_text(button,tip);
   g_free(tip);
}
static void audio_lock_refresh_ui(void) {
   if (GTK_IS_LABEL(audio_lock_label))
      gtk_label_set_text(GTK_LABEL(audio_lock_label),audio_lock_holder[0]?
         audio_lock_holder:(audio_lock_mine?"Graph locked by this session":"Graph: read-only"));
   audio_lock_style(audio_lock_button);
   audio_editable=audio_loaded && audio_lock_writable && audio_lock_mine;
   audio_add_controls_update();
   if (GTK_IS_WIDGET(audio_save_button))
      gtk_widget_set_sensitive(audio_save_button,audio_editable);
   audio_history_refresh();
}
static void remote_host_tab_dirty_update(remote_host_tab_t *host,gboolean dirty) {
   if (!host || !GTK_IS_LABEL(host->tab_label) || !host->display_title) return;
   gchar *label=dirty?g_strdup_printf("● %s",host->display_title):
                      g_strdup(host->display_title);
   if (g_strcmp0(gtk_label_get_text(GTK_LABEL(host->tab_label)),label))
      gtk_label_set_text(GTK_LABEL(host->tab_label),label);
   g_free(label);
}
static void remote_host_lock_tab_update(remote_host_tab_t *host, dict *row) {
   if (!host || !GTK_IS_WIDGET(host->tab_widget) || !row) return;
   const gboolean held=dict_get_bool(row,"lock.held",FALSE);
   gchar *tooltip;
   if (!held) tooltip=g_strdup_printf("%s — graph unlocked",host->profile);
   else tooltip=g_strdup_printf("%s — %s by %s",
      host->display_title?host->display_title:host->profile,
      host->lock_mine?"editing":"locked",
      dict_get(row,"lock.username","unknown"));
   gtk_widget_set_tooltip_text(host->tab_widget,tooltip);
   g_free(tooltip);
}
static gboolean audio_lock_heartbeat(gpointer unused) {
   (void)unused;
   /* Keep every OPEN host's lease alive, not just the visible controller.
    * The backend itself will reject renewal after a disconnect or expiry. */
   if (remote_host_tabs) {
      for (guint i=0;i<remote_host_tabs->len;i++) {
         remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
         if (!host->lock_mine) continue;
         routing_admin_command_event_owner(audio_status,host->profile,host->owner,
             "audio-routing-lock-renew","",NULL,NULL);
      }
   } else if (audio_lock_mine && *audio_profile) {
      routing_admin_command_event_owner(audio_status,audio_profile,audio_owner,
         "audio-routing-lock-renew","",NULL,NULL);
   }
   return G_SOURCE_CONTINUE;
}
static gboolean audio_lock_request_for_edit(void) {
   if (!audio_loaded || !audio_lock_writable || !*audio_profile) return FALSE;
   if (audio_lock_mine) return TRUE;
   if (audio_lock_held) {
      audio_status_set(audio_lock_holder[0]?audio_lock_holder:
         "This graph is being edited by another session.");
      return FALSE;
   }
   remote_host_tab_t *host=remote_host_active_session();
   gint64 now=g_get_monotonic_time();
   if (host && now-host->last_lock_request_us < 2000000) return FALSE;
   if (host) host->last_lock_request_us=now;
   if (routing_admin_command_event_owner(audio_status,audio_profile,audio_owner,
       "audio-routing-lock-acquire","",NULL,NULL))
      audio_status_set("Requesting edit lease; retry the edit when the lock turns red.");
   else
      audio_status_set("Could not request the server edit lease.");
   return FALSE;
}
static void audio_lock_edit_clicked(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   (void)audio_lock_request_for_edit();
}
static void audio_lock_clicked(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   if (!*audio_profile || !audio_lock_mine) return;
   if (*audio_pending_kind) {
      audio_status_set("Graph commit still pending; lock remains held.");
      return;
   }
   remote_host_tab_t *host=remote_host_active_session();
   if (audio_dirty) {
      if (host) host->release_after_apply=TRUE;
      audio_save(NULL,NULL);
      if (strcmp(audio_pending_kind,"routing")) {
         if (host) host->release_after_apply=FALSE;
         audio_status_set("Graph was not submitted; lock retained.");
      } else {
         audio_status_set("Committing staged graph before releasing the edit lock…");
      }
      return;
   }
   if (host) host->release_after_apply=FALSE;
   routing_admin_command_event_owner(audio_status,audio_profile,audio_owner,
      "audio-routing-lock-release","",NULL,NULL);
}
static void audio_lock_result(dict *row,const char *profile) {
   if (!row || !profile || strcmp(profile,audio_profile) ||
       g_strcmp0(selected(),audio_profile)) return;
   audio_lock_mine=dict_get_bool(row,"lock.mine",FALSE);
   audio_lock_held=dict_get_bool(row,"lock.held",FALSE);
   const char *lease_result=dict_get(row,"result","status");
   remote_host_tab_t *host=remote_host_active_session();
   if (host) {
      host->lock_mine=audio_lock_mine;
      host->lock_held=audio_lock_held;
      host->last_lock_request_us=0;
      if (!host->lock_mine) host->release_after_apply=FALSE;
      remote_host_lock_tab_update(host,row);
   }
   if (dict_get_bool(row,"lock.held",FALSE))
      g_snprintf(audio_lock_holder,sizeof(audio_lock_holder),
         "%s %s · server %s",
         audio_lock_mine?"Editing as":"Locked by",
         dict_get(row,"lock.username","unknown"),
         host && host->display_title?host->display_title:profile);
   else
      g_strlcpy(audio_lock_holder,"Graph unlocked (read-only until acquired)",
                sizeof(audio_lock_holder));
   if (host) g_strlcpy(host->lock_holder,audio_lock_holder,sizeof(host->lock_holder));
   audio_lock_refresh_ui();
   if (!strcmp(lease_result,"denied")) {
      audio_lock_writable=FALSE;
      audio_lock_refresh_ui();
      audio_status_set(dict_get(row,"reason","Destination denied graph editing permission."));
   } else if (!strcmp(lease_result,"busy")) {
      audio_status_set(audio_lock_holder);
   } else if (!strcmp(lease_result,"acquired") || !strcmp(lease_result,"renewed")) {
      audio_status_set("Exclusive edit lease acquired; graph changes are now enabled.");
   }
}

static GtkWidget *audio_apply_alert, *audio_apply_alert_text;
static char *audio_apply_alert_snapshot;
/* Automatic revisioned PUTs exclude device reconfiguration. */
static gboolean audio_live_apply_dispatch;
static gint64 audio_live_last_edit_us;
static void audio_save(GtkButton *button, gpointer unused);
static void audio_history_refresh(void) {
   rrui_schematic_viewer_t *schematic=server_active_schematic();
   if (schematic) {
      gboolean active=schematic->history && !schematic->gesture_active;
      if (GTK_IS_WIDGET(audio_history_undo_button))
         gtk_widget_set_sensitive(audio_history_undo_button,
            active && schematic->history_index>0);
      if (GTK_IS_WIDGET(audio_history_redo_button))
         gtk_widget_set_sensitive(audio_history_redo_button,
            active && schematic->history_index+1<schematic->history->len);
      return;
   }
   gboolean editable = audio_loaded && audio_editable && audio_history_ready && !*audio_pending_kind && audio_drag_node < 0;
   rrui_gtk_history_refresh(audio_history_window, editable);
   gboolean graph_undo = editable &&
      rrui_patch_history_can_step(&audio_history, FALSE);
   gboolean graph_redo = editable &&
      rrui_patch_history_can_step(&audio_history, TRUE);
   gboolean marks_undo = server_annotations_visible && server_marks &&
      server_marks->undo->len > 0;
   gboolean marks_redo = server_annotations_visible && server_marks &&
      server_marks->redo->len > 0;
   if (GTK_IS_WIDGET(audio_history_undo_button))
      gtk_widget_set_sensitive(audio_history_undo_button, graph_undo || marks_undo);
   if (GTK_IS_WIDGET(audio_history_redo_button))
      gtk_widget_set_sensitive(audio_history_redo_button, graph_redo || marks_redo);
}
static void audio_history_reset(void) {
   if (!audio_history_ready) {
      rrui_patch_history_init(&audio_history, AUDIO_HISTORY_MAX);
      audio_history_ready = TRUE;
   }
   char *snapshot = audio_document ? rr_audio_route_document_format(audio_document) : NULL;
   rrui_patch_history_reset(&audio_history, snapshot);
   if (audio_history.states && audio_history.states->len)
      rrui_patch_history_set_delivery(&audio_history, 0, RRUI_HISTORY_DELIVERY_APPLIED);
   g_free(snapshot);
   audio_history_refresh();
}
/* Resolve the rig's indexed geometry back to the same named block the
 * shared SrvRouting canvas displays. Only override a pure move label; keep
 * the generic descriptor for compound edits or wiring changes. */
static char *audio_history_move_label(const char *before, const char *description) {
   const char *prefix = "Move block: rig.";
   if (!before || !description || !g_str_has_prefix(description, prefix) || !audio_document)
      return NULL;
   const char *uuid = description + strlen(prefix);
   rr_audio_route_document_t *prior = g_new0(rr_audio_route_document_t, 1);
   if (!rr_audio_route_document_parse(before, prior, NULL, 0)) {
      g_free(prior);
      return NULL;
   }
   const rr_audio_route_rig_t *old = NULL, *now = NULL;
   for (unsigned i = 0; i < prior->rig_count; ++i)
      if (!strcmp(prior->rigs[i].uuid, uuid)) old = &prior->rigs[i];
   for (unsigned i = 0; i < audio_document->rig_count; ++i)
      if (!strcmp(audio_document->rigs[i].uuid, uuid)) now = &audio_document->rigs[i];
   char *result = NULL;
   if (old && now) {
      const char *alias = uuid;
      for (guint i = 0; audio_rigs && i < audio_rigs->len; ++i) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
         if (!strcmp(rig->id, uuid)) {
            alias = rig->alias;
            break;
         }
      }
      GString *names = g_string_new("");
      unsigned changed = 0;
      for (unsigned slot = 0; slot < SB_COUNT; ++slot) {
         if (old->placed[slot] == now->placed[slot] &&
             old->x[slot] == now->x[slot] && old->y[slot] == now->y[slot])
            continue;
         if (changed < 3) {
            if (changed) g_string_append(names, "; ");
            g_string_append_printf(names, "%s.%s", alias,
                                   slot == SB_RIG ? "backend" : server_specs[slot].name);
         }
         ++changed;
      }
      if (changed == 1) result = g_strdup_printf("Move block: %s", names->str);
      else if (changed > 1) result = g_strdup_printf("Move %u blocks: %s%s",
                                         changed, names->str, changed > 3 ? "; …" : "");
      g_string_free(names, TRUE);
   }
   g_free(prior);
   return result;
}
static void audio_history_capture_named(const char *name) {
   if (!audio_document || !audio_loaded || !audio_dirty || audio_history_restoring ||
       (audio_drag_node >= 0 || audio_place_active)) return;
   char *snapshot = rr_audio_route_document_format(audio_document);
   if (!snapshot) return;
   if (!audio_history_ready || !audio_history.states->len) {
      audio_history_reset();
   } else {
      const char *before = rrui_patch_history_at(&audio_history, audio_history.current);
      char *description = name ? g_strdup(name) :
         rrui_patch_history_describe_keyfile_diff(before, snapshot);
      char *precise = name ? NULL : audio_history_move_label(before, description);
      if (precise) {
         g_free(description);
         description = precise;
      }
      if (rrui_patch_history_capture_labeled(&audio_history, snapshot, description)) {
         rrui_patch_history_set_delivery(&audio_history, audio_history.current,
                                         RRUI_HISTORY_DELIVERY_PENDING);
         audio_live_last_edit_us = g_get_monotonic_time();
      }
      g_free(description);
   }
   g_free(snapshot);
}
static void audio_history_capture(void) {
   audio_history_capture_named(NULL);
}
/* Submission metadata refers to the staged snapshot, not a guessed causal
 * operation. Multiple edits may have been coalesced into one server PUT. */
static gint audio_history_find(const char *snapshot) {
   if (!audio_history_ready || !snapshot) return -1;
   /* A restored/redo state may equal an earlier snapshot. Prefer the
    * active branch's newest entry over a historically identical graph. */
   for (gint i = (gint)audio_history.current; i >= 0; --i) {
      const char *state = rrui_patch_history_at(&audio_history, (guint)i);
      if (state && !strcmp(state, snapshot)) return i;
   }
   return -1;
}
static void audio_history_mark(const char *snapshot, rrui_history_delivery_t delivery) {
   gint i = audio_history_find(snapshot);
   if (i >= 0) {
      rrui_patch_history_set_delivery(&audio_history, (guint)i, delivery);
      audio_history_refresh();
   }
}
static void audio_history_acknowledge(const char *snapshot, gboolean partial) {
   gint target = audio_history_find(snapshot);
   if (target < 0) return;
   /* Earlier pending operations belong to this acknowledged batch.
    * When the submitted graph omits device changes, none of those whole
    * history snapshots is fully acknowledged: keep ALL such rows amber. */
   for (gint i = 0; i <= target; ++i) {
      rrui_history_delivery_t delivery =
         rrui_patch_history_delivery(&audio_history, (guint)i);
      if (delivery == RRUI_HISTORY_DELIVERY_PENDING ||
          delivery == RRUI_HISTORY_DELIVERY_SENDING ||
          delivery == RRUI_HISTORY_DELIVERY_PARTIAL)
         rrui_patch_history_set_delivery(&audio_history, (guint)i,
            partial ? RRUI_HISTORY_DELIVERY_PARTIAL :
                      RRUI_HISTORY_DELIVERY_APPLIED);
   }
   audio_history_refresh();
}
/* In manual/non-live mode there may be no server response until APPLY.
 * Record preflight diagnostics against the currently staged state, without
 * treating a blocked operation as a successful graph edit. */
static void audio_history_warn_current(const char *message) {
   if (!message || !*message || !audio_history_ready) return;
   audio_history_capture();
   if (audio_history.states && audio_history.states->len) {
      rrui_patch_history_set_warning(&audio_history, audio_history.current, message);
      audio_history_refresh();
   }
}
static void audio_history_warn_submitted(const char *snapshot, const char *message) {
   if (!audio_history_ready || !snapshot || !*snapshot || !message) return;
   audio_history_capture();
   for (guint i = 0; i < audio_history.states->len; ++i) {
      const char *state = rrui_patch_history_at(&audio_history, i);
      if (state && !strcmp(state, snapshot)) {
         rrui_patch_history_set_warning(&audio_history, i, message);
         rrui_patch_history_set_delivery(&audio_history, i, RRUI_HISTORY_DELIVERY_PENDING);
         audio_history_refresh();
         return;
      }
   }
}
static gboolean audio_history_tick(gpointer ignored) {
   (void)ignored;
   remote_host_tab_t *host=remote_host_active_session();
   if (host) remote_host_tab_dirty_update(host,audio_dirty || host->draft!=NULL);
   audio_history_capture();
   audio_history_refresh();
   if (audio_dirty && audio_loaded && audio_editable &&
       !audio_auto_paused_for_rejection && !*audio_pending_kind && audio_drag_node < 0 && !audio_place_active &&
       audio_live_last_edit_us &&
       g_get_monotonic_time() - audio_live_last_edit_us >= 650000) {
      audio_live_last_edit_us = 0; /* one attempt per edit; no retry storm */
      /* Never auto-submit a graph with unconfirmed hardware changes.
       * Previously the automatic serializer removed newly added sound
       * cards, saved a misleading newer revision, and left the user's
       * visible card in an ephemeral local draft. Require one explicit
       * confirmed APPLY for the whole revision instead. */
      if (audio_devices_changed()) {
         audio_status_set("Sound-device changes NOT saved: click APPLY to confirm "
                          "the entire graph before Refresh, closing or restarting.");
      } else {
         audio_live_apply_dispatch = TRUE;
         audio_save(NULL, NULL);
         audio_live_apply_dispatch = FALSE;
      }
   }
   return G_SOURCE_CONTINUE;
}
static gboolean audio_history_restore(guint index, guint64 revision, gpointer user) {
   (void)user;
   /* Never roll a staged revision while a server Apply is unresolved. */
   if (!audio_loaded || !audio_editable || !audio_history_ready || *audio_pending_kind || audio_drag_node >= 0) return FALSE;
   audio_history_capture();
   if (revision != audio_history.revision || index == audio_history.current) return FALSE;
   gboolean redo = index > audio_history.current;
   const char *candidate = rrui_patch_history_at(&audio_history, index);
   if (!candidate) return FALSE;
   rr_audio_route_document_t *restored = g_new0(rr_audio_route_document_t, 1);
   if (!rr_audio_route_document_parse(candidate, restored, NULL, 0)) {
      g_free(restored);
      return FALSE;
   }
   audio_history_restoring = TRUE;
   g_clear_pointer(&audio_document, g_free);
   audio_document = restored;
   rrui_patch_history_commit_index(&audio_history, index);
   rrui_patch_history_set_delivery(&audio_history, index, RRUI_HISTORY_DELIVERY_PENDING);
   audio_dirty = TRUE;
   audio_page_fill(audio_active_page);
   audio_size_canvas();
   gtk_widget_queue_draw(audio_canvas);
   if (audio_status)
      audio_status_set( redo ? "Redo queued for automatic Apply." : "Undo queued for automatic Apply.");
   audio_history_restoring = FALSE;
   audio_live_last_edit_us = g_get_monotonic_time();
   audio_history_refresh();
   return TRUE;
}
/* Exclude one historical edit from the current draft, not a rollback
 * to an earlier snapshot. Conflicts and invalid graph candidates fail closed. */
static gboolean audio_history_exclude(guint index, guint64 revision, gpointer user) {
   (void)user;
   if (!audio_loaded || !audio_editable || !audio_dirty || !audio_history_ready ||
       *audio_pending_kind || audio_drag_node >= 0 || audio_place_active || !index)
      return FALSE;
   audio_history_capture();
   if (revision != audio_history.revision || index > audio_history.current) return FALSE;
   const char *before = rrui_patch_history_at(&audio_history, index - 1);
   const char *selected = rrui_patch_history_at(&audio_history, index);
   const char *current = rrui_patch_history_at(&audio_history, audio_history.current);
   char reason[256] = "";
   char *candidate = rrui_patch_history_exclude_keyfile_delta(before, selected,
                                                               current, reason, sizeof(reason));
   if (!candidate) {
      const char *message = *reason ? reason : "Unable to exclude that change safely";
      audio_status_set(message);
      rrui_gtk_history_report_error(audio_history_window, message);
      return FALSE;
   }
   rr_audio_route_document_t *restored = g_new0(rr_audio_route_document_t, 1);
   gboolean valid = rr_audio_route_document_parse(candidate, restored, reason, sizeof(reason));
   g_free(candidate);
   if (!valid) {
      gchar *message = g_strdup_printf("Cannot exclude change: %s",
                                       *reason ? reason : "resulting graph is invalid");
      audio_status_set(message);
      rrui_gtk_history_report_error(audio_history_window, message);
      g_free(message);
      g_free(restored);
      return FALSE;
   }
   /* Only stage: the normal authenticated, version-checked APPLY is separate. */
   g_clear_pointer(&audio_document, g_free);
   audio_document = restored;
   audio_dirty = TRUE;
   char *label = g_strdup_printf("Exclude: %s",
       rrui_patch_history_label(&audio_history, index) ?
       rrui_patch_history_label(&audio_history, index) : "change");
   audio_history_capture_named(label);
   g_free(label);
   /* Safe reconciliation follows the same automatic, revision-checked
    * path as every other non-device graph edit. */
   audio_page_fill(audio_active_page);
   audio_size_canvas();
   gtk_widget_queue_draw(audio_canvas);
   audio_status_set("Selected change excluded; automatic Apply pending. Review wiring.");
   audio_history_refresh();
   return TRUE;
}
static gboolean audio_history_step(gboolean redo) {
   audio_history_capture();
   if (!audio_history_ready || !rrui_patch_history_can_step(&audio_history, redo)) return FALSE;
   guint index = redo ? audio_history.current + 1 : audio_history.current - 1;
   return audio_history_restore(index, audio_history.revision, NULL);
}
static void audio_history_show_graph(GtkWidget *parent) {
   audio_history_capture();
   rrui_gtk_history_show(parent, &audio_history_window, &audio_history,
      "SrvRouting — Apply / Undo History",
      "Revisioned server graph operations. Amber means pending/partial; red means a submitted batch was rejected. A rejection does not prove which individual operation caused it. Annotation history is separate.",
      audio_history_restore, NULL,
      audio_loaded && audio_editable && audio_history_ready &&
      !*audio_pending_kind && audio_drag_node < 0);
   rrui_gtk_history_set_exclude(audio_history_window, audio_history_exclude);
}
static void audio_history_show(GtkButton *button, gpointer user) {
   (void)user;
   rrui_schematic_viewer_t *schematic=server_active_schematic();
   if (schematic) {
      rrui_schematic_viewer_history_show(button, schematic);
      return;
   }
   audio_history_show_graph(GTK_WIDGET(button));
}
/* A rejected PUT remains visible when later status updates arrive, even
 * when the History window is closed. The candidate may contain a batch of
 * edits, so the final operation is a locator, not a proven root cause. */
static void audio_apply_alert_clear(void) {
   g_clear_pointer(&audio_apply_alert_snapshot, g_free);
   if (GTK_IS_WIDGET(audio_apply_alert))
      gtk_widget_hide(audio_apply_alert);
}
static void audio_apply_alert_rejected(const char *snapshot, const char *reason,
                                       gboolean local_preflight) {
   if (!reason || !*reason) reason = "unknown graph validation failure";
   gint target = audio_history_find(snapshot);
   GString *edits = g_string_new(NULL);
   guint count = 0;
   if (target >= 0) {
      for (gint i = target; i > 0; --i) {
         rrui_history_delivery_t delivery =
            rrui_patch_history_delivery(&audio_history, (guint)i);
         if (delivery == RRUI_HISTORY_DELIVERY_APPLIED ||
             delivery == RRUI_HISTORY_DELIVERY_NONE) break;
         if (count < 3) {
            const char *op = rrui_patch_history_label(&audio_history, (guint)i);
            if (edits->len) g_string_prepend(edits, "; ");
            g_string_prepend(edits, op ? op : "Graph change");
         }
         ++count;
      }
   }
   char *operations = count ?
      g_strdup_printf("%u staged operation%s%s: %s%s", count, count == 1 ? "" : "s",
                      count > 3 ? " (last 3 shown)" : "",
                      edits->str, count > 3 ? "; …" : "") :
      g_strdup("Submitted operation could not be identified in local History");
   /* The source draft can include a device change that was deliberately
    * removed from the automatic PUT. Never suggest that change caused a
    * rejection of a graph which did not even contain it. */
   const gboolean devices_omitted = local_preflight ?
      audio_live_apply_dispatch && audio_devices_changed() :
      audio_pending_snapshot && audio_pending_draft_snapshot &&
         strcmp(audio_pending_snapshot, audio_pending_draft_snapshot);
   const gboolean generic_parser_error =
      strstr(reason, "header or syntax") != NULL;
   char *message = g_strdup_printf(
      "%s — graph NOT activated. Automatic Apply paused.\n%s\nReason: %s\n%s%s"
      "The failure identifies the submitted batch, not a proven individual cause. "
      "Open History to inspect or exclude edits; use APPLY to retry manually.",
      local_preflight ? "LOCAL VALIDATION REJECTED" : "SERVER REJECTED APPLY",
      operations, reason,
      devices_omitted ? "Device configuration in the draft was NOT included in this submission.\n" : "",
      generic_parser_error ?
         "Possible model/library mismatch or damaged payload. Compare schema, bytes and SHA256 in client and rrserver logs; rebuild and restart the server with the matching librustyrig.\n" : "");
   g_free(operations);
   if (GTK_IS_LABEL(audio_apply_alert_text)) {
      gtk_label_set_text(GTK_LABEL(audio_apply_alert_text), message);
      gtk_widget_set_tooltip_text(audio_apply_alert, message);
      gtk_widget_show(audio_apply_alert);
   }
   g_free(audio_apply_alert_snapshot);
   audio_apply_alert_snapshot = g_strdup(snapshot);
   Log(LOG_WARN, "gtk.srvrouting", "%s; change count=%u; staged operations: %s",
       message, count, edits->str);
   g_free(message);
   g_string_free(edits, TRUE);
}
static void audio_apply_alert_response(GtkInfoBar *bar, gint response, gpointer user) {
   (void)bar; (void)user;
   if (response == GTK_RESPONSE_APPLY) {
      /* The rejection pertains to the PCM graph, even when the
       * Schematic view has its own separate edit history open. */
      audio_history_show_graph(GTK_WIDGET(audio_apply_alert));
      gint index = audio_history_find(audio_apply_alert_snapshot);
      if (index >= 0 && audio_history_window && audio_history_window->view) {
         GtkTreePath *path = gtk_tree_path_new_from_indices(index, -1);
         GtkTreeSelection *selection = gtk_tree_view_get_selection(
            GTK_TREE_VIEW(audio_history_window->view));
         gtk_tree_selection_select_path(selection, path);
         gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(audio_history_window->view),
                                       path, NULL, TRUE, .5, 0.);
         gtk_tree_path_free(path);
      }
   } else audio_apply_alert_clear();
}
static void audio_history_clicked(GtkButton *button, gpointer user) {
   (void)user;
   const gboolean redo = GTK_WIDGET(button) == audio_history_redo_button;
   rrui_schematic_viewer_t *schematic=server_active_schematic();
   if (schematic) {
      rrui_schematic_viewer_history_step(schematic,!redo);
      audio_history_refresh();
      return;
   }
   if (!(audio_editable && audio_loaded && audio_history_step(redo)) &&
       server_annotations_visible && server_marks &&
       rr_marks_history(server_marks, redo))
      server_marks_save();
   audio_history_refresh();
}
/* All server page metadata comes from the staged and validated server
 * routing document, not the client's local logic-page global. */
static void audio_page_fill(unsigned wanted) {
   if (!audio_pages_combo || !audio_document) return;
   /* The page chooser only reflects the active destination's versioned
    * graph. No stale pages are selectable during a mesh target switch. */
   gtk_widget_set_sensitive(audio_pages_combo,audio_loaded || audio_document->page_count > 0);
   audio_page_refilling = TRUE;
   const size_t count = audio_document->page_count;
   rrui_gtk_patch_page_item_t *items =
      g_new0(rrui_gtk_patch_page_item_t, count);
   for (size_t i = 0; i < count; i++) {
      const rr_audio_route_page_t *p = &audio_document->pages[i];
      items[i] = (rrui_gtk_patch_page_item_t){
         .id=p->id, .name=p->title, .description=rr_gtk_page_domain_name(p->type)
      };
   }
   audio_active_page = rrui_gtk_patch_pages_fill(
      GTK_COMBO_BOX_TEXT(audio_pages_combo), items, count, wanted);
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(audio_pages_combo),
                             "__edit_page__", "Edit Current Page…");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(audio_pages_combo),
                             "__manage_pages__", "Manage Pages…");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(audio_pages_combo),
                             "__add_page__", "+ Add Page…");
   g_free(items);
   audio_page_refilling = FALSE;
}
static void audio_page_edit(GtkButton *button, gpointer user);
static void audio_pages_manage(GtkMenuItem *item, gpointer user);

typedef enum {
   AUDIO_PAGE_MANAGE,
   AUDIO_PAGE_EDIT,
   AUDIO_PAGE_CREATE,
   AUDIO_PAGE_DELETE
} audio_page_action_t;

typedef struct {
   GtkWidget *owner;
   GtkWidget *canvas;
   char profile[sizeof(audio_profile)];
   char mesh_owner[sizeof(audio_owner)];
   unsigned page;
   audio_page_action_t action;
   gint64 deadline;
   gboolean lease_requested;
} audio_page_request_t;

static void audio_page_request_free(gpointer data) {
   audio_page_request_t *request = data;
   g_object_set_data(G_OBJECT(request->owner), "rr-page-action-pending", NULL);
   g_object_unref(request->owner);
   g_object_unref(request->canvas);
   g_free(request);
}

static gboolean audio_page_action_allowed(void) {
   if (!audio_loaded || !audio_document || !*audio_profile) {
      audio_status_set("Server graph is still loading; retry after the pages are loaded.");
      return FALSE;
   }
   if (!audio_lock_writable || (audio_lock_held && !audio_lock_mine)) {
      audio_status_set(audio_lock_held && !audio_lock_mine ?
         audio_lock_holder : "Server graph is read-only; editing permission is required to manage pages.");
      return FALSE;
   }
   return TRUE;
}

static gboolean audio_page_request_run(gpointer data) {
   audio_page_request_t *request = data;
   /* Never reopen a dialog in a different host or after leaving this tab. */
   if (audio_canvas != request->canvas ||
       !gtk_widget_get_mapped(request->owner) ||
       strcmp(request->profile, audio_profile) ||
       strcmp(request->mesh_owner, audio_owner) ||
       ((request->action == AUDIO_PAGE_EDIT || request->action == AUDIO_PAGE_DELETE) &&
        request->page != audio_active_page)) {
      return G_SOURCE_REMOVE;
   }
   if (!audio_page_action_allowed()) {
      return G_SOURCE_REMOVE;
   }
   if (!*audio_pending_kind && audio_editable) {
      if (request->action == AUDIO_PAGE_MANAGE) {
         audio_pages_manage(NULL, NULL);
      } else {
         audio_page_edit(NULL, GINT_TO_POINTER(request->action == AUDIO_PAGE_CREATE ? 1 :
                                                request->action == AUDIO_PAGE_DELETE ? 2 : 0));
      }
      return G_SOURCE_REMOVE;
   }
   if (g_get_monotonic_time() >= request->deadline) {
      audio_status_set(*audio_pending_kind ?
         "Page action not opened: server graph commit still pending; retry after it completes." :
         "Page action not opened: edit lease not acquired; check the lock status and retry.");
      return G_SOURCE_REMOVE;
   }
   if (!*audio_pending_kind && !request->lease_requested) {
      request->lease_requested = TRUE;
      (void)audio_lock_request_for_edit();
   }
   return G_SOURCE_CONTINUE;
}

static void audio_page_action_queue(audio_page_action_t action) {
   if (!audio_page_action_allowed() || !GTK_IS_WIDGET(audio_canvas)) {
      return;
   }
   remote_host_tab_t *host = remote_host_active_session();
   GtkWidget *owner = host ? host->page : audio_canvas;
   if (g_object_get_data(G_OBJECT(owner), "rr-page-action-pending")) {
      return;
   }
   audio_page_request_t *request = g_new0(audio_page_request_t, 1);
   request->owner = g_object_ref(owner);
   request->canvas = g_object_ref(audio_canvas);
   request->page = audio_active_page;
   request->action = action;
   request->deadline = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
   g_strlcpy(request->profile, audio_profile, sizeof(request->profile));
   g_strlcpy(request->mesh_owner, audio_owner, sizeof(request->mesh_owner));
   g_object_set_data(G_OBJECT(owner), "rr-page-action-pending", request);
   if (*audio_pending_kind) {
      audio_status_set("Waiting for the pending server graph commit before opening the page dialog…");
   }
   /* Leave the combo/menu's activation stack before opening the MDI dialog. */
   g_timeout_add_full(G_PRIORITY_DEFAULT, 100, audio_page_request_run,
                      request, audio_page_request_free);
}

static void audio_page_changed(GtkComboBox *combo, gpointer user) {
   (void)user;
   if (audio_page_refilling || !audio_document) {
      return;
   }
   const gchar *id = gtk_combo_box_get_active_id(combo);
   if (!id) {
      return;
   }
   if (!strcmp(id, "__add_page__")) {
      char page_id[24];
      g_snprintf(page_id,sizeof(page_id),"%u",audio_active_page);
      audio_page_refilling=TRUE;
      gtk_combo_box_set_active_id(combo,page_id);
      audio_page_refilling=FALSE;
      audio_page_action_queue(AUDIO_PAGE_CREATE);
      return;
   }
   if (!strcmp(id, "__edit_page__") || !strcmp(id, "__manage_pages__")) {
      gboolean manage = !strcmp(id, "__manage_pages__");
      char page_id[24];
      g_snprintf(page_id, sizeof(page_id), "%u", audio_active_page);
      audio_page_refilling = TRUE;
      gtk_combo_box_set_active_id(combo, page_id);
      audio_page_refilling = FALSE;
      audio_page_action_queue(manage ? AUDIO_PAGE_MANAGE : AUDIO_PAGE_EDIT);
      return;
   }
   unsigned page = (unsigned)g_ascii_strtoull(id, NULL, 10);
   if (page == audio_active_page || !rr_audio_route_page_valid(audio_document, page)) {
      return;
   }
   server_marks_save();
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   server_audio_motion_clear();
   audio_drag_node = audio_drag_source = audio_drag_target = -1;
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   audio_active_page = page;
   audio_page_fill(page);
   audio_wire_armed = FALSE;
   audio_drag_source = audio_drag_target = -1;
   server_marks_reload();
   audio_size_canvas();
   server_schematic_refresh_schedule();
}
/* Server canvas colors are client-side page preferences, namespaced by
 * server profile. They never change a server audio graph or TLS identity. */
static char *audio_page_background_key(unsigned page) {
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, audio_view_identity(), -1);
   char *key = g_strdup_printf("server.audio.page.%s.%u.background", hash, page);
   g_free(hash);
   return key;
}
static gboolean audio_photo_export;
static int audio_photo_width,audio_photo_height;
static void audio_page_background_draw(GtkWidget *canvas, cairo_t *cr) {
   char *key = audio_page_background_key(audio_active_page);
   char *saved = rrclient_database_setting_get(key);
   const int width=audio_photo_export ? audio_photo_width : gtk_widget_get_allocated_width(canvas);
   const int height=audio_photo_export ? audio_photo_height : gtk_widget_get_allocated_height(canvas);
   rrui_gtk_page_background_paint(cr,saved,width,height);
   rr_audio_page_type_t type=RR_AUDIO_PAGE_ROUTING;
   if (audio_document) for (guint i=0;i<audio_document->page_count;i++)
      if (audio_document->pages[i].id==audio_active_page) {
         type=audio_document->pages[i].type;
         break;
      }
   rr_gtk_typed_page_tint(cr,width,height,type,TRUE);
   g_free(saved);
   g_free(key);
}
static gboolean audio_page_move_group_ids(const char *id, unsigned page, GPtrArray *ids);
static void audio_page_edit_for(GtkButton *button, gpointer user,
                                unsigned target, gboolean delete_confirmed,
                                gboolean delete_blocks, GPtrArray *move_ids);
static void audio_pages_manage(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   if (!audio_page_action_allowed()) {
      return;
   }
   if (!audio_editable || *audio_pending_kind) {
      audio_page_action_queue(AUDIO_PAGE_MANAGE);
      return;
   }
   graph_editor_state_t *owner = graph_editor_active;
   const size_t count = audio_document->page_count;
   if (!count || count > RR_AUDIO_ROUTE_MAX_PAGES) {
      return;
   }
   /* Own all dialog strings: server responses can replace the document
    * while the modal GTK loop is running. */
   rr_audio_route_page_t saved[RR_AUDIO_ROUTE_MAX_PAGES];
   rrui_gtk_patch_page_item_t items[RR_AUDIO_ROUTE_MAX_PAGES];
   unsigned order[RR_AUDIO_ROUTE_MAX_PAGES];
   memcpy(saved, audio_document->pages, count * sizeof(saved[0]));
   for (size_t i = 0; i < count; i++) {
      items[i] = (rrui_gtk_patch_page_item_t){saved[i].id, saved[i].title, saved[i].description};
   }
   unsigned delete_page = 0;
   gboolean delete_blocks = FALSE;
   if (!rrui_gtk_patch_pages_manage(audio_canvas, items, count, order,
                                    &delete_page, &delete_blocks)) {
      return;
   }
   if (owner != graph_editor_active || !audio_loaded || !audio_document ||
       !audio_editable || *audio_pending_kind ||
       audio_document->page_count != count ||
       memcmp(saved, audio_document->pages, count * sizeof(saved[0]))) {
      audio_status_set("Pages changed while the manager was open; reopen it to reorder.");
      return;
   }
   if (delete_page) {
      audio_page_edit_for(NULL, GINT_TO_POINTER(2), delete_page, TRUE, delete_blocks, NULL);
      return;
   }
   gboolean changed = FALSE;
   for (size_t i = 0; i < count; i++) {
      changed |= saved[i].id != order[i];
   }
   if (!changed) {
      return;
   }
   audio_history_capture();
   if (rr_audio_route_pages_reorder(audio_document, order, count)) {
      audio_dirty = TRUE;
      audio_page_fill(audio_active_page);
      audio_history_capture();
      audio_size_canvas();
      audio_status_set("Page order staged; APPLY to persist.");
   }
}
static void audio_page_edit_for(GtkButton *button, gpointer user,
                                unsigned target, gboolean delete_confirmed,
                                gboolean delete_blocks, GPtrArray *move_ids) {
   const gboolean create = GPOINTER_TO_INT(user) == 1;
   const gboolean delete_direct = GPOINTER_TO_INT(user) == 2;
   if (delete_direct && (delete_confirmed ? target : audio_active_page) == 1) return;
   if (!audio_page_action_allowed()) {
      return;
   }
   if (!audio_editable || *audio_pending_kind) {
      if (move_ids)
         audio_status_set("Wait for the server graph edit lease and pending Apply, then retry Send to Page.");
      else
         audio_page_action_queue(create ? AUDIO_PAGE_CREATE : delete_direct ? AUDIO_PAGE_DELETE : AUDIO_PAGE_EDIT);
      return;
   }
   graph_editor_state_t *editor_owner = graph_editor_active;
   const gint64 revision = audio_revision;
   const unsigned page = delete_confirmed ? target : audio_active_page;
   rr_audio_route_page_t current = {0};
   for (unsigned i = 0; i < audio_document->page_count; i++)
      if (audio_document->pages[i].id == page)
         current = audio_document->pages[i];
   GtkWidget *owner = GTK_IS_WIDGET(button) ? GTK_WIDGET(button) : audio_canvas;
   char *color_key = audio_page_background_key(page);
   char *saved_color = create ? NULL : rrclient_database_setting_get(color_key);
   rrui_gtk_patch_page_edit_result_t result = {0};
   char new_name[80]={0}, new_description[256]={0};
   rr_audio_page_type_t new_type=RR_AUDIO_PAGE_ROUTING;
   const gboolean accepted = create ?
      rr_gtk_typed_page_create(owner,new_name,sizeof(new_name),
         new_description,sizeof(new_description),&new_type,move_ids != NULL) :
      delete_direct ? (delete_confirmed ?
         (result.delete_requested = TRUE, result.delete_blocks = delete_blocks, TRUE) :
         rrui_gtk_patch_page_delete_dialog(owner,&result)) :
      rrui_gtk_patch_page_edit_dialog(
         owner,FALSE,current.title,current.description,saved_color,
         79,255,FALSE,&result);
   g_free(saved_color);
   g_free(color_key);
   if (accepted && (editor_owner != graph_editor_active || !audio_loaded ||
       !audio_document || !audio_editable || *audio_pending_kind ||
       revision != audio_revision || (!delete_confirmed && page != audio_active_page))) {
      audio_status_set("Server graph changed while the page dialog was open; reopen it before editing.");
      rrui_gtk_patch_page_edit_result_clear(&result);
      return;
   }
   if (accepted) {
      unsigned id = page;
      const gboolean deleting = result.delete_requested;
      const gboolean ok = deleting ?
         rr_audio_route_page_remove(audio_document, id, result.delete_blocks) :
         create ? rr_audio_route_page_add(audio_document,new_name,new_description,&id) :
                  rr_audio_route_page_update(audio_document,id,result.name,result.description);
      if (ok) {
         if (create) for (guint i=0;i<audio_document->page_count;i++)
            if (audio_document->pages[i].id==id) {
               audio_document->pages[i].type=new_type;
               break;
            }
         if(create && new_type!=RR_AUDIO_PAGE_ROUTING) {
            char error[256]={0};
            char *initialized=rr_gtk_typed_page_ensure(
               audio_document->compound_catalog,id,new_type,
               error,sizeof(error));
            if(initialized) {
               const gboolean saved=rr_audio_route_document_compounds_put(
                  audio_document,initialized,error,sizeof(error));
               rr_compound_catalog_text_free(initialized);
               if(!saved)
                  Log(LOG_WARN,"gtk.server-routing",
                     "Cannot stage page %u IC Interface: %s",
                     id,*error?error:"catalog rejected");
            } else
               Log(LOG_WARN,"gtk.server-routing",
                  "Cannot initialize page %u IC Interface: %s",
                  id,*error?error:"catalog rejected");
         }
         if (!deleting && !create) {
            char *key = audio_page_background_key(id);
            rrclient_database_setting_set(key,result.background);
            g_free(key);
         }
         /* Apply the existing selected-group move before navigation clears
          * the source selection. A failed move leaves the new page empty. */
         const gboolean moved = !move_ids ||
            audio_page_move_group_ids(g_ptr_array_index(move_ids, 0), id, move_ids);
         server_marks_save();
         audio_page_fill(deleting ? 1 : id);
         server_marks_reload();
         memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
         audio_dirty = TRUE;
         audio_size_canvas();
         if (audio_status && moved)
            audio_status_set(
               deleting ? "Page deleted; automatic Apply pending. Undo available."
                        : move_ids ? "Selection moved to new page; APPLY to persist."
                                   : "Server page staged; APPLY to persist.");
      } else if (audio_status) {
         audio_status_set(
            deleting ? "Page not empty or contains protected rig/worker or cross-page trunk blocks. Move or remove them first."
                     : "Could not update the selected page.");
      }
   }
   rrui_gtk_patch_page_edit_result_clear(&result);
}
static void audio_page_edit(GtkButton *button, gpointer user) {
   audio_page_edit_for(button, user, 0, FALSE, FALSE, NULL);
}

static const rr_audio_route_rig_t *audio_override(const char *uuid) {
   if (!audio_document || !uuid) {
      return NULL;
   }
   for (unsigned i = 0; i < audio_document->rig_count; i++) {
      if (!g_ascii_strcasecmp(audio_document->rigs[i].uuid, uuid)) {
         return &audio_document->rigs[i];
      }
   }
   return NULL;
}
static rr_audio_route_rig_t *audio_edit_override(const char *uuid) {
   if (!audio_document) {
      audio_document = g_new0(rr_audio_route_document_t, 1);
      rr_audio_route_document_init(audio_document);
   }
   return rr_audio_route_document_ensure(audio_document, uuid);
}
static rr_audio_route_state_t audio_rig_state(const char *uuid) {
   rr_audio_route_state_t state = rr_audio_route_document_state(audio_document, uuid);
   /* A physical source/sink exists only if the graph actually contains
    * its patch cable. Retired rig-local flags are not routing authority. */
   state.capture_to_rx = FALSE;
   state.playback_to_device = FALSE;
   if (audio_document && uuid) {
      for (unsigned i = 0; i < audio_document->capture_edge_count; i++)
         if (!g_ascii_strcasecmp(audio_document->capture_edges[i].rig_uuid, uuid))
            state.capture_to_rx = TRUE;
      for (unsigned i = 0; i < audio_document->sink_edge_count; i++)
         if (!g_ascii_strcasecmp(audio_document->sink_edges[i].rig_uuid, uuid))
            state.playback_to_device = TRUE;
   }
   return state;
}
static void audio_block_position(guint rig_index, guint slot, double *x, double *y) {
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
   const rr_audio_route_rig_t *saved = audio_override(rig->id);
   if (saved && saved->placed[slot]) {
      *x = saved->x[slot];
      *y = saved->y[slot];
   } else {
      *x = server_specs[slot].x;
      *y = server_specs[slot].y + rig_index * 1150.;
   }
}
/* Free-floating capture sources follow all SDR continuation nodes so
 * existing rig/modem/speaker/SDR indices and wiring remain stable. */
static guint audio_card_index_for_sink(guint sink_index) {
   if (audio_document) {
      for (guint i = 0; i < audio_document->capture_count; i++) {
         if (audio_document->captures[i].sink_ref == sink_index + 1u) {
            return i;
         }
      }
   }
   return G_MAXUINT;
}
static guint audio_card_speaker_channels(guint card_index) {
   if (!audio_document || card_index >= audio_document->capture_count) {
      return 0;
   }
   const guint ref = audio_document->captures[card_index].sink_ref;
   return ref && ref <= audio_document->sink_count ? audio_document->sinks[ref - 1].channels : 0;
}
static guint audio_capture_base(void) {
   guint count = (audio_rigs ? audio_rigs->len : 0) * SB_COUNT + (audio_modems ? audio_modems->len : 0);
   for (guint i = 0; audio_modems && i < audio_modems->len; i++) {
      const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, i);
      if (worker->is_sdr) {
         count += 3;
      }
   }
   return count;
}
/* SDR continuation nodes live after the physical sink nodes; map each
 * node back to its own slice and slot without borrowing a rig identity. */
static gboolean audio_sdr_node(guint node, guint *modem_index, guint *part) {
   const guint rigs = audio_rigs ? audio_rigs->len : 0;
   const guint modems = audio_modems ? audio_modems->len : 0;
   const guint base = rigs * SB_COUNT + modems;
   if (node < base || node >= audio_capture_base() || !audio_modems) {
      return FALSE;
   }
   guint ordinal = (node - base) / 3u;
   for (guint i = 0; i < modems; i++) {
      const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, i);
      if (!worker->is_sdr) {
         continue;
      }
      if (ordinal-- == 0) {
         if (modem_index) {
            *modem_index = i;
         }
         if (part) {
            *part = 1 + (node - base) % 3u;
         }
         return TRUE;
      }
   }
   return FALSE;
}
static gboolean audio_sdr_position(guint modem_index, unsigned part, double *x, double *y) {
   if (!x || !y || part >= RR_AUDIO_ROUTE_SDR_BLOCKS || !audio_modems || modem_index >= audio_modems->len) {
      return FALSE;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   if (!worker->is_sdr) {
      return FALSE;
   }
   const rr_audio_route_sdr_t *saved = audio_document ? rr_audio_route_document_sdr(audio_document, worker->name, false) : NULL;
   if (saved && saved->placed[part]) {
      *x = saved->x[part];
      *y = saved->y[part];
      return TRUE;
   }
   guint order = 0;
   for (guint i = 0; i < modem_index; i++) {
      const rr_server_audio_modem_view_t *previous = g_ptr_array_index(audio_modems, i);
      if (previous->is_sdr) {
         order++;
      }
   }
   *x = 40. + part * 350.;
   *y = 1120. + order * 245.;
   return TRUE;
}
/* Typed source-to-sink control links may bridge rig backends, but never
 * synthesize a PTT assertion or create frequency/mode feedback cycles. */
static gboolean audio_rig_control_link_edit(guint from, guint from_pin, guint to, guint to_pin, gboolean enable) {
   if (!audio_editable || !audio_loaded || !audio_document || !audio_rigs || !((from_pin == 4 && to_pin == 2) || (from_pin == 5 && to_pin == 3))) {
      return FALSE;
   }
   const guint fixed = audio_rigs->len * SB_COUNT;
   if (from >= fixed || to >= fixed || from % SB_COUNT != SB_RIG || to % SB_COUNT != SB_RIG || from / SB_COUNT == to / SB_COUNT) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *source = g_ptr_array_index(audio_rigs, from / SB_COUNT);
   const rr_server_audio_rig_view_t *target = g_ptr_array_index(audio_rigs, to / SB_COUNT);
   rr_audio_route_rig_t *saved = audio_edit_override(target->id);
   if (!saved) {
      return FALSE;
   }
   char *connection = from_pin == 4 ? saved->frequency_source_rig : saved->mode_source_rig;
   if (!enable && strcmp(connection, source->id)) {
      return FALSE;
   }
   char previous[64];
   g_strlcpy(previous, connection, sizeof(previous));
   g_strlcpy(connection, enable ? source->id : "", 64);
   char *validated = rr_audio_route_document_format(audio_document);
   if (!validated) {
      g_strlcpy(connection, previous, 64);
      return FALSE;
   }
   g_free(validated);
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
static gboolean audio_sdr_control_link_edit(guint from, guint from_pin, guint to, guint to_pin, gboolean enable) {
   if (!audio_editable || !audio_loaded || !audio_document || !audio_rigs || !audio_modems ||
       !((from_pin == 4 && to_pin == 1) || (from_pin == 5 && to_pin == 2))) {
      return FALSE;
   }
   const guint fixed = audio_rigs->len * SB_COUNT;
   if (from >= fixed || from % SB_COUNT != SB_RIG || to < fixed || to >= fixed + audio_modems->len) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, from / SB_COUNT);
   const rr_server_audio_modem_view_t *sdr = g_ptr_array_index(audio_modems, to - fixed);
   if (!sdr->is_sdr) {
      return FALSE;
   }
   rr_audio_route_sdr_t *slice = rr_audio_route_document_sdr(audio_document, sdr->name, TRUE);
   if (!slice) {
      return FALSE;
   }
   char *source = from_pin == 4 ? slice->frequency_source_rig : slice->mode_source_rig;
   if (!enable && strcmp(source, rig->id)) {
      return FALSE;
   }
   char previous[64];
   g_strlcpy(previous, source, sizeof(previous));
   g_strlcpy(source, enable ? rig->id : "", 64);
   /* Validate SDR VFO/control dependencies just like rig-to-rig links.
    * A rejected graph must leave the staged editor state unchanged. */
   char *validated = rr_audio_route_document_format(audio_document);
   if (!validated) {
      g_strlcpy(source, previous, 64);
      return FALSE;
   }
   g_free(validated);
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
static gboolean audio_sdr_edge_edit(guint from, guint to, gboolean enable) {
   if (!audio_loaded || !audio_editable || !audio_document || !audio_modems) {
      return FALSE;
   }
   const guint fixed = (audio_rigs ? audio_rigs->len : 0) * SB_COUNT;
   const guint count = audio_modems->len;
   guint modem_index = G_MAXUINT, part = 0, src_part = 0;
   if (from >= fixed && from < fixed + count) {
      modem_index = from - fixed;
      const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
      if (!worker->is_sdr) {
         return FALSE;
      }
      src_part = 0;
   } else if (audio_sdr_node(from, &modem_index, &src_part)) {
      if (src_part >= 3) {
         return FALSE;
      }
   } else {
      return FALSE;
   }
   guint destination_modem = G_MAXUINT;
   if (!audio_sdr_node(to, &destination_modem, &part) || destination_modem != modem_index || part != src_part + 1) {
      return FALSE;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   rr_audio_route_sdr_t *state = rr_audio_route_document_sdr(audio_document, worker->name, true);
   if (!state) {
      return FALSE;
   }
   state->edges[src_part] = enable;
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
static gboolean audio_modem_position(guint modem_index, double *x, double *y, guint *rig_index) {
   if (!audio_modems || modem_index >= audio_modems->len || !x || !y) {
      return FALSE;
   }
   const rr_server_audio_modem_view_t *modem = g_ptr_array_index(audio_modems, modem_index);
   if (modem->is_sdr) {
      /* No physical rig owns this receiver. Each slice gets an isolated row
       * of source -> RX mixer -> codec -> subscriber transport blocks. */
      if (!audio_sdr_position(modem_index, 0, x, y)) {
         return FALSE;
      }
      if (rig_index) {
         *rig_index = 0;
      }
      return TRUE;
   }
   if (!audio_rigs) {
      return FALSE;
   }
   for (guint i = 0; i < audio_rigs->len; i++) {
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
      if (strcmp(rig->id, modem->rig_uuid)) {
         continue;
      }
      const rr_audio_route_modem_t *saved = rr_audio_route_document_modem(audio_document, modem->rig_uuid, modem->name, false);
      if (saved && saved->placed) {
         *x = saved->x;
         *y = saved->y;
         if (rig_index) {
            *rig_index = i;
         }
         return TRUE;
      }
      guint index = 0;
      for (guint j = 0; j < modem_index; j++) {
         const rr_server_audio_modem_view_t *previous = g_ptr_array_index(audio_modems, j);
         if (!strcmp(previous->rig_uuid, modem->rig_uuid)) {
            index++;
         }
      }
      double anchor_x, anchor_y;
      audio_block_position(i, SB_SERIAL, &anchor_x, &anchor_y);
      *x = anchor_x + 350. + (index % 3) * 345.;
      *y = anchor_y + (index / 3) * 245.;
      if (rig_index) {
         *rig_index = i;
      }
      return TRUE;
   }
   return FALSE;
}
static gboolean audio_modem_link_edit(guint modem_index, guint destination, gboolean enable) {
   if (!audio_loaded || !audio_editable || !audio_document || !audio_modems || modem_index >= audio_modems->len ||
       (destination != SB_GAIN_CODEC && destination != SB_TX_16)) {
      return FALSE;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   /* A provisioned SDR source can be wired while USB capture is offline.
    * The worker remains inert until connected; graph cables are persisted
    * independently of whether hardware is currently present. */
   /* No cable from an independent SDR stream may target a rig mixer. */
   if (worker->is_sdr || !worker->online || !worker->pcm_output) {
      return FALSE;
   }
   double x, y;
   guint rig_index = 0;
   if (!audio_modem_position(modem_index, &x, &y, &rig_index)) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
   if (destination == SB_TX_16 && !rig->has_tx) {
      return FALSE;
   }
   const unsigned previous_count = audio_document->modem_count;
   rr_audio_route_modem_t *override = rr_audio_route_document_modem(audio_document, rig->id, worker->name, true);
   if (!override) {
      return FALSE;
   }
   const rr_audio_route_modem_t previous = *override;
   if (g_str_has_prefix(worker->name, "rrs.") && (audio_document->modem_count > previous_count || override->inherit_routing)) {
      /* A script port is SILENT until an administrator adds its exact
       * cable. Never seed its edges from ordinary rig/modem defaults. */
      override->network = false;
      override->playback = false;
      override->inherit_routing = false;
   } else if (override->inherit_routing) {
      rr_audio_route_document_modem_state(audio_document, rig->id, worker->name, &override->network, &override->playback);
      override->inherit_routing = false;
   }
   if (destination == SB_GAIN_CODEC) {
      override->network = enable;
   } else {
      override->playback = enable;
   }
   rr_audio_route_state_t state = audio_rig_state(rig->id);
   state.aux_to_transport = override->network;
   state.aux_to_playback = override->playback;
   rr_audio_route_matrix_t matrix;
   if (!rr_audio_route_compile_matrix(&state, &matrix)) {
      *override = previous;
      audio_document->modem_count = previous_count;
      return FALSE;
   }
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   if (audio_status) {
      audio_status_set( "Modem PCM cable staged; APPLY to update the server.");
   }
   return TRUE;
}
static gboolean audio_modem_hq_link_edit(guint modem_index, gboolean enable) {
   if (!audio_loaded || !audio_editable || !audio_document || !audio_modems || modem_index >= audio_modems->len) {
      return FALSE;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   if (worker->is_sdr || !worker->modem_hq_rate) {
      return FALSE;
   }
   rr_audio_route_modem_t *row = rr_audio_route_document_modem(audio_document, worker->rig_uuid, worker->name, true);
   if (!row) {
      return FALSE;
   }
   row->hq_input = enable;
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   if (audio_status) {
      audio_status_set( "Native-rate modem PCM cable staged; APPLY to activate.");
   }
   return TRUE;
}
static gboolean audio_link_on(const rr_audio_route_state_t *r, guint src, guint dst) {
   if (src == SB_RX_HQ && dst == SB_RX_SRC) {
      return TRUE;
   }
   if (src == SB_RX_SRC && dst == SB_RX_16) {
      return TRUE;
   }
   if (src == SB_RX_16 && dst == SB_GAIN_CODEC) {
      return r->remote_rx;
   }
   if (src == SB_SERIAL && dst == SB_GAIN_CODEC) {
      return r->aux_to_transport;
   }
   if (src == SB_SERIAL && dst == SB_TX_16) {
      return r->aux_to_playback;
   }
   if (src == SB_GAIN_CODEC && dst == SB_NET_RX) {
      return TRUE;
   }
   if (src == SB_RX_16 && dst == SB_GAIN_SERIAL) {
      return r->serial_rx;
   }
   if (src == SB_NET_TX && dst == SB_GAIN_SERIAL) {
      return r->talkback_to_serial;
   }
   if (src == SB_RX_HQ && dst == SB_TX_HQ) {
      return r->capture_monitor && r->capture_to_rx;
   }
   if (src == SB_RX_HQ && dst == SB_NET_RX)
      return r->remote_rx && r->capture_to_rx;
   if (src == SB_NET_TX && dst == SB_TX_HQ)
      return r->tx_playback;
   if (src == SB_GAIN_SERIAL && dst == SB_SERIAL) {
      return r->modem_input_enabled;
   }
   if (src == SB_NET_TX && dst == SB_TX_16) {
      return r->tx_playback;
   }
   if (src == SB_TX_16 && dst == SB_TX_SRC) {
      return TRUE;
   }
   if (src == SB_TX_SRC && dst == SB_TX_HQ) {
      return TRUE;
   }
   return FALSE;
}
static gboolean audio_link_supported(guint src, guint dst) {
   return (src == SB_RX_16 && (dst == SB_GAIN_CODEC || dst == SB_GAIN_SERIAL)) || (src == SB_SERIAL && (dst == SB_GAIN_CODEC || dst == SB_TX_16)) ||
          (src == SB_NET_TX && (dst == SB_TX_16 || dst == SB_GAIN_SERIAL || dst == SB_TX_HQ)) ||
          (src == SB_RX_HQ && dst == SB_NET_RX) ||
          (src == SB_GAIN_SERIAL && dst == SB_SERIAL) || (src == SB_RX_HQ && dst == SB_TX_HQ);
}
static gboolean audio_link_edit(guint rig_index, guint src, guint dst, gboolean enable) {
   if (!audio_loaded || !audio_editable || !audio_rigs || rig_index >= audio_rigs->len || !audio_link_supported(src, dst)) {
      return FALSE;
   }
   rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
   rr_audio_route_rig_t *rig = audio_edit_override(view->id);
   if (!rig) {
      return FALSE;
   }
   rr_audio_route_state_t before = rig->state;
   if ((dst == SB_GAIN_CODEC && src == SB_RX_16) ||
       (dst == SB_NET_RX && src == SB_RX_HQ)) {
      rig->state.remote_rx = enable;
   } else if (dst == SB_GAIN_CODEC && src == SB_SERIAL) {
      rig->state.aux_to_transport = enable;
   } else if (dst == SB_TX_16 && src == SB_SERIAL) {
      if (!view->has_tx) {
         return FALSE;
      }
      rig->state.aux_to_playback = enable;
   } else if (dst == SB_GAIN_SERIAL && src == SB_RX_16) {
      rig->state.serial_rx = enable;
   } else if (dst == SB_GAIN_SERIAL && src == SB_NET_TX) {
      rig->state.talkback_to_serial = enable;
   } else if (src == SB_GAIN_SERIAL && dst == SB_SERIAL) {
      rig->state.modem_input_enabled = enable;
   } else if (src == SB_RX_HQ && dst == SB_TX_HQ) {
      if (!view->has_rx || !view->has_tx) {
         return FALSE;
      }
      rig->state.capture_monitor = enable;
   } else if (src == SB_NET_TX) {
      if (!view->has_tx) {
         return FALSE;
      }
      rig->state.tx_playback = enable;
   }
   rr_audio_route_matrix_t route_validation;
   if (!rr_audio_route_compile_matrix(&rig->state, &route_validation)) {
      rig->state = before;
      return FALSE;
   }
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   if (audio_status) {
      audio_status_set( "PCM cable staged. APPLY to change the live server.");
   }
   return TRUE;
}
/* Physical device pin rows are laid out per *side*: playback inputs on
 * the left, capture outputs on the right. 10px stereo input spacing used
 * to overlay 19/34px tabs and obscure FR on full-duplex cards. */
static double audio_card_pin_y(unsigned count, unsigned channel) {
   if (count <= 1u)
      return RR_GTK_GRAPH_PIN_MONO_Y;
   if (count == 2u)
      return channel ? RR_GTK_GRAPH_PIN_R_Y : RR_GTK_GRAPH_PIN_L_Y;
   return 70. + 28. * channel;
}
static double audio_card_visual_height(unsigned playback, unsigned capture) {
   const unsigned lanes = MAX(playback, capture);
   if (!lanes) {
      return RR_GTK_GRAPH_COMPACT_H;
   }
   /* Match the shared caption footer and PCM telemetry envelope. The
    * card's last port determines its height, not its driver name. */
   rr_gtk_graph_port_t pins[] = {
      {.name = "FIRST", .y = audio_card_pin_y(lanes, 0)},
      {.name = "LAST", .y = audio_card_pin_y(lanes, lanes - 1u)}
   };
   rr_gtk_graph_node_t face = {.ports = pins, .port_count = G_N_ELEMENTS(pins),
                               .pcm_stats = TRUE};
   return rr_gtk_graph_node_height(&face);
}
static void audio_size_canvas(void) {
   if (!audio_canvas) {
      return;
   }
   guint rigs = audio_rigs ? audio_rigs->len : 0;
   double width = 1200., height = MAX(900., 40. + rigs * 1150.);
   for (guint i = 0; i < rigs; i++) {
      /* Include both saved and default block coordinates. Previously only
       * saved positions grew the canvas, while the default layout extends
       * beyond x=1790; those untouched blocks could be drawn off-canvas
       * and no amount of panning would reach them. */
      for (guint p = 0; p < SB_COUNT; p++) {
         double x, y;
         audio_block_position(i, p, &x, &y);
         if (isfinite(x) && isfinite(y)) {
            width = MAX(width, x + RR_GTK_GRAPH_NODE_W + 220.);
            height = MAX(height, y + RR_GTK_GRAPH_NODE_H + 220.);
         }
      }
   }
   for (guint i=0;i<srvgpio_controller_count();i++) {
      const srvgpio_block_t *b=srvgpio_controller_line(i,0);
      if(!b) continue;
      width=MAX(width,b->x+RR_GTK_GRAPH_NODE_W+50.);
      height=MAX(height,b->y+MAX(RR_GTK_GRAPH_NODE_H,
                    125.+28.*srvgpio_controller_lines(i))+100.);
   }
   rr_marks_bounds(server_marks, &width, &height);
   if (audio_document) {
      for (unsigned i = 0; i < audio_document->sink_count; i++) {
         const rr_audio_route_sink_node_t *node = &audio_document->sinks[i];
         width = MAX(width, node->x + RR_GTK_GRAPH_NODE_W + 40.);
         height = MAX(height, node->y + RR_GTK_GRAPH_NODE_H + 40.);
      }
      for (unsigned i = 0; i < audio_document->capture_count; i++) {
         const rr_audio_route_capture_node_t *node = &audio_document->captures[i];
         const rr_audio_route_sink_node_t *speaker =
            node->sink_ref && node->sink_ref <= audio_document->sink_count
            ? &audio_document->sinks[node->sink_ref - 1u] : NULL;
         width = MAX(width, node->x + RR_GTK_GRAPH_NODE_W + 40.);
         height = MAX(height, node->y + audio_card_visual_height(speaker ? speaker->channels : 0, node->channels) + 40.);
      }
   }
   if (audio_modems) {
      for (guint i = 0; i < audio_modems->len; i++) {
         double x, y;
         if (audio_modem_position(i, &x, &y, NULL)) {
            width = MAX(width, x + RR_GTK_GRAPH_NODE_W + 40.);
            height = MAX(height, y + RR_GTK_GRAPH_NODE_H + 40.);
         }
      }
   }
   if (audio_modems) {
      for (guint i = 0; i < audio_modems->len; i++) {
         const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, i);
         if (!worker->is_sdr) {
            continue;
         }
         for (unsigned part = 1; part < RR_AUDIO_ROUTE_SDR_BLOCKS; part++) {
            double x = 0., y = 0.;
            if (audio_sdr_position(i, part, &x, &y)) {
               width = MAX(width, x + RR_GTK_GRAPH_NODE_W + 40.);
               height = MAX(height, y + RR_GTK_GRAPH_NODE_H + 40.);
            }
         }
      }
   }
   for (unsigned i = 0; audio_document && i < audio_document->trunk_count; i++) {
      const rr_audio_route_trunk_t *t = &audio_document->trunks[i];
      for (unsigned side = 0; side < 2; side++) {
         if (t->page[side] != audio_active_page) {
            continue;
         }
         width = MAX(width, t->x[side] + RR_GTK_GRAPH_NODE_W + 40.);
         height = MAX(height, t->y[side] + RRUI_TRUNK_HEADER_HEIGHT + (t->circuits + 1u) * RRUI_TRUNK_ROW_HEIGHT + RRUI_TRUNK_FOOTER_HEIGHT + 40.);
      }
   }
   for (unsigned i = 0; audio_document && i < audio_document->tone_count; i++) {
      width = MAX(width, audio_document->tones[i].x + RR_GTK_GRAPH_NODE_W + 40.);
      height = MAX(height, audio_document->tones[i].y + RR_GTK_GRAPH_COMPACT_H + 40.);
   }
   if (audio_drag_bounded) {
      width = MAX(width, audio_drag_limit_x + RR_GTK_GRAPH_NODE_W + 48.);
      height = MAX(height, audio_drag_limit_y + audio_drag_extent_h + 48.);
   }
   /* Keep enough free workspace for mouse-drag panning even when the
    * graph is smaller than the scrolled window (notably on 4K displays). */
   /* A newly constructed/parked editor can have zoom=0 before its
    * host view is restored. Dividing by zero here previously passed an
    * overflowing rectangle to GTK/pixman on first Remote tab display. */
   const double zoom = isfinite(audio_zoom) && audio_zoom >= .10 ?
                       MIN(audio_zoom, 6.) : 1.;
   if (audio_scroller) {
      int viewport_w = gtk_widget_get_allocated_width(audio_scroller);
      int viewport_h = gtk_widget_get_allocated_height(audio_scroller);
      if (viewport_w > 1 && viewport_h > 1) {
         width = MAX(width + 220., ((double)viewport_w + 480.) / zoom);
         height = MAX(height + 220., ((double)viewport_h + 360.) / zoom);
      }
   }
   /* GTK allocation is an int and pixman has narrower practical bounds. */
   int pixels_w = isfinite(width) ? (int)CLAMP(ceil(width * zoom), 1., 32760.) : 1200;
   int pixels_h = isfinite(height) ? (int)CLAMP(ceil(height * zoom), 1., 32760.) : 900;
   gtk_widget_set_size_request(audio_canvas,pixels_w,pixels_h);
   gtk_widget_queue_draw(audio_canvas);
   server_schematic_refresh_schedule();
}
/* Re-evaluate available pan room when the window/viewport is resized.
 * Needed when the canvas was first sized before GTK realized the tab. */
static void audio_scroller_resized(GtkWidget *widget, GtkAllocation *allocation, gpointer unused) {
   (void)unused;
   if (widget != audio_scroller) return;
   if (!audio_canvas || !allocation || allocation->width <= 1 || allocation->height <= 1) {
      return;
   }
   int minimum_w = allocation->width + 480;
   int minimum_h = allocation->height + 360;
   int request_w = -1, request_h = -1;
   gtk_widget_get_size_request(audio_canvas, &request_w, &request_h);
   if (request_w < minimum_w || request_h < minimum_h) {
      audio_size_canvas();
   }
}
static void server_audio_view_clear(server_audio_view_t *view) {
   if (!view) {
      return;
   }
   for (guint i = 0; i < view->count; i++) {
      if (view->nodes && view->nodes[i].compound_symbol)
         g_free((gpointer)view->nodes[i].face_controls);
      g_free(view->ids[i]);
      g_free(view->details[i]);
      g_free(view->titles[i]);
   }
   g_free(view->ids);
   g_free(view->details);
   g_free(view->titles);
   for (guint i = 0; view->port_labels && i < view->count * 256u; i++) {
      g_free(view->port_labels[i]);
   }
   g_free(view->port_labels);
   g_free(view->nodes);
   g_free(view->ports);
   g_free(view->edges);
   memset(view, 0, sizeof(*view));
}
static void server_audio_motion_clear(void) {
   if (audio_motion_view_valid) {
      server_audio_view_clear(&audio_motion_view);
      audio_motion_view_valid = FALSE;
   }
}
static void server_audio_edge(server_audio_view_t *v, guint rig_index, guint src, guint dst) {
   v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
      .from = rig_index * SB_COUNT + src,
      .to = rig_index * SB_COUNT + dst,
      .kind = RR_GTK_GRAPH_NORMAL
   };
}
/* The editor retains disconnected/offline sound-card blocks for repair.
 * Only mark a card stale when the server has supplied a complete inventory;
 * never mistake an inventory still being fetched for a missing device.
 * Opaque URI patterns and default aliases remain unresolved until opened. */
static gboolean audio_card_endpoint_in_inventory(const char *configured, gboolean capture) {
   if (!audio_devices_ready || !configured || !*configured ||
       !strcmp(configured, "default") || g_str_has_suffix(configured, "://default") ||
       strstr(configured, "dev="))
      return TRUE;
   /* Arbitrary ALSA PCM names (hw:, plughw:, default, etc.) and numeric
    * Pulse indices are resolvable by the backend but need not appear
    * literally in the discovery catalog. Never mark those dead based only
    * on a nonmatching label. */
   if (g_str_has_prefix(configured, "alsa://") || g_str_has_prefix(configured, "alsa:") ||
       (g_str_has_prefix(configured, "pulse://") &&
        strspn(configured + strlen("pulse://"), "0123456789") == strlen(configured + strlen("pulse://"))))
      return TRUE;
   GPtrArray *devices = capture ? audio_capture_devices : audio_playback_devices;
   for (guint i = 0; devices && i < devices->len; i++) {
      const server_pulse_device_t *endpoint = g_ptr_array_index(devices, i);
      if (!g_strcmp0(configured, endpoint->uri) || !g_strcmp0(configured, endpoint->name))
         return TRUE;
   }
   return FALSE;
}
/* Tone detectors subscribe to the selected PCM bus. A normal output
 * socket can fan out to detectors without a special detector-only jack.
 * The executor still receives the authoritative bus ID. */
static const struct {
   guint slot, pin;
   rr_audio_tone_bus_t bus;
} tone_ports[] = {
   {SB_RX_16, 1, RR_AUDIO_TONE_RX_16},
   {SB_RX_HQ, 1, RR_AUDIO_TONE_RX_HQ},
   {SB_NET_RX, 1, RR_AUDIO_TONE_NETWORK_16},
   {SB_SERIAL, 2, RR_AUDIO_TONE_AUX_16},
   {SB_TX_HQ, 1, RR_AUDIO_TONE_TX_HQ}
};
static guint audio_tone_base(void) {
   return audio_trunk_base() + (audio_document ? audio_document->trunk_count * 2u : 0u) +
          srvgpio_controller_count();
}
static gboolean audio_tone_index(guint node, guint *index) {
   guint base = audio_tone_base();
   if (!audio_document || node < base || node - base >= audio_document->tone_count) {
      return FALSE;
   }
   if (index) {
      *index = node - base;
   }
   return TRUE;
}
static gboolean audio_tone_link(guint from, guint pin, guint to, guint target_pin, gboolean enable) {
   guint index;
   if (!audio_document || !audio_editable || !audio_rigs || from >= audio_rigs->len * SB_COUNT ||
       target_pin != 0 || !audio_tone_index(to, &index)) {
      return FALSE;
   }
   rr_audio_route_tone_t *tone = &audio_document->tones[index];
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, from / SB_COUNT);
   for (guint i = 0; i < G_N_ELEMENTS(tone_ports); i++) {
      if (from % SB_COUNT != tone_ports[i].slot || pin != tone_ports[i].pin) {
         continue;
      }
      if (!enable && (g_ascii_strcasecmp(tone->source_rig, rig->id) || tone->source_bus != tone_ports[i].bus)) {
         return FALSE;
      }
      if (enable) {
         g_strlcpy(tone->source_rig, rig->id, sizeof(tone->source_rig));
         tone->source_bus = tone_ports[i].bus;
      } else {
         tone->source_rig[0] = 0;
      }
      audio_dirty = TRUE;
      return TRUE;
   }
   return FALSE;
}
/* A detector may drive the logical CW KEY input, not the PTT input.
 * The radio driver consumes the logical signal through the server API. */
static gboolean audio_key_link(guint from, guint pin, guint to, guint target_pin, gboolean enable) {
   guint index;
   if (!audio_editable || !audio_document || !audio_rigs ||
       !audio_tone_index(from, &index) || pin != 1 ||
       to >= audio_rigs->len * SB_COUNT || to % SB_COUNT != SB_RIG ||
       target_pin != RR_AUDIO_ROUTE_RIG_KEY_PORT) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, to / SB_COUNT);
   if (!rig->has_tx) {
      return FALSE;
   }
   rr_audio_route_rig_t *saved = audio_edit_override(rig->id);
   if (!saved) {
      return FALSE;
   }
   char source[80];
   g_snprintf(source, sizeof(source), "tone.%s", audio_document->tones[index].id);
   if (!enable && strcmp(saved->key_source, source)) {
      return FALSE;
   }
   g_strlcpy(saved->key_source, enable ? source : "", sizeof(saved->key_source));
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
/* Running PCM connections are flat, but cross-page cables are drawn only
 * through explicit trunk terminals, one physical lane at a time. */
static gboolean audio_trunk_bridges_port(const rr_audio_route_document_t *doc,
   const char *source, guint source_pin, const char *sink, guint sink_pin);
/* Companion TCI blocks are visually positioned per server/profile, while
 * their cable identities and execution state live in the shared server
 * routing document. Moving them never changes the CAT/PTT backend. */
static gchar *audio_tci_position_key(const char *id) {
   return g_strdup_printf("server.audio.tci.position.%s.%s",
                          audio_view_identity(),id);
}
typedef struct { double x,y; gboolean valid; } audio_tci_visual_t;
static GHashTable *audio_tci_position_cache;
static GHashTable *audio_tci_visual_cache(void) {
   if(!audio_tci_position_cache)
      audio_tci_position_cache=g_hash_table_new_full(g_str_hash,g_str_equal,
                                                     g_free,g_free);
   return audio_tci_position_cache;
}
static void audio_tci_position_get(const char *id,double *x,double *y) {
   char *key=audio_tci_position_key(id);
   GHashTable *cache=audio_tci_visual_cache();
   audio_tci_visual_t *pos=g_hash_table_lookup(cache,key);
   if(!pos) {
      pos=g_new0(audio_tci_visual_t,1);
      char *saved=rrclient_database_setting_get(key);
      if(saved) {
         char *end=NULL;
         double px=g_ascii_strtod(saved,&end);
         if(end!=saved && *end==',') {
            char *final=NULL;
            double py=g_ascii_strtod(end+1,&final);
            if(final && !*final && isfinite(px) && isfinite(py) &&
               px>=0. && py>=0. && px<100000. && py<100000.) {
               pos->x=px;pos->y=py;pos->valid=TRUE;
            }
         }
      }
      g_free(saved);
      g_hash_table_insert(cache,g_strdup(key),pos);
   }
   if(pos->valid){*x=pos->x;*y=pos->y;}
   g_free(key);
}
static void audio_tci_position_save(const char *id,double x,double y) {
   char a[G_ASCII_DTOSTR_BUF_SIZE],b[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(a,sizeof(a),x);
   g_ascii_dtostr(b,sizeof(b),y);
   gchar *value=g_strdup_printf("%s,%s",a,b);
   char *key=audio_tci_position_key(id);
   if(rrclient_database_setting_set(key,value)) {
      audio_tci_visual_t *pos=g_new0(audio_tci_visual_t,1);
      *pos=(audio_tci_visual_t){.x=x,.y=y,.valid=TRUE};
      g_hash_table_replace(audio_tci_visual_cache(),g_strdup(key),pos);
   }
   g_free(key);g_free(value);
}
static void server_audio_view_build(server_audio_view_t *v) {
   memset(v, 0, sizeof(*v));
   guint rigs = audio_rigs ? audio_rigs->len : 0;
   guint modems = audio_modems ? audio_modems->len : 0;
   const guint captures = audio_document ? audio_document->capture_count : 0;
   guint sdrs = 0;
   for (guint i = 0; i < modems; i++) {
      if (((const rr_server_audio_modem_view_t *)g_ptr_array_index(audio_modems, i))->is_sdr) {
         sdrs++;
      }
   }
   const guint existing = rigs * SB_COUNT + modems + sdrs * 3u + captures;
   const guint trunks = audio_document ? audio_document->trunk_count : 0;
   guint tci_rigs=0;
   if(audio_document)for(guint i=0;i<rigs;i++) {
      const rr_server_audio_rig_view_t *r=g_ptr_array_index(audio_rigs,i);
      if(!g_ascii_strcasecmp(r->backend_type,"tci") || r->tci_listen_url[0])
         tci_rigs++;
   }
   v->count = existing + trunks * 2u + srvgpio_controller_count() +
      (audio_document ? audio_document->tone_count + audio_document->addon_count : 0u) +
      4u*tci_rigs;
   v->nodes = g_new0(rr_gtk_graph_node_t, MAX(v->count, 1u));
   v->ports = g_new0(rr_gtk_graph_port_t, MAX(v->count, 1u) * 256u);
   v->port_labels = g_new0(gchar *, MAX(v->count, 1u) * 256u);
   v->ids = g_new0(gchar *, MAX(v->count, 1u));
   v->details = g_new0(gchar *, MAX(v->count, 1u));
   v->titles = g_new0(gchar *, MAX(v->count, 1u));
   v->edges = g_new0(rr_gtk_graph_edge_t, MAX(rigs * 20u + modems * 5u + sdrs * 3u + (audio_document ? audio_document->sink_edge_count : 0) +
                                                 (audio_document ? audio_document->capture_edge_count : 0) + trunks * (RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS * 2u + 2u) +
                                                 (srvgpio_model.links ? srvgpio_model.links->len : 0) + RR_AUDIO_ROUTE_MAX_TONES +
                                                 (audio_document ? audio_document->ic_link_count : 0) + rigs,
                                              1u));
   static const guint topology[][2] = {{SB_RX_HQ, SB_RX_SRC},       {SB_RX_SRC, SB_RX_16},       {SB_RX_16, SB_GAIN_CODEC},
                                       {SB_SERIAL, SB_GAIN_CODEC},  {SB_SERIAL, SB_TX_16},        {SB_GAIN_CODEC, SB_NET_RX},
                                       {SB_RX_16, SB_GAIN_SERIAL},  {SB_GAIN_SERIAL, SB_SERIAL}, {SB_NET_TX, SB_GAIN_SERIAL},
                                       {SB_RX_HQ, SB_TX_HQ},        {SB_NET_TX, SB_TX_16},       {SB_TX_16, SB_TX_SRC},
                                       {SB_TX_SRC, SB_TX_HQ}};
   for (guint i = 0; i < rigs; i++) {
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
      rr_audio_route_state_t state = audio_rig_state(rig->id);
      for (guint slot = 0; slot < SB_COUNT; slot++) {
         guint n = i * SB_COUNT + slot;
         rr_gtk_graph_node_t *node = &v->nodes[n];
         rr_gtk_graph_port_t *pins = &v->ports[n * 256u];
         const server_block_spec_t *spec = &server_specs[slot];
         double x, y;
         audio_block_position(i, slot, &x, &y);
         /* Rig-owned hardware is not a graph node. Physical I/O is created
          * only by explicit sound-card/source blocks and their patch cables. */
         v->ids[n] = slot == SB_RIG ? g_strdup_printf("%s.backend", rig->alias) :
                                      g_strdup_printf("%s.%s", rig->alias, spec->name);
         if (slot == SB_GAIN_CODEC || slot == SB_GAIN_SERIAL) {
            v->details[n] = g_strdup_printf("%u%% · server mixer", slot == SB_GAIN_CODEC ? state.remote_gain_percent : state.serial_gain_percent);
         } else if (slot == SB_RX_SRC) {
            v->details[n] = g_strdup_printf("%u Hz → 16000 Hz", rig->hq_rate);
         } else if (slot == SB_TX_SRC) {
            v->details[n] = g_strdup_printf("16000 Hz → %u Hz", rig->hq_rate);
         } else if (slot == SB_RIG) {
            v->details[n] = g_strdup_printf("CAT: %s. Backend %s · rig %s · %s. Physical microphone "
                                            "and speaker PCM are owned by independent sound-card blocks.",
                                            rig->backend_connection, rig->backend_type, rig->alias,
                                            rig->backend_enabled ? "control only" : "DISABLED (enabled=false)");
         } else if (slot == SB_NET_RX || slot == SB_NET_TX) {
            const gboolean sending = slot == SB_NET_RX;
            const unsigned pcm_rate = sending ? rig->transport_rx_rate : rig->transport_tx_rate;
            const unsigned lanes = sending ? rig->transport_rx_channels : rig->transport_tx_channels;
            const char *codec = sending ? rig->transport_rx_codec : rig->transport_tx_codec;
            v->details[n] = pcm_rate && (lanes == 1 || lanes == 2) ?
               g_strdup_printf("%s: codec %s, %u Hz, %u mono lane%s (L%s). "
                               "PTT and codec authorization remain server-owned.",
                               sending ? "Network RX encoder" : "Authorized TX decoder",
                               *codec ? codec : "unknown", pcm_rate, lanes,
                               lanes == 2 ? "s" : "", lanes == 2 ? "/R" : "") :
               g_strdup_printf("%s: PCM profile %s. No unique negotiated "
                               "rate/channel shape reported; L-only 16 kHz "
                               "placeholder until a media channel is selected.",
                               sending ? "Network RX encoder" : "Authorized TX decoder",
                               *codec ? codec : "pending");
         } else if (slot == SB_SERIAL) {
            v->details[n] = g_strdup("16 kHz PCM IN/OUT · output may feed network mixer; no PTT");
         } else {
            v->details[n] = g_strdup("Shared PCM engine");
         }
         *node = (rr_gtk_graph_node_t){.x = x,
                                       .y = y,
                                       .selected = audio_selected_nodes[n],
                                       .title = v->ids[n],
                                       /* UUID stays in v->ids/details for tooltips, not as pin text. */
                                       .subtitle = slot == SB_RIG ? (rig->backend_enabled ? rig->backend_connection : "DISABLED")
                                                   : slot == SB_NET_RX ? "server → listeners"
                                                   : slot == SB_NET_TX ? "authorized talker → rig"
                                                                       : spec->name,
                                       /* Dense control pins reserve rows 55-100 for their labels.
                                        * Full backend/device metadata remains in the tooltip. */
                                       .detail = NULL,
                                       .io = spec->io,
                                       .shape = RR_GTK_GRAPH_SHAPE_RECT,
                                       .fwdsp = slot == SB_NET_RX || slot == SB_NET_TX,
                                       .network_transport = slot == SB_NET_RX || slot == SB_NET_TX,
                                       .network_frames_sent_known = slot == SB_NET_RX && rig->network_frames_valid,
                                       .network_frames_sent = slot == SB_NET_RX ? rig->network_rx_deliveries : 0,
                                       .network_frames_received_known = slot == SB_NET_TX && rig->network_frames_valid,
                                       .network_frames_received = slot == SB_NET_TX ? rig->network_tx_received : 0,
                                       /* Rig, generator and transport worker states need
                                        * their own authoritative readback. Never infer they
                                        * are running from physical sound-card readiness. */
                                       /* A disabled rig retains its graph identity and
                                        * connections, but every owned block is inactive.
                                        * Re-enabling restores the saved topology. */
                                       .stale = !rig->backend_enabled,
                                       .ports = pins};
         if (slot == SB_RIG) {
            /* This is the CAT/control backend, not a second audio path.
             * PTT/COS/FREQ/MODE are typed control pins; PCM belongs to
             * the separate src.audio and sink.audio device blocks. */
            const unsigned count = rr_audio_route_rig_control_port_count();
            unsigned input = 0, output = 0;
            for (guint p = 0; p < count; p++) {
               rr_audio_route_port_descriptor_t desc;
               if (!rr_audio_route_rig_port_at_rate(rig->id, p, rig->has_rx, rig->has_tx, rig->hq_rate, &desc)) {
                  continue;
               }
               const guint ordinal = desc.output ? output++ : input++;
               /* The backend is a rectangle, not a rounded capsule:
                * draw and hit-test sockets at its actual walls.
                * Keep the title/subtitle above the pin-label rows. */
               pins[node->port_count++] = (rr_gtk_graph_port_t){.name = desc.pin_id,
                                                                .signal = desc.signal == RR_AUDIO_ROUTE_PORT_BOOLEAN ? RR_GTK_GRAPH_SIGNAL_BOOLEAN
                                                                          : desc.signal == RR_AUDIO_ROUTE_PORT_PCM   ? RR_GTK_GRAPH_SIGNAL_AUDIO
                                                                                                                     : RR_GTK_GRAPH_SIGNAL_NUMBER,
                                                                .output = desc.output,
                                                                .x = desc.output ? RR_GTK_GRAPH_NODE_W : 0.,
                                                                /* Three pins per side must all fit inside the
                                                                 * 112px backend block and share aligned rows. */
                                                                .y = 68. + ordinal * 22.,
                                                                .disabled = p == RR_AUDIO_ROUTE_RIG_KEY_PORT && !rig->has_tx};
            }
         } else if (slot == SB_RX_HQ) {
            /* Preserve existing PCM OUT at pin 1 for modem HQ cables.
             * Independent capture sources can target distinct L/R lanes
             * on pins 0 and 2 without shifting the old graph indexes. */
            pins[0] = (rr_gtk_graph_port_t){.name = "L IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = 80.};
            pins[1] = (rr_gtk_graph_port_t){.name = "PCM OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
            pins[2] = (rr_gtk_graph_port_t){.name = "R IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = 116.};
            node->port_count = 3;
         } else if (slot == SB_TX_HQ) {
            pins[0] = (rr_gtk_graph_port_t){.name = "HQ PCM IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = 98.};
            pins[1] = (rr_gtk_graph_port_t){.name = "L OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 80.};
            pins[2] = (rr_gtk_graph_port_t){.name = "R OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 116.};
            node->port_count = 3;
         } else if (slot == SB_NET_RX || slot == SB_NET_TX) {
            char endpoint[128];
            const gboolean output = slot == SB_NET_TX;
            const unsigned actual_rate = output ? rig->transport_tx_rate : rig->transport_rx_rate;
            const unsigned actual_channels = output ? rig->transport_tx_channels : rig->transport_rx_channels;
            const unsigned rate = (actual_rate == 16000 || actual_rate == 48000) ?
                                  actual_rate : 16000;
            const unsigned channels = (actual_channels == 1 || actual_channels == 2) ?
                                      actual_channels : 1;
            rr_audio_route_port_descriptor_t port;
            if (rr_audio_route_transport_id(rig->id, endpoint, sizeof(endpoint)) &&
                rr_audio_route_transport_port_format_at(endpoint, output, rate, channels, 0, &port)) {
               pins[0] = (rr_gtk_graph_port_t){.name = port.pin_id,
                                               .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
                                               .output = output,
                                               .x = output ? RR_GTK_GRAPH_NODE_W : 0.,
                                               .y = channels == 2 ? 80. : 98.};
               node->port_count = 1;
               if (output && channels == 2 &&
                   rr_audio_route_transport_port_format_at(endpoint, true, rate, channels, 1, &port)) {
                  pins[node->port_count++] = (rr_gtk_graph_port_t){
                     .name = port.pin_id, .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
                     .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 116.};
               }
            }
         } else if (slot == SB_SERIAL) {
            /* Same PCM descriptor as any other audio processor. */
            for (unsigned direction = 0; direction < 2; direction++) {
               rr_audio_route_port_descriptor_t port;
               if (!rr_audio_route_pcm_endpoint_port(v->ids[n], 16000, direction != 0, &port)) {
                  continue;
               }
               pins[node->port_count++] = (rr_gtk_graph_port_t){
                  .name = port.pin_id, .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = port.output, .x = port.output ? RR_GTK_GRAPH_NODE_W : 0., .y = 98.};
            }
         } else {
            if (spec->io != RR_GTK_GRAPH_IO_SOURCE) {
               pins[node->port_count++] = (rr_gtk_graph_port_t){.name = "PCM IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = 98.};
            }
            if (spec->io != RR_GTK_GRAPH_IO_SINK) {
               pins[node->port_count++] =
                  (rr_gtk_graph_port_t){.name = "PCM OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
            }
         }
         if (slot == SB_RIG && node->port_count >= 3)
            rr_gtk_graph_ports_space_evenly(pins,node->port_count,82.,44.);
         /* These monitoring buses still have independent monitor exports.
          * TX HQ is different: its existing L/R outputs can be fanned out
          * to an external detector, without adding a detector-specific pin. */
         if (slot == SB_NET_RX || slot == SB_SERIAL) {
            pins[node->port_count++] = (rr_gtk_graph_port_t){
               .name = "MONITOR",
               .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE,
               .x = RR_GTK_GRAPH_NODE_W, .y = slot == SB_NET_RX ? 98. : 144.};
         }
         /* Keep MONITOR at index 1 for existing tone-detector links.
          * Add R as a separate mono input, not an interleaved connector. */
         if (slot == SB_NET_RX && rig->transport_rx_channels == 2 &&
             (rig->transport_rx_rate == 16000 || rig->transport_rx_rate == 48000)) {
            char endpoint[128];
            rr_audio_route_port_descriptor_t port;
            if (rr_audio_route_transport_id(rig->id, endpoint, sizeof(endpoint)) &&
                rr_audio_route_transport_port_format_at(
                   endpoint, false, rig->transport_rx_rate, 2, 1, &port)) {
               pins[node->port_count++] = (rr_gtk_graph_port_t){
                  .name = port.pin_id, .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
                  .output = FALSE, .x = 0., .y = 116.};
            }
         }
      }
      for (guint link = 0; link < G_N_ELEMENTS(topology); link++) {
         guint src = topology[link][0], dst = topology[link][1];
         /* Preserve the stereo TX->playback topology even when legacy
          * audio.sink=none hides the retired rig-owned device block.
          * Inactive routes must survive until an independent sound sink
          * is configured; dropping the edges loses saved L/R wiring. */
         if (src == SB_RX_HQ && dst == SB_TX_HQ && (!rig->has_rx || !rig->has_tx)) continue;
         /* The live HQ codec uses native capture/playback mixers.
          * Hide obsolete narrowband network links while 48k is selected,
          * but leave saved SSB/serial routes intact for later switches. */
         const gboolean rx_native = rig->transport_rx_rate == 48000;
         const gboolean tx_native = rig->transport_tx_rate == 48000;
         if (rx_native &&
             ((src == SB_RX_16 && dst == SB_GAIN_CODEC) ||
              (src == SB_SERIAL && dst == SB_GAIN_CODEC) ||
              (src == SB_GAIN_CODEC && dst == SB_NET_RX))) continue;
         if (tx_native &&
             (src == SB_NET_TX && (dst == SB_TX_16 || dst == SB_GAIN_SERIAL))) continue;
         if (audio_link_on(&state, src, dst))
            server_audio_edge(v, i, src, dst);
      }
      if (rig->transport_rx_rate == 48000 &&
          audio_link_on(&state, SB_RX_HQ, SB_NET_RX))
         server_audio_edge(v, i, SB_RX_HQ, SB_NET_RX);
      if (rig->transport_tx_rate == 48000 &&
          audio_link_on(&state, SB_NET_TX, SB_TX_HQ))
         server_audio_edge(v, i, SB_NET_TX, SB_TX_HQ);
   }
   /* Executable VFO feedback-free control routes connect distinct rig
    * backend blocks. Source pins are observations; PTT remains separate. */
   for (guint destination = 0; destination < rigs; destination++) {
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, destination);
      const rr_audio_route_rig_t *saved = NULL;
      for (guint j = 0; audio_document && j < audio_document->rig_count; j++) {
         if (!strcmp(audio_document->rigs[j].uuid, rig->id)) {
            saved = &audio_document->rigs[j];
            break;
         }
      }
      if (!saved) {
         continue;
      }
      const char *const sources[2] = {saved->frequency_source_rig, saved->mode_source_rig};
      for (guint kind = 0; kind < 2; kind++) {
         if (!sources[kind][0]) {
            continue;
         }
         for (guint source = 0; source < rigs; source++) {
            const rr_server_audio_rig_view_t *upstream = g_ptr_array_index(audio_rigs, source);
            if (strcmp(upstream->id, sources[kind])) {
               continue;
            }
            v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = source * SB_COUNT + SB_RIG,
                                                              .to = destination * SB_COUNT + SB_RIG,
                                                              .kind = RR_GTK_GRAPH_CONTROL,
                                                              .exact_ports = TRUE,
                                                              .from_port = (guint16)(4 + kind),
                                                              .to_port = (guint16)(2 + kind)};
            break;
         }
      }
   }
   /* Active workers are first-class PCM sources and consumers. These are
    * inventory-backed nodes (not fabricated per-worker save settings):
    * their live connections inherit the selected rig's routing policy. */
   for (guint i = 0; i < modems; i++) {
      const rr_server_audio_modem_view_t *modem = g_ptr_array_index(audio_modems, i);
      const guint n = rigs * SB_COUNT + i;
      rr_gtk_graph_node_t *node = &v->nodes[n];
      rr_gtk_graph_port_t *pins = &v->ports[n * 256u];
      guint rig_index = 0;
      double x = 0., y = 0.;
      const gboolean known = audio_modem_position(i, &x, &y, &rig_index);
      const rr_server_audio_rig_view_t *owner =
         known && !modem->is_sdr && audio_rigs && rig_index < audio_rigs->len ? g_ptr_array_index(audio_rigs, rig_index) : NULL;
      /* The SDR's source identity belongs to the receiver, not the rig
       * whose legacy audio host currently carries its PCM. */
      const gboolean script_source = g_str_has_prefix(modem->name, "rrs.");
      v->ids[n] = modem->is_sdr || script_source ? g_strdup(modem->name) : g_strdup_printf("%s.modem.%s", owner ? owner->alias : "unknown", modem->name);
      v->details[n] = g_strdup_printf("%s · %s · %s · worker %s", modem->online ? "Online" : "Offline",
                                      script_source          ? (modem->script_pcm_rate == 44100   ? "44.1 kHz PCM"
                                                                : modem->script_pcm_rate == 48000 ? "48 kHz PCM"
                                                                                                  : "16 kHz PCM")
                                      : modem->modem_hq_rate ? (modem->modem_hq_rate == 44100 ? "APRS9600 44.1 kHz HQ" : "APRS9600 48 kHz HQ")
                                                             : "16 kHz PCM",
                                      modem->pcm_output ? "output available" : "no output", modem->id);
      if (script_source) {
         pins[0] = (rr_gtk_graph_port_t){.name = "PCM_OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
      } else if (modem->is_sdr) {
         pins[0] = (rr_gtk_graph_port_t){.name = "PCM_OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
         pins[1] = (rr_gtk_graph_port_t){.name = "FREQ_IN", .signal = RR_GTK_GRAPH_SIGNAL_NUMBER, .output = FALSE, .x = 0., .y = 106.};
         pins[2] = (rr_gtk_graph_port_t){.name = "MODE_IN", .signal = RR_GTK_GRAPH_SIGNAL_NUMBER, .output = FALSE, .x = 0., .y = 128.};
      } else {
         pins[0] = (rr_gtk_graph_port_t){.name = "PCM_IN",
                                         .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
                                         .output = FALSE,
                                         .disabled = modem->modem_aprs && modem->modem_hq_rate != 0,
                                         .x = 0.,
                                         .y = 98.};
         pins[1] = (rr_gtk_graph_port_t){
            .name = "PCM_OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .disabled = modem->modem_aprs, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
         if (modem->modem_aprs) {
            /* Always show the HQ pins. RX requires a working matching
             * sample-rate capture; TX remains reserved until KISS/PTT. */
            const gboolean ready = modem->online && modem->modem_hq_rate && owner && owner->has_rx && owner->hq_rate == modem->modem_hq_rate;
            pins[2] =
               (rr_gtk_graph_port_t){.name = "PCM_9600_IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .disabled = !ready, .x = 0., .y = 128.};
            pins[3] = (rr_gtk_graph_port_t){
               .name = "PCM_9600_OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .disabled = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 128.};
         }
      }
      *node = (rr_gtk_graph_node_t){.x = x,
                                    .y = y,
                                    .title = v->ids[n],
                                    .selected = audio_selected_nodes[n],
                                    .subtitle = script_source   ? "RustyScript PCM output"
                                                : modem->is_sdr ? "Remote RTL-SDR RX"
                                                                : "Modem worker",
                                    .detail = NULL,
                                    .shape = RR_GTK_GRAPH_SHAPE_RECT,
                                    .io = script_source || modem->is_sdr ? RR_GTK_GRAPH_IO_SOURCE : RR_GTK_GRAPH_IO_BOTH,
                                    .fwdsp = !modem->is_sdr && !script_source,
                                    .hidden = !known,
                                    .stale = !modem->online,
                                    .runtime_led = modem->online ? 1 : 4,
                                    .ports = pins,
                                    .port_count = script_source       ? 1u
                                                  : modem->is_sdr     ? 3u
                                                  : modem->modem_aprs ? 4u
                                                                      : 2u};
      if (!known || (!modem->online && !modem->is_sdr)) {
         continue;
      }
      /* The per-slice network path has no connection to a rig's RX or TX
       * engine. The three continuation nodes are constructed below. */
      if (modem->is_sdr) {
         const rr_audio_route_sdr_t *slice = audio_document ? rr_audio_route_document_sdr(audio_document, modem->name, FALSE) : NULL;
         if (slice) {
            const char *const sources[2] = {slice->frequency_source_rig, slice->mode_source_rig};
            for (guint pin = 0; pin < 2; pin++) {
               if (!sources[pin][0]) {
                  continue;
               }
               for (guint r = 0; r < rigs; r++) {
                  const rr_server_audio_rig_view_t *source = g_ptr_array_index(audio_rigs, r);
                  if (!strcmp(source->id, sources[pin])) {
                     v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = r * SB_COUNT + SB_RIG,
                                                                       .to = n,
                                                                       .kind = RR_GTK_GRAPH_CONTROL,
                                                                       .exact_ports = TRUE,
                                                                       .from_port = (guint16)(4 + pin),
                                                                       .to_port = (guint16)(1 + pin)};
                     break;
                  }
               }
            }
         }
         continue;
      }
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
      const rr_audio_route_state_t state = audio_rig_state(rig->id);
      bool modem_network = false, modem_playback = false;
      rr_audio_route_document_modem_state(audio_document, rig->id, modem->name, &modem_network, &modem_playback);
      if (script_source) {
         modem_network = modem_playback = false;
         for (unsigned j = 0; j < audio_document->modem_count; j++) {
            const rr_audio_route_modem_t *m = &audio_document->modems[j];
            if (!strcmp(m->name, modem->name) && !strcmp(m->rig_uuid, rig->id) && !m->inherit_routing) {
               modem_network = m->network;
               modem_playback = m->playback;
               break;
            }
         }
      }
      if (!script_source && !modem->is_sdr && state.modem_input_enabled &&
          (!modem->modem_hq_rate || (!pins[2].disabled && rr_audio_route_document_modem_hq_input(audio_document, rig->id, modem->name)))) {
         v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = rig_index * SB_COUNT + (modem->modem_hq_rate ? SB_RX_HQ : SB_GAIN_SERIAL),
                                                           .to = n,
                                                           .kind = RR_GTK_GRAPH_NORMAL,
                                                           .exact_ports = modem->modem_hq_rate != 0,
                                                           .from_port = modem->modem_hq_rate ? 1u : 0u,
                                                           .to_port = modem->modem_hq_rate ? 2u : 0u};
      }
      if (modem->pcm_output && modem_network) {
         v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = n, .to = rig_index * SB_COUNT + SB_GAIN_CODEC, .kind = RR_GTK_GRAPH_NORMAL};
      }
      if (modem->pcm_output && modem_playback) {
         v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = n, .to = rig_index * SB_COUNT + SB_TX_16, .kind = RR_GTK_GRAPH_NORMAL};
      }
   }
   /* The physical card itself has one owner and one block. Native
    * playback and capture endpoints remain independent execution streams,
    * but their speaker inputs/microphone outputs share this graph node. */
   static const char *const speaker_names[8] = {"FL IN", "FR IN", "FC IN", "LFE IN", "RL IN", "RR IN", "SL IN", "SR IN"};
   const guint base = rigs * SB_COUNT + modems;
   /* One complete RX-only chain per slice. These nodes describe the live
    * independent mixer and UUID-bound fwdsp encoder, not a shared rig host. */
   guint sdr_row = 0;
   for (guint i = 0; i < modems; i++) {
      const rr_server_audio_modem_view_t *receiver = g_ptr_array_index(audio_modems, i);
      if (!receiver->is_sdr) {
         continue;
      }
      const guint from = rigs * SB_COUNT + i;
      const guint first = base + sdr_row * 3u;
      static const char *const suffixes[] = {"mix.rx.lq", "codec.rx.lq", "transport.rx"};
      static const char *const labels[] = {"16 kHz RX mixer", "fwdsp RX encoder", "Subscriber RX transport"};
      for (guint j = 0; j < 3; j++) {
         const guint n = first + j;
         rr_gtk_graph_port_t *pins = &v->ports[n * 256u];
         v->ids[n] = g_strdup_printf("%s.%s", receiver->name, suffixes[j]);
         v->details[n] = g_strdup_printf("%s · independent SDR slice %s · RX only", labels[j], receiver->name);
         pins[0] = (rr_gtk_graph_port_t){.name = "PCM_IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = 98.};
         if (j < 2) {
            pins[1] = (rr_gtk_graph_port_t){.name = "PCM_OUT", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.};
         }
         double x = 0., y = 0.;
         audio_sdr_position(i, j + 1, &x, &y);
         v->nodes[n] = (rr_gtk_graph_node_t){.x = x,
                                             .y = y,
                                             .title = v->ids[n],
                                             .selected = audio_selected_nodes[n],
                                             .subtitle = labels[j],
                                             .detail = NULL,
                                             .shape = RR_GTK_GRAPH_SHAPE_RECT,
                                             .io = j == 2 ? RR_GTK_GRAPH_IO_SINK : RR_GTK_GRAPH_IO_BOTH,
                                             .fwdsp = j >= 1,
                                             .network_transport = j == 2,
                                             .network_frames_sent_known = j == 2 && receiver->network_frames_valid,
                                             .network_frames_sent = j == 2 ? receiver->network_rx_deliveries : 0,
                                             .stale = !receiver->online,
                                             .runtime_led = receiver->online ? 1 : 4,
                                             .ports = pins,
                                             .port_count = j == 2 ? 1u : 2u};
         if (rr_audio_route_document_sdr_edge(audio_document, receiver->name, j)) {
            v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){.from = j ? first + j - 1 : from, .to = n, .kind = RR_GTK_GRAPH_NORMAL};
         }
      }
      sdr_row++;
   }
   /* Every card appears exactly once. Selected speaker pins face left,
    * microphone output pins face right; either direction may be absent.
    * The underlying sink/capture indices preserve existing saved cables. */
   for (guint i = 0; i < captures; i++) {
      const rr_audio_route_capture_node_t *card = &audio_document->captures[i];
      const rr_audio_route_sink_node_t *speaker = card->sink_ref ? &audio_document->sinks[card->sink_ref - 1] : NULL;
      const unsigned ins = speaker ? speaker->channels : 0;
      const guint n = base + sdrs * 3u + i;
      rr_gtk_graph_port_t *pins = &v->ports[n * 256u];
      const gboolean is_virtual = card->virtual_slot > 0;
      rr_testgen_kind_t generator_kind = RR_TESTGEN_SINE;
      const gboolean is_generator = rr_testgen_source_parse(card->name, &generator_kind);
      const gboolean catalog_missing = is_generator ? FALSE : is_virtual ? (audio_devices_ready && !audio_server_pulse_loaded) :
         ((card->channels && !audio_card_endpoint_in_inventory(card->name, TRUE)) ||
          (speaker && !audio_card_endpoint_in_inventory(speaker->name, FALSE)));
      /* Inventory presence only means a device was discovered. The actual
       * native PCM worker reports ready/opening independently for every rig
       * wired to this card. Never imply a sound card is live just because
       * ALSA/Pulse enumerated it. */
      gboolean rx_wired = FALSE, tx_wired = FALSE;
      gboolean rx_ready = TRUE, tx_ready = TRUE, rx_failed = FALSE, tx_failed = FALSE;
      for (guint e = 0; !is_virtual && audio_document && e < audio_document->capture_edge_count; e++) {
         const rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[e];
         if (edge->capture_index != i) continue;
         rx_wired = TRUE;
         for (guint k = 0; k < rigs; k++) {
            const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, k);
            if (!g_ascii_strcasecmp(rig->id, edge->rig_uuid)) {
               rx_ready &= !g_strcmp0(rig->capture_runtime, "ready");
               rx_failed |= !g_strcmp0(rig->capture_runtime, "failed");
               break;
            }
         }
      }
      for (guint e = 0; !is_virtual && speaker && audio_document && e < audio_document->sink_edge_count; e++) {
         const rr_audio_route_sink_edge_t *edge = &audio_document->sink_edges[e];
         if (edge->sink_index != card->sink_ref - 1u) continue;
         tx_wired = TRUE;
         for (guint k = 0; k < rigs; k++) {
            const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, k);
            if (!g_ascii_strcasecmp(rig->id, edge->rig_uuid)) {
               tx_ready &= !g_strcmp0(rig->playback_runtime, "ready");
               tx_failed |= !g_strcmp0(rig->playback_runtime, "failed");
               break;
            }
         }
      }
      const gboolean offline = catalog_missing ||
         (!is_virtual && ((rx_wired && !rx_ready) || (tx_wired && !tx_ready) ||
                         (!rx_wired && !tx_wired)));
      const char *rx_state = !card->channels ? "Off" : !rx_wired ? "Unwired" : rx_ready ? "Live" : rx_failed ? "Failed (retrying)" : "Opening";
      const char *tx_state = !speaker ? "Off" : !tx_wired ? "Unwired" : tx_ready ? "Live" : tx_failed ? "Failed (retrying)" : "Opening";
      v->ids[n] = is_virtual ? g_strdup_printf("virtual:rrserver-dsp%u", card->virtual_slot - 1u) :
         g_strdup_printf("soundcard:%s", card->name[0] ? card->name : speaker ? speaker->name : "unavailable");
      v->titles[n] = is_generator ? g_strdup(rr_testgen_kind_label(generator_kind)) :
         is_virtual ? g_strdup_printf("rrserver-dsp%u", card->virtual_slot - 1u) :
         g_strdup_printf("Sound Card %u", i);
      v->details[n] = is_generator ?
         g_strdup_printf("%s · %u Hz · %u channel(s); output only through explicit RX graph cables; no PTT",
                         rr_testgen_kind_label(generator_kind), card->sample_rate_hz, card->channels) :
         is_virtual ?
         g_strdup_printf("%sExternal apps play to rrserver-dsp%u-tx; record from rrserver-dsp%u-rx · 48 kHz stereo",
                         offline ? "Offline (Pulse provider unavailable) · " : "",
                         card->virtual_slot - 1u, card->virtual_slot - 1u) :
         g_strdup_printf("%sCapture %s: %s (%u ch) · Playback %s: %s (%u ch) · RustyAxe",
                         catalog_missing ? "Device missing from inventory · " : "",
                         rx_state, card->name[0] ? card->name : "off", card->channels,
                         tx_state, speaker ? speaker->name : "off", ins);
      for (guint ch = 0; ch < ins; ch++) {
         const unsigned speaker_label = speaker->channels == 4 && ch >= 2 ? ch + 2 : ch;
         pins[ch] =
            (rr_gtk_graph_port_t){.name = speaker_names[speaker_label], .signal = RR_GTK_GRAPH_SIGNAL_AUDIO, .output = FALSE, .x = 0., .y = audio_card_pin_y(ins, ch)};
      }
      for (guint ch = 0; ch < card->channels; ch++) {
         pins[ins + ch] = (rr_gtk_graph_port_t){.name = card->channels == 1 ? "MONO OUT"
                                                        : ch                ? "R OUT"
                                                                            : "L OUT",
                                                .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
                                                .output = TRUE,
                                                .x = RR_GTK_GRAPH_NODE_W,
                                                .y = audio_card_pin_y(card->channels, ch)};
      }
      v->nodes[n] = (rr_gtk_graph_node_t){.x = card->x,
                                          .y = card->y,
                                          .title = v->titles[n],
                                          .selected = audio_selected_nodes[n],
                                          .subtitle = is_generator ? (rx_wired ? "Generator · PATCHED" : "Generator · UNWIRED") :
                                                     is_virtual ? (offline ? "Virtual Card · OFFLINE" : "Virtual Sound Card")
                                                    : catalog_missing ? "Sound Card · MISSING"
                                                    : !rx_wired && !tx_wired ? "Sound Card · UNWIRED"
                                                    : rx_failed || tx_failed ? "Sound Card · FAILED"
                                                    : offline ? "Sound Card · OPENING"
                                                              : "Sound Card · LIVE",
                                          /* Full driver URI and channel configuration belongs to tooltip;
                                           * drawing it under active pins makes the block illegible. */
                                          .detail = NULL,
                                          .shape = RR_GTK_GRAPH_SHAPE_RECT,
                                          .io = ins && card->channels ? RR_GTK_GRAPH_IO_BOTH
                                                : ins                 ? RR_GTK_GRAPH_IO_SINK
                                                                      : RR_GTK_GRAPH_IO_SOURCE,
                                          .fwdsp = FALSE,
                                          .stale = is_generator ? !rx_wired : offline,
                                          .failed = !is_generator && (catalog_missing || (!is_virtual && (rx_failed || tx_failed))),
                                          .runtime_led = is_generator ? (rx_wired ? 1 : 4) :
                                                         catalog_missing || (!is_virtual && (rx_failed || tx_failed)) ? 3 :
                                                         !rx_wired && !tx_wired ? 4 :
                                                         offline ? 2 : 1,
                                          .ports = pins,
                                          .port_count = ins + card->channels};
   }
   for (guint i = 0; audio_document && i < audio_document->capture_edge_count; i++) {
      const rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[i];
      for (guint j = 0; j < rigs; j++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, j);
         if (g_ascii_strcasecmp(rig->id, edge->rig_uuid)) {
            continue;
         }
         const guint source = base + sdrs * 3u + edge->capture_index;
         const guint destination = j * SB_COUNT + SB_RX_HQ;
         const guint source_pin = audio_card_speaker_channels(edge->capture_index) +
            edge->source_channel;
         const guint destination_pin = edge->target_channel ? 2u : 0u;
         if (!audio_trunk_bridges_port(audio_document, v->ids[source], source_pin,
                                       v->ids[destination], destination_pin))
            v->edges[v->edge_count++] =
               (rr_gtk_graph_edge_t){.from = source, .to = destination,
                                     .kind = RR_GTK_GRAPH_NORMAL, .exact_ports = TRUE,
                                     .from_port = (guint16)source_pin,
                                     .to_port = (guint16)destination_pin};
         break;
      }
   }
   for (guint i = 0; audio_document && i < audio_document->sink_edge_count; i++) {
      const rr_audio_route_sink_edge_t *edge = &audio_document->sink_edges[i];
      for (guint rig_index = 0; rig_index < rigs; rig_index++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
         if (!g_ascii_strcasecmp(rig->id, edge->rig_uuid)) {
            const guint card_index = audio_card_index_for_sink(edge->sink_index);
            if (card_index == G_MAXUINT) {
               break;
            }
            const guint source = rig_index * SB_COUNT + SB_TX_HQ;
            const guint destination = base + sdrs * 3u + card_index;
            const guint source_pin = edge->source_channel + 1u;
            if (!audio_trunk_bridges_port(audio_document, v->ids[source], source_pin,
                                          v->ids[destination], edge->sink_channel))
               v->edges[v->edge_count++] =
                  (rr_gtk_graph_edge_t){.from = source, .to = destination,
                                        .kind = RR_GTK_GRAPH_NORMAL, .exact_ports = TRUE,
                                        .from_port = (guint16)source_pin,
                                        .to_port = (guint16)edge->sink_channel};
            break;
         }
      }
   }
   /* Paired trunk endpoints use the same shared RustyUI snapshot/render. */
   for (guint i = 0; i < trunks; i++) {
      const rr_audio_route_trunk_t *t = &audio_document->trunks[i];
      for (guint end = 0; end < 2; end++) {
         guint n = existing + i * 2u + end;
         rrui_trunk_block_t shape = {0};
         g_strlcpy(shape.id, t->id, sizeof(shape.id));
         g_strlcpy(shape.label, t->label, sizeof(shape.label));
         shape.is_a = end == 0;
         shape.page_id = t->page[end];
         shape.peer_page_id = t->page[1 - end];
         shape.x = t->x[end];
         shape.y = t->y[end];
         shape.compound=t->compound_page!=0u;
         shape.outside=shape.compound && end==0u;
         shape.compound_page_id=t->compound_page;
         shape.compound_shape=t->compound_shape;
         if (shape.compound) {
            for (guint pi=0;pi<audio_document->page_count;pi++)
               if (audio_document->pages[pi].id==t->compound_page) {
                  g_strlcpy(shape.compound_title,
                     audio_document->pages[pi].title,sizeof(shape.compound_title));
                  break;
               }
            if (shape.outside) {
               shape.face_control_count=MIN(t->face_control_count,
                                         RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS);
               for (guint ci=0;ci<shape.face_control_count;ci++) {
                  const rr_audio_route_face_control_t *saved=&t->face_controls[ci];
                  rrs_patch_compound_face_control_t *face=&shape.face_controls[ci];
                  g_strlcpy(face->id,saved->id,sizeof(face->id));
                  g_strlcpy(face->label,saved->label,sizeof(face->label));
                  face->kind=(rrs_patch_compound_control_kind_t)saved->kind;
                  face->x=saved->x;face->y=saved->y;
               }
            }
         }
         /* A exposes only wired ports; the expandable SPARE stays on B. */
         const guint circuit_count=MIN(t->circuits,RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS);
         /* SELECT is a genuine NUMBER input on BOTH A and B. Keep the
          * capacity at 32 sockets: with 31 active circuits the final
          * spare is replaced by SELECT, not a nonexistent 33rd port. */
         const gboolean common_side=t->switch_mode &&
            end==t->switch_common_face;
         const guint spare_count=shape.outside || common_side ? 0u:
            (!t->switch_mode || circuit_count<RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS ? 1u:0u);
         shape.count=common_side ? 2u :
            circuit_count+spare_count+(t->switch_mode?1u:0u);
         shape.width = RRUI_TRUNK_BLOCK_WIDTH;
         shape.height = RRUI_TRUNK_HEADER_HEIGHT + shape.count * RRUI_TRUNK_ROW_HEIGHT + RRUI_TRUNK_FOOTER_HEIGHT;
         for (guint ci=0;ci<shape.face_control_count;ci++)
            shape.height=MAX(shape.height,shape.face_controls[ci].y+48.);
         for (guint k = 0; k < shape.count; k++) {
            rrui_trunk_pin_t *p = &shape.pins[k];
            g_snprintf(p->id, sizeof(p->id), "P%u", k + 1);
            p->y = RRUI_TRUNK_HEADER_HEIGHT + (k + .5) * RRUI_TRUNK_ROW_HEIGHT;
            if(common_side && k==0u) {
               g_strlcpy(p->id,"COMMON",sizeof(p->id));
               g_strlcpy(p->label,t->switch_mode==1u?"PCM OUT":"PCM IN",
                         sizeof(p->label));
               p->type=3u; /* RR_SIGNAL_PCM */
               p->spare=FALSE;
               p->direction=t->switch_mode==1u?
                  RRS_PATCH_OUTPUT:RRS_PATCH_INPUT;
               p->x=t->switch_mode==1u?shape.width:0.;
            } else if (k >= t->circuits || !t->channel[k].direction) {
               p->spare = TRUE;
               if(t->switch_mode) {
                  /* A new branch must be draggable in its actual
                   * direction, including output-selector sink wiring. */
                  p->type=3u; /* PCM */
                  p->direction=t->switch_mode==1u?
                     RRS_PATCH_INPUT:RRS_PATCH_OUTPUT;
                  p->x=t->switch_mode==1u?0.:shape.width;
               } else {
                  p->direction=RRS_PATCH_UNBOUND;
                  p->x=end?shape.width:0.;
               }
               strcpy(p->label, "SPARE");
            } else {
               const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
               p->type = ch->type;
               p->role = ch->role;
               gboolean incoming = end == (ch->direction == 1 ? 0u : 1u);
               p->direction = incoming ? RRS_PATCH_INPUT : RRS_PATCH_OUTPUT;
               p->x = incoming ? 0. : shape.width;
               /* Label each face with the exact pin hooked to that face.
                * The two ends may have distinct names (e.g. L OUT on the
                * source page and FL IN on the playback-device page).
                * The header already shows the paired page/direction. */
               const gboolean local_output = !incoming;
               const char *terminal = local_output ? ch->destination : ch->source;
               guint pin = local_output ? ch->destination_pin : ch->source_pin;
               if (!*terminal) {
                  terminal = local_output ? ch->source : ch->destination;
                  pin = local_output ? ch->source_pin : ch->destination_pin;
               }
               g_strlcpy(p->label, "UNCONNECTED", sizeof(p->label));
               for (guint m = 0; *terminal && m < existing; m++) {
                  if (!v->ids[m] || strcmp(v->ids[m], terminal) ||
                      pin >= v->nodes[m].port_count)
                     continue;
                  const char *name = v->nodes[m].ports[pin].name;
                  if (name && *name)
                     g_strlcpy(p->label, name, sizeof(p->label));
                  break;
               }
            }
         }
         if(t->switch_mode) {
            const guint select_pin=shape.count-1u;
            rrui_trunk_pin_t *p=&shape.pins[select_pin];
            g_strlcpy(p->id,"SELECT",sizeof(p->id));
            g_strlcpy(p->label,"SELECT",sizeof(p->label));
            p->type=2u; /* RR_SIGNAL_NUMBER / control voltage */
            p->role=0u;
            p->spare=FALSE;
            p->direction=RRS_PATCH_INPUT;
            p->x=0.;
            p->y=RRUI_TRUNK_HEADER_HEIGHT+
                 (select_pin+.5)*RRUI_TRUNK_ROW_HEIGHT;
         }
         v->ids[n] = g_strdup_printf("%s.%c", t->id, end ? 'B' : 'A');
         v->details[n] = t->switch_mode ?
            g_strdup_printf("%s: %s | SELECT %u/%u | peer Page %u",
               t->switch_mode==1?"Input Selector":"Output Selector",
               t->switch_selected?"active":"Off",
               t->switch_selected,t->circuits,t->page[1-end]) :
            g_strdup_printf(shape.compound ?
               "See pg %u" : "Paired trunk to Page %u",t->page[1-end]);
         rr_gtk_graph_trunk_node(&shape,&v->nodes[n],&v->ports[n*256u],32u);
         v->titles[n]=g_strdup(shape.compound ?
            (shape.compound_title[0]?shape.compound_title:"Compound") : shape.label);
         /* The renderer borrows names/controls. Own them for the entire view,
          * not only until this stack-local shape goes out of scope. */
         if (shape.compound) v->nodes[n].title=v->titles[n];
         v->nodes[n].detail=v->titles[n];
         v->nodes[n].subtitle=v->details[n];
         if (shape.outside && shape.face_control_count) {
            v->nodes[n].face_controls=g_memdup2(shape.face_controls,
              shape.face_control_count*sizeof(shape.face_controls[0]));
         }
         /* Port labels are borrowed by the renderer. The shape snapshot
          * is stack-local, so the view must own its own string storage. */
         for (guint k = 0; k < shape.count; k++) {
            guint offset = n * 256u + k;
            v->port_labels[offset] = g_strdup(shape.pins[k].label);
            v->ports[offset].name = v->port_labels[offset];
         }
         if(t->switch_mode) {
            const guint offset=n*256u+(guint)shape.count-1u;
            g_snprintf(v->ports[offset].value_text,
                       sizeof(v->ports[offset].value_text),
                       "%u",t->switch_selected);
            if(t->switch_cv_source[0]) {
               g_free(v->port_labels[offset]);
               v->port_labels[offset]=g_strdup(
                  t->switch_cv_face==end?"SELECT · CV":"SELECT · peer CV");
               v->ports[offset].name=v->port_labels[offset];
            }
         }
         /* A circuit is complete only after *both* terminal endpoints
          * exist and their exact graph pins still resolve. A decorative
          * trunk cable cannot make an unbound circuit executable. */
         guint incomplete = 0;
         for (guint k = 0; k < t->circuits; k++) {
            const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
            gboolean source_ok = FALSE, destination_ok = FALSE;
            for (guint m = 0; m < existing; m++) {
               if (!v->ids[m]) continue;
               if (ch->source[0] && !strcmp(v->ids[m], ch->source) &&
                   ch->source_pin < v->nodes[m].port_count)
                  source_ok = TRUE;
               if (ch->destination[0] && !strcmp(v->ids[m], ch->destination) &&
                   ch->destination_pin < v->nodes[m].port_count)
                  destination_ok = TRUE;
            }
            if (!source_ok || !destination_ok) incomplete++;
         }
         if (incomplete && !shape.compound) {
            /* ICs must retain "See pg N" on printed schematics.
             * Other trunk circuits still report their unconnected state. */
            /* Trunk circuits are independent. An unused or half-wired pin
             * cannot deactivate the other circuits or the trunk block.
             * Keep a diagnostic for those particular pins, not a failed
             * state on the entire paired trunk. */
            gchar *detail = g_strdup_printf(
               "%u unconnected trunk circuit%s (no audio on those pins); "
               "other connected circuits remain usable. %s",
               incomplete, incomplete == 1 ? "" : "s", v->details[n]);
            g_free(v->details[n]);
            v->details[n] = detail;
            v->nodes[n].subtitle = v->details[n];
         }
         v->nodes[n].selected = n < AUDIO_SELECTION_CAPACITY ? audio_selected_nodes[n] : FALSE;
         v->nodes[n].hidden = t->page[end] != audio_active_page;
      }
   }
   /* A/B has an internal logical connection at all times. Only draw the
    * thick presentation cable when both endpoints share the active page.
    * Ordinary cables terminate at their nearest trunk, never span pages. */
   for (guint i = 0; i < trunks; i++) {
      const rr_audio_route_trunk_t *t = &audio_document->trunks[i];
      if (t->page[0] == audio_active_page && t->page[1] == audio_active_page) {
         v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
            .from = existing + i * 2u, .to = existing + i * 2u + 1u,
            .trunk_pair = TRUE};
      }
      for (guint k = 0; k < t->circuits; k++) {
         const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
         guint in_end = ch->direction == 1 ? 0u : 1u;
         guint out_end = 1u - in_end;
         guint in_block = existing + i * 2u + in_end;
         guint out_block = existing + i * 2u + out_end;
         guint source = v->count, destination = v->count;
         for (guint n = 0; n < existing; n++) {
            if (v->ids[n] && ch->source[0] && !strcmp(v->ids[n], ch->source)) {
               source = n;
            }
            if (v->ids[n] && ch->destination[0] && !strcmp(v->ids[n], ch->destination)) {
               destination = n;
            }
         }
         const guint in_socket=t->switch_mode &&
            in_end==t->switch_common_face?0u:k;
         const guint out_socket=t->switch_mode &&
            out_end==t->switch_common_face?0u:k;
         if (source < existing && ch->source_pin < v->nodes[source].port_count) {
            v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
               .from=source,.to=in_block,.exact_ports=TRUE,
               .from_port=ch->source_pin,.to_port=(guint16)in_socket};
         }
         if (destination < existing && ch->destination_pin < v->nodes[destination].port_count) {
            v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
               .from=out_block,.to=destination,.exact_ports=TRUE,
               .from_port=(guint16)out_socket,.to_port=ch->destination_pin};
         }
      }
   }
   /* One graph node per kernel chip. Native server records remain
    * per-line leases and stable IDs; their saved Boolean wires are mapped
    * back to typed controller terminals without renumbering line offsets. */
   for (guint c=0;c<srvgpio_controller_count();c++) {
      const guint n=existing+trunks*2u+c;
      const srvgpio_block_t *first=srvgpio_controller_line(c,0);
      if(!first) continue;
      rr_gtk_graph_port_t *pins=&v->ports[n*256u];
      const guint available=srvgpio_controller_lines(c);
      guint count=0, rows=0;
      gboolean fault=FALSE, stale=FALSE;
      v->ids[n]=g_strdup_printf("gpio.controller.%s",first->chip);
      v->titles[n]=g_strdup_printf("GPIO Controller · %s",first->chip);
      v->details[n]=g_strdup_printf("%u configured GPIO line%s · edit pin labels and direction in Properties",
                                    available,available==1?"":"s");
      for(guint line=0;line<available;line++) {
         const srvgpio_block_t *b=srvgpio_controller_line(c,line);
         const char *label=b->pin_label[0]?b->pin_label:b->id;
         const gboolean high=b->observed && b->value>0 && !b->fault;
         const guint y=92u+rows*28u;
         stale|=!b->online;
         fault|=b->fault;
         if(b->output) {
            v->port_labels[n*256u+count]=g_strdup_printf("%s · GPIO %u · SET",label,b->offset);
            pins[count]=(rr_gtk_graph_port_t){
               .name=v->port_labels[n*256u+count],.signal=RR_GTK_GRAPH_SIGNAL_BOOLEAN,
               .output=FALSE,.socket_id=((b->offset+1u)<<3),.x=0.,.y=y};
            count++;
         }
         v->port_labels[n*256u+count]=g_strdup_printf("%s · GPIO %u · VALUE",label,b->offset);
         pins[count]=(rr_gtk_graph_port_t){
            .name=v->port_labels[n*256u+count],.signal=RR_GTK_GRAPH_SIGNAL_BOOLEAN,
            .output=TRUE,.socket_id=((b->offset+1u)<<3)|1u,.x=RR_GTK_GRAPH_NODE_W,.y=y,
            .show_boolean_state=TRUE,.boolean_valid=b->online && b->observed && !b->fault,
            .boolean_high=high};
         count++;
         rows++;
         if(!strcmp(b->klass,"relay")) {
            for(guint k=0;k<2;k++) {
               const gboolean value=k?!high:high;
               v->port_labels[n*256u+count]=g_strdup_printf("%s · GPIO %u · %s",label,b->offset,k?"NC":"NO");
               pins[count]=(rr_gtk_graph_port_t){
                  .name=v->port_labels[n*256u+count],.signal=RR_GTK_GRAPH_SIGNAL_BOOLEAN,
                  .output=TRUE,.socket_id=((b->offset+1u)<<3)|(k?4u:3u),
                  .x=RR_GTK_GRAPH_NODE_W,.y=92.+rows*28.,
                  .show_boolean_state=TRUE,
                  .boolean_valid=b->online && b->observed && !b->fault,
                  .boolean_high=value};
               count++;rows++;
            }
         }
      }
      v->nodes[n]=(rr_gtk_graph_node_t){
         .x=first->x,.y=first->y,.title=v->titles[n],.subtitle=v->details[n],
         .shape=RR_GTK_GRAPH_SHAPE_RECT,.io=RR_GTK_GRAPH_IO_BOTH,
         .ports=pins,.port_count=count,.compound_height=MAX(155.,112.+rows*28.),
         .stale=stale,.failed=fault};
   }
   for(guint k=0;srvgpio_model.links && k<srvgpio_model.links->len;k++) {
      const srvgpio_link_t *l=g_ptr_array_index(srvgpio_model.links,k);
      const srvgpio_block_t *source=NULL,*target=NULL;
      for(guint i=0;srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
         const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
         if(!strcmp(b->id,l->source)) source=b;
         if(!strcmp(b->id,l->target)) target=b;
      }
      if(!source || !target) continue;
      const guint src=srvgpio_controller_index(source->chip);
      const guint dst=srvgpio_controller_index(target->chip);
      if(src==G_MAXUINT || dst==G_MAXUINT) continue;
      const guint from_port=srvgpio_controller_port_for_line(src,source->id,l->pin);
      const guint to_port=srvgpio_controller_port_for_line(dst,target->id,0);
      if(from_port==G_MAXUINT || to_port==G_MAXUINT) continue;
      const guint from=existing+trunks*2u+src;
      const guint to=existing+trunks*2u+dst;
      v->edges[v->edge_count++]=(rr_gtk_graph_edge_t){
         .from=from,.to=to,.exact_ports=TRUE,
         .from_port=(guint16)from_port,.to_port=(guint16)to_port};
   }
   for (guint i = 0; audio_document && i < audio_document->tone_count; i++) {
      const rr_audio_route_tone_t *t = &audio_document->tones[i];
      guint n = audio_tone_base() + i;
      rr_gtk_graph_port_t *pins = &v->ports[n * 256u];
      v->ids[n] = g_strdup_printf("tone.%s", t->id);
      v->titles[n] = g_strdup_printf("Tone Detector · %s", t->id);
      v->details[n] = g_strdup_printf("%.0f Hz ± %.0f Hz · %.0f dBFS · purity %.2f",
         t->frequency_hz, t->tolerance_hz, t->threshold_dbfs, t->purity);
      pins[0] = (rr_gtk_graph_port_t){.name = "PCM IN", .signal = RR_GTK_GRAPH_SIGNAL_AUDIO,
         .output = FALSE, .x = 0., .y = 98.};
      const guint signal = audio_tone_status && audio_tone_status_us && t->source_rig[0] ?
         GPOINTER_TO_UINT(g_hash_table_lookup(audio_tone_status, t->id)) : 0;
      pins[1] = (rr_gtk_graph_port_t){.name = "DETECT", .signal = RR_GTK_GRAPH_SIGNAL_BOOLEAN,
         .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 98.,
         .show_boolean_state = TRUE, .boolean_valid = signal != 0, .boolean_high = signal == 2};
      v->nodes[n] = (rr_gtk_graph_node_t){
         .x = t->x, .y = t->y, .title = v->titles[n], .subtitle = v->details[n],
         .selected = n < AUDIO_SELECTION_CAPACITY && audio_selected_nodes[n],
         .shape = RR_GTK_GRAPH_SHAPE_RECT, .io = RR_GTK_GRAPH_IO_BOTH,
         .ports = pins, .port_count = 2,
         .hidden = rr_audio_route_page_of(audio_document, v->ids[n]) != audio_active_page};
      /* Logical KEY wiring is shown even before a physical driver is
       * implemented. Its value is the detector's live Boolean, not a
       * claim that a radio is transmitting. */
      for (guint j = 0; j < rigs; j++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, j);
         guint dst = j * SB_COUNT + SB_RIG;
         for (unsigned k = 0; k < audio_document->rig_count; k++) {
            const rr_audio_route_rig_t *saved = &audio_document->rigs[k];
            if (g_ascii_strcasecmp(saved->uuid, rig->id) || strcmp(saved->key_source, v->ids[n])) {
               continue;
            }
            rr_gtk_graph_port_t *key = &v->ports[dst * 256u + RR_AUDIO_ROUTE_RIG_KEY_PORT];
            key->show_boolean_state = TRUE;
            key->boolean_valid = signal != 0;
            key->boolean_high = signal == 2;
            v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
               .from = n, .to = dst, .kind = RR_GTK_GRAPH_CONTROL,
               .exact_ports = TRUE, .from_port = 1, .to_port = RR_AUDIO_ROUTE_RIG_KEY_PORT};
            break;
         }
      }
      for (guint j = 0; t->source_rig[0] && j < rigs; j++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, j);
         if (g_ascii_strcasecmp(rig->id, t->source_rig)) {
            continue;
         }
         for (guint k = 0; k < G_N_ELEMENTS(tone_ports); k++) {
            if (tone_ports[k].bus == t->source_bus) {
               guint src = j * SB_COUNT + tone_ports[k].slot;
               if (tone_ports[k].pin < v->nodes[src].port_count) {
                  v->edges[v->edge_count++] = (rr_gtk_graph_edge_t){
                     .from = src, .to = n, .kind = RR_GTK_GRAPH_NORMAL,
                     .exact_ports = TRUE, .from_port = tone_ports[k].pin, .to_port = 0};
               }
               break;
            }
         }
         break;
      }
   }
   /* Definition-backed IC blocks extend the existing patchbay snapshot.
    * A repeated definition is NEVER a shared instance: the addon ID is
    * instance-qualified in this server graph, with independent state.
    * The supervisor is not yet connected, so do not report these as live. */
   if(audio_document && audio_document->addon_count) {
      rr_compound_catalog_t *catalog=audio_document->compound_catalog[0] ?
         rr_compound_catalog_parse(audio_document->compound_catalog,NULL,0) : NULL;
      const guint start=existing+trunks*2u+
         srvgpio_controller_count()+audio_document->tone_count;
      for(guint i=0;i<audio_document->addon_count;i++) {
         const rr_audio_route_addon_t *addon=&audio_document->addons[i];
         const guint n=start+i;
         const char *definition=rr_audio_route_compound_instance_definition(addon);
         const rr_compound_graph_t *graph=definition && catalog ?
            rr_compound_catalog_graph(catalog,definition):NULL;
         const gboolean remote_in=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN);
         const gboolean remote_out=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN);
         const gboolean remote_pair=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN);
         const gboolean local_source=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN);
         const gboolean local_sink=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN);
         const gboolean rpc_client=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN);
         const gboolean rpc_service=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN);
         const gboolean rpc=rpc_client || rpc_service;
         const gboolean message=remote_pair || remote_in || remote_out || local_source || local_sink || rpc;
         const gboolean native_slew=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN);
         const gboolean native_cv_source=!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN);
         const gboolean native_cv=native_slew || native_cv_source;
         const gboolean output=remote_in || local_source;
         rr_message_trunk_t binding={0};
         if(remote_in || remote_out || remote_pair)
            (void)rr_audio_route_message_trunk_config(addon,&binding,NULL);
         v->ids[n]=g_strdup(addon->id);
         /* Resolve a display-only short hostname from the authenticated
          * mesh directory. The UUID remains authoritative in addon state.
          * A stale/unlisted peer never acquires an invented identity. */
         gchar *peer_short=NULL;
         if((remote_pair || remote_in || remote_out) &&
            g_uuid_string_is_valid(binding.remote_node) && routing_mesh_nodes) {
            for(guint m=0;m<routing_mesh_nodes->len;m++) {
               const routing_mesh_node_t *known=
                  g_ptr_array_index(routing_mesh_nodes,m);
               if(g_ascii_strcasecmp(known->owner,binding.remote_node))
                  continue;
               const char *label=known->label;
               if(!label || !*label || g_str_has_prefix(label,"Unnamed server"))
                  continue;
               const char *end=label;
               while(*end && *end!='.' && *end!=' ' && *end!='(')end++;
               if(end>label)peer_short=g_strndup(label,(gsize)(end-label));
               break;
            }
         }
         if(remote_pair || remote_in || remote_out) {
            const char *kind=remote_pair?"A/B":remote_in?"B":"A";
            v->titles[n]=g_strdup_printf("Remote Trunk %s to %s",kind,
               peer_short?peer_short:"unknown peer");
         } else
            v->titles[n]=g_strdup(native_slew?"Slew Limiter":
               native_cv_source?"CV Source":message?
               rpc_client?"RPC Client":rpc_service?"RPC Service":
               local_source?"Message Source":"Message Sink":
               definition && addon->label[0]?addon->label:
               definition?definition:addon->plugin_id);
         g_free(peer_short);
         /* Observe only committed graph intent. Do not represent a
          * remote peer as online without a dedicated live subscription. */
         const gboolean tx_wired=(remote_pair || remote_out) &&
            rr_audio_route_message_block_ready(audio_document,addon->id,FALSE);
         const gboolean rx_wired=(remote_pair || remote_in) &&
            rr_audio_route_message_block_ready(audio_document,addon->id,TRUE);
         const audio_remote_trunk_state_t *peer_state=
            (remote_pair || remote_in || remote_out)?
              audio_remote_trunk_observe(addon->id):NULL;
         const guint8 peer_led=peer_state?peer_state->led:0u;
         rr_remote_audio_config_t audio_config={0};
         const gboolean profile_valid=!remote_pair ||
            rr_remote_audio_config_from_trunk(addon,&audio_config);
         const gboolean lq_selected=remote_pair && profile_valid &&
            audio_config.lq.codec!=RR_REMOTE_AUDIO_OFF;
         const gboolean hq_selected=remote_pair && profile_valid &&
            audio_config.hq.codec!=RR_REMOTE_AUDIO_OFF;
         const gboolean media_selected=lq_selected || hq_selected;
         const gboolean single_lane=media_selected && !(lq_selected && hq_selected);
         const rr_remote_audio_profile_t *audio_profiles[2]={
            &audio_config.lq,&audio_config.hq
         };
         const char *peer_text=peer_led==1?"MESSAGE connected":
            peer_led==2?"connecting":
            peer_led==3?"disconnected":
            peer_led==4?"unwired":"unverified";
         const char *audio_text=!remote_pair?"":!profile_valid?
            " · INVALID AUDIO PROFILE":!media_selected?
            " · media off":!peer_state?
            " · audio unverified":peer_state->audio==4?
            " · CODEC MISMATCH":peer_state->audio==6?
            " · INVALID PEER AUDIO PROFILE":peer_state->audio==5?
            " · PCM route unwired (local or peer)":peer_state->audio==7?
            " · awaiting reciprocal LQ/HQ negotiation":peer_state->audio==8?
            " · PCM partially negotiated; inactive lanes blocked":peer_state->audio==3?
            " · codec and wiring agreed; media inactive":
            " · audio negotiation pending";
         /* Requested media caps are not proof of active PCM. The nominal
          * raw PCM bandwidth has fractional kbit/s at 44.1 kHz. */
         gchar *media_caps=NULL;
         if(remote_pair) {
            if(!profile_valid) {
               media_caps=g_strdup("Invalid stored LQ/HQ audio profiles");
            } else {
               GString *caps=g_string_new(NULL);
               const char *lane_names[]={"LQ","HQ"};
               for(guint lane=0;lane<2;lane++) {
                  const rr_remote_audio_profile_t *profile=audio_profiles[lane];
                  if(lane)g_string_append(caps,"\n");
                  if(profile->codec==RR_REMOTE_AUDIO_OFF) {
                     g_string_append_printf(caps,"%s: OFF",lane_names[lane]);
                     continue;
                  }
                  const char *codec=rr_remote_audio_codec_name(profile->codec);
                  const gboolean pcm=profile->codec==RR_REMOTE_AUDIO_PCM_LQ ||
                                     profile->codec==RR_REMOTE_AUDIO_PCM_HQ;
                  const double kbps=(double)profile->rate_hz *
                                    (double)profile->channels * 16./1000.;
                  g_string_append_printf(caps,
                     "%s requested: %s · %u Hz · %s · ",lane_names[lane],
                     codec,profile->rate_hz,
                     profile->channels==2?"stereo":"mono");
                  if(pcm)g_string_append_printf(caps,"raw %.1f kbit/s per direction",kbps);
                  else g_string_append(caps,"codec bitrate unobserved");
               }
               media_caps=g_string_free(caps,FALSE);
            }
         }
         v->details[n]=native_cv?
            (native_slew?
               g_strdup_printf("Rise/Fall %s ms · native CV",addon->state):
               g_strdup("Script-controlled 0–10 V source")):
            message?
            (remote_pair || remote_in || remote_out?
               g_strdup_printf("%s · %s · TX %s / RX %s · %s%s%s%s",
                  binding.remote_node,binding.endpoint,
                  tx_wired?"wired":"unwired",rx_wired?"wired":"unwired",
                  peer_text,audio_text,media_caps?"\n":"",media_caps?media_caps:""):
               rpc_client?
                  g_strdup_printf("RPC request/reply via wired MESSAGE trunk; enqueue is not delivery%s%s",
                     audio_rpc_diagnostics[0] &&
                     g_get_monotonic_time()-audio_rpc_diagnostics_us<15000000?"\n":"",
                     audio_rpc_diagnostics[0] &&
                     g_get_monotonic_time()-audio_rpc_diagnostics_us<15000000?
                     audio_rpc_diagnostics:""):
                  g_strdup(rpc_service?"RPC service (authorized requests only)":
                     local_source?"RustyScript MESSAGE producer":
                                          "Local MESSAGE event sink")):
            g_strdup_printf(
               "IC %s • %s • worker health not yet subscribed; external pins inactive",
               addon->id,definition?definition:"unresolved add-on");
         g_free(media_caps);
         rr_gtk_graph_port_t *pins=&v->ports[n*256u];
         guint inputs=0,outputs=0;
         const guint pcm_ports=single_lane?
            2u*audio_profiles[lq_selected?0u:1u]->channels:
            (lq_selected?2u:0u)+(hq_selected?
               2u*audio_config.hq.channels:0u);
         const guint port_count=native_slew?2u:native_cv_source?1u:
            remote_pair?2u+pcm_ports:
            rpc?2u:message?1u:graph?
            MIN((guint)rr_compound_graph_interface_count(graph),32u):0;
         if(rpc) {
            const char *request=rpc_client?"REQUEST OUT":"REQUEST IN";
            const char *reply=rpc_client?"REPLY IN":"REPLY OUT";
            const gboolean req_out=rpc_client,rep_out=rpc_service;
            v->port_labels[n*256u]=g_strdup(request);
            v->port_labels[n*256u+1u]=g_strdup(reply);
            pins[0]=(rr_gtk_graph_port_t){
               .name=v->port_labels[n*256u],
               .signal=RR_GTK_GRAPH_SIGNAL_MESSAGE,
               .output=req_out,.allow_inactive_patch=TRUE,
               .socket_id=RR_MSG_PORT_REQUEST,
               .x=req_out?RR_GTK_GRAPH_NODE_W:0.,.y=98.};
            pins[1]=(rr_gtk_graph_port_t){
               .name=v->port_labels[n*256u+1u],
               .signal=RR_GTK_GRAPH_SIGNAL_MESSAGE,
               .output=rep_out,.allow_inactive_patch=TRUE,
               .socket_id=RR_MSG_PORT_REPLY,
               .x=rep_out?RR_GTK_GRAPH_NODE_W:0.,.y=130.};
         } else if(message) {
            v->port_labels[n*256u]=g_strdup(remote_pair?"MESSAGE IN":
                                                output?"MESSAGE OUT":"MESSAGE IN");
            pins[0]=(rr_gtk_graph_port_t){
               .name=v->port_labels[n*256u],
               .signal=RR_GTK_GRAPH_SIGNAL_MESSAGE,
               .output=remote_pair?FALSE:output,
               .allow_inactive_patch=TRUE,.socket_id=RR_MSG_PORT_MESSAGE,
               .x=(output && !remote_pair)?RR_GTK_GRAPH_NODE_W:0.,.y=98.
            };
            if(remote_pair) {
               v->port_labels[n*256u+1u]=g_strdup("MESSAGE OUT");
               pins[1]=(rr_gtk_graph_port_t){
                  .name=v->port_labels[n*256u+1u],
                  .signal=RR_GTK_GRAPH_SIGNAL_MESSAGE,.output=TRUE,
                  .allow_inactive_patch=TRUE,.socket_id=RR_MSG_PORT_PAIR_OUT,
                  .x=RR_GTK_GRAPH_NODE_W,.y=98.
               };
            }
            /* LQ and HQ are independent graph lanes. Legacy single-lane
             * profiles retain their old socket IDs so saved wires survive;
             * dual-lane profiles use explicit lane-qualified identities. */
            guint port=2u,row=0u;
            if(single_lane) {
               const rr_remote_audio_profile_t *profile=
                  audio_profiles[lq_selected?0u:1u];
               for(guint ch=0;ch<profile->channels;ch++) {
                  const char *side=ch?"R":"L";
                  const guint input_socket=ch?RR_MSG_PORT_PCM_IN_R:RR_MSG_PORT_PCM_IN_L;
                  const guint output_socket=ch?RR_MSG_PORT_PCM_OUT_R:RR_MSG_PORT_PCM_OUT_L;
                  v->port_labels[n*256u+port]=g_strdup_printf("PCM IN %s",side);
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=FALSE,
                     .allow_inactive_patch=TRUE,.socket_id=input_socket,
                     .x=0.,.y=152.+36.*row
                  };
                  port++;
                  v->port_labels[n*256u+port]=g_strdup_printf("PCM OUT %s",side);
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=TRUE,
                     .allow_inactive_patch=TRUE,.socket_id=output_socket,
                     .x=RR_GTK_GRAPH_NODE_W,.y=152.+36.*row
                  };
                  port++;row++;
               }
            } else {
               if(lq_selected) {
                  v->port_labels[n*256u+port]=g_strdup("LQ PCM IN");
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=FALSE,
                     .allow_inactive_patch=TRUE,.socket_id=RR_MSG_PORT_PCM_LQ_IN,
                     .x=0.,.y=152.+36.*row
                  };
                  port++;
                  v->port_labels[n*256u+port]=g_strdup("LQ PCM OUT");
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=TRUE,
                     .allow_inactive_patch=TRUE,.socket_id=RR_MSG_PORT_PCM_LQ_OUT,
                     .x=RR_GTK_GRAPH_NODE_W,.y=152.+36.*row
                  };
                  port++;row++;
               }
               if(hq_selected)for(guint ch=0;ch<audio_config.hq.channels;ch++) {
                  const char *side=ch?"R":"L";
                  const guint input_socket=ch?RR_MSG_PORT_PCM_HQ_IN_R:RR_MSG_PORT_PCM_HQ_IN_L;
                  const guint output_socket=ch?RR_MSG_PORT_PCM_HQ_OUT_R:RR_MSG_PORT_PCM_HQ_OUT_L;
                  v->port_labels[n*256u+port]=g_strdup_printf("HQ PCM IN %s",side);
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=FALSE,
                     .allow_inactive_patch=TRUE,.socket_id=input_socket,
                     .x=0.,.y=152.+36.*row
                  };
                  port++;
                  v->port_labels[n*256u+port]=g_strdup_printf("HQ PCM OUT %s",side);
                  pins[port]=(rr_gtk_graph_port_t){
                     .name=v->port_labels[n*256u+port],
                     .signal=RR_GTK_GRAPH_SIGNAL_AUDIO,.output=TRUE,
                     .allow_inactive_patch=TRUE,.socket_id=output_socket,
                     .x=RR_GTK_GRAPH_NODE_W,.y=152.+36.*row
                  };
                  port++;row++;
               }
            }
         }
         if(native_cv) {
            const guint first=0;
            if(native_slew) {
               v->port_labels[n*256u+first]=g_strdup("CV IN");
               pins[first]=(rr_gtk_graph_port_t){
                  .name=v->port_labels[n*256u+first],
                  .signal=rr_gtk_compound_signal(RR_SIGNAL_NUMBER),
                  .output=FALSE,.socket_id=0,.x=0.,.y=98.
               };
            }
            const guint out=native_slew?1u:0u;
            v->port_labels[n*256u+out]=g_strdup("CV OUT");
            pins[out]=(rr_gtk_graph_port_t){
               .name=v->port_labels[n*256u+out],
               .signal=rr_gtk_compound_signal(RR_SIGNAL_NUMBER),
               .output=TRUE,.socket_id=out,
               .x=RR_GTK_GRAPH_NODE_W,.y=98.
            };
         }
         for(guint k=0;!message && !native_cv && k<port_count;k++) {
            rr_compound_interface_view_t pin={0};
            if(!rr_compound_graph_interface_at(graph,k,&pin)) continue;
            const guint offset=n*256u+k;
            v->port_labels[offset]=g_strdup(pin.id);
            pins[k]=(rr_gtk_graph_port_t){
               .name=v->port_labels[offset],
               .signal=rr_gtk_compound_signal(pin.signal_type),
               .output=pin.output,
               .disabled=TRUE, /* Inactive until host binds, but still editable. */
               .allow_inactive_patch=TRUE,
               .x=pin.output?RR_GTK_GRAPH_NODE_W:0.,
               .y=65.+30.*(pin.output?outputs++:inputs++)
            };
         }
         /* Shared typed-pin layout: each side gets one stable row per
          * external IC socket, with the generic block-height calculation
          * expanding around the final row and status/footer content. */
         rr_gtk_graph_ports_space_evenly(pins,port_count,82.,48.);
         v->nodes[n]=(rr_gtk_graph_node_t){
            .x=addon->x,.y=addon->y,
            .title=v->titles[n],.subtitle=v->details[n],
            .shape=(message || native_cv)?RR_GTK_GRAPH_SHAPE_RECT:RR_GTK_GRAPH_SHAPE_UTILITY,
            .compound_symbol=!message && !native_cv,.network_transport=remote_pair || remote_in || remote_out,
            /* The standard top-left transport LED is source-of-truth:
             * grey = unwired/idle, amber = wired but peer unverified.
             * Green requires a real remote session acknowledgment; red
             * is reserved for an observed failure, never inferred from
             * an unpublished catalog or unverified route. */
            /* A successful MESSAGE handshake is not evidence that
             * audio/media fwdsp workers are running. Leave amber until
             * an explicit verified media-ready signal exists. */
            .runtime_led=(remote_pair || remote_in || remote_out)?
               (peer_led==1 && media_selected &&
                peer_state && peer_state->audio==4u?3u:
                peer_led==1 && media_selected?2u:
                peer_led?peer_led:((tx_wired || rx_wired)?2u:4u)):4u,
            .ports=pins,.port_count=port_count,
            .hidden=rr_audio_route_page_of(audio_document,addon->id)!=audio_active_page
         };
      }
      /* An IC cable is a saved graph object, not evidence that either
       * worker is currently supplying PCM. Paint it between the actual
       * public interface pins, including on an inactive host. */
      for(guint i=0;i<audio_document->ic_link_count;i++) {
         const rr_audio_route_ic_link_t *link=&audio_document->ic_links[i];
         gint src=-1,dst=-1,src_port=-1,dst_port=-1;
         for(guint n=0;n<v->count;n++) {
            if(!v->ids[n]) continue;
            if(!strcmp(v->ids[n],link->source)) src=(gint)n;
            if(!strcmp(v->ids[n],link->target)) dst=(gint)n;
         }
         /* Native media endpoints have UUID-based stable cable keys,
          * while the visible rig blocks retain their friendly aliases. */
         for(guint r=0;audio_rigs && r<audio_rigs->len;r++) {
            const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,r);
            char endpoint[128];
            g_snprintf(endpoint,sizeof(endpoint),"%s.mix.rx.lq",rig->id);
            if(!strcmp(link->source,endpoint)) src=(gint)(r*SB_COUNT+SB_RX_16);
            g_snprintf(endpoint,sizeof(endpoint),"%s.mix.rx.hq",rig->id);
            if(!strcmp(link->source,endpoint)) src=(gint)(r*SB_COUNT+SB_RX_HQ);
            g_snprintf(endpoint,sizeof(endpoint),"%s.transport.pcm.in",rig->id);
            if(!strcmp(link->target,endpoint)) dst=(gint)(r*SB_COUNT+SB_NET_RX);
            g_snprintf(endpoint,sizeof(endpoint),"%s.transport.pcm.in.hq",rig->id);
            if(!strcmp(link->target,endpoint)) dst=(gint)(r*SB_COUNT+SB_NET_RX);
            g_snprintf(endpoint,sizeof(endpoint),"%s.mix.tx.hq",rig->id);
            if(!strcmp(link->target,endpoint)) dst=(gint)(r*SB_COUNT+SB_TX_HQ);
         }
         if(src<0 || dst<0) continue;
         for(guint p=0;p<v->nodes[src].port_count;p++) {
            const rr_gtk_graph_port_t *port=&v->nodes[src].ports[p];
            if(port->output && port->name && !strcmp(port->name,link->source_pin))
               src_port=(gint)p;
         }
         for(guint p=0;p<v->nodes[dst].port_count;p++) {
            const rr_gtk_graph_port_t *port=&v->nodes[dst].ports[p];
            if(!port->output && port->name && !strcmp(port->name,link->target_pin))
               dst_port=(gint)p;
         }
         if(src<(gint)(audio_rigs?audio_rigs->len*SB_COUNT:0))
            src_port=v->nodes[src].port_count>1?1:-1;
         if(dst<(gint)(audio_rigs?audio_rigs->len*SB_COUNT:0))
            dst_port=v->nodes[dst].port_count?0:-1;
         if(src_port<0 || dst_port<0) continue;
         v->edges[v->edge_count++]=(rr_gtk_graph_edge_t){
            .from=(guint)src,.to=(guint)dst,.kind=RR_GTK_GRAPH_NORMAL,
            .exact_ports=TRUE,.from_port=(guint16)src_port,
            .to_port=(guint16)dst_port};
      }
      rr_compound_catalog_free(catalog);
   }
   /* TCI's CAT backend is the ordinary rig block above. Only the
    * negotiated media resources get companion blocks. Their stable UUID
    * IDs match librustyrig's headless graph and saved TCI native cables.
    * No socket connection creates a wire or a PTT grant. */
   if(audio_document && tci_rigs) {
      const guint tci_base=existing+trunks*2u+
         srvgpio_controller_count()+
         audio_document->tone_count+audio_document->addon_count;
      const char *const suffixes[]={"rx","tx","iq","waterfall"};
      const char *const titles[]={
         "TCI RX Audio","TCI TX Audio","TCI IQ","TCI Waterfall"
      };
      const char *const captions[]={
         "Network PCM source · patched L/R only",
         "Graph TX audio sink · normal PTT authority",
         "Native complex I/Q from the TCI receiver",
         "IQ → RF spectrum · FFT worker not yet bound"
      };
      guint offset=0;
      for(guint i=0;i<rigs;i++) {
         const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,i);
         if(g_ascii_strcasecmp(rig->backend_type,"tci") &&
            !rig->tci_listen_url[0])continue;
         for(unsigned part=0;part<4u;part++) {
            const guint n=tci_base+offset++;
            rr_gtk_graph_port_t *pins=&v->ports[n*256u];
            double x=0.,y=0.;
            audio_block_position(i,part==1?SB_TX_HQ:SB_RX_HQ,&x,&y);
            if(part==0) { x-=310.; y+=20.; }
            else if(part==1) { x+=330.; y+=20.; }
            else if(part==2) { x-=310.; y+=295.; }
            else { x+=30.; y+=295.; }
            v->ids[n]=g_strdup_printf("tci.%s.%s",rig->id,suffixes[part]);
            audio_tci_position_get(v->ids[n],&x,&y);
            v->titles[n]=g_strdup(titles[part]);
            v->details[n]=g_strdup(captions[part]);
            rr_gtk_graph_node_t *node=&v->nodes[n];
            *node=(rr_gtk_graph_node_t){
               .x=MAX(0.,x),.y=MAX(0.,y),
               .selected=n<AUDIO_SELECTION_CAPACITY && audio_selected_nodes[n],
               .title=v->titles[n],.subtitle=v->details[n],
               .shape=RR_GTK_GRAPH_SHAPE_RECT,
               .io=part==1?RR_GTK_GRAPH_IO_SINK:
                   part==3?RR_GTK_GRAPH_IO_BOTH:RR_GTK_GRAPH_IO_SOURCE,
               .network_transport=TRUE,.runtime_led=4,
               .ports=pins,
               .hidden=rr_audio_route_page_of(audio_document,v->ids[n])!=
                       audio_active_page
            };
            switch(part) {
            case 0:
               pins[0]=(rr_gtk_graph_port_t){.name="RX L",.signal=RR_GTK_GRAPH_SIGNAL_AUDIO,
                  .output=TRUE,.allow_inactive_patch=TRUE,.x=RR_GTK_GRAPH_NODE_W,.y=83.};
               pins[1]=(rr_gtk_graph_port_t){.name="RX R",.signal=RR_GTK_GRAPH_SIGNAL_AUDIO,
                  .output=TRUE,.allow_inactive_patch=TRUE,.x=RR_GTK_GRAPH_NODE_W,.y=117.};
               node->port_count=2;
               break;
            case 1:
               pins[0]=(rr_gtk_graph_port_t){.name="TX L",.signal=RR_GTK_GRAPH_SIGNAL_AUDIO,
                  .output=FALSE,.allow_inactive_patch=TRUE,.x=0.,.y=77.};
               pins[1]=(rr_gtk_graph_port_t){.name="TX R",.signal=RR_GTK_GRAPH_SIGNAL_AUDIO,
                  .output=FALSE,.allow_inactive_patch=TRUE,.x=0.,.y=108.};
               pins[2]=(rr_gtk_graph_port_t){.name="PTT",.signal=RR_GTK_GRAPH_SIGNAL_BOOLEAN,
                  .output=FALSE,.disabled=TRUE,.x=0.,.y=139.};
               node->port_count=3;
               break;
            case 2:
               pins[0]=(rr_gtk_graph_port_t){.name="IQ OUT",.signal=RR_GTK_GRAPH_SIGNAL_IQ,
                  .output=TRUE,.allow_inactive_patch=TRUE,.x=RR_GTK_GRAPH_NODE_W,.y=98.};
               node->port_count=1;
               break;
            case 3:
               pins[0]=(rr_gtk_graph_port_t){.name="IQ IN",.signal=RR_GTK_GRAPH_SIGNAL_IQ,
                  .output=FALSE,.allow_inactive_patch=TRUE,.x=0.,.y=98.};
               pins[1]=(rr_gtk_graph_port_t){.name="WF OUT",.signal=RR_GTK_GRAPH_SIGNAL_SPECTRUM,
                  .output=TRUE,.disabled=TRUE,.x=RR_GTK_GRAPH_NODE_W,.y=98.};
               node->port_count=2;
               break;
            }
         }
      }
      /* Draw persisted TCI native cables even without any IC instances.
       * The IC renderer above deliberately only handles compound links. */
      for(guint i=0;i<audio_document->ic_link_count;i++) {
         const rr_audio_route_ic_link_t *link=&audio_document->ic_links[i];
         if(!g_str_has_prefix(link->source,"tci.") &&
            !g_str_has_prefix(link->target,"tci."))continue;
         gint src=-1,dst=-1,src_pin=-1,dst_pin=-1;
         for(guint n=0;n<v->count;n++) {
            if(!v->ids[n])continue;
            if(!strcmp(link->source,v->ids[n]))src=(gint)n;
            if(!strcmp(link->target,v->ids[n]))dst=(gint)n;
         }
         for(guint r=0;r<rigs;r++) {
            const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,r);
            char endpoint[96];
            g_snprintf(endpoint,sizeof(endpoint),"%s.mix.tx.hq",rig->id);
            if(!strcmp(link->source,endpoint))
               src=(gint)(r*SB_COUNT+SB_TX_HQ);
            g_snprintf(endpoint,sizeof(endpoint),"%s.mix.rx.hq",rig->id);
            if(!strcmp(link->target,endpoint))
               dst=(gint)(r*SB_COUNT+SB_RX_HQ);
         }
         if(src<0 || dst<0)continue;
         for(guint k=0;k<v->nodes[src].port_count;k++) {
            const rr_gtk_graph_port_t *p=&v->nodes[src].ports[k];
            if(p->output && p->name && !strcmp(p->name,link->source_pin))
               src_pin=(gint)k;
         }
         for(guint k=0;k<v->nodes[dst].port_count;k++) {
            const rr_gtk_graph_port_t *p=&v->nodes[dst].ports[k];
            if(!p->output && p->name && !strcmp(p->name,link->target_pin))
               dst_pin=(gint)k;
         }
         if(src_pin>=0 && dst_pin>=0)
            v->edges[v->edge_count++]=(rr_gtk_graph_edge_t){
               .from=(guint)src,.to=(guint)dst,.kind=RR_GTK_GRAPH_NORMAL,
               .exact_ports=TRUE,.from_port=(guint16)src_pin,
               .to_port=(guint16)dst_pin};
      }
   }
   /* Find numeric producers after the complete graph has been built,
    * including controls created after the trunk blocks. */
   for(guint i=0;audio_document && i<trunks;i++) {
      const rr_audio_route_trunk_t *t=&audio_document->trunks[i];
      if(!t->switch_mode || !t->switch_cv_source[0] ||
         t->switch_cv_face>1u)continue;
      const guint target=existing+i*2u+t->switch_cv_face;
      if(target>=v->count || !v->nodes[target].port_count)continue;
      const guint select_pin=v->nodes[target].port_count-1u;
      for(guint n=0;n<v->count;n++) {
         if(!v->ids[n] || strcmp(v->ids[n],t->switch_cv_source) ||
            t->switch_cv_pin>=v->nodes[n].port_count ||
            !v->nodes[n].ports[t->switch_cv_pin].output ||
            v->nodes[n].ports[t->switch_cv_pin].signal!=
               RR_GTK_GRAPH_SIGNAL_NUMBER)continue;
         v->edges[v->edge_count++]=(rr_gtk_graph_edge_t){
            .from=n,.to=target,.kind=RR_GTK_GRAPH_CONTROL,
            .exact_ports=TRUE,.from_port=(guint16)t->switch_cv_pin,
            .to_port=(guint16)select_pin};
         break;
      }
   }
   /* Page selection changes visibility only. Preserve original indices so
    * the staged executor and pointer hit tests never confuse node identity. */
   for (guint n = 0; n < existing; n++) {
      if (v->ids[n] && audio_document && rr_audio_route_page_of(audio_document, v->ids[n]) != audio_active_page) {
         v->nodes[n].hidden = TRUE;
      }
   }
   /* Stale graph objects are retained as repairable configuration, but
    * their red faces and dashed wires are optional on this client UI. */
   for (guint n = 0; n < v->count; n++) {
      /* Use actual server-side health observations; unobserved inventory
       * must not be presented as healthy simply because it exists. */
      rr_gtk_graph_node_t *node = &v->nodes[n];
      if (node->failed || node->runtime_led == 3)
         node->health_icon = 3;
      else if (node->stale || node->runtime_led == 4)
         node->health_icon = 4;
      else if (node->runtime_led == 2)
         node->health_icon = 2;
      else if (node->runtime_led == 1)
         node->health_icon = 1;
      else if (v->ids[n] && g_str_has_prefix(v->ids[n], "auto.resample."))
         node->health_icon = 2; /* Runtime converter not yet observed. */
      if (!rrui_patch_block_visible(server_show_inactive_blocks, node->stale, node->failed))
         node->hidden = TRUE;
      /* Reserved namespace for executor-owned, non-user-editable processors.
       * Existing physical/explicit blocks are never hidden by this filter. */
      if (!server_show_implicit_processing && v->ids[n] &&
          g_str_has_prefix(v->ids[n], "auto.resample."))
         v->nodes[n].hidden = TRUE;

   }
   /* Typed PCM endpoints reserve a footer even when the current server
    * catalog does not expose queue/drop/underrun measurements. Unknown
    * values are displayed as dashes, never as fabricated zeros. */
   for(guint i=0;i<v->count;i++) {
      rr_gtk_graph_node_t *node=&v->nodes[i];
      for(guint p=0;node->ports && p<node->port_count;p++)
         if(node->ports[p].signal==RR_GTK_GRAPH_SIGNAL_AUDIO) {
            node->pcm_stats=TRUE;
            break;
         }
      if (!node->pcm_stats) {
         continue;
      }
      if (i < rigs * SB_COUNT) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i / SB_COUNT);
         char key[64];
         g_snprintf(key, sizeof(key), "%s.%s", rig->id, server_specs[i % SB_COUNT].name);
         audio_pcm_apply(node, key, TRUE, TRUE);
      } else if (i >= base + sdrs * 3u && i < existing) {
         const rr_audio_route_capture_node_t *card = &audio_document->captures[i - base - sdrs * 3u];
         char key[64];
         rr_audio_graph_pcm_device_key(card->name, key);
         audio_pcm_apply(node, key, FALSE, TRUE);
         if (card->sink_ref && card->sink_ref <= audio_document->sink_count) {
            rr_audio_graph_pcm_device_key(audio_document->sinks[card->sink_ref - 1].name, key);
            audio_pcm_apply(node, key, TRUE, FALSE);
         }
      } else {
         audio_pcm_apply(node, v->ids[i], TRUE, TRUE);
      }
   }
}
/* Associations are visual-only and keyed by server and stable node ID.
 * They do not change PCM edges, physical device ownership, or PTT. */
static GHashTable *rig_visual_cache;
static char rig_visual_profile[128];
static GHashTable *rig_group_info_cache;
static char rig_group_info_profile[128];
/* Cached by immutable UUID; painting must never query SQLite per frame.
 * Visual metadata is local to a server profile and does not alter rigs. */
static const rr_rig_group_info_t *rig_group_info(const rr_server_audio_rig_view_t *rig) {
   if (!rig || !*audio_profile) return NULL;
   if (!rig_group_info_cache || strcmp(rig_group_info_profile,audio_view_identity())) {
      g_clear_pointer(&rig_group_info_cache,g_hash_table_destroy);
      rig_group_info_cache=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
      g_strlcpy(rig_group_info_profile,audio_view_identity(),sizeof(rig_group_info_profile));
   }
   rr_rig_group_info_t *info=g_hash_table_lookup(rig_group_info_cache,rig->id);
   if (!info) {
      info=g_new0(rr_rig_group_info_t,1);
      if (!rr_rig_group_load(audio_view_identity(),rig->id,info)) {
         char *normalized=rr_rig_group_normalize(rig->alias);
         g_strlcpy(info->uuid,rig->id,sizeof(info->uuid));
         g_strlcpy(info->name,normalized,sizeof(info->name));
         char *label=rig->rig_name[0] && strcmp(rig->rig_name,rig->alias)
            ?g_strdup_printf("%s · %s",rig->alias,rig->rig_name):g_strdup(rig->alias);
         g_strlcpy(info->label,label,sizeof(info->label));
         g_free(label);
         g_free(normalized);
      }
      g_hash_table_insert(rig_group_info_cache,g_strdup(rig->id),info);
   }
   return info;
}
static void rig_group_properties(guint index) {
   if (!audio_rigs || index>=audio_rigs->len) return;
   const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,index);
   const rr_rig_group_info_t *existing=rig_group_info(rig);
   if (!existing) return;
   rrui_gtk_patch_owner_properties_t edit={0};
   if (!rrui_gtk_patch_owner_properties_dialog(audio_canvas,existing->name,
                                               existing->label,existing->description,&edit))
      return;
   rr_rig_group_info_t updated={0};
   g_strlcpy(updated.uuid,rig->id,sizeof(updated.uuid));
   gchar *normalized=rr_rig_group_normalize(edit.name);
   g_strlcpy(updated.name,normalized,sizeof(updated.name));
   g_strlcpy(updated.label,edit.label?edit.label:"",sizeof(updated.label));
   g_strlcpy(updated.description,edit.description?edit.description:"",sizeof(updated.description));
   char problem[256]={0};
   if (edit.description && strlen(edit.description)>=sizeof(updated.description))
      g_strlcpy(problem,"Description exceeds 4095 bytes",sizeof(problem));
   else if (edit.label && strlen(edit.label)>=sizeof(updated.label))
      g_strlcpy(problem,"Label exceeds 255 bytes",sizeof(problem));
   /* Include unedited rig aliases in uniqueness, not just persisted rows.
    * Scripts must never resolve a name ambiguously after another rig is edited. */
   if (!*problem) {
      for (guint i=0;i<audio_rigs->len;i++) {
         if (i==index) continue;
         const rr_server_audio_rig_view_t *other=g_ptr_array_index(audio_rigs,i);
         const rr_rig_group_info_t *other_info=rig_group_info(other);
         if (other_info && !strcmp(other_info->name,updated.name)) {
            g_strlcpy(problem,"Another rig group already uses that script name",sizeof(problem));
            break;
         }
      }
   }
   if (!*problem && rr_rig_group_save(audio_view_identity(),&updated,problem,sizeof(problem))) {
      rr_rig_group_info_t *cached=g_hash_table_lookup(rig_group_info_cache,rig->id);
      if (cached) *cached=updated;
      if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
      if (audio_status) {
         char *notice=g_strdup_printf("Rig group '%s' saved (script name: %s).",
                                       updated.label,updated.name);
         audio_status_set(notice);
         g_free(notice);
      }
      Log(LOG_INFO,"gtk.srvrouting.rig-group",
          "Saved rig group profile=%s uuid=%s name=%s label=%s",
          audio_profile,updated.uuid,updated.name,updated.label);
   } else {
      GtkWidget *warning=gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(audio_canvas)),
            GTK_DIALOG_MODAL,GTK_MESSAGE_ERROR,GTK_BUTTONS_CLOSE,
            "Cannot save rig group properties");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(warning),"%s",
            *problem?problem:"Unknown error");
      rr_gtk_mdi_dialog_run(GTK_DIALOG(warning), audio_canvas);
      gtk_widget_destroy(warning);
      Log(LOG_WARN,"gtk.srvrouting.rig-group","Cannot save rig group: %s",problem);
   }
   g_free(normalized);
   rrui_gtk_patch_owner_properties_clear(&edit);
}
static void rig_group_properties_menu(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   guint encoded=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"rig-group-index"));
   if (encoded) rig_group_properties(encoded-1);
}
static void rig_group_context_menu(GdkEventButton *event,guint index);
static void rig_visual_ensure(void) {
   if (rig_visual_cache && !strcmp(rig_visual_profile,audio_view_identity())) return;
   g_clear_pointer(&rig_visual_cache,g_hash_table_destroy);
   rig_visual_cache=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
   g_strlcpy(rig_visual_profile,audio_view_identity(),sizeof(rig_visual_profile));
}
static char *rig_visual_key(const char *node) {
   char *server=g_compute_checksum_for_string(G_CHECKSUM_SHA256,audio_profile,-1);
   char *id=g_compute_checksum_for_string(G_CHECKSUM_SHA256,node,-1);
   char *key=g_strdup_printf("server.audio.rig-visual.%s.%s",server,id);
   g_free(server); g_free(id);
   return key;
}
static const char *rig_visual_get(const char *node) {
   if (!node || !*node || !*audio_profile) return NULL;
   rig_visual_ensure();
   const char *value=g_hash_table_lookup(rig_visual_cache,node);
   if (!value) {
      char *key=rig_visual_key(node);
      char *saved=rrclient_database_setting_get(key);
      if (saved)
         g_hash_table_insert(rig_visual_cache,g_strdup(node),g_strdup(saved));
      g_free(saved); g_free(key);
      value=g_hash_table_lookup(rig_visual_cache,node);
   }
   return value && *value ? value : NULL;
}
/* Only built-in rig children, explicit membership, or an exact
 * '<rig alias>.' prefix belong to that rig. Never infer from graph wires. */
static guint rig_visual_owner(const server_audio_view_t *v,guint node) {
   if (!v || !audio_rigs || node>=v->count) return 0;
   const gboolean builtin=node<audio_rigs->len*SB_COUNT;
   if (builtin && node%SB_COUNT==SB_RIG) return node/SB_COUNT+1;
   const char *id=v->ids[node];
   if (!id) return 0;
   const char *uuid=rig_visual_get(id);
   /* Explicit Ungroup must suppress the rig-prefix default. */
   gboolean overridden=rig_visual_cache &&
                       g_hash_table_contains(rig_visual_cache,id);
   if (overridden && !uuid) return 0;
   for (guint i=0;uuid && i<audio_rigs->len;i++) {
      const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,i);
      if (!strcmp(uuid,rig->id)) return i+1;
   }
   if (overridden) return 0; /* stale/deleted rig UUID; do not reassign */
   if (builtin) return node/SB_COUNT+1;
   /* A TCI media child belongs to its owning rig unless explicitly
    * ungrouped, just like the other backend-owned control/audio blocks. */
   if(g_str_has_prefix(id,"tci.")) {
      for(guint i=0;i<audio_rigs->len;i++) {
         const rr_server_audio_rig_view_t *r=g_ptr_array_index(audio_rigs,i);
         size_t n=strlen(r->id);
         if(n && !strncmp(id+4,r->id,n) && id[4+n]=='.')
            return i+1;
      }
   }
   for (guint i=0;i<audio_rigs->len;i++) {
      const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,i);
      size_t length=strlen(rig->alias);
      if (length && !strncmp(id,rig->alias,length) && id[length]=='.')
         return i+1;
   }
   return 0;
}
/* One visible green box per spatial island of the same rig. Distant
 * blocks are not enclosed in a huge rectangle spanning unrelated racks.
 * Ownership is unchanged; only this graphical presentation is grouped. */
static void rig_visual_partition(const server_audio_view_t *v,
                                 guint *owners, guint *components) {
   for (guint n=0;n<v->count;n++)
      owners[n]=rig_visual_owner(v,n);
   rrui_gtk_patch_owner_components(v->nodes,owners,v->count,components,48.);
}
/* Rig-header actions operate on the same visible owner selection as a
 * header drag. Page moves and arrangement reuse the regular staged-graph
 * handlers, including cross-page connection checks and revisioned APPLY. */
static void rig_group_context_menu(GdkEventButton *event,guint index) {
   if (!audio_rigs || index>=audio_rigs->len) return;
   server_audio_view_t view;
   server_audio_view_build(&view);
   memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
   char *anchor=NULL;
   for (guint n=0;n<view.count && n<G_N_ELEMENTS(audio_selected_nodes);n++) {
      if (view.nodes[n].hidden || rig_visual_owner(&view,n)!=index+1) continue;
      audio_selected_nodes[n]=TRUE;
      if (!anchor && view.ids[n]) anchor=g_strdup(view.ids[n]);
   }
   server_audio_view_clear(&view);
   audio_rig_title_selection=TRUE;
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);

   GtkWidget *menu=gtk_menu_new();
   GtkWidget *properties=gtk_menu_item_new_with_label("Properties");
   g_object_set_data(G_OBJECT(properties),"rig-group-index",GUINT_TO_POINTER(index+1));
   g_signal_connect(properties,"activate",G_CALLBACK(rig_group_properties_menu),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),properties);
   if (anchor && audio_document) {
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
      audio_page_menu_append(menu,anchor);
      audio_arrange_menu(menu);
   }
   g_free(anchor);
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
}
static void audio_rig_groups_draw(cairo_t *cr,const server_audio_view_t *v,gboolean headers) {
   if (!audio_rigs || !v || !v->count) return;
   guint *owners=g_new(guint,v->count);
   guint *components=g_new(guint,v->count);
   rig_visual_partition(v,owners,components);
   for (guint n=0;n<v->count;n++) {
      if (!owners[n] || components[n]!=n+1) continue; /* one frame/island */
      guint rig_index=owners[n]-1;
      if (rig_index>=audio_rigs->len) continue;
      rrui_gtk_patch_owner_frame_t frame;
      if (!rrui_gtk_patch_owner_component_bounds(
             v->nodes,components,v->count,components[n],&frame)) continue;
      const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,rig_index);
      /* Highlight the green frame only for a whole-group selection.
       * Selecting one child must not make its rig look selected as a unit. */
      gboolean selected=TRUE, has_visible_member=FALSE;
      for (guint i=0;i<v->count && i<G_N_ELEMENTS(audio_selected_nodes);i++) {
         if (components[i]!=components[n] || v->nodes[i].hidden) continue;
         has_visible_member=TRUE;
         if (!audio_selected_nodes[i]) selected=FALSE;
      }
      selected = selected && has_visible_member;
      const rr_rig_group_info_t *info=rig_group_info(rig);
      rrui_gtk_patch_owner_draw_detail(cr,&frame,rig->id,
          info?info->label:rig->alias,info?info->description:NULL,selected,headers);
   }
   g_free(components);
   g_free(owners);
}
/* 0=green background, 1=inset label, 2=outline or label.
 * Callers ignore group hits when a block or port has been hit. */
static gint audio_rig_group_at(const server_audio_view_t *v,
                                double x,double y,guint *owner_out,guint mode) {
   if (!audio_rigs || !v || !v->count) return -1;
   gint hit=-1;
   guint *owners=g_new(guint,v->count);
   guint *components=g_new(guint,v->count);
   rig_visual_partition(v,owners,components);
   for (guint n=0;n<v->count;n++) {
      if (!owners[n] || components[n]!=n+1) continue;
      rrui_gtk_patch_owner_frame_t frame;
      if (rrui_gtk_patch_owner_component_bounds(
             v->nodes,components,v->count,components[n],&frame) &&
          (mode==1 ? rrui_gtk_patch_owner_header_hit(&frame,x,y) :
           mode==2 ? rrui_gtk_patch_owner_border_hit(&frame,x,y) :
                     rrui_gtk_patch_owner_background_hit(&frame,x,y))) {
         hit=(gint)owners[n]-1;
         if (owner_out) *owner_out=owners[n];
         break;
      }
   }
   g_free(components);
   g_free(owners);
   return hit;
}
static void rig_visual_store(const char *node,const char *uuid) {
   if (!node || !*node) return;
   char *key=rig_visual_key(node);
   rrclient_database_setting_set(key,uuid?uuid:"");
   g_free(key);
   g_hash_table_replace(rig_visual_cache,g_strdup(node),g_strdup(uuid?uuid:""));
}
static void rig_visual_assign(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *node=g_object_get_data(G_OBJECT(item),"rig-node");
   const char *uuid=g_object_get_data(G_OBJECT(item),"rig-uuid");
   if (!node || !*node) return;
   rig_visual_ensure();
   server_audio_view_t view;
   server_audio_view_build(&view);
   guint target=view.count;
   for (guint i=0;i<view.count;i++)
      if (view.ids[i] && !strcmp(view.ids[i],node)) {
         target=i;
         break;
      }
   const gboolean selected=target<G_N_ELEMENTS(audio_selected_nodes) &&
                              audio_selected_nodes[target];
   guint changed=0;
   for (guint i=0;i<view.count;i++) {
      if (i<(audio_rigs?audio_rigs->len:0)*SB_COUNT && i%SB_COUNT==SB_RIG) continue;
      if (i==target || (selected && i<G_N_ELEMENTS(audio_selected_nodes) &&
                        audio_selected_nodes[i])) {
         rig_visual_store(view.ids[i],uuid);
         changed++;
      }
   }
   if (!changed && target==view.count) rig_visual_store(node,uuid);
   server_audio_view_clear(&view);
   /* Ownership and frame bounds are derived from the visible graph.  The
    * motion cache predates the newly assigned member; invalidate it now,
    * rather than waiting for the next drag to rebuild the geometry. */
   server_audio_motion_clear();
   audio_size_canvas();
}
static void rig_visual_menu(GtkWidget *menu,const char *node) {
   if (!menu || !node || !*node || !audio_rigs || !audio_rigs->len) return;
   server_audio_view_t v;
   server_audio_view_build(&v);
   gboolean builtin=FALSE, grouped=FALSE;
   for (guint i=0;i<v.count;i++)
      if (v.ids[i] && !strcmp(v.ids[i],node)) {
         builtin=i<audio_rigs->len*SB_COUNT && i%SB_COUNT==SB_RIG;
         grouped=rig_visual_owner(&v,i)!=0;
         break;
      }
   server_audio_view_clear(&v);
   if (grouped && !builtin) {
      GtkWidget *remove=gtk_menu_item_new_with_label("Remove from Rig Group");
      g_object_set_data_full(G_OBJECT(remove),"rig-node",g_strdup(node),g_free);
      g_signal_connect(remove,"activate",G_CALLBACK(rig_visual_assign),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),remove);
   }
   GtkWidget *item=gtk_menu_item_new_with_label("Add to rig group");
   GtkWidget *submenu=gtk_menu_new();
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(item),submenu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
   const char *current=rig_visual_get(node);
   if (!current) {
      server_audio_view_t graph;
      server_audio_view_build(&graph);
      for (guint i=0;i<graph.count;i++)
         if (graph.ids[i] && !strcmp(graph.ids[i],node)) {
            guint owner=rig_visual_owner(&graph,i);
            if (owner && owner<=audio_rigs->len) {
               const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,owner-1);
               current=rig->id;
            }
            break;
         }
      server_audio_view_clear(&graph);
   }
   for (guint i=0;i<audio_rigs->len;i++) {
      const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,i);
      gchar *label=g_strdup_printf("%s%s",current && !strcmp(current,rig->id)?"✓ ":"",rig->alias);
      GtkWidget *choice=gtk_menu_item_new_with_label(label);
      g_free(label);
      gtk_widget_set_sensitive(choice,!builtin);
      g_object_set_data_full(G_OBJECT(choice),"rig-node",g_strdup(node),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rig-uuid",g_strdup(rig->id),g_free);
      g_signal_connect(choice,"activate",G_CALLBACK(rig_visual_assign),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(submenu),choice);
   }
}
static gboolean server_grid_loaded, server_grid_visible[RRUI_VIEW_COUNT];
static double server_grid_size[RRUI_VIEW_COUNT];
static void server_grid_load(void) {
   if (server_grid_loaded) return;
   const char *names[]={"patchbay","rackbay","schematic"};
   for (unsigned i=0;i<RRUI_VIEW_COUNT;i++) {
      char key[96];
      g_snprintf(key,sizeof(key),"server.audio.%s.show-grid",names[i]);
      char *saved=rrclient_database_setting_get(key);
      if (!saved && i==RRUI_VIEW_PATCHBAY)
         saved=rrclient_database_setting_get("server.audio.show-grid");
      server_grid_visible[i]=!saved || (!g_ascii_strcasecmp(saved,"true") || !strcmp(saved,"1"));
      g_free(saved);
      g_snprintf(key,sizeof(key),"server.audio.%s.grid-size",names[i]);
      saved=rrclient_database_setting_get(key);
      server_grid_size[i]=saved?CLAMP(g_ascii_strtod(saved,NULL),8.,128.):20.;
      g_free(saved);
   }
   server_grid_loaded=TRUE;
}
static bool server_grid_visible_read(unsigned view,void *user) {
   (void)user;
   server_grid_load();
   return view<RRUI_VIEW_COUNT?server_grid_visible[view]:true;
}
static double server_grid_size_read(unsigned view,void *user) {
   (void)user;
   server_grid_load();
   return view<RRUI_VIEW_COUNT?server_grid_size[view]:20.;
}
static void server_grid_sync_schematic(void) {
   rrui_schematic_viewer_t *viewers[]={server_schematic_inline?
      g_object_get_data(G_OBJECT(server_schematic_inline),"rrui-schematic-viewer"):NULL,
      server_schematic_window?
      g_object_get_data(G_OBJECT(server_schematic_window),"rrui-schematic-viewer"):NULL};
   for (unsigned i=0;i<G_N_ELEMENTS(viewers);i++) {
      if (viewers[i]) rrui_schematic_viewer_grid_configure(viewers[i],
         server_grid_visible_read(RRUI_VIEW_SCHEMATIC,NULL),
         server_grid_size_read(RRUI_VIEW_SCHEMATIC,NULL));
   }
}
static void server_grid_visible_write(unsigned view,bool visible,void *user) {
   (void)user;
   if (view>=RRUI_VIEW_COUNT) return;
   server_grid_load();
   if (server_grid_visible[view]==visible) return;
   server_grid_visible[view]=visible;
   const char *names[]={"patchbay","rackbay","schematic"};
   char key[96];
   g_snprintf(key,sizeof(key),"server.audio.%s.show-grid",names[view]);
   rrclient_database_setting_set(key,visible?"true":"false");
   if (view==RRUI_VIEW_SCHEMATIC) server_grid_sync_schematic();
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
static void server_grid_size_write(unsigned view,double size,void *user) {
   (void)user;
   if (view>=RRUI_VIEW_COUNT) return;
   server_grid_load();
   size=CLAMP(size,8.,128.);
   if (server_grid_size[view]==size) return;
   server_grid_size[view]=size;
   const char *names[]={"patchbay","rackbay","schematic"};
   char key[96],value[24];
   g_snprintf(key,sizeof(key),"server.audio.%s.grid-size",names[view]);
   g_snprintf(value,sizeof(value),"%g",size);
   rrclient_database_setting_set(key,value);
   if (view==RRUI_VIEW_SCHEMATIC) server_grid_sync_schematic();
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
static void server_schematic_grid_save(bool visible,double size,void *user) {
   (void)user;
   server_grid_visible_write(RRUI_VIEW_SCHEMATIC,visible,NULL);
   server_grid_size_write(RRUI_VIEW_SCHEMATIC,size,NULL);
}
static bool server_grid_read(void *user) {
   return server_grid_visible_read(server_rackbay_view?RRUI_VIEW_RACKBAY:RRUI_VIEW_PATCHBAY,user);
}
static char *server_schematic_db_get(const char *key,void *user) {
   (void)user;
   return rrclient_database_setting_get(key);
}
static void server_schematic_db_set(const char *key,const char *value,void *user) {
   (void)user;
   rrclient_database_setting_set(key,value);
}
static const rrui_schematic_storage_t server_schematic_store = {
   .get=server_schematic_db_get,
   .set=server_schematic_db_set
};
static void server_schematic_open(GtkButton *button,gpointer user) {
   (void)button;(void)user;
   if (!audio_loaded || !audio_canvas) {
      audio_status_set("Load a server routing graph before opening its schematic.");
      return;
   }
   server_audio_view_t graph={0};
   server_audio_view_build(&graph);
   char *scope=g_strdup_printf("server/%s/%u",audio_view_identity(),audio_active_page);
   rrui_schematic_viewer_t *viewer=server_schematic_window?
      g_object_get_data(G_OBJECT(server_schematic_window),"rrui-schematic-viewer"):NULL;
   if (viewer && !g_strcmp0(viewer->scope,scope)) {
      rrui_schematic_viewer_refresh(viewer,graph.nodes,
         (const char *const *)graph.ids,graph.count,graph.edges,graph.edge_count,
         rrui_schematic_storage_load,rrui_schematic_storage_rotation_load);
      gtk_window_present(GTK_WINDOW(server_schematic_window));
   } else {
      if (server_schematic_window) gtk_widget_destroy(server_schematic_window);
      GtkWidget *parent=gtk_widget_get_toplevel(audio_canvas);
      server_schematic_window=rrui_gtk_schematic_viewer_open_ex(
         GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,scope,
         graph.nodes,(const char *const *)graph.ids,graph.count,graph.edges,
         graph.edge_count,audio_snap_enabled,
         rrui_schematic_storage_load,rrui_schematic_storage_save,
         rrui_schematic_storage_rotation_load,rrui_schematic_storage_rotation_save,
         (void *)&server_schematic_store);
      if (server_schematic_window) {
         rrui_schematic_viewer_t *v=g_object_get_data(
            G_OBJECT(server_schematic_window),"rrui-schematic-viewer");
         rrui_schematic_viewer_grid_bind(v,
            server_grid_visible_read(RRUI_VIEW_SCHEMATIC,NULL),
            server_grid_size_read(RRUI_VIEW_SCHEMATIC,NULL),
            server_schematic_grid_save);
         g_object_add_weak_pointer(G_OBJECT(server_schematic_window),
            (gpointer *)&server_schematic_window);
      }
   }
   g_free(scope);
   server_audio_view_clear(&graph);
}
/* The inline view shares the documentation viewer's rendering and geometry.
 * Its widget owns the copied snapshot; the stack owns the widget. */
static gboolean server_schematic_zoom_sync(GtkWidget *canvas,cairo_t *cr,gpointer unused) {
   (void)cr;(void)unused;
   rrui_schematic_viewer_t *v=server_active_schematic();
   if (!v || v->canvas!=canvas || !GTK_IS_RANGE(audio_zoom_slider)) return FALSE;
   rrui_gtk_patch_editor_t *e=rrui_gtk_patch_editor_get(canvas);
   if (e && fabs(gtk_range_get_value(GTK_RANGE(audio_zoom_slider))-e->view.zoom)>.005) {
      audio_zoom_syncing = TRUE;
      gtk_range_set_value(GTK_RANGE(audio_zoom_slider),e->view.zoom);
      audio_zoom_syncing = FALSE;
   }
   return FALSE;
}
static void server_schematic_inline_show(void) {
   if (!server_view_stack || !audio_loaded || !audio_canvas) return;
   char *scope=g_strdup_printf("server/%s/%u",audio_view_identity(),audio_active_page);
   rrui_schematic_viewer_t *viewer=server_schematic_inline?
      g_object_get_data(G_OBJECT(server_schematic_inline),"rrui-schematic-viewer"):NULL;
   if (viewer && g_strcmp0(viewer->scope,scope)) {
      gtk_widget_destroy(server_schematic_inline);
      server_schematic_inline=NULL;
      viewer=NULL;
   }
   if (!viewer) {
      server_audio_view_t graph={0};
      server_audio_view_build(&graph);
      server_schematic_inline=rrui_gtk_schematic_viewer_widget_new_embedded(scope,
         graph.nodes,(const char *const *)graph.ids,graph.count,
         graph.edges,graph.edge_count,audio_snap_enabled,
         rrui_schematic_storage_load,rrui_schematic_storage_save,
         rrui_schematic_storage_rotation_load,rrui_schematic_storage_rotation_save,
         (void *)&server_schematic_store);
      server_audio_view_clear(&graph);
      if (server_schematic_inline) {
         rrui_schematic_viewer_t *v=g_object_get_data(
            G_OBJECT(server_schematic_inline),"rrui-schematic-viewer");
         g_signal_connect_after(v->canvas,"draw",
            G_CALLBACK(server_schematic_zoom_sync),NULL);
         rrui_schematic_viewer_grid_bind(v,
            server_grid_visible_read(RRUI_VIEW_SCHEMATIC,NULL),
            server_grid_size_read(RRUI_VIEW_SCHEMATIC,NULL),
            server_schematic_grid_save);
         gtk_stack_add_named(GTK_STACK(server_view_stack),server_schematic_inline,"schematic");
         g_object_add_weak_pointer(G_OBJECT(server_schematic_inline),
            (gpointer *)&server_schematic_inline);
      }
   }
   if (server_schematic_inline)
      gtk_stack_set_visible_child(GTK_STACK(server_view_stack),server_schematic_inline);
   g_free(scope);
}
static void server_view_changed(GtkComboBox *combo,gpointer user) {
   (void)user;
   gint choice=gtk_combo_box_get_active(combo);
   if (choice<0) return;
   if (choice==3) {
      gboolean inline_selected=server_schematic_inline && server_view_stack &&
         gtk_stack_get_visible_child(GTK_STACK(server_view_stack))==server_schematic_inline;
      gtk_combo_box_set_active(combo,inline_selected?2:(server_rackbay_view?1:0));
      server_schematic_open(NULL,NULL);
      return;
   }
   if (choice==2) {
      if (!audio_loaded) {
         audio_status_set("Load a server routing graph before opening its schematic.");
         gtk_combo_box_set_active(combo,server_rackbay_view?1:0);
         return;
      }
      server_schematic_inline_show();
      server_schematic_toolbar_visible(TRUE);
      return;
   }
   server_schematic_toolbar_visible(FALSE);
   server_rackbay_view=(choice==1);
   rrclient_database_setting_set("server.audio.rackbay-view",
      server_rackbay_view?"true":"false");
   if (server_view_stack)
      gtk_stack_set_visible_child_name(GTK_STACK(server_view_stack),"graph");
   /* Schematic and patchbay maintain independent zoom factors. */
   if (GTK_IS_RANGE(audio_zoom_slider))
      gtk_range_set_value(GTK_RANGE(audio_zoom_slider),audio_zoom);
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
/* Coalesce live server graph updates outside GTK draw callbacks.
 * The schematic owns only presentation state; this copies the current
 * stage/snapshot into the shared immutable viewer representation. */
static gboolean server_schematic_refresh_idle(gpointer unused) {
   (void)unused;
   if ((!server_schematic_window && !server_schematic_inline) || !audio_loaded) {
      server_schematic_refresh_source=0;
      return G_SOURCE_REMOVE;
   }
   rrui_schematic_viewer_t *floating=server_schematic_window?
      g_object_get_data(G_OBJECT(server_schematic_window),"rrui-schematic-viewer"):NULL;
   rrui_schematic_viewer_t *inline_view=server_schematic_inline?
      g_object_get_data(G_OBJECT(server_schematic_inline),"rrui-schematic-viewer"):NULL;
   if ((floating && floating->gesture_active) ||
       (inline_view && inline_view->gesture_active)) return G_SOURCE_CONTINUE;
   server_schematic_refresh_source=0;
   char *scope=g_strdup_printf("server/%s/%u",audio_view_identity(),audio_active_page);
   server_audio_view_t graph={0};
   server_audio_view_build(&graph);
   rrui_schematic_viewer_t *viewers[]={floating,inline_view};
   for (guint i=0;i<G_N_ELEMENTS(viewers);i++) {
      rrui_schematic_viewer_t *viewer=viewers[i];
      if (viewer && !g_strcmp0(scope,viewer->scope))
         rrui_schematic_viewer_refresh(viewer,graph.nodes,
            (const char *const *)graph.ids,graph.count,graph.edges,graph.edge_count,
            rrui_schematic_storage_load,rrui_schematic_storage_rotation_load);
   }
   server_audio_view_clear(&graph);
   if (inline_view && g_strcmp0(scope,inline_view->scope) &&
       server_view_stack &&
       gtk_stack_get_visible_child(GTK_STACK(server_view_stack))==server_schematic_inline)
      server_schematic_inline_show();
   g_free(scope);
   return G_SOURCE_REMOVE;
}
static void server_schematic_refresh_schedule(void) {
   if ((!server_schematic_window && !server_schematic_inline) || server_schematic_refresh_source) return;
   /* A drag may span several frames. Retry at a bounded rate so that a
    * graph update received mid-gesture is not discarded permanently. */
   server_schematic_refresh_source=g_timeout_add_full(
      G_PRIORITY_LOW,50,server_schematic_refresh_idle,NULL,NULL);
}
extern guint rr_gtk_routing_wire_suggestions_get(void);
extern GtkWidget *rr_gtk_routing_wire_suggestions_control(void);

typedef struct {
   server_audio_view_t *view;
   rr_wire_label_frame_t *frame;
   GPtrArray *paths;
} audio_label_capture_t;
static void audio_capture_wire_label(guint i,cairo_t *cr,gpointer user) {
   audio_label_capture_t *c=user;
   const rr_gtk_graph_edge_t *e=&c->view->edges[i];
   if (e->from>=c->view->count || e->to>=c->view->count || e->trunk_pair) return;
   cairo_path_t *path=cairo_copy_path_flat(cr);
   if (!path || path->status!=CAIRO_STATUS_SUCCESS) {
      if (path) cairo_path_destroy(path);
      return;
   }
   g_ptr_array_add(c->paths,path);
   const rr_gtk_graph_node_t *n=&c->view->nodes[e->to];
   const char *value=NULL;
   if ((e->exact_ports || e->exact_to) && e->to_port<n->port_count &&
       n->ports[e->to_port].signal==RR_GTK_GRAPH_SIGNAL_NUMBER)
      value=n->ports[e->to_port].value_text;
   rr_wire_label_entry_t entry={path,c->view->ids[e->from],c->view->ids[e->to],value};
   g_array_append_val(c->frame->wires,entry);
}
static gboolean audio_draw(GtkWidget *widget, cairo_t *cr, gpointer user) {
   if (!audio_canvas_is_active(widget)) return FALSE;
   (void)user;
   server_audio_view_t current = {0};
   if (!audio_motion_view_valid)
      server_audio_view_build(&current);
   server_audio_view_t *graph = audio_motion_view_valid ? &audio_motion_view : &current;
   /* Identical faceplate policy for local and remote graphs. */
   rr_gtk_graph_set_appearance(cfg ? cfg_get("ui.gtk.patchbay.block-style") : NULL,
                               cfg ? cfg_get("ui.gtk.patchbay.block-decoration") : NULL);
   audio_page_background_draw(widget, cr);
   cairo_save(cr);
   cairo_scale(cr, audio_zoom, audio_zoom);
   if (server_grid_read(NULL))
      rrui_gtk_patch_grid_draw(cr,server_grid_size_read(
         server_rackbay_view?RRUI_VIEW_RACKBAY:RRUI_VIEW_PATCHBAY,NULL),audio_zoom,false);
   if (server_rackbay_view) {
      const double width = (audio_photo_export ? audio_photo_width : gtk_widget_get_allocated_width(audio_canvas)) / MAX(.01, audio_zoom);
      const double height = (audio_photo_export ? audio_photo_height : gtk_widget_get_allocated_height(audio_canvas)) / MAX(.01, audio_zoom);
      rr_gtk_graph_rack_rails(cr, width, height, 0.);
   }
   /* Rig ownership is a background grouping, never a signal cable.
    * The independently routed physical cards live outside this frame. */
   audio_rig_groups_draw(cr, graph, FALSE);
   /* Exactly the Routing layering order: section backgrounds, blocks and
    * foreground wires, then annotation labels above the complete graph. */
   rr_marks_draw_background(server_marks, cr);
   /* Shared faceplates; scoped to this draw so Routing's view is untouched. */
   gboolean previous_rackbay = rr_gtk_graph_rackbay_style();
   rr_gtk_routing_wire_style_restore();
   rr_gtk_graph_set_rackbay_style(server_rackbay_view);
   rr_gtk_graph_draw_shadow_layer(cr, graph->nodes, graph->count,
                                  graph->edges, graph->edge_count);
   double vx=0.,vy=0.,vw=audio_photo_export ? audio_photo_width : gtk_widget_get_allocated_width(widget),
      vh=audio_photo_export ? audio_photo_height : gtk_widget_get_allocated_height(widget);
   if (!audio_photo_export && GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
      GtkAdjustment *ha=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *va=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      vx=gtk_adjustment_get_value(ha); vy=gtk_adjustment_get_value(va);
      vw=gtk_adjustment_get_page_size(ha); vh=gtk_adjustment_get_page_size(va);
   }
   rr_wire_label_frame_t label_frame;
   rr_wire_label_frame_init(&label_frame,audio_zoom,vx/audio_zoom,vy/audio_zoom,vw/audio_zoom,vh/audio_zoom);
   rr_wire_label_nodes(&label_frame,graph->nodes,graph->count);
   GPtrArray *label_paths=g_ptr_array_new_with_free_func((GDestroyNotify)cairo_path_destroy);
   audio_label_capture_t label_capture={graph,&label_frame,label_paths};
   rr_gtk_graph_draw_foreground_observe(cr, graph->nodes, graph->count,
                                graph->edges, graph->edge_count,audio_capture_wire_label,&label_capture);
   /* Match Local Routing's read-only drag affordance. Input-first gestures
    * use the same direction-relative socket ordinal as output-first. */
   if ((audio_drag_source >= 0 || audio_drag_target >= 0) &&
       rr_gtk_routing_wire_suggestions_get()) {
      const gboolean output = audio_drag_source >= 0;
      const guint origin = (guint)(output ? audio_drag_source : audio_drag_target);
      const guint pin = output ? audio_drag_source_pin : audio_drag_target_pin;
      if (origin < graph->count && graph->nodes[origin].ports &&
          pin < graph->nodes[origin].port_count) {
         const rr_gtk_graph_node_t *node = &graph->nodes[origin];
         guint ordinal = 0;
         for (guint i = 0; i < pin; i++) {
            if (node->ports[i].output == output) {
               ordinal++;
            }
         }
         rr_gtk_graph_draw_pin_suggestions(
            cr, graph->nodes, graph->count, origin, output, ordinal,
            rr_gtk_routing_wire_suggestions_get());
      }
   }
   /* Share Local's exact typed block faceplate, pins and page-tint outline.
    * Remote definitions come from the revisioned server document. */
   if(audio_document && audio_typed_domain()!=RR_AUDIO_PAGE_ROUTING)
      rr_gtk_typed_page_draw(cr,audio_document->compound_catalog,
         audio_active_page,audio_typed_domain(),TRUE,
          audio_typed_selected);
   /* Shared CAT health badge on every rig backend (not just flrig).
    * Part of the graph face, not the wiring or stored layout. */
   if (audio_rigs) for (guint i = 0; i < audio_rigs->len; i++) {
      const guint n = i * SB_COUNT + SB_RIG;
      if (n >= graph->count || graph->nodes[n].hidden) continue;
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
      rrclient_gtk_graph_backend_state(cr, graph->nodes[n].x, graph->nodes[n].y,
              rig->backend_enabled ? rig->backend_connection : "disconnected");
   }
   srvgpio_symbols_draw(cr,graph);
   GHashTable *roots = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   if (server_wire_highlights) {
      GHashTableIter iter;
      gpointer key;
      g_hash_table_iter_init(&iter, server_wire_highlights);
      while (g_hash_table_iter_next(&iter, &key, NULL)) {
         g_hash_table_add(roots, g_strdup(key));
      }
   }
   if (server_auto_highlight_enabled) {
      guint count = 0, chosen = 0;
      for (guint i = 0; i < graph->count && i < G_N_ELEMENTS(audio_selected_nodes); i++) {
         if (audio_selected_nodes[i] && !graph->nodes[i].hidden) {
            chosen = i;
            count++;
         }
      }
      if (rrui_patch_auto_highlight(server_auto_highlight_enabled, count) && graph->ids[chosen]) {
         g_hash_table_add(roots, g_strdup(graph->ids[chosen]));
      }
   }
   if (g_hash_table_size(roots)) {
      guint *marked = g_new(guint, graph->edge_count);
      guint count = 0;
      for (guint i = 0; i < graph->edge_count; i++) {
         const rr_gtk_graph_edge_t *e = &graph->edges[i];
         if (e->from >= graph->count || e->to >= graph->count) {
            continue;
         }
         if (g_hash_table_contains(roots, graph->ids[e->from]) || g_hash_table_contains(roots, graph->ids[e->to])) {
            marked[count++] = i;
         }
      }
      if (count) {
         rr_gtk_graph_draw_highlight_indices(cr, graph->nodes, graph->count, graph->edges, graph->edge_count, marked, count);
      }
      g_free(marked);
   }
   g_hash_table_unref(roots);
   for (guint i=0;server_marks && i<server_marks->items->len;i++) {
      const RRMark *m=g_ptr_array_index(server_marks->items,i);
      if (!m->hidden && m->kind==RR_MARK_LABEL && m->xy->len>=2) {
         int w,h;
         rr_mark_label_measure(m,&w,&h);
         double *xy=(double *)m->xy->data;
         rr_wire_label_obstacle(&label_frame,xy[0],xy[1],w+24.,h+20.);
      }
   }
   rr_wire_labels_draw(cr,&label_frame);
   rr_wire_label_frame_clear(&label_frame);
   g_ptr_array_unref(label_paths);
   rr_gtk_graph_set_rackbay_style(previous_rackbay);
   rr_marks_draw_labels(server_marks, cr);
   audio_rig_groups_draw(cr, graph, TRUE); /* readable above cables */
   if (audio_marquee_active) {
      rr_marks_marquee_draw(cr, audio_marquee_x0, audio_marquee_y0,
                            audio_marquee_x1, audio_marquee_y1, audio_zoom);
   }
   /* Both input-first and output-first gestures use the actual socket
    * coordinates. The old preview only painted output-first gestures
    * and started every cable at a fixed, unrelated height. */
   const gboolean from_output = audio_drag_source >= 0;
   const gint drag_node = from_output ? audio_drag_source : audio_drag_target;
   const guint drag_pin = from_output ? audio_drag_source_pin : audio_drag_target_pin;
   if (drag_node >= 0 && (guint)drag_node < graph->count) {
      const rr_gtk_graph_node_t *node = &graph->nodes[drag_node];
      if (!node->hidden && node->ports && drag_pin < node->port_count) {
         const rr_gtk_graph_port_t *port = &node->ports[drag_pin];
         const double x = node->x + port->x;
         const double y = node->y + port->y;
         const double direction = port->x < RR_GTK_GRAPH_NODE_W * .5 ? -1. : 1.;
         cairo_save(cr);
         cairo_set_dash(cr, NULL, 0, 0.);
         const rrui_patch_rgb_t rgb = rrui_patch_signal_rgb(rr_gtk_graph_port_style(port));
         cairo_set_source_rgb(cr, rgb.r, rgb.g, rgb.b);
         cairo_set_line_width(cr, 2.);
         cairo_move_to(cr, x, y);
         cairo_curve_to(cr, x + direction * 85., y, audio_drag_x - direction * 80.,
                        audio_drag_y, audio_drag_x, audio_drag_y);
         cairo_stroke(cr);
         cairo_restore(cr);
      }
   }
   cairo_restore(cr);
   if (!audio_motion_view_valid) server_audio_view_clear(graph);
   return FALSE;
}
/* Repaint the entire virtual Remote canvas (not its scrolled viewport)
 * at a bounded export scale. The per-host zoom and scroll position survive. */
static GdkPixbuf *audio_graph_photo(GtkWidget *canvas) {
   if (!audio_canvas_is_active(canvas) || !audio_document) return NULL;
   const double original_zoom=MAX(.1,audio_zoom);
   const double width=gtk_widget_get_allocated_width(canvas)/original_zoom;
   const double height=gtk_widget_get_allocated_height(canvas)/original_zoom;
   if(!isfinite(width)||!isfinite(height)||width<=0.||height<=0.)return NULL;
   const double scale=MIN(1.,MIN(8192./MAX(width,height),
      sqrt(36000000./(width*height))));
   const int w=MAX(1,(int)ceil(width*scale));
   const int h=MAX(1,(int)ceil(height*scale));
   cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w,h);
   if(cairo_surface_status(surface)!=CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(surface);
      return NULL;
   }
   cairo_t *cr=cairo_create(surface);
   const double saved_zoom=audio_zoom;
   audio_zoom=scale;
   audio_photo_export=TRUE;
   audio_photo_width=w;
   audio_photo_height=h;
   (void)audio_draw(canvas,cr,NULL);
   audio_photo_export=FALSE;
   audio_zoom=saved_zoom;
   audio_photo_width=audio_photo_height=0;
   cairo_destroy(cr);
   GdkPixbuf *pixbuf=gdk_pixbuf_get_from_surface(surface,0,0,w,h);
   cairo_surface_destroy(surface);
   return pixbuf;
}
static void audio_gain_dialog(guint rig_index, guint slot) {
   if (!audio_loaded || !audio_editable || !audio_rigs || rig_index >= audio_rigs->len || (slot != SB_GAIN_CODEC && slot != SB_GAIN_SERIAL)) {
      return;
   }
   const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
   rr_audio_route_state_t state = audio_rig_state(view->id);
   guint value = slot == SB_GAIN_CODEC ? state.remote_gain_percent : state.serial_gain_percent;
   GtkWidget *dialog = gtk_dialog_new_with_buttons(slot == SB_GAIN_CODEC ? "Remote RX gain" : "Modem gain", NULL, GTK_DIALOG_MODAL, "_Cancel",
                                                   GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 200, 5);
   gtk_widget_set_size_request(scale, 340, -1);
   gtk_range_set_value(GTK_RANGE(scale), value);
   gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), scale);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT) {
      rr_audio_route_rig_t *rig = audio_edit_override(view->id);
      if (rig) {
         guint adjusted = (guint)gtk_range_get_value(GTK_RANGE(scale));
         if (slot == SB_GAIN_CODEC) {
            rig->state.remote_gain_percent = adjusted;
         } else {
            rig->state.serial_gain_percent = adjusted;
         }
         audio_dirty = TRUE;
         gtk_widget_queue_draw(audio_canvas);
         audio_status_set( "Gain staged; APPLY to update the server mixer.");
      }
   }
   gtk_widget_destroy(dialog);
}
static void audio_menu_gain(GtkMenuItem *item, gpointer user) {
   (void)user;
   guint rig_index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1;
   guint slot = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "slot")) - 1;
   audio_gain_dialog(rig_index, slot);
}
static void audio_menu_toggle(GtkMenuItem *item, gpointer user) {
   (void)user;
   guint rig_index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1;
   guint src = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "src")) - 1;
   guint dst = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "dst")) - 1;
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
   rr_audio_route_state_t state = audio_rig_state(rig->id);
   audio_link_edit(rig_index, src, dst, !audio_link_on(&state, src, dst));
}
/* A single device block can expose inputs, outputs, or both. Device
 * discovery is RustyAxe-owned; this dialog only edits an inert graph draft.
 * Backing sink/capture arrays retain established PCM cable IDs. */
static const server_pulse_device_t *audio_card_endpoint(const char *id, gboolean capture) {
   const char *name = NULL;
   const char *backend = rr_audio_device_uri_backend(id, &name);
   if (!name) {
      return NULL;
   }
   GPtrArray *list = capture ? audio_capture_devices : audio_playback_devices;
   for (guint i = 0; list && i < list->len; i++) {
      const server_pulse_device_t *device = g_ptr_array_index(list, i);
      if (!strcmp(backend, device->backend) && !strcmp(name, device->name)) {
         return device;
      }
   }
   return NULL;
}
static const char *audio_picker_value(GtkWidget *entry) {
   return GTK_IS_ENTRY(entry) ? gtk_entry_get_text(GTK_ENTRY(entry)) : NULL;
}
/* The collapsed chooser is necessarily narrow, but never discard names
 * from its model. Show the selected server's complete description and
 * backend identifier in a selectable, wrapping line beneath the chooser. */
static void audio_picker_selection_details(GtkComboBox *combo) {
   GtkWidget *label = g_object_get_data(G_OBJECT(combo), "rr-device-details");
   if (!GTK_IS_LABEL(label)) return;
   const char *id = gtk_combo_box_get_active_id(combo);
   GPtrArray *list = g_object_get_data(G_OBJECT(combo), "rr-device-capture")
                        ? audio_capture_devices : audio_playback_devices;
   for (guint i = 0; id && list && i < list->len; i++) {
      const server_pulse_device_t *dev = g_ptr_array_index(list, i);
      gchar *uri = *dev->uri ? g_strdup(dev->uri)
                             : g_strdup_printf("%s://%s", dev->backend, dev->name);
      gboolean chosen = !strcmp(id, uri);
      g_free(uri);
      if (!chosen) continue;
      gchar *details = g_strdup_printf("%s: %s\nDevice: %s",
                                       rr_audio_group_label(dev->backend),
                                       *dev->description ? dev->description : dev->name,
                                       dev->name);
      gtk_label_set_text(GTK_LABEL(label), details);
      g_free(details);
      return;
   }
   gtk_label_set_text(GTK_LABEL(label), "");
}
static GtkWidget *audio_picker_details_label(GtkWidget *combo, gboolean capture) {
   GtkWidget *label = gtk_label_new(NULL);
   gtk_label_set_xalign(GTK_LABEL(label), 0.);
   gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
   gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
   gtk_label_set_max_width_chars(GTK_LABEL(label), 68);
   gtk_label_set_selectable(GTK_LABEL(label), TRUE);
   gtk_widget_set_hexpand(label, TRUE);
   g_object_set_data(G_OBJECT(combo), "rr-device-details", label);
   g_object_set_data(G_OBJECT(combo), "rr-device-capture", GINT_TO_POINTER(capture));
   return label;
}
static void audio_picker_chosen(GtkComboBox *combo, gpointer user) {
   const char *id = gtk_combo_box_get_active_id(combo);
   if (!id || !GTK_IS_ENTRY(user)) {
      return;
   }
   gtk_entry_set_text(GTK_ENTRY(user), !strcmp(id, "default") ? "pulse://default" : !strcmp(id, "alsa:default") ? "alsa://default" : id);
   audio_picker_selection_details(combo);
}
/* A separator is a real nonselectable GTK row, never a device URI. */
static gboolean audio_picker_separator(GtkTreeModel *model, GtkTreeIter *iter, gpointer data) {
   (void)data;
   gchar *id = NULL;
   gtk_tree_model_get(model, iter, 1, &id, -1);
   const gboolean separator = !id;
   g_free(id);
   return separator;
}
static gint audio_picker_backend_compare(gconstpointer a, gconstpointer b) {
   const server_pulse_device_t *x = *(const server_pulse_device_t *const *)a;
   const server_pulse_device_t *y = *(const server_pulse_device_t *const *)b;
   const int group = rr_audio_group_compare(x->backend, y->backend);
   return group ? group : g_strcmp0(x->name, y->name);
}
static void audio_card_device_options(GtkComboBoxText *combo, gboolean capture, const char *active) {
   /* Keep the full device label visible without widening the entire dialog. */
   GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(combo));
   for (GList *it = cells; it; it = it->next) {
      if (GTK_IS_CELL_RENDERER_TEXT(it->data)) {
         g_object_set(it->data, "wrap-width", -1, "ellipsize", PANGO_ELLIPSIZE_MIDDLE,
                      "max-width-chars", 44, NULL);
      }
   }
   g_list_free(cells);
   gtk_combo_box_set_row_separator_func(GTK_COMBO_BOX(combo), audio_picker_separator, NULL, NULL);
   gtk_combo_box_text_append(combo, "none", capture ? "No microphone on this block" : "No speaker on this block");
   GPtrArray *list = capture ? audio_capture_devices : audio_playback_devices;
   GPtrArray *sorted = g_ptr_array_new();
   for (guint i = 0; list && i < list->len; i++) {
      g_ptr_array_add(sorted, g_ptr_array_index(list, i));
   }
   /* Default addresses remain available even during incomplete discovery.
    * Include them in their own backend groups, not a mixed list. */
   server_pulse_device_t pulse_default = {.backend = "pulse", .name = "", .uri = "default"};
   server_pulse_device_t alsa_default = {.backend = "alsa", .name = "", .uri = "alsa:default"};
   g_strlcpy(pulse_default.description, capture ? "System default input" : "System default output", sizeof(pulse_default.description));
   g_strlcpy(alsa_default.description, capture ? "Default input" : "Default output", sizeof(alsa_default.description));
   g_ptr_array_add(sorted, &pulse_default);
   g_ptr_array_add(sorted, &alsa_default);
   g_ptr_array_sort(sorted, audio_picker_backend_compare);
   gboolean selected = FALSE;
   const char *wanted = NULL;
   const char *wanted_backend = rr_audio_device_uri_backend(active, &wanted);
   const char *previous = NULL;
   for (guint i = 0; i < sorted->len; i++) {
      const server_pulse_device_t *dev = g_ptr_array_index(sorted, i);
      if (g_strcmp0(previous, dev->backend)) {
         gtk_combo_box_text_append(combo, NULL, "");
         previous = dev->backend;
      }
      gchar *id = *dev->uri ? g_strdup(dev->uri)
                            : g_strdup_printf("%s://%s", dev->backend, dev->name);
      gchar *short_name = rr_audio_device_short_label(dev->description, dev->name);
      const char *backend = !strcmp(dev->backend, "pulse") ? "Pulse" : rr_audio_group_label(dev->backend);
      gchar *label = g_strdup_printf("[%s] %s", backend, short_name);
      g_free(short_name);
      gtk_combo_box_text_append(combo, id, label);
      const gboolean default_match = active && *active && !wanted &&
         (!strcmp(active, "default") || !strcmp(active, "pulse://default") ||
          !strcmp(active, "pulse:default") || !strcmp(active, "alsa:default") ||
          !strcmp(active, "alsa://default")) &&
         !dev->name[0] && !strcmp(wanted_backend, dev->backend);
      if (active && (!strcmp(active, id) || default_match ||
          (wanted && !strcmp(wanted_backend, dev->backend) && !strcmp(wanted, dev->name)))) {
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), id);
         selected = TRUE;
      }
      g_free(id);
      g_free(label);
   }
   g_ptr_array_unref(sorted);
   if (!selected) {
      if (active && *active && strcmp(active, "none")) {
         gtk_combo_box_text_append(combo, NULL, "");
         gtk_combo_box_text_append(combo, active, "Manual / saved address");
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), active);
      } else {
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), "none");
      }
   }
}
static void audio_devices_picker_refresh(const char *message) {
   if (!audio_picker_source || !audio_picker_speaker) {
      return;
   }
   /* Device discovery can finish while gtk_dialog_run's nested GTK loop is
    * open. Rebuild both selectors and retain manually chosen/stale IDs. */
   gchar *mic = g_strdup(audio_picker_value(audio_picker_source_uri));
   gchar *speaker = g_strdup(audio_picker_value(audio_picker_speaker_uri));
   if (audio_picker_source_handler) {
      g_signal_handler_block(audio_picker_source, audio_picker_source_handler);
   }
   if (audio_picker_speaker_handler) {
      g_signal_handler_block(audio_picker_speaker, audio_picker_speaker_handler);
   }
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(audio_picker_source));
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(audio_picker_speaker));
   audio_card_device_options(GTK_COMBO_BOX_TEXT(audio_picker_source), TRUE, mic ? mic : "none");
   audio_card_device_options(GTK_COMBO_BOX_TEXT(audio_picker_speaker), FALSE, speaker ? speaker : "none");
   audio_picker_selection_details(GTK_COMBO_BOX(audio_picker_source));
   audio_picker_selection_details(GTK_COMBO_BOX(audio_picker_speaker));
   if (audio_picker_source_handler) {
      g_signal_handler_unblock(audio_picker_source, audio_picker_source_handler);
   }
   if (audio_picker_speaker_handler) {
      g_signal_handler_unblock(audio_picker_speaker, audio_picker_speaker_handler);
   }
   g_free(mic);
   g_free(speaker);
   if (audio_picker_notice) {
      const guint inputs = audio_capture_devices ? audio_capture_devices->len : 0;
      const guint outputs = audio_playback_devices ? audio_playback_devices->len : 0;
      gchar *status;
      if (audio_devices_pending || !audio_devices_ready) {
         status = g_strdup("Server devices: scanning…");
      } else if (!inputs && !outputs) {
         status = g_strdup("No server audio devices found — check backend modules.");
      } else {
         status = g_strdup_printf("Server devices: %u inputs, %u outputs.", inputs, outputs);
      }
      gtk_label_set_text(GTK_LABEL(audio_picker_notice), status);
      if (message && *message)
         gtk_widget_set_tooltip_text(audio_picker_notice, message);
      g_free(status);
   }
}
static void audio_card_drop_sink(guint index) {
   if (!audio_document || index >= audio_document->sink_count) {
      return;
   }
   for (guint i = 0; i < audio_document->sink_edge_count;) {
      rr_audio_route_sink_edge_t *e = &audio_document->sink_edges[i];
      if (e->sink_index == index) {
         memmove(e, e + 1, (--audio_document->sink_edge_count - i) * sizeof(*e));
         continue;
      }
      if (e->sink_index > index) {
         e->sink_index--;
      }
      i++;
   }
   memmove(&audio_document->sinks[index], &audio_document->sinks[index + 1], (audio_document->sink_count - index - 1) * sizeof(audio_document->sinks[0]));
   audio_document->sink_count--;
   for (guint i = 0; i < audio_document->capture_count; i++) {
      guint *ref = &audio_document->captures[i].sink_ref;
      if (*ref == index + 1) {
         *ref = 0;
      } else if (*ref > index + 1) {
         (*ref)--;
      }
   }
}
/* A new sound-card block is placed near its graph neighbors without
 * disturbing user-positioned nodes. The shared layout provides a preferred
 * position; occupancy is checked against the current staged view. */
static void audio_new_card_place(guint index) {
   if (!audio_document || index >= audio_document->capture_count) return;
   /* Newly created cards are interactive placements, not auto-layout
    * candidates. Start in the visible viewport rather than repeatedly
    * pushing downward to find an unoccupied off-screen rectangle. */
   rr_audio_route_capture_node_t *card = &audio_document->captures[index];
   double x = 80., y = 80.;
   if (GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      x = (gtk_adjustment_get_value(h) + gtk_adjustment_get_page_size(h) * .5) /
          MAX(.1, audio_zoom) - RR_GTK_GRAPH_NODE_W * .5;
      y = (gtk_adjustment_get_value(v) + gtk_adjustment_get_page_size(v) * .5) /
          MAX(.1, audio_zoom) - RR_GTK_GRAPH_NODE_H * .5;
   }
   card->x = MAX(0., x);
   card->y = MAX(0., y);
   if (card->sink_ref && card->sink_ref <= audio_document->sink_count) {
      rr_audio_route_sink_node_t *sink = &audio_document->sinks[card->sink_ref - 1];
      sink->x = card->x;
      sink->y = card->y;
   }
}
static gboolean audio_physical_capture_link(guint capture_index, guint source_channel, guint rig_index, guint target_channel, gboolean enabled);
static gboolean audio_physical_sink_link(guint rig_index, guint source_channel, guint sink_index, guint sink_channel, gboolean enabled);
/* Implemented beside audio_trunk_attach, which validates each real typed
 * endpoint and stages the physical PCM cable only after both ends match. */
static gboolean audio_server_rig_trunks_stage(guint rig_index, gint mic, gint speaker,
                                              guint rig_page);
static gint audio_card_rig_index(const char *uuid) {
   for (guint i = 0; uuid && audio_rigs && i < audio_rigs->len; i++) {
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
      if (!strcmp(rig->id, uuid)) {
         return (gint)i;
      }
   }
   return -1;
}
/* A newly staged card can be below the current viewport. Reveal it
 * after the modal dialog closes and the canvas expands. */
static gboolean audio_reveal_staged_card(gpointer data) {
   double *xy = data;
   if (GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      const double x = xy[0] * audio_zoom, y = xy[1] * audio_zoom;
      const double w = RR_GTK_GRAPH_NODE_W * audio_zoom;
      const double height = RR_GTK_GRAPH_NODE_H * audio_zoom;
      const double pad = 28.;
      const double vx = gtk_adjustment_get_value(h), vy = gtk_adjustment_get_value(v);
      const double pw = gtk_adjustment_get_page_size(h), ph = gtk_adjustment_get_page_size(v);
      double nx = vx, ny = vy;
      if (x < vx + pad) {
         nx = x - pad;
      } else if (x + w > vx + pw - pad) {
         nx = x + w - pw + pad;
      }
      if (y < vy + pad) {
         ny = y - pad;
      } else if (y + height > vy + ph - pad) {
         ny = y + height - ph + pad;
      }
      gtk_adjustment_set_value(h, CLAMP(nx, gtk_adjustment_get_lower(h), MAX(gtk_adjustment_get_lower(h), gtk_adjustment_get_upper(h) - pw)));
      gtk_adjustment_set_value(v, CLAMP(ny, gtk_adjustment_get_lower(v), MAX(gtk_adjustment_get_lower(v), gtk_adjustment_get_upper(v) - ph)));
   }
   g_free(xy);
   return G_SOURCE_REMOVE;
}
static void audio_save(GtkButton *button, gpointer unused);
static void audio_card_configure_for_rig(gint edit_index, const char *rig_uuid, guint rig_page) {
   if (!audio_loaded || !audio_editable || !audio_document) {
      return;
   }
   const gboolean editing = edit_index >= 0 && (guint)edit_index < audio_document->capture_count;
   const gboolean rig_card = !editing && rig_uuid && *rig_uuid;
   char dialog_profile[128];
   g_strlcpy(dialog_profile, audio_profile, sizeof(dialog_profile));
   const gint64 dialog_revision = audio_revision;
   if (rig_card && (audio_card_rig_index(rig_uuid) < 0 ||
                    !rr_audio_route_page_valid(audio_document, rig_page))) {
      audio_status_set("Cannot add sound device: new rig or its routing page is no longer available.");
      return;
   }
   if (editing && audio_document->captures[edit_index].virtual_slot) {
      /* Virtual endpoints are process-owned, not manually selected cards.
       * Preserve their immutable generated monitor/remap identity. */
      if (audio_status)
         audio_status_set( "Virtual device names are owned by rrserver. Remove and re-add the block to change its slot.");
      return;
   }
   if (!editing && audio_document->capture_count >= RR_AUDIO_ROUTE_MAX_CAPTURES) {
      if (rig_card) {
         audio_status_set("Rig created without a sound device: physical device block capacity reached.");
      }
      return;
   }
   const rr_audio_route_capture_node_t *before = editing ? &audio_document->captures[edit_index] : NULL;
   const rr_audio_route_sink_node_t *old_sink = before && before->sink_ref ? &audio_document->sinks[before->sink_ref - 1] : NULL;
   GtkWidget *dialog = gtk_dialog_new_with_buttons(editing ? "Configure physical sound device" : "Add physical sound device", NULL, GTK_DIALOG_MODAL,
                                                   rig_card ? "_Skip" : "_Cancel", GTK_RESPONSE_CANCEL,
                                                   "_Refresh Devices", GTK_RESPONSE_APPLY, editing ? "_OK" : "_Add", GTK_RESPONSE_ACCEPT, NULL);
   double *reveal_card = NULL;
   gtk_window_set_default_size(GTK_WINDOW(dialog), 790, -1);
   gtk_window_set_resizable(GTK_WINDOW(dialog), TRUE);
   GtkWidget *body = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   gtk_container_set_border_width(GTK_CONTAINER(body), 8);
   gtk_box_set_spacing(GTK_BOX(body), 5);
   GtkWidget *note = gtk_label_new(rig_card
      ? "Choose the new rig's sound device. Capture is wired to its RX path and playback to its TX path. Click APPLY in SrvRouting to activate the changes. Skip keeps the new rig without a sound device; you can wire one later."
      : "Choose a server device below, or enter an address manually. Click APPLY in SrvRouting to activate the changes.");
   gtk_label_set_xalign(GTK_LABEL(note), 0.);
   gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(note), 60);
   gtk_box_pack_start(GTK_BOX(body), note, FALSE, FALSE, 2);
   /* Creation-only wiring: no auto-connect from a global preference, and
    * an existing card's cables can only be changed on the patchbay. */
   GtkWidget *initial_rig = NULL;
   if (!editing && !rig_card) {
      GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      initial_rig = gtk_combo_box_text_new();
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(initial_rig), "none",
                                "Unconnected — wire on the canvas");
      for (guint i = 0; audio_rigs && i < audio_rigs->len; i++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
         char id[24];
         g_snprintf(id, sizeof(id), "%u", i);
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(initial_rig), id,
                                    rig->alias[0] ? rig->alias : rig->id);
      }
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(initial_rig), "none");
      gtk_box_pack_start(GTK_BOX(line), gtk_label_new("Initial RX target:"), FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(line), initial_rig, TRUE, TRUE, 0);
      gtk_box_pack_start(GTK_BOX(body), line, FALSE, FALSE, 2);
   }
   GtkWidget *source = gtk_combo_box_text_new();
   GtkWidget *speaker = gtk_combo_box_text_new();
   gtk_widget_set_hexpand(source, TRUE);
   gtk_widget_set_hexpand(speaker, TRUE);
   GtkWidget *source_details = audio_picker_details_label(source, TRUE);
   GtkWidget *speaker_details = audio_picker_details_label(speaker, FALSE);
   GtkWidget *source_uri = gtk_entry_new();
   GtkWidget *speaker_uri = gtk_entry_new();
   GtkWidget *auto_uri = gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(auto_uri), "pulse://dev=*Yaesu*");
   gtk_entry_set_width_chars(GTK_ENTRY(auto_uri), 36);
   gtk_entry_set_placeholder_text(GTK_ENTRY(source_uri), "pulse://dev=*Yaesu*");
   gtk_entry_set_placeholder_text(GTK_ENTRY(speaker_uri), "pulse://default");
   gtk_entry_set_width_chars(GTK_ENTRY(source_uri), 36);
   gtk_entry_set_width_chars(GTK_ENTRY(speaker_uri), 36);
   GtkWidget *picker_grid = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(picker_grid), 4);
   gtk_grid_set_column_spacing(GTK_GRID(picker_grid), 8);
   gtk_widget_set_hexpand(auto_uri, TRUE);
   gtk_widget_set_hexpand(source_uri, TRUE);
   gtk_widget_set_hexpand(speaker_uri, TRUE);
   gtk_grid_attach(GTK_GRID(picker_grid), gtk_label_new("Device URI (auto)"), 0, 0, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), auto_uri, 1, 0, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), gtk_label_new("Capture URI"), 0, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), source_uri, 1, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), gtk_label_new("Detected input (optional)"), 0, 2, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), source, 1, 2, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), source_details, 1, 3, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), gtk_label_new("Playback URI"), 0, 4, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), speaker_uri, 1, 4, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), gtk_label_new("Detected output (optional)"), 0, 5, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), speaker, 1, 5, 1, 1);
   gtk_grid_attach(GTK_GRID(picker_grid), speaker_details, 1, 6, 1, 1);
   gtk_box_pack_start(GTK_BOX(body), picker_grid, FALSE, FALSE, 2);
   /* Explicit direction selection avoids treating a duplex card as a
    * mandatory paired capture/playback resource. An independent channel
    * stays a separate patch pin, even when both feed one rig. */
   GtkWidget *mode_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   GtkWidget *device_mode = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(device_mode), "auto", "From selected URIs");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(device_mode), "capture", "Capture only");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(device_mode), "playback", "Playback only");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(device_mode), "duplex", "Full duplex");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(device_mode),
      before ? (before->channels && old_sink ? "duplex" :
                before->channels ? "capture" : "playback") : "auto");
   gtk_widget_set_tooltip_text(device_mode,
      "Choose which independent device directions to create. No input "
      "channel is mixed or copied unless explicit PCM cables do so.");
   gtk_box_pack_start(GTK_BOX(mode_row), gtk_label_new("Device mode:"), FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(mode_row), device_mode, TRUE, TRUE, 0);
   gtk_box_pack_start(GTK_BOX(body), mode_row, FALSE, FALSE, 2);
   const char *mic_initial = before && before->channels ? before->name : "none";
   const char *spk_initial = old_sink ? old_sink->name : "none";
   gtk_entry_set_text(GTK_ENTRY(source_uri), !strcmp(mic_initial, "default")        ? "pulse://default"
                                             : !strcmp(mic_initial, "alsa:default") ? "alsa://default"
                                                                                    : mic_initial);
   gtk_entry_set_text(GTK_ENTRY(speaker_uri), !strcmp(spk_initial, "default")        ? "pulse://default"
                                              : !strcmp(spk_initial, "alsa:default") ? "alsa://default"
                                                                                     : spk_initial);
   audio_card_device_options(GTK_COMBO_BOX_TEXT(source), TRUE, mic_initial);
   audio_card_device_options(GTK_COMBO_BOX_TEXT(speaker), FALSE, spk_initial);
   audio_picker_selection_details(GTK_COMBO_BOX(source));
   audio_picker_selection_details(GTK_COMBO_BOX(speaker));
   audio_picker_source_handler = g_signal_connect(source, "changed", G_CALLBACK(audio_picker_chosen), source_uri);
   audio_picker_speaker_handler = g_signal_connect(speaker, "changed", G_CALLBACK(audio_picker_chosen), speaker_uri);
   GtkWidget *inventory_note = gtk_label_new("Server devices: scanning…");
   rr_gtk_status_watch(inventory_note,"gtk.srvrouting.devices",LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(inventory_note), 0.);
   gtk_label_set_ellipsize(GTK_LABEL(inventory_note), PANGO_ELLIPSIZE_END);
   gtk_widget_set_tooltip_text(inventory_note,
       "Device discovery runs on rrserver, not this client. "
       "For diagnosis open Server Audio Devices or check rrserver audio.device/module logs.");
   gtk_box_pack_start(GTK_BOX(body), inventory_note, FALSE, FALSE, 2);
   GtkWidget *help = gtk_expander_new("Manual address examples");
   GtkWidget *help_text = gtk_label_new("Pulse: pulse://default, pulse://0, pulse://dev=*Yaesu*\n"
                                        "ALSA: alsa://default, alsa://hw:0,0, alsa://hw:CARD=USB,DEV=0\n"
                                        "Wildcards ignore case and must match one device per direction.");
   gtk_label_set_line_wrap(GTK_LABEL(help_text), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(help_text), 52);
   gtk_container_add(GTK_CONTAINER(help), help_text);
   gtk_box_pack_start(GTK_BOX(body), help, FALSE, FALSE, 2);
   audio_picker_source = source;
   audio_picker_speaker = speaker;
   audio_picker_source_uri = source_uri;
   audio_picker_speaker_uri = speaker_uri;
   audio_picker_notice = inventory_note;
   audio_devices_picker_refresh(NULL);
   GtkWidget *advanced = gtk_expander_new("Advanced: rates and channels");
   GtkWidget *advanced_grid = gtk_grid_new();
   gtk_grid_set_column_spacing(GTK_GRID(advanced_grid), 8);
   gtk_grid_set_row_spacing(GTK_GRID(advanced_grid), 4);
   gtk_container_add(GTK_CONTAINER(advanced), advanced_grid);
   gtk_box_pack_start(GTK_BOX(body), advanced, FALSE, FALSE, 2);
   GtkWidget *rate = gtk_combo_box_text_new(), *out_rate = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate), "44100", "44100 Hz");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate), "48000", "48000 Hz");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(out_rate), "44100", "44100 Hz");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(out_rate), "48000", "48000 Hz");
   gchar hz[16], speaker_hz[16];
   g_snprintf(hz, sizeof(hz), "%u", before && before->channels ? before->sample_rate_hz : 48000);
   g_snprintf(speaker_hz, sizeof(speaker_hz), "%u", old_sink ? old_sink->sample_rate_hz : 48000);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(rate), hz);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(out_rate), speaker_hz);
   gtk_grid_attach(GTK_GRID(advanced_grid), gtk_label_new("Mic rate"), 0, 0, 1, 1);
   gtk_grid_attach(GTK_GRID(advanced_grid), rate, 1, 0, 1, 1);
   GtkWidget *channels = gtk_combo_box_text_new(), *layout = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(channels), "1", "Mono");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(channels), "2", "Stereo");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(layout), "2", "Stereo");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(layout), "4", "Quad");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(layout), "6", "5.1");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(layout), "8", "7.1");
   char mic_width[8], out_width[8];
   g_snprintf(mic_width, sizeof(mic_width), "%u", before && before->channels ? before->channels : 2);
   g_snprintf(out_width, sizeof(out_width), "%u", old_sink ? old_sink->channels : 2);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(channels), mic_width);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(layout), out_width);
   /* Layout is an ordinary configuration choice, not an obscure
    * advanced tuning parameter. Each capture channel is separately
    * exposed and wired; "Stereo" never means forced downmix. */
   GtkWidget *layout_row = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(layout_row), 4);
   gtk_grid_set_column_spacing(GTK_GRID(layout_row), 8);
   gtk_grid_attach(GTK_GRID(layout_row), gtk_label_new("Capture channels:"), 0, 0, 1, 1);
   gtk_grid_attach(GTK_GRID(layout_row), channels, 1, 0, 1, 1);
   gtk_grid_attach(GTK_GRID(layout_row), gtk_label_new("Playback channels:"), 0, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(layout_row), layout, 1, 1, 1, 1);
   gtk_widget_set_tooltip_text(channels, "Mono exposes one capture pin; stereo exposes independent LEFT and RIGHT PCM pins.");
   gtk_widget_set_tooltip_text(layout, "Playback channels are separately wired to sound-device outputs.");
   gtk_box_pack_start(GTK_BOX(body), layout_row, FALSE, FALSE, 2);
   gtk_grid_attach(GTK_GRID(advanced_grid), gtk_label_new("Speaker rate"), 0, 1, 1, 1);
   gtk_grid_attach(GTK_GRID(advanced_grid), out_rate, 1, 1, 1, 1);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   /* Manual URI fields are primary and never locked by remote enumeration.
    * Give keyboard focus to capture so a server with no enumerated cards
    * is still immediately usable. */
   gtk_widget_grab_focus(auto_uri);
   /* Enumeration runs on the server asynchronously; the device picker
    * updates in place when the remote inventory response arrives. */
   if (!audio_devices_pending) {
      /* The server publishes host devices at startup and after rescans.
       * Fetch that completed global catalog snapshot immediately; forcing
       * a new hardware scan on every Add temporarily hides valid choices. */
      audio_devices_fetch(NULL, NULL);
   }
   gboolean skipped = FALSE;
   for (;;) {
      const gint response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
      if (rig_card && response != GTK_RESPONSE_ACCEPT && response != GTK_RESPONSE_APPLY) {
         skipped = TRUE;
         break;
      }
      if (rig_card && (!audio_loaded || !audio_editable || !audio_document ||
                       strcmp(dialog_profile, audio_profile) || strcmp(dialog_profile, selected()) ||
                       dialog_revision != audio_revision || audio_card_rig_index(rig_uuid) < 0)) {
         audio_status_set("Sound device not added: server graph changed while choosing the new rig's card.");
         break;
      }
      if (response == GTK_RESPONSE_APPLY) {
         audio_devices_fetch(NULL, GINT_TO_POINTER(1));
         continue;
      }
      if (response != GTK_RESPONSE_ACCEPT) {
         break;
      }
      gboolean staged = FALSE;
      const char *mic_input = audio_picker_value(source_uri);
      const char *out_input = audio_picker_value(speaker_uri);
      const char *automatic = gtk_entry_get_text(GTK_ENTRY(auto_uri));
      if (automatic && *automatic) {
         const char *pattern = NULL;
         const char *backend = rr_audio_device_uri_backend(automatic, &pattern);
         guint inputs = 0, outputs = 0;
         if (pattern && g_str_has_prefix(pattern, "dev=") && !strcmp(backend, "pulse")) {
            gchar *lower = g_ascii_strdown(pattern + 4, -1);
            for (guint direction = 0; direction < 2; direction++) {
               GPtrArray *list = direction ? audio_playback_devices : audio_capture_devices;
               for (guint i = 0; list && i < list->len; i++) {
                  const server_pulse_device_t *dev = g_ptr_array_index(list, i);
                  gchar *name = g_ascii_strdown(dev->name, -1);
                  gchar *desc = g_ascii_strdown(dev->description, -1);
                  gboolean match = !strcmp(dev->backend, "pulse") && (g_pattern_match_simple(lower, name) || g_pattern_match_simple(lower, desc));
                  if (match) {
                     if (direction) {
                        outputs++;
                     } else {
                        inputs++;
                     }
                  }
                  g_free(name);
                  g_free(desc);
               }
            }
            g_free(lower);
         }
         if (audio_devices_ready && (inputs > 1 || outputs > 1)) {
            gtk_label_set_text(GTK_LABEL(inventory_note), "Several endpoints match; narrow the wildcard.");
            continue;
         }
         if (audio_devices_ready && (inputs || outputs)) {
            mic_input = inputs ? automatic : "none";
            out_input = outputs ? automatic : "none";
         } else {
            /* No inventory: allow manual setup; graph pins determine which
             * stream is opened, so neither direction is silently discarded. */
            mic_input = automatic;
            out_input = automatic;
         }
      }
      char mic_id[256] = {0}, out_id[256] = {0};
      const gboolean valid_mic = rr_audio_device_uri_normalize(mic_input ? mic_input : "none", mic_id, sizeof(mic_id));
      const gboolean valid_out = rr_audio_device_uri_normalize(out_input ? out_input : "none", out_id, sizeof(out_id));
      /* Keep the routing document's existing legacy device IDs intact:
       * the UI URI is only syntactic sugar for choosing the backend.
       * Empty or none always disable that direction. */
      const char *mic = !strcmp(mic_id, "pulse:default") ? "default" : mic_id;
      const char *out = !strcmp(out_id, "pulse:default") ? "default" : out_id;
      const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(device_mode));
      const gboolean want_mic = g_strcmp0(mode, "playback") != 0;
      const gboolean want_out = g_strcmp0(mode, "capture") != 0;
      const gboolean mic_on = want_mic && valid_mic && strcmp(mic, "none");
      const gboolean out_on = want_out && valid_out && strcmp(out, "none");
      const gboolean direction_missing =
         (!g_strcmp0(mode, "capture") && !mic_on) ||
         (!g_strcmp0(mode, "playback") && !out_on) ||
         (!g_strcmp0(mode, "duplex") && (!mic_on || !out_on));
      const char *initial_target = initial_rig ? gtk_combo_box_get_active_id(GTK_COMBO_BOX(initial_rig)) : NULL;
      const gboolean initial_wiring = !editing && !rig_card && mic_on &&
         initial_target && strcmp(initial_target, "none");
      const guint initial_ri = initial_wiring ? (guint)g_ascii_strtoull(initial_target, NULL, 10) : 0;
      const server_pulse_device_t *md = mic_on ? audio_card_endpoint(mic, TRUE) : NULL;
      const server_pulse_device_t *sd = out_on ? audio_card_endpoint(out, FALSE) : NULL;
      gboolean same_backend = TRUE;
      if (mic_on && out_on) {
         const gboolean ma = g_str_has_prefix(mic, "alsa:");
         const gboolean sa = g_str_has_prefix(out, "alsa:");
         same_backend = ma == sa && (!md || !sd || !md->card_index[0] || !sd->card_index[0] || !strcmp(md->card_index, sd->card_index));
      }
      gboolean duplicate = FALSE;
      for (guint i = 0; i < audio_document->capture_count; i++) {
         if (editing && i == (guint)edit_index) {
            continue;
         }
         const rr_audio_route_capture_node_t *card = &audio_document->captures[i];
         const rr_audio_route_sink_node_t *sink = card->sink_ref ? &audio_document->sinks[card->sink_ref - 1] : NULL;
         if ((mic_on && card->name[0] && !strcmp(card->name, mic)) || (out_on && sink && !strcmp(sink->name, out))) {
            duplicate = TRUE;
         }
         const server_pulse_device_t *existing_mic = card->channels ? audio_card_endpoint(card->name, TRUE) : NULL;
         const server_pulse_device_t *existing_spk = sink ? audio_card_endpoint(sink->name, FALSE) : NULL;
         const char *key = md && md->card_index[0] ? md->card_index : sd && sd->card_index[0] ? sd->card_index : NULL;
         const char *old_key = existing_mic && existing_mic->card_index[0]   ? existing_mic->card_index
                               : existing_spk && existing_spk->card_index[0] ? existing_spk->card_index
                                                                             : NULL;
         if (key && old_key && !strcmp(key, old_key) &&
             (mic_on ? g_str_has_prefix(mic, "alsa:") : g_str_has_prefix(out, "alsa:")) ==
                (card->channels ? g_str_has_prefix(card->name, "alsa:") : sink && g_str_has_prefix(sink->name, "alsa:"))) {
            duplicate = TRUE;
         }
      }
      if ((want_mic && !valid_mic) || (want_out && !valid_out)) {
         gtk_label_set_text(GTK_LABEL(inventory_note), "Invalid address. Use alsa://<ALSA PCM name> or "
                                                       "pulse://<Pulse sink/source name>, or choose None.");
      } else if (direction_missing) {
         gtk_label_set_text(GTK_LABEL(inventory_note),
            "The selected device mode requires the corresponding Capture and/or Playback URI.");
      } else if (!mic_on && !out_on) {
         gtk_label_set_text(GTK_LABEL(inventory_note), "Select at least one input or output; use Remove to delete the card.");
      } else if (!same_backend || duplicate) {
         gtk_label_set_text(GTK_LABEL(inventory_note), duplicate ? "This sound card endpoint already has a block."
                                                                 : "Capture and playback must belong to the same physical card/backend.");
      } else if (out_on && !old_sink && audio_document->sink_count >= RR_AUDIO_ROUTE_MAX_SINKS) {
         gtk_label_set_text(GTK_LABEL(inventory_note), "Maximum speaker endpoints reached.");
      } else if ((rig_card || initial_wiring) &&
                 ((mic_on && audio_document->capture_edge_count +
                    (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(channels)), NULL, 10) > RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES) ||
                  (rig_card && out_on && audio_document->sink_edge_count + 2u > RR_AUDIO_ROUTE_MAX_SINK_EDGES))) {
         gtk_label_set_text(GTK_LABEL(inventory_note), "Not enough free PCM cable slots for this rig.");
      } else {
         rr_audio_route_document_t *backup = (rig_card || initial_wiring) ? g_new(rr_audio_route_document_t, 1) : NULL;
         if (backup) {
            *backup = *audio_document;
         }
         const gboolean was_dirty = audio_dirty;
         rr_audio_route_document_t *place_before = !editing ? g_memdup2(audio_document, sizeof(*audio_document)) : NULL;
         const guint index = editing ? (guint)edit_index : audio_document->capture_count++;
         rr_audio_route_capture_node_t *card = &audio_document->captures[index];
         if (!editing) {
            memset(card, 0, sizeof(*card));
            card->x = 110. + index * 385.;
            card->y = 1070. + index * 245.;
         }
         if (!mic_on || (editing && card->channels > (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(channels)), NULL, 10))) {
            for (guint i = 0; i < audio_document->capture_edge_count;) {
               rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[i];
               if (edge->capture_index == index &&
                   (!mic_on || edge->source_channel >= (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(channels)), NULL, 10))) {
                  memmove(edge, edge + 1, (--audio_document->capture_edge_count - i) * sizeof(*edge));
                  continue;
               }
               i++;
            }
         }
         g_strlcpy(card->name, mic_on ? mic : "", sizeof(card->name));
         card->sample_rate_hz = mic_on ? (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(rate)), NULL, 10) : 0;
         card->channels = mic_on ? (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(channels)), NULL, 10) : 0;
         if (out_on) {
            guint sink_index = card->sink_ref ? card->sink_ref - 1 : audio_document->sink_count++;
            rr_audio_route_sink_node_t *sink = &audio_document->sinks[sink_index];
            if (!card->sink_ref) {
               memset(sink, 0, sizeof(*sink));
            }
            const unsigned width = (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(layout)), NULL, 10);
            for (guint i = 0; i < audio_document->sink_edge_count;) {
               rr_audio_route_sink_edge_t *edge = &audio_document->sink_edges[i];
               if (edge->sink_index == sink_index && edge->sink_channel >= width) {
                  memmove(edge, edge + 1, (--audio_document->sink_edge_count - i) * sizeof(*edge));
                  continue;
               }
               i++;
            }
            g_strlcpy(sink->name, out, sizeof(sink->name));
            sink->sample_rate_hz = (unsigned)g_ascii_strtoull(gtk_combo_box_get_active_id(GTK_COMBO_BOX(out_rate)), NULL, 10);
            sink->channels = width;
            sink->x = card->x;
            sink->y = card->y;
            card->sink_ref = sink_index + 1;
         } else if (card->sink_ref) {
            audio_card_drop_sink(card->sink_ref - 1);
         }
         if (rig_card) {
            const gint ri = audio_card_rig_index(rig_uuid);
            gboolean ok = ri >= 0;
            if (ok && mic_on) {
               ok = audio_physical_capture_link(index, 0, (guint)ri, 0, TRUE);
               if (ok && card->channels > 1) {
                  ok = audio_physical_capture_link(index, 1, (guint)ri, 1, TRUE);
               }
            }
            if (ok && out_on) {
               const guint sink_index = card->sink_ref - 1u;
               ok = audio_physical_sink_link((guint)ri, 0, sink_index, 0, TRUE);
               if (ok && audio_document->sinks[sink_index].channels > 1) {
                  ok = audio_physical_sink_link((guint)ri, 1, sink_index, 1, TRUE);
               }
            }
            gchar *card_id = g_strdup_printf("soundcard:%s", card->name[0] ? card->name : audio_document->sinks[card->sink_ref - 1u].name);
            if (ok && rr_audio_route_page_of(audio_document, card_id) != rig_page) {
               ok = rr_audio_route_page_move(audio_document, card_id, rig_page);
            }
            g_free(card_id);
            if (!ok) {
               *audio_document = *backup;
               audio_dirty = was_dirty;
               g_free(backup);
               gtk_widget_queue_draw(audio_canvas);
               gtk_label_set_text(GTK_LABEL(inventory_note), "Unable to wire the new card to this rig. No changes were staged.");
               g_free(place_before);
               continue;
            }
            audio_active_page = rig_page;
            audio_page_fill(rig_page);
            g_free(backup);
         }
         if (!editing) {
            if (!rig_card) {
               const char *card_name = card->name[0] ? card->name :
                  (card->sink_ref && card->sink_ref <= audio_document->sink_count ?
                   audio_document->sinks[card->sink_ref - 1].name : "");
               char *block = g_strdup_printf("soundcard:%s", card_name);
               const gboolean assigned = rr_audio_route_page_move(audio_document, block, audio_active_page);
               g_free(block);
               if (!assigned) {
                  if (place_before) *audio_document = *place_before;
                  audio_dirty = was_dirty;
                  g_free(place_before);
                  g_free(backup);
                  gtk_label_set_text(GTK_LABEL(inventory_note), "Selected page cannot accept the sound device.");
                  continue;
               }
            }
            audio_new_card_place(index);
            if (initial_wiring) {
               gboolean ok = audio_rigs && initial_ri < audio_rigs->len &&
                             audio_physical_capture_link(index, 0, initial_ri, 0, TRUE);
               if (ok && card->channels > 1)
                  ok = audio_physical_capture_link(index, 1, initial_ri, 1, TRUE);
               if (!ok) {
                  /* Creation and its optional wiring form one transaction.
                   * Do not leave a half-wired capture or orphan card. */
                  *audio_document = *backup;
                  audio_dirty = was_dirty;
                  g_free(backup);
                  gtk_widget_queue_draw(audio_canvas);
                  gtk_label_set_text(GTK_LABEL(inventory_note),
                     "Unable to connect the selected RX target; no changes staged.");
                  g_free(place_before);
                  continue;
               }
               g_free(backup);
            }
         }
         audio_dirty = TRUE;
         audio_size_canvas();
         if (!editing) {
            memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
            const guint node = audio_capture_base() + index;
            if (node < G_N_ELEMENTS(audio_selected_nodes)) {
               audio_selected_nodes[node] = TRUE;
            }
            if (place_before) {
               audio_place_begin(node, place_before, was_dirty);
            } else {
               reveal_card = g_new(double, 2);
               reveal_card[0] = card->x;
               reveal_card[1] = card->y;
            }
            gtk_widget_queue_draw(audio_canvas);
         }
         if (audio_status && !audio_place_active) {
            audio_status_set(rig_card ? "New rig sound device and RX/TX cables staged. APPLY to activate."
               : "Sound device staged for explicit APPLY; initial RX cables added only when a target was selected.");
         }
         g_free(place_before);
         staged = TRUE;
      }
      if (staged) {
         break; /* Leave invalid addresses editable in this dialog. */
      }
   }
   audio_picker_source = NULL;
   audio_picker_speaker = NULL;
   audio_picker_source_uri = NULL;
   audio_picker_speaker_uri = NULL;
   audio_picker_notice = NULL;
   gtk_widget_destroy(dialog);
   if (skipped) {
      if (!strcmp(dialog_profile, audio_profile) && !strcmp(dialog_profile, selected())) {
         audio_status_set("Rig created without a physical sound device. Add or wire a sound device later.");
      } else {
         Log(LOG_INFO, "gtk.server-routing",
             "SrvRouting [%s]: sound device skipped for newly created rig %s",
             dialog_profile, rig_uuid);
      }
   }
   if (reveal_card) {
      g_idle_add(audio_reveal_staged_card, reveal_card);
   }
}
static void audio_generator_configure(guint index) {
   if (!audio_loaded || !audio_editable || !audio_document ||
       index >= audio_document->capture_count) {
      return;
   }
   const rr_audio_route_capture_node_t *card = &audio_document->captures[index];
   rr_testgen_kind_t kind;
   rr_testgen_t generator;
   if (!rr_testgen_source_parse(card->name, &kind) ||
       !rr_testgen_init(&generator, kind, card->sample_rate_hz, card->channels)) {
      return;
   }
   char identity[sizeof(card->name)];
   g_strlcpy(identity, card->name, sizeof(identity));
   if (card->generator_configured) {
      const double *p = card->generator_params;
      if (!rr_testgen_configure(&generator, p[0], p[1], p[2], p[3], p[4])) {
         return;
      }
   }
   GtkWidget *top = gtk_widget_get_toplevel(audio_canvas);
   GtkWidget *dialog = gtk_dialog_new_with_buttons(rr_testgen_kind_label(kind),
      GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   GtkWidget *grid = gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid, TRUE, TRUE, 0);
   gchar *format = g_strdup_printf("%u Hz / %u channel(s) · explicit PCM output only",
                                    generator.rate, generator.channels);
   gtk_grid_attach(GTK_GRID(grid), gtk_label_new(format), 0, 0, 2, 1);
   g_free(format);
   const char *labels[] = {"Level (% amplitude)", "Frequency / start (Hz)",
                           "Second tone (Hz)", "Sweep end (Hz)", "Sweep duration (s)"};
   const double values[] = {generator.level * 100., generator.frequency,
      generator.secondary_frequency, generator.sweep_end, generator.sweep_seconds};
   const double frequency_max = floor(generator.rate * .45) - 1.;
   GtkWidget *spins[5];
   for (unsigned i = 0; i < G_N_ELEMENTS(spins); i++) {
      spins[i] = gtk_spin_button_new_with_range(i == 0 ? 0. : i == 4 ? .1 : 1.,
                        i == 0 ? 100. : i == 4 ? 600. : frequency_max, i == 4 ? .1 : 1.);
      gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spins[i]), i == 4 || i == 0 ? 1 : 0);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[i]), values[i]);
      const bool visible = i == 0 ? kind != RR_TESTGEN_SILENCE :
         i == 1 ? kind == RR_TESTGEN_SINE || kind == RR_TESTGEN_TWO_TONE || kind == RR_TESTGEN_SWEEP :
         i == 2 ? kind == RR_TESTGEN_TWO_TONE : kind == RR_TESTGEN_SWEEP;
      GtkWidget *label = gtk_label_new(labels[i]);
      gtk_widget_set_halign(label, GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid), label, 0, i + 1, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), spins[i], 1, i + 1, 1, 1);
      gtk_widget_set_no_show_all(label, !visible);
      gtk_widget_set_no_show_all(spins[i], !visible);
   }
   if (kind == RR_TESTGEN_SILENCE) {
      gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Silence has no adjustable waveform parameters."), 0, 6, 2, 1);
   }
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT &&
       audio_loaded && audio_editable && audio_document) {
      double params[5];
      for (unsigned i = 0; i < G_N_ELEMENTS(params); i++) {
         params[i] = gtk_spin_button_get_value(GTK_SPIN_BUTTON(spins[i]));
      }
      params[0] /= 100.;
      if (rr_testgen_configure(&generator, params[0], params[1], params[2], params[3], params[4])) {
         /* The nested MDI loop can receive a graph refresh. Resolve the
          * original identity again rather than modifying a shifted index. */
         for (unsigned i = 0; i < audio_document->capture_count; i++) {
            rr_audio_route_capture_node_t *current = &audio_document->captures[i];
            if (strcmp(current->name, identity) || current->sample_rate_hz != generator.rate ||
                current->channels != generator.channels) {
               continue;
            }
            audio_history_capture();
            current->generator_configured = true;
            memcpy(current->generator_params, params, sizeof(params));
            audio_dirty = TRUE;
            audio_history_capture_named("Edit signal generator");
            audio_status_set("Generator properties staged; Apply to activate on the server.");
            gtk_widget_queue_draw(audio_canvas);
            break;
         }
      }
   }
   gtk_widget_destroy(dialog);
}
static void audio_card_configure(gint edit_index) {
   rr_testgen_kind_t kind;
   if (edit_index >= 0 && audio_document &&
       (unsigned)edit_index < audio_document->capture_count &&
       rr_testgen_source_parse(audio_document->captures[edit_index].name, &kind)) {
      audio_generator_configure((guint)edit_index);
      return;
   }
   audio_card_configure_for_rig(edit_index, NULL, 0);
}
/* A soundcard's capture half owns its graph placement, including
 * playback-only cards linked through sink_ref. A zero page is unusable. */
static guint audio_server_card_page(const rr_audio_route_document_t *doc, guint index) {
   if (!doc || index >= doc->capture_count) return 0;
   const rr_audio_route_capture_node_t *cap = &doc->captures[index];
   const char *physical_name = cap->name;
   if (!*physical_name && cap->sink_ref &&
       cap->sink_ref <= doc->sink_count)
      physical_name = doc->sinks[cap->sink_ref - 1u].name;
   if (!cap->virtual_slot && !*physical_name) return 0;
   gchar *id = cap->virtual_slot ?
      g_strdup_printf("virtual:rrserver-dsp%u", cap->virtual_slot - 1u) :
      g_strdup_printf("soundcard:%s", physical_name);
   guint page = rr_audio_route_page_of(doc, id);
   g_free(id);
   return page;
}
/* Snapshot precedes the rig catalog rows on the wire. Wait for both
 * rather than opening a modal chooser in the admin result callback. */
static gboolean audio_add_card_after_rig(gpointer unused) {
   (void)unused;
   if (strcmp(audio_add_card_profile, audio_profile) ||
       strcmp(audio_add_card_profile, selected()) ||
       (audio_add_card_owner[0] && strcmp(audio_add_card_owner, audio_owner)) ||
       g_get_monotonic_time() >= audio_add_card_deadline) {
      if (!strcmp(audio_add_card_profile, audio_profile)) {
         audio_status_set("Rig created; sound device chooser cancelled because the refreshed graph was unavailable.");
      }
      audio_add_card_timer = 0;
      audio_add_card_clear();
      return G_SOURCE_REMOVE;
   }
   if (!audio_loaded || audio_card_rig_index(audio_add_card_uuid) < 0) {
      return G_SOURCE_CONTINUE;
   }
   char uuid[64], capture_name[256], sink_name[256];
   g_strlcpy(uuid, audio_add_card_uuid, sizeof(uuid));
   const gint ci = audio_add_capture_choice, si = audio_add_sink_choice;
   const guint slot = audio_add_capture_slot;
   const guint rig_page = audio_add_card_page;
   g_strlcpy(capture_name, audio_add_capture_name, sizeof(capture_name));
   g_strlcpy(sink_name, audio_add_sink_name, sizeof(sink_name));
   audio_add_card_timer = 0;
   audio_add_card_clear();
   if (audio_dirty || !audio_editable || !audio_document) {
      audio_status_set("Rig saved without audio changes: the graph has pending edits.");
      return G_SOURCE_REMOVE;
   }
   /* Never assume an index still names the same device after a new server
    * revision; a mismatch means leave the rig unwired rather than guessing. */
   const gboolean valid =
      (ci < 0 || ((guint)ci < audio_document->capture_count &&
          audio_document->captures[ci].channels &&
          audio_document->captures[ci].virtual_slot == slot &&
          !strcmp(audio_document->captures[ci].name, capture_name))) &&
      (si < 0 || ((guint)si < audio_document->sink_count &&
          audio_document->sinks[si].channels &&
          !strcmp(audio_document->sinks[si].name, sink_name)));
   const gint ri = audio_card_rig_index(uuid);
   if (!valid || ri < 0) {
      audio_status_set("Rig created without audio cables: selected endpoints changed. Reselect them on the graph.");
      return G_SOURCE_REMOVE;
   }
   /* A soundcard on another server Routing page remains selectable. Its
    * cables pass through a real paired A/B trunk, never an invisible
    * page-crossing line. All selected cards must still exist in this graph. */
   const guint mic_page = ci >= 0 ?
      audio_server_card_page(audio_document, (guint)ci) : rig_page;
   const guint speaker_card = si >= 0 ?
      audio_card_index_for_sink((guint)si) : G_MAXUINT;
   const guint speaker_page = si >= 0 && speaker_card < audio_document->capture_count ?
      audio_server_card_page(audio_document, speaker_card) : rig_page;
   if (!rr_audio_route_page_valid(audio_document, rig_page) ||
       (ci >= 0 && !rr_audio_route_page_valid(audio_document, mic_page)) ||
       (si >= 0 && (speaker_card >= audio_document->capture_count ||
                    !rr_audio_route_page_valid(audio_document, speaker_page)))) {
      audio_status_set("Rig created without audio cables: selected server device page is invalid.");
      return G_SOURCE_REMOVE;
   }
   rr_audio_route_document_t *backup = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean was_dirty = audio_dirty;
   gboolean ok = TRUE;
   if (ci >= 0 && mic_page == rig_page) {
      const rr_audio_route_capture_node_t *cap = &audio_document->captures[ci];
      ok = audio_physical_capture_link((guint)ci, 0, (guint)ri, 0, TRUE);
      if (ok && cap->channels > 1)
         ok = audio_physical_capture_link((guint)ci, 1, (guint)ri, 1, TRUE);
   }
   if (ok && si >= 0 && speaker_page == rig_page) {
      const rr_audio_route_sink_node_t *sink = &audio_document->sinks[si];
      ok = audio_physical_sink_link((guint)ri, 0, (guint)si, 0, TRUE);
      if (ok && sink->channels > 1)
         ok = audio_physical_sink_link((guint)ri, 1, (guint)si, 1, TRUE);
   }
   if (ok && ((ci >= 0 && mic_page != rig_page) ||
              (si >= 0 && speaker_page != rig_page)))
      ok = audio_server_rig_trunks_stage((guint)ri,
         mic_page != rig_page ? ci : -1,
         speaker_page != rig_page ? si : -1, rig_page);
   if (ok) {
      char reason[256] = {0};
      gchar *serialized = rr_audio_route_document_format(audio_document);
      rr_audio_route_document_t *verified = serialized ?
         g_new0(rr_audio_route_document_t, 1) : NULL;
      ok = serialized && verified &&
         rr_audio_route_document_parse(serialized, verified, reason, sizeof(reason));
      g_free(verified);
      g_free(serialized);
      if (!ok && *reason)
         Log(LOG_WARN, "gtk.server-routing", "Rig audio staging rejected: %s", reason);
   }
   if (!ok) {
      *audio_document = *backup;
      audio_dirty = was_dirty;
      audio_status_set("Rig created, but audio/trunk validation failed; no audio edits were staged.");
      audio_size_canvas();
   } else {
      audio_status_set("Rig created. Explicit audio cables and any necessary A/B trunks staged; APPLY to activate.");
      audio_size_canvas();
      gtk_widget_queue_draw(audio_canvas);
   }
   g_free(backup);
   return G_SOURCE_REMOVE;
}
static void audio_card_edit_menu(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "capture-index")) - 1u;
   audio_card_configure((gint)index);
}
static void audio_remove_physical_capture(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "capture-index")) - 1u;
   if (!audio_editable || !audio_document || index >= audio_document->capture_count) {
      return;
   }
   if (audio_document->captures[index].sink_ref) {
      audio_card_drop_sink(audio_document->captures[index].sink_ref - 1);
   }
   for (unsigned e = 0; e < audio_document->capture_edge_count;) {
      rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[e];
      if (edge->capture_index == index) {
         memmove(edge, edge + 1, (--audio_document->capture_edge_count - e) * sizeof(*edge));
         continue;
      }
      if (edge->capture_index > index) {
         edge->capture_index--;
      }
      e++;
   }
   memmove(&audio_document->captures[index], &audio_document->captures[index + 1],
           (audio_document->capture_count - index - 1) * sizeof(audio_document->captures[0]));
   audio_document->capture_count--;
   audio_dirty = TRUE;
   audio_size_canvas();
}
static gboolean audio_trunk_bridges_port(const rr_audio_route_document_t *doc,
   const char *source, guint source_pin, const char *sink, guint sink_pin) {
   if (!doc || !source || !sink) return FALSE;
   for (guint i = 0; i < doc->trunk_count; i++) {
      const rr_audio_route_trunk_t *t = &doc->trunks[i];
      for (guint k = 0; k < t->circuits; k++) {
         const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
         if (!strcmp(ch->source, source) && !strcmp(ch->destination, sink) &&
             ch->source_pin == source_pin && ch->destination_pin == sink_pin)
            return TRUE;
      }
   }
   return FALSE;
}
static gboolean audio_trunk_bridges(const rr_audio_route_document_t *doc, const char *source, const char *sink) {
   if (!doc || !source || !sink) {
      return FALSE;
   }
   for (unsigned i = 0; i < doc->trunk_count; i++) {
      const rr_audio_route_trunk_t *t = &doc->trunks[i];
      for (unsigned k = 0; k < t->circuits; k++) {
         const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
         if (ch->source[0] && ch->destination[0] && !strcmp(ch->source, source) && !strcmp(ch->destination, sink)) {
            return TRUE;
         }
      }
   }
   return FALSE;
}
/* Atomic selected-block move. Ordinary connections are page-local; a trunk
 * crosses pages via its paired endpoints, never via a dangling direct cable.
 * Selection is evaluated as one transaction, not block-by-block. */
static gboolean audio_page_move_group_ids(const char *id, unsigned page, GPtrArray *ids) {
   if (!audio_document || !audio_editable || !id || !rr_audio_route_page_valid(audio_document, page)) {
      return FALSE;
   }
   server_audio_view_t view;
   server_audio_view_build(&view);
   guint clicked = view.count;
   for (guint i = 0; i < view.count; i++) {
      if (view.ids[i] && !strcmp(view.ids[i], id)) {
         clicked = i;
         break;
      }
   }
   if (clicked == view.count) {
      server_audio_view_clear(&view);
      return FALSE;
   }
   gboolean *moving = g_new0(gboolean, MAX(1u, view.count));
   gboolean group = clicked < G_N_ELEMENTS(audio_selected_nodes) && audio_selected_nodes[clicked];
   guint found = 0;
   for (guint i = 0; i < view.count; i++) {
      moving[i] = ids ? (view.ids[i] && g_ptr_array_find_with_equal_func(ids, view.ids[i], g_str_equal, NULL)) :
         (i == clicked || (group && i < G_N_ELEMENTS(audio_selected_nodes) && audio_selected_nodes[i]));
      found += moving[i] ? 1u : 0u;
   }
   if (ids && found != ids->len) {
      audio_status_set("Selection changed while creating the page; no blocks moved.");
      g_free(moving);
      server_audio_view_clear(&view);
      return FALSE;
   }
   const char *missing = NULL;
   /* Validate the FINAL page of every affected physical connection. A
    * temporary incomplete group must never mutate the document. */
   for (guint e = 0; e < view.edge_count; e++) {
      const rr_gtk_graph_edge_t *wire = &view.edges[e];
      if (wire->trunk_pair || wire->from >= view.count || wire->to >= view.count || (!moving[wire->from] && !moving[wire->to])) {
         continue;
      }
      /* Internal read-only links between a rig's built-in processing
       * stages are runtime topology, not user-authored patch cables.
       * They must not prevent moving an explicitly selected group. */
      const guint fixed=audio_rigs ? audio_rigs->len*SB_COUNT : 0;
      if (wire->from<fixed && wire->to<fixed &&
          wire->from/SB_COUNT==wire->to/SB_COUNT &&
          !audio_link_supported(wire->from%SB_COUNT,wire->to%SB_COUNT))
         continue;
      /* A fully connected trunk makes the engine's direct route
       * logically continuous, but its visible physical cables end at
       * A and B. Do not treat that engine edge as cross-page wiring. */
      if (wire->from < audio_trunk_base() && wire->to < audio_trunk_base() && audio_trunk_bridges(audio_document, view.ids[wire->from], view.ids[wire->to])) {
         continue;
      }
      guint ends[2] = {wire->from, wire->to};
      unsigned final_page[2] = {0, 0};
      for (unsigned k = 0; k < 2; k++) {
         guint n = ends[k];
         if (moving[n]) {
            final_page[k] = page;
         } else if (audio_tone_index(n, NULL)) {
            final_page[k] = rr_audio_route_page_of(audio_document, view.ids[n]);
         } else if (n >= audio_trunk_base()) {
            guint relative = n - audio_trunk_base();
            guint ti = relative / 2u, side = relative % 2u;
            if (ti < audio_document->trunk_count) {
               final_page[k] = audio_document->trunks[ti].page[side];
            }
         } else if (view.ids[n]) {
            final_page[k] = rr_audio_route_page_of(audio_document, view.ids[n]);
         }
      }
      if (final_page[0] != final_page[1] || !final_page[0]) {
         guint stranded = moving[wire->from] ? wire->to : wire->from;
         missing = view.ids[stranded];
         break;
      }
   }
   if (missing) {
      GtkWidget *top = audio_canvas ? gtk_widget_get_toplevel(audio_canvas) : NULL;
      GtkWidget *dialog = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "Select all connected blocks before sending to another page");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                                               "The connected block '%s' would be left behind. Select it and "
                                               "all other blocks connected to the moving selection, then use "
                                               "Send to Page again. Ordinary dragging is unaffected.",
                                               missing ? missing : "(unknown)");
      rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
      gtk_widget_destroy(dialog);
      gchar *warning = g_strdup_printf(
         "Page move blocked (draft unchanged): connected block '%s' was not selected.",
         missing);
      audio_status_set(warning);
      audio_history_warn_current(warning);
      g_free(warning);
      g_free(moving);
      server_audio_view_clear(&view);
      return FALSE;
   }
   rr_audio_route_document_t *staged = g_memdup2(audio_document, sizeof(*audio_document));
   gboolean ok = TRUE;
   gchar *move_error = NULL;
   for (guint i = 0; i < view.count && ok; i++) {
      if (!moving[i] || !view.ids[i]) {
         continue;
      }
      if (audio_tone_index(i, NULL)) {
         ok = rr_audio_route_page_move(staged, view.ids[i], page);
      } else if (i >= audio_trunk_base() &&
                 i < audio_trunk_base() + staged->trunk_count * 2u) {
         guint relative = i - audio_trunk_base();
         guint ti = relative / 2u, side = relative % 2u;
         staged->trunks[ti].page[side] = page;
      } else {
         /* GPIO blocks have ordinary page-placement metadata in the PCM
          * document; they are NOT trunk endpoints. Their GPIO settings
          * and wires continue to belong to the separate GPIO provider. */
         ok = rr_audio_route_page_move(staged, view.ids[i], page);
      }
   }
   if (ok) {
      /* Validate the complete staged document, not just visible cable
       * endpoints. A failed cross-page move must never reach APPLY. */
      char reason[256] = "";
      char *snapshot = rr_audio_route_document_format(staged);
      rr_audio_route_document_t *verified = g_new0(rr_audio_route_document_t, 1);
      ok = snapshot && verified &&
           rr_audio_route_document_parse(snapshot, verified, reason, sizeof(reason));
      if (!ok) {
         move_error = g_strdup_printf("Page move rejected (draft unchanged): %s",
                                      reason[0] ? reason : "invalid staged PCM graph");
      }
      g_free(verified);
      g_free(snapshot);
   }
   if (!ok) {
      const char *message = move_error ? move_error :
         "Page move blocked: a block could not be placed. Draft unchanged.";
      audio_status_set(message);
      audio_history_warn_current(message);
   }
   g_free(move_error);
   if (ok) {
      memcpy(audio_document, staged, sizeof(*staged));
      audio_dirty = TRUE;
      memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
      /* A whole selected-group move is one atomic undo entry with its
       * destination and actual moved block IDs for fault isolation. */
      const char *page_title = NULL;
      for (unsigned p = 0; p < audio_document->page_count; ++p)
         if (audio_document->pages[p].id == page) {
            page_title = audio_document->pages[p].title;
            break;
         }
      GString *operation = g_string_new(NULL);
      g_string_append_printf(operation, "Send to Page %u (%s): ", page,
                             page_title ? page_title : "unnamed");
      guint moved_count = 0;
      for (guint i = 0; i < view.count; ++i) {
         if (!moving[i] || !view.ids[i]) continue;
         if (moved_count < 4) {
            if (moved_count) g_string_append(operation, ", ");
            g_string_append(operation, view.ids[i]);
         }
         moved_count++;
      }
      if (moved_count > 4)
         g_string_append_printf(operation, " (+%u more)", moved_count - 4);
      audio_history_capture_named(operation->str);
      g_string_free(operation, TRUE);
      audio_size_canvas();
      if (audio_status) {
         audio_status_set( "Connected selection moved together. Applying automatically.");
      }
   }
   g_free(staged);
   g_free(moving);
   server_audio_view_clear(&view);
   return ok;
}
static gboolean audio_page_move_group(const char *id, unsigned page) {
   return audio_page_move_group_ids(id, page, NULL);
}
static void audio_page_move_new_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *id = g_object_get_data(G_OBJECT(item), "rrui-page-target");
   if (!id || !audio_document || !audio_editable || *audio_pending_kind)
      return;
   server_audio_view_t view;
   server_audio_view_build(&view);
   GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
   for (guint i = 0; i < view.count; i++) {
      if (!view.ids[i] || strcmp(view.ids[i], id)) continue;
      g_ptr_array_add(ids, g_strdup(id));
      if (i < G_N_ELEMENTS(audio_selected_nodes) && audio_selected_nodes[i])
         for (guint j = 0; j < view.count && j < G_N_ELEMENTS(audio_selected_nodes); j++)
            if (j != i && audio_selected_nodes[j] && view.ids[j])
               g_ptr_array_add(ids, g_strdup(view.ids[j]));
      break;
   }
   server_audio_view_clear(&view);
   if (ids->len)
      audio_page_edit_for(NULL, GINT_TO_POINTER(1), 0, FALSE, FALSE, ids);
   g_ptr_array_unref(ids);
}
static void audio_page_new_menu_item(GtkWidget *head, const char *id) {
   if (!head || !id || !*id) return;
   GtkWidget *sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(head));
   gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
   GtkWidget *entry = gtk_menu_item_new_with_label("New Page...");
   g_object_set_data_full(G_OBJECT(entry), "rrui-page-target", g_strdup(id), g_free);
   gtk_widget_set_sensitive(entry, audio_editable && !*audio_pending_kind);
   g_signal_connect(entry, "activate", G_CALLBACK(audio_page_move_new_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(sub), entry);
   gtk_widget_set_sensitive(head, TRUE);
}
static void audio_page_move_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const char *id = g_object_get_data(G_OBJECT(item), "rrui-page-target");
   unsigned page = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rrui-page"));
   (void)audio_page_move_group(id, page);
}
typedef struct { gchar *profile,*id; } server_inspect_target_t;
static void server_inspect_target_free(gpointer ptr) {
   server_inspect_target_t *target=ptr;
   if(!target) return;
   g_free(target->profile);g_free(target->id);g_free(target);
}
static void server_inspect_in_explorer(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   server_inspect_target_t *target=g_object_get_data(G_OBJECT(item),"server-inspect-target");
   if(target && target->id)
      (void)gtk_resources_focus_block(target->profile,target->id);
}
static void server_inspect_in_script_console(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   server_inspect_target_t *target=g_object_get_data(G_OBJECT(item),"server-inspect-target");
   if(target && target->id)
      gtk_scripts_debug_open_context(target->profile,target->id);
}
static void server_inspect_menu_item(GtkWidget *menu,const char *label,
                                     const char *id,GCallback callback) {
   GtkWidget *entry=gtk_menu_item_new_with_label(label);
   server_inspect_target_t *target=g_new0(server_inspect_target_t,1);
   target->profile=g_strdup(selected());
   target->id=g_strdup(id);
   g_object_set_data_full(G_OBJECT(entry),"server-inspect-target",
      target,server_inspect_target_free);
   g_signal_connect(entry,"activate",callback,NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),entry);
}
static void audio_page_menu_append(GtkWidget *menu, const char *id) {
   if (!menu || !id) return;
   rig_visual_menu(menu,id);
   GtkWidget *inspect_menu = gtk_menu_new();
   server_inspect_menu_item(inspect_menu,"Inspect in Explorer",id,
      G_CALLBACK(server_inspect_in_explorer));
   server_inspect_menu_item(inspect_menu,"Inspect in Script Console",id,
      G_CALLBACK(server_inspect_in_script_console));
   GtkWidget *inspect = gtk_menu_item_new_with_label("Inspect");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(inspect), inspect_menu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), inspect);
   if (!audio_document) return;
   const size_t count = audio_document->page_count;
   rrui_gtk_patch_page_item_t *pages =
      g_new0(rrui_gtk_patch_page_item_t,count);
   for (size_t i = 0; i < count; i++) {
      const rr_audio_route_page_t *p = &audio_document->pages[i];
      pages[i] = (rrui_gtk_patch_page_item_t){
         .id=p->id,.name=p->title,.description=NULL
      };
   }
   GtkWidget *head = rrui_gtk_patch_send_to_page_menu(menu,pages,count,
      rr_audio_route_page_of(audio_document,id),id,NULL,
      G_CALLBACK(audio_page_move_action),NULL);
   audio_page_new_menu_item(head, id);
   g_free(pages);
}
/* Retry an already-wired, available device using the ordinary revisioned
 * server Apply path. Never create a card, invent connections, or key TX. */
static gboolean audio_card_can_activate(guint index) {
   if (!audio_editable || !audio_loaded || !audio_document ||
       index >= audio_document->capture_count) return FALSE;
   const rr_audio_route_capture_node_t *card=&audio_document->captures[index];
   if (card->virtual_slot) return FALSE;
   gboolean wired=FALSE;
   for (guint i=0;i<audio_document->capture_edge_count;i++)
      if (audio_document->capture_edges[i].capture_index==index) wired=TRUE;
   if (card->sink_ref)
      for (guint i=0;i<audio_document->sink_edge_count;i++)
         if (audio_document->sink_edges[i].sink_index+1u==card->sink_ref) wired=TRUE;
   if (!wired) return FALSE;
   if (card->channels && !audio_card_endpoint_in_inventory(card->name,TRUE))
      return FALSE;
   if (card->sink_ref && card->sink_ref<=audio_document->sink_count &&
       !audio_card_endpoint_in_inventory(audio_document->sinks[card->sink_ref-1u].name,FALSE))
      return FALSE;
   return TRUE;
}
static void audio_card_activate_menu(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   guint value=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"capture-index"));
   if (!value || !audio_card_can_activate(value-1u)) {
      audio_status_set("Cannot activate: card is unavailable, unwired, or server routing is read-only.");
      Log(LOG_WARN,"gtk.server-routing","Sound card activation rejected: capture index %u not eligible",value);
      return;
   }
   if (audio_dirty) {
      audio_status_set("Unsaved routing edits exist; use APPLY to activate the edited graph.");
      return;
   }
   Log(LOG_INFO,"gtk.server-routing","Retrying sound card %u activation through ordinary server graph Apply",value);
   audio_status_set("Retrying sound card activation using saved routing; awaiting server result.");
   audio_dirty=TRUE;
   audio_save(NULL,NULL);
}
static void audio_physical_capture_menu(GdkEventButton *event, guint index) {
   GtkWidget *menu = gtk_menu_new();
   gchar *property_id=g_strdup_printf("capture.%u",index);
   audio_graph_properties_append(menu,property_id);
   g_free(property_id);
   const gboolean exported = audio_document && index < audio_document->capture_count &&
                               audio_document->captures[index].virtual_slot != 0;
   server_audio_view_t view;
   server_audio_view_build(&view);
   guint node=audio_capture_base()+index;
   gboolean inactive=node<view.count &&
      (view.nodes[node].stale || view.nodes[node].failed);
   if (inactive && audio_card_can_activate(index)) {
      GtkWidget *activate=gtk_menu_item_new_with_label("Activate block");
      g_object_set_data(G_OBJECT(activate),"capture-index",GUINT_TO_POINTER(index+1u));
      g_signal_connect(activate,"activate",G_CALLBACK(audio_card_activate_menu),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),activate);
   }
   rr_testgen_kind_t kind;
   const gboolean generator = audio_document && index < audio_document->capture_count &&
      rr_testgen_source_parse(audio_document->captures[index].name, &kind);
   if (!exported) {
      GtkWidget *configure = gtk_menu_item_new_with_label(generator ? "Generator Properties" : "Configure physical microphone / speaker");
      gtk_widget_set_sensitive(configure, audio_editable);
      g_object_set_data(G_OBJECT(configure), "capture-index", GUINT_TO_POINTER(index + 1u));
      g_signal_connect(configure, "activate", G_CALLBACK(audio_card_edit_menu), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), configure);
   }
   GtkWidget *remove = gtk_menu_item_new_with_label(generator ? "Delete block" :
      exported ? "Remove virtual sound device" : "Remove physical sound device");
   gtk_widget_set_sensitive(remove, audio_editable);
   g_object_set_data(G_OBJECT(remove), "capture-index", GUINT_TO_POINTER(index + 1u));
   g_signal_connect(remove, "activate", G_CALLBACK(audio_remove_physical_capture), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), remove);
   if (node < view.count) {
      audio_page_menu_append(menu, view.ids[node]);
   }
   server_audio_view_clear(&view);
   audio_append_wire_actions(menu, audio_capture_base() + index);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
static gboolean audio_physical_capture_link(guint capture_index, guint source_channel, guint rig_index, guint target_channel, gboolean enabled) {
   if (!audio_editable || !audio_document || !audio_rigs || capture_index >= audio_document->capture_count ||
       source_channel >= audio_document->captures[capture_index].channels || rig_index >= audio_rigs->len || target_channel >= 2) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
   for (unsigned i = 0; i < audio_document->capture_edge_count; i++) {
      rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[i];
      if (edge->capture_index == capture_index && edge->source_channel == source_channel && edge->target_channel == target_channel &&
          !g_ascii_strcasecmp(edge->rig_uuid, rig->id)) {
         if (enabled) {
            return TRUE;
         }
         memmove(edge, edge + 1, (--audio_document->capture_edge_count - i) * sizeof(*edge));
         audio_dirty = TRUE;
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
   }
   if (!enabled) {
      return TRUE;
   }
   if (audio_document->capture_edge_count >= RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES) {
      return FALSE;
   }
   rr_audio_route_capture_edge_t *edge = &audio_document->capture_edges[audio_document->capture_edge_count++];
   memset(edge, 0, sizeof(*edge));
   edge->capture_index = capture_index;
   edge->source_channel = source_channel;
   edge->target_channel = target_channel;
   edge->gain_percent = 100;
   g_strlcpy(edge->rig_uuid, rig->id, sizeof(edge->rig_uuid));
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
static gboolean audio_physical_sink_link(guint rig_index, guint source_channel, guint sink_index, guint sink_channel, gboolean enabled) {
   if (!audio_editable || !audio_document || !audio_rigs || rig_index >= audio_rigs->len || sink_index >= audio_document->sink_count || source_channel >= 2 ||
       sink_channel >= audio_document->sinks[sink_index].channels) {
      return FALSE;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
   for (unsigned i = 0; i < audio_document->sink_edge_count; i++) {
      rr_audio_route_sink_edge_t *edge = &audio_document->sink_edges[i];
      if (!g_ascii_strcasecmp(edge->rig_uuid, rig->id) && edge->source_channel == source_channel && edge->sink_index == sink_index &&
          edge->sink_channel == sink_channel) {
         if (enabled) {
            return TRUE;
         }
         memmove(edge, edge + 1, (--audio_document->sink_edge_count - i) * sizeof(*edge));
         audio_dirty = TRUE;
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
   }
   if (!enabled) {
      return TRUE;
   }
   if (audio_document->sink_edge_count >= RR_AUDIO_ROUTE_MAX_SINK_EDGES) {
      return FALSE;
   }
   rr_audio_route_sink_edge_t *edge = &audio_document->sink_edges[audio_document->sink_edge_count++];
   memset(edge, 0, sizeof(*edge));
   g_strlcpy(edge->rig_uuid, rig->id, sizeof(edge->rig_uuid));
   edge->source_channel = source_channel;
   edge->sink_index = sink_index;
   edge->sink_channel = sink_channel;
   edge->gain_percent = 100;
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
typedef struct {
   GtkWidget *type, *device, *model, *baud, *tx, *vfos;
   GtkWidget *name, *reconnect, *state_interval, *hamlib_timeout, *flrig_timeout, *flrig_ptt_max;
   GtkWidget *audio_rate, *rx_independent, *audio_per_vfo;
   GtkWidget *record_rx, *record_tx;
   GtkWidget *room_key, *room_key_clear;
   GtkWidget *tci_listen_url,*tci_listen_cert,*tci_listen_key;
   GtkWidget *tci_ca_file,*tci_pin_sha256,*tci_insecure_remote;
   GtkWidget *tci_audio_channels,*tci_tx_resample;
   GtkWidget *tci_audio_enabled,*tci_iq_enabled,*tci_iq_rate,*tci_waterfall_fps;
} server_backend_form_t;
static void backend_form_type_changed(GtkComboBox *combo, gpointer user) {
   server_backend_form_t *f = user;
   const char *type = gtk_combo_box_get_active_id(combo);
   gboolean hardware = type && strcmp(type, "internal");
   gboolean hamlib = type && (!strcmp(type, "hamlib") || !strcmp(type, "hamlib-legacy"));
   gboolean flrig = type && !strcmp(type, "flrig");
   gboolean tci = type && !strcmp(type, "tci");
   gboolean sbitx = type && !strcmp(type, "sbitx");
   gtk_widget_set_sensitive(f->device, hardware && !sbitx);
   gtk_widget_set_sensitive(f->model, hardware && !flrig && !tci && !sbitx);
   gtk_widget_set_sensitive(f->baud, hardware && !sbitx);
   gtk_widget_set_sensitive(f->tx, hamlib || flrig || tci || sbitx);
   gtk_button_set_label(GTK_BUTTON(f->tx), sbitx ? "Enable TX" : "Permit backend TX");
   if(tci && !g_object_get_data(G_OBJECT(f->tx),"tci-seen")) {
      g_object_set_data(G_OBJECT(f->tx),"tci-seen",GINT_TO_POINTER(1));
      if(!g_object_get_data(G_OBJECT(f->tx),"tci-existing")) 
         gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(f->tx),TRUE);
   }


   gtk_widget_set_sensitive(f->flrig_timeout, flrig);
   gtk_widget_set_sensitive(f->flrig_ptt_max, TRUE);
   GtkWidget *flrig_label = gtk_grid_get_child_at(GTK_GRID(gtk_widget_get_parent(f->flrig_timeout)), 0, 11);
   if (GTK_IS_LABEL(flrig_label)) gtk_widget_set_visible(flrig_label, flrig);
   gtk_widget_set_visible(f->flrig_timeout, flrig);
   gtk_widget_set_visible(f->flrig_ptt_max, TRUE);
   GtkWidget *watchdog_label = gtk_grid_get_child_at(GTK_GRID(gtk_widget_get_parent(f->flrig_ptt_max)), 0, 19);
   if (GTK_IS_LABEL(watchdog_label)) gtk_widget_set_visible(watchdog_label, TRUE);
   /* Switching CAT providers must never silently opt into TX.
    * The operator may enable it explicitly after validating the rig. */
   gtk_entry_set_placeholder_text(GTK_ENTRY(f->device), tci ? "ws://127.0.0.1:50001 or wss://radio.example" : flrig ? "127.0.0.1 (flrig host)" : "/dev/ttyUSB0");
   gtk_entry_set_placeholder_text(GTK_ENTRY(f->model), hamlib                           ? "Hamlib model number (FT-891: 1036)"
                                                       : type && !strcmp(type, "yaesu") ? "FT-891 or FT-991A"
                                                                                        : "Not required for flrig");
   GtkWidget *baud_label = gtk_grid_get_child_at(GTK_GRID(gtk_widget_get_parent(f->baud)), 0, 4);
   if (GTK_IS_LABEL(baud_label))
      gtk_label_set_text(GTK_LABEL(baud_label), tci ? "TCI receiver (0-7)" : flrig ? "XML-RPC port" : "Baud");
   GtkWidget *endpoint_label = gtk_grid_get_child_at(GTK_GRID(gtk_widget_get_parent(f->device)), 0, 2);
   if (GTK_IS_LABEL(endpoint_label))
      gtk_label_set_text(GTK_LABEL(endpoint_label), tci ? "TCI WebSocket URL" : flrig ? "flrig hostname / IP" : "CAT device / endpoint");
   if (tci) {
      GtkWidget *port=gtk_bin_get_child(GTK_BIN(f->baud));
      if(GTK_IS_ENTRY(port) && !strcmp(gtk_entry_get_text(GTK_ENTRY(port)),"38400"))
         gtk_entry_set_text(GTK_ENTRY(port),"0");
      if(!strcmp(gtk_entry_get_text(GTK_ENTRY(f->device)),"/dev/ttyUSB0"))
         gtk_entry_set_text(GTK_ENTRY(f->device),"ws://127.0.0.1:50001");
   }
   if (flrig) {
      GtkWidget *port = gtk_bin_get_child(GTK_BIN(f->baud));
      const char *current_port = GTK_IS_ENTRY(port) ? gtk_entry_get_text(GTK_ENTRY(port)) : "";
      if (!strcmp(current_port, "38400") && GTK_IS_ENTRY(port))
         gtk_entry_set_text(GTK_ENTRY(port), "12345");
      const char *endpoint = gtk_entry_get_text(GTK_ENTRY(f->device));
      if (!strcmp(endpoint, "/dev/ttyUSB0"))
         gtk_entry_set_text(GTK_ENTRY(f->device), "127.0.0.1");
   }
}
static GtkWidget *backend_form_row(GtkWidget *grid, int n, const char *label, GtkWidget *widget) {
   GtkWidget *caption = gtk_label_new(label);
   gtk_widget_set_halign(caption, GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid), caption, 0, n, 1, 1);
   gtk_grid_attach(GTK_GRID(grid), widget, 1, n, 1, 1);
   gtk_widget_set_hexpand(widget, TRUE);
   return widget;
}
static GtkWidget *backend_recording_choice(GtkWidget *grid, int row, const char *label,
                                            const char *policy) {
   GtkWidget *choice = backend_form_row(grid, row, label, gtk_combo_box_text_new());
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice), "inherit", "Server default");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice), "true", "Enabled");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice), "false", "Disabled");
   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(choice), policy)) {
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(choice), "inherit");
   }
   gtk_widget_set_tooltip_text(choice, "Automatic server recording for this rig only; does not change PTT, accounting, or explicit graph recorder blocks.");
   return choice;
}

static void audio_backend_dialog(const rr_server_audio_rig_view_t *existing) {
   /* New backends extend the graph on its existing page and bump the
    * server revision. Preserve staged changes until explicitly applied. */
   if (*audio_pending_kind || audio_add_card_timer) {
      audio_status_set("Wait for the current rig or routing request to finish before editing another rig.");
      return;
   }
   if (!existing && audio_dirty) {
      if (audio_status)
         audio_status_set( "APPLY before adding a rig so your staged cables are preserved.");
      return;
   }
   if (!audio_loaded || !audio_editable || !*audio_profile) {
      if (audio_status)
         audio_status_set(
                            !audio_loaded ? "Load SrvRouting with Refresh before creating or editing a rig."
                            : !audio_editable ? "Rig creation requires owner or superadmin permission."
                                              : "Select a connected rrserver and Refresh before creating a rig.");
      return;
   }
   if (!audio_persistent && !existing) {
      if (audio_status) {
         audio_status_set( "Adding new rig backends requires persistent configuration. "
                                                     "File-only mode permits temporary edits to an existing Hamlib worker.");
      }
      return;
   }
   GtkWidget *dialog = gtk_dialog_new_with_buttons(existing ? "Rig Backend Properties" : "Add server rig backend", NULL, GTK_DIALOG_MODAL, "_Cancel",
                                                   GTK_RESPONSE_CANCEL, "_Configure Server Audio Devices…", GTK_RESPONSE_HELP, "_Test Connection", GTK_RESPONSE_APPLY, "_Save", GTK_RESPONSE_ACCEPT, NULL);
   if (existing)
      gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_HELP, FALSE);
   gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_APPLY, existing != NULL);
   gtk_widget_set_tooltip_text(gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_APPLY),
      "Probe the currently saved backend endpoint without changing PTT or unsaved properties.");
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *notice = gtk_label_new(existing ? "This server reloads only the selected rig's backend worker, type, and VFOs. "
                                          "Existing audio connections and other rigs keep running; TX stays disabled until the replacement is ready."
                                        : "A new rig is created on the selected server immediately, including its backend, VFOs, "
                                          "room, and an editable RX/TX/PTT chain on the existing routing page. Select existing DSP input/output endpoints below or leave them disconnected. Existing rigs keep running.");
   gtk_label_set_line_wrap(GTK_LABEL(notice), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(notice), 56);
   rr_gtk_status_watch(notice,"gtk.srvrouting.backend",LOG_INFO);
   gtk_box_pack_start(GTK_BOX(area), notice, FALSE, FALSE, 6);
   if (existing) {
      char live[512];
      g_snprintf(live, sizeof(live),
          "Physical sound-card status from rrserver (last Refresh): capture %s, playback %s. "
          "Opening means the worker exists but the ALSA/Pulse device is not ready yet.",
          existing->capture_runtime, existing->playback_runtime);
      GtkWidget *health = gtk_label_new(live);
      if (!strcmp(existing->backend_type, "flrig")) {
         gchar *cat = g_strdup_printf(
            "flrig CAT: %s | Version: %s | Last XML-RPC response (Unix): %s%s%s",
            existing->backend_connection,
            *existing->backend_version ? existing->backend_version : "not yet reported",
            *existing->backend_last_reply ? existing->backend_last_reply : "0",
            *existing->backend_last_error ? " | Error: " : "",
            existing->backend_last_error);
         GtkWidget *cat_label = gtk_label_new(cat);
         gtk_label_set_line_wrap(GTK_LABEL(cat_label), TRUE);
         gtk_label_set_line_wrap_mode(GTK_LABEL(cat_label), PANGO_WRAP_WORD_CHAR);
         gtk_label_set_max_width_chars(GTK_LABEL(cat_label), 56);
         gtk_label_set_xalign(GTK_LABEL(cat_label), 0);
         gtk_box_pack_start(GTK_BOX(area), cat_label, FALSE, FALSE, 6);
         g_free(cat);
      }
      gtk_label_set_line_wrap(GTK_LABEL(health), TRUE);
      gtk_label_set_max_width_chars(GTK_LABEL(health), 56);
      gtk_label_set_xalign(GTK_LABEL(health), 0);
      gtk_box_pack_start(GTK_BOX(area), health, FALSE, FALSE, 6);
   }
   GtkWidget *reuse_mic = NULL, *reuse_speaker = NULL;
   if (!existing) {
      /* audio_document is the selected Remote editor's rrserver graph.
       * The local client device inventory is never read for these choices.
       * No new sound device or dspN is created by rig provisioning. */
      gchar *server_caption = g_strdup_printf("Existing audio blocks on SERVER %s",
         *audio_profile ? audio_profile : "(not connected)");
      GtkWidget *server_title = gtk_label_new(server_caption);
      gtk_widget_set_halign(server_title, GTK_ALIGN_START);
      gtk_box_pack_start(GTK_BOX(area), server_title, FALSE, FALSE, 2);
      g_free(server_caption);
      GtkWidget *audio_grid = gtk_grid_new();
      gtk_grid_set_row_spacing(GTK_GRID(audio_grid), 5);
      gtk_grid_set_column_spacing(GTK_GRID(audio_grid), 8);
      gtk_box_pack_start(GTK_BOX(area), audio_grid, FALSE, FALSE, 6);
      reuse_mic = gtk_combo_box_text_new();
      reuse_speaker = gtk_combo_box_text_new();
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(reuse_mic), "none", "Unconnected");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(reuse_speaker), "none", "Unconnected");
      for (guint i = 0; audio_document && i < audio_document->capture_count; i++) {
         const rr_audio_route_capture_node_t *cap = &audio_document->captures[i];
         if (!cap->channels) continue;
         gchar id[24], label[384], name[64];
         g_snprintf(id, sizeof(id), "%u", i);
         if (cap->virtual_slot)
            g_snprintf(name, sizeof(name), "rrserver.dsp%u", cap->virtual_slot - 1);
         else
            g_snprintf(name, sizeof(name), "Server soundcard %u", i + 1);
         g_snprintf(label, sizeof(label), "%s / %s (%u ch, Page %u)",
                    name, cap->name[0] ? cap->name : "virtual capture",
                    cap->channels, audio_server_card_page(audio_document, i));
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(reuse_mic), id, label);
      }
      for (guint i = 0; audio_document && i < audio_document->sink_count; i++) {
         const rr_audio_route_sink_node_t *sink = &audio_document->sinks[i];
         if (!sink->channels || !sink->name[0]) continue;
         const guint speaker_card = audio_card_index_for_sink(i);
         if (speaker_card >= audio_document->capture_count) continue;
         gchar id[24], label[384], name[64];
         g_snprintf(id, sizeof(id), "%u", i);
         g_snprintf(name, sizeof(name), "Server speaker %u", i + 1);
         for (guint j = 0; j < audio_document->capture_count; j++) {
            const rr_audio_route_capture_node_t *cap = &audio_document->captures[j];
            if (cap->sink_ref == i + 1 && cap->virtual_slot) {
               g_snprintf(name, sizeof(name), "rrserver.dsp%u", cap->virtual_slot - 1);
               break;
            }
         }
         g_snprintf(label, sizeof(label), "%s / %s (%u ch, Page %u)", name, sink->name,
                    sink->channels, audio_server_card_page(audio_document, speaker_card));
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(reuse_speaker), id, label);
      }
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(reuse_mic), "none");
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(reuse_speaker), "none");
      gtk_grid_attach(GTK_GRID(audio_grid), gtk_label_new("SERVER mic / rig RX capture"), 0, 0, 1, 1);
      gtk_grid_attach(GTK_GRID(audio_grid), reuse_mic, 1, 0, 1, 1);
      gtk_grid_attach(GTK_GRID(audio_grid), gtk_label_new("SERVER speaker / rig TX playback"), 0, 1, 1, 1);
      gtk_grid_attach(GTK_GRID(audio_grid), reuse_speaker, 1, 1, 1, 1);
      gtk_widget_set_hexpand(reuse_mic, TRUE);
      gtk_widget_set_hexpand(reuse_speaker, TRUE);
      GtkWidget *audio_help = gtk_label_new(
         "Only existing audio blocks from this SERVER are offered, including other Routing pages. "
         "Cross-page sound links use explicit A/B trunks; local/client devices are never choices. "
         "For new server devices, use Remote > Add > Sound Device, then reopen Add Rig. "
         "APPLY activates the staged graph.");
      gtk_label_set_line_wrap(GTK_LABEL(audio_help), TRUE);
      gtk_label_set_max_width_chars(GTK_LABEL(audio_help), 56);
      gtk_box_pack_start(GTK_BOX(area), audio_help, FALSE, FALSE, 4);
   }
   GtkWidget *grid = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
   gtk_box_pack_start(GTK_BOX(area), grid, FALSE, FALSE, 6);
   GtkWidget *alias = backend_form_row(grid, 0, "Rig alias", gtk_entry_new());
   char new_alias[32] = "rig1";
   if (!existing) {
      for (unsigned serial = 1; serial < 1000; serial++) {
         g_snprintf(new_alias, sizeof(new_alias), "rig%u", serial);
         gboolean used = FALSE;
         for (guint i = 0; audio_rigs && i < audio_rigs->len; i++) {
            const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
            if (!g_strcmp0(rig->alias, new_alias)) {
               used = TRUE;
               break;
            }
         }
         if (!used) break;
      }
   }
   gtk_entry_set_text(GTK_ENTRY(alias), existing ? existing->alias : new_alias);
   gtk_widget_set_sensitive(alias, !existing);
   server_backend_form_t form = {0};
   form.type = backend_form_row(grid, 1, "Backend", gtk_combo_box_text_new());
   const char *types[] = {"internal", "hamlib", "hamlib-legacy", "yaesu", "sbitx", "flrig", "tci"};
   for (guint i = 0; i < G_N_ELEMENTS(types); i++) {
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.type), types[i], types[i]);
   }
   const char *current = existing ? existing->backend_type : "internal";
   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.type), current)) {
      gtk_combo_box_set_active(GTK_COMBO_BOX(form.type), 0);
   }
   form.device = backend_form_row(grid, 2, "CAT device / endpoint", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.device), existing ? existing->backend_device : "/dev/ttyUSB0");
   form.model = backend_form_row(grid, 3, "Model", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.model), existing ? existing->backend_model : "1036");
   form.baud = backend_form_row(grid, 4, "Baud", gtk_combo_box_text_new_with_entry());
   const char *rates[] = {"4800", "9600", "19200", "38400", "57600", "115200"};
   for (guint i = 0; i < G_N_ELEMENTS(rates); i++) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(form.baud), rates[i]);
   }
   GtkWidget *baud_entry = gtk_bin_get_child(GTK_BIN(form.baud));
   gtk_entry_set_text(GTK_ENTRY(baud_entry), existing ? existing->backend_baud : "38400");
   form.vfos = backend_form_row(grid, 5, "VFOs", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.vfos), existing ? existing->backend_vfos : "A B");
   form.tx = backend_form_row(grid, 6, "Permit backend TX", gtk_check_button_new());
   gtk_widget_set_tooltip_text(form.tx, "sBitx TX defaults off; enabling it requests TX eligibility but never bypasses calibration, hardware interlocks or PTT watchdog checks.");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.tx),
      existing ? existing->backend_tx_enabled : FALSE);
   if(existing)
      g_object_set_data(G_OBJECT(form.tx),"tci-existing",GINT_TO_POINTER(1));
   /* Use the exact [rig] keys on the server, not a separate SrvRouting
    * configuration vocabulary. Settings not shown here remain untouched. */
   form.name = backend_form_row(grid, 7, "Display name", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.name), existing ? existing->rig_name : new_alias);
   form.reconnect = backend_form_row(grid, 8, "Reconnect interval (seconds)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.reconnect), existing ? existing->reconnect_interval : "30");
   form.state_interval = backend_form_row(grid, 9, "State update interval (seconds)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.state_interval), existing ? existing->state_interval : "15");
   form.hamlib_timeout = backend_form_row(grid, 10, "Hamlib timeout (ms)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.hamlib_timeout), existing ? existing->hamlib_timeout : "250");
   form.flrig_timeout = backend_form_row(grid, 11, "flrig XML-RPC timeout (ms)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.flrig_timeout), existing ? existing->flrig_timeout : "2000");
   gtk_widget_set_tooltip_text(form.flrig_timeout, "Connection/read timeout; 100–30000 milliseconds.");
   form.flrig_ptt_max = backend_form_row(grid, 17, "Rig TX timeout / watchdog (ms)", gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.flrig_ptt_max), existing ?
      (!strcmp(existing->backend_type, "flrig") ? existing->flrig_ptt_max : existing->ptt_watchdog) : "300000");
   gtk_widget_set_tooltip_text(form.flrig_ptt_max, "Shared per-rig TX duration for server TOT, relay media liveness and flrig CAT watchdog. 1000–300000 ms (default 300000). Connection loss still forces release; a physical watchdog remains recommended.");
   form.rx_independent = backend_form_row(grid, 12, "Independent RX tuning", gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.rx_independent), existing && existing->rx_independent);
   form.audio_per_vfo = backend_form_row(grid, 13, "Separate media channels per VFO", gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.audio_per_vfo), existing && existing->audio_per_vfo);
   form.audio_rate = backend_form_row(grid, 14, "Rig audio rate", gtk_combo_box_text_new());
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.audio_rate), "44100", "44100 Hz");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.audio_rate), "48000", "48000 Hz");
   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.audio_rate), existing ? existing->audio_rate : "48000"))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.audio_rate), "48000");
   form.room_key = backend_form_row(grid, 15, "Room join key (+k)", gtk_entry_new());
   gtk_entry_set_visibility(GTK_ENTRY(form.room_key), FALSE);
   gtk_entry_set_max_length(GTK_ENTRY(form.room_key), 128);
   gtk_entry_set_placeholder_text(GTK_ENTRY(form.room_key),
       existing && existing->room_key_set ? "Key configured (leave blank to retain)" : "Optional room join key");
   form.room_key_clear = backend_form_row(grid, 16, "Remove configured key", gtk_check_button_new());
   /* Older servers reject unknown backend settings. Only expose/send these
    * options when the selected server advertises the per-rig policy. */
   gboolean recording_supported = existing && existing->record_rx[0] && existing->record_tx[0];
   if (!existing) {
      for (guint i = 0; audio_rigs && i < audio_rigs->len; i++) {
         const rr_server_audio_rig_view_t *other = g_ptr_array_index(audio_rigs, i);
         if (other->record_rx[0] && other->record_tx[0]) {
            recording_supported = TRUE;
            break;
         }
      }
   }
   if (recording_supported) {
      form.record_rx = backend_recording_choice(grid, 20, "Record received audio", existing ? existing->record_rx : "inherit");
      form.record_tx = backend_recording_choice(grid, 21, "Record transmitted audio", existing ? existing->record_tx : "inherit");
   }
   gtk_widget_set_tooltip_text(form.room_key, "Configured on the owning rig backend. Never sent in room or client catalog snapshots.");
   gtk_widget_set_tooltip_text(form.room_key_clear, "Clearing this setting disables +k for the rig and its VFO rooms.");
   /* TCI listener works with ANY rig backend; accepting TCI clients is
    * independent of selecting TCI as this rig's outgoing CAT provider. */
   GtkWidget *tci_options=gtk_expander_new("TCI WebSocket roles / advanced security");
   GtkWidget *tci_grid=gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(tci_grid),10);
   gtk_grid_set_row_spacing(GTK_GRID(tci_grid),7);
   gtk_grid_set_column_spacing(GTK_GRID(tci_grid),10);
   gtk_container_add(GTK_CONTAINER(tci_options),tci_grid);
   gtk_grid_attach(GTK_GRID(grid),tci_options,0,22,2,1);
   gtk_widget_set_hexpand(tci_options,TRUE);
   form.tci_listen_url=backend_form_row(tci_grid,0,
       "Listen URL (optional)",gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.tci_listen_url),
       existing?existing->tci_listen_url:"");
   gtk_entry_set_placeholder_text(GTK_ENTRY(form.tci_listen_url),
       "wss://127.0.0.1:50001/ (blank disables listening)");
   form.tci_listen_cert=backend_form_row(tci_grid,1,
       "Listener TLS certificate",gtk_entry_new());
   form.tci_listen_key=backend_form_row(tci_grid,2,
       "Listener TLS private key",gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.tci_listen_cert),
       existing?existing->tci_listen_cert:"");
   gtk_entry_set_text(GTK_ENTRY(form.tci_listen_key),
       existing?existing->tci_listen_key:"");
   form.tci_ca_file=backend_form_row(tci_grid,3,
       "Outgoing TCI trusted CA bundle",gtk_entry_new());
   form.tci_pin_sha256=backend_form_row(tci_grid,4,
       "Outgoing TCI server SPKI pin (SHA256)",gtk_entry_new());
   gtk_entry_set_text(GTK_ENTRY(form.tci_ca_file),
       existing?existing->tci_ca_file:"");
   gtk_entry_set_text(GTK_ENTRY(form.tci_pin_sha256),
       existing?existing->tci_pin_sha256:"");
   form.tci_audio_channels=backend_form_row(tci_grid,5,
       "TCI RX audio channels",gtk_combo_box_text_new());
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.tci_audio_channels),
                             "1","Mono");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.tci_audio_channels),
                             "2","Stereo L/R");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.tci_audio_channels),
       existing && existing->tci_audio_channels==2u?"2":"1");
   form.tci_tx_resample=backend_form_row(tci_grid,6,
       "Resample TX HQ audio to TCI 48 kHz",gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.tci_tx_resample),
       !existing || existing->tci_tx_resample);
   form.tci_audio_enabled=backend_form_row(tci_grid,7,
       "Enable RX audio when patched",gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.tci_audio_enabled),
       !existing || existing->tci_audio_enabled);
   form.tci_iq_enabled=backend_form_row(tci_grid,8,
       "Enable raw IQ when patched (high bandwidth)",gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.tci_iq_enabled),
       !existing || existing->tci_iq_enabled);
   form.tci_iq_rate=backend_form_row(tci_grid,9,
       "IQ sample rate",gtk_combo_box_text_new());
   const guint iq_choices[]={48000,96000,192000,384000};
   for(guint k=0;k<G_N_ELEMENTS(iq_choices);k++) {
      char rate[16],caption[32];
      g_snprintf(rate,sizeof(rate),"%u",iq_choices[k]);
      g_snprintf(caption,sizeof(caption),"%u kHz",iq_choices[k]/1000u);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.tci_iq_rate),
                                 rate,caption);
   }
   char default_iq_rate[16];
   g_snprintf(default_iq_rate,sizeof(default_iq_rate),"%u",
       existing && existing->tci_iq_rate?existing->tci_iq_rate:48000u);
   if(!gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.tci_iq_rate),
                                    default_iq_rate))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.tci_iq_rate),"48000");
   form.tci_waterfall_fps=backend_form_row(tci_grid,10,
       "Waterfall updates (rows/sec)",gtk_combo_box_text_new());
   const guint wf_choices[]={1,2,5,10,15,20};
   for(guint k=0;k<G_N_ELEMENTS(wf_choices);k++) {
      char n[8];g_snprintf(n,sizeof(n),"%u",wf_choices[k]);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(form.tci_waterfall_fps),n,n);
   }
   char default_wf_fps[8];
   g_snprintf(default_wf_fps,sizeof(default_wf_fps),"%u",
       existing && existing->tci_waterfall_fps?existing->tci_waterfall_fps:5u);
   if(!gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.tci_waterfall_fps),
                                    default_wf_fps))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(form.tci_waterfall_fps),"5");
   form.tci_insecure_remote=backend_form_row(tci_grid,11,
       "Allow ws:// connections on trusted LANs / VPNs",gtk_check_button_new());
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form.tci_insecure_remote),
       !existing || existing->tci_insecure_remote);
   GtkWidget *tci_help=gtk_label_new(
       "The Listen URL is an independent TCI server role for this rig, "
       "regardless of CAT backend. The outgoing URL is the main endpoint "
       "when Backend = tci. WSS uses certificate and key files readable "
       "by rrserver. Until TCI client authentication is integrated, "
       "bind it only to a trusted LAN/VPN interface; the listener is "
       "status-only until authenticated control is implemented. Never "
       "publish this endpoint directly to the WAN.");
   gtk_label_set_line_wrap(GTK_LABEL(tci_help),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(tci_help),60);
   gtk_widget_set_halign(tci_help,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(tci_grid),tci_help,0,12,2,1);
   if(existing && existing->tci_listen_url[0])
      gtk_expander_set_expanded(GTK_EXPANDER(tci_options),TRUE);
   g_signal_connect(form.type, "changed", G_CALLBACK(backend_form_type_changed), &form);
   /* Preserve the explicit TX checkbox state when changing providers. */
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   backend_form_type_changed(GTK_COMBO_BOX(form.type), &form);
   gboolean configure_devices = FALSE;
   for (;;) {
      gint response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
      if (response == GTK_RESPONSE_HELP && !existing) {
         /* Return to the existing server hardware/profile picker, not an
          * Add Sound Device flow that would duplicate a graph endpoint. */
         configure_devices = TRUE;
         break;
      }
      if (response == GTK_RESPONSE_APPLY) {
         if (existing && routing_admin_command_event(audio_status, audio_profile,
                       "rig-backend-probe", existing->alias, NULL, NULL))
            gtk_label_set_text(GTK_LABEL(notice),
                 "CAT probe queued on server worker; saved endpoint only. Watch the rig's connection label.");
         else
            gtk_label_set_text(GTK_LABEL(notice), "CAT test could not be requested.");
         continue;
      }
      if (response != GTK_RESPONSE_ACCEPT) break;
      const char *kind = gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.type));
      const char *rig_alias = gtk_entry_get_text(GTK_ENTRY(alias));
      const char *device = gtk_entry_get_text(GTK_ENTRY(form.device));
      const char *model = gtk_entry_get_text(GTK_ENTRY(form.model));
      const char *baud = gtk_entry_get_text(GTK_ENTRY(baud_entry));
      const char *vfos = gtk_entry_get_text(GTK_ENTRY(form.vfos));
      if (!kind || !*rig_alias || !*vfos) {
         gtk_label_set_text(GTK_LABEL(notice), "Rig alias, backend, and VFO list are required.");
         continue;
      }
      GKeyFile *kf = g_key_file_new();
      g_key_file_set_string(kf, "backend", "alias", rig_alias);
      g_key_file_set_boolean(kf, "backend", "create", existing == NULL);
       if (!existing)
          g_key_file_set_integer(kf, "backend", "page", (gint)audio_active_page);
      g_key_file_set_string(kf, "backend", "type", kind);
      g_key_file_set_string(kf, "backend", "device", device);
      g_key_file_set_string(kf, "backend", "model", model);
      g_key_file_set_string(kf, "backend", "baud", baud);
      g_key_file_set_string(kf, "backend", "vfos", vfos);
      g_key_file_set_string(kf, "backend", "tx_enabled", gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.tx)) ? "true" : "false");
      g_key_file_set_string(kf, "backend", "name", gtk_entry_get_text(GTK_ENTRY(form.name)));
      g_key_file_set_string(kf, "backend", "reconnect_interval", gtk_entry_get_text(GTK_ENTRY(form.reconnect)));
      g_key_file_set_string(kf, "backend", "state_interval", gtk_entry_get_text(GTK_ENTRY(form.state_interval)));
      g_key_file_set_string(kf, "backend", "hamlib_timeout", gtk_entry_get_text(GTK_ENTRY(form.hamlib_timeout)));
      if (!strcmp(kind, "flrig"))
         g_key_file_set_string(kf, "backend", "flrig_timeout", gtk_entry_get_text(GTK_ENTRY(form.flrig_timeout)));
      g_key_file_set_string(kf, "backend",
         !strcmp(kind, "flrig") ? "flrig_ptt_max" : "ptt_watchdog",
         gtk_entry_get_text(GTK_ENTRY(form.flrig_ptt_max)));
      g_key_file_set_string(kf, "backend", "rx_independent", gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.rx_independent)) ? "true" : "false");
      g_key_file_set_string(kf, "backend", "audio_per_vfo", gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.audio_per_vfo)) ? "true" : "false");
      g_key_file_set_string(kf, "backend", "audio_rate", gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.audio_rate)));
      g_key_file_set_string(kf,"backend","tci_listen_url",
         gtk_entry_get_text(GTK_ENTRY(form.tci_listen_url)));
      g_key_file_set_string(kf,"backend","tci_listen_cert",
         gtk_entry_get_text(GTK_ENTRY(form.tci_listen_cert)));
      g_key_file_set_string(kf,"backend","tci_listen_key",
         gtk_entry_get_text(GTK_ENTRY(form.tci_listen_key)));
      g_key_file_set_string(kf,"backend","tci_ca_file",
         gtk_entry_get_text(GTK_ENTRY(form.tci_ca_file)));
      g_key_file_set_string(kf,"backend","tci_pin_sha256",
         gtk_entry_get_text(GTK_ENTRY(form.tci_pin_sha256)));
      g_key_file_set_string(kf,"backend","tci_audio_channels",
         gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.tci_audio_channels)));
      g_key_file_set_string(kf,"backend","tci_audio_enabled",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.tci_audio_enabled))?
         "true":"false");
      g_key_file_set_string(kf,"backend","tci_iq_enabled",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.tci_iq_enabled))?
         "true":"false");
      g_key_file_set_string(kf,"backend","tci_iq_rate",
         gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.tci_iq_rate)));
      g_key_file_set_string(kf,"backend","tci_waterfall_fps",
         gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.tci_waterfall_fps)));
      g_key_file_set_string(kf,"backend","tci_tx_resample",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.tci_tx_resample))?
         "true":"false");
      g_key_file_set_string(kf,"backend","tci_insecure_remote",
         gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.tci_insecure_remote))?
         "true":"false");
      if (form.record_rx && form.record_tx) {
         g_key_file_set_string(kf, "backend", "record_rx", gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.record_rx)));
         g_key_file_set_string(kf, "backend", "record_tx", gtk_combo_box_get_active_id(GTK_COMBO_BOX(form.record_tx)));
      }
      const char *new_key = gtk_entry_get_text(GTK_ENTRY(form.room_key));
      if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form.room_key_clear))) {
         g_key_file_set_string(kf, "backend", "room_key", "");
      } else if (new_key && *new_key) {
         g_key_file_set_string(kf, "backend", "room_key", new_key);
      }
      gchar *data = g_key_file_to_data(kf, NULL, NULL);
      g_key_file_unref(kf);
      gboolean sent = data && routing_admin_command_event(audio_status, audio_profile, "rig-backend-stage", data, NULL, NULL);
      g_free(data);
      if (sent) {
         audio_pending_start("backend");
         audio_add_card_clear();
         if (!existing && reuse_mic && reuse_speaker) {
            const char *mic = gtk_combo_box_get_active_id(GTK_COMBO_BOX(reuse_mic));
            const char *speaker = gtk_combo_box_get_active_id(GTK_COMBO_BOX(reuse_speaker));
            const gint ci = mic && strcmp(mic, "none") ? (gint)g_ascii_strtoll(mic, NULL, 10) : -1;
            const gint si = speaker && strcmp(speaker, "none") ? (gint)g_ascii_strtoll(speaker, NULL, 10) : -1;
            if ((ci >= 0 && (guint)ci < audio_document->capture_count) ||
                (si >= 0 && (guint)si < audio_document->sink_count)) {
               g_strlcpy(audio_add_card_alias, rig_alias, sizeof(audio_add_card_alias));
               g_strlcpy(audio_add_card_profile, audio_profile, sizeof(audio_add_card_profile));
               g_strlcpy(audio_add_card_owner, audio_owner, sizeof(audio_add_card_owner));
               if (ci >= 0 && (guint)ci < audio_document->capture_count) {
                  audio_add_capture_choice = ci;
                  const rr_audio_route_capture_node_t *cap = &audio_document->captures[ci];
                  g_strlcpy(audio_add_capture_name, cap->name, sizeof(audio_add_capture_name));
                  audio_add_capture_slot = cap->virtual_slot;
               }
               if (si >= 0 && (guint)si < audio_document->sink_count) {
                  audio_add_sink_choice = si;
                  g_strlcpy(audio_add_sink_name, audio_document->sinks[si].name,
                            sizeof(audio_add_sink_name));
               }
            }
         }
         if (audio_status)
            audio_status_set("Backend configuration sent; awaiting rrserver confirmation…");
      }
      if (!sent) {
         gtk_label_set_text(GTK_LABEL(notice), "Unable to send backend settings to the selected server.");
         continue;
      }
      break;
   }
   gtk_widget_destroy(dialog);
   if (configure_devices)
      audio_devices_dialog_open(NULL, NULL);
}
static void audio_menu_rig_enabled(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1u;
   if (!audio_editable || !audio_loaded || !audio_rigs || index >= audio_rigs->len)
      return;
   const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, index);
   const gboolean enable = !view->backend_enabled;
   if (routing_admin_command_event(audio_status, audio_profile, "rig-enabled-set",
                               enable ? "true" : "false", view->alias, NULL)) {
      audio_pending_start("backend");
      audio_status_set(enable ? "Enabling server rig; awaiting backend confirmation…"
                              : "Disabling server rig and stopping its worker; awaiting confirmation…");
   } else {
      audio_status_set("Unable to send rig enabled change to selected server");
   }
}
static void audio_menu_backend(GtkMenuItem *item, gpointer user) {
   (void)user;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1;
   if (!audio_rigs || index >= audio_rigs->len) {
      return;
   }
   audio_backend_dialog(g_ptr_array_index(audio_rigs, index));
}
static void audio_add_rig_menu(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   audio_backend_dialog(NULL);
}
static void audio_add_sdr_menu(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   audio_sdr_discover(NULL, NULL);
}
static void audio_add_soundcard_menu(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   audio_card_configure(-1);
}
static void audio_add_virtual_sound_menu(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   if (!audio_loaded || !audio_editable || !audio_document)
      return;
   rr_audio_route_document_t *before = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean was_dirty = audio_dirty;
   unsigned slot = 0, index = 0;
   if (!rr_audio_route_document_add_virtual_sound(audio_document, "rrserver", &slot, &index)) {
      if (audio_status)
         audio_status_set( "Could not allocate a virtual sound device. Check graph capacity and unique slot names.");
      g_free(before);
      return;
   }
   /* The visual block ID is virtual:rrserver-dspN, NOT the Pulse URI of
    * its capture half. Use the same identity for page moves and trunks. */
   char *page_id = g_strdup_printf("virtual:rrserver-dsp%u", slot);
   const gboolean on_page = rr_audio_route_page_move(audio_document, page_id, audio_active_page);
   g_free(page_id);
   if (!on_page) {
      *audio_document = *before;
      g_free(before);
      audio_status_set("Could not place the virtual device on the selected page.");
      return;
   }
   audio_new_card_place(index);
   audio_dirty = TRUE;
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   const guint node = audio_capture_base() + index;
   if (node < G_N_ELEMENTS(audio_selected_nodes))
      audio_selected_nodes[node] = TRUE;
   audio_size_canvas();
   if (audio_status) {
      gchar *note = g_strdup_printf("Virtual rrserver-dsp%u staged. APPLY to export "
                                    "rrserver-dsp%u-tx (app playback) and rrserver-dsp%u-rx (app recording).", slot, slot, slot);
      audio_status_set( note);
      g_free(note);
   }
   audio_place_begin(node, before, was_dirty);
   g_free(before);
}
static void audio_add_devices_menu(GtkMenuItem *item, gpointer user) {
   (void)item;
   (void)user;
   audio_devices_dialog_open(NULL, NULL);
}
/* Client and Srv Routing both use an Add button and right-click Add menu.
 * The backing callbacks remain server-specific and permission checked. */
/* Both patchbays use the same Add > Annotations tool palette. */
static void server_annotation_menu_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!server_marks) {
      return;
   }
   guint action = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "mark-tool-action"));
   if (action >= 1 && action <= 7) {
      rr_marks_release(server_marks);
      server_marks->tool = (RRMarkTool)(action - 1);
      server_annotations_set_visible(TRUE);
      if (audio_canvas) {
         gtk_widget_grab_focus(audio_canvas);
      }
   } else if (action == 8) {
      GtkWidget *dialog = gtk_color_chooser_dialog_new("Annotation Color", NULL);
      gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(dialog), &server_marks->default_color);
      if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_OK) {
         gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(dialog), &server_marks->default_color);
      }
      gtk_widget_destroy(dialog);
   } else if (action == 9) {
      GtkWidget *dialog =
         gtk_dialog_new_with_buttons("Annotation Stroke Width", NULL, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_OK, NULL);
      GtkWidget *spin = gtk_spin_button_new_with_range(.5, 30., .5);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), server_marks->default_width);
      gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), spin);
      gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
      if (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_OK) {
         server_marks->default_width = gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin));
      }
      gtk_widget_destroy(dialog);
   }
}
static void audio_add_trunk(GtkMenuItem *item, gpointer user) {
   (void)item;
   const unsigned selector_mode=GPOINTER_TO_UINT(user);
   if (!audio_document || !audio_editable) {
      return;
   }
   rr_audio_route_document_t *before = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean was_dirty = audio_dirty;
   unsigned index = 0;
   double x = audio_add_x, y = audio_add_y;
   if (!audio_add_at_cursor && audio_scroller) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      x = (gtk_adjustment_get_value(h) + gtk_adjustment_get_page_size(h) * .5) / MAX(.1, audio_zoom) - 120.;
      y = (gtk_adjustment_get_value(v) + gtk_adjustment_get_page_size(v) * .5) / MAX(.1, audio_zoom) - 60.;
   }
   x = MAX(0., x);
   y = MAX(0., y);
   if (!rr_audio_route_trunk_add(audio_document, audio_active_page, x, y, &index)) {
      if (audio_status) {
         audio_status_set( "Unable to create trunk pair.");
      }
      g_free(before);
      return;
   }
   if (selector_mode && !rr_audio_route_trunk_select(audio_document,index,
                                                       selector_mode,0u)) {
      *audio_document=*before;
      g_free(before);
      audio_status_set("Unable to initialize selector trunk.");
      return;
   }
   audio_dirty = TRUE;
   audio_size_canvas();
   const guint first=audio_trunk_base() + index * 2u;
   audio_place_begin(first, before, was_dirty);
   if(audio_place_active && first+1u<AUDIO_SELECTION_CAPACITY) {
      /* A and B are one placement operation. The shared group-drag
       * controller preserves their separation until the first click. */
      audio_selected_nodes[first+1u]=TRUE;
      audio_status_set("Move both trunk halves together; click to place, Esc to cancel.");
   }
   g_free(before);
}
/* Creation uses a transient owner; ordinary edits resolve the registered
 * document instance. Both paths share the same descriptor-driven editor. */
static gboolean audio_tone_properties(rr_audio_route_tone_t *tone) {
   if(!tone) return FALSE;
   rr_audio_route_document_t *staged=g_new0(rr_audio_route_document_t,1);
   if(!staged) return FALSE;
   rr_audio_route_document_init(staged);
   staged->tone_count=1;
   staged->tones[0]=*tone;
   char id[80];
   g_snprintf(id,sizeof(id),"tone.%s",tone->id);
   gboolean applied=gtk_block_properties_edit(
      &rr_audio_route_document_property_provider,staged,id,audio_canvas);
   if(applied) *tone=staged->tones[0];
   g_free(staged);
   return applied;
}
static void audio_add_tone(GtkMenuItem *item, gpointer unused) {
   (void)item;
   (void)unused;
   if (!audio_document || !audio_editable || audio_document->tone_count >= RR_AUDIO_ROUTE_MAX_TONES) {
      return;
   }
   rr_audio_route_tone_t tone = {.frequency_hz = 2600.f, .threshold_dbfs = -40.f,
      .tolerance_hz = 50.f, .purity = .65f, .x = 60., .y = 60.};
   for (unsigned serial = 1;; serial++) {
      gboolean used = FALSE;
      g_snprintf(tone.id, sizeof(tone.id), "detector_%u", serial);
      for (unsigned i = 0; i < audio_document->tone_count; i++) {
         if (!strcmp(tone.id, audio_document->tones[i].id)) {
            used = TRUE;
         }
      }
      if (!used) {
         break;
      }
   }
   if (audio_add_at_cursor) {
      tone.x = MAX(0., audio_add_x);
      tone.y = MAX(0., audio_add_y);
   } else if (audio_scroller) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      tone.x = MAX(0., (gtk_adjustment_get_value(h) + gtk_adjustment_get_page_size(h) * .5) / MAX(.1, audio_zoom) - 120.);
      tone.y = MAX(0., (gtk_adjustment_get_value(v) + gtk_adjustment_get_page_size(v) * .5) / MAX(.1, audio_zoom) - 60.);
   }
   if (!audio_tone_properties(&tone)) {
      return;
   }
   rr_audio_route_document_t *before = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean was_dirty = audio_dirty;
   char id[80];
   g_snprintf(id, sizeof(id), "tone.%s", tone.id);
   if (!rr_audio_route_page_move(audio_document, id, audio_active_page)) {
      g_free(before);
      audio_status_set("No room for another detector on this page.");
      return;
   }
   const guint index = audio_document->tone_count++;
   audio_document->tones[index] = tone;
   audio_dirty = TRUE;
   audio_size_canvas();
   audio_place_begin(audio_tone_base() + index, before, was_dirty);
   g_free(before);
}
static void audio_tone_action(GtkMenuItem *item, gpointer data) {
   const unsigned index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "tone-index"));
   if (!audio_document || !audio_editable || index >= audio_document->tone_count) {
      return;
   }
   if (GPOINTER_TO_UINT(data)) {
      if (!rr_audio_route_tone_remove(audio_document, index)) {
         return;
      }
      memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   } else if (!audio_tone_properties(&audio_document->tones[index])) {
      return;
   }
   audio_dirty = TRUE;
   audio_size_canvas();
   audio_history_capture();
}
static void audio_tone_menu(GdkEventButton *event, guint index) {
   GtkWidget *menu = gtk_menu_new();
   const char *labels[] = {"Properties", "Delete Detector"};
   for (unsigned i = 0; i < G_N_ELEMENTS(labels); i++) {
      GtkWidget *item = gtk_menu_item_new_with_label(labels[i]);
      gtk_widget_set_sensitive(item, audio_editable);
      g_object_set_data(G_OBJECT(item), "tone-index", GUINT_TO_POINTER(index));
      g_signal_connect(item, "activate", G_CALLBACK(audio_tone_action), GUINT_TO_POINTER(i));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   }
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
/* Remote IC definitions are edited directly on their owner-scoped graph
 * pages. No second modal workspace can compete with the graph editor. */
/* Convert this complete server-owned page in a single staged transaction.
 * No new DSP endpoints are created. Existing providers keep their IDs and
 * live rights; only page membership and paired trunk metadata change. */
static void audio_compound_convert_page(GtkMenuItem *item,gpointer user) {
   (void)item;(void)user;
   if (!audio_loaded || !audio_editable || !audio_document ||
       *audio_pending_kind || !audio_pages_combo) return;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "Convert Current Page to Compound",parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Convert",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *hint=gtk_label_new(
      "Name the new internal schematic. Existing server blocks and cables "
      "retain their identities; A appears here and B on the new page.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_box_pack_start(GTK_BOX(box),hint,FALSE,FALSE,7);
   GtkWidget *entry=gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(entry),79);
   gtk_entry_set_activates_default(GTK_ENTRY(entry),TRUE);
   gtk_box_pack_start(GTK_BOX(box),entry,FALSE,FALSE,7);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   gboolean accepted=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas)==GTK_RESPONSE_ACCEPT;
   gchar *name=accepted?g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))):NULL;
   gtk_widget_destroy(dialog);
   if (!name) return;
   g_strstrip(name);
   if (!*name || !audio_loaded || !audio_editable || !audio_document ||
       *audio_pending_kind) {
          g_free(name);
          return;
       }
   /* Confirm the page-wide move separately from the name prompt. A
    * compound is a reusable definition, not just a renamed page. */
   GtkWidget *confirm=gtk_message_dialog_new(parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
      "Convert this Routing page to Complex Block (IC) '%s'?",name);
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
      "The page's server-owned blocks and wires will move to a new inside "
      "schematic, and an IC face will replace them here. Instances of the "
      "reusable definition have independent runtime state. This changes "
      "the graph layout and must be applied to activate. Undo is available "
      "before Apply.");
   gtk_dialog_add_buttons(GTK_DIALOG(confirm),
      "_Cancel",GTK_RESPONSE_CANCEL,"_Convert to IC",GTK_RESPONSE_ACCEPT,NULL);
   gtk_dialog_set_default_response(GTK_DIALOG(confirm),GTK_RESPONSE_CANCEL);
   gboolean confirmed=rr_gtk_mdi_dialog_run(GTK_DIALOG(confirm),audio_canvas)==GTK_RESPONSE_ACCEPT;
   gtk_widget_destroy(confirm);
   if(!confirmed || !audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind) {
      g_free(name);
      return;
   }
   server_audio_view_t view;
   server_audio_view_build(&view);
   GPtrArray *ids=g_ptr_array_new();
   for (guint i=0;i<view.count;i++) {
      /* GPIO and unrelated local annotations are not part of the server
       * revisioned PCM document. Only its original node IDs are moved. */
      if (!view.ids[i] || view.nodes[i].hidden ||
          !(i<audio_trunk_base() || audio_tone_index(i,NULL))) continue;
      if (rr_audio_route_page_of(audio_document,view.ids[i])==audio_active_page)
         g_ptr_array_add(ids,view.ids[i]);
   }
   rr_audio_route_document_t *draft=g_memdup2(audio_document,sizeof(*audio_document));
   char reason[256]={0};
   unsigned child=0,pair=0;
   gboolean ok=draft && rr_audio_route_compound_page(
      draft,audio_active_page,name,(const char *const *)ids->pdata,ids->len,
      120.,100.,&child,&pair,reason,sizeof(reason));
   if (ok && audio_loaded && audio_editable && audio_document &&
       !*audio_pending_kind) {
      audio_history_capture();
      *audio_document=*draft;
      audio_dirty=TRUE;
      audio_history_capture();
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
      audio_page_fill(audio_active_page);
      audio_size_canvas();
      char *message=g_strdup_printf(
         "Compound '%s' created with internal Page %u; automatic Apply pending.",
         name,child);
      audio_status_set(message);
      g_free(message);
   } else {
      GtkWidget *warn=gtk_message_dialog_new(parent,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Could not convert server page to a compound");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(warn),
         "%s",*reason?reason:"Server document changed or graph limits were exceeded.");
      rr_gtk_mdi_dialog_run(GTK_DIALOG(warn), audio_canvas);
      gtk_widget_destroy(warn);
   }
   g_free(draft);
   g_ptr_array_unref(ids);
   server_audio_view_clear(&view);
   g_free(name);
}
/* Every selection creates an independent graph instance, never a
 * second reference to the same runtime object. The server still must
 * authorize activation; staging a definition cannot start DSP/PTT. */
static void audio_compound_insert(GtkMenuItem *item,gpointer user) {
   (void)user;
   const char *definition=g_object_get_data(G_OBJECT(item),"rr-ic-definition");
   if(!definition || !audio_document || !audio_loaded ||
      !audio_editable || *audio_pending_kind) return;
   char id[96]={0},reason[256]={0};
   /* The same free-space placement policy applies to ICs as other
    * blocks: don't create every instance on top of the previous one. */
   double x=120.,y=100.;
   server_audio_view_t occupied={0};
   server_audio_view_build(&occupied);
   for(guint trial=0;trial<160;trial++) {
      gboolean collide=FALSE;
      for(guint n=0;n<occupied.count;n++) {
         const rr_gtk_graph_node_t *block=&occupied.nodes[n];
         if(block->hidden) continue;
         if(x < block->x+RR_GTK_GRAPH_NODE_W+12. &&
            x+RR_GTK_GRAPH_NODE_W+12. > block->x &&
            y < block->y+rr_gtk_graph_node_height(block)+12. &&
            y+RR_GTK_GRAPH_COMPACT_H+12. > block->y) {
            collide=TRUE;
            break;
         }
      }
      if(!collide) break;
      x=120.+(trial%4u)*280.;
      y=100.+(trial/4u)*230.;
   }
   server_audio_view_clear(&occupied);
   rr_audio_route_document_t *before=g_memdup2(audio_document,sizeof(*audio_document));
   const gboolean was_dirty=audio_dirty;
   if(!before)return;
   audio_history_capture();
   if(!rr_audio_route_compound_instance_add(audio_document,definition,
      audio_active_page,x,y,id,sizeof(id),reason,sizeof(reason))) {
      audio_status_set(*reason?reason:"Could not create IC instance.");
      g_free(before);
      return;
   }
   audio_dirty=TRUE;
   audio_history_capture();
   audio_size_canvas();
   server_audio_view_t inserted={0};
   server_audio_view_build(&inserted);
   gboolean armed=FALSE;
   for(guint n=0;n<inserted.count;n++) {
      if(inserted.ids && inserted.ids[n] && !strcmp(inserted.ids[n],id)) {
         audio_place_begin(n,before,was_dirty);
         armed=audio_place_active;
         break;
      }
   }
   server_audio_view_clear(&inserted);
   g_free(before);
   char *message=g_strdup_printf(
      armed?"IC %s (%s): click to place; Esc cancels this new instance.":
            "IC %s (%s) staged; Apply prepares its independent backend. External pins inactive.",
      id,definition);
   audio_status_set(message);
   g_free(message);
}
static void audio_compound_insert_menu(GtkWidget *special) {
   GtkWidget *choices=rr_gtk_graph_menu_category(special,"Complex Block (IC)");
   rr_compound_catalog_t *catalog=audio_document &&
      audio_document->compound_catalog[0] ?
      rr_compound_catalog_parse(audio_document->compound_catalog,NULL,0):NULL;
   guint count=catalog?(guint)rr_compound_catalog_definition_count(catalog):0;
   for(guint i=0;i<count;i++) {
      const char *name=rr_compound_catalog_definition_at(catalog,i);
      if(!name) continue;
      GtkWidget *choice=gtk_menu_item_new_with_label(name);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-definition",
         g_strdup(name),g_free);
      g_signal_connect(choice,"activate",G_CALLBACK(audio_compound_insert),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(choices),choice);
   }
   if(!count) {
      GtkWidget *none=gtk_menu_item_new_with_label("No saved IC definitions");
      gtk_widget_set_sensitive(none,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(choices),none);
   }
   rr_compound_catalog_free(catalog);
}
/* Graph test sources use the same persisted capture/edge model as
 * soundcards, but never open hardware or create implicit RX/PTT cables. */
static void audio_add_generator(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!audio_loaded || !audio_editable || !audio_document ||
       audio_document->capture_count >= RR_AUDIO_ROUTE_MAX_CAPTURES) return;
   const guint selected = GPOINTER_TO_UINT(
       g_object_get_data(G_OBJECT(item), "rr-generator-kind"));
   if (!selected || selected > rr_testgen_kind_count()) return;
   const rr_testgen_kind_t kind = (rr_testgen_kind_t)(selected - 1u);
   const char *kind_id = rr_testgen_kind_id(kind);
   unsigned rate = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rr-generator-rate"));
   if (rate == 1u) {
      rate = 0;
      for (guint i = 0; audio_rigs && i < audio_rigs->len; i++) {
         const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
         char id[128];
         g_snprintf(id, sizeof(id), "%s.mix.rx.hq", rig->alias);
         if (rr_audio_route_page_of(audio_document, id) != audio_active_page ||
             (rig->hq_rate != 44100 && rig->hq_rate != 48000)) {
            continue;
         }
         if (rate && rate != rig->hq_rate) {
            audio_status_set("Mixed HQ clocks on this page; place the generator on the destination rig's page.");
            return;
         }
         rate = rig->hq_rate;
      }
      if (!rate) {
         audio_status_set("No known HQ rig clock on this page; select the destination rig's page.");
         return;
      }
   }
   if (rate != 16000 && rate != 44100 && rate != 48000) {
      return;
   }
   char source[256] = {0};
   for (unsigned serial = 1; serial < 100000; serial++) {
      g_snprintf(source, sizeof(source), "testgen:%s:%u", kind_id, serial);
      gboolean taken = FALSE;
      for (unsigned i = 0; i < audio_document->capture_count; i++)
         if (!strcmp(audio_document->captures[i].name, source)) {
            taken = TRUE;
            break;
         }
      if (!taken) break;
      source[0] = 0;
   }
   if (!source[0]) return;
   rr_audio_route_document_t *before = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean was_dirty = audio_dirty;
   const guint index = audio_document->capture_count++;
   rr_audio_route_capture_node_t *node = &audio_document->captures[index];
   memset(node, 0, sizeof(*node));
   g_strlcpy(node->name, source, sizeof(node->name));
   node->sample_rate_hz = rate;
   node->channels = 1;
   node->x = audio_add_at_cursor ? audio_add_x : 120.;
   node->y = audio_add_at_cursor ? audio_add_y : 110.;
   char id[320];
   g_snprintf(id, sizeof(id), "soundcard:%s", source);
   if (!rr_audio_route_page_move(audio_document, id, audio_active_page)) {
      *audio_document = *before;
      g_free(before);
      audio_status_set("Cannot place generator on this page.");
      return;
   }
   audio_dirty = TRUE;
   audio_size_canvas();
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   const guint n = audio_capture_base() + index;
   if (n < G_N_ELEMENTS(audio_selected_nodes)) audio_selected_nodes[n] = TRUE;
   audio_place_begin(n, before, was_dirty);
   g_free(before);
   audio_status_set("Test PCM source staged: wire OUT to a rig RX mixer and Apply. No automatic PTT.");
}
static void audio_generator_menu(GtkWidget *menu) {
   GtkWidget *generators = rr_gtk_graph_menu_category(menu, "Signal Generators");
   static const unsigned sample_rates[] = {16000u, 1u};
   static const char *const labels[] = {"LQ (16 kHz)", "HQ"};
   GtkWidget *groups[G_N_ELEMENTS(sample_rates)];
   for (guint i = 0; i < G_N_ELEMENTS(sample_rates); i++)
      groups[i] = rr_gtk_graph_menu_category(generators, labels[i]);
   for (unsigned kind = 0; kind < rr_testgen_kind_count(); kind++) {
      for (guint i = 0; i < G_N_ELEMENTS(sample_rates); i++) {
         GtkWidget *item = gtk_menu_item_new_with_label(
            rr_testgen_kind_label((rr_testgen_kind_t)kind));
         g_object_set_data(G_OBJECT(item), "rr-generator-kind", GUINT_TO_POINTER(kind + 1));
         g_object_set_data(G_OBJECT(item), "rr-generator-rate", GUINT_TO_POINTER(sample_rates[i]));
         g_signal_connect(item, "activate", G_CALLBACK(audio_add_generator), NULL);
         gtk_menu_shell_append(GTK_MENU_SHELL(groups[i]), item);
      }
   }
}
/* Factory nodes are serialized descriptors only: no implicit worker,
 * audio cable, device opening or TX authority. */
static void audio_add_typed_factory(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *factory=g_object_get_data(G_OBJECT(item),"rr-typed-factory");
   const char *provider=g_object_get_data(G_OBJECT(item),"rr-typed-provider");
   const char *pads=g_object_get_data(G_OBJECT(item),"rr-typed-pads");
   rr_audio_page_type_t type=audio_typed_domain();
   if(!factory || !provider || !audio_document || !audio_loaded ||
      !audio_editable || *audio_pending_kind || type==RR_AUDIO_PAGE_ROUTING)
      return;
   const double x=audio_add_at_cursor?MAX(0.,audio_add_x):120.;
   const double y=audio_add_at_cursor?MAX(0.,audio_add_y):100.;
   char reason[256]={0};
   char *updated=rr_gtk_typed_page_factory_insert(
      audio_document->compound_catalog,audio_active_page,type,
      factory,provider,pads,x,y,FALSE,reason,sizeof(reason));
   if(!updated) {
      audio_status_set(*reason?reason:"Unable to add factory to this typed page.");
      return;
   }
   gboolean ok=rr_audio_route_document_compounds_put(
      audio_document,updated,reason,sizeof(reason));
   rr_compound_catalog_text_free(updated);
   if(!ok) {
      audio_status_set(*reason?reason:"Cannot save typed graph definition.");
      return;
   }
   audio_dirty=TRUE;
   audio_history_capture();
   audio_size_canvas();
   gchar *message=g_strdup_printf(
      "%s: %s saved as typed graph element; no DSP worker started.",
      provider,factory);
   audio_status_set(message);
   g_free(message);
}
static void audio_typed_expose_pin(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *node=g_object_get_data(G_OBJECT(item),"rr-ic-expose-node");
   const char *port=g_object_get_data(G_OBJECT(item),"rr-ic-expose-port");
   const gboolean output=GPOINTER_TO_UINT(
      g_object_get_data(G_OBJECT(item),"rr-ic-expose-output"))!=0;
   const rr_audio_page_type_t type=audio_typed_domain();
   if(!node || !port || !audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind || type==RR_AUDIO_PAGE_ROUTING) return;
   char reason[256]={0};
   char *updated=rr_gtk_typed_page_expose_pin(
      audio_document->compound_catalog,audio_active_page,type,
      node,port,output,reason,sizeof(reason));
   if(!updated) {
      audio_status_set(*reason?reason:"Cannot expose internal IC pin.");
      return;
   }
   gboolean ok=rr_audio_route_document_compounds_put(
      audio_document,updated,reason,sizeof(reason));
   rr_compound_catalog_text_free(updated);
   if(!ok) {
      audio_status_set(*reason?reason:"IC interface rejected by server graph model.");
      return;
   }
   audio_dirty=TRUE;
   audio_history_capture();
   audio_size_canvas();
   audio_status_set("IC public pin exposed on this graph page; server Apply pending.");
}
/* Remote and Local share the exact inside-only interface contract.
 * Outside IC faces never edit their definition's sockets. */
static void audio_typed_unexpose_pin(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *external=g_object_get_data(G_OBJECT(item),"rr-ic-unexpose-external");
   const char *node=g_object_get_data(G_OBJECT(item),"rr-ic-unexpose-node");
   const char *port=g_object_get_data(G_OBJECT(item),"rr-ic-unexpose-port");
   const gboolean output=GPOINTER_TO_UINT(
      g_object_get_data(G_OBJECT(item),"rr-ic-unexpose-output"))!=0;
   if(!external || !node || !port || !audio_loaded || !audio_editable ||
      !audio_lock_mine || !audio_document || *audio_pending_kind ||
      audio_typed_domain()==RR_AUDIO_PAGE_ROUTING) return;
   const unsigned page=audio_active_page;
   char definition[RR_COMPOUND_NAME_MAX],reason[256]={0};
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   char *updated=rr_compound_catalog_unexpose_binding(
      audio_document->compound_catalog,definition,external,output,
      node,port,reason,sizeof(reason));
   gboolean ok=FALSE;
   if(updated) {
      rr_audio_route_document_t *draft=g_memdup2(audio_document,sizeof(*draft));
      ok=draft && rr_audio_route_document_compounds_put(
         draft,updated,reason,sizeof(reason));
      if(ok && audio_active_page==page && audio_lock_mine &&
         !*audio_pending_kind) {
         audio_history_capture();
         *audio_document=*draft;
         audio_dirty=TRUE;
         audio_history_capture();
         audio_size_canvas();
         audio_status_set("IC inside interface updated; server Apply pending.");
      } else ok=FALSE;
      g_free(draft);
      rr_compound_catalog_text_free(updated);
   } else ok=FALSE;
   if(!ok) audio_status_set(*reason?reason:
      "IC binding still has external consumers or a dependent definition.");
}
static void audio_typed_inside_interface_menu(GtkWidget *menu) {
   if(!audio_loaded || !audio_document || !audio_editable || !audio_lock_mine ||
      *audio_pending_kind || audio_typed_domain()==RR_AUDIO_PAGE_ROUTING)
      return;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",audio_active_page);
   rr_compound_catalog_t *cat=rr_compound_catalog_parse(
      audio_document->compound_catalog,NULL,0);
   const rr_compound_graph_t *graph=cat?
      rr_compound_catalog_graph(cat,definition):NULL;
   if(!graph) { rr_compound_catalog_free(cat); return; }
   GtkWidget *root=gtk_menu_item_new_with_label("IC Inside Interface");
   GtkWidget *submenu=gtk_menu_new();
   GtkWidget *remove=gtk_menu_item_new_with_label("Remove Exposed Binding");
   GtkWidget *bindings=gtk_menu_new();
   guint count=0;
   for(size_t i=0;i<rr_compound_graph_binding_count(graph);i++) {
      rr_compound_binding_view_t v={0};
      if(!rr_compound_graph_binding_at(graph,i,&v)) continue;
      gchar *label=g_strdup_printf("%s %s → %s.%s",
         v.output?"OUT":"IN",v.external_id,v.node_id,v.port_id);
      GtkWidget *choice=gtk_menu_item_new_with_label(label);
      g_free(label);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-unexpose-node",
         g_strdup(v.node_id),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-unexpose-port",
         g_strdup(v.port_id),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-unexpose-external",
         g_strdup(v.external_id),g_free);
      g_object_set_data(G_OBJECT(choice),"rr-ic-unexpose-output",
         GUINT_TO_POINTER(v.output));
      g_signal_connect(choice,"activate",
         G_CALLBACK(audio_typed_unexpose_pin),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(bindings),choice);
      count++;
   }
   gtk_widget_set_sensitive(remove,count>0);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(remove),bindings);
   gtk_menu_shell_append(GTK_MENU_SHELL(submenu),remove);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(root),submenu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),root);
   rr_compound_catalog_free(cat);
}
static void audio_typed_connect_pins(GtkMenuItem *item,gpointer unused) {
   (void)item;(void)unused;
   const rr_audio_page_type_t type=audio_typed_domain();
   if(!audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind || type==RR_AUDIO_PAGE_ROUTING) return;
   rr_gtk_typed_wire_choice_t wire={0};
   if(!rr_gtk_typed_page_wire_choose(
      audio_canvas,audio_document->compound_catalog,audio_active_page,
      type,&wire)) return;
   char reason[256]={0};
   char *updated=rr_gtk_typed_page_connect(
      audio_document->compound_catalog,audio_active_page,type,
      &wire,reason,sizeof(reason));
   if(!updated) {
      audio_status_set(*reason?reason:"Invalid internal wire");
      return;
   }
   gboolean ok=rr_audio_route_document_compounds_put(
      audio_document,updated,reason,sizeof(reason));
   rr_compound_catalog_text_free(updated);
   if(!ok) {
      audio_status_set(*reason?reason:"Internal wire rejected by server graph");
      return;
   }
   audio_dirty=TRUE;
   audio_history_capture();
   audio_size_canvas();
   audio_status_set("Internal IC cable saved on typed page; server Apply pending.");
}
static gboolean audio_factory_catalog_matches(void) {
   return audio_factory_ready && audio_factory_rows &&
      !strcmp(audio_factory_profile,audio_profile) &&
      !strcmp(audio_factory_owner,audio_owner);
}
static void audio_factory_menu(GtkWidget *menu,rr_audio_page_type_t type) {
   if(audio_factory_catalog_matches()) {
      rr_gtk_typed_factory_menu_rows(menu,type,G_CALLBACK(audio_add_typed_factory),audio_factory_rows);
      return;
   }
   GtkWidget *notice=gtk_menu_item_new_with_label("Fetching server plugin catalog; reopen Add");
   gtk_widget_set_sensitive(notice,FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),notice);
   if(!*audio_profile) return;
   g_strlcpy(audio_factory_profile,audio_profile,sizeof(audio_factory_profile));
   g_strlcpy(audio_factory_owner,audio_owner,sizeof(audio_factory_owner));
   audio_factory_ready=FALSE;
   if(!audio_factory_rows)
      audio_factory_rows=g_ptr_array_new_with_free_func(rr_gtk_typed_factory_row_free);
   g_ptr_array_set_size(audio_factory_rows,0);
   routing_admin_command_event_owner(audio_status,audio_profile,audio_owner,
      "audio-plugin-catalog","",NULL,NULL);
}
/* Server factory rows must carry the authenticated origin, even when
 * several mesh servers share one WebSocket. Never substitute local factories
 * into a remote menu. */
static gboolean audio_factory_catalog_result(const char *action,dict *row,
   const char *profile) {
   if(!profile || strcmp(profile,audio_factory_profile) ||
      !audio_factory_rows || !row) return TRUE;
   const gboolean relayed=dict_get_bool(row,"mesh.reply.relayed",FALSE);
   const char *owner=relayed?dict_get(row,"mesh.reply.owner",""):"";
   if((relayed && !*owner) || strcmp(owner,audio_factory_owner)) return TRUE;
   if(!strcmp(action,"begin")) {
      g_ptr_array_set_size(audio_factory_rows,0);
      audio_factory_ready=FALSE;
   } else if(!strcmp(action,"row") && audio_factory_rows->len<4096) {
      const char *factory=dict_get(row,"factory","");
      const char *klass=dict_get(row,"klass","");
      const char *plugin=dict_get(row,"plugin","");
      if(!*factory || strlen(factory)>160 || strlen(klass)>256 ||
         strlen(plugin)>160) return TRUE;
      rr_gtk_typed_factory_row_t *entry=g_new0(rr_gtk_typed_factory_row_t,1);
      entry->factory=g_strdup(factory);
      entry->klass=g_strdup(klass);
      entry->description=g_strdup(dict_get(row,"description",""));
      entry->plugin=g_strdup(plugin);
      entry->pads=g_strdup(dict_get(row,"pads",""));
      g_ptr_array_add(audio_factory_rows,entry);
   } else if(!strcmp(action,"end")) {
      audio_factory_ready=TRUE;
      char *msg=g_strdup_printf("Server plugin catalog: %u factories. Open Add on a GStreamer/LV2 page.",
         audio_factory_rows->len);
      audio_status_set(msg);
      g_free(msg);
   } else if(!strcmp(action,"error")) {
      audio_factory_ready=FALSE;
      audio_status_set(dict_get(row,"message","Server plugin inventory unavailable"));
   }
   return TRUE;
}
/* These native MESSAGE blocks are staged in the server's existing graph. */
static void audio_message_codec_changed(GtkComboBox *combo,gpointer user) {
   (void)user;
   GtkComboBox *rate=g_object_get_data(G_OBJECT(combo),"message-rate");
   GtkComboBox *channels=g_object_get_data(G_OBJECT(combo),"message-channels");
   if(!rate || !channels)return;
   const char *codec=gtk_combo_box_get_active_id(combo);
   if(!codec)return;
   if(!strcmp(codec,"off")) {
      gtk_combo_box_set_active_id(rate,"0");
      gtk_combo_box_set_active_id(channels,"0");
   } else if(!strcmp(codec,"g722") || !strcmp(codec,"flac") ||
             !strcmp(codec,"pcm-lq")) {
      gtk_combo_box_set_active_id(rate,"16000");
      gtk_combo_box_set_active_id(channels,"1");
   } else if(!strcmp(codec,"pcm-hq")) {
      gtk_combo_box_set_active_id(rate,"48000");
      gtk_combo_box_set_active_id(channels,"2");
   } else {
      const gboolean hq=GPOINTER_TO_INT(
         g_object_get_data(G_OBJECT(combo),"message-hq"));
      gtk_combo_box_set_active_id(rate,hq?"48000":"16000");
      gtk_combo_box_set_active_id(channels,hq?"2":"1");
   }
}
static gboolean audio_slew_settings(rr_audio_route_addon_t *node) {
   if(!node)return FALSE;
   double rise=0.,fall=0.;
   if(!rr_audio_route_slew_config(node,&rise,&fall))return FALSE;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Remote Slew Limiter",
      GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Apply",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *grid=gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   gtk_grid_set_row_spacing(GTK_GRID(grid),10);
   gtk_grid_set_column_spacing(GTK_GRID(grid),12);
   GtkWidget *fields[2];
   const char *labels[]={"Rise time (ms)","Fall time (ms)"};
   double values[]={rise,fall};
   for(unsigned i=0;i<2;i++) {
      GtkWidget *label=gtk_label_new(labels[i]);
      gtk_widget_set_halign(label,GTK_ALIGN_START);
      fields[i]=gtk_spin_button_new_with_range(0.,86400000.,10.);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(fields[i]),values[i]);
      gtk_grid_attach(GTK_GRID(grid),label,0,(gint)i,1,1);
      gtk_grid_attach(GTK_GRID(grid),fields[i],1,(gint)i,1,1);
   }
   GtkWidget *description=gtk_label_new(
      "Time to cross 0–10 V. CV IN is supplied by an explicitly wired "
      "CV Source (script-controlled) or another native slew block. "
      "CV OUT can drive the site's CV selectors. Apply the Remote "
      "Routing graph to activate changes; this never grants PTT.");
   gtk_label_set_line_wrap(GTK_LABEL(description),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(description),48);
   gtk_grid_attach(GTK_GRID(grid),description,0,2,2,1);
   gtk_container_add(GTK_CONTAINER(
      gtk_dialog_get_content_area(GTK_DIALOG(dialog))),grid);
   gtk_widget_show_all(dialog);
   gboolean accepted=FALSE;
   if(rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),audio_canvas)==GTK_RESPONSE_ACCEPT) {
      rr_audio_route_addon_t next=*node;
      g_snprintf(next.state,sizeof(next.state),"%.0f|%.0f",
         gtk_spin_button_get_value(GTK_SPIN_BUTTON(fields[0])),
         gtk_spin_button_get_value(GTK_SPIN_BUTTON(fields[1])));
      if(rr_audio_route_slew_config(&next,NULL,NULL)) {
         *node=next;accepted=TRUE;
      }
   }
   gtk_widget_destroy(dialog);
   return accepted;
}
static gboolean audio_rpc_client_settings(rr_audio_route_addon_t *node) {
   if(!node || strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN))
      return FALSE;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Remote RPC Client · Properties",
      parent,GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *contents=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
   gtk_container_set_border_width(GTK_CONTAINER(contents),12);
   GtkWidget *secure=gtk_check_button_new_with_label(
      "Secure messages (end-to-end encrypted + signed)");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(secure),
                                !strcmp(node->state,"secure"));
   gtk_box_pack_start(GTK_BOX(contents),secure,FALSE,FALSE,0);
   GtkWidget *hint=gtk_label_new(
      "Encrypt requests to the selected Remote Trunk peer using its "
      "signed catalog X25519 public key. Replies are encrypted as well. "
      "Missing or untrusted keys block delivery; plaintext fallback "
      "is never allowed. Scripts may also request per-message encryption.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(hint),52);
   gtk_label_set_xalign(GTK_LABEL(hint),0);
   gtk_box_pack_start(GTK_BOX(contents),hint,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(
      gtk_dialog_get_content_area(GTK_DIALOG(dialog))),contents);
   gtk_widget_show_all(dialog);
   gboolean accepted=FALSE;
   if(rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),audio_canvas)==GTK_RESPONSE_ACCEPT) {
      rr_audio_route_addon_t next=*node;
      g_strlcpy(next.state,gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(secure))?
                "secure":"",sizeof(next.state));
      if(rr_audio_route_rpc_pin(&next,"REQUEST OUT",true,NULL,NULL)) {
         *node=next;
         accepted=TRUE;
      }
   }
   gtk_widget_destroy(dialog);
   return accepted;
}
static gboolean audio_message_settings(rr_audio_route_addon_t *node) {
   if(!node)return FALSE;
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN))
      return audio_rpc_client_settings(node);
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN))
      return audio_slew_settings(node);
   if(strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN) &&
      strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN) &&
      strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN))
      return TRUE;
   rr_message_trunk_t binding={0};
   (void)rr_audio_route_message_trunk_config(node,&binding,NULL);
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *d=gtk_dialog_new_with_buttons("Remote Trunk Pair · MESSAGE",parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *grid=gtk_grid_new();
   GtkWidget *peer=gtk_combo_box_text_new(),*endpoint=gtk_entry_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid),7);
   gtk_grid_set_column_spacing(GTK_GRID(grid),12);
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   gtk_widget_set_size_request(grid,340,-1);
   gtk_widget_set_hexpand(peer,TRUE);
   gtk_widget_set_hexpand(endpoint,TRUE);
   gtk_entry_set_max_length(GTK_ENTRY(endpoint),64);
   gtk_entry_set_text(GTK_ENTRY(endpoint),binding.endpoint);
   gtk_entry_set_placeholder_text(GTK_ENTRY(endpoint),"repeater");
   /* Select only authenticated/discovered identities. A friendly label
    * must never be serialized as the signed peer UUID. Keep an existing
    * offline binding available so opening Properties cannot lose it. */
   gboolean peer_found=FALSE;
   if(routing_mesh_nodes) {
      for(guint i=0;i<routing_mesh_nodes->len;i++) {
         const routing_mesh_node_t *remote=g_ptr_array_index(routing_mesh_nodes,i);
         if(!server_selector_online(remote->profile) ||
            !g_uuid_string_is_valid(remote->owner) ||
            !g_strcmp0(remote->owner,audio_owner))continue;
         gboolean duplicate=FALSE;
         for(guint j=0;j<i;j++) {
            const routing_mesh_node_t *prior=g_ptr_array_index(routing_mesh_nodes,j);
            if(server_selector_online(prior->profile) &&
               !g_strcmp0(prior->owner,remote->owner)) {
               duplicate=TRUE;break;
            }
         }
         if(duplicate)continue;
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(peer),
                                    remote->owner,remote->label);
         if(!strcmp(binding.remote_node,remote->owner))peer_found=TRUE;
      }
   }
   if(g_uuid_string_is_valid(binding.remote_node) && !peer_found)
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(peer),
         binding.remote_node,"Previously configured server (not discovered)");
   if(g_uuid_string_is_valid(binding.remote_node))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(peer),binding.remote_node);
   GtkWidget *peer_label=gtk_label_new("Remote server");
   gtk_widget_set_halign(peer_label,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),peer_label,0,0,1,1);
   gtk_grid_attach(GTK_GRID(grid),peer,1,0,1,1);
   gtk_widget_set_tooltip_text(peer,
      "Authenticated servers discovered through connected RustyRig mesh sessions. "
      "Select the destination by name; its verified node UUID is saved automatically. "
      "Connect or discover the peer first if it is not listed.");
   GtkWidget *endpoint_label=gtk_label_new("Endpoint");
   gtk_widget_set_halign(endpoint_label,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),endpoint_label,0,1,1,1);
   gtk_grid_attach(GTK_GRID(grid),endpoint,1,1,1,1);
   gtk_widget_set_tooltip_text(endpoint,
      "Logical circuit name shared by both servers (for example repeater). "
      "The matching pair on the other server must use the same endpoint.");
   /* Operator can copy the actual selected server UUID into the
    * complementary block on the other host; never guess from labels. */
   GtkWidget *self=gtk_label_new(
      g_uuid_string_is_valid(audio_owner)?audio_owner:"Unknown (select server)");
   gtk_label_set_selectable(GTK_LABEL(self),TRUE);
   gtk_widget_set_tooltip_text(self,
      "This server's verified node identity. The remote server uses it to identify this end of the pair.");
   GtkWidget *self_label=gtk_label_new("This site's UUID");
   gtk_widget_set_halign(self_label,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),self_label,0,2,1,1);
   gtk_grid_attach(GTK_GRID(grid),self,1,2,1,1);
   const gboolean paired=!strcmp(node->plugin_id,
      RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN);
   rr_remote_audio_config_t audio_config={0};
   if(paired)(void)rr_remote_audio_config_from_trunk(node,&audio_config);
   GtkWidget *codecs[2]={NULL,NULL},*rates[2]={NULL,NULL},
             *channels[2]={NULL,NULL};
   if(paired) {
      const rr_remote_audio_profile_t *profiles[]={&audio_config.lq,&audio_config.hq};
      const char *lane_names[]={"LQ","HQ"};
      for(guint lane=0;lane<2;lane++) {
         const gboolean hq=lane==1u;
         const guint row=3u+lane*3u;
         codecs[lane]=gtk_combo_box_text_new();
         const rr_remote_audio_codec_t allowed_lq[]={
            RR_REMOTE_AUDIO_OFF,RR_REMOTE_AUDIO_OPUS,RR_REMOTE_AUDIO_G722,
            RR_REMOTE_AUDIO_FLAC,RR_REMOTE_AUDIO_PCM_LQ
         };
         const rr_remote_audio_codec_t allowed_hq[]={
            RR_REMOTE_AUDIO_OFF,RR_REMOTE_AUDIO_OPUS,RR_REMOTE_AUDIO_PCM_HQ
         };
         const rr_remote_audio_codec_t *allowed=hq?allowed_hq:allowed_lq;
         const guint allowed_count=hq?G_N_ELEMENTS(allowed_hq):
                                       G_N_ELEMENTS(allowed_lq);
         for(guint i=0;i<allowed_count;i++) {
            const char *id=rr_remote_audio_codec_name(allowed[i]);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(codecs[lane]),id,id);
         }
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(codecs[lane]),
            rr_remote_audio_codec_name(profiles[lane]->codec));
         rates[lane]=gtk_combo_box_text_new();
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rates[lane]),"0","OFF");
         if(hq) {
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rates[lane]),"44100","44.1 kHz");
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rates[lane]),"48000","48 kHz");
         } else
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rates[lane]),"16000","16 kHz");
         channels[lane]=gtk_combo_box_text_new();
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(channels[lane]),"0","OFF");
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(channels[lane]),"1","Mono");
         if(hq)gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(channels[lane]),"2","Stereo");
         char selected[16];
         g_snprintf(selected,sizeof(selected),"%u",profiles[lane]->rate_hz);
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(rates[lane]),selected);
         g_snprintf(selected,sizeof(selected),"%u",profiles[lane]->channels);
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(channels[lane]),selected);
         g_object_set_data(G_OBJECT(codecs[lane]),"message-rate",rates[lane]);
         g_object_set_data(G_OBJECT(codecs[lane]),"message-channels",channels[lane]);
         g_object_set_data(G_OBJECT(codecs[lane]),"message-hq",GINT_TO_POINTER(hq));
         g_signal_connect(codecs[lane],"changed",
                          G_CALLBACK(audio_message_codec_changed),NULL);
         gchar *label=g_strdup_printf("%s codec",lane_names[lane]);
         gtk_grid_attach(GTK_GRID(grid),gtk_label_new(label),0,(gint)row,1,1);
         g_free(label);
         gtk_grid_attach(GTK_GRID(grid),codecs[lane],1,(gint)row,1,1);
         label=g_strdup_printf("%s sample rate",lane_names[lane]);
         gtk_grid_attach(GTK_GRID(grid),gtk_label_new(label),0,(gint)row+1,1,1);
         g_free(label);
         gtk_grid_attach(GTK_GRID(grid),rates[lane],1,(gint)row+1,1,1);
         label=g_strdup_printf("%s channels",lane_names[lane]);
         gtk_grid_attach(GTK_GRID(grid),gtk_label_new(label),0,(gint)row+2,1,1);
         g_free(label);
         gtk_grid_attach(GTK_GRID(grid),channels[lane],1,(gint)row+2,1,1);
      }
      GtkWidget *help=gtk_label_new(
         "LQ is independent 16 kHz mono. HQ is independent 44.1/48 kHz mono/stereo. "
         "Either lane may be OFF. Compressed: Opus (LQ or 48 kHz HQ), "
         "G.722/FLAC (LQ). PCM uses separate raw bandwidth in each direction. "
         "Saving profiles does not launch workers or establish media streams.");
      gtk_label_set_line_wrap(GTK_LABEL(help),TRUE);
      gtk_label_set_line_wrap_mode(GTK_LABEL(help),PANGO_WRAP_WORD_CHAR);
      gtk_label_set_max_width_chars(GTK_LABEL(help),48);
      gtk_widget_set_halign(help,GTK_ALIGN_START);
      gtk_widget_set_hexpand(help,FALSE);
      gtk_grid_attach(GTK_GRID(grid),help,0,9,2,1);
   }
   GtkWidget *secure_messages=gtk_check_button_new_with_label(
      "Secure messages (signed + end-to-end encrypted)");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(secure_messages),binding.secure);
   gtk_widget_set_tooltip_text(secure_messages,
      "Encrypt MESSAGE/RPC payloads to the selected server's verified "
      "X25519 key. If encryption cannot be established, refuse delivery; "
      "this does not encrypt the separate PCM transport.");
   gtk_grid_attach(GTK_GRID(grid),secure_messages,0,paired?10:3,2,1);
   GtkWidget *note=gtk_label_new(
      "Pairing requires an authorized editor on BOTH hosts. "
      "On the other rrserver, open Remote Routing, acquire its graph edit "
      "lock, create a Remote Trunk Pair with this site's UUID "
      "and the same endpoint, wire the requested MESSAGE lanes, "
      "and Apply. The receiving server must enable node messaging "
      "and message trunks in its server configuration. A saved pair is "
      "not proof of a live connection; neither host can edit the other's "
      "graph through a MESSAGE event.");
   gtk_label_set_line_wrap(GTK_LABEL(note),TRUE);
   gtk_label_set_line_wrap_mode(GTK_LABEL(note),PANGO_WRAP_WORD_CHAR);
   gtk_label_set_max_width_chars(GTK_LABEL(note),48);
   gtk_widget_set_halign(note,GTK_ALIGN_START);
   gtk_widget_set_hexpand(note,FALSE);
   gtk_grid_attach(GTK_GRID(grid),note,0,paired?11:4,2,1);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))),
                      grid,TRUE,TRUE,0);
   gtk_widget_show_all(grid);
   gboolean success=FALSE;
   for(;;) {
      if(rr_gtk_mdi_dialog_run(GTK_DIALOG(d),audio_canvas)!=GTK_RESPONSE_ACCEPT)
         break;
      rr_audio_route_addon_t next=*node;
      g_snprintf(next.state,sizeof(next.state),"%s|%s",
         gtk_combo_box_get_active_id(GTK_COMBO_BOX(peer))?
            gtk_combo_box_get_active_id(GTK_COMBO_BOX(peer)):"",
         gtk_entry_get_text(GTK_ENTRY(endpoint)));
      gboolean valid=rr_audio_route_message_trunk_config(&next,NULL,NULL);
      if(valid && paired) {
         rr_remote_audio_config_t desired={0};
         rr_remote_audio_profile_t *profiles[]={&desired.lq,&desired.hq};
         double raw_kbps=0.;
         gboolean recognized=TRUE;
         for(guint lane=0;lane<2;lane++) {
            const char *chosen=gtk_combo_box_get_active_id(GTK_COMBO_BOX(codecs[lane]));
            const char *rate_id=gtk_combo_box_get_active_id(GTK_COMBO_BOX(rates[lane]));
            const char *channels_id=gtk_combo_box_get_active_id(GTK_COMBO_BOX(channels[lane]));
            if(!chosen || !rate_id || !channels_id) {
               recognized=FALSE;break;
            }
            gboolean codec_found=FALSE;
            for(unsigned i=RR_REMOTE_AUDIO_OFF;i<=RR_REMOTE_AUDIO_PCM_HQ;i++)
               if(!strcmp(chosen,rr_remote_audio_codec_name((rr_remote_audio_codec_t)i))) {
                  profiles[lane]->codec=(rr_remote_audio_codec_t)i;
                  codec_found=TRUE;break;
               }
            if(!codec_found) {recognized=FALSE;break;}
            profiles[lane]->rate_hz=(unsigned)g_ascii_strtoull(rate_id,NULL,10);
            profiles[lane]->channels=(unsigned)g_ascii_strtoull(channels_id,NULL,10);
            if(profiles[lane]->codec==RR_REMOTE_AUDIO_PCM_LQ ||
               profiles[lane]->codec==RR_REMOTE_AUDIO_PCM_HQ)
               raw_kbps+=(double)profiles[lane]->rate_hz*
                         (double)profiles[lane]->channels*16.0/1000.0;
         }
         valid=recognized && rr_remote_audio_config_valid(&desired) &&
               rr_remote_audio_config_set_trunk(&next,&desired);
         if(valid && raw_kbps>0.) {
            char warning[512];
            g_snprintf(warning,sizeof(warning),
               "Uncompressed PCM: %.1f kbit/sec per direction across enabled lanes "
               "(%.1f kbit/sec for simultaneous send and receive). "
               "This excludes IP, WebSocket/TLS and packet overhead; "
               "actual link usage will be higher. "
               "Use PCM anyway, or return to choose compressed audio?",
               raw_kbps,2.0*raw_kbps);
            GtkWidget *confirm=gtk_message_dialog_new(parent,
               GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"%s",warning);
            gtk_dialog_add_buttons(GTK_DIALOG(confirm),
               "_Change codec",GTK_RESPONSE_CANCEL,
               "_Continue with PCM",GTK_RESPONSE_ACCEPT,NULL);
            gboolean accepted=rr_gtk_mdi_dialog_run(
               GTK_DIALOG(confirm),audio_canvas)==GTK_RESPONSE_ACCEPT;
            gtk_widget_destroy(confirm);
            if(!accepted) {
               gtk_widget_grab_focus(codecs[0]);
               continue;
            }
         }
         if(!valid)audio_status_set(
            "Invalid LQ/HQ audio configuration. LQ is 16 kHz mono; "
            "HQ is 44.1/48 kHz mono or stereo.");
      }
      if(valid && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(secure_messages))) {
         const size_t len=strlen(next.state);
         const char marker[]="|secure";
         if(len+sizeof(marker)>sizeof(next.state))valid=FALSE;
         else memcpy(next.state+len,marker,sizeof(marker));
      }
      if(valid)valid=rr_audio_route_message_trunk_config(&next,NULL,NULL);
      if(valid) {
         *node=next;success=TRUE;
         break;
      }
      audio_status_set("Remote Trunk requires valid peer, endpoint and audio options.");
   }
   gtk_widget_destroy(d);
   return success;
}
static void audio_add_message(GtkMenuItem *item,gpointer user) {
   (void)item;
   guint kind=GPOINTER_TO_UINT(user);
   if(!audio_document || !audio_editable || !audio_lock_request_for_edit() ||
      kind<1u || kind>9u || audio_document->addon_count>=RR_AUDIO_ROUTE_MAX_ADDONS)
      return;
   const char *plugins[]={
      RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN,
      RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN,
      RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN,
      RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN,RR_AUDIO_ROUTE_SLEW_PLUGIN,
      RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN
   };
   const char *prefix[]={
      "message.source","message.sink","message.remote_in","message.remote_out",
      "message.remote_pair","cv.source","slew","rpc.client","rpc.service"
   };
   rr_audio_route_addon_t node={0};
   g_strlcpy(node.plugin_id,plugins[kind-1u],sizeof(node.plugin_id));
   for(unsigned n=1;n<=100000u;n++) {
      gboolean taken=FALSE;
      g_snprintf(node.id,sizeof(node.id),"%s.%u",prefix[kind-1u],n);
      for(unsigned k=0;k<audio_document->addon_count;k++)
         if(!strcmp(node.id,audio_document->addons[k].id))taken=TRUE;
      if(!taken)break;
      node.id[0]=0;
   }
   if(kind==7u)g_strlcpy(node.state,"500|500",sizeof(node.state));
   if(!node.id[0] ||
      (kind>=3u && kind<=5u && !audio_message_settings(&node)))return;
   node.x=audio_add_at_cursor?MAX(0.,audio_add_x):120.;
   node.y=audio_add_at_cursor?MAX(0.,audio_add_y):120.;
   rr_audio_route_document_t *before=g_memdup2(audio_document,sizeof(*audio_document));
   if(!before)return;
   gboolean was_dirty=audio_dirty;
   guint index=audio_document->addon_count;
   if(!rr_audio_route_document_addon_put(audio_document,&node) ||
      !rr_audio_route_page_move(audio_document,node.id,audio_active_page)) {
      *audio_document=*before;
      audio_status_set("Cannot stage MESSAGE block on this page.");
      g_free(before);return;
   }
   audio_dirty=TRUE;
   audio_size_canvas();
   audio_place_begin(audio_tone_base()+audio_document->tone_count+index,before,was_dirty);
   g_free(before);
}
static void audio_message_action(GtkMenuItem *item,gpointer user) {
   if(!audio_document || !audio_editable || !audio_lock_request_for_edit())return;
   guint index=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"message-index"));
   if(index>=audio_document->addon_count)return;
   if(GPOINTER_TO_UINT(user)) {
      char id[96];
      g_strlcpy(id,audio_document->addons[index].id,sizeof(id));
      if(!rr_audio_route_document_addon_remove(audio_document,id))return;
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
   } else {
      const rr_audio_route_addon_t *current=&audio_document->addons[index];
      if(!strcmp(current->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN))
         return; /* RPC service registry is host-managed; client has properties. */
      rr_audio_route_addon_t next=*current;
      if(!audio_message_settings(&next) ||
         !rr_audio_route_document_addon_put(audio_document,&next))return;
   }
   audio_dirty=TRUE;
   audio_history_capture();
   audio_size_canvas();
}
static void audio_message_menu(GdkEventButton *event,guint index) {
   GtkWidget *menu=gtk_menu_new();
   const char *labels[]={"Properties","Delete MESSAGE Block"};
   const gboolean rpc=index<audio_document->addon_count &&
      !strcmp(audio_document->addons[index].plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN);
   for(guint i=0;i<2u;i++) {
      GtkWidget *entry=gtk_menu_item_new_with_label(
         rpc && !i?"Service properties (host-managed)":labels[i]);
      if(rpc && !i)gtk_widget_set_sensitive(entry,FALSE);
      g_object_set_data(G_OBJECT(entry),"message-index",GUINT_TO_POINTER(index));
      g_signal_connect(entry,"activate",G_CALLBACK(audio_message_action),GUINT_TO_POINTER(i));
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),entry);
   }
   g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
}
static GtkWidget *audio_add_menu_items(void) {
   GtkWidget *menu = gtk_menu_new();
   rr_audio_page_type_t domain=audio_typed_domain();
   if (domain!=RR_AUDIO_PAGE_ROUTING) {
      audio_factory_menu(menu,domain);
      rr_gtk_typed_page_interface_menu(
         menu,audio_document?audio_document->compound_catalog:NULL,
         audio_active_page,domain,G_CALLBACK(audio_typed_expose_pin));
      GtkWidget *wiring=rr_gtk_graph_menu_category(menu,"Connections");
      rr_gtk_graph_menu_item(wiring,"Connect internal pins…",
         G_CALLBACK(audio_typed_connect_pins),NULL);
      return menu;
   }
   GtkWidget *devices = rr_gtk_graph_menu_category(menu, "Radio");
   rr_gtk_graph_menu_item(devices, "Rig", G_CALLBACK(audio_add_rig_menu), NULL);
   rr_gtk_graph_menu_item(devices, "Remote RTL-SDR", G_CALLBACK(audio_add_sdr_menu), NULL);
   GtkWidget *audio = rr_gtk_graph_menu_category(menu, "Audio Devices");
   GtkWidget *dsp = rr_gtk_graph_menu_category(menu, "DSP");
   audio_generator_menu(menu);
   rr_gtk_graph_menu_item(audio, rrui_patch_audio_device_label(RRUI_PATCH_AUDIO_PHYSICAL), G_CALLBACK(audio_add_soundcard_menu), NULL);
   rr_gtk_graph_menu_item(audio, rrui_patch_audio_device_label(RRUI_PATCH_AUDIO_VIRTUAL), G_CALLBACK(audio_add_virtual_sound_menu), NULL);
   rr_gtk_graph_menu_item(audio, "Manage Sound Devices", G_CALLBACK(audio_add_devices_menu), NULL);
   rr_gtk_graph_menu_item(dsp, "Tone Detector", G_CALLBACK(audio_add_tone), NULL);
   GtkWidget *external = rr_gtk_graph_menu_category(menu, "External");
   GtkWidget *placeholder = gtk_menu_item_new_with_label("Placeholders");
   gtk_widget_set_sensitive(placeholder, FALSE);
   gtk_menu_shell_append(GTK_MENU_SHELL(external), placeholder);
   
   rr_gtk_graph_menu_item(external, "MIDI Controller…", G_CALLBACK(srvmidi_dialog), NULL);
   GtkWidget *io=rr_gtk_graph_menu_category(menu,"IO");
   GtkWidget *gpio=rr_gtk_graph_menu_category(io,"GPIO");
   rr_gtk_graph_menu_item(gpio,"GPIO Controller…",G_CALLBACK(srvgpio_add_menu),(gpointer)"gpio");
   rr_gtk_graph_menu_item(gpio, "Relay", G_CALLBACK(srvgpio_add_menu), (gpointer) "relay");
   rr_gtk_graph_menu_item(gpio, "LED", G_CALLBACK(srvgpio_add_menu), (gpointer) "led");
   rr_gtk_graph_menu_item(gpio, "Transistor", G_CALLBACK(srvgpio_add_menu), (gpointer) "transistor");
   rr_gtk_graph_menu_item(gpio, "MOSFET", G_CALLBACK(srvgpio_add_menu), (gpointer) "mosfet");
   rr_gtk_graph_menu_item(gpio, "Buzzer", G_CALLBACK(srvgpio_add_menu), (gpointer) "buzzer");
   GtkWidget *cv=rr_gtk_graph_menu_category(menu,"Controls");
   rr_gtk_graph_menu_item(cv,"CV Source (script-controlled)",
      G_CALLBACK(audio_add_message),GUINT_TO_POINTER(6u));
   rr_gtk_graph_menu_item(cv,"Slew Limiter (CV)",
      G_CALLBACK(audio_add_message),GUINT_TO_POINTER(7u));
   GtkWidget *routing = rr_gtk_graph_menu_category(menu, "Routing");
   rr_gtk_graph_menu_item(routing, "Remote Trunk Pair (MESSAGE)…",
      G_CALLBACK(audio_add_message),GUINT_TO_POINTER(5u));
   GtkWidget *messages=rr_gtk_graph_menu_category(menu,"Messages (Advanced)");
   rr_gtk_graph_menu_item(messages,"MESSAGE Source",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(1u));
   rr_gtk_graph_menu_item(messages,"MESSAGE Sink",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(2u));
   rr_gtk_graph_menu_item(messages,"RPC Client (request/reply)",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(8u));
   rr_gtk_graph_menu_item(messages,"RPC Service (request/reply)",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(9u));
   rr_gtk_graph_menu_item(messages,"Remote MESSAGE IN…",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(3u));
   rr_gtk_graph_menu_item(messages,"Remote MESSAGE OUT…",G_CALLBACK(audio_add_message),GUINT_TO_POINTER(4u));
   rr_gtk_graph_menu_item(routing, "Trunk Pair", G_CALLBACK(audio_add_trunk), NULL);
   rr_gtk_graph_menu_item(routing, "Input Selector (paired)",
      G_CALLBACK(audio_add_trunk), GUINT_TO_POINTER(1u));
   rr_gtk_graph_menu_item(routing, "Output Selector (paired)",
      G_CALLBACK(audio_add_trunk), GUINT_TO_POINTER(2u));
    rr_gtk_graph_menu_item(routing,"Convert Current Page to Compound…",
       G_CALLBACK(audio_compound_convert_page),NULL);
   GtkWidget *special=rr_gtk_graph_menu_category(menu,"Special");
   audio_compound_insert_menu(special);
   rr_gtk_graph_annotations_menu(menu, G_CALLBACK(server_annotation_menu_action), NULL);
   rr_gtk_block_menu_sort(menu);
   return menu;
}
static void audio_add_menu_done(GtkWidget *menu, gpointer user) {
   (void)user;
   gtk_widget_destroy(menu);
}
static void audio_add_button_clicked(GtkButton *button, gpointer user) {
   (void)user;
   if (!audio_loaded || !audio_editable || !audio_document)
      return;
   audio_add_at_cursor = FALSE;
   GtkWidget *menu = audio_add_menu_items();
   g_signal_connect(menu, "selection-done", G_CALLBACK(audio_add_menu_done), NULL);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_widget(GTK_MENU(menu), GTK_WIDGET(button), GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, NULL);
}
static void audio_canvas_menu_zoom(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint pct = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rrui-menu-action"));
   if (pct && GTK_IS_RANGE(audio_zoom_slider))
      gtk_range_set_value(GTK_RANGE(audio_zoom_slider), CLAMP((double)pct / 100., .10, 6.));
}
static void audio_canvas_menu_select(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint mode = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rrui-menu-action"));
   server_audio_view_t view;
   server_audio_view_build(&view);
   /* Evaluate against the old selection, then apply once. */
   bool wanted[AUDIO_SELECTION_CAPACITY] = {false};
   for (guint i = 0; i < view.count && i < G_N_ELEMENTS(wanted); i++) {
      const rr_gtk_graph_node_t *n = &view.nodes[i];
      gboolean connected = FALSE;
      for (guint j = 0; j < view.edge_count; j++) {
         if (view.edges[j].from == i || view.edges[j].to == i) {
            connected = TRUE;
            break;
         }
      }
      rrui_patch_select_item_t item = {
         .visible = !n->hidden,
         .selected = audio_selected_nodes[i],
         .connected = connected,
         .inactive = n->stale || n->failed
      };
      wanted[i] = rrui_patch_select_match((rrui_patch_select_mode_t)mode, item);
   }
   memcpy(audio_selected_nodes, wanted, sizeof(wanted));
   server_audio_view_clear(&view);
   gtk_widget_queue_draw(audio_canvas);
}
static void audio_canvas_menu_page(GtkMenuItem *item, gpointer unused) {
   (void)item; (void)unused;
   audio_page_edit(NULL, NULL);
}
extern void rr_gtk_routing_focus_append_menu(GtkWidget *menu,GtkWidget *page);
extern GtkWidget *rr_gtk_routing_focus_zoom_button(GtkWidget *page);
/* Declared here because the canvas menu precedes the page constructor. */
static GtkWidget *routing_page_widget;
/* Preserve the inside schematic as a normal page. No ICs are removed:
 * references and connected interface circuits must be resolved first. */
static void audio_compound_convert_normal(GtkMenuItem *item,gpointer unused) {
   (void)item;(void)unused;
   if(!audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind || !audio_lock_mine) return;
   const unsigned inside_page=audio_active_page;
   /* The destructive confirmation authorizes exactly the inspected graph. */
   g_autofree char *before_snapshot=rr_audio_route_document_format(audio_document);
   if(!before_snapshot) return;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *owner=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   rr_audio_route_ic_references_t refs={0};
   char references[2048]={0};
   if(!rr_audio_route_compound_references(audio_document,inside_page,
      &refs,references,sizeof(references))) return;
   if(refs.nested_definitions || refs.interface_circuits) {
      GtkWidget *blocked=gtk_message_dialog_new(owner,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Disconnect nested IC references and interface circuits first");
      gchar *details=g_strdup_printf(
         "%u nested references, %u connected interface circuits.\n\n%s"
         "These cannot be removed automatically. Nothing has changed.",
         refs.nested_definitions,refs.interface_circuits,references);
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(blocked),
         "%s",details);
      g_free(details);
      rr_gtk_mdi_dialog_run(GTK_DIALOG(blocked),audio_canvas);
      gtk_widget_destroy(blocked);
      return;
   }
   const gboolean destructive=refs.instances>0;
   GtkWidget *confirm=gtk_message_dialog_new(owner,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
      "Convert this IC inside page back to a normal page?");
   gchar *description=g_strdup_printf(
      "The inside schematic and its blocks will remain.\n\n"
      "%u placed instances and %u attached external cables will be affected.\n\n"
      "%s%s"
      "Changes are staged until Apply.",
      refs.instances,refs.wires,references,
      destructive?"Choose Remove Instances only if you want to delete all "
         "listed placements and their attached cables.\n\n":"");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
      "%s",description);
   g_free(description);
   gtk_dialog_add_button(GTK_DIALOG(confirm),"_Cancel",GTK_RESPONSE_CANCEL);
   if(destructive)
      gtk_dialog_add_button(GTK_DIALOG(confirm),
         "_Remove Instances and Convert",GTK_RESPONSE_ACCEPT);
   else
      gtk_dialog_add_button(GTK_DIALOG(confirm),
         "_Convert to Normal Page",GTK_RESPONSE_ACCEPT);
   gtk_dialog_set_default_response(GTK_DIALOG(confirm),GTK_RESPONSE_CANCEL);
   const gboolean yes=rr_gtk_mdi_dialog_run(GTK_DIALOG(confirm),
      audio_canvas)==GTK_RESPONSE_ACCEPT;
   gtk_widget_destroy(confirm);
   if(!yes) return;
   /* A second, distinct confirmation is required for deleting placements. */
   if(destructive) {
      GtkWidget *last=gtk_message_dialog_new(owner,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
         "Permanently remove %u IC placements and %u connected cables "
         "from the staged graph?",refs.instances,refs.wires);
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(last),
         "The reusable inside page and its blocks will be retained. "
         "All affected external placements and cables will be deleted. "
         "The edit can be undone before Apply.");
      gtk_dialog_add_buttons(GTK_DIALOG(last),
         "_Keep ICs",GTK_RESPONSE_CANCEL,
         "_Remove and Convert",GTK_RESPONSE_ACCEPT,NULL);
      gtk_dialog_set_default_response(GTK_DIALOG(last),GTK_RESPONSE_CANCEL);
      const gboolean final_yes=rr_gtk_mdi_dialog_run(GTK_DIALOG(last),
         audio_canvas)==GTK_RESPONSE_ACCEPT;
      gtk_widget_destroy(last);
      if(!final_yes) return;
   }
   if(!audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind || !audio_lock_mine ||
      audio_active_page!=inside_page) return;
   g_autofree char *current_snapshot=rr_audio_route_document_format(audio_document);
   if(!current_snapshot || strcmp(before_snapshot,current_snapshot)) {
      GtkWidget *changed=gtk_message_dialog_new(owner,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Routing changed while the IC conversion dialog was open");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(changed),
         "No changes were made. Review the current IC references and try again.");
      rr_gtk_mdi_dialog_run(GTK_DIALOG(changed),audio_canvas);
      gtk_widget_destroy(changed);
      return;
   }
   rr_audio_route_document_t *draft=g_memdup2(audio_document,sizeof(*draft));
   char error[256]={0};
   const gboolean ok=draft &&
      rr_audio_route_compound_unwrap_page_with_instances(
         draft,inside_page,destructive,error,sizeof(error));
   if(ok) {
      audio_history_capture();
      *audio_document=*draft;
      audio_dirty=TRUE;
      audio_history_capture();
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
      audio_page_fill(audio_active_page);
      audio_size_canvas();
      audio_status_set(destructive?
         "IC instances and cables removed; normal page retained. Apply pending.":
         "IC interface removed; normal page retained. Apply pending.");
   } else {
      GtkWidget *warning=gtk_message_dialog_new(owner,
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Cannot convert this IC while it is referenced or connected");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(warning),
         "%s",*error?error:"The graph was changed or cannot be safely converted.");
      rr_gtk_mdi_dialog_run(GTK_DIALOG(warning),audio_canvas);
      gtk_widget_destroy(warning);
   }
   g_free(draft);
}
static void audio_canvas_view_menu(GtkWidget *menu) {
   audio_typed_inside_interface_menu(menu);
   rrui_gtk_patch_view_menu(menu, G_CALLBACK(audio_canvas_menu_zoom),
                            G_CALLBACK(audio_canvas_menu_select),
                            G_CALLBACK(audio_canvas_menu_page), NULL);
   if(audio_document && audio_editable && audio_lock_mine) {
      for(unsigned i=0;i<audio_document->trunk_count;i++)
         if(audio_document->trunks[i].compound_page==audio_active_page) {
            rr_gtk_graph_menu_item(menu,"Convert IC to Normal Page…",
               G_CALLBACK(audio_compound_convert_normal),NULL);
            break;
         }
   }
   /* Server configuration is a context action, not another toolbar item. */
   rr_gtk_graph_menu_item(menu,"Setup Wizard…",G_CALLBACK(audio_setup_wizard),NULL);
   server_show_menu(menu,NULL);
   rr_gtk_routing_focus_append_menu(menu,routing_page_widget);
}
static void audio_add_canvas_menu(GdkEventButton *event) {
   audio_add_at_cursor = TRUE;
   audio_add_x = event ? event->x / MAX(.1, audio_zoom) : 120.;
   audio_add_y = event ? event->y / MAX(.1, audio_zoom) : 120.;
   GtkWidget *menu = gtk_menu_new();
   GtkWidget *add = gtk_menu_item_new_with_label("Add");
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(add), audio_add_menu_items());
   gtk_widget_set_sensitive(add, audio_loaded && audio_document && (audio_editable || (audio_lock_writable && !audio_lock_held)));
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), add);
   audio_canvas_view_menu(menu);
   rr_gtk_graph_canvas_settings_append(menu,
      audio_canvas ? g_object_get_data(G_OBJECT(audio_canvas),"rr-graph-settings-gear") : NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
   audio_arrange_menu(menu);
   g_signal_connect(menu, "selection-done", G_CALLBACK(audio_add_menu_done), NULL);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}

/* Long-press opens the same canvas commands as right-click, including
 * fullscreen focus mode. Keep mouse drag gestures unchanged. */
static void audio_canvas_long_press(GtkGestureLongPress *gesture,
                                    gdouble x,gdouble y,gpointer unused) {
   (void)x; (void)y; (void)unused;
   if (!audio_canvas_is_active(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture))))
      return;
   GdkEvent *event=gtk_get_current_event();
   audio_add_canvas_menu((GdkEventButton *)event);
   if (event) gdk_event_free(event);
   gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
}
static void audio_menu_talkback(GtkMenuItem *item, gpointer user) {
   (void)user;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1;
   if (!audio_loaded || !audio_editable || !audio_rigs || index >= audio_rigs->len) {
      return;
   }
   const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, index);
   rr_audio_route_rig_t *rig = audio_edit_override(view->id);
   if (!rig) {
      return;
   }
   /* This is a transport-worker fan-out setting, not an audio feedback
    * wire or permission to transmit. fwdsp itself still manages codecs. */
   rig->state.talkback_to_codec = !rig->state.talkback_to_codec;
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   if (audio_status) {
      audio_status_set( "Decoded talkback fan-out staged; APPLY to update fwdsp feed.");
   }
}
static void audio_menu_reset(GtkMenuItem *item, gpointer user) {
   (void)user;
   guint rig_index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1;
   guint slot = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "slot")) - 1;
   if (rig_index >= audio_rigs->len || slot >= SB_COUNT) {
      return;
   }
   const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
   rr_audio_route_rig_t *rig = audio_edit_override(view->id);
   if (!rig) {
      return;
   }
   rig->placed[slot] = false;
   audio_dirty = TRUE;
   audio_size_canvas();
}
static void audio_menu_item_data(GtkWidget *item, guint rig_index, guint slot) {
   g_object_set_data(G_OBJECT(item), "rig", GUINT_TO_POINTER(rig_index + 1));
   g_object_set_data(G_OBJECT(item), "slot", GUINT_TO_POINTER(slot + 1));
}
/* The PTT gate is a backend property. No synthetic source block or cable.
 * The server still requires an authorized PTT lease and safety interlocks. */
static void audio_menu_ptt_gate(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint rig_index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig")) - 1u;
   if (!audio_editable || !audio_loaded || !audio_rigs || rig_index >= audio_rigs->len)
      return;
   const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
   rr_audio_route_rig_t *rig = audio_edit_override(view->id);
   if (!rig)
      return;
   rr_audio_route_state_t before = rig->state;
   rig->state.ptt_control_enabled = !before.ptt_control_enabled;
   rr_audio_route_matrix_t matrix;
   if (!rr_audio_route_compile_matrix(&rig->state, &matrix)) {
      rig->state = before;
      audio_status_set("PTT gate change rejected by routing validation.");
      return;
   }
   audio_dirty = TRUE;
   gtk_widget_queue_draw(audio_canvas);
   audio_status_set("Rig PTT gate staged; APPLY to change the live server.");
}
/* Backend deletion is not a canvas decoration. The destination server owns
 * its registry, persistent configuration, media channels and revision. */
static void audio_delete_rig(guint index) {
   if (!audio_editable || !audio_loaded || audio_dirty || *audio_pending_kind ||
       !audio_rigs || index >= audio_rigs->len || !audio_document) {
      audio_status_set("Apply or discard staged changes before deleting a rig.");
      return;
   }
   const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, index);
   rr_audio_route_document_t *preview = g_memdup2(audio_document, sizeof(*preview));
   gboolean valid = preview &&
      rr_audio_route_document_remove_rig(preview, rig->id, rig->alias);
   g_free(preview);
   if (!valid) {
      audio_status_set("Cannot safely remove this rig and its dependent graph edges.");
      return;
   }
   char title[160], warning[512], confirmation[128];
   g_snprintf(title, sizeof(title), "Delete rig %s?", rig->alias);
   g_snprintf(warning, sizeof(warning),
      "Permanently remove rig %s and its:\n"
      "backend, VFOs, modem blocks, RX/TX routes,\n"
      "room bindings and media channels.\n\n"
      "Shared sound devices and unrelated rigs will be preserved.\n"
      "This cannot be undone.",
      rig->alias);
   g_snprintf(confirmation, sizeof(confirmation), "DELETE %s", rig->alias);
   rrui_confirm_spec_t prompt = {
      .title = title,
      .summary = warning,
      .impact = "All active streams for this rig will be disconnected.",
      .target = audio_view_identity(),
      .required_role = "owner or superadmin",
      .confirmation = confirmation,
      .severity = RRUI_CONFIRM_PRIVILEGED
   };
   if (!rr_gtk_confirm_operation(NULL, &prompt)) {
      return;
   }
   char revision[40];
   g_snprintf(revision, sizeof(revision), "%" G_GINT64_FORMAT, audio_revision);
   if (routing_admin_command_event(audio_status, audio_profile, "rig-delete",
                                    revision, rig->id, NULL)) {
      audio_pending_start("delete");
      audio_status_set("Deleting rig on owning server; awaiting confirmation…");
   }
}
static void audio_menu_delete_rig(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint n = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "rig"));
   if (n) {
      audio_delete_rig(n - 1u);
   }
}
static void audio_block_menu(GdkEventButton *event, guint rig_index, guint slot) {
   if (!audio_editable || !audio_loaded || !audio_rigs || rig_index >= audio_rigs->len || slot >= SB_COUNT) {
      return;
   }
   GtkWidget *menu = gtk_menu_new();
   const rr_server_audio_rig_view_t *property_rig=g_ptr_array_index(audio_rigs,rig_index);
   gchar *property_id=g_strdup_printf("rig.%s",property_rig->id);
   audio_graph_properties_append(menu,property_id);
   g_free(property_id);
   GPtrArray *wire_choices = g_ptr_array_new();
   guint src = SB_COUNT;
   if (slot == SB_GAIN_CODEC || slot == SB_GAIN_SERIAL) {
      src = SB_RX_16;
   } else if (slot == SB_TX_16) {
      src = SB_NET_TX;
   } else if (slot == SB_TX_HQ) {
      src = SB_RX_HQ;
   }
   if (src < SB_COUNT) {
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(rig->id);
      GtkWidget *item = gtk_menu_item_new_with_label(audio_link_on(&state, src, slot) ? "Disconnect live input" : "Connect live input");
      audio_menu_item_data(item, rig_index, slot);
      g_object_set_data(G_OBJECT(item), "src", GUINT_TO_POINTER(src + 1));
      g_object_set_data(G_OBJECT(item), "dst", GUINT_TO_POINTER(slot + 1));
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_toggle), NULL);
      g_ptr_array_add(wire_choices, item);
   }
   if (slot == SB_RIG) {
      const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(view->id);
      GtkWidget *gate = gtk_menu_item_new_with_label(state.ptt_control_enabled
         ? "Disable authorized PTT gate" : "Enable authorized PTT gate");
      audio_menu_item_data(gate, rig_index, slot);
      g_signal_connect(gate, "activate", G_CALLBACK(audio_menu_ptt_gate), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), gate);
   }
   if (slot == SB_GAIN_CODEC) {
      const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(view->id);
      GtkWidget *item =
         gtk_menu_item_new_with_label(state.aux_to_transport ? "Disconnect modem PCM output → network mixer" : "Connect modem PCM output → network mixer");
      audio_menu_item_data(item, rig_index, slot);
      g_object_set_data(G_OBJECT(item), "src", GUINT_TO_POINTER(SB_SERIAL + 1));
      g_object_set_data(G_OBJECT(item), "dst", GUINT_TO_POINTER(SB_GAIN_CODEC + 1));
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_toggle), NULL);
      g_ptr_array_add(wire_choices, item);
   }
   if (slot == SB_TX_16) {
      const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(view->id);
      GtkWidget *item = gtk_menu_item_new_with_label(state.aux_to_playback ? "Disconnect modem PCM → HQ playback" : "Connect modem PCM → HQ playback");
      audio_menu_item_data(item, rig_index, slot);
      g_object_set_data(G_OBJECT(item), "src", GUINT_TO_POINTER(SB_SERIAL + 1));
      g_object_set_data(G_OBJECT(item), "dst", GUINT_TO_POINTER(SB_TX_16 + 1));
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_toggle), NULL);
      g_ptr_array_add(wire_choices, item);
   }
   if (slot == SB_GAIN_SERIAL) {
      const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(view->id);
      GtkWidget *item = gtk_menu_item_new_with_label(state.talkback_to_serial ? "Disconnect network TX PCM → modem" : "Connect network TX PCM → modem");
      audio_menu_item_data(item, rig_index, slot);
      g_object_set_data(G_OBJECT(item), "src", GUINT_TO_POINTER(SB_NET_TX + 1));
      g_object_set_data(G_OBJECT(item), "dst", GUINT_TO_POINTER(SB_GAIN_SERIAL + 1));
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_toggle), NULL);
      g_ptr_array_add(wire_choices, item);
   }
   if (slot == SB_NET_TX) {
      const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, rig_index);
      rr_audio_route_state_t state = audio_rig_state(view->id);
      GtkWidget *item = gtk_menu_item_new_with_label(state.talkback_to_codec ? "Stop relaying decoded talker audio to network listeners"
                                                                             : "Relay decoded talker audio to network listeners");
      audio_menu_item_data(item, rig_index, slot);
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_talkback), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   }
   if (slot == SB_RIG) {
      GtkWidget *backend = gtk_menu_item_new_with_label("Backend Properties");
      audio_menu_item_data(backend, rig_index, slot);
      g_signal_connect(backend, "activate", G_CALLBACK(audio_menu_backend), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), backend);
      const rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, rig_index);
      GtkWidget *toggle = gtk_menu_item_new_with_label(rig->backend_enabled ? "Disable rig" : "Enable rig");
      audio_menu_item_data(toggle, rig_index, slot);
      g_signal_connect(toggle, "activate", G_CALLBACK(audio_menu_rig_enabled), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), toggle);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
      GtkWidget *remove = gtk_menu_item_new_with_label("Delete Rig");
      audio_menu_item_data(remove, rig_index, slot);
      g_signal_connect(remove, "activate", G_CALLBACK(audio_menu_delete_rig), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), remove);
      /* Physical mic/speaker selection lives exclusively in Sound Card
       * blocks. The rig backend owns only CAT/PTT/control ports. */
   }

   if (slot == SB_GAIN_CODEC || slot == SB_GAIN_SERIAL) {
      GtkWidget *item = gtk_menu_item_new_with_label("Set gain");
      audio_menu_item_data(item, rig_index, slot);
      g_signal_connect(item, "activate", G_CALLBACK(audio_menu_gain), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   }
   GtkWidget *reset = gtk_menu_item_new_with_label("Reset block position");
   audio_menu_item_data(reset, rig_index, slot);
   g_signal_connect(reset, "activate", G_CALLBACK(audio_menu_reset), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), reset);
   server_audio_view_t graph;
   server_audio_view_build(&graph);
   guint node = rig_index * SB_COUNT + slot;
   if (node < graph.count) {
      audio_page_menu_append(menu, graph.ids[node]);
   }
   server_audio_view_clear(&graph);
   audio_wire_choices_append(audio_append_wire_actions(menu, rig_index * SB_COUNT + slot), wire_choices);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
static void audio_modem_menu_toggle(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "modem")) - 1;
   guint destination = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "destination")) - 1;
   if (!audio_modems || index >= audio_modems->len) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, index);
   bool network = false, playback = false;
   rr_audio_route_document_modem_state(audio_document, worker->rig_uuid, worker->name, &network, &playback);
   gboolean current = destination == SB_GAIN_CODEC ? network : playback;
   audio_modem_link_edit(index, destination, !current);
}
static void audio_modem_menu_inherit(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "modem")) - 1;
   if (!audio_editable || !audio_document || !audio_modems || index >= audio_modems->len) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, index);
   for (unsigned i = 0; i < audio_document->modem_count; i++) {
      rr_audio_route_modem_t *entry = &audio_document->modems[i];
      if (!strcmp(entry->rig_uuid, worker->rig_uuid) && !strcmp(entry->name, worker->name)) {
         if (entry->placed) {
            /* Reset PCM links without discarding a saved block position. */
            entry->inherit_routing = true;
            entry->hq_input = true;
         } else {
            const unsigned remaining = audio_document->modem_count - i - 1;
            if (remaining) {
               memmove(&audio_document->modems[i], &audio_document->modems[i + 1], remaining * sizeof(audio_document->modems[0]));
            }
            audio_document->modem_count--;
            memset(&audio_document->modems[audio_document->modem_count], 0, sizeof(audio_document->modems[0]));
         }
         audio_dirty = TRUE;
         gtk_widget_queue_draw(audio_canvas);
         audio_status_set( "Rig PCM defaults restored for this worker; Apply to commit.");
         return;
      }
   }
}
static void audio_modem_menu_reset(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "modem")) - 1;
   if (!audio_editable || !audio_document || !audio_modems || index >= audio_modems->len) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, index);
   rr_audio_route_modem_t *entry = rr_audio_route_document_modem(audio_document, worker->rig_uuid, worker->name, false);
   if (!entry || !entry->placed) {
      return;
   }
   if (entry->inherit_routing) {
      /* No explicit cables remain: discard the layout-only record. */
      const unsigned i = (unsigned)(entry - audio_document->modems);
      const unsigned remaining = audio_document->modem_count - i - 1;
      if (remaining) {
         memmove(&audio_document->modems[i], &audio_document->modems[i + 1], remaining * sizeof(audio_document->modems[0]));
      }
      audio_document->modem_count--;
      memset(&audio_document->modems[audio_document->modem_count], 0, sizeof(audio_document->modems[0]));
   } else {
      entry->placed = false;
   }
   audio_dirty = TRUE;
   audio_size_canvas();
}
static void audio_modem_block_menu(GdkEventButton *event, guint index) {
   if (!audio_editable || !audio_modems || index >= audio_modems->len) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, index);
   bool network = false, playback = false;
   rr_audio_route_document_modem_state(audio_document, worker->rig_uuid, worker->name, &network, &playback);
   if (g_str_has_prefix(worker->name, "rrs.")) {
      network = playback = false;
      for (unsigned i = 0; i < audio_document->modem_count; i++) {
         const rr_audio_route_modem_t *m = &audio_document->modems[i];
         if (!strcmp(m->name, worker->name) && !strcmp(m->rig_uuid, worker->rig_uuid) && !m->inherit_routing) {
            network = m->network;
            playback = m->playback;
            break;
         }
      }
   }
   GtkWidget *menu = gtk_menu_new();
   if(audio_document) for(unsigned i=0;i<audio_document->modem_count;i++) {
      const rr_audio_route_modem_t *candidate=&audio_document->modems[i];
      if(!strcmp(candidate->rig_uuid,worker->rig_uuid) &&
         !strcmp(candidate->name,worker->name)) {
         gchar *property_id=g_strdup_printf("modem.%u",i);
         audio_graph_properties_append(menu,property_id);
         g_free(property_id);
         break;
      }
   }
   GPtrArray *wire_choices = g_ptr_array_new();
   const guint destinations[] = {SB_GAIN_CODEC, SB_TX_16};
   for (guint i = 0; i < G_N_ELEMENTS(destinations); i++) {
      const gboolean active = i == 0 ? network : playback;
      const char *label = i == 0 ? (active ? "Disconnect PCM OUT → network mixer" : "Connect PCM OUT → network mixer")
                                 : (active ? "Disconnect PCM OUT → HQ playback" : "Connect PCM OUT → HQ playback");
      GtkWidget *item = gtk_menu_item_new_with_label(label);
      g_object_set_data(G_OBJECT(item), "modem", GUINT_TO_POINTER(index + 1));
      g_object_set_data(G_OBJECT(item), "destination", GUINT_TO_POINTER(destinations[i] + 1));
      gtk_widget_set_sensitive(item, worker->is_sdr || (worker->online && worker->pcm_output));
      g_signal_connect(item, "activate", G_CALLBACK(audio_modem_menu_toggle), NULL);
      g_ptr_array_add(wire_choices, item);
   }
   if (!g_str_has_prefix(worker->name, "rrs.")) {
      GtkWidget *inherit = gtk_menu_item_new_with_label("Inherit this rig's PCM routing");
      g_object_set_data(G_OBJECT(inherit), "modem", GUINT_TO_POINTER(index + 1));
      g_signal_connect(inherit, "activate", G_CALLBACK(audio_modem_menu_inherit), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), inherit);
   }
   GtkWidget *reset = gtk_menu_item_new_with_label("Reset block position");
   g_object_set_data(G_OBJECT(reset), "modem", GUINT_TO_POINTER(index + 1));
   g_signal_connect(reset, "activate", G_CALLBACK(audio_modem_menu_reset), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), reset);
   server_audio_view_t view;
   server_audio_view_build(&view);
   guint node = audio_rigs->len * SB_COUNT + index;
   if (node < view.count) {
      audio_page_menu_append(menu, view.ids[node]);
   }
   server_audio_view_clear(&view);
   audio_wire_choices_append(audio_append_wire_actions(menu, audio_rigs->len * SB_COUNT + index), wire_choices);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
/* Pick the same cubic as gtk.graph draws, in unzoomed canvas units.
 * Sampling short segments handles backward cables and user-selected sag.
 * Pin/endcap hits are deliberately left to ordinary block interaction. */
static const rr_gtk_graph_port_t *audio_wire_port(const rr_gtk_graph_node_t *node, gboolean output, unsigned ordinal) {
   if (!node || !node->ports) {
      return NULL;
   }
   unsigned seen = 0;
   const rr_gtk_graph_port_t *first = NULL;
   for (guint i = 0; i < node->port_count; i++) {
      const rr_gtk_graph_port_t *port = &node->ports[i];
      if (port->output != output || port->signal != RR_GTK_GRAPH_SIGNAL_AUDIO) {
         continue;
      }
      if (!first) {
         first = port;
      }
      if (seen++ == ordinal) {
         return port;
      }
   }
   return first;
}
static gint audio_wire_hit_mode(const server_audio_view_t *v, double x, double y, gboolean inspect_all) {
   if (!v || !v->edge_count) {
      return -1;
   }
   gboolean *eligible = g_new(gboolean, v->edge_count);
   for (guint i = 0; i < v->edge_count; i++) {
      eligible[i] = !v->edges[i].trunk_pair &&
         (inspect_all || v->edges[i].kind == RR_GTK_GRAPH_NORMAL);
   }
   const gboolean previous = rr_gtk_graph_rackbay_style();
   rr_gtk_graph_set_rackbay_style(server_rackbay_view);
   const gint hit = rr_gtk_graph_pick_wire(v->nodes, v->count,
      v->edges, v->edge_count, eligible, x, y, 10.);
   rr_gtk_graph_set_rackbay_style(previous);
   g_free(eligible);
   return hit;
}
static gboolean audio_server_link_edit(const server_audio_view_t *v,
   guint from,guint source_pin,guint to,guint target_pin,gboolean enable);
static gint audio_wire_hit(const server_audio_view_t *v, double x, double y) {
   return audio_wire_hit_mode(v,x,y,TRUE);
}
static gboolean audio_trunk_disconnect(const server_audio_view_t *view, guint edge);
static gboolean audio_wire_disconnect(const server_audio_view_t *v, guint index) {
   if (!v || index >= v->edge_count || !audio_editable) {
      return FALSE;
   }
   const rr_gtk_graph_edge_t *edge = &v->edges[index];
   if (edge->trunk_pair || edge->from >= v->count || edge->to >= v->count) {
      return FALSE;
   }
   const guint trunk_base = audio_trunk_base();
   const guint trunk_end = trunk_base + (audio_document ? audio_document->trunk_count * 2u : 0u);
   if ((edge->from >= trunk_base && edge->from < trunk_end) ||
       (edge->to >= trunk_base && edge->to < trunk_end)) {
      return audio_trunk_disconnect(v, index);
   }
   if (edge->exact_ports) {
      return audio_server_link_edit(v, edge->from, edge->from_port,
                                    edge->to, edge->to_port, FALSE);
   }
   if (!audio_rigs) return FALSE;
   if (audio_sdr_edge_edit(edge->from, edge->to, FALSE)) {
      return TRUE;
   }
   const guint fixed = audio_rigs->len * SB_COUNT;
   const guint modem_count = audio_modems ? audio_modems->len : 0;
   const guint sink_base = fixed + modem_count;
   if (edge->from >= fixed && edge->from < sink_base && edge->to < fixed) {
      return audio_modem_link_edit(edge->from - fixed, edge->to % SB_COUNT, FALSE);
   }
   if (edge->from < fixed && edge->to >= fixed && edge->to < sink_base && edge->from % SB_COUNT == SB_RX_HQ && edge->to_port == 2) {
      return audio_modem_hq_link_edit(edge->to - fixed, FALSE);
   }
   if (edge->from < fixed && edge->to >= fixed && edge->to < sink_base && edge->from % SB_COUNT == SB_GAIN_SERIAL) {
      guint owner = 0;
      double mx, my;
      if (audio_modem_position(edge->to - fixed, &mx, &my, &owner) && owner == edge->from / SB_COUNT &&
          !((rr_server_audio_modem_view_t *)g_ptr_array_index(audio_modems, edge->to - fixed))->is_sdr) {
         return audio_link_edit(owner, SB_GAIN_SERIAL, SB_SERIAL, FALSE);
      }
   }
   if (edge->from < fixed && edge->to < fixed && edge->from / SB_COUNT == edge->to / SB_COUNT) {
      return audio_link_edit(edge->from / SB_COUNT, edge->from % SB_COUNT, edge->to % SB_COUNT, FALSE);
   }
   return FALSE;
}
/* Menus survive draft refreshes: never retain a view's array indices. */
typedef struct {
   char *from, *to, *out, *in;
   rr_gtk_graph_edge_t edge;
} audio_wire_choice_t;
static void audio_wire_choice_free(gpointer data) {
   audio_wire_choice_t *c = data;
   g_free(c->from);
   g_free(c->to);
   g_free(c->out);
   g_free(c->in);
   g_free(c);
}
static void audio_wire_choice_activate(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   const audio_wire_choice_t *c = g_object_get_data(G_OBJECT(item), "wire-choice");
   if (!c || !audio_editable || !audio_lock_mine) {
      audio_status_set("Acquire the routing lock before disconnecting.");
      return;
   }
   server_audio_view_t v;
   server_audio_view_build(&v);
   gboolean removed = FALSE;
   for (guint i = 0; i < v.edge_count; i++) {
      const rr_gtk_graph_edge_t *e = &v.edges[i];
      if (e->trunk_pair || e->from >= v.count || e->to >= v.count ||
          g_strcmp0(v.ids[e->from], c->from) || g_strcmp0(v.ids[e->to], c->to) ||
          e->kind != c->edge.kind || e->exact_ports != c->edge.exact_ports) {
         continue;
      }
      if (e->exact_ports) {
         if (e->from_port >= v.nodes[e->from].port_count ||
             e->to_port >= v.nodes[e->to].port_count ||
             g_strcmp0(v.nodes[e->from].ports[e->from_port].name, c->out) ||
             g_strcmp0(v.nodes[e->to].ports[e->to_port].name, c->in) ||
             (e->from_port != c->edge.from_port || e->to_port != c->edge.to_port)) {
            continue;
         }
      } else if (e->src_pin != c->edge.src_pin || e->dst_pin != c->edge.dst_pin) {
         continue;
      }
      removed = audio_wire_disconnect(&v, i);
      break;
   }
   server_audio_view_clear(&v);
   audio_status_set(removed ? "Cable disconnected in draft; Apply pending." :
                              "Cable no longer exists or disconnect was rejected; existing routes preserved.");
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
static gboolean audio_wire_choice_add(GtkWidget *menu, const server_audio_view_t *v, guint index) {
   if (index >= v->edge_count) {
      return FALSE;
   }
   const rr_gtk_graph_edge_t *e = &v->edges[index];
   if (e->trunk_pair || e->from >= v->count || e->to >= v->count ||
       !v->ids[e->from] || !v->ids[e->to]) {
      return FALSE;
   }
   audio_wire_choice_t *c = g_new0(audio_wire_choice_t, 1);
   c->from = g_strdup(v->ids[e->from]);
   c->to = g_strdup(v->ids[e->to]);
   c->edge = *e;
   if (e->exact_ports && e->from_port < v->nodes[e->from].port_count &&
       e->to_port < v->nodes[e->to].port_count) {
      c->out = g_strdup(v->nodes[e->from].ports[e->from_port].name);
      c->in = g_strdup(v->nodes[e->to].ports[e->to_port].name);
   }
   char *label = g_strdup_printf("Disconnect %s%s%s → %s%s%s",
      c->from, c->out ? " / " : "", c->out ? c->out : "",
      c->to, c->in ? " / " : "", c->in ? c->in : "");
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   g_free(label);
   g_object_set_data_full(G_OBJECT(item), "wire-choice", c, audio_wire_choice_free);
   g_signal_connect(item, "activate", G_CALLBACK(audio_wire_choice_activate), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   return TRUE;
}
static gboolean audio_wire_context_menu(const server_audio_view_t *v, GdkEventButton *event,
                                         double x, double y) {
   gint wire = audio_wire_hit(v, x, y);
   if (wire < 0) {
      return FALSE;
   }
   GtkWidget *menu = gtk_menu_new();
   if (!audio_wire_choice_add(menu, v, (guint)wire)) {
      gtk_widget_destroy(menu);
      return FALSE;
   }
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
   return TRUE;
}
/* Server routing keeps an editable draft. A right-click wire operation
 * must go through its existing permission-checked document editor, never
 * through client PCM requests. Capture names, not graph-array addresses. */
static GPtrArray *audio_wire_menu_roots(guint node) {
   server_audio_view_t view;
   server_audio_view_build(&view);
   GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
   gboolean group = node < view.count && node < G_N_ELEMENTS(audio_selected_nodes) && audio_selected_nodes[node];
   if (group) {
      for (guint i = 0; i < view.count && i < G_N_ELEMENTS(audio_selected_nodes); i++) {
         if (audio_selected_nodes[i] && view.ids[i]) {
            g_ptr_array_add(ids, g_strdup(view.ids[i]));
         }
      }
   } else if (node < view.count && view.ids[node]) {
      g_ptr_array_add(ids, g_strdup(view.ids[node]));
   }
   server_audio_view_clear(&view);
   return ids;
}
static guint audio_wire_menu_count(GPtrArray *roots, server_audio_view_t *view, gboolean *can_disconnect) {
   guint count = 0;
   GHashTable *set = g_hash_table_new(g_str_hash, g_str_equal);
   for (guint j = 0; j < roots->len; j++) {
      g_hash_table_add(set, g_ptr_array_index(roots, j));
   }
   for (guint i = 0; i < view->edge_count; i++) {
      const rr_gtk_graph_edge_t *e = &view->edges[i];
      if (e->trunk_pair || e->from >= view->count || e->to >= view->count) {
         continue;
      }
      if (g_hash_table_contains(set, view->ids[e->from]) || g_hash_table_contains(set, view->ids[e->to])) {
         count++;
      }
   }
   g_hash_table_destroy(set);
   if (can_disconnect) {
      *can_disconnect = audio_editable && count > 0;
   }
   return count;
}
static void audio_wire_menu_highlight(GtkCheckMenuItem *item, gpointer unused) {
   (void)unused;
   GPtrArray *ids = g_object_get_data(G_OBJECT(item), "rr-server-wire-ids");
   if (!ids) {
      return;
   }
   if (!server_wire_highlights) {
      server_wire_highlights = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   }
   gboolean active = gtk_check_menu_item_get_active(item);
   for (guint i = 0; i < ids->len; i++) {
      const char *id = g_ptr_array_index(ids, i);
      if (active) {
         g_hash_table_add(server_wire_highlights, g_strdup(id));
      } else {
         g_hash_table_remove(server_wire_highlights, id);
      }
   }
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
static void audio_wire_menu_disconnect_all(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!audio_editable || !audio_loaded || !audio_document) {
      return;
   }
   GPtrArray *ids = g_object_get_data(G_OBJECT(item), "rr-server-wire-ids");
   if (!ids || !ids->len) {
      return;
   }
   server_audio_view_t graph;
   server_audio_view_build(&graph);
   gboolean can_disconnect = FALSE;
   guint count = audio_wire_menu_count(ids, &graph, &can_disconnect);
   if (!can_disconnect) {
      server_audio_view_clear(&graph);
      return;
   }
   GtkWidget *top = audio_canvas ? gtk_widget_get_toplevel(audio_canvas) : NULL;
   GtkWidget *dialog = gtk_message_dialog_new(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                              GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "Disconnect %u server routing wire%s?", count, count == 1 ? "" : "s");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "Only editable links will be disconnected in the current draft. "
                                                                        "Fixed internal links remain unchanged. Use APPLY to commit.");
   gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL, "_Disconnect", GTK_RESPONSE_ACCEPT, NULL);
   gint response = rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
   gtk_widget_destroy(dialog);
   if (response != GTK_RESPONSE_ACCEPT) {
      server_audio_view_clear(&graph);
      return;
   }
   GHashTable *set = g_hash_table_new(g_str_hash, g_str_equal);
   for (guint j = 0; j < ids->len; j++) {
      g_hash_table_add(set, g_ptr_array_index(ids, j));
   }
   guint removed = 0;
   /* A reverse walk avoids skipping draft edges removed from contiguous
    * arrays; the immutable view still identifies their original endpoints. */
   for (gint i = (gint)graph.edge_count - 1; i >= 0; i--) {
      const rr_gtk_graph_edge_t *e = &graph.edges[i];
      if (e->from >= graph.count || e->to >= graph.count) {
         continue;
      }
      if (!g_hash_table_contains(set, graph.ids[e->from]) && !g_hash_table_contains(set, graph.ids[e->to])) {
         continue;
      }
      const guint base = audio_trunk_base();
      const guint end = base + audio_document->trunk_count * 2u;
      if (e->trunk_pair || (e->from >= base && e->from < end) ||
          (e->to >= base && e->to < end)) {
         continue; /* Trunk circuit indices can shift during a draft edit. */
      }
      if (audio_wire_disconnect(&graph, (guint)i)) {
         removed++;
      }
   }
   g_hash_table_unref(set);
   server_audio_view_clear(&graph);
   if (audio_status) {
      char *status_text = g_strdup_printf("%u of %u selected server wires disconnected in draft. "
                                          "APPLY to commit.",
                                          removed, count);
      audio_status_set( status_text);
      g_free(status_text);
   }
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}
/* Layout-only edits of the draft; the server graph is not changed until Apply. */
static void audio_arrange_set_position(guint n, double x, double y) {
   if (!audio_document || !audio_rigs) return;
   const guint rigs=audio_rigs->len * SB_COUNT;
   const guint modems=audio_modems ? audio_modems->len : 0;
   const guint sink_base=rigs+modems;
   x=MAX(0.,x); y=MAX(0.,y);
   if (n<rigs) {
      const rr_server_audio_rig_view_t *view=g_ptr_array_index(audio_rigs,n/SB_COUNT);
      rr_audio_route_rig_t *rig=audio_edit_override(view->id);
      if (!rig) return;
      const guint slot=n%SB_COUNT;
      rig->x[slot]=x; rig->y[slot]=y; rig->placed[slot]=true;
   } else if (n<sink_base) {
      const rr_server_audio_modem_view_t *worker=g_ptr_array_index(audio_modems,n-rigs);
      if (worker->is_sdr) {
         rr_audio_route_sdr_t *slice=rr_audio_route_document_sdr(audio_document,worker->name,true);
         if (!slice) return;
         slice->x[0]=x; slice->y[0]=y; slice->placed[0]=true;
      } else {
         const gboolean existed=rr_audio_route_document_modem(audio_document,worker->rig_uuid,worker->name,false)!=NULL;
         rr_audio_route_modem_t *modem=rr_audio_route_document_modem(audio_document,worker->rig_uuid,worker->name,true);
         if (!modem) return;
         if (!existed) modem->inherit_routing=true;
         modem->x=x; modem->y=y; modem->placed=true;
      }
   } else if (n>=audio_trunk_base()+audio_document->trunk_count*2u &&
              n<audio_trunk_base()+audio_document->trunk_count*2u+srvgpio_controller_count()) {
      srvgpio_controller_move(n-(audio_trunk_base()+audio_document->trunk_count*2u),x,y);
      return;
   } else if (audio_tone_index(n, NULL)) {
      rr_audio_route_tone_t *tone = &audio_document->tones[n - audio_tone_base()];
      tone->x = x;
      tone->y = y;
   } else if (n>=audio_trunk_base()) {
      const guint relative=n-audio_trunk_base(), ti=relative/2, side=relative%2;
      if (ti>=audio_document->trunk_count) return;
      audio_document->trunks[ti].x[side]=x;
      audio_document->trunks[ti].y[side]=y;
   } else if (n>=audio_capture_base() && n<audio_capture_base()+audio_document->capture_count) {
      rr_audio_route_capture_node_t *card=&audio_document->captures[n-audio_capture_base()];
      card->x=x; card->y=y;
      if (card->sink_ref && card->sink_ref<=audio_document->sink_count) {
         rr_audio_route_sink_node_t *sink=&audio_document->sinks[card->sink_ref-1];
         sink->x=x; sink->y=y;
      }
   } else {
      guint modem_index=0,part=0;
      if (!audio_sdr_node(n,&modem_index,&part)) return;
      const rr_server_audio_modem_view_t *worker=g_ptr_array_index(audio_modems,modem_index);
      rr_audio_route_sdr_t *slice=rr_audio_route_document_sdr(audio_document,worker->name,true);
      if (!slice) return;
      slice->x[part]=x; slice->y[part]=y; slice->placed[part]=true;
   }
   audio_dirty=TRUE;
}
static void audio_arrange_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!audio_editable || !audio_document) return;
   server_audio_view_t view;
   server_audio_view_build(&view);
   const guint count=MIN(view.count,G_N_ELEMENTS(audio_selected_nodes));
   guint *indices=g_new(guint,count);
   rrui_patch_arrange_box_t *boxes=g_new(rrui_patch_arrange_box_t,count);
   guint n=0;
   for (guint i=0;i<count;++i) {
      if (!audio_selected_nodes[i] || view.nodes[i].hidden) continue;
      indices[n]=i;
      boxes[n++]=(rrui_patch_arrange_box_t){view.nodes[i].x,view.nodes[i].y,
                                             RR_GTK_GRAPH_NODE_W,rr_gtk_graph_node_height(&view.nodes[i])};
   }
   if (n>=2 && rrui_patch_arrange(boxes,n,
      (rrui_patch_arrange_action_t)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item),"rr-arrange-action")),20.)) {
      for (guint i=0;i<n;++i) audio_arrange_set_position(indices[i],boxes[i].x,boxes[i].y);
      audio_size_canvas();
      gtk_widget_queue_draw(audio_canvas);
   }
   g_free(indices); g_free(boxes);
   server_audio_view_clear(&view);
}
static void audio_arrange_menu(GtkWidget *menu) {
   if (!audio_editable) return;
   guint count = 0;
   for (guint i = 0; i < G_N_ELEMENTS(audio_selected_nodes); i++)
      if (audio_selected_nodes[i]) count++;
   if (count < 2) return;
   rrui_gtk_patch_arrange_menu(menu,G_CALLBACK(audio_arrange_action),NULL);
}
static GtkWidget *audio_append_wire_actions(GtkWidget *menu, guint node) {
   audio_arrange_menu(menu);
   GPtrArray *ids = audio_wire_menu_roots(node);
   server_audio_view_t view;
   server_audio_view_build(&view);
   gboolean can_disconnect = FALSE;
   guint links = audio_wire_menu_count(ids, &view, &can_disconnect);
   server_audio_view_clear(&view);
   gboolean highlighted = ids->len > 0 && server_wire_highlights;
   for (guint i = 0; highlighted && i < ids->len; i++) {
      if (!g_hash_table_contains(server_wire_highlights,
                                 g_ptr_array_index(ids,i))) highlighted = FALSE;
   }
   rrui_patch_menu_state_t policy = {
      .selected_blocks=ids->len, .adjacent_links=links,
      .editable=audio_editable, .autorouter_available=FALSE,
      .all_clonable=FALSE
   };
   rrui_gtk_patch_wire_items_t ui = rrui_gtk_patch_wires_menu(
      menu,policy,can_disconnect,highlighted,
      G_CALLBACK(audio_wire_menu_disconnect_all),
      G_CALLBACK(audio_wire_menu_highlight),NULL,NULL);
   g_object_set_data_full(G_OBJECT(ui.disconnect),"rr-server-wire-ids",
       g_ptr_array_ref(ids),(GDestroyNotify)g_ptr_array_unref);
   g_object_set_data_full(G_OBJECT(ui.highlight),"rr-server-wire-ids",
       g_ptr_array_ref(ids),(GDestroyNotify)g_ptr_array_unref);
   gtk_widget_set_tooltip_text(ui.duplicate,
      "Server-owned hardware, SDR and transport nodes cannot be duplicated "
      "without a server-side instance factory.");
   g_ptr_array_unref(ids);
   return gtk_widget_get_parent(ui.disconnect); /* Shared Wires submenu. */
}
/* Append specialist Connect/Disconnect items into the same shared Wires
 * submenu as Disconnect All and Highlight, preserving their callbacks. */
static gint audio_wire_choice_compare(gconstpointer a, gconstpointer b) {
   const GtkWidget *left = *(GtkWidget *const *)a;
   const GtkWidget *right = *(GtkWidget *const *)b;
   return g_utf8_collate(gtk_menu_item_get_label(GTK_MENU_ITEM((gpointer)left)),
                         gtk_menu_item_get_label(GTK_MENU_ITEM((gpointer)right)));
}
static void audio_wire_choices_append(GtkWidget *wires, GPtrArray *choices) {
   /* Alphabetize within the cable-action group, without rearranging
    * Properties, navigation, or destructive menu entries. */
   if (choices && choices->len > 1) {
      g_ptr_array_sort(choices, audio_wire_choice_compare);
   }
   for (guint i = 0; choices && i < choices->len; i++) {
      GtkWidget *item = g_ptr_array_index(choices, i);
      if (GTK_IS_MENU_SHELL(wires))
         gtk_menu_shell_append(GTK_MENU_SHELL(wires), item);
      else
         gtk_widget_destroy(item);
   }
   if (choices) g_ptr_array_unref(choices);
}
static void audio_marquee_update(void) {
   if (!audio_marquee_active || !audio_rigs) {
      return;
   }
   server_audio_view_t view;
   server_audio_view_build(&view);
   const guint fixed = MIN(view.count, G_N_ELEMENTS(audio_selected_nodes));
   for (guint i = 0; i < fixed && i < view.count; i++) {
      const rr_gtk_graph_node_t *node = &view.nodes[i];
      const gboolean inside = !node->hidden &&
         rrui_patch_marquee_contains(audio_marquee_x0,audio_marquee_y0,
              audio_marquee_x1,audio_marquee_y1,node->x,node->y,
              RR_GTK_GRAPH_NODE_W,rr_gtk_graph_node_height(node));
      audio_selected_nodes[i] = (audio_marquee_additive && audio_marquee_base[i]) || inside;
   }
   server_audio_view_clear(&view);
   if (server_annotations_visible) {
      rr_marks_marquee_select(server_marks, audio_marquee_marks_base,
                              audio_marquee_x0, audio_marquee_y0, audio_marquee_x1, audio_marquee_y1);
   }
   gtk_widget_queue_draw(audio_canvas);
}
static void audio_marquee_end(void) {
   audio_marquee_active = FALSE;
   g_clear_pointer(&audio_marquee_marks_base, g_hash_table_unref);
   gtk_widget_queue_draw(audio_canvas);
}
/* The ordinary digit-stepping GTK VFO may target a remote slice without
 * changing the current rig VFO, client room, or any other SDR channel. */
typedef struct {
   char name[64], profile[128];
   guint32 center_hz, tune_hz;
   char mode[8];
   GtkWidget *frequency, *mode_combo;
} rr_server_sdr_vfo_t;
static bool audio_sdr_vfo_tune(unsigned long frequency, void *userdata) {
   rr_server_sdr_vfo_t *vfo = userdata;
   if (!vfo || !vfo->center_hz || frequency > UINT32_MAX) {
      return FALSE;
   }
   const gint64 offset = (gint64)frequency - (gint64)vfo->center_hz;
   if (frequency < 1000000UL || offset < -1000000 || offset > 1000000) {
      if (audio_status) {
         audio_status_set( "SDR frequency must remain within hardware center ±1 MHz.");
      }
      return FALSE;
   }
   const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(vfo->mode_combo));
   if (!mode || (strcmp(mode, "AM") && strcmp(mode, "NFM"))) {
      return FALSE;
   }
   GKeyFile *file = g_key_file_new();
   g_key_file_set_string(file, "sdr", "name", vfo->name);
   gchar *number = g_strdup_printf("%lu", frequency);
   g_key_file_set_string(file, "sdr", "frequency", number);
   g_key_file_set_string(file, "sdr", "mode", mode);
   g_free(number);
   gchar *data = g_key_file_to_data(file, NULL, NULL);
   gboolean sent = data && routing_admin_command_event(audio_status, vfo->profile, "sdr-tune", data, NULL, NULL);
   g_free(data);
   g_key_file_unref(file);
   if (sent) {
      vfo->tune_hz = (guint32)frequency;
      g_strlcpy(vfo->mode, mode, sizeof(vfo->mode));
   }
   return sent;
}
static void audio_sdr_vfo_mode_changed(GtkComboBox *combo, gpointer userdata) {
   (void)combo;
   rr_server_sdr_vfo_t *vfo = userdata;
   if (vfo && vfo->frequency) {
      (void)audio_sdr_vfo_tune(gtk_freq_entry_get_frequency(GTK_FREQ_ENTRY(vfo->frequency)), vfo);
   }
}
static void audio_sdr_vfo_dialog(guint index) {
   if (!audio_modems || index >= audio_modems->len || !audio_editable || !*audio_profile) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, index);
   if (!worker->is_sdr || !worker->center_hz) {
      return;
   }
   rr_server_sdr_vfo_t *vfo = g_new0(rr_server_sdr_vfo_t, 1);
   g_strlcpy(vfo->name, worker->name, sizeof(vfo->name));
   g_strlcpy(vfo->profile, audio_profile, sizeof(vfo->profile));
   g_strlcpy(vfo->mode, worker->mode, sizeof(vfo->mode));
   vfo->center_hz = worker->center_hz;
   vfo->tune_hz = worker->tune_hz;
   gchar *title = g_strdup_printf("VFO — %s", worker->name);
   GtkWidget *dialog = gtk_dialog_new_with_buttons(title, NULL, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, NULL);
   g_free(title);
   GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *label = gtk_label_new("RX-only slice VFO · independent frequency and mode");
   gtk_box_pack_start(GTK_BOX(content), label, FALSE, FALSE, 4);
   vfo->frequency = gtk_freq_entry_new(10);
   gtk_freq_entry_set_frequency(GTK_FREQ_ENTRY(vfo->frequency), worker->tune_hz);
   gtk_freq_entry_set_tune_callback(GTK_FREQ_ENTRY(vfo->frequency), audio_sdr_vfo_tune, vfo);
   gtk_box_pack_start(GTK_BOX(content), vfo->frequency, FALSE, FALSE, 4);
   vfo->mode_combo = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(vfo->mode_combo), "AM", "AM");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(vfo->mode_combo), "NFM", "NFM");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(vfo->mode_combo), !strcmp(worker->mode, "NFM") ? "NFM" : "AM");
   gtk_box_pack_start(GTK_BOX(content), vfo->mode_combo, FALSE, FALSE, 4);
   gchar *range =
      g_strdup_printf("Valid frequency: %u–%u Hz (hardware center %u Hz)", worker->center_hz - 1000000u, worker->center_hz + 1000000u, worker->center_hz);
   GtkWidget *hint = gtk_label_new(range);
   g_free(range);
   gtk_box_pack_start(GTK_BOX(content), hint, FALSE, FALSE, 4);
   g_signal_connect(vfo->mode_combo, "changed", G_CALLBACK(audio_sdr_vfo_mode_changed), vfo);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
   gtk_widget_destroy(dialog);
   g_free(vfo);
}
/* Right-click actions edit the same revisioned SDR cable state as
 * dragging, never a UI-only copy of the graph. */
static gboolean audio_sdr_from_node(guint node, guint *modem_index, guint *part) {
   const guint fixed = (audio_rigs ? audio_rigs->len : 0) * SB_COUNT;
   const guint count = audio_modems ? audio_modems->len : 0;
   if (node >= fixed && node < fixed + count) {
      const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, node - fixed);
      if (worker->is_sdr) {
         if (modem_index) {
            *modem_index = node - fixed;
         }
         if (part) {
            *part = 0;
         }
         return TRUE;
      }
   }
   return audio_sdr_node(node, modem_index, part);
}
static void audio_sdr_menu_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   guint node = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "sdr-node"));
   guint operation = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "sdr-action"));
   guint modem_index = 0, part = 0;
   if (!audio_editable || !audio_document || !audio_sdr_from_node(node, &modem_index, &part)) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   rr_audio_route_sdr_t *slice = rr_audio_route_document_sdr(audio_document, worker->name, true);
   if (!slice) {
      return;
   }
   if (operation == 0) {
      slice->placed[part] = false;
   } else if (operation >= 1 && operation <= 3) {
      const guint edge = operation - 1;
      slice->edges[edge] = !slice->edges[edge];
   } else {
      return;
   }
   audio_dirty = TRUE;
   audio_size_canvas();
}
static void audio_sdr_vfo_menu_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   audio_sdr_vfo_dialog(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "sdr-modem")));
}
static void audio_sdr_block_menu(GdkEventButton *event, guint node) {
   guint modem_index = 0, part = 0;
   if (!audio_editable || !audio_sdr_from_node(node, &modem_index, &part)) {
      return;
   }
   const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
   GtkWidget *menu = gtk_menu_new();
   if(audio_document) for(unsigned i=0;i<audio_document->sdr_count;i++) {
      if(!strcmp(audio_document->sdrs[i].name,worker->name)) {
         gchar *property_id=g_strdup_printf("sdr.%u",i);
         audio_graph_properties_append(menu,property_id);
         g_free(property_id);
         break;
      }
   }
   GPtrArray *wire_choices = g_ptr_array_new();
   GtkWidget *tune = gtk_menu_item_new_with_label("Tune VFO");
   g_object_set_data(G_OBJECT(tune), "sdr-modem", GUINT_TO_POINTER(modem_index));
   g_signal_connect(tune, "activate", G_CALLBACK(audio_sdr_vfo_menu_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), tune);
   GtkWidget *reset = gtk_menu_item_new_with_label("Reset block position");
   g_object_set_data(G_OBJECT(reset), "sdr-node", GUINT_TO_POINTER(node));
   g_object_set_data(G_OBJECT(reset), "sdr-action", GUINT_TO_POINTER(0));
   g_signal_connect(reset, "activate", G_CALLBACK(audio_sdr_menu_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), reset);
   static const char *const cable_names[] = {"Slice → RX mixer", "RX mixer → codec", "Codec → RX transport"};
   for (guint edge = 0; edge < 3; edge++) {
      gboolean connected = rr_audio_route_document_sdr_edge(audio_document, worker->name, edge);
      gchar *label = g_strdup_printf("%s %s", connected ? "Disconnect" : "Connect", cable_names[edge]);
      GtkWidget *option = gtk_menu_item_new_with_label(label);
      g_free(label);
      g_object_set_data(G_OBJECT(option), "sdr-node", GUINT_TO_POINTER(node));
      g_object_set_data(G_OBJECT(option), "sdr-action", GUINT_TO_POINTER(edge + 1));
      g_signal_connect(option, "activate", G_CALLBACK(audio_sdr_menu_action), NULL);
      g_ptr_array_add(wire_choices, option);
   }
   server_audio_view_t view;
   server_audio_view_build(&view);
   if (node < view.count) {
      audio_page_menu_append(menu, view.ids[node]);
   }
   server_audio_view_clear(&view);
   audio_wire_choices_append(audio_append_wire_actions(menu, node), wire_choices);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
/* Both patchbays use the same saved obstacle policy. Read at the
 * beginning of each gesture so changes in Routing take effect here too. */
static double audio_docking_value(const char *key, double fallback, double minimum, double maximum) {
   char *text = rrclient_database_setting_get(key);
   if (!text) return fallback;
   char *end = NULL;
   double value = g_ascii_strtod(text, &end);
   gboolean valid = end != text && !*end && isfinite(value);
   g_free(text);
   return valid ? CLAMP(value, minimum, maximum) : fallback;
}
static void audio_docking_settings_load(void) {
   char *enabled = rrclient_database_setting_get("ui.patchbay.docking.enabled");
   audio_dock_enabled = !enabled || (strcmp(enabled, "false") && strcmp(enabled, "0"));
   g_free(enabled);
   audio_dock_capture = audio_docking_value("ui.patchbay.docking.capture-px", 18., 4., 64.);
   audio_dock_release = audio_docking_value("ui.patchbay.docking.release-px", 96., 32., 256.);
   audio_dock_speed = audio_docking_value("ui.patchbay.docking.release-speed", 900., 200., 2000.);
}
static void audio_obstacle_settings_load(void) {
   audio_docking_settings_load();
   char *mode = rrclient_database_setting_get("ui.patchbay.panning.obstacle-mode");
   audio_obstacle_mode = !mode || !strcmp(mode, "hybrid") ? 2 : !strcmp(mode, "glide") ? 0 : 1;
   g_free(mode);
   char *value = rrclient_database_setting_get("ui.patchbay.panning.push-threshold");
   audio_push_threshold = 28.;
   if (value) {
      char *end = NULL;
      double number = g_ascii_strtod(value, &end);
      if (end != value && !*end && isfinite(number)) {
         audio_push_threshold = CLAMP(number, 8., 96.);
      }
   }
   g_free(value);
}
static guint audio_trunk_base(void) {
   return audio_capture_base() + (audio_document ? audio_document->capture_count : 0);
}
/* Resolve a staged physical route from two REAL terminal endpoints.
 * Trunks call this once both sides are bound; it never synthesizes PTT. */
static gboolean audio_server_link_edit(const server_audio_view_t *v, guint from, guint source_pin, guint to, guint target_pin, gboolean enable) {
   if (!v || from >= v->count || to >= v->count || source_pin >= v->nodes[from].port_count || target_pin >= v->nodes[to].port_count ||
       !rrui_patch_wire_compatible((unsigned)v->nodes[from].ports[source_pin].signal + 1u, v->nodes[from].ports[source_pin].output,
                                   (unsigned)v->nodes[to].ports[target_pin].signal + 1u, v->nodes[to].ports[target_pin].output)) {
      return FALSE;
   }
   const guint gpio_base=audio_trunk_base()+
      (audio_document ? audio_document->trunk_count*2u : 0u);
   const guint ic_base=gpio_base+
      srvgpio_controller_count()+
      (audio_document ? audio_document->tone_count : 0u);
   /* Same generic wire gesture and revisioned document as other
    * native media links. A TCI socket is just a typed RX/TX/IQ resource,
    * not an independent authorization or a separate wire system. */
   if(audio_document && v->ids[from] && v->ids[to] &&
      (g_str_has_prefix(v->ids[from],"tci.") ||
       g_str_has_prefix(v->ids[to],"tci."))) {
      if(!audio_editable || !audio_lock_mine)return FALSE;
      rr_audio_route_ic_link_t link={0};
      if(g_str_has_prefix(v->ids[from],"tci.")) {
         g_strlcpy(link.source,v->ids[from],sizeof(link.source));
      } else if(audio_rigs && from<audio_rigs->len*SB_COUNT &&
                from%SB_COUNT==SB_TX_HQ &&
                (source_pin==1u || source_pin==2u)) {
         const rr_server_audio_rig_view_t *rig=
            g_ptr_array_index(audio_rigs,from/SB_COUNT);
         g_snprintf(link.source,sizeof(link.source),"%s.mix.tx.hq",rig->id);
      } else return FALSE;
      if(g_str_has_prefix(v->ids[to],"tci.")) {
         g_strlcpy(link.target,v->ids[to],sizeof(link.target));
      } else if(audio_rigs && to<audio_rigs->len*SB_COUNT &&
                to%SB_COUNT==SB_RX_HQ &&
                (target_pin==0u || target_pin==2u)) {
         const rr_server_audio_rig_view_t *rig=
            g_ptr_array_index(audio_rigs,to/SB_COUNT);
         g_snprintf(link.target,sizeof(link.target),"%s.mix.rx.hq",rig->id);
      } else return FALSE;
      const char *output=v->nodes[from].ports[source_pin].name;
      const char *input=v->nodes[to].ports[target_pin].name;
      if(!output || !input)return FALSE;
      g_strlcpy(link.source_pin,output,sizeof(link.source_pin));
      g_strlcpy(link.target_pin,input,sizeof(link.target_pin));
      if(enable && rr_audio_route_page_of(audio_document,v->ids[from])!=
         rr_audio_route_page_of(audio_document,v->ids[to])) {
         audio_status_set("Use a trunk for cross-page TCI cables.");
         return FALSE;
      }
      char reason[256]={0};
      const gboolean ok=enable?
         rr_audio_route_document_ic_link_put(audio_document,&link,
                                             reason,sizeof(reason)):
         rr_audio_route_document_ic_link_remove(audio_document,&link);
      if(ok) {
         audio_dirty=TRUE;
         audio_history_capture();
         audio_size_canvas();
         audio_status_set("TCI graph cable staged; Apply to activate. "
                          "PTT remains controlled by the rig backend.");
      } else if(reason[0])audio_status_set(reason);
      return ok;
   }
   /* Graph-only public IC cables can be staged with inactive pins.
    * Native-to-IC adapters are a separate capability: never pretend that
    * saving an arbitrary physical endpoint makes it executable. */
   if(audio_document && (from>=ic_base || to>=ic_base)) {
      if(!audio_editable || !audio_lock_mine ||
         (from>=ic_base && from>=ic_base+audio_document->addon_count) ||
         (to>=ic_base && to>=ic_base+audio_document->addon_count))
         return FALSE;
      rr_audio_route_ic_link_t link={0};
      const gboolean from_ic=from>=ic_base,to_ic=to>=ic_base;
      if(from_ic && !v->ids[from]) return FALSE;
      if(to_ic && !v->ids[to]) return FALSE;
      if(from_ic) {
         const char *name=v->nodes[from].ports[source_pin].name;
         if(!name) return FALSE;
         g_strlcpy(link.source,v->ids[from],sizeof(link.source));
         g_strlcpy(link.source_pin,name,sizeof(link.source_pin));
      } else {
         /* Only the registered RX mixer output is a native IC source. */
         const guint rig_index=from/SB_COUNT,slot=from%SB_COUNT;
         if(!audio_rigs || rig_index>=audio_rigs->len ||
            !((slot==SB_RX_16 && source_pin==1) ||
              (slot==SB_RX_HQ && source_pin==1))) return FALSE;
         const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,rig_index);
         g_snprintf(link.source,sizeof(link.source),"%s.%s",rig->id,
                    slot==SB_RX_16?"mix.rx.lq":"mix.rx.hq");
         g_strlcpy(link.source_pin,"PCM OUT",sizeof(link.source_pin));
      }
      if(to_ic) {
         const char *name=v->nodes[to].ports[target_pin].name;
         if(!name) return FALSE;
         g_strlcpy(link.target,v->ids[to],sizeof(link.target));
         g_strlcpy(link.target_pin,name,sizeof(link.target_pin));
      } else {
         /* Only registered graph PCM sinks are executable. The TX HQ
          * mixer remains distinct from the network RX encoder; feeding
          * either is not an RF PTT request. */
         const guint rig_index=to/SB_COUNT,slot=to%SB_COUNT;
         if(!audio_rigs || rig_index>=audio_rigs->len ||
            (slot!=SB_NET_RX && slot!=SB_TX_HQ) || target_pin!=0)
            return FALSE;
         const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,rig_index);
         if(slot==SB_TX_HQ) {
            if(enable && rig->hq_rate!=44100 && rig->hq_rate!=48000) return FALSE;
            g_snprintf(link.target,sizeof(link.target),"%s.mix.tx.hq",rig->id);
         } else {
            if(rig->transport_rx_rate!=16000 &&
               rig->transport_rx_rate!=44100 &&
               rig->transport_rx_rate!=48000) return FALSE;
            const gboolean hq=rig->transport_rx_rate!=16000;
            g_snprintf(link.target,sizeof(link.target),"%s.%s",rig->id,
                       hq?"transport.pcm.in.hq":"transport.pcm.in");
         }
         g_strlcpy(link.target_pin,"PCM IN",sizeof(link.target_pin));
      }
      if(enable && rr_audio_route_page_of(audio_document,v->ids[from])!=
         rr_audio_route_page_of(audio_document,v->ids[to])) {
         audio_status_set("Use a trunk for a cross-page IC cable.");
         return FALSE;
      }
      char reason[256]={0};
      const gboolean ok=enable?
         rr_audio_route_document_ic_link_put(audio_document,&link,reason,sizeof(reason)):
         rr_audio_route_document_ic_link_remove(audio_document,&link);
      if(ok) {
         audio_dirty=TRUE;
         audio_history_capture();
         audio_size_canvas();
         audio_status_set("IC cable staged; actual PCM requires ready endpoints and Apply.");
      } else if(*reason) audio_status_set(reason);
      return ok;
   }
   if (audio_tone_index(to, NULL)) {
      if (rr_audio_route_page_of(audio_document, v->ids[from]) !=
          rr_audio_route_page_of(audio_document, v->ids[to])) {
         return FALSE;
      }
      return audio_tone_link(from, source_pin, to, target_pin, enable);
   }
   if (audio_tone_index(from, NULL)) {
      if (rr_audio_route_page_of(audio_document, v->ids[from]) !=
          rr_audio_route_page_of(audio_document, v->ids[to])) {
         return FALSE;
      }
      return audio_key_link(from, source_pin, to, target_pin, enable);
   }
   /* Standalone monitor-only outputs cannot feed arbitrary consumers.
    * TX HQ has normal fan-out ports and needs no special-case exclusion. */
   if (from < audio_rigs->len * SB_COUNT &&
       ((from % SB_COUNT == SB_NET_RX && source_pin == 1) ||
        (from % SB_COUNT == SB_SERIAL && source_pin == 2))) {
      return FALSE;
   }
   if (from>=gpio_base || to>=gpio_base)
      return srvgpio_link_edit(from,source_pin,to,target_pin,enable);
   gboolean accepted = FALSE;
   const guint fixed = audio_rigs->len * SB_COUNT;
   const guint sink_base = fixed + (audio_modems ? audio_modems->len : 0);
   if (audio_rig_control_link_edit((guint)from, source_pin, (guint)to, target_pin, enable)) {
      accepted = TRUE;
   } else if (audio_sdr_control_link_edit((guint)from, source_pin, (guint)to, target_pin, enable)) {
      accepted = TRUE;
   } else if (audio_sdr_edge_edit((guint)from, (guint)to, enable)) {
      accepted = TRUE;
   } else if (audio_document && (guint)from >= audio_capture_base() && (guint)from < audio_capture_base() + audio_document->capture_count &&
              (guint)to < fixed && (guint)to % SB_COUNT == SB_RX_HQ && (target_pin == 0 || target_pin == 2)) {
      const guint ci = (guint)from - audio_capture_base();
      const guint offset = audio_card_speaker_channels(ci);
      if (source_pin >= offset) {
         accepted = audio_physical_capture_link(ci, source_pin - offset, (guint)to / SB_COUNT, target_pin == 2, enable);
      }
   } else if ((guint)from < fixed && (guint)from % SB_COUNT == SB_GAIN_SERIAL && (guint)to >= fixed && (guint)to < sink_base) {
      guint owner = 0;
      double mx, my;
      if (audio_modem_position((guint)to - fixed, &mx, &my, &owner) && owner == (guint)from / SB_COUNT &&
          v->nodes[to].ports[target_pin].signal == RR_GTK_GRAPH_SIGNAL_AUDIO) {
         accepted = audio_link_edit(owner, SB_GAIN_SERIAL, SB_SERIAL, enable);
      }
   } else if ((guint)from < fixed && (guint)from % SB_COUNT == SB_RX_HQ && (guint)to >= fixed && (guint)to < sink_base) {
      guint mi = (guint)to - fixed, owner = 0;
      double mx, my;
      if (audio_modem_position(mi, &mx, &my, &owner) && owner == (guint)from / SB_COUNT && source_pin == 1 && target_pin == 2) {
         accepted = audio_modem_hq_link_edit(mi, enable);
      }
   } else if ((guint)from < fixed && (guint)from % SB_COUNT == SB_TX_HQ && (guint)to >= audio_capture_base() && audio_document &&
              (guint)to < audio_capture_base() + audio_document->capture_count) {
      const guint from_pin = source_pin;
      const guint to_pin = target_pin;
      const guint ci = (guint)to - audio_capture_base();
      const guint ref = audio_document->captures[ci].sink_ref;
      if (ref && to_pin < audio_card_speaker_channels(ci) && (from_pin == 1 || from_pin == 2)) {
         accepted = audio_physical_sink_link((guint)from / SB_COUNT, from_pin - 1, ref - 1, to_pin, enable);
      }
   } else if ((guint)from >= fixed && (guint)to < fixed) {
      guint modem_index = (guint)from - fixed;
      guint destination = (guint)to % SB_COUNT;
      guint rig_index = 0;
      double mx, my;
      if (audio_modem_position(modem_index, &mx, &my, &rig_index) && rig_index == (guint)to / SB_COUNT) {
         accepted = audio_modem_link_edit(modem_index, destination, enable);
      }
   } else if ((guint)from < fixed && (guint)to < fixed && (guint)from / SB_COUNT == (guint)to / SB_COUNT) {
      guint rig_index = (guint)from / SB_COUNT;
      guint src = (guint)from % SB_COUNT, dst = (guint)to % SB_COUNT;
      accepted = audio_link_edit(rig_index, src, dst, enable);
   }
   return accepted;
}
/* A paired trunk is a transparent same-type bridge. Its two local cables
 * resolve back to the existing authorized server route edit. Neither side
 * can fabricate a PTT transition or bypass route-policy validation. */
static unsigned audio_trunk_signal(const rr_gtk_graph_port_t *port) {
   if (!port) {
      return 0;
   }
   switch (port->signal) {
      case RR_GTK_GRAPH_SIGNAL_AUDIO:
         return RR_SIGNAL_PCM;
      case RR_GTK_GRAPH_SIGNAL_BOOLEAN:
         return RR_SIGNAL_BOOL;
      case RR_GTK_GRAPH_SIGNAL_NUMBER:
         return RR_SIGNAL_NUMBER;
      case RR_GTK_GRAPH_SIGNAL_SERIAL:
         return RR_SIGNAL_SERIAL;
      case RR_GTK_GRAPH_SIGNAL_SPECTRUM:
         return RR_SIGNAL_SPECTRUM;
      case RR_GTK_GRAPH_SIGNAL_TEXT:
         return RR_SIGNAL_STRING;
      case RR_GTK_GRAPH_SIGNAL_IQ:
         return RR_SIGNAL_IQ;
      case RR_GTK_GRAPH_SIGNAL_REAL:
         return RR_SIGNAL_REAL;
      default:
         return 0;
   }
}
static gboolean audio_trunk_node_index(guint node) {
   const guint base = audio_trunk_base();
   return audio_document && node >= base && node - base < audio_document->trunk_count * 2u;
}
/* Rate is fixed by the first PCM connector on either face. Only
 * inventory-backed rates are accepted; never silently assume 48 kHz. */
static guint audio_trunk_pcm_rate(const server_audio_view_t *view,
                                  guint endpoint,guint pin) {
   if(!view || endpoint>=view->count || !audio_rigs ||
      pin>=view->nodes[endpoint].port_count ||
      view->nodes[endpoint].ports[pin].signal!=RR_GTK_GRAPH_SIGNAL_AUDIO)
      return 0;
   const guint rigs=audio_rigs->len;
   if(endpoint<rigs*SB_COUNT) {
      const rr_server_audio_rig_view_t *rig=
         g_ptr_array_index(audio_rigs,endpoint/SB_COUNT);
      switch(endpoint%SB_COUNT) {
         case SB_RX_HQ: case SB_TX_HQ: return rig->hq_rate;
         case SB_RX_SRC: return view->nodes[endpoint].ports[pin].output?
                            16000u:rig->hq_rate;
         case SB_TX_SRC: return view->nodes[endpoint].ports[pin].output?
                            rig->hq_rate:16000u;
         case SB_NET_RX: return rig->transport_rx_rate;
         case SB_NET_TX: return rig->transport_tx_rate;
         default: return 16000u;
      }
   }
   const guint modems=audio_modems?audio_modems->len:0u;
   if(endpoint<rigs*SB_COUNT+modems) {
      const rr_server_audio_modem_view_t *worker=
         g_ptr_array_index(audio_modems,endpoint-rigs*SB_COUNT);
      if(g_str_has_prefix(worker->name,"rrs."))
         return worker->script_pcm_rate;
      return worker->modem_hq_rate?worker->modem_hq_rate:16000u;
   }
   const guint card_base=audio_capture_base();
   if(audio_document && endpoint>=card_base &&
      endpoint<card_base+audio_document->capture_count) {
      const rr_audio_route_capture_node_t *card=
         &audio_document->captures[endpoint-card_base];
      if(view->nodes[endpoint].ports[pin].output)
         return card->sample_rate_hz;
      return card->sink_ref && card->sink_ref<=audio_document->sink_count?
         audio_document->sinks[card->sink_ref-1u].sample_rate_hz:0u;
   }
   return 0; /* Native/IC provider must declare a clock first. */
}
/* Exactly one external CV source owns the pair-wide SELECT input.
 * Either face may accept it, but never both simultaneously. */
static gboolean audio_trunk_select_wire(const server_audio_view_t *view,
    guint trunk_node, guint endpoint, guint endpoint_pin, gboolean connect) {
   if(!view || !audio_document || !audio_editable ||
      !audio_trunk_node_index(trunk_node) || endpoint>=view->count ||
      audio_trunk_node_index(endpoint) ||
      endpoint_pin>=view->nodes[endpoint].port_count ||
      !view->ids[endpoint]) return FALSE;
   const guint relative=trunk_node-audio_trunk_base();
   const guint index=relative/2u,side=relative%2u;
   rr_audio_route_trunk_t *t=&audio_document->trunks[index];
   const rr_gtk_graph_port_t *port=&view->nodes[endpoint].ports[endpoint_pin];
   if(!t->switch_mode || t->compound_page ||
      rr_audio_route_page_of(audio_document,view->ids[endpoint])!=t->page[side] ||
      !port->output || port->signal!=RR_GTK_GRAPH_SIGNAL_NUMBER)
      return FALSE;
   if(connect) {
      if(t->switch_cv_source[0]) {
         audio_status_set("SELECT is already wired on the other selector face. Disconnect that controller first.");
         return FALSE;
      }
      g_strlcpy(t->switch_cv_source,view->ids[endpoint],
                sizeof(t->switch_cv_source));
      t->switch_cv_pin=endpoint_pin;
      t->switch_cv_face=side;
   } else {
      if(!t->switch_cv_source[0] || t->switch_cv_face!=side ||
         strcmp(t->switch_cv_source,view->ids[endpoint]) ||
         t->switch_cv_pin!=endpoint_pin) return FALSE;
      t->switch_cv_source[0]=0;
      t->switch_cv_pin=0;
      t->switch_cv_face=0;
   }
   audio_dirty=TRUE;
   audio_history_capture_named(connect?"Wire selector SELECT CV":"Disconnect selector SELECT CV");
   audio_size_canvas();
   return TRUE;
}
/* One common PCM socket on the selector's chosen face. All numbered
 * circuits share this endpoint but keep distinct saved terminal wires.
 * Route edits are staged transactionally: a failed late branch cannot
 * leave a partial common fanout behind. */
static gboolean audio_trunk_common_wire(const server_audio_view_t *view,
   guint trunk_node,guint endpoint,guint endpoint_pin,gboolean connect) {
   if(!view || !audio_document || !audio_editable ||
      !audio_trunk_node_index(trunk_node) ||
      endpoint>=view->count || audio_trunk_node_index(endpoint) ||
      endpoint_pin>=view->nodes[endpoint].port_count ||
      !view->ids[endpoint]) return FALSE;
   const guint relative=trunk_node-audio_trunk_base();
   const guint index=relative/2u,face=relative%2u;
   rr_audio_route_trunk_t *t=&audio_document->trunks[index];
   const rr_gtk_graph_port_t *port=&view->nodes[endpoint].ports[endpoint_pin];
   if(!t->switch_mode || t->compound_page ||
      face!=t->switch_common_face ||
      port->signal!=RR_GTK_GRAPH_SIGNAL_AUDIO ||
      port->output!=(t->switch_mode==2u) ||
      rr_audio_route_page_of(audio_document,view->ids[endpoint])!=t->page[face])
      return FALSE;
   if(connect && t->switch_common_node[0]) {
      audio_status_set("Common PCM is already connected. Disconnect the existing cable first.");
      return FALSE;
   }
   if(!connect && (!t->switch_common_node[0] ||
      strcmp(t->switch_common_node,view->ids[endpoint]) ||
      t->switch_common_pin!=endpoint_pin)) return FALSE;
   guint rate=audio_trunk_pcm_rate(view,endpoint,endpoint_pin);
   if(connect && ((rate!=16000u && rate!=44100u && rate!=48000u) ||
                  (t->switch_rate_hz && t->switch_rate_hz!=rate))) {
      audio_status_set("Common PCM rate differs from the selector clock; add a resampler.");
      return FALSE;
   }
   rr_audio_route_document_t *backup=g_memdup2(audio_document,sizeof(*audio_document));
   if(!backup)return FALSE;
   gboolean ok=TRUE;
   if(connect) {
      g_strlcpy(t->switch_common_node,view->ids[endpoint],
                sizeof(t->switch_common_node));
      t->switch_common_pin=endpoint_pin;
   }
   for(guint k=0;k<t->circuits && ok;k++) {
      rr_audio_route_trunk_circuit_t *ch=&t->channel[k];
      if(ch->type!=3u) {ok=FALSE;break;}
      if(connect) {
         if(t->switch_mode==1u) {
            if(ch->destination[0]) {ok=FALSE;break;}
            g_strlcpy(ch->destination,t->switch_common_node,
                      sizeof(ch->destination));
            ch->destination_pin=endpoint_pin;
         } else {
            if(ch->source[0]) {ok=FALSE;break;}
            g_strlcpy(ch->source,t->switch_common_node,sizeof(ch->source));
            ch->source_pin=endpoint_pin;
         }
      }
      if(!ch->source[0] || !ch->destination[0]) continue;
      guint src=view->count,dst=view->count;
      for(guint n=0;n<view->count;n++) {
         if(audio_trunk_node_index(n) || !view->ids[n])continue;
         if(!strcmp(view->ids[n],ch->source))src=n;
         if(!strcmp(view->ids[n],ch->destination))dst=n;
      }
      if(src>=view->count || dst>=view->count ||
         ch->source_pin>=view->nodes[src].port_count ||
         ch->destination_pin>=view->nodes[dst].port_count ||
         !audio_server_link_edit(view,src,ch->source_pin,dst,
                                 ch->destination_pin,connect))ok=FALSE;
      if(!connect && ok) {
         if(t->switch_mode==1u) {
            ch->destination[0]=0;ch->destination_pin=0;
         } else {
            ch->source[0]=0;ch->source_pin=0;
         }
      }
   }
   if(ok) {
      if(connect) {
         if(!t->switch_rate_hz)t->switch_rate_hz=rate;
      } else {
         t->switch_common_node[0]=0;
         t->switch_common_pin=0;
      }
      audio_dirty=TRUE;
      audio_history_capture_named(connect?
         "Connect selector common PCM":"Disconnect selector common PCM");
      audio_size_canvas();
   } else {
      *audio_document=*backup;
   }
   g_free(backup);
   return ok;
}
static gboolean audio_trunk_attach(const server_audio_view_t *view, guint trunk_node, guint channel, guint endpoint, guint endpoint_pin) {
   if (!view || !audio_document || !audio_editable || !audio_trunk_node_index(trunk_node) ||
       trunk_node >= view->count || endpoint >= view->count || audio_trunk_node_index(endpoint) ||
       endpoint_pin >= view->nodes[endpoint].port_count) {
      return FALSE;
   }
   guint relative = trunk_node - audio_trunk_base();
   guint index = relative / 2u, side = relative % 2u;
   if (index >= audio_document->trunk_count) {
      return FALSE;
   }
   rr_audio_route_trunk_t *t = &audio_document->trunks[index];
   if (t->switch_mode && channel+1u==view->nodes[trunk_node].port_count)
      return audio_trunk_select_wire(view,trunk_node,endpoint,endpoint_pin,TRUE);
   if(t->switch_mode && side==t->switch_common_face && channel==0u)
      return audio_trunk_common_wire(view,trunk_node,endpoint,
                                    endpoint_pin,TRUE);

   if (channel > t->circuits || channel >= RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS) {
      return FALSE;
   }
   const rr_gtk_graph_port_t *p = &view->nodes[endpoint].ports[endpoint_pin];
   if(t->switch_mode &&
      (p->signal!=RR_GTK_GRAPH_SIGNAL_AUDIO ||
       p->output!=(t->switch_mode==1u)))
      return FALSE;
   unsigned type = audio_trunk_signal(p);
   if (!type || (p->disabled && !p->allow_inactive_patch) || !view->ids[endpoint] || rr_audio_route_page_of(audio_document, view->ids[endpoint]) != t->page[side]) {
      return FALSE;
   }
   const guint rate=t->switch_mode && p->signal==RR_GTK_GRAPH_SIGNAL_AUDIO?
      audio_trunk_pcm_rate(view,endpoint,endpoint_pin):0u;
   if(t->switch_mode && p->signal==RR_GTK_GRAPH_SIGNAL_AUDIO &&
      ((rate!=16000u && rate!=44100u && rate!=48000u) ||
       (t->switch_rate_hz && rate!=t->switch_rate_hz))) {
      audio_status_set("Selector PCM rate mismatch or unknown source clock; add an explicit resampler.");
      return FALSE;
   }
   unsigned role = rr_gtk_graph_port_role(p);
   unsigned direction = p->output ? (side == 0 ? 1u : 2u) : (side == 0 ? 2u : 1u);
   gboolean fresh = channel == t->circuits;
   rr_audio_route_trunk_circuit_t *ch = &t->channel[channel];
   rr_audio_route_trunk_circuit_t original = *ch;
   if (!fresh && (ch->direction != direction || ch->type != type || (ch->role && role && ch->role != role))) {
      return FALSE;
   }
   if (p->output && ch->source[0]) {
      return FALSE;
   }
   if (!p->output && ch->destination[0]) {
      return FALSE;
   }
   if (fresh) {
      *ch = (rr_audio_route_trunk_circuit_t){.type = type, .role = role, .direction = direction};
      t->circuits++;
      if(t->switch_mode && t->switch_common_node[0]) {
         if(t->switch_mode==1u) {
            g_strlcpy(ch->destination,t->switch_common_node,
                      sizeof(ch->destination));
            ch->destination_pin=t->switch_common_pin;
         } else {
            g_strlcpy(ch->source,t->switch_common_node,sizeof(ch->source));
            ch->source_pin=t->switch_common_pin;
         }
      }
   }
   /* A generic Boolean socket may take the role established by the
    * opposite end, but PTT and COS may never be reinterpreted. */
   if (!ch->role && role) {
      ch->role = role;
   }
   if (p->output) {
      g_strlcpy(ch->source, view->ids[endpoint], sizeof(ch->source));
      ch->source_pin = endpoint_pin;
   } else {
      g_strlcpy(ch->destination, view->ids[endpoint], sizeof(ch->destination));
      ch->destination_pin = endpoint_pin;
   }
   if (ch->source[0] && ch->destination[0]) {
      guint src = view->count, dst = view->count;
      for (guint n = 0; n < view->count; n++) {
         if (audio_trunk_node_index(n)) {
            continue;
         }
         if (view->ids[n] && !strcmp(view->ids[n], ch->source)) {
            src = n;
         }
         if (view->ids[n] && !strcmp(view->ids[n], ch->destination)) {
            dst = n;
         }
      }
      if (src >= view->count || dst >= view->count || !audio_server_link_edit(view, src, ch->source_pin, dst, ch->destination_pin, TRUE)) {
         *ch = original;
         if (fresh) {
            t->circuits--;
         }
         return FALSE;
      }
   }
   if(t->switch_mode && rate && !t->switch_rate_hz)
      t->switch_rate_hz=rate;
   audio_dirty = TRUE;
   audio_size_canvas();
   return TRUE;
}
/* Rig setup may join a soundcard on any server Routing page. Create one
 * visible A/B trunk per distinct device page and attach each real socket
 * through the normal typed wire validator; it creates the underlying
 * capture/sink edge only when both endpoints are bound.
 *
 * No new soundcard, implicit SRC, worker, or TX/PTT permission is created.
 * The caller has a complete document snapshot for transactional rollback. */
static gboolean audio_server_rig_trunks_stage(guint rig_index, gint mic, gint speaker,
                                              guint rig_page) {
   if (!audio_document || !audio_editable || !audio_rigs ||
       rig_index >= audio_rigs->len) return FALSE;
   guint pair_pages[2] = {0}, pair_indices[2] = {0}, pair_count = 0;
   for (guint direction = 0; direction < 2; direction++) {
      const gboolean capture = direction == 0;
      if ((capture ? mic : speaker) < 0) continue;
      const guint card_index = capture ? (guint)mic :
         audio_card_index_for_sink((guint)speaker);
      if (card_index >= audio_document->capture_count) return FALSE;
      const guint card_page = audio_server_card_page(audio_document, card_index);
      if (card_page == rig_page) continue;
      guint pair = G_MAXUINT;
      for (guint k = 0; k < pair_count; k++)
         if (pair_pages[k] == card_page) {
            pair = pair_indices[k];
            break;
         }
      if (pair == G_MAXUINT) {
         const rr_audio_route_capture_node_t *card =
            &audio_document->captures[card_index];
         if (!rr_audio_route_trunk_add(audio_document, card_page,
               CLAMP(card->x + RR_GTK_GRAPH_NODE_W + 70., 0., 99000.),
               CLAMP(card->y + 15., 0., 99000.), &pair) ||
             !rr_audio_route_trunk_move(audio_document, pair, 1, rig_page))
            return FALSE;
         const rr_server_audio_rig_view_t *rig =
            g_ptr_array_index(audio_rigs, rig_index);
         gchar *label = g_strdup_printf("%s AUDIO", rig->alias);
         const gboolean labelled =
            rr_audio_route_trunk_set_label(audio_document, pair, label);
         g_free(label);
         if (!labelled) return FALSE;
         double x = 0., y = 0.;
         audio_block_position(rig_index, capture ? SB_RX_HQ : SB_TX_HQ, &x, &y);
         rr_audio_route_trunk_t *t = &audio_document->trunks[pair];
         t->x[1] = CLAMP(x + (capture ? -280. : 280.), 0., 99000.);
         t->y[1] = CLAMP(y + 15., 0., 99000.);
         pair_pages[pair_count] = card_page;
         pair_indices[pair_count++] = pair;
      }
      server_audio_view_t view = {0};
      server_audio_view_build(&view);
      const guint card_node = audio_capture_base() + card_index;
      const guint rig_node = rig_index * SB_COUNT +
         (capture ? SB_RX_HQ : SB_TX_HQ);
      const guint device_end = audio_trunk_base() + pair * 2u;
      const guint rig_end = device_end + 1u;
      const guint device_inputs = audio_card_speaker_channels(card_index);
      const guint lanes = capture ?
         MIN(2u, audio_document->captures[card_index].channels) :
         MIN(2u, audio_document->sinks[speaker].channels);
      gboolean ok = lanes && card_node < view.count && rig_node < view.count &&
         rig_end < view.count;
      for (guint lane = 0; ok && lane < lanes; lane++) {
         const guint circuit = audio_document->trunks[pair].circuits;
         if (circuit >= RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS) {
            ok = FALSE;
            break;
         }
         if (capture)
            ok = audio_trunk_attach(&view, device_end, circuit,
                    card_node, device_inputs + lane) &&
                 audio_trunk_attach(&view, rig_end, circuit,
                    rig_node, lane ? 2u : 0u);
         else
            ok = audio_trunk_attach(&view, rig_end, circuit,
                    rig_node, lane + 1u) &&
                 audio_trunk_attach(&view, device_end, circuit,
                    card_node, lane);
      }
      server_audio_view_clear(&view);
      if (!ok) return FALSE;
   }
   return TRUE;
}
static gboolean audio_trunk_disable_route(const server_audio_view_t *view, const rr_audio_route_trunk_circuit_t *ch) {
   if (!ch->source[0] || !ch->destination[0]) {
      return TRUE;
   }
   guint src = view->count, dst = view->count;
   for (guint n = 0; n < view->count; n++) {
      if (audio_trunk_node_index(n)) {
         continue;
      }
      if (view->ids[n] && !strcmp(view->ids[n], ch->source)) {
         src = n;
      }
      if (view->ids[n] && !strcmp(view->ids[n], ch->destination)) {
         dst = n;
      }
   }
   /* A vanished source (e.g. rig0.src.pink) leaves a dangling saved
    * trunk circuit. Its live route cannot exist in this document, so
    * permit removing the orphaned endpoint without trying to resolve it. */
   if (src >= view->count || dst >= view->count)
      return TRUE;
   return audio_server_link_edit(view, src, ch->source_pin, dst, ch->destination_pin, FALSE);
}
static gboolean audio_trunk_disconnect(const server_audio_view_t *view, guint edge) {
   if (!audio_document || !view || edge >= view->edge_count) {
      return FALSE;
   }
   const rr_gtk_graph_edge_t *wire = &view->edges[edge];
   guint base = audio_trunk_base(), node = view->count, channel = 0;
   gboolean disconnect_source = FALSE;
   const guint trunk_end=base+audio_document->trunk_count*2u;
   if (wire->to >= base && wire->to < trunk_end) {
      node = wire->to;
      channel = wire->to_port;
      disconnect_source = TRUE;
   } else if (wire->from >= base && wire->from < trunk_end) {
      node = wire->from;
      channel = wire->from_port;
   } else {
      return FALSE;
   }
   guint ti = (node - base) / 2u;
   if (ti >= audio_document->trunk_count) {
      return FALSE;
   }
   rr_audio_route_trunk_t *t = &audio_document->trunks[ti];
   if (channel >= t->circuits) {
      return FALSE;
   }
   rr_audio_route_trunk_circuit_t *ch = &t->channel[channel];
   if (!audio_trunk_disable_route(view, ch)) {
      return FALSE;
   }
   if (disconnect_source) {
      ch->source[0] = 0;
   } else {
      ch->destination[0] = 0;
   }
   /* If the opposite terminal belonged to a deleted source block,
    * discard that orphaned reference as part of the same user action.
    * Otherwise the invisible A-side of the trunk retains a ghost wire. */
   const char *names[2] = {ch->source, ch->destination};
   unsigned pins[2] = {ch->source_pin, ch->destination_pin};
   for (unsigned side = 0; side < 2; side++) {
      if (!names[side][0]) continue;
      gboolean found = FALSE;
      for (guint n = 0; n < audio_trunk_base(); n++)
         if (view->ids[n] && !strcmp(view->ids[n], names[side]) &&
             pins[side] < view->nodes[n].port_count) {
            found = TRUE;
            break;
         }
      if (!found) {
         Log(LOG_INFO, "gtk.routing", "Pruning dangling trunk endpoint %s", names[side]);
         if (side == 0) ch->source[0] = 0;
         else ch->destination[0] = 0;
      }
   }
   if (!ch->source[0] && !ch->destination[0]) {
      memmove(ch, ch + 1, (t->circuits - channel - 1) * sizeof(*ch));
      t->circuits--;
      memset(&t->channel[t->circuits], 0, sizeof(t->channel[0]));
   }
   audio_dirty = TRUE;
   audio_size_canvas();
   return TRUE;
}

typedef struct {
   GtkWidget *id,*label,*kind,*x,*y;
} audio_compound_face_row_t;
/* A mounted control is the ORIGINAL property provider, not a new value
 * store. Its ID is resolved again when editing, so no duplicate authority. */
static void audio_compound_properties(guint index) {
   if (!audio_document || index>=audio_document->trunk_count ||
       !audio_document->trunks[index].compound_page ||
       !audio_loaded || !audio_editable || *audio_pending_kind) return;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   const rr_audio_route_document_t *owner_doc=audio_document;
   const gint64 base_revision=audio_revision;
   const guint base_page=audio_document->trunks[index].compound_page;
   gchar *baseline=rr_audio_route_document_format(audio_document);
   if (!baseline) return;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "Complex Block (IC) Properties",parent,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Apply",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *shape_row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
   GtkWidget *shapes=gtk_combo_box_text_new();
   static const char *const names[]={
      "Rectangle / IC","AND","NAND","OR","NOR","XOR",
      "XNOR","NOT","Threshold","Utility","Capsule","Modem"
   };
   for (guint n=0;n<G_N_ELEMENTS(names);n++)
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(shapes),names[n]);
   gtk_combo_box_set_active(GTK_COMBO_BOX(shapes),
      MIN(audio_document->trunks[index].compound_shape,
          G_N_ELEMENTS(names)-1u));
   gtk_box_pack_start(GTK_BOX(shape_row),
      gtk_label_new("Outside block shape"),FALSE,FALSE,5);
   gtk_box_pack_start(GTK_BOX(shape_row),shapes,TRUE,TRUE,5);
   gtk_box_pack_start(GTK_BOX(area),shape_row,FALSE,FALSE,6);
   GtkWidget *hint=gtk_label_new(
      "Mount existing property/control IDs on the A face. The original "
      "provider handles edits; X/Y are relative to the complex block. "
      "Clear an ID to unmount it.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_box_pack_start(GTK_BOX(area),hint,FALSE,FALSE,5);
   GtkWidget *grid=gtk_grid_new();
   gtk_container_set_border_width(GTK_CONTAINER(grid),10);
   gtk_grid_set_row_spacing(GTK_GRID(grid),6);
   gtk_grid_set_column_spacing(GTK_GRID(grid),8);
   gtk_box_pack_start(GTK_BOX(area),grid,FALSE,FALSE,4);
   const char *columns[]={"#","Control ID","Label","Kind","X","Y"};
   for (guint col=0;col<G_N_ELEMENTS(columns);col++)
      gtk_grid_attach(GTK_GRID(grid),gtk_label_new(columns[col]),col,0,1,1);
   audio_compound_face_row_t rows[RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS]={0};
   static const char *const kinds[]={"Knob","Slider","Toggle","Meter","LED","Text"};
   const rr_audio_route_trunk_t *trunk=&audio_document->trunks[index];
   for (guint i=0;i<G_N_ELEMENTS(rows);i++) {
      audio_compound_face_row_t *row=&rows[i];
      row->id=gtk_entry_new();row->label=gtk_entry_new();
      gtk_entry_set_max_length(GTK_ENTRY(row->id),127);
      gtk_entry_set_max_length(GTK_ENTRY(row->label),127);
      gtk_widget_set_size_request(row->id,180,-1);
      gtk_widget_set_size_request(row->label,110,-1);
      row->kind=gtk_combo_box_text_new();
      for (guint k=0;k<G_N_ELEMENTS(kinds);k++)
         gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(row->kind),kinds[k]);
      row->x=gtk_spin_button_new_with_range(0.,100000.,1.);
      row->y=gtk_spin_button_new_with_range(0.,100000.,1.);
      const rr_audio_route_face_control_t *ctl=
         i<trunk->face_control_count?&trunk->face_controls[i]:NULL;
      if (ctl) {
         gtk_entry_set_text(GTK_ENTRY(row->id),ctl->id);
         gtk_entry_set_text(GTK_ENTRY(row->label),ctl->label);
      }
      gtk_combo_box_set_active(GTK_COMBO_BOX(row->kind),
         ctl?(gint)MIN(ctl->kind,5u):0);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(row->x),ctl?ctl->x:70.);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(row->y),
         ctl?ctl->y:160.+i*48.);
      char num[8];g_snprintf(num,sizeof(num),"%u",i+1);
      gtk_grid_attach(GTK_GRID(grid),gtk_label_new(num),0,i+1,1,1);
      gtk_grid_attach(GTK_GRID(grid),row->id,1,i+1,1,1);
      gtk_grid_attach(GTK_GRID(grid),row->label,2,i+1,1,1);
      gtk_grid_attach(GTK_GRID(grid),row->kind,3,i+1,1,1);
      gtk_grid_attach(GTK_GRID(grid),row->x,4,i+1,1,1);
      gtk_grid_attach(GTK_GRID(grid),row->y,5,i+1,1,1);
   }
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   gboolean accepted=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas)==GTK_RESPONSE_ACCEPT;
   if (accepted) {
      char *now=audio_document?rr_audio_route_document_format(audio_document):NULL;
      const gboolean fresh=audio_loaded && audio_editable &&
         !*audio_pending_kind && owner_doc==audio_document &&
         audio_revision==base_revision && now && !strcmp(now,baseline) &&
         index<audio_document->trunk_count &&
         audio_document->trunks[index].compound_page==base_page;
      g_free(now);
      rr_audio_route_document_t *draft=fresh?
         g_memdup2(audio_document,sizeof(*audio_document)):NULL;
      gboolean ok=draft && rr_audio_route_compound_shape_set(
         draft,index,(unsigned)gtk_combo_box_get_active(GTK_COMBO_BOX(shapes)));
      char reason[256]="";
      if (ok) {
         draft->trunks[index].face_control_count=0;
         memset(draft->trunks[index].face_controls,0,
                sizeof(draft->trunks[index].face_controls));
      }
      for (guint i=0;ok && i<G_N_ELEMENTS(rows);i++) {
         const char *raw=gtk_entry_get_text(GTK_ENTRY(rows[i].id));
         gchar *id=g_strdup(raw);
         g_strstrip(id);
         if (*id) {
            rr_audio_route_face_control_t ctl={0};
            g_strlcpy(ctl.id,id,sizeof(ctl.id));
            const char *label=gtk_entry_get_text(GTK_ENTRY(rows[i].label));
            g_strlcpy(ctl.label,*label?label:id,sizeof(ctl.label));
            ctl.kind=(unsigned)gtk_combo_box_get_active(GTK_COMBO_BOX(rows[i].kind));
            ctl.x=gtk_spin_button_get_value(GTK_SPIN_BUTTON(rows[i].x));
            ctl.y=gtk_spin_button_get_value(GTK_SPIN_BUTTON(rows[i].y));
            /* A new reference must resolve to an existing provider.
             * Previously saved orphan references may be edited/removed. */
            gboolean old=FALSE;
            for (guint k=0;k<trunk->face_control_count;k++)
               if (!strcmp(trunk->face_controls[k].id,id)) {
                  old=TRUE;
                  break;
               }
            rr_block_property_binding_t binding={0};
            if (!old && !rr_block_property_resolve(id,&binding)) {
               g_snprintf(reason,sizeof(reason),
                  "No registered control/property provider for '%s'",id);
               ok=FALSE;
            } else {
               ok=rr_audio_route_compound_control_put(draft,index,&ctl);
            }
         }
         g_free(id);
      }
      if (ok) {
         gchar *serialized=rr_audio_route_document_format(draft);
         rr_audio_route_document_t *check=
            serialized?g_new0(rr_audio_route_document_t,1):NULL;
         ok=serialized && check && rr_audio_route_document_parse(
            serialized,check,reason,sizeof(reason));
         g_free(check);g_free(serialized);
      }
      if (ok) {
         audio_history_capture();
         *audio_document=*draft;
         audio_dirty=TRUE;
         audio_history_capture();
         audio_size_canvas();
         audio_status_set("Compound faceplate updated; automatic Apply pending.");
      } else {
         GtkWidget *warning=gtk_message_dialog_new(GTK_WINDOW(dialog),
            GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
            "Compound properties were not staged");
         gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(warning),
            "%s",*reason?reason:"The graph changed, or a control reference is invalid.");
         rr_gtk_mdi_dialog_run(GTK_DIALOG(warning), audio_canvas);
         gtk_widget_destroy(warning);
      }
      g_free(draft);
   }
   gtk_widget_destroy(dialog);
   g_free(baseline);
}
/* A selector is the existing paired trunk with runtime selection state.
 * Both faces edit the same saved identity. No cables are removed by Off. */
static void audio_trunk_selector_edit(guint index) {
   if (!audio_document || index>=audio_document->trunk_count ||
       audio_document->trunks[index].compound_page)
      return;
   const rr_audio_route_trunk_t *trunk=&audio_document->trunks[index];
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Paired Trunk Selector",
      GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Apply",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *grid=gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid),10);
   gtk_grid_set_column_spacing(GTK_GRID(grid),12);
   gtk_container_set_border_width(GTK_CONTAINER(grid),14);
   gtk_container_add(GTK_CONTAINER(area),grid);
   GtkWidget *mode=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode),"0","Normal Trunk (all circuits)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode),"1","Input Selector (N to 1)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode),"2","Output Selector (1 to N)");
   gchar *current=g_strdup_printf("%u",trunk->switch_mode);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(mode),current);
   g_free(current);
   GtkWidget *choice=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice),"0","0 — Off");
   for(unsigned k=1;k<=trunk->circuits;k++) {
      gchar *number=g_strdup_printf("%u",k);
      gchar *label=g_strdup_printf("%u — Circuit %u",k,k);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice),number,label);
      g_free(label);g_free(number);
   }
   current=g_strdup_printf("%u",MIN(trunk->switch_selected,trunk->circuits));
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(choice),current);
   g_free(current);
   /* A connected CV source owns SELECT. The GUI reflects its effective
    * value, but must not compete by sending independent selections. */
   gtk_widget_set_sensitive(choice,!trunk->switch_cv_source[0]);
   GtkWidget *common=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(common),"0","A face");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(common),"1","B face");
   current=g_strdup_printf("%u",trunk->switch_common_face);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(common),current);
   g_free(current);
   GtkWidget *mode_label=gtk_label_new("Mode");
   GtkWidget *choice_label=gtk_label_new("SELECT");
   GtkWidget *common_label=gtk_label_new("Common PCM socket");
   gtk_widget_set_halign(mode_label,GTK_ALIGN_START);
   gtk_widget_set_halign(choice_label,GTK_ALIGN_START);
   gtk_widget_set_halign(common_label,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),mode_label,0,0,1,1);
   gtk_grid_attach(GTK_GRID(grid),mode,1,0,1,1);
   gtk_grid_attach(GTK_GRID(grid),choice_label,0,1,1,1);
   gtk_grid_attach(GTK_GRID(grid),choice,1,1,1,1);
   gtk_grid_attach(GTK_GRID(grid),common_label,0,2,1,1);
   gtk_grid_attach(GTK_GRID(grid),common,1,2,1,1);
   GtkWidget *help=gtk_label_new("Both A and B faces share this selection.\n"
      "Off preserves all cables. PCM muting requires server executor support.");
   gtk_label_set_xalign(GTK_LABEL(help),0.f);
   gtk_grid_attach(GTK_GRID(grid),help,0,3,2,1);
   gtk_widget_show_all(dialog);
   if(rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),audio_canvas)==GTK_RESPONSE_ACCEPT) {
      const char *m=gtk_combo_box_get_active_id(GTK_COMBO_BOX(mode));
      const char *c=gtk_combo_box_get_active_id(GTK_COMBO_BOX(choice));
      const unsigned selected=trunk->switch_cv_source[0]?
         trunk->switch_selected:
         (c?(unsigned)g_ascii_strtoull(c,NULL,10):0u);
      const unsigned new_mode=m?(unsigned)g_ascii_strtoull(m,NULL,10):0u;
      const char *side_id=gtk_combo_box_get_active_id(GTK_COMBO_BOX(common));
      const unsigned new_face=side_id?
         (unsigned)g_ascii_strtoull(side_id,NULL,10):0u;
      const rr_audio_route_trunk_t *before=&audio_document->trunks[index];
      const gboolean has_cables=before->circuits || before->switch_common_node[0];
      if (!audio_editable || !audio_lock_mine || *audio_pending_kind) {
         audio_status_set("Acquire the Remote Routing edit lock before changing a selector.");
      } else if (has_cables &&
          (new_face!=before->switch_common_face ||
           new_mode!=before->switch_mode)) {
         audio_status_set("Disconnect selector PCM cables before changing its mode or common face.");
      } else if (index<audio_document->trunk_count &&
                 rr_audio_route_trunk_select(audio_document,index,new_mode,selected)) {
         if(new_mode) audio_document->trunks[index].switch_common_face=new_face;
         audio_dirty=TRUE;
         audio_history_capture_named("Set trunk selector");
         audio_size_canvas();
         gtk_widget_queue_draw(audio_canvas);
         audio_status_set("Selector state staged; PCM switching is not yet active on the server.");
      } else {
         audio_status_set("Invalid trunk selector configuration.");
      }
   }
   gtk_widget_destroy(dialog);
}
static void audio_trunk_selector_action(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   audio_trunk_selector_edit(
      GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"trunk-index")));
}
static void audio_trunk_properties(guint index) {
   if(!audio_document||index>=audio_document->trunk_count) return;
   if(audio_document->trunks[index].compound_page) {
      audio_compound_properties(index);
      return;
   }
   if(audio_document->trunks[index].switch_mode) {
      audio_trunk_selector_edit(index);
      return;
   }
   gchar *id=g_strdup_printf("trunk.%u",index);
   if(id) gtk_block_properties_dialog(id,audio_canvas);
   g_free(id);
}
static void audio_trunk_properties_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   audio_trunk_properties(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "trunk-index")));
}

static void audio_compound_open_page(guint index,guint side) {
   if (!audio_document || index>=audio_document->trunk_count ||
       !audio_document->trunks[index].compound_page || !audio_pages_combo) return;
   const rr_audio_route_trunk_t *t=&audio_document->trunks[index];
   const unsigned target=side?t->page[0]:t->compound_page;
   gchar *key=g_strdup_printf("%u",target);
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(audio_pages_combo),key);
   g_free(key);
}
static void audio_compound_open_action(GtkMenuItem *item,gpointer ignored) {
   (void)ignored;
   audio_compound_open_page(
      GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"trunk-index")),
      GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"trunk-side")));
}
/* Disconnect the saved A/Z circuit directly from its trunk menu. A missing
 * source has no visible wire to double-click, and an overlapping block can
 * intercept canvas hit testing. This deliberately edits only the selected
 * graph circuit; it does not touch file-backed rig/device configuration. */
static void audio_trunk_disconnect_circuit_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!audio_document || !audio_editable || *audio_pending_kind) {
      audio_status_set("Acquire the server routing lock before disconnecting.");
      return;
   }
   const guint index=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"trunk-index"));
   const guint channel=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item),"trunk-circuit"));
   if (index>=audio_document->trunk_count) return;
   rr_audio_route_trunk_t *trunk=&audio_document->trunks[index];
   if (trunk->compound_page || channel>=trunk->circuits) return;
   server_audio_view_t view;
   server_audio_view_build(&view);
   const gboolean ok=audio_trunk_disable_route(&view,&trunk->channel[channel]);
   server_audio_view_clear(&view);
   if (!ok) {
      audio_status_set("Circuit disconnect rejected; graph route preserved.");
      return;
   }
   /* Keep SELECT referring to the same surviving circuit when rows
    * compact. Removing its own circuit switches safely to Off. */
   if (trunk->switch_mode && trunk->switch_selected) {
      if (trunk->switch_selected == channel+1u)
         trunk->switch_selected=0u;
      else if (trunk->switch_selected > channel+1u)
         --trunk->switch_selected;
   }
   memmove(&trunk->channel[channel],&trunk->channel[channel+1],
           (trunk->circuits-channel-1)*sizeof(trunk->channel[0]));
   --trunk->circuits;
   memset(&trunk->channel[trunk->circuits],0,sizeof(trunk->channel[0]));
   if(trunk->switch_mode) {
      gboolean has_pcm=FALSE;
      for(guint k=0;k<trunk->circuits;k++)
         if(trunk->channel[k].type==3u) has_pcm=TRUE;
      if(!has_pcm) trunk->switch_rate_hz=0u;
   }
   audio_dirty=TRUE;
   audio_size_canvas();
   audio_status_set("Trunk circuit disconnected at both ends; Apply pending.");
}
static void audio_trunk_menu_action(GtkMenuItem *item, gpointer unused) {
   (void)unused;
   if (!audio_document || !audio_editable) {
      return;
   }
   guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "trunk-index"));
   guint side = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "trunk-side"));
   guint page = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(item), "trunk-page"));
   if (i >= audio_document->trunk_count) {
      return;
   }
   if (audio_document->trunks[i].compound_page) {
      audio_status_set("Compound interfaces are page-owned; edit the internal schematic.");
      return;
   }
   gboolean ok = FALSE;
   if (page) {
      char *id = g_strdup_printf("%s.%c", audio_document->trunks[i].id, side ? 'B' : 'A');
      ok = audio_page_move_group(id, page);
      g_free(id);
      return;
   } else {
      /* Deletion is deliberate and destructive: drop both ends and every
       * associated circuit only after the operator confirms the impact. */
      const rr_audio_route_trunk_t *t = &audio_document->trunks[i];
      GtkWidget *top = audio_canvas ? gtk_widget_get_toplevel(audio_canvas) : NULL;
      GtkWidget *confirm = gtk_message_dialog_new(
         GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
         GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
         "Delete trunk pair %s?", t->id);
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
         "Remove both trunk blocks and all %u saved circuit%s, including "
         "connections to other pages or missing endpoints?\n\n"
         "This stages a graph edit; Apply is required to change the server. "
         "Rig configuration files will not be modified.",
         t->circuits, t->circuits == 1 ? "" : "s");
      gtk_dialog_add_buttons(GTK_DIALOG(confirm), "_Cancel",
                             GTK_RESPONSE_CANCEL, "_Delete trunk pair",
                             GTK_RESPONSE_ACCEPT, NULL);
      const gint answer = rr_gtk_mdi_dialog_run(GTK_DIALOG(confirm), audio_canvas);
      gtk_widget_destroy(confirm);
      if (answer != GTK_RESPONSE_ACCEPT) return;
      if (!audio_editable || *audio_pending_kind ||
          i >= audio_document->trunk_count ||
          audio_document->trunks[i].compound_page) return;
      /* Route disconnects can touch other graph fields. Preserve the
       * complete staged document if any circuit refuses disconnection. */
      rr_audio_route_document_t *before=g_memdup2(audio_document,sizeof(*audio_document));
      if (!before) {
         audio_status_set("Cannot snapshot routing draft for trunk deletion.");
         return;
      }
      server_audio_view_t view;
      server_audio_view_build(&view);
      t = &audio_document->trunks[i];
      ok = TRUE;
      for (unsigned k = 0; k < t->circuits; k++) {
         if (!audio_trunk_disable_route(&view, &t->channel[k])) {
            ok = FALSE;
            break;
         }
      }
      server_audio_view_clear(&view);
      if (ok) {
         rr_audio_route_trunk_t *editable=&audio_document->trunks[i];
         editable->circuits = 0;
         memset(editable->channel, 0, sizeof(editable->channel));
         ok = rr_audio_route_trunk_remove(audio_document, i);
      }
      if (!ok) memcpy(audio_document,before,sizeof(*audio_document));
      g_free(before);
   }
   if (ok) {
      audio_dirty = TRUE;
      audio_history_capture_named("Delete trunk pair");
      audio_size_canvas();
      audio_status_set("Trunk pair and its circuits removed from draft; Apply pending.");
   } else if (audio_status) {
      audio_status_set("Trunk deletion rejected; review the route before applying.");
   }
}
static void audio_trunk_menu(GdkEventButton *event, guint node) {
   if (!audio_document || !audio_editable || node < audio_trunk_base() ||
       node >= audio_trunk_base()+audio_document->trunk_count*2u) {
      return;
   }
   guint relative = node - audio_trunk_base();
   guint i = relative / 2u, side = relative % 2u;
   if (i >= audio_document->trunk_count) {
      return;
   }
   GtkWidget *menu = gtk_menu_new();
   const gboolean compound=audio_document->trunks[i].compound_page!=0;
   GtkWidget *edit=gtk_menu_item_new_with_label(
      compound?"Complex Block Properties…":"Properties");
   g_object_set_data(G_OBJECT(edit), "trunk-index", GUINT_TO_POINTER(i));
   g_signal_connect(edit, "activate", G_CALLBACK(audio_trunk_properties_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),edit);
   if (!compound) {
      GtkWidget *selector=gtk_menu_item_new_with_label("Selector mode / SELECT…");
      g_object_set_data(G_OBJECT(selector),"trunk-index",GUINT_TO_POINTER(i));
      g_signal_connect(selector,"activate",
         G_CALLBACK(audio_trunk_selector_action),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),selector);
   }
   if (compound) {
      GtkWidget *open=gtk_menu_item_new_with_label(
         side?"Return to Parent Schematic":"Open Internal Schematic");
      g_object_set_data(G_OBJECT(open),"trunk-index",GUINT_TO_POINTER(i));
      g_object_set_data(G_OBJECT(open),"trunk-side",GUINT_TO_POINTER(side));
      g_signal_connect(open,"activate",G_CALLBACK(audio_compound_open_action),NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),open);
   }
   GtkWidget *pages = gtk_menu_item_new_with_label("Send to Page");
   gtk_widget_set_sensitive(pages,!compound);
   GtkWidget *submenu = gtk_menu_new();
   for (unsigned p = 0; p < audio_document->page_count; p++) {
      const rr_audio_route_page_t *page = &audio_document->pages[p];
      char *label = *page->title ? g_strdup_printf("Page %u — %s", page->id, page->title) : g_strdup_printf("Page %u", page->id);
      GtkWidget *option = gtk_menu_item_new_with_label(label);
      g_free(label);
      gtk_widget_set_sensitive(option, page->id != audio_document->trunks[i].page[side]);
      g_object_set_data(G_OBJECT(option), "trunk-index", GUINT_TO_POINTER(i));
      g_object_set_data(G_OBJECT(option), "trunk-side", GUINT_TO_POINTER(side));
      g_object_set_data(G_OBJECT(option), "trunk-page", GUINT_TO_POINTER(page->id));
      g_signal_connect(option, "activate", G_CALLBACK(audio_trunk_menu_action), NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(submenu), option);
   }
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(pages), submenu);
   if (!compound) {
      char *id = g_strdup_printf("%s.%c", audio_document->trunks[i].id, side ? 'B' : 'A');
      audio_page_new_menu_item(pages, id);
      g_free(id);
   }
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), pages);
   if (!compound && audio_document->trunks[i].circuits) {
      GtkWidget *circuits=gtk_menu_item_new_with_label("Disconnect circuit");
      GtkWidget *circuit_menu=gtk_menu_new();
      const rr_audio_route_trunk_t *trunk=&audio_document->trunks[i];
      for (guint k=0;k<trunk->circuits;k++) {
         const rr_audio_route_trunk_circuit_t *ch=&trunk->channel[k];
         gchar *label=g_strdup_printf("Pin %u: %s → %s",k+1,
            ch->source[0]?ch->source:"(unconnected)",
            ch->destination[0]?ch->destination:"(unconnected)");
         GtkWidget *entry=gtk_menu_item_new_with_label(label);
         g_free(label);
         g_object_set_data(G_OBJECT(entry),"trunk-index",GUINT_TO_POINTER(i));
         g_object_set_data(G_OBJECT(entry),"trunk-circuit",GUINT_TO_POINTER(k));
         g_signal_connect(entry,"activate",
            G_CALLBACK(audio_trunk_disconnect_circuit_action),NULL);
         gtk_menu_shell_append(GTK_MENU_SHELL(circuit_menu),entry);
      }
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(circuits),circuit_menu);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),circuits);
   }
   GtkWidget *remove = gtk_menu_item_new_with_label("Delete trunk pair…");
   gtk_widget_set_sensitive(remove,!compound);
   g_object_set_data(G_OBJECT(remove), "trunk-index", GUINT_TO_POINTER(i));
   g_object_set_data(G_OBJECT(remove), "trunk-side", GUINT_TO_POINTER(side));
   g_signal_connect(remove, "activate", G_CALLBACK(audio_trunk_menu_action), NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), remove);
   server_audio_view_t group_view;
   server_audio_view_build(&group_view);
   if (node < group_view.count && group_view.ids[node])
      rig_visual_menu(menu, group_view.ids[node]);
   server_audio_view_clear(&group_view);
   g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}
static gboolean audio_canvas_release(GtkWidget *widget, GdkEventButton *event, gpointer user);

/* The second ordinary press arms a move before GTK emits 2BUTTON_PRESS.
 * Clear it before any properties dialog grabs the release. */
static void audio_end_block_gesture(gboolean deselect) {
   gboolean active = audio_drag_node >= 0 || audio_drag_bounded || audio_group_controller;
   audio_drag_node = -1;
   audio_drag_bounded = FALSE;
   server_audio_motion_clear();
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   if (deselect) {
      memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
      audio_rig_title_selection = FALSE;
   }
   if (active) {
      srvgpio_flush_positions();
      audio_history_capture();
      audio_size_canvas();
   }
   if ((active || deselect) && audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
}

/* A trunk is painted above ordinary blocks. Do not let a newly placed
 * trunk conceal another block; find nearby free space before finishing the
 * placement gesture. This changes only the new trunk's position. */
static gboolean audio_place_trunk_avoid_overlap(void) {
   if (!audio_document || audio_drag_node < 0) return FALSE;
   const guint base = audio_trunk_base();
   const guint n = (guint)audio_drag_node;
   if (n < base || n >= base + audio_document->trunk_count * 2u) return FALSE;
   const guint relative = n - base, index = relative / 2u, side = relative % 2u;
   rr_audio_route_trunk_t *trunk = &audio_document->trunks[index];
   server_audio_motion_clear();
   server_audio_view_t view = {0};
   server_audio_view_build(&view);
   if (n >= view.count) {
      server_audio_view_clear(&view);
      return FALSE;
   }
   const gboolean paired=n%2u==base%2u &&
      n+1u<view.count && n+1u<AUDIO_SELECTION_CAPACITY &&
      audio_selected_nodes[n+1u];
   const double ox = view.nodes[n].x, oy = view.nodes[n].y;
   const double other_dx=paired?view.nodes[n+1u].x-ox:0.;
   const double other_dy=paired?view.nodes[n+1u].y-oy:0.;
   const double w = RR_GTK_GRAPH_NODE_W;
   const double h = rr_gtk_graph_node_height(&view.nodes[n]);
   const double gap = 24.;
   gboolean moved = FALSE;
   for (guint radius = 0; radius < 24; radius++) {
      /* Prefer the next column, then the next row. */
      const double x = ox + (radius % 6u) * (w + gap);
      const double y = oy + (radius / 6u) * (h + gap);
      gboolean occupied = FALSE;
      for (guint half=0;half<(paired?2u:1u) && !occupied;half++) {
         const double candidate_x=x+(half?other_dx:0.);
         const double candidate_y=y+(half?other_dy:0.);
         const double candidate_h=half?
            rr_gtk_graph_node_height(&view.nodes[n+1u]):h;
         for (guint i=0;i<view.count;i++) {
            if(i==n || (paired && i==n+1u) || view.nodes[i].hidden)continue;
            const rr_gtk_graph_node_t *other=&view.nodes[i];
            if(candidate_x<other->x+w+gap &&
               candidate_x+w+gap>other->x &&
               candidate_y<other->y+rr_gtk_graph_node_height(other)+gap &&
               candidate_y+candidate_h+gap>other->y) {
               occupied=TRUE;
               break;
            }
         }
      }
      if (!occupied) {
         if (radius) {
            trunk->x[side] = x;
            trunk->y[side] = y;
            if(paired) {
               trunk->x[1u-side]=x+other_dx;
               trunk->y[1u-side]=y+other_dy;
            }
            audio_dirty = TRUE;
            moved = TRUE;
         }
         break;
      }
   }
   server_audio_view_clear(&view);
   if (moved) {
      audio_size_canvas();
      audio_status_set("Trunk moved into free space to avoid hiding another block.");
   }
   return moved;
}
static void audio_ic_instance_label_menu(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"ic-instance");
   if(!id || !audio_loaded || !audio_editable || !audio_document ||
      *audio_pending_kind || !audio_lock_mine) return;
   const rr_audio_route_addon_t *addon=NULL;
   for(unsigned i=0;i<audio_document->addon_count;i++) {
      const rr_audio_route_addon_t *node=&audio_document->addons[i];
      if(!strcmp(node->id,id) &&
         rr_audio_route_compound_instance_definition(node)) {
         addon=node;break;
      }
   }
   if(!addon) return;
   GtkWidget *top=audio_canvas?gtk_widget_get_toplevel(audio_canvas):NULL;
   GtkWindow *owner=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "IC Instance Label",owner,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *entry=gtk_entry_new();
   gtk_entry_set_max_length(GTK_ENTRY(entry),95);
   gtk_entry_set_text(GTK_ENTRY(entry),addon->label);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(
      GTK_DIALOG(dialog))),entry,FALSE,FALSE,8);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   gboolean accepted=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),
      audio_canvas)==GTK_RESPONSE_ACCEPT;
   gchar *label=accepted?g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))):NULL;
   gtk_widget_destroy(dialog);
   if(label && audio_loaded && audio_editable && audio_document &&
      audio_lock_mine && !*audio_pending_kind) {
      rr_audio_route_document_t *draft=g_memdup2(audio_document,
         sizeof(*audio_document));
      if(draft && rr_audio_route_compound_instance_set_label(draft,id,label)) {
         audio_history_capture();
         *audio_document=*draft;
         audio_dirty=TRUE;
         audio_history_capture();
         audio_size_canvas();
         audio_status_set("IC instance label updated; Apply pending.");
      }
      g_free(draft);
   }
   g_free(label);
}
static void audio_ic_instance_label_popup(GdkEventButton *event,
   const char *id) {
   if(!event || !id) return;
   GtkWidget *menu=gtk_menu_new();
   GtkWidget *rename=gtk_menu_item_new_with_label("Edit Instance Label…");
   g_object_set_data_full(G_OBJECT(rename),"ic-instance",
      g_strdup(id),g_free);
   g_signal_connect(rename,"activate",
      G_CALLBACK(audio_ic_instance_label_menu),NULL);
   gtk_widget_set_sensitive(rename,
      audio_loaded && audio_editable && audio_lock_mine &&
      audio_document && !*audio_pending_kind);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),rename);
   g_signal_connect_swapped(menu,"selection-done",
      G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
}
/* Typed-page IC nodes live in the compound catalog rather than the
 * server_audio_view PCM array. Keep the same drag semantics and lock
 * boundary; edits stay in the local draft until Apply. */
static char audio_typed_drag[RR_COMPOUND_NAME_MAX];
static double audio_typed_start_x,audio_typed_start_y;
static double audio_typed_origin_x,audio_typed_origin_y;
static gboolean audio_typed_drag_moved;
static gboolean audio_typed_block_press(GdkEventButton *event) {
   if(!event || event->type!=GDK_BUTTON_PRESS ||
      event->button!=GDK_BUTTON_PRIMARY ||
      (event->state&GDK_MOD1_MASK) || !audio_document ||
      !audio_loaded || !audio_editable || !audio_lock_mine ||
      *audio_pending_kind || audio_typed_domain()==RR_AUDIO_PAGE_ROUTING)
      return FALSE;
   const double x=event->x/MAX(.01,audio_zoom);
   const double y=event->y/MAX(.01,audio_zoom);
   char hit[RR_COMPOUND_NAME_MAX]={0};
   double nx=0.,ny=0.;
   if(!rr_gtk_typed_page_block_hit(audio_document->compound_catalog,
         audio_active_page,audio_typed_domain(),x,y,hit,sizeof(hit),
         &nx,&ny)) {
      audio_typed_selected[0]=0;
      if(audio_canvas) gtk_widget_queue_draw(audio_canvas);
      return FALSE;
   }
   g_strlcpy(audio_typed_selected,hit,sizeof(audio_typed_selected));
   g_strlcpy(audio_typed_drag,hit,sizeof(audio_typed_drag));
   audio_typed_start_x=x;audio_typed_start_y=y;
   audio_typed_origin_x=nx;audio_typed_origin_y=ny;
   audio_typed_drag_moved=FALSE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}
static gboolean audio_typed_block_motion(GdkEventMotion *event) {
   if(!audio_typed_drag[0]) return FALSE;
   if(!(event->state&GDK_BUTTON1_MASK) || !audio_document ||
      !audio_editable || !audio_lock_mine ||
      audio_typed_domain()==RR_AUDIO_PAGE_ROUTING) {
      audio_typed_drag[0]=0;
      return TRUE;
   }
   const double x=event->x/MAX(.01,audio_zoom);
   const double y=event->y/MAX(.01,audio_zoom);
   if(!audio_typed_drag_moved &&
      hypot(x-audio_typed_start_x,y-audio_typed_start_y)<2.)
      return TRUE;
   char reason[256]={0};
   char *updated=rr_gtk_typed_page_block_position(
      audio_document->compound_catalog,audio_active_page,
      audio_typed_domain(),audio_typed_drag,
      audio_typed_origin_x+x-audio_typed_start_x,
      audio_typed_origin_y+y-audio_typed_start_y,
      reason,sizeof(reason));
   if(updated) {
      /* One undo snapshot for the whole gesture, not one per motion. */
      if(!audio_typed_drag_moved) audio_history_capture();
      gboolean ok=rr_audio_route_document_compounds_put(
         audio_document,updated,reason,sizeof(reason));
      rr_compound_catalog_text_free(updated);
      if(ok) {
         audio_typed_drag_moved=TRUE;
         audio_dirty=TRUE;
         audio_size_canvas();
         gtk_widget_queue_draw(audio_canvas);
      } else audio_typed_drag[0]=0;
   }
   return TRUE;
}
static gboolean audio_canvas_press(GtkWidget *widget, GdkEventButton *event, gpointer user) {
   (void)user;
   if (!audio_canvas_is_active(widget)) return FALSE;
   /* The single inside IC Interface has two SPARE affordances. It is
    * inert until a valid, explicitly selected native pin is published.
    * Remote edits still require the exclusive graph lock and Apply. */
   if(event->type==GDK_BUTTON_PRESS && event->button==GDK_BUTTON_PRIMARY &&
      audio_loaded && audio_editable && audio_document &&
      !*audio_pending_kind && audio_typed_domain()!=RR_AUDIO_PAGE_ROUTING &&
      audio_lock_mine) {
      gboolean output=FALSE;
      const rr_audio_page_type_t domain=audio_typed_domain();
      if(rr_gtk_typed_page_spare_hit(audio_document->compound_catalog,
            audio_active_page,domain,
            event->x / MAX(.01,audio_zoom),
            event->y / MAX(.01,audio_zoom),&output)) {
         (void)rr_gtk_typed_page_spare_popup(
            audio_document->compound_catalog,audio_active_page,domain,
            output,G_CALLBACK(audio_typed_expose_pin),event);
         return TRUE;
      }
   }
   /* Only an editing gesture asks for the lease. Middle/Alt-drag pan,
    * right-click inspection, scrolling and zoom remain lock-free. */
   if (!audio_lock_mine && audio_loaded && event->button == GDK_BUTTON_PRIMARY &&
       !(event->state & GDK_MOD1_MASK)) {
      if (audio_lock_writable && !audio_lock_held) {
         (void)audio_lock_request_for_edit();
         return TRUE;
      }
   }
   /* Pan is a viewport gesture even during placement; neither it nor
    * clicking Zoom should commit the staged selection. */
   if (audio_place_active &&
       (event->button == GDK_BUTTON_MIDDLE ||
        (event->button == GDK_BUTTON_PRIMARY && (event->state & GDK_MOD1_MASK)))) {
      audio_pan_begin(event);
      return TRUE;
   }
   if (audio_place_active) {
      const gboolean cancel = event->button == GDK_BUTTON_SECONDARY &&
                              event->type == GDK_BUTTON_PRESS;
      rr_gtk_block_placement_button(&audio_place,event);
      if (cancel) audio_status_set("Block placement cancelled.");
      return TRUE;
   }
   if(audio_typed_block_press(event)) {
      gtk_widget_grab_focus(widget);
      return TRUE;
   }
   if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS) {
      audio_end_block_gesture(TRUE);
   }
   if (event->button == GDK_BUTTON_MIDDLE || (event->button == GDK_BUTTON_PRIMARY && (event->state & GDK_MOD1_MASK))) {
      audio_wire_armed = FALSE;
      audio_drag_source = audio_drag_target = -1;
      gtk_widget_grab_focus(widget);
      audio_pan_begin(event);
      return TRUE;
   }
   /* Socket gestures take precedence over annotation tools. Annotation
    * pens/erasers consume every left press otherwise, making the live
    * server patchbay unwireable while an annotation tool is selected. */
   if (audio_loaded && audio_editable && event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
      server_audio_view_t pins_view;
      server_audio_view_build(&pins_view);
      rr_gtk_graph_hit_t pin_hit;
      gboolean on_pin = rr_gtk_graph_hit(pins_view.nodes, pins_view.count, event->x / audio_zoom, event->y / audio_zoom, 11., &pin_hit) &&
                         pin_hit.on_port;
      if (on_pin && audio_wire_armed) {
         gboolean same = (audio_drag_source == (gint)pin_hit.node && audio_drag_source_pin == pin_hit.port) ||
                         (audio_drag_target == (gint)pin_hit.node && audio_drag_target_pin == pin_hit.port);
         audio_wire_armed = FALSE;
         server_audio_view_clear(&pins_view);
         if (!same) {
            /* Route a second click through the exact normal drag-release
             * validation and authorized server graph editing path. */
            GdkEventButton release = *event;
            release.type = GDK_BUTTON_RELEASE;
            return audio_canvas_release(widget, &release, user);
         }
         audio_drag_source = audio_drag_target = -1;
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
      if (audio_wire_armed) {
         audio_wire_armed = FALSE;
         audio_drag_source = audio_drag_target = -1;
      }
      if (on_pin) {
         const rr_gtk_graph_port_t *pin = &pins_view.nodes[pin_hit.node].ports[pin_hit.port];
         audio_drag_node = -1;
         audio_drag_source = pin->output ? (gint)pin_hit.node : -1;
         audio_drag_target = pin->output ? -1 : (gint)pin_hit.node;
         if (pin->output) {
            audio_drag_source_pin = pin_hit.port;
         } else {
            audio_drag_target_pin = pin_hit.port;
         }
         audio_drag_x = event->x / audio_zoom;
         audio_drag_y = event->y / audio_zoom;
         gtk_widget_grab_focus(widget);
         if (audio_status) {
            audio_status_set( "Drag to a matching socket and release to stage the cable.");
         }
         server_audio_view_clear(&pins_view);
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
      server_audio_view_clear(&pins_view);
   }
   if (server_mark_press(event)) {
      gtk_widget_grab_focus(widget);
      return TRUE;
   }
   if (!audio_loaded) {
      if ((event->button == GDK_BUTTON_SECONDARY && event->type == GDK_BUTTON_PRESS) ||
          (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS &&
           !(event->state & (GDK_SHIFT_MASK|GDK_CONTROL_MASK|GDK_MOD1_MASK)))) {
         audio_add_canvas_menu(event);
         return TRUE;
      }
      return FALSE;
   }
   gtk_widget_grab_focus(widget);
   double x = event->x / audio_zoom, y = event->y / audio_zoom;
   server_audio_view_t v;
   server_audio_view_build(&v);
   if (event->button == GDK_BUTTON_SECONDARY && event->type == GDK_BUTTON_PRESS &&
       audio_wire_context_menu(&v, event, x, y)) {
      server_audio_view_clear(&v);
      return TRUE;
   }
   /* A double click on empty cable space disconnects only a staged,
    * editable cable. Never interpret a block/port double-click as a cut. */
   if (event->type == GDK_2BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY) {
      audio_wire_armed = FALSE;
      audio_drag_source = audio_drag_target = -1;
      rr_gtk_graph_hit_t block_hit;
      if (!rr_gtk_graph_hit(v.nodes, v.count, x, y, 13., &block_hit)) {
         /* Paintable wires take priority over a surrounding rig group:
          * the old order opened Properties instead of disconnecting. */
         const gint cable = audio_wire_hit(&v, x, y);
         if (cable >= 0) {
            const rr_gtk_graph_edge_t *edge = &v.edges[cable];
            const guint base = audio_trunk_base();
            const guint limit = base +
               (audio_document ? audio_document->trunk_count * 2u : 0u);
            const gboolean trunk_wire =
               (edge->from >= base && edge->from < limit) ||
               (edge->to >= base && edge->to < limit);
            const gboolean removed = trunk_wire ?
               audio_trunk_disconnect(&v, (guint)cable) :
               audio_wire_disconnect(&v, (guint)cable);
            if (audio_status)
               audio_status_set(removed ?
                  "Cable disconnected in draft; Apply pending." :
                  !audio_editable ? "Acquire the routing lock before disconnecting." :
                  "Cable disconnect rejected; existing route preserved.");
            server_audio_view_clear(&v);
            return TRUE;
         }
         const gint group_index = audio_rig_group_at(&v, x, y, NULL, 2);
         if (group_index >= 0) {
            server_audio_view_clear(&v);
            rig_group_properties((guint)group_index);
            return TRUE;
         }
      }
   }
   rr_gtk_graph_hit_t hit;
   gboolean found = rr_gtk_graph_hit(v.nodes, v.count, x, y, 13., &hit);
   if (found && !hit.on_port && event->button == GDK_BUTTON_PRIMARY) {
      audio_obstacle_settings_load();
      char *edge = rrclient_database_setting_get("ui.patchbay.panning.enabled");
      audio_edge_scroll_enabled = !edge || strcmp(edge, "0");
      g_free(edge);
      g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   }
   if (found && !hit.on_port && event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS && audio_editable) {
      double occupied_w = 0., occupied_h = 0.;
      for (guint i = 0; i < v.count; i++) {
         occupied_w = MAX(occupied_w, v.nodes[i].x + RR_GTK_GRAPH_NODE_W);
         occupied_h = MAX(occupied_h, v.nodes[i].y + rr_gtk_graph_node_height(&v.nodes[i]));
      }
      audio_drag_extent_h = rr_gtk_graph_max_node_height(v.nodes, v.count);
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *vscroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      audio_drag_limit_x = rrui_patch_drag_max(occupied_w, gtk_adjustment_get_page_size(h), audio_zoom, RR_GTK_GRAPH_NODE_W, 220.);
      audio_drag_limit_y = rrui_patch_drag_max(occupied_h, gtk_adjustment_get_page_size(vscroll), audio_zoom, audio_drag_extent_h, 220.);
      audio_drag_bounded = TRUE;
      audio_size_canvas();
   }
   if (!found) {
      /* Double-click on the green group background edits that group;
       * genuinely blank canvas opens the existing right-click menu. */
      if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS &&
          !(event->state & (GDK_SHIFT_MASK|GDK_CONTROL_MASK|GDK_MOD1_MASK))) {
         const gint group_index=audio_rig_group_at(&v,x,y,NULL,0);
         server_audio_view_clear(&v);
         if (group_index>=0) rig_group_properties((guint)group_index);
         else audio_add_canvas_menu(event);
         return TRUE;
      }
      if (event->button == GDK_BUTTON_SECONDARY && event->type == GDK_BUTTON_PRESS) {
         const gint group_index=audio_rig_group_at(&v,x,y,NULL,0);
         if (group_index>=0) {
            server_audio_view_clear(&v);
            rig_group_context_menu(event,(guint)group_index);
            return TRUE;
         }
      }
      guint group_part = 0;
      const gint group_index = event->button == GDK_BUTTON_PRIMARY ?
         audio_rig_group_at(&v, x, y, &group_part, 1) : -1;
      if (group_index >= 0 && (event->type == GDK_BUTTON_PRESS || event->type == GDK_2BUTTON_PRESS)) {
         if (event->type == GDK_2BUTTON_PRESS) {
            server_audio_view_clear(&v);
            rig_group_properties((guint)group_index);
            return TRUE;
         }
         if (!(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)))
            memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
         guint anchor=v.count;
         for (guint i=0;i<v.count && i<G_N_ELEMENTS(audio_selected_nodes);i++)
            if (rig_visual_owner(&v,i)==group_part && !v.nodes[i].hidden) {
               audio_selected_nodes[i]=TRUE;
               if (anchor==v.count) anchor=i;
            }
         audio_rig_title_selection = TRUE;
         /* The title itself is the group drag handle. The normal motion
          * controller can now translate every selected node together. */
         if (audio_editable && !(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) &&
             anchor<v.count && audio_scroller) {
            double width=0., height=0.;
            for (guint i=0;i<v.count;i++) {
               width=MAX(width,v.nodes[i].x+RR_GTK_GRAPH_NODE_W);
               height=MAX(height,v.nodes[i].y+rr_gtk_graph_node_height(&v.nodes[i]));
            }
            audio_drag_extent_h=rr_gtk_graph_max_node_height(v.nodes,v.count);
            GtkAdjustment *h=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            GtkAdjustment *vs=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            audio_drag_limit_x=rrui_patch_drag_max(width,gtk_adjustment_get_page_size(h),audio_zoom,RR_GTK_GRAPH_NODE_W,220.);
            audio_drag_limit_y=rrui_patch_drag_max(height,gtk_adjustment_get_page_size(vs),audio_zoom,audio_drag_extent_h,220.);
            audio_drag_node=(gint)anchor;
            audio_drag_offset_x=x-v.nodes[anchor].x;
            audio_drag_offset_y=y-v.nodes[anchor].y;
            audio_drag_x=x;
            audio_drag_y=y;
            audio_drag_bounded=TRUE;
            audio_size_canvas();
         }
         server_audio_view_clear(&v);
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
      audio_rig_title_selection = FALSE;
      if (event->button == GDK_BUTTON_SECONDARY && event->type == GDK_BUTTON_PRESS) {
         server_audio_view_clear(&v);
         audio_add_canvas_menu(event);
         return TRUE;
      }
      if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS && (event->state & GDK_SHIFT_MASK)) {
         audio_marquee_active = TRUE;
         audio_marquee_additive = (event->state & GDK_CONTROL_MASK) != 0;
         memcpy(audio_marquee_base, audio_selected_nodes, sizeof(audio_marquee_base));
         g_clear_pointer(&audio_marquee_marks_base, g_hash_table_unref);
         audio_marquee_marks_base = rr_marks_selection_snapshot(server_marks, audio_marquee_additive);
         audio_marquee_x0 = audio_marquee_x1 = x;
         audio_marquee_y0 = audio_marquee_y1 = y;
         server_audio_view_clear(&v);
         gtk_widget_queue_draw(audio_canvas);
         return TRUE;
      }
      if (event->button == GDK_BUTTON_PRIMARY && !(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK))) {
         memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
         gtk_widget_queue_draw(audio_canvas);
      }
      server_audio_view_clear(&v);
      if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS && !(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK))) {
         audio_pan_begin(event);
         return TRUE;
      }
      return FALSE;
   }
   if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS && !hit.on_port) {
      /* A selected rig's child is movable on its own. Only an explicit
       * Ctrl/Shift selection keeps other members active for a body drag. */
      if (audio_rig_title_selection &&
          !(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)))
         memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
      audio_rig_title_selection=FALSE;
   }
   if (audio_document && hit.node >= audio_trunk_base() &&
       hit.node < audio_trunk_base() + audio_document->trunk_count*2u) {
      if (!hit.on_port && event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS) {
         const guint relative=hit.node-audio_trunk_base();
         const guint index=relative/2u,side=relative%2u;
         const rr_audio_route_trunk_t *t=&audio_document->trunks[index];
         if (t->compound_page) {
            /* Double-click a mounted control to edit its original provider,
             * otherwise descend/ascend between A and B schematic pages. */
            if (side==0) for (guint k=0;k<t->face_control_count;k++) {
               const rr_audio_route_face_control_t *ctl=&t->face_controls[k];
               if (fabs(x-(v.nodes[hit.node].x+ctl->x))<=23. &&
                   fabs(y-(v.nodes[hit.node].y+ctl->y))<=27.) {
                  gchar *id=g_strdup(ctl->id);
                  server_audio_view_clear(&v);
                  if(!gtk_block_properties_dialog(id,audio_canvas))
                     audio_status_set("Mounted control provider is unavailable.");
                  g_free(id);
                  return TRUE;
               }
            }
            server_audio_view_clear(&v);
            audio_compound_open_page(index,side);
            return TRUE;
         }
         server_audio_view_clear(&v);
         audio_trunk_properties(index);
         return TRUE;
      }
      if (event->button == GDK_BUTTON_SECONDARY && !hit.on_port) {
         audio_trunk_menu(event, hit.node);
      } else if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS && audio_editable) {
         if (hit.on_port) {
            const rr_gtk_graph_port_t *pin = &v.nodes[hit.node].ports[hit.port];
            if (pin->unbound || !pin->output) {
               audio_drag_target = (gint)hit.node;
               audio_drag_target_pin = hit.port;
            } else {
               audio_drag_source = (gint)hit.node;
               audio_drag_source_pin = hit.port;
            }
         } else {
            const gboolean multi = (event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
            (void)rrui_patch_selection_index(audio_selected_nodes,
                  MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node,
                  (event->state & GDK_SHIFT_MASK) != 0,
                  (event->state & GDK_CONTROL_MASK) != 0);
            if (!multi) {
               audio_drag_node = (gint)hit.node;
               audio_drag_offset_x = x - v.nodes[hit.node].x;
               audio_drag_offset_y = y - v.nodes[hit.node].y;
            }
         }
      }
      audio_drag_x = x;
      audio_drag_y = y;
      server_audio_view_clear(&v);
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   const guint capture_base = audio_capture_base();
   const guint capture_count = audio_document ? audio_document->capture_count : 0;
   if (hit.node >= capture_base && hit.node < capture_base + capture_count) {
      const guint index = hit.node - capture_base;
      if (!hit.on_port && event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS) {
         const rr_audio_route_capture_node_t *card = &audio_document->captures[index];
         server_audio_view_clear(&v);
         rr_testgen_kind_t generator_kind;
         if (rr_testgen_source_parse(card->name, &generator_kind)) {
            audio_generator_configure(index);
         } else if (!card->virtual_slot) {
            audio_card_configure((gint)index);
         } else if (audio_status) {
            audio_status_set(
                               "Virtual sound device: generated Pulse/PipeWire endpoints; edit cables or use its context menu.");
         }
         return TRUE;
      }
      if (event->button == GDK_BUTTON_PRIMARY && !hit.on_port && event->type == GDK_BUTTON_PRESS) {
         const gboolean multi = (event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
         (void)rrui_patch_selection_index(audio_selected_nodes, MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node,
                                          (event->state & GDK_SHIFT_MASK) != 0, (event->state & GDK_CONTROL_MASK) != 0);
         if (!multi && audio_editable) {
            audio_drag_node = (gint)hit.node;
            audio_drag_offset_x = x - v.nodes[hit.node].x;
            audio_drag_offset_y = y - v.nodes[hit.node].y;
         }
      } else if (event->button == GDK_BUTTON_SECONDARY && !hit.on_port) {
         audio_physical_capture_menu(event, index);
      } else if (event->button == GDK_BUTTON_PRIMARY && hit.on_port && audio_editable) {
         if (v.nodes[hit.node].ports[hit.port].output) {
            audio_drag_source = (gint)hit.node;
            audio_drag_source_pin = hit.port;
         } else {
            audio_drag_target = (gint)hit.node;
            audio_drag_target_pin = hit.port;
         }
      }
      audio_drag_x = x;
      audio_drag_y = y;
      server_audio_view_clear(&v);
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   const guint gpio_base=audio_trunk_base()+
          (audio_document ? audio_document->trunk_count*2u : 0);
   guint tone_index;
   if (audio_tone_index(hit.node, &tone_index)) {
      if (!hit.on_port && event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS && audio_editable) {
         if (audio_tone_properties(&audio_document->tones[tone_index])) {
            audio_dirty = TRUE;
            audio_history_capture();
         }
      } else if (!hit.on_port && event->button == GDK_BUTTON_SECONDARY) {
         audio_tone_menu(event, tone_index);
      } else if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
         if (hit.on_port && audio_editable && hit.port == 1) {
            audio_drag_source = (gint)hit.node;
            audio_drag_source_pin = hit.port;
         } else if (hit.on_port && audio_editable && hit.port == 0) {
            audio_drag_target = (gint)hit.node;
            audio_drag_target_pin = hit.port;
         } else if (!hit.on_port) {
            const gboolean multi = (event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;
            (void)rrui_patch_selection_index(audio_selected_nodes, MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node,
               (event->state & GDK_SHIFT_MASK) != 0, (event->state & GDK_CONTROL_MASK) != 0);
            if (!multi && audio_editable) {
               audio_drag_node = (gint)hit.node;
               audio_drag_offset_x = x - v.nodes[hit.node].x;
               audio_drag_offset_y = y - v.nodes[hit.node].y;
            }
         }
         audio_drag_x = x;
         audio_drag_y = y;
      }
      server_audio_view_clear(&v);
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   if (hit.node >= gpio_base &&
       hit.node < gpio_base+srvgpio_controller_count()) {
      const guint gpio_index=hit.node-gpio_base;
      if ((event->button==GDK_BUTTON_SECONDARY && !hit.on_port) ||
          (event->button==GDK_BUTTON_PRIMARY && event->type==GDK_2BUTTON_PRESS && !hit.on_port)) {
         server_audio_view_clear(&v);
         if (event->button==GDK_BUTTON_PRIMARY && event->type==GDK_2BUTTON_PRESS)
            srvgpio_controller_dialog(gpio_index);
         else srvgpio_controller_menu(event,gpio_index);
         return TRUE;
      }
      if (event->button==GDK_BUTTON_PRIMARY && event->type==GDK_BUTTON_PRESS) {
         if (hit.on_port && audio_editable) {
            if (v.nodes[hit.node].ports[hit.port].output) {
               audio_drag_source=(gint)hit.node;
               audio_drag_source_pin=hit.port;
            } else {
               audio_drag_target=(gint)hit.node;
               audio_drag_target_pin=hit.port;
            }
         } else if (!hit.on_port) {
            (void)rrui_patch_selection_index(audio_selected_nodes,
                     MIN(v.count,G_N_ELEMENTS(audio_selected_nodes)),hit.node,FALSE,FALSE);
            if (audio_editable) {
               audio_drag_node=(gint)hit.node;
               audio_drag_offset_x=x-v.nodes[hit.node].x;
               audio_drag_offset_y=y-v.nodes[hit.node].y;
            }
         }
         audio_drag_x=x; audio_drag_y=y;
      }
      server_audio_view_clear(&v);
      if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   /* Native MESSAGE adapters use the same generic drag/wire handlers
    * and persistent add-on indices as the other server graph blocks. */
   if(audio_document) {
      const guint message_base=audio_tone_base()+audio_document->tone_count;
      if(hit.node>=message_base &&
         hit.node<message_base+audio_document->addon_count) {
         const guint index=hit.node-message_base;
         rr_audio_route_addon_t *addon=&audio_document->addons[index];
         const gboolean is_message=
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN) ||
            !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN);
         if(!is_message &&
            rr_audio_route_compound_instance_definition(addon) &&
            !hit.on_port && event->button==GDK_BUTTON_SECONDARY) {
            char instance[sizeof(addon->id)];
            g_strlcpy(instance,addon->id,sizeof(instance));
            server_audio_view_clear(&v);
            audio_ic_instance_label_popup(event,instance);
            return TRUE;
         }
         if(is_message) {
            if((!strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
                !strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN)) &&
               !hit.on_port && event->button==GDK_BUTTON_SECONDARY) {
               server_audio_view_clear(&v);
               audio_message_menu(event,index);
               return TRUE;
            }
            if(!hit.on_port && event->button==GDK_BUTTON_PRIMARY &&
               event->type==GDK_2BUTTON_PRESS) {
               server_audio_view_clear(&v);
               if(audio_editable && audio_lock_request_for_edit() &&
                  strcmp(addon->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN)) {
                  rr_audio_route_addon_t next=*addon;
                  if(audio_message_settings(&next) &&
                     rr_audio_route_document_addon_put(audio_document,&next)) {
                     audio_dirty=TRUE;audio_history_capture();audio_size_canvas();
                  }
               }
               return TRUE;
            }
            if(!hit.on_port && event->button==GDK_BUTTON_SECONDARY) {
               server_audio_view_clear(&v);
               audio_message_menu(event,index);
               return TRUE;
            }
            if(event->button==GDK_BUTTON_PRIMARY &&
               event->type==GDK_BUTTON_PRESS) {
               if(hit.on_port && audio_editable) {
                  if(v.nodes[hit.node].ports[hit.port].output) {
                     audio_drag_source=(gint)hit.node;
                     audio_drag_source_pin=hit.port;
                  } else {
                     audio_drag_target=(gint)hit.node;
                     audio_drag_target_pin=hit.port;
                  }
               } else if(!hit.on_port) {
                  const gboolean multi=(event->state &
                     (GDK_SHIFT_MASK|GDK_CONTROL_MASK))!=0;
                  (void)rrui_patch_selection_index(audio_selected_nodes,
                     MIN(v.count,G_N_ELEMENTS(audio_selected_nodes)),
                     hit.node,(event->state&GDK_SHIFT_MASK)!=0,
                     (event->state&GDK_CONTROL_MASK)!=0);
                  if(!multi && audio_editable) {
                     audio_drag_node=(gint)hit.node;
                     audio_drag_offset_x=x-v.nodes[hit.node].x;
                     audio_drag_offset_y=y-v.nodes[hit.node].y;
                  }
               }
               audio_drag_x=x;audio_drag_y=y;
            }
            server_audio_view_clear(&v);
            gtk_widget_queue_draw(audio_canvas);
            return TRUE;
         }
      }
   }
   /* SDR continuation nodes live after the modem list and before
    * independent sound cards; they have no sound-card sink indices. */
   if (hit.node >= audio_rigs->len * SB_COUNT + (audio_modems ? audio_modems->len : 0)) {
      if (event->button == GDK_BUTTON_PRIMARY && !hit.on_port && event->type == GDK_BUTTON_PRESS) {
         (void)rrui_patch_selection_index(audio_selected_nodes, MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node,
                                          (event->state & GDK_SHIFT_MASK) != 0, (event->state & GDK_CONTROL_MASK) != 0);
         if (audio_editable && !(event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) {
            audio_drag_node = (gint)hit.node;
            audio_drag_offset_x = x - v.nodes[hit.node].x;
            audio_drag_offset_y = y - v.nodes[hit.node].y;
         }
      } else if (event->button == GDK_BUTTON_SECONDARY && !hit.on_port) {
         audio_sdr_block_menu(event, hit.node);
      } else if (event->button == GDK_BUTTON_PRIMARY && hit.on_port && audio_editable) {
         if (v.nodes[hit.node].ports[hit.port].output) {
            audio_drag_source = (gint)hit.node;
            audio_drag_source_pin = hit.port;
         } else {
            audio_drag_target = (gint)hit.node;
            audio_drag_target_pin = hit.port;
         }
      }
      audio_drag_x = x;
      audio_drag_y = y;
      server_audio_view_clear(&v);
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   /* Named modem outputs are independent sources. A drag from their
    * PCM_OUT pin may feed the rig's network or HQ playback mixer without
    * ever entering the serial byte or physical PTT control plane. */
   if (hit.node >= audio_rigs->len * SB_COUNT) {
      if (event->button == GDK_BUTTON_PRIMARY && !hit.on_port && event->type == GDK_BUTTON_PRESS) {
         (void)rrui_patch_selection_index(audio_selected_nodes, MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node,
                                          (event->state & GDK_SHIFT_MASK) != 0, (event->state & GDK_CONTROL_MASK) != 0);
         gtk_widget_queue_draw(audio_canvas);
         if (!(event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) && audio_editable && audio_editable) {
            audio_drag_node = (gint)hit.node;
            audio_drag_offset_x = x - v.nodes[hit.node].x;
            audio_drag_offset_y = y - v.nodes[hit.node].y;
         }
         server_audio_view_clear(&v);
         return TRUE;
      }
      if (event->button == GDK_BUTTON_SECONDARY) {
         const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, hit.node - audio_rigs->len * SB_COUNT);
         if (!worker->is_sdr) {
            audio_modem_block_menu(event, hit.node - audio_rigs->len * SB_COUNT);
         } else {
            audio_sdr_block_menu(event, hit.node);
         }
      } else if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY && hit.on_port && v.nodes[hit.node].ports[hit.port].output &&
                 audio_editable) {
         audio_drag_source = (gint)hit.node;
         audio_drag_source_pin = hit.port;
         audio_drag_x = x;
         audio_drag_y = y;
      } else if (audio_status) {
         audio_status_set( "Modem worker: drag PCM_OUT to a network or HQ playback mixer.");
      }
      server_audio_view_clear(&v);
      return TRUE;
   }
   guint rig_index = hit.node / SB_COUNT, slot = hit.node % SB_COUNT;
   if (event->type == GDK_2BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY && !hit.on_port) {
      server_audio_view_clear(&v);
      if (slot == SB_RIG) {
         audio_backend_dialog(g_ptr_array_index(audio_rigs, rig_index));
      } else if (slot == SB_GAIN_CODEC || slot == SB_GAIN_SERIAL) {
         audio_gain_dialog(rig_index, slot);
      } else if (audio_status) {
         audio_status_set(
                            "This block has no separate settings yet; right-click for available routing actions.");
      }
      return TRUE;
   }
   if (event->button == GDK_BUTTON_SECONDARY) {
      server_audio_view_clear(&v);
      audio_block_menu(event, rig_index, slot);
      return TRUE;
   }
   if (event->button != GDK_BUTTON_PRIMARY || event->type != GDK_BUTTON_PRESS) {
      server_audio_view_clear(&v);
      return FALSE;
   }
   if (!hit.on_port) {
      /* The same RustyUI selection policy applies to all block types. */
      const gboolean multi = (event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
      (void)rrui_patch_selection_index(audio_selected_nodes, MIN(v.count, G_N_ELEMENTS(audio_selected_nodes)), hit.node, (event->state & GDK_SHIFT_MASK) != 0,
                                       (event->state & GDK_CONTROL_MASK) != 0);
      gtk_widget_queue_draw(audio_canvas);
      if (multi) {
         server_audio_view_clear(&v);
         return TRUE;
      }
   }
   if (!audio_editable) {
      server_audio_view_clear(&v);
      return TRUE;
   }
   if (hit.on_port && slot == SB_RIG && hit.port == 0) {
      audio_drag_target = (gint)hit.node;
      audio_drag_target_pin = hit.port;
   } else if (hit.on_port && slot == SB_RIG) {
      /* VFO_OUT/MODE_OUT -> FREQ/MODE and SDR slice inputs are
       * executable server PCM-document control edges. Never infer PTT
       * authority from these observational pins; PTT remains
       * an independently authorized input on the rig backend. */
      const rr_gtk_graph_port_t *port = &v.nodes[hit.node].ports[hit.port];
      if (port->output) {
         audio_drag_source = (gint)hit.node;
         audio_drag_source_pin = hit.port;
      } else {
         audio_drag_target = (gint)hit.node;
         audio_drag_target_pin = hit.port;
      }
   } else if (hit.on_port) {
      const rr_gtk_graph_port_t *port = &v.nodes[hit.node].ports[hit.port];
      if (port->output) {
         audio_drag_source = (gint)hit.node;
         audio_drag_source_pin = hit.port;
      } else {
         audio_drag_target = (gint)hit.node;
         audio_drag_target_pin = hit.port;
      }
   } else if (!hit.on_port) {
      audio_drag_node = (gint)hit.node;
      audio_drag_offset_x = x - v.nodes[hit.node].x;
      audio_drag_offset_y = y - v.nodes[hit.node].y;
   }
   audio_drag_x = x;
   audio_drag_y = y;
   server_audio_view_clear(&v);
   return TRUE;
}
static gboolean audio_canvas_motion(GtkWidget *widget, GdkEventMotion *event, gpointer user) {
   (void)user;
   if (!audio_canvas_is_active(widget)) return FALSE;
   if(audio_typed_block_motion(event)) return TRUE;
   if (!audio_place_active && !(event->state & GDK_BUTTON1_MASK) &&
       (audio_drag_node >= 0 || audio_drag_bounded)) {
      audio_end_block_gesture(FALSE);
   }
   GdkEventMotion placement_motion = *event;
   if (audio_place_active && !audio_panning) {
      rr_gtk_block_placement_pointer_move(&audio_place,event->x,event->y);
      rr_gtk_block_placement_motion(&audio_place, event->x / MAX(.1, audio_zoom),
                                   event->y / MAX(.1, audio_zoom));
      placement_motion.state |= GDK_BUTTON1_MASK;
      event = &placement_motion;
   }
   if (!(event->state & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK))) {
      if (audio_panning) {
         rrui_patch_cancel(&audio_patch_drag);
         audio_panning = FALSE;
      }
      if (!audio_wire_armed) {
         return FALSE;
      }
   }
   if (audio_panning && audio_scroller) {
      double dx = 0., dy = 0.;
      if (rrui_patch_pointer_move(&audio_patch_drag, &audio_patch_view, event->x_root, event->y_root, &dx, &dy)) {
         audio_patch_apply_view();
      }
      return TRUE;
   }
   if (audio_marquee_active && (event->state & GDK_BUTTON1_MASK)) {
      audio_marquee_x1 = event->x / audio_zoom;
      audio_marquee_y1 = event->y / audio_zoom;
      audio_marquee_update();
      return TRUE;
   }
   if (!audio_place_active && (event->state & GDK_BUTTON1_MASK) && server_mark_motion(event)) {
      return TRUE;
   }
   if (audio_drag_node >= 0) {
      audio_drag_edge_scroll(event);
   }
   double x = event->x / audio_zoom, y = event->y / audio_zoom;
   if (audio_drag_node >= 0 && audio_scroller) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      const double left = gtk_adjustment_get_value(h), top = gtk_adjustment_get_value(v);
      x = CLAMP(event->x, left, left + gtk_adjustment_get_page_size(h)) / audio_zoom;
      y = CLAMP(event->y, top, top + gtk_adjustment_get_page_size(v)) / audio_zoom;
   }
   if (audio_drag_node >= 0 && audio_rigs && audio_document) {
      const guint index = (guint)audio_drag_node;
      const guint rig_count = audio_rigs->len * SB_COUNT;
      const guint modem_count = audio_modems ? audio_modems->len : 0;
      const guint sink_base = rig_count + modem_count;
      if (!audio_motion_view_valid) {
         server_audio_view_build(&audio_motion_view);
         audio_motion_view_valid = TRUE;
      }
      server_audio_view_t *graph = &audio_motion_view;
      const guint count = MIN(graph->count, AUDIO_SELECTION_CAPACITY);
      double old_x = 0., old_y = 0.;
      if (index < rig_count) {
         audio_block_position(index / SB_COUNT, index % SB_COUNT, &old_x, &old_y);
      } else if (index < sink_base) {
         if (!audio_modem_position(index - rig_count, &old_x, &old_y, NULL)) {
            return FALSE;
         }
      } else if (index < count) {
         old_x = graph->nodes[index].x;
         old_y = graph->nodes[index].y;
      } else {
         /* Cached until gesture finishes. */
         return FALSE;
      }
      if (!audio_group_controller) {
         rrui_patch_box_t *initial = g_new0(rrui_patch_box_t, count);
         audio_selected_nodes[index] = true;
         for (guint n = 0; n < count; n++) {
            initial[n] = (rrui_patch_box_t){
               .x=graph->nodes[n].x, .y=graph->nodes[n].y,
               .w=RR_GTK_GRAPH_NODE_W, .h=rr_gtk_graph_node_height(&graph->nodes[n]),
               .selected=audio_selected_nodes[n], .hidden=graph->nodes[n].hidden
            };
         }
         audio_group_controller = rrui_patch_group_begin(initial, count, index,
             old_x + audio_drag_offset_x, old_y + audio_drag_offset_y);
         guint selected_count=0;
         for (guint n=0;n<count;n++)
            if (audio_selected_nodes[n]) selected_count++;
         /* Magnetic owner coupling must not turn a single rig child into
          * a whole-rig move. Unowned blocks can still dock on arrival,
          * and multi-selected/title-selected groups keep docking. */
         if (audio_group_controller && audio_dock_enabled &&
             (selected_count>1 || !rig_visual_owner(graph,index))) {
            uint32_t *owners = g_new0(uint32_t, count);
            for (guint n = 0; n < count; n++) {
               owners[n] = rig_visual_owner(graph, n);
            }
            (void)rrui_patch_group_set_owners(audio_group_controller, owners,
                                               count, audio_dock_capture, audio_zoom);
            g_free(owners);
         }
         g_free(initial);
      }
      if (audio_group_controller) {
         const rrui_patch_group_policy_t policy = {
            .grid=server_grid_size_read(server_rackbay_view?RRUI_VIEW_RACKBAY:RRUI_VIEW_PATCHBAY,NULL), .snap_origin=0.,
             .grid_y=server_rackbay_view ? RRUI_GTK_RACK_UNIT_H : 0.,
             .snap_origin_y=0.,
             .snap=server_rackbay_view || audio_snap_enabled, .zoom=audio_zoom,
            .limit_x=audio_drag_limit_x+RR_GTK_GRAPH_NODE_W,
            .limit_y=audio_drag_limit_y+audio_drag_extent_h,
            .max_step_px=1000000. /* pointer-locked; no artificial per-event lag */,
            .obstacles=(rrui_patch_obstacle_t)audio_obstacle_mode,
            .push_threshold=audio_push_threshold,
            .hybrid_delay_us=500 * G_TIME_SPAN_MILLISECOND,
            .jump_over=(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0,
            .jump_speed_px_s=900.,
            .dock_enabled=audio_dock_enabled,
            .dock_capture_px=audio_dock_capture,
            .dock_release_px=audio_dock_release,
            .dock_release_speed_px_s=audio_dock_speed
         };
         if (!rrui_patch_group_motion(audio_group_controller,x,y,
                 (event->state&GDK_SHIFT_MASK)!=0,
                 g_get_monotonic_time(),&policy)) {
            /* Cached until gesture finishes. */
            return FALSE;
         }
         /* The shared controller owns geometry. Server-specific document
          * writes below are still staged and revision-checked by RustyRig. */
         rr_gtk_graph_shove_box_t *boxes = g_new0(rr_gtk_graph_shove_box_t, count);
         for (guint n = 0; n < count; n++) {
            boxes[n] = (rr_gtk_graph_shove_box_t){.x=graph->nodes[n].x,
              .y=graph->nodes[n].y,.w=RR_GTK_GRAPH_NODE_W,
              .h=rr_gtk_graph_node_height(&graph->nodes[n]),.selected=audio_selected_nodes[n],
              .hidden=graph->nodes[n].hidden};
            (void)rrui_patch_group_position(audio_group_controller,n,
                  &boxes[n].x,&boxes[n].y,NULL);
         }
         /* Cache positions before moving the rig anchor. Unplaced workers
          * derive their initial positions from it, but must only move once. */
         double before_x[AUDIO_SELECTION_CAPACITY] = {0};
         double before_y[AUDIO_SELECTION_CAPACITY] = {0};
          for (guint n = 0; n < count && n < AUDIO_SELECTION_CAPACITY; n++) {
            double bx = 0., by = 0.;
            if (n < rig_count) {
               audio_block_position(n / SB_COUNT, n % SB_COUNT, &bx, &by);
            } else if (n < sink_base) {
               if (!audio_modem_position(n - rig_count, &bx, &by, NULL)) {
                  continue;
               }
            } else {
               bx = graph->nodes[n].x;
               by = graph->nodes[n].y;
            }
            before_x[n] = bx;
            before_y[n] = by;
         }
         for (guint n = 0; n < count && n < AUDIO_SELECTION_CAPACITY; n++) {
            if (!audio_selected_nodes[n] && boxes[n].x == before_x[n] && boxes[n].y == before_y[n])
               continue;
            double move_dx = boxes[n].x - before_x[n];
            double move_dy = boxes[n].y - before_y[n];
            if (!move_dx && !move_dy) {
               continue;
            }
            if (n < rig_count) {
               const rr_server_audio_rig_view_t *view = g_ptr_array_index(audio_rigs, n / SB_COUNT);
               rr_audio_route_rig_t *rig = audio_edit_override(view->id);
               if (!rig) {
                  continue;
               }
               const guint slot = n % SB_COUNT;
               rig->x[slot] = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
               rig->y[slot] = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
               rig->placed[slot] = true;
               audio_dirty = TRUE;
            } else if (n < sink_base) {
               const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, n - rig_count);
               if (worker->is_sdr) {
                  rr_audio_route_sdr_t *slice = rr_audio_route_document_sdr(audio_document, worker->name, true);
                  if (!slice) {
                     continue;
                  }
                  slice->x[0] = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
                  slice->y[0] = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
                  slice->placed[0] = true;
                  audio_dirty = TRUE;
               } else {
                  const gboolean existed = rr_audio_route_document_modem(audio_document, worker->rig_uuid, worker->name, false) != NULL;
                  rr_audio_route_modem_t *modem = rr_audio_route_document_modem(audio_document, worker->rig_uuid, worker->name, true);
                  if (!modem) {
                     continue;
                  }
                  if (!existed) {
                     modem->inherit_routing = true;
                  }
                  modem->x = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
                  modem->y = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
                  modem->placed = true;
                  audio_dirty = TRUE;
               }
            } else if (n>=audio_trunk_base()+audio_document->trunk_count*2u &&
                       n<audio_trunk_base()+audio_document->trunk_count*2u+srvgpio_controller_count()) {
               srvgpio_controller_move(n-(audio_trunk_base()+audio_document->trunk_count*2u),
                    CLAMP(before_x[n]+move_dx,0.,audio_drag_limit_x),
                    CLAMP(before_y[n]+move_dy,0.,audio_drag_limit_y));
            } else if (audio_tone_index(n, NULL)) {
               rr_audio_route_tone_t *tone = &audio_document->tones[n - audio_tone_base()];
               tone->x = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
               tone->y = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
               audio_dirty = TRUE;
            } else if (audio_document && n >= audio_trunk_base() +
                          audio_document->trunk_count*2u +
                          srvgpio_controller_count() +
                          audio_document->tone_count &&
                          n < audio_trunk_base() + audio_document->trunk_count*2u +
                          srvgpio_controller_count() +
                          audio_document->tone_count + audio_document->addon_count) {
               const guint base=audio_trunk_base()+audio_document->trunk_count*2u+
                  srvgpio_controller_count()+
                  audio_document->tone_count;
               rr_audio_route_addon_t *instance=&audio_document->addons[n-base];
               instance->x=CLAMP(before_x[n]+move_dx,0.,audio_drag_limit_x);
               instance->y=CLAMP(before_y[n]+move_dy,0.,audio_drag_limit_y);
               audio_dirty=TRUE;
            } else if(graph->ids[n] &&
                      g_str_has_prefix(graph->ids[n],"tci.")) {
               /* Companion media blocks move normally, but their XY
                * coordinates are client-local presentation metadata.
                * Only actual cable edits affect the server revision. */
               audio_tci_position_save(graph->ids[n],
                  CLAMP(before_x[n]+move_dx,0.,audio_drag_limit_x),
                  CLAMP(before_y[n]+move_dy,0.,audio_drag_limit_y));
            } else if (n >= audio_trunk_base()) {
               guint relative = n - audio_trunk_base();
               guint ti = relative / 2u, side = relative % 2u;
               if (ti >= audio_document->trunk_count) {
                  continue;
               }
               rr_audio_route_trunk_t *t = &audio_document->trunks[ti];
               t->x[side] = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
               t->y[side] = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
               audio_dirty = TRUE;
            } else if (n >= audio_capture_base() && n < audio_capture_base() + audio_document->capture_count) {
               rr_audio_route_capture_node_t *card = &audio_document->captures[n - audio_capture_base()];
               card->x = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
               card->y = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
               if (card->sink_ref) {
                  rr_audio_route_sink_node_t *sink = &audio_document->sinks[card->sink_ref - 1];
                  sink->x = card->x;
                  sink->y = card->y;
               }
               audio_dirty = TRUE;
            } else {
               guint modem_index = 0, part = 0;
               if (!audio_sdr_node(n, &modem_index, &part)) {
                  continue;
               }
               const rr_server_audio_modem_view_t *worker = g_ptr_array_index(audio_modems, modem_index);
               rr_audio_route_sdr_t *slice = rr_audio_route_document_sdr(audio_document, worker->name, true);
               if (!slice) {
                  continue;
               }
               slice->x[part] = CLAMP(before_x[n] + move_dx, 0., audio_drag_limit_x);
               slice->y[part] = CLAMP(before_y[n] + move_dy, 0., audio_drag_limit_y);
               slice->placed[part] = true;
               audio_dirty = TRUE;
            }
         }
         for (guint n = 0; n < count; n++) {
            graph->nodes[n].x = boxes[n].x;
            graph->nodes[n].y = boxes[n].y;
         }
         g_free(boxes);
      }
      /* Cached until gesture finishes. */
   }
   if (audio_drag_source >= 0 || audio_drag_target >= 0 || audio_drag_node >= 0) {
      audio_drag_x = x;
      audio_drag_y = y;
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   return FALSE;
}
static gboolean audio_canvas_release(GtkWidget *widget, GdkEventButton *event, gpointer user) {
   (void)user;
   if (!audio_canvas_is_active(widget)) return FALSE;
   if(audio_typed_drag[0] && event->button==GDK_BUTTON_PRIMARY) {
      audio_typed_drag[0]=0;
      if(audio_typed_drag_moved) {
         audio_history_capture();
         audio_status_set("IC block moved in typed-page draft; Apply pending.");
      }
      return TRUE;
   }
   if (audio_panning && rrui_patch_pointer_up(&audio_patch_drag, event->button)) {
      audio_panning = FALSE;
      return TRUE;
   }
   if (audio_place_active) {
      const gboolean commit=event->button==GDK_BUTTON_PRIMARY &&
         event->type==GDK_BUTTON_RELEASE && audio_place.pressed &&
         !audio_place.dragged &&
         hypot(event->x-audio_place.press_x,event->y-audio_place.press_y)<=5.;
      if(commit) (void)audio_place_trunk_avoid_overlap();
      rr_gtk_block_placement_button(&audio_place,event);
      if(commit && !audio_place_active) {
         audio_history_capture();
         audio_status_set("Block placed; automatic Apply pending.");
      }
      return TRUE;
   }
   if (server_mark_release(event)) {
      return TRUE;
   }
   if (event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }
   if (audio_marquee_active) {
      audio_marquee_x1 = event->x / audio_zoom;
      audio_marquee_y1 = event->y / audio_zoom;
      audio_marquee_update();
      audio_marquee_end();
      return TRUE;
   }
   if (audio_drag_bounded) {
      audio_drag_bounded = FALSE;
      audio_size_canvas();
   }
   gboolean handled = audio_drag_node >= 0 || audio_drag_source >= 0 || audio_drag_target >= 0;
   if (audio_drag_source >= 0 || audio_drag_target >= 0) {
      server_audio_view_t v;
      server_audio_view_build(&v);
      rr_gtk_graph_hit_t hit;
      double x = event->x / audio_zoom, y = event->y / audio_zoom;
      if (rr_gtk_graph_hit(v.nodes, v.count, x, y, 11., &hit) && hit.on_port) {
         gboolean same = (audio_drag_source == (gint)hit.node && audio_drag_source_pin == hit.port) ||
                         (audio_drag_target == (gint)hit.node && audio_drag_target_pin == hit.port);
         if (same) {
            audio_wire_armed = TRUE;
            if (audio_status) {
               audio_status_set( "Socket selected: click a destination pin to stage a cable; click the same socket to cancel.");
            }
            server_audio_view_clear(&v);
            gtk_widget_queue_draw(audio_canvas);
            return TRUE;
         }
         const rr_gtk_graph_hit_t origin = {
            .node = (guint)(audio_drag_source >= 0 ? audio_drag_source : audio_drag_target),
            .port = audio_drag_source >= 0 ? audio_drag_source_pin : audio_drag_target_pin,
            .on_port = TRUE};
         rr_gtk_graph_hit_t src = {0}, dst = {0};
         const gboolean pair = rr_gtk_graph_wire_pair(v.nodes, v.count, origin, hit, &src, &dst);
         gint from = pair ? (gint)src.node : -1;
         gint to = pair ? (gint)dst.node : -1;
         const guint source_pin = src.port, target_pin = dst.port;
         const gboolean compatible_direction = pair &&
            rrui_patch_wire_compatible((unsigned)v.nodes[from].ports[source_pin].signal + 1u, v.nodes[from].ports[source_pin].output,
                                       (unsigned)v.nodes[to].ports[target_pin].signal + 1u, v.nodes[to].ports[target_pin].output);
         const guint trunk_base = audio_trunk_base();
         const guint trunk_end=trunk_base+(audio_document?audio_document->trunk_count*2u:0u);
         if (from >= 0 && to >= 0 &&
             (((guint)from>=trunk_base && (guint)from<trunk_end) ||
              ((guint)to>=trunk_base && (guint)to<trunk_end))) {
            guint trunk = audio_trunk_node_index((guint)from) ? (guint)from : (guint)to;
            guint endpoint = trunk == (guint)from ? (guint)to : (guint)from;
            guint trunk_pin = trunk == (guint)from ? source_pin : target_pin;
            guint terminal_pin = trunk == (guint)from ? target_pin : source_pin;
            const gboolean select_wire=audio_document &&
               audio_document->trunks[(trunk-trunk_base)/2u].switch_mode &&
               trunk_pin+1u==v.nodes[trunk].port_count;
            const gboolean common_wire=audio_document &&
               audio_document->trunks[(trunk-trunk_base)/2u].switch_mode &&
               (trunk-trunk_base)%2u==
                  audio_document->trunks[(trunk-trunk_base)/2u].switch_common_face &&
               trunk_pin==0u;
            const gboolean accepted=select_wire && (event->state & GDK_CONTROL_MASK)?
               audio_trunk_select_wire(&v,trunk,endpoint,terminal_pin,FALSE):
               common_wire && (event->state & GDK_CONTROL_MASK)?
                  audio_trunk_common_wire(&v,trunk,endpoint,terminal_pin,FALSE):
               !(event->state & GDK_CONTROL_MASK) &&
                  audio_trunk_attach(&v,trunk,trunk_pin,endpoint,terminal_pin);
            if (!accepted) {
               char detail[320];
               g_snprintf(detail, sizeof(detail),
                          "Connection refused: %.65s/%s -> %.65s/%s: invalid trunk pin, direction, type or live server route",
                          v.nodes[from].title ? v.nodes[from].title : "(source)",
                          source_pin < v.nodes[from].port_count && v.nodes[from].ports[source_pin].name ?
                             v.nodes[from].ports[source_pin].name : "?",
                          v.nodes[to].title ? v.nodes[to].title : "(destination)",
                          target_pin < v.nodes[to].port_count && v.nodes[to].ports[target_pin].name ?
                             v.nodes[to].ports[target_pin].name : "?");
               audio_status_set(detail);
            }
         } else if (from >= 0 && to >= 0 && compatible_direction) {
            gboolean accepted = audio_server_link_edit(&v, (guint)from, source_pin, (guint)to, target_pin, !(event->state & GDK_CONTROL_MASK));
            if (accepted) {
               const gboolean gpio_live=(guint)from>=trunk_end && (guint)to>=trunk_end;
               audio_status_set(gpio_live ? "GPIO cable requested; server will apply after authorization." :
                                            "Cable staged. Click APPLY to update the live server.");
            } else {
               char detail[320];
               g_snprintf(detail, sizeof(detail),
                          "Connection refused: %.65s/%s -> %.65s/%s: unsupported or unsafe route",
                          v.nodes[from].title ? v.nodes[from].title : "(source)",
                          v.nodes[from].ports[source_pin].name ? v.nodes[from].ports[source_pin].name : "?",
                          v.nodes[to].title ? v.nodes[to].title : "(destination)",
                          v.nodes[to].ports[target_pin].name ? v.nodes[to].ports[target_pin].name : "?");
               audio_status_set(detail);
            }
         } else {
            char detail[320];
            g_snprintf(detail, sizeof(detail),
                       "Connection refused: %.65s -> %.65s: socket types or IN/OUT directions do not match",
                       from >= 0 && (guint)from < v.count && v.nodes[from].title ?
                          v.nodes[from].title : "(source)",
                       to >= 0 && (guint)to < v.count && v.nodes[to].title ?
                          v.nodes[to].title : "(destination)");
            audio_status_set(detail);
         }
      } else {
         audio_status_set("Connection refused: no compatible socket within snap tolerance");
      }
      server_audio_view_clear(&v);
   }
   if (audio_drag_node >= 0) {
      audio_size_canvas();
   }
   srvgpio_flush_positions();
   audio_drag_node = -1;
   server_audio_motion_clear();
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   audio_history_capture();
   if (!audio_wire_armed) {
      audio_drag_source = audio_drag_target = -1;
   }
   if (handled) {
      gtk_widget_queue_draw(audio_canvas);
   }
   return handled;
}
/* Human-readable data comes from the authoritative staged document. */
static const char *audio_wire_kind_name(const rr_gtk_graph_edge_t *edge,
                                        const rr_gtk_graph_port_t *port) {
   if (port) {
      switch (port->signal) {
      case RR_GTK_GRAPH_SIGNAL_AUDIO: return "AUDIO";
      case RR_GTK_GRAPH_SIGNAL_NUMBER: return "NUMBER";
      case RR_GTK_GRAPH_SIGNAL_REAL: return "REAL";
      case RR_GTK_GRAPH_SIGNAL_BOOLEAN: return "BOOL";
      case RR_GTK_GRAPH_SIGNAL_SERIAL: return "SERIAL";
      case RR_GTK_GRAPH_SIGNAL_SPECTRUM: return "SPECTRUM";
      case RR_GTK_GRAPH_SIGNAL_IQ: return "IQ";
      case RR_GTK_GRAPH_SIGNAL_TEXT: return "TEXT";
      case RR_GTK_GRAPH_SIGNAL_MESSAGE: return "MESSAGE";
      }
   }
   return edge->kind==RR_GTK_GRAPH_COS?"COS":
          edge->kind==RR_GTK_GRAPH_CONTROL?"BOOL":
          edge->kind==RR_GTK_GRAPH_NUMBER?"NUMBER":"AUDIO";
}
/* The full remote A/Z pin inventory belongs in the properties editor.
 * On-canvas hover should not consume half the available graph viewport. */
static gchar *audio_trunk_hover_details(unsigned index) {
   if (!audio_document || index>=audio_document->trunk_count) return NULL;
   const rr_audio_route_trunk_t *t=&audio_document->trunks[index];
   return g_strdup_printf("%s\\nA: Page %u · Z: Page %u\\n%u circuit%s",
      t->label[0]?t->label:"Trunk",t->page[0],t->page[1],
      t->circuits,t->circuits==1?"":"s");
}
static gchar *audio_edge_hover_details(const server_audio_view_t *v,guint i) {
   if (!v || i>=v->edge_count) return NULL;
   const rr_gtk_graph_edge_t *e=&v->edges[i];
   if (e->from>=v->count || e->to>=v->count) return NULL;
   guint base=audio_trunk_base();
   const guint trunk_end=base+(audio_document?audio_document->trunk_count*2u:0u);
   if ((e->from>=base && e->from<trunk_end) ||
       (e->to>=base && e->to<trunk_end))
      return audio_trunk_hover_details(((e->from>=base && e->from<trunk_end?e->from:e->to)-base)/2u);
   const rr_gtk_graph_node_t *a=&v->nodes[e->from],*z=&v->nodes[e->to];
   const rr_gtk_graph_port_t *ap=e->exact_ports && e->from_port<a->port_count?
      &a->ports[e->from_port]:audio_wire_port(a,TRUE,e->src_pin==RR_GTK_GRAPH_PIN_RIGHT);
   const rr_gtk_graph_port_t *zp=e->exact_ports && e->to_port<z->port_count?
      &z->ports[e->to_port]:audio_wire_port(z,FALSE,e->dst_pin==RR_GTK_GRAPH_PIN_RIGHT);
   const char *an=v->ids[e->from]?v->ids[e->from]:a->title;
   const char *zn=v->ids[e->to]?v->ids[e->to]:z->title;
   GString *text=g_string_new(NULL);
   g_string_append_printf(text,"%s\nA: %s%s%s\nZ: %s%s%s",
      audio_wire_kind_name(e,ap),an?an:"?",
      ap&&ap->name?" / ":"",ap&&ap->name?ap->name:"",
      zn?zn:"?",zp&&zp->name?" / ":"",zp&&zp->name?zp->name:"");
   return g_string_free(text,FALSE);
}
static gboolean rig_group_set_tooltip(GtkTooltip *tip,guint index) {
   if (!audio_rigs || index>=audio_rigs->len) return FALSE;
   const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,index);
   const rr_rig_group_info_t *info=rig_group_info(rig);
   if (!info) return FALSE;
   gchar *details=g_strdup_printf("Rig group: %s\nScript name: %s%s%s",
      info->label,info->name,info->description[0]?"\n":"",info->description);
   gtk_tooltip_set_text(tip,details);
   g_free(details);
   return TRUE;
}
/* The visible labels are compact; hover shows exact backend identities,
 * configuration and individual pin direction/type. No remote data is edited. */
static gboolean audio_canvas_tooltip(GtkWidget *widget, gint px, gint py, gboolean keyboard, GtkTooltip *tip, gpointer user) {
   (void)user;
   if (!audio_canvas_is_active(widget)) return FALSE;
   if (keyboard || !audio_loaded) {
      return FALSE;
   }
   server_audio_view_t graph;
   server_audio_view_build(&graph);
   rr_gtk_graph_hit_t hit;
   gboolean found = rr_gtk_graph_hit(graph.nodes, graph.count, px / audio_zoom, py / audio_zoom, 11., &hit);
   if (found && audio_document && hit.node>=audio_trunk_base() &&
       hit.node<audio_trunk_base()+audio_document->trunk_count*2u) {
      gchar *details=audio_trunk_hover_details((hit.node-audio_trunk_base())/2u);
      if (details) rrui_gtk_wire_tooltip(tip,details);
      g_free(details);
      server_audio_view_clear(&graph);
      return TRUE;
   }
   if (!found) {
      const double x=px/audio_zoom, y=py/audio_zoom;
      gint group=audio_rig_group_at(&graph,x,y,NULL,2);
      if (group>=0) {
         gboolean ok=rig_group_set_tooltip(tip,(guint)group);
         server_audio_view_clear(&graph);
         return ok;
      }
      gint wire=audio_wire_hit_mode(&graph,px/audio_zoom,py/audio_zoom,TRUE);
      if (wire>=0) {
         gchar *details=audio_edge_hover_details(&graph,(guint)wire);
         gboolean ok=details!=NULL;
         if (details) rrui_gtk_wire_tooltip(tip,details);
         g_free(details);
         server_audio_view_clear(&graph);
         return ok;
      }
      group=audio_rig_group_at(&graph,x,y,NULL,0);
      if (group>=0) {
         gboolean ok=rig_group_set_tooltip(tip,(guint)group);
         server_audio_view_clear(&graph);
         return ok;
      }
   }
   if (found) {
      const rr_gtk_graph_node_t *node = &graph.nodes[hit.node];
      const char *pin_name = "", *direction = "", *signal = "";
      if (hit.on_port && hit.port < node->port_count) {
         const rr_gtk_graph_port_t *port = &node->ports[hit.port];
         pin_name = port->name ? port->name : "";
         direction = port->output ? "OUT" : "IN";
         signal = port->signal == RR_GTK_GRAPH_SIGNAL_AUDIO ? "PCM" : port->signal == RR_GTK_GRAPH_SIGNAL_NUMBER ? "number" : "boolean";
      }
      gchar *network = NULL;
      if (node->network_frames_sent_known)
         network = g_strdup_printf("\nEncoded AUDIO frames queued for subscribers: %" G_GUINT64_FORMAT
                                   "\nOne frame queued to two listeners counts twice; receipt not confirmed.",
                                   node->network_frames_sent);
      else if (node->network_frames_received_known)
         network = g_strdup_printf("\nEncoded AUDIO frames accepted for TX decoding: %" G_GUINT64_FORMAT,
                                   node->network_frames_received);
      gchar *details = g_strdup_printf("%s\n%s\n%s%s%s%s%s%s%s", node->title ? node->title : "", graph.ids[hit.node] ? graph.ids[hit.node] : "",
                                       graph.details[hit.node] ? graph.details[hit.node] : "", hit.on_port ? "\n" : "", pin_name, hit.on_port ? " — " : "",
                                       hit.on_port ? direction : "",
                                       node->pcm_stats ? "\nPCM Q/D/U: unavailable from server\nQueue low/high: unavailable from server" : "",
                                       network ? network : "");
      g_free(network);
      if (node->pcm_input_frames_known || node->pcm_output_frames_known) {
         GString *pcm = g_string_new(details);
         if (node->pcm_input_frames_known) {
            g_string_append_printf(pcm, "\nPCM input frames: %" G_GUINT64_FORMAT, node->pcm_input_frames);
         }
         if (node->pcm_output_frames_known) {
            g_string_append_printf(pcm, "\nPCM output frames: %" G_GUINT64_FORMAT, node->pcm_output_frames);
         }
         g_free(details);
         details = g_string_free(pcm, FALSE);
      }
      if (details) {
         if (hit.on_port) {
            gchar *with_type = g_strdup_printf("%s (%s)", details, signal);
            gtk_tooltip_set_text(tip, with_type);
            g_free(with_type);
         } else {
            gtk_tooltip_set_text(tip, details);
         }
      }
      g_free(details);
   }
   server_audio_view_clear(&graph);
   return found;
}
/* Keyboard movement uses the same layout-only draft setters as alignment.
 * Nothing here touches live audio wiring or bypasses Apply permissions. */
static gboolean audio_keyboard_navigation(GdkEventKey *event) {
   rrui_gtk_patch_navigation_t nav = rrui_gtk_patch_navigation(event);
   if (!nav.toggle_move && !nav.dx && !nav.dy) return FALSE;
   gboolean has_selection = FALSE;
   for (guint i = 0; i < G_N_ELEMENTS(audio_selected_nodes); i++) {
      if (audio_selected_nodes[i]) {
         has_selection = TRUE;
         break;
      }
   }
   if (nav.toggle_move) {
      if (!has_selection || !audio_editable) {
         audio_keyboard_move_mode = FALSE;
         return FALSE;
      }
      audio_keyboard_move_mode = !audio_keyboard_move_mode;
      if (audio_status) audio_status_set(audio_keyboard_move_mode ?
         "MOVE: arrows/numpad nudge selected blocks; Enter finishes, Escape cancels." :
         "Keyboard move finished; arrow keys pan the canvas.");
      return TRUE;
   }
   if (!has_selection || !audio_keyboard_move_mode || !audio_editable) {
      if (!GTK_IS_SCROLLED_WINDOW(audio_scroller)) return FALSE;
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      const double step = 36.;
      gtk_adjustment_set_value(h, CLAMP(gtk_adjustment_get_value(h) + nav.dx * step,
                                      gtk_adjustment_get_lower(h),
                                      MAX(gtk_adjustment_get_lower(h),
                                          gtk_adjustment_get_upper(h) - gtk_adjustment_get_page_size(h))));
      gtk_adjustment_set_value(v, CLAMP(gtk_adjustment_get_value(v) + nav.dy * step,
                                      gtk_adjustment_get_lower(v),
                                      MAX(gtk_adjustment_get_lower(v),
                                          gtk_adjustment_get_upper(v) - gtk_adjustment_get_page_size(v))));
      return TRUE;
   }
   if (!audio_loaded || !audio_document || !audio_rigs) return TRUE;
   server_audio_view_t view;
   server_audio_view_build(&view);
   gboolean changed = FALSE;
   const double step = (event->state & GDK_SHIFT_MASK) ? 1. :
                       (server_rackbay_view || audio_snap_enabled) ? 20. : 8.;
   for (guint i = 0; i < MIN(view.count, G_N_ELEMENTS(audio_selected_nodes)); i++) {
      if (!audio_selected_nodes[i] || view.nodes[i].hidden || !view.ids[i]) continue;
      const double x = MAX(0., view.nodes[i].x + nav.dx * step);
      const double y = MAX(0., view.nodes[i].y + nav.dy * step);
      if (x == view.nodes[i].x && y == view.nodes[i].y) continue;
      audio_arrange_set_position(i, x, y);
      changed = TRUE;
   }
   server_audio_view_clear(&view);
   if (changed) {
      srvgpio_flush_positions();
      audio_history_capture();
      audio_size_canvas();
      gtk_widget_queue_draw(audio_canvas);
   }
   return TRUE;
}

static gboolean audio_canvas_key_action(GtkWidget *widget, GdkEventKey *event, gpointer user) {
   (void)widget;
   (void)user;
   const rrui_gtk_patch_key_action_t shortcut =
      rrui_gtk_patch_key_action(event);
   if (shortcut == RRUI_GTK_PATCH_KEY_CANCEL && rr_marks_cancel(server_marks)) {
      server_marks_save();
      return TRUE;
   }
   if (shortcut == RRUI_GTK_PATCH_KEY_UNDO ||
       shortcut == RRUI_GTK_PATCH_KEY_REDO) {
      const gboolean redo = shortcut == RRUI_GTK_PATCH_KEY_REDO;
      /* Graph history wins; annotation history is the fallback. */
      if (audio_loaded && audio_history_step(redo)) return TRUE;
      if (server_annotations_visible && server_marks &&
          rr_marks_history(server_marks,redo)) {
         server_marks_save();
         return TRUE;
      }
      return FALSE;
   }
   if (server_annotations_visible && server_marks &&
       (event->keyval == GDK_KEY_Delete ||
        event->keyval == GDK_KEY_BackSpace) &&
       server_marks->tool == RR_MARK_SELECT &&
       rr_marks_delete_selected(server_marks)) {
      server_marks_save();
      return TRUE;
   }
   if ((event->keyval == GDK_KEY_Delete ||
        event->keyval == GDK_KEY_BackSpace) && audio_loaded && audio_rigs) {
      guint candidate = G_MAXUINT, selected_count = 0;
      for (guint i = 0; i < audio_rigs->len * SB_COUNT; i++) {
         if (!audio_selected_nodes[i]) {
            continue;
         }
         selected_count++;
         if (i % SB_COUNT == SB_RIG) {
            candidate = i / SB_COUNT;
         }
      }
      if (selected_count == 1 && candidate != G_MAXUINT) {
         audio_delete_rig(candidate);
         return TRUE;
      }
   }
   if (shortcut == RRUI_GTK_PATCH_KEY_SELECT_ALL) {
      audio_rig_title_selection = FALSE; /* explicit selection, not a title gesture */
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
      if (audio_loaded && audio_rigs) {
         server_audio_view_t view;
         server_audio_view_build(&view);
         for (guint n = 0; n < MIN(view.count,
                                     G_N_ELEMENTS(audio_selected_nodes)); n++)
            audio_selected_nodes[n] = !view.nodes[n].hidden;
         server_audio_view_clear(&view);
      }
      if (server_marks) {
         for (guint i = 0; i < server_marks->items->len; i++) {
            RRMark *mark = g_ptr_array_index(server_marks->items, i);
            mark->selected = TRUE;
         }
      }
   } else if (shortcut == RRUI_GTK_PATCH_KEY_CANCEL) {
      audio_rig_title_selection = FALSE;
      audio_keyboard_move_mode = FALSE;
      g_clear_pointer(&audio_group_controller,rrui_patch_group_free);
      audio_drag_node = -1;
      audio_wire_armed = FALSE;
      audio_drag_source = audio_drag_target = -1;
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
   } else return FALSE;
   gtk_widget_queue_draw(audio_canvas);
   return TRUE;
}

static rrui_gtk_patch_hotkey_t srvrouting_hotkeys[] = {
   RRUI_GTK_PATCH_DEFAULT_HOTKEYS("srvrouting", "SrvRouting")
};
static bool srvrouting_hotkey_handler(const char *id,void *input,void *data) {
   (void)id; (void)input;
   if (!audio_canvas || !gtk_widget_has_focus(audio_canvas)) return false;
   const rrui_gtk_patch_hotkey_t *binding=data;
   GdkEventKey action={.type=GDK_KEY_PRESS,.keyval=binding->keyval,.state=binding->modifiers};
   return audio_canvas_key_action(audio_canvas,&action,NULL);
}
/* The same finder UI, populated from this host's staged graph. */
static void server_find_block_clicked(GtkButton *button, gpointer unused) {
   (void)button;
   if (!audio_document || !audio_loaded || !GTK_IS_WIDGET(audio_canvas)) {
      return;
   }
   graph_editor_state_t *owner = graph_editor_active;
   GtkListStore *store = rr_gtk_find_block_store();
   const guint original = audio_active_page;
   for (size_t p = 0; p < audio_document->page_count; p++) {
      audio_active_page = audio_document->pages[p].id;
      server_audio_view_t view = {0};
      server_audio_view_build(&view);
      for (guint i = 0; i < view.count; i++) {
         if (!view.nodes[i].hidden && view.ids[i]) {
            rr_gtk_find_block_add(store, view.ids[i], view.nodes[i].title, audio_active_page);
         }
      }
      server_audio_view_clear(&view);
      if (audio_active_page == original) {
         rr_gtk_find_annotations(store, server_marks, original);
      } else {
         char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, audio_view_identity(), -1);
         char *key = g_strdup_printf("server.audio.annotations.%s.page.%u", hash, audio_active_page);
         char *saved = rrclient_database_setting_get(key);
         g_free(key);
         if (!saved && audio_active_page == 1) {
            key = g_strdup_printf("server.audio.annotations.%s", hash);
            saved = rrclient_database_setting_get(key);
            g_free(key);
         }
         RRMarks *marks = rr_marks_new(NULL, NULL);
         if (saved && rr_marks_load(marks, saved)) rr_gtk_find_annotations(store, marks, audio_active_page);
         rr_marks_free(marks);
         g_free(saved);
         g_free(hash);
      }
   }
   audio_active_page = original;
   guint page = original;
   char *id = GPOINTER_TO_INT(unused) ?
      rr_gtk_find_block_next(audio_canvas, store, page, &page) : NULL;
   if (!id) id = rr_gtk_find_block_dialog(audio_canvas, "Find Block — SrvRouting", store, page, &page);
   g_object_unref(store);
   if (id && owner == graph_editor_active && audio_loaded && audio_document) {
      GtkWidget *selector = g_object_get_data(G_OBJECT(audio_canvas), "rr-find-view-selector");
      if (GTK_IS_COMBO_BOX(selector) && gtk_combo_box_get_active(GTK_COMBO_BOX(selector)) == 2) {
         gtk_combo_box_set_active(GTK_COMBO_BOX(selector), server_rackbay_view ? 1 : 0);
      }
      if (page != audio_active_page) {
         char number[24];
         g_snprintf(number, sizeof(number), "%u", page);
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(audio_pages_combo), number);
      }
      if (g_str_has_prefix(id, "annotation:")) {
         double x, y, w, h;
         if (rr_gtk_find_annotation_focus(server_marks, id, &x, &y, &w, &h) &&
             GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
            GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            gtk_adjustment_set_value(ha, (x + w*.5)*audio_zoom - gtk_adjustment_get_page_size(ha)*.5);
            gtk_adjustment_set_value(va, (y + h*.5)*audio_zoom - gtk_adjustment_get_page_size(va)*.5);
            gtk_widget_queue_draw(audio_canvas);
         }
         g_free(id);
         return;
      }
      server_audio_view_t view = {0};
      server_audio_view_build(&view);
      for (guint i = 0; i < view.count; i++) {
         if (view.nodes[i].hidden || g_strcmp0(view.ids[i], id)) {
            continue;
         }
         const rr_gtk_graph_node_t *node = &view.nodes[i];
         memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
         if (i < G_N_ELEMENTS(audio_selected_nodes)) {
            audio_selected_nodes[i] = TRUE;
         }
         if (GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
            GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
            double w = gtk_adjustment_get_page_size(h), height = gtk_adjustment_get_page_size(v);
            double wanted = MIN(2., MIN(w / (RR_GTK_GRAPH_NODE_W + 70.),
                                        height / (rr_gtk_graph_node_height(node) + 70.)));
            audio_zoom = rrui_gtk_patch_zoom_clamp(MAX(audio_zoom, wanted));
            if (GTK_IS_RANGE(audio_zoom_slider)) {
               gtk_range_set_value(GTK_RANGE(audio_zoom_slider), audio_zoom);
            }
            audio_size_canvas();
            gtk_adjustment_set_value(h, (node->x + RR_GTK_GRAPH_NODE_W * .5) * audio_zoom - w * .5);
            gtk_adjustment_set_value(v, (node->y + rr_gtk_graph_node_height(node) * .5) * audio_zoom - height * .5);
         }
         gtk_widget_queue_draw(audio_canvas);
         break;
      }
      server_audio_view_clear(&view);
   }
   g_free(id);
}
static void srvrouting_hotkeys_register(void) {
   static gboolean registered;
   if (registered) return;
   registered=TRUE;
   for(unsigned i=0;i<G_N_ELEMENTS(srvrouting_hotkeys);i++) {
      rrui_gtk_patch_hotkey_t *b=&srvrouting_hotkeys[i];
      rr_hotkey_register(b->id,b->label,b->keys,"^main/(SrvRouting|Remote)$",NULL,srvrouting_hotkey_handler,b);
   }
}
static gboolean audio_canvas_key(GtkWidget *widget,GdkEventKey *event,gpointer unused) {
   (void)unused;
   if (!audio_canvas_is_active(widget)) return FALSE;
   if (((event->state & (GDK_CONTROL_MASK|GDK_MOD1_MASK|GDK_SHIFT_MASK)) == GDK_CONTROL_MASK &&
        (event->keyval == GDK_KEY_f || event->keyval == GDK_KEY_F)) ||
       (event->keyval == GDK_KEY_F3 &&
        !(event->state & (GDK_CONTROL_MASK|GDK_MOD1_MASK|GDK_SHIFT_MASK)))) {
      server_find_block_clicked(NULL,
         GINT_TO_POINTER(event->keyval == GDK_KEY_F3));
      return TRUE;
   }
   if (rr_gtk_block_placement_key(&audio_place, event)) {
      if (audio_place_active) {
         audio_status_set("Move the new block, click to place, or press Escape to cancel.");
      } else {
         audio_status_set("Block placement cancelled.");
      }
      return TRUE;
   }
   if (audio_keyboard_navigation(event)) return TRUE;
   return gtk_hotkey_dispatch_canvas(widget,event);
}

static void audio_zoom_changed(GtkRange *range, gpointer user) {
   (void)user;
   if (audio_zoom_syncing) return;
   rrui_schematic_viewer_t *schematic=server_active_schematic();
   if (schematic) {
      rrui_schematic_viewer_zoom_set(schematic,gtk_range_get_value(range));
      return;
   }
   audio_zoom = gtk_range_get_value(range);
   audio_size_canvas();
}
static void audio_zoom_step(GtkButton *button, gpointer direction) {
   (void)button;
   double current=audio_zoom;
   rrui_schematic_viewer_t *schematic=server_active_schematic();
   if (schematic) {
      rrui_gtk_patch_editor_t *e=rrui_gtk_patch_editor_get(schematic->canvas);
      if (e) current=e->view.zoom;
   }
   gtk_range_set_value(GTK_RANGE(audio_zoom_slider),
                       rrui_gtk_patch_zoom_step(current,GPOINTER_TO_INT(direction)));
}
static void audio_zoom_reset(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   gtk_range_set_value(GTK_RANGE(audio_zoom_slider), 1.);
   if (server_active_schematic()) return;
   if (audio_scroller) {
      GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(
         GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(
         GTK_SCROLLED_WINDOW(audio_scroller));
      gtk_adjustment_set_value(h,gtk_adjustment_get_lower(h));
      gtk_adjustment_set_value(v,gtk_adjustment_get_lower(v));
   }
}
/* SrvRouting plugs its scroll-backed graph into the same viewport
 * controller as local Routing. Backend-specific adjustments stay here. */
static void server_viewport_pan(double dx, double dy, void *user) {
   (void)user;
   if (!GTK_IS_SCROLLED_WINDOW(audio_scroller))
      return;
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   audio_patch_read_view();
   rrui_patch_scroll(&audio_patch_view,
       dx * gtk_adjustment_get_step_increment(h) * 3.,
       dy * gtk_adjustment_get_step_increment(v) * 3.);
   audio_patch_apply_view();
}
static void server_viewport_zoom(double factor, double x, double y, void *user) {
   (void)user;
   if (!GTK_IS_SCROLLED_WINDOW(audio_scroller) ||
       !GTK_IS_RANGE(audio_zoom_slider))
      return;
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   const double old_h = gtk_adjustment_get_value(h);
   const double old_v = gtk_adjustment_get_value(v);
   const double old_zoom = MAX(.10, audio_zoom);
   gtk_range_set_value(GTK_RANGE(audio_zoom_slider),
       rrui_gtk_patch_zoom_clamp(audio_zoom * factor));
   /* The scroll event's x/y are content-local, while adjustments use
    * viewport coordinates. Both editors now use identical anchor math. */
   const double new_h = -rrui_gtk_patch_zoom_anchor(
       x - old_h, -old_h, old_zoom, audio_zoom);
   const double new_v = -rrui_gtk_patch_zoom_anchor(
       y - old_v, -old_v, old_zoom, audio_zoom);
   gtk_adjustment_set_value(h, CLAMP(new_h,
       gtk_adjustment_get_lower(h),
       MAX(gtk_adjustment_get_lower(h),
           gtk_adjustment_get_upper(h) - gtk_adjustment_get_page_size(h))));
   gtk_adjustment_set_value(v, CLAMP(new_v,
       gtk_adjustment_get_lower(v),
       MAX(gtk_adjustment_get_lower(v),
           gtk_adjustment_get_upper(v) - gtk_adjustment_get_page_size(v))));
}
static gboolean audio_canvas_scroll(GtkWidget *widget, GdkEventScroll *event, gpointer unused) {
   (void)unused;
   if (!audio_canvas_is_active(widget)) return FALSE;
   if (!GTK_IS_SCROLLED_WINDOW(audio_scroller))
      return FALSE;
   const rrui_gtk_patch_viewport_backend_t backend = {
      .pan = server_viewport_pan, .zoom = server_viewport_zoom
   };
   return rrui_gtk_patch_viewport_scroll(event, &backend);
}
static void server_obstacle_mode_changed(GtkComboBox *combo, gpointer unused) {
   (void)unused;
   const char *id = gtk_combo_box_get_active_id(combo);
   audio_obstacle_mode = id && !strcmp(id, "glide") ? 0 : id && !strcmp(id, "shove") ? 1 : 2;
   rrclient_database_setting_set("ui.patchbay.panning.obstacle-mode", audio_obstacle_mode == 0 ? "glide" : audio_obstacle_mode == 1 ? "shove" : "hybrid");
}
static void server_push_resistance_changed(GtkSpinButton *spin, gpointer unused) {
   (void)unused;
   audio_push_threshold = gtk_spin_button_get_value(spin);
   char value[24];
   g_snprintf(value, sizeof(value), "%.0f", audio_push_threshold);
   rrclient_database_setting_set("ui.patchbay.panning.push-threshold", value);
}
static void server_docking_changed(GtkWidget *widget, gpointer unused) {
   (void)unused;
   const char *key = g_object_get_data(G_OBJECT(widget), "rr-dock-key");
   if (!key) return;
   char value[40];
   if (GTK_IS_TOGGLE_BUTTON(widget)) {
      g_strlcpy(value, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)) ? "true" : "false", sizeof(value));
   } else if (GTK_IS_SPIN_BUTTON(widget)) {
      g_snprintf(value, sizeof(value), "%.0f", gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget)));
   } else {
      return;
   }
   rrclient_database_setting_set(key, value);
   audio_docking_settings_load();
}
static void server_edge_scroll_toggled(GtkToggleButton *toggle, gpointer unused) {
   (void)unused;
   audio_edge_scroll_enabled = gtk_toggle_button_get_active(toggle);
   rrclient_database_setting_set("ui.patchbay.panning.enabled", audio_edge_scroll_enabled ? "1" : "0");
}
static void server_reset_view(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_scroller) {
      return;
   }
   GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   gtk_adjustment_set_value(h, gtk_adjustment_get_lower(h));
   gtk_adjustment_set_value(v, gtk_adjustment_get_lower(v));
}
static void audio_snap_toggled(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   audio_snap_enabled = gtk_toggle_button_get_active(button);
}
static void server_auto_place_changed(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   server_auto_place_enabled = gtk_toggle_button_get_active(button);
   rrclient_database_setting_set(SERVER_AUTO_PLACE_KEY, server_auto_place_enabled ? "true" : "false");
}
static void audio_wire_sag_changed(GtkSpinButton *spin, gpointer unused) {
   (void)unused;
   rr_gtk_routing_wire_sag_set(gtk_spin_button_get_value(spin));
}
/* Reuse the exact same graph geometry and edge topology that the shared
 * renderer paints. AUTO is a placement action only: never touch PCM cables,
 * PTT privileges, engine settings or modem routing. */
static void server_show_implicit_changed(GtkToggleButton *button, gpointer unused) {
   (void)unused;
   server_show_implicit_processing = gtk_toggle_button_get_active(button);
   rrclient_database_setting_set(SERVER_SHOW_IMPLICIT_KEY, server_show_implicit_processing ? "true" : "false");
   if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
}
static void server_show_inactive_changed(GtkCheckMenuItem *button,gpointer unused) {
   (void)unused;
   server_show_inactive_blocks=gtk_check_menu_item_get_active(button);
   rrclient_database_setting_set(SERVER_SHOW_INACTIVE_KEY,
      server_show_inactive_blocks?"true":"false");
   if (audio_canvas) {
      gtk_widget_queue_draw(audio_canvas);
   }
   server_schematic_refresh_schedule();
}
static void server_show_menu(GtkWidget *menu,gpointer unused) {
   (void)unused;
   GtkWidget *show=gtk_menu_item_new_with_label("Show");
   GtkWidget *submenu=gtk_menu_new();
   GtkWidget *inactive=gtk_check_menu_item_new_with_label("Inactive Blocks/Wires");
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(inactive),server_show_inactive_blocks);
   gtk_widget_set_tooltip_text(inactive,RRUI_PATCH_SHOW_INACTIVE_HELP);
   g_signal_connect(inactive,"toggled",G_CALLBACK(server_show_inactive_changed),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(submenu),inactive);
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(show),submenu);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),show);
}
static void audio_auto_layout(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_loaded || !audio_document || !audio_lock_request_for_edit()) {
      return;
   }
   GtkWidget *confirm = gtk_message_dialog_new(NULL, GTK_DIALOG_MODAL,
       GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
       "Rearrange all blocks on this page?");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
       "AUTO changes the current layout. The existing positions will be saved in Undo history before arranging.");
   gtk_dialog_add_buttons(GTK_DIALOG(confirm), "_Cancel", GTK_RESPONSE_CANCEL,
                          "_Rearrange", GTK_RESPONSE_ACCEPT, NULL);
   const gint answer = rr_gtk_mdi_dialog_run(GTK_DIALOG(confirm), audio_canvas);
   gtk_widget_destroy(confirm);
   if (answer != GTK_RESPONSE_ACCEPT) return;
   /* Capture the exact staged layout before AUTO mutates any positions. */
   audio_history_capture();
   server_audio_view_t view;
   server_audio_view_build(&view);
   rr_gtk_graph_auto_layout(view.nodes, view.count, view.edges, view.edge_count, 125., 96.);
   const guint rigs = audio_rigs ? audio_rigs->len : 0;
   const guint modems = audio_modems ? audio_modems->len : 0;
   const guint card_base = audio_capture_base();
   for (guint i = 0; i < view.count; i++) {
      if (view.nodes[i].hidden) {
         continue;
      }
      const double x = view.nodes[i].x, y = view.nodes[i].y;
      if (i < rigs * SB_COUNT) {
         const guint rig_index = i / SB_COUNT, slot = i % SB_COUNT;
         const rr_server_audio_rig_view_t *item = g_ptr_array_index(audio_rigs, rig_index);
         rr_audio_route_rig_t *rig = audio_edit_override(item->id);
         if (!rig) {
            continue;
         }
         rig->placed[slot] = true;
         rig->x[slot] = x;
         rig->y[slot] = y;
      } else if (i < rigs * SB_COUNT + modems) {
         const rr_server_audio_modem_view_t *item = g_ptr_array_index(audio_modems, i - rigs * SB_COUNT);
         if (item->is_sdr) {
            rr_audio_route_sdr_t *sdr = rr_audio_route_document_sdr(audio_document, item->name, true);
            if (sdr) {
               sdr->placed[0] = true;
               sdr->x[0] = x;
               sdr->y[0] = y;
            }
         } else {
            rr_audio_route_modem_t *modem = rr_audio_route_document_modem(audio_document, item->rig_uuid, item->name, true);
            if (modem) {
               modem->placed = true;
               modem->x = x;
               modem->y = y;
            }
         }
      } else if (i < card_base) {
         guint modem_index = 0, part = 0;
         if (audio_sdr_node(i, &modem_index, &part)) {
            const rr_server_audio_modem_view_t *item = g_ptr_array_index(audio_modems, modem_index);
            rr_audio_route_sdr_t *sdr = rr_audio_route_document_sdr(audio_document, item->name, true);
            if (sdr && part < RR_AUDIO_ROUTE_SDR_BLOCKS) {
               sdr->placed[part] = true;
               sdr->x[part] = x;
               sdr->y[part] = y;
            }
         }
      } else if (audio_tone_index(i, NULL)) {
         audio_document->tones[i - audio_tone_base()].x = x;
         audio_document->tones[i - audio_tone_base()].y = y;
      } else if (i - card_base < audio_document->capture_count) {
         rr_audio_route_capture_node_t *card = &audio_document->captures[i - card_base];
         card->x = x;
         card->y = y;
         if (card->sink_ref && card->sink_ref <= audio_document->sink_count) {
            rr_audio_route_sink_node_t *sink = &audio_document->sinks[card->sink_ref - 1];
            sink->x = x;
            sink->y = y;
         }
      }
   }
   server_audio_view_clear(&view);
   audio_dirty = TRUE;
   audio_history_capture();
   audio_size_canvas();
   if (audio_status) {
      audio_status_set( "Connected blocks arranged left-to-right with wire clearance. "
                                                  "Positions are applied automatically.");
   }
}
/* The remote graph is owned by rrserver, but its device invalidations
 * must not be pushed when the SrvRouting page is not visible. */
static char audio_subscribed_profile[128];
static char audio_subscribed_owner[37];
/* Unsubscribe from the ORIGINAL owner, even if the dropdown has already
 * switched to another node on the same transport profile. */
static gboolean audio_subscription_command(const char *profile, const char *owner,
                                           const char *command, const char *rate) {
   dict *fields = dict_new();
   if (!fields) {
      return FALSE;
   }
   if (owner && *owner) {
      dict_add(fields, "mesh.owner", owner);
   }
   gboolean sent = gtk_admin_command_event(NULL, profile, command,
                                           rate ? rate : "", NULL, fields);
   dict_free(fields);
   return sent;
}
static void audio_status_rate_timer_cancel(void) {
   if (audio_status_rate_timer) {
      g_source_remove(audio_status_rate_timer);
      audio_status_rate_timer = 0;
   }
}
static void audio_view_subscription(const char *profile) {
   const char *owner = profile && *profile ? routing_mesh_owner() : "";
   if (!g_strcmp0(profile, audio_subscribed_profile) &&
       !g_strcmp0(owner, audio_subscribed_owner)) {
      return;
   }
   audio_status_rate_timer_cancel();
   if (*audio_subscribed_profile) {
      (void)audio_subscription_command(audio_subscribed_profile,
             audio_subscribed_owner, "audio-routing-unsubscribe", "");
   }
   audio_subscribed_profile[0] = audio_subscribed_owner[0] = 0;
   audio_tone_status_clear();
   audio_pcm_clear();
   audio_remote_trunk_status_clear();
   if (profile && *profile) {
      char rate[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_dtostr(rate, sizeof(rate), audio_status_hz);
      if (audio_subscription_command(profile, owner, "audio-routing-subscribe", rate)) {
         g_strlcpy(audio_subscribed_profile, profile, sizeof(audio_subscribed_profile));
         g_strlcpy(audio_subscribed_owner, owner, sizeof(audio_subscribed_owner));
      }
   }
}
static gboolean audio_status_rate_send(gpointer user) {
   (void)user;
   audio_status_rate_timer = 0;
   if (!*audio_subscribed_profile || !audio_canvas || !gtk_widget_get_mapped(audio_canvas) ||
       g_strcmp0(selected(), audio_subscribed_profile) ||
       g_strcmp0(routing_mesh_owner(), audio_subscribed_owner)) {
      return G_SOURCE_REMOVE;
   }
   char rate[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(rate, sizeof(rate), audio_status_hz);
   (void)audio_subscription_command(audio_subscribed_profile, audio_subscribed_owner,
                                     "audio-routing-subscribe", rate);
   return G_SOURCE_REMOVE;
}
static void audio_status_rate_changed(GtkRange *range, gpointer user) {
   (void)user;
   audio_status_hz = CLAMP(gtk_range_get_value(range), .1, 5.);
   char rate[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(rate, sizeof(rate), audio_status_hz);
   rrclient_database_setting_set(SERVER_STATUS_HZ_KEY, rate);
   if (GTK_IS_LABEL(audio_status_rate_note)) {
      char label[96];
      g_snprintf(label, sizeof(label), "Live status: %.1f Hz (%.1f s), only while tab is open",
                 audio_status_hz, 1. / audio_status_hz);
      gtk_label_set_text(GTK_LABEL(audio_status_rate_note), label);
   }
   /* Don't send a subscribe command for every mouse-motion event. Only
    * one compact rate change after the slider settles, and never hidden. */
   audio_status_rate_timer_cancel();
   if (*audio_subscribed_profile)
      audio_status_rate_timer = g_timeout_add(300, audio_status_rate_send, NULL);
}
static gboolean audio_status_runtime_result(const char *action, dict *row, const char *profile) {
   /* A state-only push may precede SrvRouting's revisioned snapshot or rig
    * catalog. Keep it for that rig and merge it at inventory arrival rather
    * than dropping the first Connected notification forever. */
   if (row && !g_strcmp0(action, "status-rig") &&
       *audio_subscribed_profile && !g_strcmp0(profile, audio_subscribed_profile) &&
       !g_strcmp0(profile, audio_profile) && !g_strcmp0(selected(), audio_profile)) {
      const char *id = dict_get(row, "id", "");
      const char *rx = dict_get(row, "capture_runtime", "");
      const char *tx = dict_get(row, "playback_runtime", "");
      const char *cat = dict_get(row, "backend_connection", "");
      if (*id && strlen(id) < 64 &&
          (!strcmp(rx, "ready") || !strcmp(rx, "opening") ||
           !strcmp(rx, "failed") || !strcmp(rx, "unwired")) &&
          (!strcmp(tx, "ready") || !strcmp(tx, "opening") ||
           !strcmp(tx, "failed") || !strcmp(tx, "unwired")) &&
          (!strcmp(cat, "connected") || !strcmp(cat, "connecting") ||
           !strcmp(cat, "reconnecting") || !strcmp(cat, "disconnected") ||
           !strcmp(cat, "tx-inhibited")))
         audio_live_rig_state_observe(id, rx, tx, cat);
   }
   if (!row || !audio_rigs || !audio_canvas || !gtk_widget_get_mapped(audio_canvas) ||
       !audio_loaded || !*audio_subscribed_profile ||
       g_strcmp0(profile, audio_subscribed_profile) ||
       g_strcmp0(profile, audio_profile) || g_strcmp0(selected(), audio_profile))
      return TRUE;
   if (!g_strcmp0(action, "status-media")) {
      const char *rpc_stats=dict_get(row,"rpc_stats_v1",NULL);
      if(rpc_stats && audio_rpc_stats_observe(rpc_stats) && audio_canvas)
         gtk_widget_queue_draw(audio_canvas);
      const char *trunks=dict_get(row,"trunk_status",NULL);
      if(trunks && audio_remote_trunk_status_observe(trunks) && audio_canvas)
         gtk_widget_queue_draw(audio_canvas);
      /* One bounded status batch per visible-tab refresh. The server sends
       * stable rig UUIDs, so no site alias or media-slot guess is involved. */
      const char *frames = dict_get(row, "frames", "");
      if (strlen(frames) > RR_AUDIO_ROUTE_MAX_RIGS * 100u) return TRUE;
      gchar **entries = g_strsplit(frames, ";", -1);
      const char *extended = dict_get(row, "pcm_stats_v2", NULL);
      gboolean changed = audio_pcm_observe(extended ? extended : dict_get(row, "pcm_frames", ""));
      unsigned count = 0;
      for (guint i = 0; entries[i] && *entries[i] &&
                         count++ < RR_AUDIO_ROUTE_MAX_RIGS; i++) {
         char *eq = strchr(entries[i], '=');
         if (!eq || eq == entries[i] || eq - entries[i] >= 64) continue;
         char *comma = strchr(eq + 1, ',');
         if (!comma) continue;
         *eq++ = 0;
         *comma++ = 0;
         char *rx_end = NULL, *tx_end = NULL;
         guint64 rx = g_ascii_strtoull(eq, &rx_end, 10);
         guint64 tx = g_ascii_strtoull(comma, &tx_end, 10);
         if (rx_end == eq || *rx_end || tx_end == comma || *tx_end) continue;
         for (guint n = 0; n < audio_rigs->len; n++) {
            rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, n);
            if (strcmp(rig->id, entries[i])) continue;
            if (!rig->network_frames_valid || rig->network_rx_deliveries != rx ||
                rig->network_tx_received != tx) {
               rig->network_frames_valid = TRUE;
               rig->network_rx_deliveries = rx;
               rig->network_tx_received = tx;
               changed = TRUE;
            }
            break;
         }
      }
      g_strfreev(entries);
      /* Independent SDR slices are matched by their registered transport
       * names, not by rig UUIDs or arbitrary graph indices. */
      const char *sdr_frames = dict_get(row, "sdr_frames", "");
      if (strlen(sdr_frames) <= 8192 && audio_modems) {
         gchar **slices = g_strsplit(sdr_frames, ";", -1);
         guint count_sdr = 0;
         for (guint i = 0; slices[i] && *slices[i] && count_sdr++ < 64; i++) {
            char *eq = strchr(slices[i], '=');
            if (!eq || eq == slices[i] || eq - slices[i] >= 96) continue;
            *eq++ = 0;
            char *end = NULL;
            guint64 frames = g_ascii_strtoull(eq, &end, 10);
            if (end == eq || *end) continue;
            for (guint j = 0; j < audio_modems->len; j++) {
               rr_server_audio_modem_view_t *receiver = g_ptr_array_index(audio_modems, j);
               if (!receiver->is_sdr || strcmp(receiver->name, slices[i])) continue;
               if (!receiver->network_frames_valid || receiver->network_rx_deliveries != frames) {
                  receiver->network_frames_valid = TRUE;
                  receiver->network_rx_deliveries = frames;
                  changed = TRUE;
               }
               break;
            }
         }
         g_strfreev(slices);
      }
      if (changed) gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   if (!g_strcmp0(action, "status-tone")) {
      const char *signals = dict_get(row, "signals", "");
      if (strlen(signals) > RR_AUDIO_ROUTE_MAX_TONES * 68u) {
         return TRUE;
      }
      GHashTable *next = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      gchar **entries = g_strsplit(signals, ";", -1);
      gboolean ok = TRUE;
      for (unsigned i = 0; entries[i] && *entries[i]; i++) {
         char *eq = strchr(entries[i], '=');
         if (!eq || eq == entries[i] || eq - entries[i] >= 64 ||
             !eq[1] || eq[2] || !strchr("01?", eq[1]) || i >= RR_AUDIO_ROUTE_MAX_TONES) {
            ok = FALSE;
            break;
         }
         *eq = 0;
         g_hash_table_insert(next, g_strdup(entries[i]), GUINT_TO_POINTER(eq[1] == '1' ? 2 : eq[1] == '0' ? 1 : 0));
      }
      g_strfreev(entries);
      if (!ok) {
         g_hash_table_unref(next);
         return TRUE;
      }
      audio_tone_status_clear();
      g_clear_pointer(&audio_tone_status, g_hash_table_unref);
      audio_tone_status = next;
      audio_tone_status_us = g_get_monotonic_time();
      audio_tone_status_expiry = g_timeout_add((guint)MAX(3500., 3500. / audio_status_hz),
         audio_tone_status_expire, NULL);
      gtk_widget_queue_draw(audio_canvas);
      return TRUE;
   }
   const char *id = dict_get(row, "id", "");
   const char *rx = dict_get(row, "capture_runtime", "");
   const char *tx = dict_get(row, "playback_runtime", "");
   const char *cat = dict_get(row, "backend_connection", "connecting");
   if (strcmp(cat, "connected") && strcmp(cat, "connecting") &&
       strcmp(cat, "reconnecting") && strcmp(cat, "disconnected") &&
       strcmp(cat, "tx-inhibited")) return TRUE;
   if (g_strcmp0(action, "status-rig") || !*id || strlen(id) >= 64 ||
       (strcmp(rx, "ready") && strcmp(rx, "opening") && strcmp(rx, "failed") && strcmp(rx, "unwired")) ||
       (strcmp(tx, "ready") && strcmp(tx, "opening") && strcmp(tx, "failed") && strcmp(tx, "unwired")))
      return TRUE;
   for (guint i = 0; i < audio_rigs->len; i++) {
      rr_server_audio_rig_view_t *rig = g_ptr_array_index(audio_rigs, i);
      if (strcmp(rig->id, id)) continue;
      if (strcmp(rig->capture_runtime, rx) || strcmp(rig->playback_runtime, tx) ||
          strcmp(rig->backend_connection, cat)) {
         Log(LOG_INFO, "gtk.server-routing",
             "SrvRouting [%s] rig %s live state changed: capture=%s playback=%s CAT=%s",
             audio_profile, rig->alias, rx, tx, cat);
         g_strlcpy(rig->capture_runtime, rx, sizeof(rig->capture_runtime));
         g_strlcpy(rig->playback_runtime, tx, sizeof(rig->playback_runtime));
         g_strlcpy(rig->backend_connection, cat, sizeof(rig->backend_connection));
         gtk_widget_queue_draw(audio_canvas);
      }
      break;
   }
   return TRUE;
}
static void audio_fetch(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   audio_fetch_stop();
   ++audio_fetch_serial;
   audio_pending_stop(NULL);
   /* Explicit refresh/server switching supersedes any pending automatic
    * SDR inventory-only refresh; never misapply its stale draft flag. */
   audio_sdr_refresh_preserve_draft = FALSE;
   const char *profile = selected();
   if (!*profile) {
      return;
   }
   if (audio_canvas && gtk_widget_get_mapped(audio_canvas))
      audio_view_subscription(profile);
   if (audio_dirty && audio_loaded && !g_strcmp0(profile, audio_profile)) {
      rrui_confirm_spec_t prompt = {.title = "Discard staged server routing?",
                                    .summary = "Refreshing reloads the live server graph and discards unapplied changes.",
                                    .impact = "Unsaved block positions and cable changes will be lost.",
                                    .target = audio_profile,
                                    .required_role = "owner or superadmin",
                                    .confirmation = "DISCARD",
                                    .severity = RRUI_CONFIRM_PRIVILEGED};
      if (!rr_gtk_confirm_operation(NULL, &prompt)) {
         return;
      }
   }
   if (server_marks && *audio_profile) {
      server_marks_save();
   }
   /* Retain the selected page on a refresh of the SAME server owner.
    * A switch to another direct or relayed owner always starts at Page 1. */
   const gboolean same_graph_owner = !g_strcmp0(audio_profile,profile) &&
      !g_strcmp0(audio_owner,routing_mesh_owner());
   const unsigned wanted_page = same_graph_owner ? audio_active_page : 1;
   g_strlcpy(audio_profile, profile, sizeof(audio_profile));
   g_strlcpy(audio_owner, routing_mesh_owner(), sizeof(audio_owner));
   if (!same_graph_owner) audio_active_page = 1;
   server_marks_reload();
   audio_loaded = FALSE;
   audio_editable = FALSE;
   audio_add_controls_update();
   audio_revision = 0;
   audio_dirty = FALSE;
   audio_drag_node = audio_drag_source = audio_drag_target = -1;
   audio_panning = FALSE;
   g_clear_pointer(&audio_document, g_free);
   if (GTK_IS_COMBO_BOX_TEXT(audio_pages_combo)) {
      audio_page_refilling = TRUE;
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(audio_pages_combo));
      gtk_widget_set_sensitive(audio_pages_combo,FALSE);
      audio_page_refilling = FALSE;
   }
   audio_active_page = wanted_page;
   g_clear_pointer(&audio_applied_devices, g_free);
   audio_live_rig_states_clear();
   audio_rigs_clear();
   audio_devices_clear();
   audio_devices_pending = FALSE;
   audio_devices_refresh_after_pending = FALSE;
   gtk_widget_set_sensitive(audio_save_button, FALSE);
   srvgpio_refresh();
   /* The graph is always readable. Request a lease only after the
    * authoritative reply confirms that this account may write. */
   Log(LOG_DEBUG, "gtk.srvrouting", "Requesting PCM graph: transport=%s owner=%s",
       profile, *audio_owner ? audio_owner : "(direct)");
   if (routing_admin_command_event(audio_status, profile, "audio-routing-get", "", NULL, NULL)) {
      g_strlcpy(audio_fetch_profile, audio_profile, sizeof(audio_fetch_profile));
      g_strlcpy(audio_fetch_owner, audio_owner, sizeof(audio_fetch_owner));
      graph_editor_active->fetch_status=audio_status;
      audio_fetch_timer = g_timeout_add_seconds(15, audio_fetch_timed_out,
                                                 graph_editor_active);
      audio_status_set("Loading live server PCM graph…");
   } else {
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      audio_status_set("Could not queue the PCM graph request. Click Refresh to retry.");
      audio_profile[0] = 0;
   }
}

/* SDR configuration is asynchronous. Refresh on the server's confirmed
 * saved/removed event, not on the optimistic dialog submit. */
static void audio_sdr_refresh_graph(void) {
   if (!audio_loaded || !*audio_profile || g_strcmp0(selected(), audio_profile)) {
      return;
   }
   if (!audio_dirty) {
      audio_fetch(NULL, NULL);
      return;
   }
   /* Do not discard unsaved graph edits just because a receiver was added.
    * Fetch the authoritative device/worker inventory while preserving the
    * draft graph. The ordinary APPLY button remains responsible
    * for saving that draft with its original revision. */
   audio_sdr_refresh_preserve_draft = TRUE;
   audio_modems_clear();
   if (!routing_admin_command_event(audio_status, audio_profile, "audio-routing-get", "", NULL, NULL)) {
      audio_sdr_refresh_preserve_draft = FALSE;
      audio_status_set( "SDR saved, but the graph inventory could not be refreshed.");
   }
}

/* File export/import uses the existing text graph document formats.
 * No script evaluation, payload encoding, or legacy wrapper handling. */
gboolean rr_gtk_patchbay_file_dialog(gboolean save, const char *kind, gchar **contents) {
   if (!contents) {
      return FALSE;
   }
   GtkWidget *dialog =
      gtk_file_chooser_dialog_new(save ? "Export patchbay" : "Import patchbay", NULL, save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
                                  "_Cancel", GTK_RESPONSE_CANCEL, save ? "_Export" : "_Import", GTK_RESPONSE_ACCEPT, NULL);
   /* Keep the shared client/server chooser compact on large desktops. */
   gtk_window_set_default_size(GTK_WINDOW(dialog), 720, 480);
   gboolean layout = !strcmp(kind, "client-audio-layout");
   const char *suffix = layout ? "rrs" : "rrgraph";
   if (save) {
      gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
      gchar *filename = g_strdup_printf("%s.%s", kind, suffix);
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), filename);
      g_free(filename);
   }
   GtkFileFilter *filter = gtk_file_filter_new();
   gtk_file_filter_set_name(filter, layout ? "Patchbay layout (*.rrs)" : "RustyRig graph document (*.rrgraph)");
   gtk_file_filter_add_pattern(filter, layout ? "*.rrs" : "*.rrgraph");
   gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
   gboolean ok = FALSE;
   if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
      gchar *filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
      if (filename) {
         if (save) {
            ok = *contents && g_file_set_contents(filename, *contents, -1, NULL);
         } else {
            gsize length = 0;
            gchar *source = NULL;
            if (g_file_get_contents(filename, &source, &length, NULL) && length <= 262144) {
               *contents = source;
               source = NULL;
               ok = TRUE;
            }
            g_free(source);
         }
      }
      g_free(filename);
   }
   gtk_widget_destroy(dialog);
   return ok;
}
/* A read-only graph export with an editable text scratchpad.
 * Copying splices never mutates the server document or live executor. */
static void audio_splices_clicked(GtkButton *button, gpointer unused) {
   (void)unused;
   if (!audio_loaded || !audio_document) return;
   server_audio_view_t view;
   server_audio_view_build(&view);
   GString *out = g_string_new("# Blocks\n");
   for (guint i = 0; i < view.count; ++i) {
      if (!view.ids[i] || !*view.ids[i]) continue;
      const char *kind = "graph.block";
      if (audio_rigs && i < audio_rigs->len * SB_COUNT) {
         switch (i % SB_COUNT) {
            case SB_RX_SRC: case SB_TX_SRC: kind = "resampler"; break;
            case SB_RX_16: case SB_TX_16: case SB_RX_HQ: case SB_TX_HQ:
            case SB_GAIN_CODEC: case SB_GAIN_SERIAL: kind = "mixer"; break;
            case SB_RIG: kind = "rig.backend"; break;
            default: kind = "graph.block"; break;
         }
      }
      g_string_append_printf(out, "block %s type=%s\n", view.ids[i], kind);
   }
   g_string_append(out, "\n# Connections\n");
   for (guint i = 0; i < view.edge_count; ++i) {
      const rr_gtk_graph_edge_t *e = &view.edges[i];
      if (e->from >= view.count || e->to >= view.count ||
          !view.ids[e->from] || !view.ids[e->to]) continue;
      g_string_append_printf(out, "wire audio %s/output > %s/input\n",
                             view.ids[e->from], view.ids[e->to]);
   }
   server_audio_view_clear(&view);
   GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(button));
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Splices",
      GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Close", GTK_RESPONSE_CLOSE, "_Copy", GTK_RESPONSE_ACCEPT, NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog), 760, 520);
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *hint = gtk_label_new("Edit before copying. This text does not modify the server graph.");
   gtk_widget_set_halign(hint, GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(area), hint, FALSE, FALSE, 6);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_widget_set_hexpand(scroll, TRUE);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 0);
   GtkWidget *edit = gtk_text_view_new();
   gtk_text_view_set_monospace(GTK_TEXT_VIEW(edit), TRUE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(edit), GTK_WRAP_NONE);
   gtk_container_add(GTK_CONTAINER(scroll), edit);
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(edit));
   gtk_text_buffer_set_text(buffer, out->str, -1);
   g_string_free(out, TRUE);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   while (rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas) == GTK_RESPONSE_ACCEPT) {
      GtkTextIter a, b;
      gtk_text_buffer_get_bounds(buffer, &a, &b);
      gchar *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
      GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
      if (clipboard) gtk_clipboard_set_text(clipboard, text, -1);
      g_free(text);
   }
   gtk_widget_destroy(dialog);
}
static void audio_export_graph(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_loaded || !audio_document) {
      return;
   }
   gchar *source = rr_audio_route_document_format(audio_document);
   if (source && rr_gtk_patchbay_file_dialog(TRUE, "server-audio", &source)) {
      audio_status_set( "Server PCM graph exported with block positions.");
   } else if (!source) {
      audio_status_set( "Cannot serialize server PCM graph.");
   }
   g_free(source);
}
static void audio_import_graph(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_loaded || !audio_document || g_strcmp0(audio_profile, selected()) ||
       !audio_lock_request_for_edit()) {
      return;
   }
   gchar *source = NULL;
   if (!rr_gtk_patchbay_file_dialog(FALSE, "server-audio", &source)) {
      return;
   }
   /* Parse the raw document; no executable script or encoded wrapper. */
   rr_audio_route_document_t *staged = g_new0(rr_audio_route_document_t, 1);
   char error[256] = {0};
   gboolean valid = rr_audio_route_document_parse(source, staged, error, sizeof(error));
   g_free(source);
   if (!valid) {
      audio_status_set( error[0] ? error : "Invalid imported PCM graph. Previous graph retained.");
      g_free(staged);
      return;
   }
   g_clear_pointer(&audio_document, g_free);
   audio_document = staged;
   audio_dirty = TRUE;
   audio_size_canvas();
   gtk_widget_queue_draw(audio_canvas);
   audio_status_set( "PCM graph imported. Review wiring; automatic Apply pending unless sound-device configuration changed.");
}
static void local_export_graph(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   gchar *source = rr_logic_canvas_export();
   if (source && rr_gtk_patchbay_file_dialog(TRUE, "client-control", &source)) {
      set_status("Local control graph exported.");
   }
   g_free(source);
}
static void local_import_graph(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   gchar *source = NULL;
   if (!rr_gtk_patchbay_file_dialog(FALSE, "client-control", &source)) {
      return;
   }
   if (!source || !rr_control_graph_text_validate(source, NULL)) {
      set_status("Invalid local control graph; existing graph retained.");
   } else if (rr_logic_canvas_import(source)) {
      set_status("Local control graph imported.");
   } else {
      set_status("Local control graph import failed; existing graph retained.");
   }
   g_free(source);
}

static void audio_save(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (!audio_loaded || !audio_editable || !audio_document || !*audio_profile || g_strcmp0(selected(), audio_profile)) {
      return;
   }
   if (*audio_pending_kind) return;
   if (audio_live_apply_dispatch && audio_devices_changed()) {
      audio_status_set("Automatic Apply blocked: sound-device changes require "
                       "explicit APPLY of the complete staged graph.");
      return;
   }
   if (!audio_dirty) {
      if (!audio_live_apply_dispatch)
         audio_status_set("No pending graph changes; ordinary edits apply automatically.");
      return;
   }
   /* An automatic submission uses the last confirmed sound-device
    * configuration. The entire draft (including pending device edits)
    * stays in the editor and is only sent by the explicit APPLY action. */
   rr_audio_route_document_t *automatic =
      audio_live_apply_dispatch ? audio_automatic_document() : NULL;
   if (audio_live_apply_dispatch && !automatic) {
      audio_status_set("Device inventory not yet confirmed; automatic routing edit held.");
      return;
   }
   char *graph = rr_audio_route_document_format(automatic ? automatic : audio_document);
   g_free(automatic);
   if (!graph) {
      audio_status_set("Invalid staged PCM graph");
      audio_history_warn_current(
         "Staged graph could not be serialized; this diagnostic applies to the draft, not necessarily the last recorded edit.");
      return;
   }
   char parse_error[256] = "";
   rr_audio_route_document_t *preflight = g_new0(rr_audio_route_document_t, 1);
   const gboolean valid = rr_audio_route_document_parse(graph, preflight, parse_error, sizeof(parse_error));
   g_free(preflight);
   if (!valid) {
      if (audio_live_apply_dispatch) audio_auto_paused_for_rejection = TRUE;
      gchar *message = g_strdup_printf("Invalid staged PCM graph: %s",
                                        parse_error[0] ? parse_error : "document validation failed");
      audio_status_set(message);
      audio_history_capture();
      if (audio_history_ready && audio_history.states->len) {
         rrui_patch_history_set_rejection(&audio_history, audio_history.current,
                                           parse_error[0] ? parse_error : "Local graph preflight rejected");
         char *snapshot = rr_audio_route_document_format(audio_document);
         audio_apply_alert_rejected(snapshot, message, TRUE);
         g_free(snapshot);
      }
      audio_history_refresh();
      g_free(message);
      g_free(graph);
      return;
   }
   rrui_confirm_spec_t prompt = {.title = "Apply live server routing",
                                 .summary = audio_persistent ? "Apply and persist this server's active PCM patchbay connections"
                                                             : "Apply temporary PCM changes (not saved; reset at restart)",
                                 .impact = "Capture, remote listeners, serial decoders and authorized "
                                           "talkback playback may be connected or disconnected. "
                                           "This does not authorize PTT or transmit.",
                                 .target = audio_profile,
                                 .required_role = "owner or superadmin",
                                 .confirmation = "APPLY",
                                 .severity = RRUI_CONFIRM_PRIVILEGED};
   const gboolean device_change = audio_devices_changed();
   if (audio_live_apply_dispatch && audio_applied_devices) {
      char *applied_graph = rr_audio_route_document_format(audio_applied_devices);
      gboolean unchanged = applied_graph && !strcmp(graph, applied_graph);
      g_free(applied_graph);
      if (unchanged) {
         if (device_change)
            audio_status_set("Audio device configuration staged; explicit APPLY required. Other graph edits remain live.");
         g_free(graph);
         return;
      }
   }
   if (audio_live_apply_dispatch || !device_change || rr_gtk_confirm_operation(NULL, &prompt)) {
      char revision[32];
      g_snprintf(revision, sizeof(revision), "%" G_GINT64_FORMAT, audio_revision);
      gchar *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, graph, -1);
      GKeyFile *header = g_key_file_new();
      gint schema = -1;
      if (g_key_file_load_from_data(header, graph, -1, G_KEY_FILE_NONE, NULL))
         schema = g_key_file_get_integer(header, "audio-routing", "version", NULL);
      Log(LOG_INFO, "gtk.srvrouting",
          "SrvRouting PUT payload: target=%s expected-revision=%s schema=%d bytes=%zu sha256=%s auto=%d staged-devices=%d",
          audio_profile, revision, schema, strlen(graph), digest ? digest : "(unavailable)",
          audio_live_apply_dispatch, device_change);
      g_key_file_unref(header);
      g_free(digest);
      if (routing_admin_command_event(audio_status, audio_profile, "audio-routing-put", graph, revision, NULL)) {
         audio_history_capture();
         audio_pending_start("routing");
         audio_pending_snapshot = g_strdup(graph);
         audio_pending_draft_snapshot = rr_audio_route_document_format(audio_document);
         audio_history_mark(audio_pending_draft_snapshot ?
            audio_pending_draft_snapshot : audio_pending_snapshot,
            RRUI_HISTORY_DELIVERY_SENDING);
         audio_status_set(audio_live_apply_dispatch ?
            (device_change ? "Applying graph edits; unconfirmed sound-device changes remain staged…" :
                             "Applying graph edits automatically…") :
            "Applying versioned PCM connections to the live server…");
      }
   }
   g_free(graph);
}
/* An inactive host's acknowledged PUT is never allowed to mutate the
 * selected editor's document, revision, or history. The incoming revision
 * must advance the exact transport + signed-owner transaction that sent it.
 * The full graph/lease reconciliation is done on that host's next GET. */
static gboolean remote_host_background_put_ack(remote_host_tab_t *host,
                                                dict *row,const char *profile) {
   graph_editor_state_t *state=host->editor_state;
   if (!state || strcmp(state->pending_kind,"routing") ||
       g_strcmp0(state->pending_profile,profile) ||
       g_strcmp0(state->pending_owner,host->owner)) return FALSE;
   const char *revision=dict_get(row,"revision","");
   char *end=NULL;
   gint64 number=g_ascii_strtoll(revision,&end,10);
   if (!*revision || !end || *end || number<=state->pending_base_revision)
      return TRUE; /* Not a confirmed revision of this transaction. */
   if (state->pending_timer) {
      g_source_remove(state->pending_timer);
      state->pending_timer=0;
   }
   /* A successful PUT may have left newer local edits pending. Never drop
    * the inactive editor's model or dirty flag just to accept a revision. */
   state->server_revision=number;
   /* An accepted PUT can still be older than edits in this tab. Never
    * mark the draft clean or make this tab writable on an offline ACK. */
   if (state->pending_snapshot && state->document) {
      char *current=rr_audio_route_document_format(state->document);
      if (current) {
         state->dirty=strcmp(current,state->pending_snapshot)!=0;
         g_free(current);
      }
   }
   state->editable=FALSE; /* Lease and device inventory require active GET. */
   state->loaded=FALSE;
   if (state->ready && state->pending_draft_snapshot && state->history.states) {
      for (guint j=0;j<state->history.states->len;j++) {
         const char *snapshot=rrui_patch_history_at(&state->history,j);
         if (snapshot && !strcmp(snapshot,state->pending_draft_snapshot)) {
            rrui_patch_history_set_delivery(&state->history,j,
                                              RRUI_HISTORY_DELIVERY_APPLIED);
            if (!dict_get_bool(row,"applied",TRUE))
               rrui_patch_history_set_warning(&state->history,j,
                  "Server saved the revision but live activation failed.");
            break;
         }
      }
   }
   state->pending_kind[0]=0;
   g_clear_pointer(&state->pending_snapshot,g_free);
   g_clear_pointer(&state->pending_draft_snapshot,g_free);
   if (GTK_IS_LABEL(host->revision_label)) {
      char *label=g_strdup_printf("Revision: 0x%llx", (unsigned long long)number);
      gtk_label_set_text(GTK_LABEL(host->revision_label),label);
      g_free(label);
   }
   if (GTK_IS_LABEL(host->status_label))
      gtk_label_set_text(GTK_LABEL(host->status_label),
         "Graph PUT acknowledged; select this host to refresh lease and graph.");
   return TRUE;
}

/* Route a rejected graph PUT to the originating tab without borrowing the
 * selected editor's history, alert widgets or draft. Rejection events have
 * no request UUID yet, so only the exact outstanding owner/transport PUT is
 * eligible; do not treat unrelated backend failures as graph rejections. */
static gboolean remote_host_background_put_rejected(dict *row,const char *profile) {
   if (!row || !profile || !remote_host_tabs) return FALSE;
   const char *owner=dict_get(row,"mesh.reply.owner","");
   const char *reason=dict_get(row,"message","Server rejected graph APPLY");
   for (guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
      graph_editor_state_t *state=host->editor_state;
      if (!state || state==graph_editor_active ||
          g_strcmp0(host->profile,profile) ||
          g_strcmp0(host->owner,owner) ||
          strcmp(state->pending_kind,"routing") ||
          g_strcmp0(state->pending_profile,profile) ||
          g_strcmp0(state->pending_owner,owner)) continue;
      state->auto_paused_for_rejection=TRUE;
      if (state->ready && state->history.states) {
         const char *submitted=state->pending_draft_snapshot ?
               state->pending_draft_snapshot : state->pending_snapshot;
         if (submitted)
            for (guint j=0;j<state->history.states->len;j++) {
               const char *snapshot=rrui_patch_history_at(&state->history,j);
               if (snapshot && !strcmp(snapshot,submitted)) {
                  rrui_patch_history_set_rejection(&state->history,j,reason);
                  rrui_patch_history_set_delivery(&state->history,j,
                                                    RRUI_HISTORY_DELIVERY_PENDING);
                  break;
               }
            }
      }
      if (state->pending_timer) {
         g_source_remove(state->pending_timer);
         state->pending_timer=0;
      }
      state->pending_kind[0]=0;
      g_clear_pointer(&state->pending_snapshot,g_free);
      g_clear_pointer(&state->pending_draft_snapshot,g_free);
      if (GTK_IS_LABEL(host->status_label)) {
         char *message=g_strdup_printf("Graph APPLY rejected: %s",reason);
         gtk_label_set_text(GTK_LABEL(host->status_label),message);
         g_free(message);
      }
      return TRUE;
   }
   return FALSE;
}

/* A background Remote GET must never be handed to the visible editor.
 * Keep the verified graph in its originating host's model, leaving its GTK
 * viewport and any unsaved draft untouched. The next activation still
 * refreshes device inventories and lease permissions through normal GET. */
static gboolean remote_host_background_snapshot(dict *row,const char *profile) {
   if (!row || !profile || !remote_host_tabs) return FALSE;
   const char *owner=dict_get(row,"mesh.reply.owner","");
   const gboolean relayed=dict_get_bool(row,"mesh.reply.relayed",FALSE);
   for (guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
      graph_editor_state_t *state=host->editor_state;
      const gboolean saved=dict_get_bool(row,"saved",FALSE);
      if (!state || g_strcmp0(host->profile,profile) ||
          g_strcmp0(host->owner,owner) || (!*owner && relayed)) continue;
      if (saved) {
         /* A PUT is correlated by its own pending owner/transport; it does
          * not need a GET timer to remain alive after a tab switch. */
         if (state==graph_editor_active) return FALSE;
         return remote_host_background_put_ack(host,row,profile);
      }
      if (!state->fetch_timer ||
          g_strcmp0(state->fetch_profile,profile) ||
          g_strcmp0(state->fetch_owner,owner)) continue;
      if (state==graph_editor_active) return FALSE;
      if (state->dirty || host->draft) {
         /* Keep the local draft; a later activation checks the revision. */
         return TRUE;
      }
      const char *rev=dict_get(row,"revision","");
      char *end=NULL;
      gint64 number=g_ascii_strtoll(rev,&end,10);
      if (!*rev || !end || *end || number<0 ||
          (state->document && number<state->server_revision)) return TRUE;
      rr_audio_route_document_t *model=g_new0(rr_audio_route_document_t,1);
      char error[256]={0};
      if (!rr_audio_route_document_parse(dict_get(row,"data",""),model,
                                          error,sizeof(error))) {
         g_free(model);
         Log(LOG_WARN,"gtk.srvrouting",
             "Background Remote graph rejected for %s: %s",host->profile,error);
         return TRUE;
      }
      g_clear_pointer(&state->document,g_free);
      state->document=model;
      state->server_revision=number;
      /* A cached model is not a fully activated editor: its rig inventory,
       * permissions and lease must still be refreshed when selected. */
      state->loaded=FALSE;
      state->editable=FALSE;
      state->persistent=dict_get_bool(row,"persistent",TRUE);
      if (state->fetch_timer) {
         g_source_remove(state->fetch_timer);
         state->fetch_timer=0;
      }
      if (GTK_IS_LABEL(host->revision_label)) {
         char *label=g_strdup_printf("Revision: 0x%llx", (unsigned long long)number);
         gtk_label_set_text(GTK_LABEL(host->revision_label),label);
         g_free(label);
      }
      if (GTK_IS_LABEL(host->status_label)) {
         gchar *notice=state->focus_block_id?
            g_strdup_printf("Resources fetched for %s. Select this Remote tab to finish navigation.",
               state->focus_block_id):
            g_strdup("Background graph updated; select tab to verify edit lease.");
         gtk_label_set_text(GTK_LABEL(host->status_label),notice);
         g_free(notice);
      }
      return TRUE;
   }
   return FALSE;
}

static gboolean audio_result(dict *row, const char *profile) {
   if (!row || !audio_canvas || !*audio_profile || g_strcmp0(profile, audio_profile) ||
       g_strcmp0(selected(), audio_profile) || g_strcmp0(routing_mesh_owner(),audio_owner)) {
      /* The source host can complete its GET while another tab is visible. */
      (void)remote_host_background_snapshot(row,profile);
      return TRUE;
   }
   /* Never let a direct reply or another mesh node's snapshot replace the
    * selected owner's page catalog, even when both share one transport. */
   const char *reply_owner=dict_get(row,"mesh.reply.owner","");
   if (*audio_owner ? strcmp(reply_owner,audio_owner) :
       (*reply_owner && dict_get_bool(row,"mesh.reply.relayed",false))) {
      /* Another tab may address a different signed mesh owner through
       * exactly this transport. Route its outstanding GET without touching
       * the selected graph's widgets, history or revision. */
      if (!remote_host_background_snapshot(row,profile))
         Log(LOG_WARN,"gtk.srvrouting",
             "Ignored routing snapshot for wrong owner: transport=%s expected=%s received=%s",
             profile,*audio_owner?audio_owner:"(direct)",*reply_owner?reply_owner:"(direct)");
      return TRUE;
   }
   audio_fetch_stop();
   const char *value = dict_get(row, "data", "");
   const char *rev = dict_get(row, "revision", "0");
   gchar *end = NULL;
   gint64 number = g_ascii_strtoll(rev, &end, 10);
   if (!end || *end || number < 0) {
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      audio_status_set("Graph response has an invalid revision; navigation cancelled.");
      return TRUE;
   }
   rr_audio_route_document_t *document = g_new0(rr_audio_route_document_t, 1);
   char error[256] = {0};
   if (!rr_audio_route_document_parse(value, document, error, sizeof(error))) {
      g_free(document);
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      audio_status_set( error[0] ? error : "Server returned an unsupported routing graph");
      return TRUE;
   }
   /* The transport profile is not the graph owner. Log the immutable mesh
    * owner and actual server document pages on EVERY authoritative response,
    * so direct-versus-relay discrepancies can be diagnosed without applying
    * or resetting either graph. Do not rely on client-side page selection. */
   GString *page_names = g_string_new(NULL);
   for (guint i = 0; i < document->page_count; i++) {
      if (i) g_string_append(page_names, ", ");
      g_string_append_printf(page_names, "%u:%s", document->pages[i].id,
                             document->pages[i].title);
   }
   Log(LOG_INFO, "gtk.srvrouting",
       "Graph provenance: transport=%s target-owner=%s reply-owner=%s revision=%" G_GINT64_FORMAT
       " pages=%u [%s] rigs=%u blocks=%u saved=%s",
       audio_profile, *audio_owner ? audio_owner : "(direct)",
       dict_get(row, "mesh.reply.owner", "(direct)"), number,
       document->page_count, page_names->str, document->rig_count,
       document->page_block_count, dict_get(row, "saved", "false"));
   g_string_free(page_names, TRUE);
   if (audio_sdr_refresh_preserve_draft) {
      audio_sdr_refresh_preserve_draft = FALSE;
      if (audio_dirty) {
         /* The inventory follows this snapshot. Preserve every unsaved
          * cable/position and its base revision; no silent data loss. */
         g_free(document);
         audio_size_canvas();
         audio_status_set( "SDR blocks updating; unsaved routing edits preserved.");
         return TRUE;
      }
   }
   /* An Apply acknowledgement is not permission to overwrite edits
    * made after the request was sent. Keep the newer draft, but accept
    * the authoritative revision so its next CAS save can proceed. */
   g_free(audio_applied_devices);
   audio_applied_devices = g_new(rr_audio_route_document_t, 1);
   *audio_applied_devices = *document;
   const gboolean saved_reply = !g_strcmp0(dict_get(row, "saved", "false"), "true");
   const gboolean applied_reply = !g_strcmp0(dict_get(row, "applied", "true"), "true");
   const char *apply_warning = dict_get(row, "warning", "");
   if (saved_reply && audio_pending_snapshot && !*dict_get(row, "warning", "") &&
       applied_reply) {
      audio_auto_paused_for_rejection = FALSE;
      audio_apply_alert_clear();
   }
   if (saved_reply && audio_pending_snapshot && audio_dirty && audio_document) {
      char *current = rr_audio_route_document_format(audio_document);
      const gboolean newer = current && strcmp(current, audio_pending_snapshot);
      g_free(current);
      if (newer) {
         /* The submitted earlier draft succeeded even though subsequent
          * edits remain staged. Clear only that candidate's old error. */
         gint accepted_index = audio_history_find(audio_pending_draft_snapshot ?
                                         audio_pending_draft_snapshot : audio_pending_snapshot);
         if (accepted_index >= 0) {
            rrui_patch_history_set_rejection(&audio_history, (guint)accepted_index, NULL);
            rrui_patch_history_set_warning(&audio_history, (guint)accepted_index,
               *apply_warning ? apply_warning :
               !applied_reply ? "Saved on server but live graph activation failed" : NULL);
         }
         audio_history_acknowledge(audio_pending_draft_snapshot ?
            audio_pending_draft_snapshot : audio_pending_snapshot,
            audio_pending_draft_snapshot && strcmp(audio_pending_draft_snapshot,
                                                    audio_pending_snapshot));
         g_free(document);
         audio_revision = number;
         audio_pending_stop("routing");
         remote_host_tab_t *release_host=remote_host_active_session();
         if (release_host) release_host->release_after_apply=FALSE;
         gchar *revision_label = g_strdup_printf("Revision: 0x%llx", (unsigned long long)audio_revision);
         gtk_label_set_text(GTK_LABEL(audio_revision_label), revision_label);
         g_free(revision_label);
         audio_status_set(audio_devices_changed() ?
            "Non-device graph changes applied; audio-device changes still staged for explicit APPLY." :
            "Server applied previous revision; newer graph edits preserved for automatic Apply.");
         return TRUE;
      }
   }
   /* An authoritative graph refresh invalidates frozen drag indices. */
   server_audio_motion_clear();
   g_clear_pointer(&audio_group_controller, rrui_patch_group_free);
   audio_drag_node = -1;
   g_clear_pointer(&audio_document, g_free);
   audio_document = document;
   remote_host_tab_t *view_host=remote_host_active_session();
   if (view_host && view_host->view_saved && !saved_reply)
      audio_active_page=view_host->view_page ? view_host->view_page : 1;
   audio_page_fill(audio_active_page);
   server_marks_reload();
   const gint64 previous_revision = audio_revision;
   audio_revision = number;
   audio_wire_armed = FALSE;
   audio_drag_source = audio_drag_target = -1;
   audio_lock_writable = !g_strcmp0(dict_get(row, "writable", "false"), "true");
   audio_lock_result(row,profile);
   audio_editable = audio_lock_writable && audio_lock_mine;
   /* View-only operations never acquire the lease. */
   audio_persistent = !g_strcmp0(dict_get(row, "persistent", "true"), "true");
   audio_loaded = TRUE;
   audio_lock_refresh_ui();
   audio_dirty = FALSE;
   /* Preserve Undo/Redo across acknowledged live commits. If a different
    * administrator supplied a new snapshot, start a fresh history instead
    * of silently merging incompatible timelines. */
   char *current_history_text = rr_audio_route_document_format(audio_document);
   const gboolean same_history = current_history_text && audio_history_ready &&
      audio_history.states->len &&
      !strcmp(g_ptr_array_index(audio_history.states, audio_history.current), current_history_text);
   g_free(current_history_text);
   const gboolean resumed_history = !saved_reply && remote_host_resume_history(number);
   if (!same_history && !resumed_history) audio_history_reset();
   /* Restore a parked per-host draft only after an authoritative graph
    * fetch, and only against its unchanged optimistic-lock revision. */
   if (!saved_reply) {
      remote_host_restore_draft(number);
      remote_host_restore_selection(number);
   }
   if (saved_reply && audio_history_ready && audio_history.states->len) {
      audio_history_acknowledge(audio_pending_draft_snapshot ?
         audio_pending_draft_snapshot : audio_pending_snapshot, FALSE);
      rrui_patch_history_set_delivery(&audio_history, audio_history.current,
                                       RRUI_HISTORY_DELIVERY_APPLIED);
      /* A saved-but-not-activated graph is a WARNING rather than a
       * successful live activation. Keep the diagnostic for later review. */
      rrui_patch_history_set_rejection(&audio_history, audio_history.current, NULL);
      rrui_patch_history_set_warning(&audio_history, audio_history.current,
         *apply_warning ? apply_warning :
         !applied_reply ? "Server persisted the revision but did not activate the PCM graph" : NULL);
      audio_history_refresh();
   }
   if (!audio_history_timer_started) {
      audio_history_timer_started = TRUE;
      g_timeout_add(250, audio_history_tick, NULL);
   }
   gtk_widget_set_sensitive(audio_save_button, audio_editable);
   gchar *label = g_strdup_printf("Revision: 0x%llx", (unsigned long long)audio_revision);
   gtk_label_set_text(GTK_LABEL(audio_revision_label), label);
   g_free(label);
   audio_size_canvas();
   remote_host_restore_view();
   const gboolean saved = !g_strcmp0(dict_get(row, "saved", "false"), "true");
   const gboolean applied = !g_strcmp0(dict_get(row, "applied", "true"), "true");
   /* A successful PUT returns a saved snapshot. Also clear a pending
    * Apply when a newer authoritative revision arrives via subscription:
    * another valid snapshot must not leave a stale timeout running. */
   const gboolean release_ack_expected=saved && !strcmp(audio_pending_kind,"routing");
   if (saved || (*audio_pending_kind && !strcmp(audio_pending_kind, "routing") && number > previous_revision))
      audio_pending_stop("routing");
   /* Release only after a confirmed successful activation, with no newer
    * draft. A rejection, warning or unknown result leaves the lease held. */
   remote_host_tab_t *release_host=remote_host_active_session();
   if (release_host && release_host->release_after_apply && release_ack_expected &&
       applied && !*apply_warning && !audio_dirty && audio_lock_mine) {
      release_host->release_after_apply=FALSE;
      routing_admin_command_event_owner(audio_status,audio_profile,audio_owner,
          "audio-routing-lock-release","",NULL,NULL);
   }
   const char *warning = dict_get(row, "warning", "");
   /* An empty graph is a successful revisioned load, including over a
    * mesh relay. Legacy servers omit the flag; inspect their parsed model. */
   const gboolean graph_empty = !audio_document->rig_count && !audio_document->sdr_count &&
      !audio_document->capture_count && !audio_document->sink_count &&
      !audio_document->tone_count && !audio_document->trunk_count &&
      !audio_document->modem_count && !audio_document->page_block_count;
   audio_status_set(
                      saved && (!applied || *warning) ? (*warning ? warning : "Routing persisted but not active; see rrserver logs.")
                    : saved ? (audio_persistent ? "Server PCM graph applied and saved (SQLite)." : "Temporary server PCM graph applied.")
                    : !audio_lock_writable ? "Server graph is read-only: destination owner/superadmin grant required."
                    : audio_lock_held && !audio_lock_mine ? "Server graph is locked by another session; inspect the lock tooltip."
                    : !audio_lock_mine ? "Server graph loaded unlocked; first edit requests the exclusive lease."
                    : graph_empty ? "Empty server graph loaded. Add blocks to apply changes automatically; confirm device changes with APPLY."
                    : audio_persistent ? "SrvRouting live: ordinary edits apply automatically; audio-device changes require explicit APPLY."
                                       : "File-managed server: ordinary edits go live automatically but reset at restart; device changes need APPLY.");
   /* Every successful server graph load also requests that same server's
    * RustyAxe device inventory. Add → Sound Card must not require opening
    * a separate admin dialog first, and disconnected profiles must not leak
    * previously discovered device names into the picker. */
   if (!audio_devices_pending && !audio_devices_ready) {
      audio_devices_fetch(NULL, NULL);
   }
   if(graph_editor_active->focus_block_id && !saved_reply) {
      gchar *requested=g_strdup(graph_editor_active->focus_block_id);
      if(server_focus_loaded_block(requested)) {
         gchar *message=g_strdup_printf("Ready — %s",requested);
         audio_focus_finish(message);
         g_free(message);
      } else {
         gchar *message=g_strdup_printf(
            "Graph ready; requested block %s was not found on this server.",requested);
         audio_focus_finish(message);
         g_free(message);
      }
      g_free(requested);
   }
   return TRUE;
}

static GHashTable *routing_mesh_request_times;
/* A dialog chooser is separate from the hidden editor state selector.
 * Discovery responses must refresh the visible widget too. */
static GtkWidget *routing_visible_chooser;
static GtkWidget *routing_discovery_hint;
static GHashTable *routing_discovery_pending;
static guint routing_discovery_timeout;
static void routing_visible_chooser_ready(void);
static gboolean routing_visible_chooser_timeout(gpointer unused) {
   (void)unused;
   routing_discovery_timeout = 0;
   routing_visible_chooser_ready();
   return G_SOURCE_REMOVE;
}
static const routing_mesh_node_t *routing_mesh_selected(void) {
   /* Network events may precede construction of this tab. */
   if (!GTK_IS_COMBO_BOX(server_entry) || !routing_mesh_nodes) return NULL;
   const char *text = gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry));
   if (!text) return NULL;
   for (guint i = 0; i < routing_mesh_nodes->len; i++) {
      const routing_mesh_node_t *item = g_ptr_array_index(routing_mesh_nodes, i);
      if (!strcmp(item->selector_id, text)) {
         return item;
      }
   }
   return NULL;
}
static const char *routing_mesh_owner(void) {
   const routing_mesh_node_t *item = routing_mesh_selected();
   return item ? item->owner : "";
}
/* A rejected transport send is not a server-side deletion in progress.
 * Requests are queued asynchronously, so this runs when the send result arrives. */
void gtk_server_routing_admin_send_failed(const char *profile, const char *command, const char *reason) {
   if (!profile || g_strcmp0(profile, audio_profile) || !command) return;
   const char *kind = !strcmp(command, "rig-delete") ? "delete" :
                      !strcmp(command, "rig-backend-stage") ? "backend" :
                      !strcmp(command, "audio-routing-put") ? "routing" : NULL;
   if (!kind || g_strcmp0(audio_pending_kind, kind)) return;
   audio_pending_stop(kind);
   remote_host_tab_t *host=remote_host_active_session();
   if (host) host->release_after_apply=FALSE;
   gchar *message = g_strdup_printf("%s could not be sent: %s",
      !strcmp(kind, "delete") ? "Delete Rig" :
      !strcmp(kind, "backend") ? "Rig backend request" : "Routing APPLY",
      reason ? reason : "transport rejected request");
   audio_status_set(message);
   g_free(message);
}
static gboolean routing_admin_command_event_owner(GtkWidget *label, const char *profile,
                                                   const char *owner, const char *command,
                                                   const char *tail, const char *target,
                                                   dict *fields) {
   if (!*owner) {
      return gtk_admin_command_event(label, profile, command, tail, target, fields);
   }
   dict *options = fields ? dict_clone(fields) : dict_new();
   if (!options) {
      return FALSE;
   }
   dict_add(options, "mesh.owner", owner);
   if (g_str_has_prefix(command, "sdr-")) {
      /* SDR has a dedicated protocol family and already knows how to
       * dispatch signed owner-scoped requests across the mesh. */
      dict_add(options, "sdr.owner", owner);
   }
   gboolean sent = gtk_admin_command_event(label, profile, command, tail, target, options);
   dict_free(options);
   return sent;
}
static gboolean routing_admin_command_event(GtkWidget *label, const char *profile,
                                             const char *command, const char *tail,
                                             const char *target, dict *fields) {
   return routing_admin_command_event_owner(label,profile,routing_mesh_owner(),
                                             command,tail,target,fields);
}
static gboolean server_selector_online(const char *profile);
static void server_selector_refresh(GtkComboBoxText *combo);
static void server_selector_request_mesh(void);
static gboolean routing_mesh_nodes_result(const char *action, dict *row, const char *profile);
static void routing_mesh_nodes_request(const char *profile) {
   if (!profile || !*profile || !server_selector_online(profile)) {
      return;
   }
   /* Opening the popup repeatedly must not generate one full mesh
    * enumeration per click on metered/mobile links. */
   if (!routing_mesh_request_times) {
      routing_mesh_request_times = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                         g_free, g_free);
   }
   gint64 now = g_get_monotonic_time();
   gint64 *last = g_hash_table_lookup(routing_mesh_request_times, profile);
   if (last && now - *last < 30 * G_USEC_PER_SEC) {
      return;
   }
   if (gtk_admin_command_event(NULL, profile, "mesh-nodes-list", "", NULL, NULL)) {
      gint64 *when = g_new(gint64, 1);
      *when = now;
      g_hash_table_replace(routing_mesh_request_times, g_strdup(profile), when);
      if (GTK_IS_COMBO_BOX_TEXT(routing_visible_chooser)) {
         if (!routing_discovery_pending)
            routing_discovery_pending = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
         g_hash_table_add(routing_discovery_pending, g_strdup(profile));
         gtk_widget_set_sensitive(routing_visible_chooser, FALSE);
      }
   }
}

/* Only authenticated direct connections and discovered mesh nodes are selectable.
 * The transport profile remains distinct from the signed server identity.
 * connman retains disconnected sessions, so enumeration alone is not enough. */
static gboolean server_selector_online(const char *profile) {
   if (!profile || !*profile) {
      return FALSE;
   }
   const rrconn_t *connection = rrclient_connection_find(profile);
   return connection && connection->is_ws && connection->authenticated && rrclient_connection_state(profile) > 0;
}
static gboolean routing_mesh_nodes_result(const char *action, dict *row, const char *profile) {
   if (!profile || !*profile) {
      return TRUE;
   }
   if (!routing_mesh_nodes) {
      routing_mesh_nodes = g_ptr_array_new_with_free_func(g_free);
   }
   if (!strcmp(action, "begin")) {
      for (guint i = routing_mesh_nodes->len; i > 0; i--) {
         routing_mesh_node_t *node = g_ptr_array_index(routing_mesh_nodes, i - 1);
         if (!strcmp(node->profile, profile)) {
            g_ptr_array_remove_index(routing_mesh_nodes, i - 1);
         }
      }
   } else if (!strcmp(action, "row") && row && server_selector_online(profile)) {
      const char *owner = dict_get(row, "uuid", "");
      const char *alias = dict_get(row, "alias", "");
      const char *via = dict_get(row, "via", "");
      if (!g_uuid_string_is_valid(owner) || strlen(alias) > 100 ||
          strlen(profile) >= 128 || !g_utf8_validate(alias, -1, NULL)) {
         return TRUE;
      }
      routing_mesh_node_t *node = g_new0(routing_mesh_node_t, 1);
      g_strlcpy(node->owner, owner, sizeof(node->owner));
      g_strlcpy(node->profile, profile, sizeof(node->profile));
      /* Stable UUID remains in the ComboBox ID, never the visible label. */
      g_snprintf(node->selector_id,sizeof(node->selector_id),
                 "mesh:%s:%s",profile,owner);
      g_snprintf(node->label,sizeof(node->label),"%s (via %s)",
                 *alias && strcmp(alias,owner) ? alias : "Unnamed server",profile);
      g_ptr_array_add(routing_mesh_nodes, node);
      (void)via;
   } else if (!strcmp(action, "end")) {
      if (GTK_IS_COMBO_BOX_TEXT(server_entry))
         server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
      if (GTK_IS_COMBO_BOX_TEXT(routing_visible_chooser))
         server_selector_refresh(GTK_COMBO_BOX_TEXT(routing_visible_chooser));
      if (routing_discovery_pending)
         g_hash_table_remove(routing_discovery_pending, profile);
      if (!routing_discovery_pending || !g_hash_table_size(routing_discovery_pending))
         routing_visible_chooser_ready();
   }
   return TRUE;
}
static void server_selector_refresh(GtkComboBoxText *combo) {
   gchar *old = gtk_combo_box_text_get_active_text(combo);
   gchar *old_id = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo)));
   const char *selected_server = rrclient_selected_server();
   const char *admin_server = gtk_admin_selected_profile();
   const char *preferred = server_selector_online(selected_server) ? selected_server :
                           server_selector_online(admin_server) ? admin_server : NULL;
   gchar *first = NULL, *preserved = NULL;
   /* A connection profile is never presented as the server identity.
    * The node-name was pinned or verified on connection establishment. */
   const guint changed_signal = g_signal_lookup("changed", GTK_TYPE_COMBO_BOX);
   g_signal_handlers_block_matched(combo, G_SIGNAL_MATCH_ID, changed_signal, 0, NULL, NULL, NULL);
   gtk_combo_box_text_remove_all(combo);
   for (unsigned i = 0; i < 1024; i++) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) {
         break;
      }
      if (!server_selector_online(profile) || strlen(profile) >= 128) {
         continue;
      }
      const char *name = get_server_property(profile, "server.node-name");
      gchar *label = name && *name ? g_strdup_printf("%s (via %s)", name, profile) :
                       g_strdup_printf("%s (connection profile)", profile);
      gboolean chosen = !g_strcmp0(old_id, profile);
      {
         gtk_combo_box_text_append(combo, profile, label);
         if (!first) first = g_strdup(profile);
         if (chosen) preserved = g_strdup(profile);
      }
      g_free(label);
      if (routing_mesh_nodes) {
         for (guint k = 0; k < routing_mesh_nodes->len; k++) {
            const routing_mesh_node_t *node = g_ptr_array_index(routing_mesh_nodes, k);
            if (!strcmp(node->profile, profile)) {
               gboolean chosen = !g_strcmp0(old_id, node->selector_id);
               {
                  gtk_combo_box_text_append(combo, node->selector_id, node->label);
                  if (!first) first = g_strdup(node->selector_id);
                  if (chosen) {
                     g_free(preserved);
                     preserved = g_strdup(node->selector_id);
                  }
               }
            }
         }
      }
   }
   /* Refresh preserves a staged target; user choice alone switches the
    * active destination, never arbitrary text input. */
   const gboolean dirty = GTK_WIDGET(combo) == server_entry && audio_dirty;
   /* Preserve a staged draft even when its transport drops out of the
    * refreshed directory; never silently retarget the old document. */
   if (dirty && !preserved && old_id && *old_id) {
      gtk_combo_box_text_append(combo,old_id,old);
      preserved=g_strdup(old_id);
   }
   const char *wanted = preserved ? preserved :
                         server_selector_manual ? first :
                         preferred ? preferred : first;
   if (wanted) gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo),wanted);
   const gboolean switched = g_strcmp0(old_id,
      gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo))) != 0;
   g_signal_handlers_unblock_matched(combo,G_SIGNAL_MATCH_ID,changed_signal,0,NULL,NULL,NULL);
   if (switched && !dirty) {
      server_selector_refreshing = TRUE;
      g_signal_emit_by_name(combo,"changed");
      server_selector_refreshing = FALSE;
   }
   g_free(preserved);
   g_free(old_id);
   g_free(first);
   g_free(old);
}
static void routing_visible_chooser_ready(void) {
   if (!GTK_IS_COMBO_BOX_TEXT(routing_visible_chooser)) return;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(routing_visible_chooser));
   gtk_widget_set_sensitive(routing_visible_chooser, TRUE);
   if (GTK_IS_LABEL(routing_discovery_hint))
      gtk_label_set_text(GTK_LABEL(routing_discovery_hint),
         "Choose an authenticated server to open its Remote tab. "
         "Use Manage Connections to add or connect to a new host first.");
}
static void server_selector_request_mesh(void) {
   for (unsigned i = 0; i < 1024; i++) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) {
         break;
      }
      routing_mesh_nodes_request(profile);
   }
}
gboolean gtk_server_routing_open_target(const char *profile, const char *owner, const char *label) {
   if (!server_selector_online(profile) || !server_entry || !routing_page_widget ||
       !GTK_IS_COMBO_BOX_TEXT(server_entry) ||
       (owner && *owner && !g_uuid_string_is_valid(owner))) {
      return FALSE;
   }
   /* Preserve drafts: a context-menu jump must never silently discard
    * uncommitted wiring on a different server. */
   /* Each open host retains its own staged document. The switch handler
    * parks the outgoing draft before resetting the shared controller. */
   if (owner && *owner) {
      if (!routing_mesh_nodes) {
         routing_mesh_nodes = g_ptr_array_new_with_free_func(g_free);
      }
      routing_mesh_node_t *found = NULL;
      for (guint i = 0; i < routing_mesh_nodes->len; i++) {
         routing_mesh_node_t *item = g_ptr_array_index(routing_mesh_nodes, i);
         if (!strcmp(item->profile, profile) && !strcmp(item->owner, owner)) {
            found = item;
            break;
         }
      }
      if (!found) {
         found = g_new0(routing_mesh_node_t, 1);
         g_strlcpy(found->profile, profile, sizeof(found->profile));
         g_strlcpy(found->owner, owner, sizeof(found->owner));
         const char *safe = label && *label && strcmp(label,owner) &&
                            g_utf8_validate(label, -1, NULL) ? label : "Unnamed server";
         g_snprintf(found->selector_id,sizeof(found->selector_id),
                    "mesh:%s:%s",profile,owner);
         g_snprintf(found->label,sizeof(found->label),"%.*s (via %s)",
                    90,safe,profile);
         g_ptr_array_add(routing_mesh_nodes, found);
      }
   }
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   remote_host_opening=TRUE;
   if (owner && *owner) {
      const routing_mesh_node_t *node = NULL;
      for (guint i = 0; i < routing_mesh_nodes->len; i++) {
         const routing_mesh_node_t *candidate = g_ptr_array_index(routing_mesh_nodes, i);
         if (!strcmp(candidate->profile, profile) && !strcmp(candidate->owner, owner)) {
            node = candidate;
            break;
         }
      }
      if (!node || !gtk_combo_box_set_active_id(GTK_COMBO_BOX(server_entry), node->selector_id)) {
         remote_host_opening=FALSE;
         return FALSE;
      }
   } else {
      if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(server_entry), profile)) {
         remote_host_opening=FALSE;
         return FALSE;
      }
   }
   remote_host_tabs_sync();
   remote_host_opening=FALSE;
   /* Traverse nested notebooks from the actual editor widget rather than
    * guessing page numbers or making a duplicate routing editor. */
   for (GtkWidget *child = routing_page_widget; child;) {
      GtkWidget *parent = gtk_widget_get_parent(child);
      if (!parent) {
         break;
      }
      if (GTK_IS_NOTEBOOK(parent)) {
         int index = gtk_notebook_page_num(GTK_NOTEBOOK(parent), child);
         if (index >= 0) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(parent), index);
         }
      }
      child = parent;
   }
   /* The new tab can be selected before GTK maps its canvas. A graph GET
    * is an authenticated admin command and does not require a mapped
    * drawing widget. Do not depend on the map callback racing a tab switch. */
   if (!audio_loaded && !audio_fetch_timer && selected()[0])
      audio_fetch(NULL, NULL);
   return TRUE;
}
/* Cross-navigation from Explorer. Keep the source host and instance ID
 * authoritative; never select a same-named block on a different host.
 * A missing/uncached graph is not silently substituted by another editor. */
static gboolean server_focus_loaded_block(const char *block_id) {
   if(!block_id || !*block_id || !audio_loaded || !audio_document)
      return FALSE;
   guint target_page=0, target_index=G_MAXUINT;
   guint saved_page=audio_active_page;
   for(size_t p=0;p<audio_document->page_count && target_index==G_MAXUINT;p++) {
      audio_active_page=audio_document->pages[p].id;
      server_audio_view_t view={0};
      server_audio_view_build(&view);
      for(guint i=0;i<view.count;i++) {
         if(!view.nodes[i].hidden && view.ids[i] && !strcmp(view.ids[i],block_id)) {
            target_page=audio_active_page;
            target_index=i;
            break;
         }
      }
      server_audio_view_clear(&view);
   }
   audio_active_page=saved_page;
   if(target_index==G_MAXUINT) {
      audio_status_set("Block ID absent from this host's cached routing graph.");
      return FALSE;
   }
   if(target_page!=audio_active_page && GTK_IS_COMBO_BOX_TEXT(audio_pages_combo)) {
      char page[24];
      g_snprintf(page,sizeof(page),"%u",target_page);
      if(!gtk_combo_box_set_active_id(GTK_COMBO_BOX(audio_pages_combo),page))
         return FALSE;
   }
   server_audio_view_t view={0};
   server_audio_view_build(&view);
   if(target_index>=view.count || view.nodes[target_index].hidden ||
      !view.ids[target_index] || strcmp(view.ids[target_index],block_id)) {
      server_audio_view_clear(&view);
      return FALSE;
   }
   memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
   if(target_index<G_N_ELEMENTS(audio_selected_nodes))
      audio_selected_nodes[target_index]=TRUE;
   audio_size_canvas();
   if(GTK_IS_SCROLLED_WINDOW(audio_scroller)) {
      GtkAdjustment *h=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      GtkAdjustment *v=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
      const rr_gtk_graph_node_t *node=&view.nodes[target_index];
      gtk_adjustment_set_value(h,(node->x+RR_GTK_GRAPH_NODE_W*.5)*audio_zoom-
         gtk_adjustment_get_page_size(h)*.5);
      gtk_adjustment_set_value(v,(node->y+rr_gtk_graph_node_height(node)*.5)*audio_zoom-
         gtk_adjustment_get_page_size(v)*.5);
   }
   if(GTK_IS_WIDGET(audio_canvas)) gtk_widget_queue_draw(audio_canvas);
   server_audio_view_clear(&view);
   return TRUE;
}
/* The owning host tab contains the pending request. Replies for a different
 * mesh owner cannot fulfill it, even through the same transport profile. */
gboolean gtk_server_routing_focus_block(const char *profile, const char *owner,
                                        const char *label, const char *block_id) {
   if(!profile || !*profile || !block_id || !*block_id ||
      !gtk_server_routing_open_target(profile,owner,label))
      return FALSE;
   if(audio_loaded && audio_document && !g_strcmp0(audio_profile,profile) &&
      !g_strcmp0(audio_owner,owner?owner:"")) {
      gboolean found=server_focus_loaded_block(block_id);
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      if(found) audio_status_set("Ready");
      else audio_status_set("Graph ready; requested block was not found on this server.");
      return found;
   }
   g_free(graph_editor_active->focus_block_id);
   graph_editor_active->focus_block_id=g_strdup(block_id);
   gchar *message=g_strdup_printf("Fetching resources (%s): graph for %s…",
      label&&*label?label:profile,block_id);
   audio_status_set(message);
   g_free(message);
   /* The editor usually starts GET on map. If that did not happen, start
    * the ordinary authenticated GET here; never invent a second request. */
   if(!audio_fetch_timer && !audio_loaded) {
      audio_fetch(NULL,NULL);
      if(audio_fetch_timer) {
         message=g_strdup_printf("Fetching resources (%s): graph for %s…",
            label&&*label?label:profile,block_id);
         audio_status_set(message);
         g_free(message);
      }
   }
   if(!audio_fetch_timer && !audio_loaded) {
      g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
      audio_status_set("Unable to fetch resources for the requested server.");
      return FALSE;
   }
   return TRUE; /* Accepted navigation; selection completes on GET reply. */
}
/* Prime the signed host inventory when the Remote view becomes visible,
 * not only after opening its chooser. The 30s per-profile request guard
 * avoids repeated catalog traffic on tab/map transitions. */
static void remote_routing_discovery_mapped(GtkWidget *widget, gpointer unused) {
   (void)widget;
   (void)unused;
   server_selector_request_mesh();
}
static void server_selector_mapped(GtkWidget *widget, gpointer unused) {
   (void)unused;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(widget));
   server_selector_request_mesh();
}
static void server_selector_popup_notify(GObject *object, GParamSpec *param, gpointer unused) {
   (void)param;
   (void)unused;
   gboolean open = FALSE;
   g_object_get(object, "popup-shown", &open, NULL);
   if (open) {
      server_selector_refresh(GTK_COMBO_BOX_TEXT(object));
      server_selector_request_mesh();
   }
}
GtkWidget *gtk_server_routing_server_selector(void) {
   /* The selected identity is always an actual model row, never typed text. */
   GtkWidget *combo = gtk_combo_box_text_new();
   gtk_widget_set_tooltip_text(combo, "Live RustyRig servers; open the list to refresh available connections");
   g_signal_connect(combo, "map", G_CALLBACK(server_selector_mapped), NULL);
   g_signal_connect(combo, "notify::popup-shown", G_CALLBACK(server_selector_popup_notify), NULL);
   server_selector_refresh(GTK_COMBO_BOX_TEXT(combo));
   return combo;
}

static char requested_profile[128];
static gint64 current_revision;
static gboolean may_edit, loaded;
static const char *selected(void);

static gchar *editor_text(void) {
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
   GtkTextIter start, end;
   gtk_text_buffer_get_bounds(buffer, &start, &end);
   return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}
static void preview_text_changed(GtkTextBuffer *buffer, gpointer user) {
   (void)buffer;
   (void)user;
   if (control_preview) {
      gtk_widget_queue_draw(control_preview);
   }
}
static rr_gtk_graph_shape_t preview_shape(const char *kind) {
   if (!g_strcmp0(kind, "AND")) {
      return RR_GTK_GRAPH_SHAPE_AND;
   }
   if (!g_strcmp0(kind, "NAND")) {
      return RR_GTK_GRAPH_SHAPE_NAND;
   }
   if (!g_strcmp0(kind, "OR")) {
      return RR_GTK_GRAPH_SHAPE_OR;
   }
   if (!g_strcmp0(kind, "NOR")) {
      return RR_GTK_GRAPH_SHAPE_NOR;
   }
   if (!g_strcmp0(kind, "XOR")) {
      return RR_GTK_GRAPH_SHAPE_XOR;
   }
   if (!g_strcmp0(kind, "XNOR")) {
      return RR_GTK_GRAPH_SHAPE_XNOR;
   }
   if (!g_strcmp0(kind, "NOT")) {
      return RR_GTK_GRAPH_SHAPE_NOT;
   }
   return RR_GTK_GRAPH_SHAPE_UTILITY;
}
/* Server graph preview is deliberately stateless: importing into the
 * global client logic model here would change the user's local routes. */
static gboolean control_preview_draw(GtkWidget *widget, cairo_t *cr, gpointer user) {
   (void)user;
   if (!editor) {
      return FALSE;
   }
   gchar *source = editor_text();
   if (!source || !rr_control_graph_text_validate(source, NULL)) {
      g_free(source);
      return FALSE;
   }
   GKeyFile *keyfile = g_key_file_new();
   if (!g_key_file_load_from_data(keyfile, source, -1, G_KEY_FILE_NONE, NULL)) {
      g_key_file_unref(keyfile);
      g_free(source);
      return FALSE;
   }
   guint count = (guint)CLAMP(g_key_file_get_integer(keyfile, "control", "gates", NULL), 0, RR_CONTROL_MAX_GATES);
   guint wire_count = (guint)CLAMP(g_key_file_get_integer(keyfile, "control", "wires", NULL), 0, RR_CONTROL_MAX_WIRES);
   rr_gtk_graph_node_t *nodes = g_new0(rr_gtk_graph_node_t, MAX(1u, count));
   rr_gtk_graph_port_t *ports = g_new0(rr_gtk_graph_port_t, MAX(1u, count) * 33u);
   rr_gtk_graph_edge_t *edges = g_new0(rr_gtk_graph_edge_t, MAX(1u, wire_count));
   gchar **ids = g_new0(gchar *, MAX(1u, count));
   gchar **kinds = g_new0(gchar *, MAX(1u, count));
   char (*port_names)[12] = g_malloc0_n(MAX(1u, count) * 33u, 12);
   double max_x = 720., max_y = 280.;
   for (guint i = 0; i < count; i++) {
      char section[32];
      g_snprintf(section, sizeof(section), "gate.%u", i);
      ids[i] = g_key_file_get_string(keyfile, section, "id", NULL);
      kinds[i] = g_key_file_get_string(keyfile, section, "kind", NULL);
      guint inputs = (guint)CLAMP(g_key_file_get_integer(keyfile, section, "inputs", NULL), 0, 32);
      gboolean note = !g_strcmp0(kinds[i], "SIGN") && g_key_file_get_boolean(keyfile, section, "note", NULL);
      gboolean src = !g_strcmp0(kinds[i], "TIMER") || !g_strcmp0(kinds[i], "TRUE") || !g_strcmp0(kinds[i], "FALSE");
      guint pins = note ? 0 : inputs + (src ? 1 : !g_strcmp0(kinds[i], "SIGN") ? 0 : 1);
      rr_gtk_graph_port_t *visible = &ports[i * 33u];
      for (guint p = 0; p < inputs && p < pins; p++) {
         g_snprintf(port_names[i * 33u + p], 12, "IN%u", p + 1);
         visible[p] = (rr_gtk_graph_port_t){.name = port_names[i * 33u + p],
                                            .signal = RR_GTK_GRAPH_SIGNAL_BOOLEAN,
                                            .output = FALSE,
                                            .x = 0.,
                                            .y = inputs == 1 ? 56. : 20. + 72. * p / (inputs - 1)};
      }
      if (pins > inputs) {
         visible[inputs] = (rr_gtk_graph_port_t){.name = "OUT", .signal = RR_GTK_GRAPH_SIGNAL_BOOLEAN, .output = TRUE, .x = RR_GTK_GRAPH_NODE_W, .y = 56.};
      }
      double x = g_key_file_get_double(keyfile, section, "x", NULL);
      double y = g_key_file_get_double(keyfile, section, "y", NULL);
      nodes[i] = (rr_gtk_graph_node_t){.x = x,
                                       .y = y,
                                       .title = kinds[i],
                                       .subtitle = ids[i],
                                       .detail = src ? "Control source" : "Control logic",
                                       .io = src ? RR_GTK_GRAPH_IO_SOURCE : RR_GTK_GRAPH_IO_BOTH,
                                       .shape = preview_shape(kinds[i]),
                                       .ports = visible,
                                       .port_count = pins};
      max_x = MAX(max_x, x + RR_GTK_GRAPH_NODE_W + 32);
      max_y = MAX(max_y, y + rr_gtk_graph_node_height(&nodes[i]) + 32);
   }
   guint links = 0;
   for (guint w = 0; w < wire_count; w++) {
      char section[32];
      g_snprintf(section, sizeof(section), "wire.%u", w);
      gchar *from = g_key_file_get_string(keyfile, section, "from", NULL);
      gchar *to = g_key_file_get_string(keyfile, section, "to", NULL);
      guint src = count, dst = count;
      for (guint i = 0; i < count; i++) {
         if (!g_strcmp0(from, ids[i])) {
            src = i;
         }
         if (!g_strcmp0(to, ids[i])) {
            dst = i;
         }
      }
      if (src < count && dst < count) {
         edges[links++] = (rr_gtk_graph_edge_t){.from = src, .to = dst, .kind = RR_GTK_GRAPH_CONTROL};
      }
      g_free(from);
      g_free(to);
   }
   int width = (int)MIN(4096., MAX(740., max_x));
   int height = (int)MIN(4096., MAX(280., max_y));
   int requested_width = 0, requested_height = 0;
   gtk_widget_get_size_request(widget, &requested_width, &requested_height);
   if (requested_width != width || requested_height != height) {
      gtk_widget_set_size_request(widget, width, height);
   }
   rr_gtk_graph_draw(cr, nodes, count, edges, links);
   for (guint i = 0; i < count; i++) {
      g_free(ids[i]);
      g_free(kinds[i]);
   }
   g_free(port_names);
   g_free(ids);
   g_free(kinds);
   g_free(nodes);
   g_free(ports);
   g_free(edges);
   g_key_file_unref(keyfile);
   g_free(source);
   return FALSE;
}

static void set_status(const char *value) {
   if (status)
      gtk_label_set_text(GTK_LABEL(status), value ? value : "");
   const char *message = value ? value : "";
   gboolean problem = g_strrstr(message, "Invalid") || g_strrstr(message, "invalid") ||
                      g_strrstr(message, "failed") || g_strrstr(message, "Failed") ||
                      g_strrstr(message, "rejected") || g_strrstr(message, "Rejected") ||
                      g_strrstr(message, "Unable") || g_strrstr(message, "Cannot") ||
                      g_strrstr(message, "Could not") || g_strrstr(message, "error") ||
                      g_strrstr(message, "Error");
   Log(problem ? LOG_WARN : LOG_DEBUG, "gtk.server-routing", "ServerRouting [%s]: %s",
       requested_profile[0] ? requested_profile : "no server", message);
}
static const char *selected(void) {
   /* Both graph views share validated selector access; only the selected
    * backend target differs (local preset versus authenticated server). */
   if (!GTK_IS_COMBO_BOX(server_entry))
      return "";
   const routing_mesh_node_t *node = routing_mesh_selected();
   if (node)
      return node->profile;
   const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry));
   if (id && server_selector_online(id))
      return id;
   return ""; /* Never route an arbitrary typed label as a target. */
}

/* Recover a saved graph draft without overwriting a different live revision. */
static gboolean remote_host_recover_draft(remote_host_tab_t *host) {
   if (!host || !host->draft) return TRUE;
   GtkWidget *parent=routing_page_widget ?
      gtk_widget_get_toplevel(routing_page_widget) : NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Parked Remote graph draft",
      GTK_IS_WINDOW(parent)?GTK_WINDOW(parent):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Keep Draft",GTK_RESPONSE_CANCEL,
      "_Export Copy…",GTK_RESPONSE_ACCEPT,
      "_Discard Draft",GTK_RESPONSE_REJECT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   gchar *description=g_strdup_printf(
      "An unsaved graph for %s (revision %" G_GINT64_FORMAT
      ") is parked in this tab.\n"
      "Export its graph document before discarding if needed.\n"
      "Discard does not change the server's running graph.",
      host->profile,host->draft_revision);
   GtkWidget *info=gtk_label_new(description);
   gtk_label_set_xalign(GTK_LABEL(info),0.);
   gtk_label_set_line_wrap(GTK_LABEL(info),TRUE);
   gtk_box_pack_start(GTK_BOX(area),info,FALSE,FALSE,12);
   g_free(description);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   gboolean discard=FALSE;
   gint answer;
   while ((answer=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas))==GTK_RESPONSE_ACCEPT) {
      gchar *copy=g_strdup(host->draft);
      gboolean exported=rr_gtk_patchbay_file_dialog(TRUE,"server-audio",&copy);
      g_free(copy);
      audio_status_set(exported?"Parked draft exported; original retained.":
                               "Draft export canceled or failed; original retained.");
   }
   if (answer==GTK_RESPONSE_REJECT) {
      discard=TRUE;
      g_clear_pointer(&host->draft,g_free);
      /* Discard the conflicting draft timeline, never another host's
       * active document or valid undo history. */
      if (host->editor_state && host->editor_state->conflict_ready) {
         rrui_patch_history_clear(&host->editor_state->conflict_history);
         memset(&host->editor_state->conflict_history,0,
                sizeof(host->editor_state->conflict_history));
         host->editor_state->conflict_ready=FALSE;
      }
      if (host->editor_state)
         memset(host->editor_state->selected_nodes,0,
                sizeof(host->editor_state->selected_nodes));
      if (GTK_IS_WIDGET(remote_draft_recovery_button))
         gtk_widget_set_sensitive(remote_draft_recovery_button,FALSE);
      remote_host_tab_dirty_update(host,FALSE);
      audio_status_set("Parked draft discarded; live server graph unchanged.");
   }
   gtk_widget_destroy(dialog);
   return discard;
}
static void remote_host_recovery_clicked(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   remote_host_recover_draft(remote_host_active_session());
}

/* Closing an active Remote tab selects another Remote host, or the
 * permanent *LOCAL* page when it was the last host. Never destroy the
 * active Remote controller while callbacks still point to its widgets. */
static void remote_host_tab_close_clicked(GtkButton *button,gpointer user) {
   (void)button;
   remote_host_tab_t *host=user;
   if (!remote_host_tabs || !GTK_IS_NOTEBOOK(remote_host_notebook)) return;
   for (guint i=0;i<remote_host_tabs->len;i++) {
      if (g_ptr_array_index(remote_host_tabs,i)!=host) continue;
      if (gtk_notebook_get_nth_page(remote_host_notebook,
            gtk_notebook_get_current_page(remote_host_notebook))==host->page) {
         /* Do not let the single global controller discard a dirty draft.
          * Once per-host sessions exist, the target can instead be parked. */
         if (audio_dirty) {
            audio_status_set("Apply or discard staged changes before closing this Remote tab.");
            return;
         }
         GtkWidget *next=NULL;
         for (guint j=0;j<remote_host_tabs->len;j++) {
            remote_host_tab_t *candidate=g_ptr_array_index(remote_host_tabs,j);
            if (candidate!=host) {
               next=candidate->page;
               break;
            }
         }
         if (next) {
            gint next_page=gtk_notebook_page_num(remote_host_notebook,next);
            if (next_page<0) return;
            gtk_notebook_set_current_page(remote_host_notebook,next_page);
            /* A rejected host change must leave both tabs and edits intact. */
            if (gtk_notebook_get_nth_page(remote_host_notebook,
                  gtk_notebook_get_current_page(remote_host_notebook))!=next)
               return;
         } else {
            /* *LOCAL* is permanent and cannot be closed. The final Remote
             * tab must not require creating a throwaway second host. */
            GtkWidget *local=gtk_notebook_get_nth_page(remote_host_notebook,0);
            if (!local || gtk_server_routing_is_host_page(local)) return;
            audio_view_subscription(NULL);
            gtk_notebook_set_current_page(remote_host_notebook,0);
            if (gtk_notebook_get_nth_page(remote_host_notebook,
                  gtk_notebook_get_current_page(remote_host_notebook))!=local)
               return;
            /* All remaining controller/widget aliases refer to this tab;
             * detach them before its owning GTK page and state are freed. */
            graph_editor_active=&graph_editor_fallback;
            audio_canvas=NULL;
            audio_scroller=NULL;
            server_view_stack=NULL;
            audio_status=NULL;
            audio_revision_label=NULL;
            audio_pages_combo=NULL;
            audio_zoom_slider=NULL;
            audio_add_button=NULL;
            audio_add_page_button=NULL;
            audio_save_button=NULL;
            audio_lock_label=NULL;
            audio_lock_button=NULL;
            remote_draft_recovery_button=NULL;
            audio_history_undo_button=NULL;
            audio_history_redo_button=NULL;
            audio_profile[0]=audio_owner[0]=0;
            audio_lock_mine=audio_lock_held=audio_lock_writable=FALSE;
            audio_lock_holder[0]=0;
         }
      }
      if (host->draft && !remote_host_recover_draft(host)) return;
      if (host->lock_mine) {
         routing_admin_command_event_owner(audio_status,host->profile,host->owner,
             "audio-routing-lock-release","",NULL,NULL);
         host->lock_mine=FALSE;
      }
      gint page=gtk_notebook_page_num(remote_host_notebook,host->page);
      if (page>=0) gtk_notebook_remove_page(remote_host_notebook,page);
      g_clear_pointer(&host->draft,g_free);
      if (host->editor_state) {
         if (host->editor_state->fetch_timer)
            g_source_remove(host->editor_state->fetch_timer);
         if (host->editor_state->pending_timer)
            g_source_remove(host->editor_state->pending_timer);
         g_clear_pointer(&host->editor_state->focus_block_id,g_free);
         g_clear_pointer(&host->editor_state->pending_snapshot,g_free);
         g_clear_pointer(&host->editor_state->pending_draft_snapshot,g_free);
         g_clear_pointer(&host->editor_state->place_backup,g_free);
         g_clear_pointer(&host->editor_state->marquee_marks_base,g_hash_table_unref);
         g_clear_pointer(&host->editor_state->group_controller,rrui_patch_group_free);
         g_clear_pointer(&host->editor_state->document,g_free);
         if (host->editor_state->ready)
            rrui_patch_history_clear(&host->editor_state->history);
         if (host->editor_state->conflict_ready)
            rrui_patch_history_clear(&host->editor_state->conflict_history);
         g_free(host->editor_state);
      }
      g_ptr_array_remove_index(remote_host_tabs,i);
      return;
   }
}

/* Remember dirty documents by immutable transport+owner, not by display
 * name or notebook index. The active controller is still shared, but a tab
 * switch no longer destroys an unrelated host's unsaved edits. */
static remote_host_tab_t *remote_host_active_session(void) {
   if (!remote_host_tabs) return NULL;
   for (guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
      if (!strcmp(host->profile,audio_profile) &&
          !strcmp(host->owner,audio_owner)) return host;
   }
   return NULL;
}
/* Navigation state is tab-owned even while the GTK canvas remains shared. */
static void remote_host_save_view(void) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !GTK_IS_SCROLLED_WINDOW(audio_scroller)) return;
   GtkAdjustment *h=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   host->view_zoom=audio_zoom;
   host->view_x=gtk_adjustment_get_value(h);
   host->view_y=gtk_adjustment_get_value(v);
   host->view_page=audio_active_page;
   host->view_saved=TRUE;
}
static void remote_host_restore_view(void) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !host->view_saved || !GTK_IS_SCROLLED_WINDOW(audio_scroller))
      return;
   if (GTK_IS_RANGE(audio_zoom_slider))
      gtk_range_set_value(GTK_RANGE(audio_zoom_slider),host->view_zoom);
   else {
      audio_zoom=host->view_zoom;
      audio_size_canvas();
   }
   GtkAdjustment *h=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   GtkAdjustment *v=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(audio_scroller));
   gtk_adjustment_set_value(h,CLAMP(host->view_x,gtk_adjustment_get_lower(h),
      MAX(gtk_adjustment_get_lower(h),gtk_adjustment_get_upper(h)-gtk_adjustment_get_page_size(h))));
   gtk_adjustment_set_value(v,CLAMP(host->view_y,gtk_adjustment_get_lower(v),
      MAX(gtk_adjustment_get_lower(v),gtk_adjustment_get_upper(v)-gtk_adjustment_get_page_size(v))));
}
/* The active history already belongs to this host, even while its
 * widgets are unmapped. Switching no longer moves its GPtrArrays. */
static void remote_host_park_history(void) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !audio_history_ready) return;
   audio_history_capture();
   graph_editor_active->revision=audio_revision;
}
static gboolean remote_host_resume_history(gint64 revision) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !host->editor_state) return FALSE;
   graph_editor_state_t *state=host->editor_state;
   if (!state->ready) return FALSE;
   if (state->revision!=revision) {
      if (host->draft && !state->conflict_ready) {
         /* Park the draft's timeline separately; its undo entries cannot
          * be applied to the externally advanced server graph. */
         state->conflict_history=state->history;
         state->conflict_ready=TRUE;
         memset(&state->history,0,sizeof(state->history));
         state->ready=FALSE;
      } else if (!host->draft) {
         rrui_patch_history_clear(&state->history);
         memset(&state->history,0,sizeof(state->history));
         state->ready=FALSE;
      }
      return FALSE;
   }
   audio_history_refresh();
   return TRUE;
}
static void remote_host_save_selection(void) {
   remote_host_tab_t *host=remote_host_active_session();
   if (host && host->editor_state)
      host->editor_state->selection_revision=audio_revision;
}
static void remote_host_restore_selection(gint64 revision) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !host->editor_state ||
       host->editor_state->selection_revision!=revision)
      memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
   if (GTK_IS_WIDGET(audio_canvas)) gtk_widget_queue_draw(audio_canvas);
}
static void remote_host_park_draft(void) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !audio_document) return;
   /* The document stays in this editor; the serialized draft is kept
    * separately for revision conflict recovery, without pointer transfer. */
   if (audio_dirty) {
      char *snapshot=rr_audio_route_document_format(audio_document);
      if (!snapshot) return; /* Never transfer an unexportable dirty model. */
      g_free(host->draft);
      host->draft=snapshot;
      host->draft_revision=audio_revision;
      host->draft_page=audio_active_page;
      remote_host_tab_dirty_update(host,TRUE);
   }
   host->document_revision=audio_revision;
}
static void remote_host_restore_draft(gint64 revision) {
   remote_host_tab_t *host=remote_host_active_session();
   if (!host || !host->draft || !audio_document) return;
   if (host->draft_revision!=revision) {
      if (GTK_IS_WIDGET(remote_draft_recovery_button))
         gtk_widget_set_sensitive(remote_draft_recovery_button,TRUE);
      audio_status_set("Host graph revision changed while this tab was inactive. "
                       "Parked draft retained; it was NOT applied over the newer graph.");
      return;
   }
   /* Rebuild from the immutable draft snapshot, not a graph pointer
    * borrowed from whichever tab happened to be active. */
   rr_audio_route_document_t *restored=g_new0(rr_audio_route_document_t,1);
   char error[256]={0};
   if (!rr_audio_route_document_parse(host->draft,restored,error,sizeof(error))) {
      audio_status_set(error[0]?error:"Parked graph draft failed validation.");
      g_free(restored);
      return;
   }
   g_clear_pointer(&audio_document,g_free);
   audio_document=restored;
   audio_dirty=TRUE;
   audio_active_page=host->draft_page ? host->draft_page : 1;
   audio_page_fill(audio_active_page);
   audio_add_controls_update();
   audio_history_refresh();
   audio_size_canvas();
   audio_status_set("Restored this host's staged graph draft and undo timeline; no server changes applied.");
   if (GTK_IS_WIDGET(remote_draft_recovery_button))
      gtk_widget_set_sensitive(remote_draft_recovery_button,FALSE);
   g_clear_pointer(&host->draft,g_free);
   remote_host_tab_dirty_update(host,TRUE);
}

/* Host-page tabs are navigation handles for the authoritative server
 * selector. A host edit never gets copied into a second global editor.
 * Switching while a draft is dirty retains the existing APPLY/discard gate. */
static void remote_host_tabs_sync(void) {
   if (!GTK_IS_NOTEBOOK(remote_host_notebook) || !GTK_IS_COMBO_BOX(server_entry))
      return;
   const char *profile=selected();
   if (!*profile || (!remote_host_opening && !remote_host_tabs)) return;
   const char *owner=routing_mesh_owner();
   const char *id=gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry));
   if (!id || !*id) return;
   if (!remote_host_tabs) {
      if (!remote_host_opening) return;
      remote_host_tabs=g_ptr_array_new_with_free_func(g_free);
   }
   for(guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
      const gboolean same_route = !strcmp(host->profile, profile) &&
                                  !g_strcmp0(host->owner, owner);
      /* Use the signed UUID for mesh hosts, and the pinned/verified node
       * name for direct transports without a mesh owner. Display labels
       * never establish identity. */
      const char *direct_name = (!owner || !*owner) ?
         get_server_property(profile, "server.node-name") : NULL;
      const char *existing_name = !host->owner[0] ?
         get_server_property(host->profile, "server.node-name") : NULL;
      const gboolean same_direct = direct_name && *direct_name &&
         existing_name && *existing_name && !strcmp(direct_name, existing_name);
      const gboolean same_server = (owner && *owner && host->owner[0] &&
         !g_strcmp0(host->owner, owner)) || same_direct;
      if (same_route || same_server) {
         if (same_server && !same_route) {
            const guint changed = g_signal_lookup("changed", GTK_TYPE_COMBO_BOX);
            g_signal_handlers_block_matched(server_entry, G_SIGNAL_MATCH_ID,
                                            changed, 0, NULL, NULL, NULL);
            const gboolean restored = gtk_combo_box_set_active_id(
                GTK_COMBO_BOX(server_entry), host->selector_id);
            g_signal_handlers_unblock_matched(server_entry, G_SIGNAL_MATCH_ID,
                                              changed, 0, NULL, NULL, NULL);
            if (!restored) {
               /* The old transport disappeared. Reuse the editor on the
                * authenticated alternate route, validating its revision
                * on the next GET before permitting an APPLY. */
               g_strlcpy(host->profile, profile, sizeof(host->profile));
               g_strlcpy(host->selector_id, id, sizeof(host->selector_id));
            }
         } else {
            g_strlcpy(host->selector_id, id, sizeof(host->selector_id));
         }
         remote_host_editor_activate(host);
         if (!remote_host_switching) {
            gtk_notebook_set_current_page(remote_host_notebook,
                gtk_notebook_page_num(remote_host_notebook, host->page));
         }
         return;
      }
   }
   if (!remote_host_opening) return;
   remote_host_tab_t *host=g_new0(remote_host_tab_t,1);
   host->editor_state=g_new0(graph_editor_state_t,1);
   host->editor_state->active_page=1;
   host->editor_state->zoom=1.;
   host->editor_state->drag_node=-1;
   host->editor_state->drag_source=-1;
   host->editor_state->drag_target=-1;
   g_strlcpy(host->profile,profile,sizeof(host->profile));
   g_strlcpy(host->owner,owner?owner:"",sizeof(host->owner));
   g_strlcpy(host->selector_id,id,sizeof(host->selector_id));
   host->page=gtk_box_new(GTK_ORIENTATION_VERTICAL,1);
   gtk_widget_set_size_request(host->page,1,1);
   remote_host_editor_build(host);
   const char *node=get_server_property(profile,"server.node-name");
   const char *friendly=node && *node?node:profile;
   if (owner && *owner && routing_mesh_nodes) {
      for (guint i=0;i<routing_mesh_nodes->len;i++) {
         const routing_mesh_node_t *mesh=g_ptr_array_index(routing_mesh_nodes,i);
         if (!strcmp(mesh->profile,profile) && !strcmp(mesh->owner,owner)) {
            friendly=mesh->label;
            break;
         }
      }
   }
   char *title=g_strdup(friendly);
   GtkWidget *tab=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
   host->tab_widget=tab;
   host->display_title=g_strdup(title);
   GtkWidget *label=gtk_label_new(title);
   host->tab_label=label;
   GtkWidget *close=gtk_button_new_from_icon_name("window-close",GTK_ICON_SIZE_MENU);
   gtk_button_set_relief(GTK_BUTTON(close),GTK_RELIEF_NONE);
   gtk_widget_set_focus_on_click(close,FALSE);
   gtk_widget_set_tooltip_text(close,"Close this Remote tab");
   gtk_widget_set_tooltip_text(tab,profile);
   gtk_box_pack_start(GTK_BOX(tab),label,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(tab),close,FALSE,FALSE,0);
   g_signal_connect(close,"clicked",G_CALLBACK(remote_host_tab_close_clicked),host);
   gtk_notebook_append_page(remote_host_notebook,host->page,tab);
   gtk_notebook_set_tab_reorderable(remote_host_notebook,host->page,TRUE);
   gtk_widget_show_all(host->page);
   gtk_widget_show_all(tab);
   rr_gtk_routing_focus_attach(host->page,
      g_object_get_data(G_OBJECT(host->page),"rr-focus-toolbar"),host->canvas);
   g_ptr_array_add(remote_host_tabs,host);
   g_free(title);
   remote_host_editor_activate(host);
   if(!remote_host_switching)
      gtk_notebook_set_current_page(remote_host_notebook,
                                  gtk_notebook_page_num(remote_host_notebook,host->page));
}
static void remote_host_tab_switched(GtkNotebook *notebook,GtkWidget *page,
                                    guint index,gpointer user) {
   (void)index;(void)user;
   if(remote_host_switching || !GTK_IS_COMBO_BOX(server_entry) || !remote_host_tabs)
      return;
   remote_host_tab_t *host=NULL;
   for(guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *entry=g_ptr_array_index(remote_host_tabs,i);
      if (entry->page==page) {
         host=entry;
         break;
      }
   }
   if(!host) return;
   const char *current=gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry));
   if(!g_strcmp0(current,host->selector_id)) {
      remote_host_editor_activate(host);
      return;
   }
   const gint previous=gtk_notebook_page_num(notebook,
      remote_host_tabs->len?((remote_host_tab_t *)g_ptr_array_index(remote_host_tabs,0))->page:NULL);
   /* Preserve current host position when staged edits reject a switch. */
   gint restore=previous;
   for(guint i=0;i<remote_host_tabs->len;i++) {
      remote_host_tab_t *entry=g_ptr_array_index(remote_host_tabs,i);
      if(!g_strcmp0(current,entry->selector_id)) {
         restore=gtk_notebook_page_num(notebook,entry->page);
         break;
      }
   }
   remote_host_switching=TRUE;
   gboolean changed=gtk_combo_box_set_active_id(GTK_COMBO_BOX(server_entry),
                                                 host->selector_id);
   if(!changed || g_strcmp0(gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry)),
                            host->selector_id)) {
      if(restore>=0) gtk_notebook_set_current_page(notebook,restore);
      if(!changed)
         audio_status_set("Remote host is unavailable; reconnect before opening its graph.");
   }
   remote_host_switching=FALSE;
   if(changed && !g_strcmp0(gtk_combo_box_get_active_id(GTK_COMBO_BOX(server_entry)),
                            host->selector_id))
      remote_host_editor_activate(host);
}
/* The Remote… notebook action button anchors an in-window host chooser.
 * Do not create a separate launcher tab or detached GtkDialog. */
static GtkWidget *remote_host_open_popover;
static void remote_host_open_closed(GtkWidget *widget, gpointer unused) {
   (void)widget; (void)unused;
   routing_visible_chooser=NULL;
   routing_discovery_hint=NULL;
   remote_host_open_popover=NULL;
   if (routing_discovery_timeout) {
      g_source_remove(routing_discovery_timeout);
      routing_discovery_timeout=0;
   }
   if (routing_discovery_pending)
      g_hash_table_remove_all(routing_discovery_pending);
}
static void remote_host_open_action(GtkButton *button,gpointer user) {
   (void)button;
   const gboolean manage=GPOINTER_TO_INT(user);
   gchar *id=NULL;
   if (!manage && GTK_IS_COMBO_BOX(routing_visible_chooser))
      id=g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(routing_visible_chooser)));
   if (GTK_IS_WIDGET(remote_host_open_popover))
      gtk_widget_destroy(remote_host_open_popover);
   if (manage) {
      gtk_show_server_chooser();
   } else if (id && *id && GTK_IS_COMBO_BOX_TEXT(server_entry)) {
      server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
      remote_host_opening=TRUE;
      gboolean ok=gtk_combo_box_set_active_id(GTK_COMBO_BOX(server_entry),id);
      if (ok) {
         remote_host_tabs_sync();
         /* Selecting the same profile/owner does not emit changed. A new
          * Remote tab still needs an authenticated GET, independent of its
          * canvas map timing. */
         if (!audio_loaded && !audio_fetch_timer && selected()[0])
            audio_fetch(NULL,NULL);
      }
      remote_host_opening=FALSE;
      if (!ok)
         audio_status_set("Remote host unavailable; connect and authenticate before opening its routing graph.");
   }
   g_free(id);
}
static void remote_host_add_clicked(GtkButton *button,gpointer user) {
   (void)button;(void)user;
   if (GTK_IS_WIDGET(remote_host_open_popover)) {
      gtk_popover_popup(GTK_POPOVER(remote_host_open_popover));
      return;
   }
   if (!GTK_IS_NOTEBOOK(remote_host_notebook) || !GTK_IS_WIDGET(remote_host_launcher))
      return;
   /* The launcher is the notebook's Remote… action button. Older layouts
    * used a dedicated launcher page; support either without floating dialogs. */
   GtkWidget *anchor=GTK_IS_BUTTON(remote_host_launcher) ?
      remote_host_launcher :
      gtk_notebook_get_tab_label(remote_host_notebook,remote_host_launcher);
   if (!GTK_IS_WIDGET(anchor)) anchor=remote_host_launcher;
   GtkWidget *popover=gtk_popover_new(anchor);
   remote_host_open_popover=popover;
   gtk_popover_set_modal(GTK_POPOVER(popover),TRUE);
   g_signal_connect(popover,"destroy",G_CALLBACK(remote_host_open_closed),NULL);
   GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
   gtk_container_set_border_width(GTK_CONTAINER(box),12);
   GtkWidget *heading=gtk_label_new(NULL);
   gtk_label_set_markup(GTK_LABEL(heading),"<b>Open Remote Host</b>");
   gtk_widget_set_halign(heading,GTK_ALIGN_START);
   gtk_box_pack_start(GTK_BOX(box),heading,FALSE,FALSE,0);
   GtkWidget *chooser=gtk_server_routing_server_selector();
   routing_visible_chooser=chooser;
   gtk_widget_set_size_request(chooser,290,-1);
   gtk_box_pack_start(GTK_BOX(box),chooser,FALSE,FALSE,0);
   GtkWidget *hint=gtk_label_new(
      "Choose an authenticated server to open its Remote tab. "
      "Use Manage Connections to add or connect to a new host first.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(hint),42);
   gtk_widget_set_halign(hint,GTK_ALIGN_START);
   routing_discovery_hint=hint;
   gtk_box_pack_start(GTK_BOX(box),hint,FALSE,FALSE,0);
   GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   GtkWidget *manage=gtk_button_new_with_label("Manage Connections…");
   GtkWidget *open=gtk_button_new_with_label("Open");
   gtk_widget_set_hexpand(manage,TRUE);
   gtk_widget_set_halign(open,GTK_ALIGN_END);
   g_signal_connect(manage,"clicked",G_CALLBACK(remote_host_open_action),GINT_TO_POINTER(1));
   g_signal_connect(open,"clicked",G_CALLBACK(remote_host_open_action),GINT_TO_POINTER(0));
   gtk_box_pack_start(GTK_BOX(actions),manage,TRUE,TRUE,0);
   gtk_box_pack_end(GTK_BOX(actions),open,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(box),actions,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(popover),box);
   /* Start enumeration before presenting the selector, rather than
    * rebuilding its popup after the user opens it. */
   server_selector_request_mesh();
   if (routing_discovery_pending && g_hash_table_size(routing_discovery_pending)) {
      gtk_label_set_text(GTK_LABEL(hint),"Discovering connected mesh hosts…");
      gtk_widget_set_sensitive(chooser,FALSE);
      routing_discovery_timeout=g_timeout_add_seconds(5,routing_visible_chooser_timeout,NULL);
   } else {
      routing_visible_chooser_ready();
   }
   gtk_widget_show_all(popover);
   gtk_popover_popup(GTK_POPOVER(popover));
}
/* Each host owns its GTK graph surface. The routing backend still has a
 * single active controller, rebound to the selected tab on activation.
 * Crucially, no GtkWidget is moved out of any other tab. */
static void remote_host_editor_activate(remote_host_tab_t *h) {
   if (!h || !GTK_IS_WIDGET(h->canvas)) return;
   graph_editor_active=h->editor_state;
   audio_canvas=h->canvas;
   audio_scroller=h->scroller;
   server_view_stack=h->view_stack;
   audio_status=h->status_label;
   audio_revision_label=h->revision_label;
   audio_pages_combo=h->pages_combo;
   audio_zoom_slider=h->zoom_slider;
   audio_add_button=h->add_button;
   audio_add_page_button=h->pages_button;
   audio_save_button=h->save_button;
   audio_lock_label=h->lock_label;
   audio_lock_button=h->lock_button;
   remote_draft_recovery_button=h->recovery_button;
   audio_history_undo_button=h->history_undo;
   audio_history_redo_button=h->history_redo;
   audio_lock_mine=h->lock_mine;
   audio_lock_held=h->lock_held;
   g_strlcpy(audio_lock_holder,h->lock_holder,sizeof(audio_lock_holder));
   audio_lock_refresh_ui();
}
/* Action callbacks bind to their originating Remote session, rather than
 * silently acting on whichever server the global selector currently names.
 * This transitional dispatch will disappear when callbacks use GraphEditor. */
typedef enum {
   REMOTE_ACTION_REFRESH,
   REMOTE_ACTION_AUTO_LAYOUT,
   REMOTE_ACTION_FIND,
   REMOTE_ACTION_SPLICES,
   REMOTE_ACTION_EXPORT_GRAPH,
   REMOTE_ACTION_IMPORT_GRAPH,
   REMOTE_ACTION_SETUP,
   REMOTE_ACTION_ADVANCED,
   REMOTE_ACTION_ADD,
   REMOTE_ACTION_APPLY,
   REMOTE_ACTION_LOCK,
   REMOTE_ACTION_RECOVER,
   REMOTE_ACTION_SDR_SCAN,
   REMOTE_ACTION_PLUGIN_RESCAN,
   REMOTE_ACTION_SDR_STATUS,
   REMOTE_ACTION_VIEW_CHANGE,
   REMOTE_ACTION_PAGE_CHANGE,
   REMOTE_ACTION_PAGE_ADD,
   REMOTE_ACTION_HISTORY_SHOW
} remote_action_t;

typedef struct {
   remote_host_tab_t *host;
   remote_action_t action;
} remote_action_binding_t;

static void remote_host_action(GtkWidget *widget, gpointer data) {
   const remote_action_binding_t *binding=data;
   remote_host_tab_t *h=binding->host;
   if (!h || h->canvas!=audio_canvas ||
       g_strcmp0(h->profile,audio_profile) ||
       g_strcmp0(h->owner,audio_owner)) return;
   switch (binding->action) {
   case REMOTE_ACTION_REFRESH: audio_fetch(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_AUTO_LAYOUT: audio_auto_layout(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_FIND: server_find_block_clicked(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_SPLICES: audio_splices_clicked(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_EXPORT_GRAPH: audio_export_graph(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_IMPORT_GRAPH: audio_import_graph(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_SETUP: audio_setup_wizard(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_ADVANCED: advanced_graph_open(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_ADD:
      if (audio_lock_request_for_edit()) audio_add_button_clicked(GTK_BUTTON(widget),NULL);
      break;
   case REMOTE_ACTION_APPLY: audio_save(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_LOCK: audio_lock_clicked(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_RECOVER: remote_host_recovery_clicked(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_SDR_SCAN: audio_sdr_rescan(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_PLUGIN_RESCAN:
      if(routing_admin_command_event_owner(audio_status,h->profile,h->owner,
            "block-plugins-rescan","",NULL,NULL))
         audio_status_set("Requesting server plugin inventory rescan…");
      break;
   case REMOTE_ACTION_SDR_STATUS: audio_sdr_status_request(GTK_BUTTON(widget),NULL); break;
   case REMOTE_ACTION_VIEW_CHANGE: server_view_changed(GTK_COMBO_BOX(widget),NULL); break;
   case REMOTE_ACTION_PAGE_CHANGE: audio_page_changed(GTK_COMBO_BOX(widget),NULL); break;
   case REMOTE_ACTION_PAGE_ADD: audio_page_edit(GTK_BUTTON(widget),GINT_TO_POINTER(1)); break;
   case REMOTE_ACTION_HISTORY_SHOW: audio_history_show(GTK_BUTTON(widget),NULL); break;
   }
}
static void remote_host_action_binding_free(gpointer data,GClosure *closure) {
   (void)closure;
   g_free(data);
}
static void remote_host_action_connect(GtkWidget *widget,const char *signal,
                                       remote_host_tab_t *host,remote_action_t action) {
   remote_action_binding_t *binding=g_new(remote_action_binding_t,1);
   binding->host=host;
   binding->action=action;
   g_signal_connect_data(widget,signal,G_CALLBACK(remote_host_action),binding,
                         remote_host_action_binding_free,0);
}

/* Shared zoom controls retain their direction argument. Resolve ownership
 * from the emitting widget, never from the mutable server selector. */
static remote_host_tab_t *remote_host_control_owner(GtkWidget *widget) {
   if (!remote_host_tabs) return NULL;
   for (GtkWidget *p=widget;p;p=gtk_widget_get_parent(p)) {
      for (guint i=0;i<remote_host_tabs->len;i++) {
         remote_host_tab_t *h=g_ptr_array_index(remote_host_tabs,i);
         if (p==h->page) return h;
      }
   }
   return NULL;
}
static gboolean remote_host_control_active(GtkWidget *widget) {
   remote_host_tab_t *h=remote_host_control_owner(widget);
   /* The active editor instance is authoritative.  The hidden transport
    * selector can lag tab activation and must not disable zoom controls. */
   return h && h->canvas==audio_canvas &&
       h->editor_state==graph_editor_active;
}
static void remote_host_history_clicked(GtkButton *button,gpointer user) {
   remote_host_tab_t *h=user;
   if (!h || !remote_host_control_active(GTK_WIDGET(button))) return;
   audio_history_clicked(button,NULL);
}
/* The zoom bar creates its own button/popup hierarchy. Unlike graph
 * toolbar actions, these callbacks must not require the originating
 * control to be a descendant of the Remote notebook page. The active
 * editor already owns the bound slider, canvas and zoom state. */
static void remote_host_zoom_step(GtkButton *button,gpointer direction) {
   if (!GTK_IS_RANGE(audio_zoom_slider) || !GTK_IS_WIDGET(audio_canvas))
      return;
   audio_zoom_step(button,direction);
}
static void remote_host_zoom_reset(GtkButton *button,gpointer user) {
   if (!GTK_IS_RANGE(audio_zoom_slider) || !GTK_IS_WIDGET(audio_canvas))
      return;
   audio_zoom_reset(button,user);
}
static void remote_host_zoom_changed(GtkRange *range,gpointer user) {
   if (range != GTK_RANGE(audio_zoom_slider)) return;
   audio_zoom_changed(range,user);
}

static void remote_host_editor_build(remote_host_tab_t *h) {
   GtkWidget *page=h->page;
   /* Local and every Remote host own separate GTK widgets, with the same
    * compact wrapping toolbar, size rules and control order. */
   gtk_style_context_add_class(gtk_widget_get_style_context(page),"rr-routing-page");
   GtkWidget *toolbar=rr_gtk_graph_toolbar_new();
   GtkWidget *folder=gtk_menu_button_new();
   gtk_button_set_image(GTK_BUTTON(folder),rr_icon_new("folder-open"));
   gtk_widget_set_tooltip_text(folder,"Import/export graph files or recover a parked draft");
   GtkWidget *files_popover=gtk_popover_new(folder);
   GtkWidget *files_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
   gtk_container_set_border_width(GTK_CONTAINER(files_box),8);
   GtkWidget *export_graph=gtk_button_new_with_label("Export Graph to File…");
   GtkWidget *import_graph=gtk_button_new_with_label("Import Graph from File…");
   GtkWidget *recover=gtk_button_new_with_label("Recover Draft…");
   gtk_widget_set_tooltip_text(recover,"Export or discard a retained server revision-conflict draft");
   gtk_widget_set_sensitive(recover,FALSE);
   remote_host_action_connect(export_graph,"clicked",h,REMOTE_ACTION_EXPORT_GRAPH);
   remote_host_action_connect(import_graph,"clicked",h,REMOTE_ACTION_IMPORT_GRAPH);
   remote_host_action_connect(recover,"clicked",h,REMOTE_ACTION_RECOVER);
   gtk_box_pack_start(GTK_BOX(files_box),export_graph,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(files_box),import_graph,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(files_box),recover,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(files_popover),files_box);
   gtk_widget_show_all(files_box);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(folder),files_popover);

   GtkWidget *splices=gtk_button_new_with_label("Splices");
   gtk_widget_set_tooltip_text(splices,"Review and copy block IDs and explicit graph connections");
   remote_host_action_connect(splices,"clicked",h,REMOTE_ACTION_SPLICES);
   GtkWidget *auto_layout=gtk_button_new_with_label("AUTO");
   gtk_widget_set_tooltip_text(auto_layout,"Arrange blocks by wire topology");
   remote_host_action_connect(auto_layout,"clicked",h,REMOTE_ACTION_AUTO_LAYOUT);

   /* Local uses one settings gear rather than a row of advanced buttons. */
   GtkWidget *settings=gtk_menu_button_new();
   gtk_button_set_image(GTK_BUTTON(settings),
      gtk_image_new_from_icon_name("preferences-system-symbolic",GTK_ICON_SIZE_BUTTON));
   gtk_widget_set_tooltip_text(settings,"Remote graph settings and operations");
   GtkWidget *settings_popover=gtk_popover_new(settings);
   GtkWidget *settings_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
   gtk_container_set_border_width(GTK_CONTAINER(settings_box),8);
   GtkWidget *advanced=gtk_button_new_with_label("Advanced…");
   GtkWidget *apply=gtk_button_new_with_label("APPLY");
   gtk_widget_set_tooltip_text(apply,
      "Confirm and save the complete staged server graph, including sound-device changes.");
   GtkWidget *scan=gtk_button_new_with_label("Rescan SDR Devices");
   GtkWidget *sdr_status=gtk_button_new_with_label("SDR Status");
   GtkWidget *plugin_scan=gtk_button_new_with_label("Rescan Plugins (Server)");
   gtk_widget_set_tooltip_text(plugin_scan,
      "Ask this server to rescan installed native routing plug-ins. "
      "Requires owner privilege; running DSP is not reloaded.");
   GtkWidget *copy_svg=gtk_button_new_with_label("Copy Schematic SVG");
   GtkWidget *export_svg=gtk_button_new_with_label("Export Schematic SVG…");
   gtk_widget_set_sensitive(apply,FALSE);
   remote_host_action_connect(advanced,"clicked",h,REMOTE_ACTION_ADVANCED);
   remote_host_action_connect(apply,"clicked",h,REMOTE_ACTION_APPLY);
   remote_host_action_connect(scan,"clicked",h,REMOTE_ACTION_SDR_SCAN);
   remote_host_action_connect(sdr_status,"clicked",h,REMOTE_ACTION_SDR_STATUS);
   remote_host_action_connect(plugin_scan,"clicked",h,REMOTE_ACTION_PLUGIN_RESCAN);
   gtk_box_pack_start(GTK_BOX(settings_box),advanced,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(settings_box),scan,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(settings_box),sdr_status,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(settings_box),plugin_scan,FALSE,FALSE,0);
   g_signal_connect(copy_svg,"clicked",G_CALLBACK(server_schematic_copy_inline),NULL);
   g_signal_connect(export_svg,"clicked",G_CALLBACK(server_schematic_export_inline),NULL);
   gtk_box_pack_start(GTK_BOX(settings_box),copy_svg,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(settings_box),export_svg,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(settings_popover),settings_box);
   gtk_widget_show_all(settings_box);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(settings),settings_popover);

   GtkWidget *lock=rr_icon_button("lock-keyhole-open");
   gtk_widget_set_tooltip_text(lock,"Server graph editing lease; ownership shown on hover");
   remote_host_action_connect(lock,"clicked",h,REMOTE_ACTION_LOCK);
   GtkWidget *add=gtk_button_new_with_label("Add");
   gtk_widget_set_tooltip_text(add,"Add a graph block; requests an edit lease on first modification");
   gtk_widget_set_sensitive(add,FALSE);
   remote_host_action_connect(add,"clicked",h,REMOTE_ACTION_ADD);
   GtkWidget *find=gtk_button_new_with_label("Find Block");
   gtk_widget_set_tooltip_text(find,"Browse blocks on this page or all pages; double-click to zoom and select");
   remote_host_action_connect(find,"clicked",h,REMOTE_ACTION_FIND);
   GtkWidget *photo=rr_gtk_graph_photo_button_new(audio_graph_photo);
   GtkWidget *refresh=rr_icon_button("rotate-cw");
   gtk_widget_set_tooltip_text(refresh,"Reload the authoritative server graph");
   remote_host_action_connect(refresh,"clicked",h,REMOTE_ACTION_REFRESH);

   GtkWidget *view=gtk_combo_box_text_new();
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view),"Patchbay");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view),"Rackbay");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view),"Schematic");
   /* Per-host Schematic already runs inside the active remote tab. */
   gtk_combo_box_set_active(GTK_COMBO_BOX(view),server_rackbay_view?1:0);
   gtk_widget_set_tooltip_text(view,"Three views of the same remote graph");
   remote_host_action_connect(view,"changed",h,REMOTE_ACTION_VIEW_CHANGE);
   GtkWidget *pages=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(pages),"1","Page 1");
   gtk_combo_box_set_active(GTK_COMBO_BOX(pages),0);
   gtk_widget_set_tooltip_text(pages,"Remote graph page");
   remote_host_action_connect(pages,"changed",h,REMOTE_ACTION_PAGE_CHANGE);

   /* Match Local: files, splices, AUTO, settings, history, Add, Find,
    * Refresh, view, page selector. Remote adds only the lease icon. */
   GtkWidget *history_button=rr_icon_button("timeline");
   gtk_widget_set_tooltip_text(history_button,"Browse remote graph history");
   remote_host_action_connect(history_button,"clicked",h,REMOTE_ACTION_HISTORY_SHOW);
   rr_gtk_graph_toolbar_items_t items={
      .files=folder,.splices=splices,.auto_layout=auto_layout,
      .settings=settings,.apply=apply,.lock=lock,.history=history_button,
      .add=add,.find=find,.photo=photo,.refresh=refresh,.view=view,
      .pages=pages,.page_menu=NULL,
      .undo_clicked=G_CALLBACK(remote_host_history_clicked),
      .redo_clicked=G_CALLBACK(remote_host_history_clicked),
      .history_data=h
   };
   rrui_gtk_patch_history_controls_t history=
      rr_gtk_graph_toolbar_compose(toolbar,&items);
   gtk_box_pack_start(GTK_BOX(page),toolbar,FALSE,FALSE,0);

   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_ALWAYS,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_hexpand(scroll,TRUE);
   gtk_widget_set_vexpand(scroll,TRUE);
   g_signal_connect(scroll,"size-allocate",G_CALLBACK(audio_scroller_resized),NULL);
   GtkWidget *canvas=gtk_drawing_area_new();
   g_object_set_data(G_OBJECT(photo), "rr-graph-photo-canvas", canvas);
   g_object_set_data(G_OBJECT(canvas), "rr-find-view-selector", view);
   gtk_widget_set_can_focus(canvas,TRUE);
   gtk_widget_set_has_tooltip(canvas,TRUE);
   gtk_widget_add_events(canvas,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|
      GDK_POINTER_MOTION_MASK|GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK|GDK_TOUCH_MASK);
   GtkGesture *press=gtk_gesture_long_press_new(canvas);
   gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(press),TRUE);
   g_signal_connect(press,"pressed",G_CALLBACK(audio_canvas_long_press),NULL);
   g_object_set_data_full(G_OBJECT(canvas),"rr-long-press",press,g_object_unref);
   gtk_container_add(GTK_CONTAINER(scroll),canvas);
   GtkWidget *stack=gtk_stack_new();
   gtk_widget_set_hexpand(stack,TRUE);
   gtk_widget_set_vexpand(stack,TRUE);
   gtk_stack_add_named(GTK_STACK(stack),scroll,"graph");
   GtkWidget *overlay=gtk_overlay_new();
   g_object_set_data(G_OBJECT(overlay), "rr-patchbay-mdi-overlay", GINT_TO_POINTER(1));
   gtk_widget_set_hexpand(overlay,TRUE);
   gtk_widget_set_vexpand(overlay,TRUE);
   gtk_container_add(GTK_CONTAINER(overlay),stack);
   GtkWidget *clock_host=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
   gtk_widget_set_halign(clock_host,GTK_ALIGN_END);
   gtk_widget_set_valign(clock_host,GTK_ALIGN_END);
   gtk_widget_set_margin_end(clock_host,8);
   gtk_widget_set_margin_bottom(clock_host,6);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay),clock_host);
   g_object_set_data(G_OBJECT(page),"rr-routing-clock-host",clock_host);
   gtk_box_pack_start(GTK_BOX(page),overlay,TRUE,TRUE,0);
   g_signal_connect(canvas,"scroll-event",G_CALLBACK(audio_canvas_scroll),NULL);
   g_signal_connect(canvas,"key-press-event",G_CALLBACK(audio_canvas_key),NULL);
   g_signal_connect(canvas,"draw",G_CALLBACK(audio_draw),NULL);
   g_signal_connect(canvas,"query-tooltip",G_CALLBACK(audio_canvas_tooltip),NULL);
   g_signal_connect(canvas,"button-press-event",G_CALLBACK(audio_canvas_press),NULL);
   g_signal_connect(canvas,"motion-notify-event",G_CALLBACK(audio_canvas_motion),NULL);
   g_signal_connect(canvas,"button-release-event",G_CALLBACK(audio_canvas_release),NULL);

   GtkWidget *footer=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
   GtkWidget *status=gtk_label_new("Loading server graph…");
   GtkWidget *lock_label=gtk_label_new("Graph: read-only");
   GtkWidget *revision=gtk_label_new("Revision: —");
   gtk_label_set_ellipsize(GTK_LABEL(status),PANGO_ELLIPSIZE_END);
   gtk_label_set_xalign(GTK_LABEL(status),0.);
   gtk_widget_set_hexpand(status,TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(lock_label),58);
   gtk_label_set_ellipsize(GTK_LABEL(lock_label),PANGO_ELLIPSIZE_END);
   gtk_box_pack_start(GTK_BOX(footer),status,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(footer),lock_label,FALSE,FALSE,4);
   gtk_box_pack_start(GTK_BOX(footer),revision,FALSE,FALSE,4);
   rrui_gtk_patch_zoom_bar_t zoom=rrui_gtk_patch_zoom_bar_new(
      1.,G_CALLBACK(remote_host_zoom_step),G_CALLBACK(remote_host_zoom_reset),
      G_CALLBACK(remote_host_zoom_changed),NULL);
   gtk_box_pack_start(GTK_BOX(footer),zoom.bar,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(footer),rr_gtk_routing_focus_zoom_button(page),FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(page),footer,FALSE,FALSE,0);
   h->canvas=canvas;
   h->scroller=scroll;
   h->view_stack=stack;
   h->status_label=status;
   h->revision_label=revision;
   h->pages_combo=pages;
   h->zoom_slider=zoom.slider;
   h->add_button=add;
   h->save_button=apply;
   h->lock_button=lock;
   h->lock_label=lock_label;
   h->recovery_button=recover;
   h->pages_button=NULL;
   h->history_undo=history.undo;
   h->history_redo=history.redo;
   g_object_set_data(G_OBJECT(page),"rr-focus-toolbar",toolbar);
   g_object_set_data(G_OBJECT(page),"rr-focus-canvas",canvas);
   g_object_set_data(G_OBJECT(page),"rr-routing-show-extension",
                     (gpointer)&server_show_extension);
   g_signal_connect(page,"map",G_CALLBACK(audio_page_mapped),h);
   g_signal_connect(page,"unmap",G_CALLBACK(audio_page_unmapped),h);
}
static void remote_host_tabs_attach(GtkWidget *parent) {
   (void)parent;
   /* Parent notebook is registered after the Local/Remote pages exist. */
}
void gtk_server_routing_bind_host_tabs(GtkNotebook *tabs,GtkWidget *launcher_page) {
   remote_host_notebook=tabs;
   remote_host_launcher=launcher_page;
   if (!tabs) return;
   g_signal_connect(tabs,"switch-page",G_CALLBACK(remote_host_tab_switched),NULL);
}
gboolean gtk_server_routing_is_host_page(GtkWidget *page) {
   if (!page || !remote_host_tabs) return FALSE;
   for(guint i=0;i<remote_host_tabs->len;i++)
      if(((remote_host_tab_t *)g_ptr_array_index(remote_host_tabs,i))->page==page)
         return TRUE;
   return FALSE;
}
void gtk_server_routing_open_dialog(void) {
   remote_host_add_clicked(NULL,NULL);
}
static void server_changed(GtkComboBox *combo, gpointer user) {
   (void)user;
   if (!server_selector_refreshing) {
      server_selector_manual = TRUE;
   }
   const char *next_profile = selected();
   const char *next_owner = routing_mesh_owner();
   if (*audio_pending_kind && (g_strcmp0(next_profile,audio_profile) ||
                               g_strcmp0(next_owner,audio_owner))) {
      /* The response belongs to the still-active graph controller. Switching
       * before it finishes would orphan the revision acknowledgement. */
      const char *restore = audio_profile;
      if (*audio_owner && routing_mesh_nodes) {
         for (guint i=0;i<routing_mesh_nodes->len;i++) {
            const routing_mesh_node_t *node=g_ptr_array_index(routing_mesh_nodes,i);
            if (!strcmp(node->owner,audio_owner) &&
                !strcmp(node->profile,audio_profile)) {
               restore=node->selector_id;
               break;
            }
         }
      }
      g_signal_handler_block(combo,server_changed_handler);
      (void)gtk_combo_box_set_active_id(combo,restore);
      g_signal_handler_unblock(combo,server_changed_handler);
      audio_status_set("A graph operation is awaiting server acknowledgement; "
                       "finish it before switching Remote tabs.");
      return;
   }
   if (audio_dirty && audio_loaded && !remote_host_active_session() &&
       (g_strcmp0(next_profile, audio_profile) ||
        g_strcmp0(next_owner, audio_owner))) {
      rrui_confirm_spec_t prompt = {
         .title = "Discard staged server routing?",
         .summary = "Changing the mesh target discards unapplied graph changes.",
         .impact = "Your staged cables and block positions will be lost.",
         .target = audio_view_identity(),
         .required_role = "owner or superadmin",
         .confirmation = "DISCARD",
         .severity = RRUI_CONFIRM_PRIVILEGED
      };
      if (!rr_gtk_confirm_operation(NULL, &prompt)) {
         const char *restore = audio_profile;
         if (*audio_owner && routing_mesh_nodes) {
            for (guint i = 0; i < routing_mesh_nodes->len; i++) {
               const routing_mesh_node_t *node =
                  g_ptr_array_index(routing_mesh_nodes, i);
               if (!strcmp(node->owner, audio_owner) &&
                   !strcmp(node->profile, audio_profile)) {
                  restore = node->selector_id;
                  break;
               }
            }
         }
         g_signal_handler_block(combo, server_changed_handler);
         (void)gtk_combo_box_set_active_id(combo, restore);
         g_signal_handler_unblock(combo, server_changed_handler);
         return;
      }
   }
   if (*audio_profile) server_marks_save();
   /* Switching away is NOT closing a host editor: its lease stays owned
    * and is renewed by the per-host heartbeat. */
   if (GTK_IS_WIDGET(remote_draft_recovery_button))
      gtk_widget_set_sensitive(remote_draft_recovery_button,FALSE);
   /* Placement belongs to the outgoing canvas. Cancel it while its state
    * is still active, before binding any destination editor. */
   if (audio_place_active)
      rr_gtk_block_placement_end(&audio_place,TRUE);
   remote_host_save_view();
   remote_host_save_selection();
   /* Capture the outgoing editor's final undo snapshot. */
   remote_host_park_history();
   remote_host_park_draft();
   /* Rebind the visible GTK pointers AFTER parking the old host, but
    * BEFORE clearing page controls and setting the loading status. A tab
    * switch must never reset the outgoing tab's controls or viewport. */
   if (remote_host_tabs) {
      for (guint i=0;i<remote_host_tabs->len;i++) {
         remote_host_tab_t *next=g_ptr_array_index(remote_host_tabs,i);
         if (!g_strcmp0(next->profile,next_profile) &&
             !g_strcmp0(next->owner,next_owner)) {
            remote_host_editor_activate(next);
            break;
         }
      }
   }
   audio_lock_mine=FALSE;
   audio_lock_writable=FALSE;
   audio_lock_held=FALSE;
   audio_lock_holder[0]=0;
   audio_lock_refresh_ui();
   /* Switching servers discards the previous target's debounce state. */
   audio_live_last_edit_us = 0;
   audio_pending_stop(NULL);
   audio_auto_paused_for_rejection = FALSE;
   audio_apply_alert_clear();
   /* Outgoing GET keeps its editor timer: another tab may be active. */
   audio_add_card_clear();
   audio_view_subscription(NULL);
   audio_live_rig_states_clear();
   loaded = FALSE;
   may_edit = FALSE;
   audio_loaded = FALSE;
   audio_editable = FALSE;
   audio_add_controls_update();
   audio_profile[0] = audio_owner[0] = 0;
   audio_sdr_pending = FALSE;
   audio_sdr_open_on_end = FALSE;
   audio_rigs_clear();
   audio_devices_clear();
   audio_devices_pending = FALSE;
   audio_devices_refresh_after_pending = FALSE;
   /* Never reset the destination editor's per-tab dirty/page/gesture
    * state here. Its own GET validates the server revision, and a parked
    * draft is retained if that revision changed. */
   if (audio_save_button) {
      gtk_widget_set_sensitive(audio_save_button, FALSE);
   }
   if (audio_revision_label) {
      gtk_label_set_text(GTK_LABEL(audio_revision_label), "Audio revision: —");
   }
   requested_profile[0] = '\0';
   current_revision = 0;
   if (save_button) {
      gtk_widget_set_sensitive(save_button, FALSE);
   }
   if (revision_label) {
      gtk_label_set_text(GTK_LABEL(revision_label), "Revision: —");
   }
   if (GTK_IS_COMBO_BOX_TEXT(audio_pages_combo)) {
      audio_page_refilling = TRUE;
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(audio_pages_combo));
      gtk_widget_set_sensitive(audio_pages_combo,FALSE);
      audio_page_refilling = FALSE;
   }
   if (audio_status)
      audio_status_set("Server selection changed; loading selected server's pages.");
   set_status("Server selection changed; Refresh before editing or saving");
   /* Build/select the destination host's widget BEFORE sending its GET.
    * Otherwise the response or loading state targets the old tab. */
   remote_host_tabs_sync();
   /* Fetch belongs to the selected authenticated destination, not to
    * GTK visibility. On initial tab construction, map may have fired while
    * audio_profile was still empty; it cannot be relied upon to send GET. */
   if (selected()[0] && !audio_fetch_timer)
      audio_fetch(NULL,NULL);
}
static void audio_page_mapped(GtkWidget *widget, gpointer user) {
   remote_host_tab_t *host=user;
   /* The newly created page can map before server_changed finishes binding
    * its target. It must never fetch the outgoing host into the new canvas. */
   if (host && (strcmp(host->profile,selected()) ||
                strcmp(host->owner,routing_mesh_owner()))) return;
   if (GTK_IS_NOTEBOOK(remote_host_notebook) &&
       gtk_notebook_page_num(remote_host_notebook,widget)>=0 &&
       gtk_notebook_get_nth_page(remote_host_notebook,
          gtk_notebook_get_current_page(remote_host_notebook))!=widget)
      return;
   if (GTK_IS_COMBO_BOX_TEXT(server_entry)) {
      server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   }
   if (selected()[0])
      audio_view_subscription(selected());
   if (!audio_loaded && !audio_dirty && !audio_fetch_timer && selected()[0])
      audio_fetch(NULL, NULL);
}
static void audio_page_unmapped(GtkWidget *widget, gpointer user) {
   remote_host_tab_t *host=user;
   if (host && (strcmp(host->profile,audio_profile) ||
                strcmp(host->owner,audio_owner))) return;
   /* Unmapping the old tab after a switch must not unsubscribe the new
    * target's live status feed. */
   if (GTK_IS_NOTEBOOK(remote_host_notebook) &&
       gtk_notebook_page_num(remote_host_notebook,widget)>=0 &&
       gtk_notebook_get_nth_page(remote_host_notebook,
          gtk_notebook_get_current_page(remote_host_notebook))!=widget)
      return;
   audio_view_subscription(NULL);
}
static void fetch(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   const char *profile = selected();
   if (!*profile) {
      set_status("Enter a connected server profile name");
      return;
   }
   g_strlcpy(requested_profile, profile, sizeof(requested_profile));
   loaded = FALSE;
   may_edit = FALSE;
   gtk_widget_set_sensitive(save_button, FALSE);
   if (revision_label) {
      gtk_label_set_text(GTK_LABEL(revision_label), "Revision: —");
   }
   if (routing_admin_command_event(status, profile, "routing-get", "", NULL, NULL)) {
      set_status("Requesting server-owned routing graph…");
   } else {
      requested_profile[0] = '\0';
   }
}
static void stage(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   gchar *source = rr_logic_canvas_export();
   if (!source || !*source) {
      set_status("Client Routing graph has no saved configuration");
   } else {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
      gtk_text_buffer_set_text(buffer, source, -1);
      set_status("Client graph staged locally; validate and save explicitly");
   }
   g_free(source);
}
static gboolean validate_text(const char *text) {
   char *error = NULL;
   gboolean valid = rr_control_graph_text_validate(text, &error);
   set_status(valid ? "Graph topology valid; physical outputs stay disconnected" : (error ? error : "Invalid graph"));
   g_free(error);
   return valid;
}
static void validate(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   gchar *value = editor_text();
   validate_text(value);
   g_free(value);
}
static void store(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   if (!loaded || !may_edit || !*requested_profile || g_strcmp0(selected(), requested_profile)) {
      set_status("Refresh the selected server first; owner/superadmin required to save");
      return;
   }
   gchar *value = editor_text();
   if (!validate_text(value)) {
      g_free(value);
      return;
   }
   char revision[32];
   g_snprintf(revision, sizeof(revision), "%" G_GINT64_FORMAT, current_revision);
   rrui_confirm_spec_t prompt = {.title = "Save server routing",
                                 .summary = "Replace a stored server routing configuration",
                                 .impact = "This saves a new server-owned topology revision. "
                                           "The legacy control graph remains inert.",
                                 .target = requested_profile,
                                 .required_role = "owner or superadmin",
                                 .confirmation = "SAVE",
                                 .severity = RRUI_CONFIRM_PRIVILEGED};
   if (rr_gtk_confirm_operation(NULL, &prompt) && routing_admin_command_event(status, requested_profile, "routing-put", value, revision, NULL)) {
      set_status("Submitting version-checked server graph configuration…");
   }
   g_free(value);
}
static void apply_client(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   gchar *value = editor_text();
   if (!validate_text(value)) {
      g_free(value);
      return;
   }
   if (rr_logic_canvas_import(value)) {
      set_status("Graph applied to client canvas; no server or PTT state changed");
   } else {
      set_status("Client import failed; prior graph retained");
   }
   g_free(value);
}
static void copy_graph(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   gchar *value = editor_text();
   GtkClipboard *clip = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
   gtk_clipboard_set_text(clip, value, -1);
   g_free(value);
   set_status("Graph snapshot copied; no server state changed");
}
/* The legacy server control-graph snapshot is deliberately kept behind an
 * Advanced dialog. It must not split the live audio graph or be mistaken for
 * executing hardware control cables. */
static void advanced_graph_open(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Advanced server control graph (stored, not executing)", NULL,
                                                   GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, NULL);
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   gtk_widget_set_size_request(dialog, 900, 620);
   GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
   GtkWidget *refresh = gtk_button_new_with_label("Refresh");
   GtkWidget *stage_button = gtk_button_new_with_label("Stage Client Graph");
   GtkWidget *validate_button = gtk_button_new_with_label("Validate");
   save_button = gtk_button_new_with_label("Save Control Graph");
   GtkWidget *local_export = gtk_button_new_with_label("Export");
   GtkWidget *local_import = gtk_button_new_with_label("Import");
   g_signal_connect(local_export, "clicked", G_CALLBACK(local_export_graph), NULL);
   g_signal_connect(local_import, "clicked", G_CALLBACK(local_import_graph), NULL);
   GtkWidget *copy_button = gtk_button_new_with_label("Copy");
   GtkWidget *apply_button = gtk_button_new_with_label("Apply to Client");
   gtk_widget_set_sensitive(save_button, FALSE);
   GtkWidget *buttons[] = {refresh, stage_button, validate_button, save_button, copy_button, apply_button, local_export, local_import};
   for (guint i = 0; i < G_N_ELEMENTS(buttons); i++) {
      gtk_box_pack_start(GTK_BOX(toolbar), buttons[i], FALSE, FALSE, 0);
   }
   gtk_box_pack_start(GTK_BOX(area), toolbar, FALSE, FALSE, 0);
   GtkWidget *notice = gtk_label_new("This is a stored control-graph snapshot, NOT a live PTT or hardware "
                                     "output patch. The main Srv Routing canvas owns live PCM connections.");
   gtk_label_set_line_wrap(GTK_LABEL(notice), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(notice), 56);
   gtk_label_set_xalign(GTK_LABEL(notice), 0.);
   gtk_box_pack_start(GTK_BOX(area), notice, FALSE, FALSE, 3);
   GtkWidget *preview_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(preview_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_widget_set_size_request(preview_scroll, -1, 170);
   control_preview = gtk_drawing_area_new();
   gtk_widget_set_size_request(control_preview, 740, 280);
   gtk_container_add(GTK_CONTAINER(preview_scroll), control_preview);
   gtk_box_pack_start(GTK_BOX(area), preview_scroll, FALSE, FALSE, 0);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   editor = gtk_text_view_new();
   gtk_text_view_set_monospace(GTK_TEXT_VIEW(editor), TRUE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(editor), GTK_WRAP_NONE);
   gtk_container_add(GTK_CONTAINER(scroll), editor);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 0);
   status = gtk_label_new("Choose a server and Refresh.");
   rr_gtk_status_watch(status,"gtk.server-control-graph",LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(status), 0.);
   gtk_box_pack_start(GTK_BOX(area), status, FALSE, FALSE, 2);
   revision_label = gtk_label_new("Revision: —");
   gtk_box_pack_start(GTK_BOX(area), revision_label, FALSE, FALSE, 0);
   g_signal_connect(control_preview, "draw", G_CALLBACK(control_preview_draw), NULL);
   g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor)), "changed", G_CALLBACK(preview_text_changed), NULL);
   g_signal_connect(refresh, "clicked", G_CALLBACK(fetch), NULL);
   g_signal_connect(stage_button, "clicked", G_CALLBACK(stage), NULL);
   g_signal_connect(validate_button, "clicked", G_CALLBACK(validate), NULL);
   g_signal_connect(save_button, "clicked", G_CALLBACK(store), NULL);
   g_signal_connect(copy_button, "clicked", G_CALLBACK(copy_graph), NULL);
   g_signal_connect(apply_button, "clicked", G_CALLBACK(apply_client), NULL);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   fetch(NULL, NULL);
   rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), audio_canvas);
   gtk_widget_destroy(dialog);
   editor = control_preview = save_button = revision_label = status = NULL;
   requested_profile[0] = 0;
   loaded = may_edit = FALSE;
}

static void audio_setup_wizard(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   const char *profile = selected();
   if (!profile || !*profile) {
      audio_status_set("Select a connected server first.");
      return;
   }
   if (audio_dirty || *audio_pending_kind) {
      audio_status_set("Apply or discard staged routing changes before opening server setup.");
      return;
   }
   dict *request = dict_new();
   if (request) {
      dict_add(request, "scope", "server");
      dict_add(request, "profile", profile);
      dict_add(request, "owner", routing_mesh_owner());
      event_emit_dict("client.setup.wizard.open", NULL, request);
      dict_free(request);
   }
}
GtkWidget *gtk_server_routing_page(void) {
   if (!server_marks) {
      server_marks = rr_marks_new(server_marks_changed, NULL);
   }
   char *annotation_saved = rrclient_database_setting_get("server.audio.annotation-tools-visible");
   server_annotations_visible = !annotation_saved || strcmp(annotation_saved, "false");
   g_free(annotation_saved);
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
   routing_page_widget = page;
   g_signal_connect(page, "map", G_CALLBACK(remote_routing_discovery_mapped), NULL);
   gtk_style_context_add_class(gtk_widget_get_style_context(page), "rr-routing-page");
   remote_host_tabs_attach(page);
   /* Local and Remote use the same patch toolbar layout. The host chooser
    * is a dialog action; remote identity lives in the host tab strip. */
   GtkWidget *toolbar = rr_gtk_graph_toolbar_new();
   server_entry = gtk_server_routing_server_selector();
   /* Asynchronous replies must not retain a selector after teardown. */
   g_object_add_weak_pointer(G_OBJECT(server_entry), (gpointer *)&server_entry);
   /* Preserve the existing validated selector as internal model/state
    * owner, never show it as a second divergent toolbar control. */
   gtk_widget_set_no_show_all(server_entry,TRUE);
   gtk_widget_hide(server_entry);
   gtk_box_pack_start(GTK_BOX(page),server_entry,FALSE,FALSE,0);
   char *inactive_saved = rrclient_database_setting_get(SERVER_SHOW_INACTIVE_KEY);
   server_show_inactive_blocks = !inactive_saved || strcmp(inactive_saved, "false");
   g_free(inactive_saved);
   char *implicit_saved = rrclient_database_setting_get(SERVER_SHOW_IMPLICIT_KEY);
   server_show_implicit_processing = !implicit_saved || strcmp(implicit_saved, "false");
   g_free(implicit_saved);
   char *rack_saved = rrclient_database_setting_get("server.audio.rackbay-view");
   server_rackbay_view = rack_saved && !strcmp(rack_saved, "true");
   g_free(rack_saved);
   GtkWidget *auto_button = gtk_button_new_with_label("AUTO");
   gtk_widget_set_tooltip_text(auto_button, "Arrange connected blocks left-to-right, with clear space for wires; changes apply automatically.");
   GtkWidget *settings = gtk_menu_button_new();
   gtk_button_set_image(GTK_BUTTON(settings), gtk_image_new_from_icon_name("preferences-system-symbolic", GTK_ICON_SIZE_BUTTON));
   gtk_widget_set_tooltip_text(settings, "Patchbay movement and appearance settings");
   if(GTK_IS_WIDGET(audio_canvas))
      g_object_set_data(G_OBJECT(audio_canvas),"rr-graph-settings-gear",settings);
   GtkWidget *settings_popover = gtk_popover_new(settings);
   GtkWidget *settings_body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
   gtk_container_set_border_width(GTK_CONTAINER(settings_body), 8);
   char *place_saved = rrclient_database_setting_get(SERVER_AUTO_PLACE_KEY);
   server_auto_place_enabled = !place_saved || g_ascii_strcasecmp(place_saved, "false");
   g_free(place_saved);
   GtkWidget *autoplace = gtk_check_button_new_with_label("Auto-place new sound devices");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(autoplace), server_auto_place_enabled);
   gtk_widget_set_tooltip_text(autoplace, "Keep existing blocks where they are; place new cards in free graph space.");
   g_signal_connect(autoplace, "toggled", G_CALLBACK(server_auto_place_changed), NULL);
   gtk_box_pack_start(GTK_BOX(settings_body), autoplace, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(settings_body),
      rr_gtk_routing_text_scale_controls(), FALSE, FALSE, 0);
   GtkWidget *implicit_check = gtk_check_button_new_with_label("Show implicit processing");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(implicit_check), server_show_implicit_processing);
   gtk_widget_set_tooltip_text(implicit_check,
      "Display executor-owned conversion stages when supplied by the server. "
      "This view option never changes the audio graph or staged edits.");
   g_signal_connect(implicit_check, "toggled", G_CALLBACK(server_show_implicit_changed), NULL);
   gtk_box_pack_start(GTK_BOX(settings_body), implicit_check, FALSE, FALSE, 0);
   GtkWidget *wire_button = gtk_menu_button_new();
   gtk_button_set_label(GTK_BUTTON(wire_button), "Wire Settings ▸");
   gtk_widget_set_tooltip_text(wire_button, "Wire styles, shadows and cable highlighting");
   GtkWidget *wire_popover = gtk_popover_new(wire_button);
   GtkWidget *wire_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
   gtk_container_set_border_width(GTK_CONTAINER(wire_box), 7);
   gtk_box_pack_start(GTK_BOX(settings_body), wire_button, FALSE, FALSE, 0);
   GtkWidget *visual_grid=rrui_gtk_patch_grid_preferences(
      server_grid_visible_read,server_grid_size_read,
      server_grid_visible_write,server_grid_size_write,NULL);
   gtk_box_pack_start(GTK_BOX(settings_body),visual_grid,FALSE,FALSE,0);
   audio_obstacle_settings_load();
   char *edge_setting = rrclient_database_setting_get("ui.patchbay.panning.enabled");
   audio_edge_scroll_enabled = !edge_setting || strcmp(edge_setting, "0");
   g_free(edge_setting);
   GtkWidget *navigation = gtk_menu_button_new();
   gtk_button_set_label(GTK_BUTTON(navigation), "View Navigation ▸");
   GtkWidget *nav_popup = gtk_popover_new(navigation);
   GtkWidget *nav_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
   gtk_container_set_border_width(GTK_CONTAINER(nav_box), 8);
   GtkWidget *edge_toggle = gtk_check_button_new_with_label("Auto-scroll canvas while dragging near edges");
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(edge_toggle), audio_edge_scroll_enabled);
   g_signal_connect(edge_toggle, "toggled", G_CALLBACK(server_edge_scroll_toggled), NULL);
   gtk_box_pack_start(GTK_BOX(nav_box), edge_toggle, FALSE, FALSE, 0);
   GtkWidget *reset_view = gtk_button_new_with_label("Reset viewport to origin");
   g_signal_connect(reset_view, "clicked", G_CALLBACK(server_reset_view), NULL);
   gtk_box_pack_start(GTK_BOX(nav_box), reset_view, FALSE, FALSE, 0);
   GtkWidget *nav_help = gtk_label_new("Middle-drag or Alt+drag pans the server canvas.\n"
                                       "Wheel zooms; Shift+wheel or smooth trackpad pans. Ctrl+wheel zooms.");
   gtk_label_set_xalign(GTK_LABEL(nav_help), 0.);
   gtk_box_pack_start(GTK_BOX(nav_box), nav_help, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(nav_popup), nav_box);
   gtk_widget_show_all(nav_box);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(navigation), nav_popup);
   gtk_box_pack_start(GTK_BOX(settings_body), navigation, FALSE, FALSE, 0);
   (void)rrui_gtk_patch_movement_settings(settings_body,audio_snap_enabled,
      audio_obstacle_mode,audio_push_threshold,
      G_CALLBACK(audio_snap_toggled),
      G_CALLBACK(server_obstacle_mode_changed),
      G_CALLBACK(server_push_resistance_changed),NULL);
   rrui_gtk_patch_docking_controls_t docking = rrui_gtk_patch_docking_settings(
      settings_body, audio_dock_enabled, audio_dock_capture,
      audio_dock_release, audio_dock_speed, NULL, NULL);
   GtkWidget *widgets[] = {docking.enabled, docking.capture, docking.release, docking.speed};
   static const char *const keys[] = {
      "ui.patchbay.docking.enabled", "ui.patchbay.docking.capture-px",
      "ui.patchbay.docking.release-px", "ui.patchbay.docking.release-speed"
   };
   for (unsigned i = 0; i < G_N_ELEMENTS(widgets); i++) {
      g_object_set_data(G_OBJECT(widgets[i]), "rr-dock-key", (gpointer)keys[i]);
      g_signal_connect(widgets[i], i ? "value-changed" : "toggled",
                       G_CALLBACK(server_docking_changed), NULL);
   }

   server_auto_highlight_enabled = rr_gtk_routing_auto_highlight_get();
   GtkWidget *auto_highlight = gtk_check_button_new_with_label("Highlight cables of selected block");
   server_auto_highlight_check = auto_highlight;
   g_object_add_weak_pointer(G_OBJECT(auto_highlight), (gpointer *)&server_auto_highlight_check);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_highlight), server_auto_highlight_enabled);
   gtk_widget_set_tooltip_text(auto_highlight, "Uses the global client preference; only a single selection is "
                                               "highlighted automatically. Groups use Wires > Highlight.");
   server_auto_highlight_handler = g_signal_connect(auto_highlight, "toggled", G_CALLBACK(server_auto_highlight_changed), NULL);
   gtk_box_pack_start(GTK_BOX(wire_box), auto_highlight, FALSE, FALSE, 0);
   /* Restore the slider before connecting its change signal: one subscribe
    * message on tab-open, one unsubscribe on tab-close, no client polling. */
   char *status_saved = rrclient_database_setting_get(SERVER_STATUS_HZ_KEY);
   if (status_saved && *status_saved) {
      char *end = NULL;
      double rate = g_ascii_strtod(status_saved, &end);
      if (end && !*end && isfinite(rate))
         audio_status_hz = CLAMP(rate, .1, 5.);
   }
   g_free(status_saved);
   GtkWidget *status_rate_label = gtk_label_new("Live block status refresh (0.1–5 Hz)");
   gtk_label_set_xalign(GTK_LABEL(status_rate_label), 0.);
   gtk_box_pack_start(GTK_BOX(settings_body), status_rate_label, FALSE, FALSE, 0);
   GtkWidget *status_rate_slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, .1, 5., .1);
   gtk_scale_set_digits(GTK_SCALE(status_rate_slider), 1);
   gtk_scale_add_mark(GTK_SCALE(status_rate_slider), .1, GTK_POS_BOTTOM, "10 s");
   gtk_scale_add_mark(GTK_SCALE(status_rate_slider), 1., GTK_POS_BOTTOM, "1 Hz");
   gtk_scale_add_mark(GTK_SCALE(status_rate_slider), 5., GTK_POS_BOTTOM, "5 Hz");
   gtk_range_set_value(GTK_RANGE(status_rate_slider), audio_status_hz);
   gtk_widget_set_size_request(status_rate_slider, 220, -1);
   gtk_widget_set_tooltip_text(status_rate_slider,
       "Server pushes only changed runtime state while this tab is open; does not reload or change the PCM graph.");
   g_signal_connect(status_rate_slider, "value-changed", G_CALLBACK(audio_status_rate_changed), NULL);
   gtk_box_pack_start(GTK_BOX(settings_body), status_rate_slider, FALSE, FALSE, 0);
   audio_status_rate_note = gtk_label_new("Only while SrvRouting is open");
   gtk_label_set_xalign(GTK_LABEL(audio_status_rate_note), 0.);
   gtk_box_pack_start(GTK_BOX(settings_body), audio_status_rate_note, FALSE, FALSE, 0);
   double block_shadow_size, block_shadow_offset, wire_shadow_size, wire_shadow_offset;
   rr_gtk_routing_shadows_get(&block_shadow_size, &block_shadow_offset,
                               &wire_shadow_size, &wire_shadow_offset);
   rrui_gtk_patch_wire_settings_t wire_controls = rrui_gtk_patch_wire_settings(
      wire_box, rr_gtk_routing_wire_sag_get(), gtk_patchbay_wire_knob_visible(),
      block_shadow_size, block_shadow_offset, wire_shadow_size, wire_shadow_offset,
      rr_gtk_routing_shadows_enabled_get());
   rr_gtk_routing_wire_style_controls(wire_box);
   gtk_box_pack_start(GTK_BOX(wire_box),
      rr_gtk_routing_wire_suggestions_control(), FALSE, FALSE, 0);
   audio_shadows_enabled = wire_controls.shadows_enabled;
   g_object_add_weak_pointer(G_OBJECT(wire_controls.shadows_enabled), (gpointer *)&audio_shadows_enabled);
   g_signal_connect(wire_controls.shadows_enabled, "toggled", G_CALLBACK(audio_shadows_enabled_toggled), NULL);
   audio_wire_sag_spin = wire_controls.sag;
   g_object_add_weak_pointer(G_OBJECT(wire_controls.sag), (gpointer *)&audio_wire_sag_spin);
   g_signal_connect(wire_controls.knob, "toggled", G_CALLBACK(server_wire_knob_toggled), NULL);
   GtkWidget *shadow_inputs[4] = {
      wire_controls.block_size, wire_controls.block_offset,
      wire_controls.wire_size, wire_controls.wire_offset
   };
   for (guint i = 0; i < G_N_ELEMENTS(shadow_inputs); i++) {
      audio_shadow_spins[i] = shadow_inputs[i];
      g_object_add_weak_pointer(G_OBJECT(shadow_inputs[i]), (gpointer *)&audio_shadow_spins[i]);
      g_signal_connect(shadow_inputs[i], "value-changed", G_CALLBACK(audio_shadows_changed), NULL);
   }
   gtk_container_add(GTK_CONTAINER(wire_popover), wire_box);
   gtk_widget_show_all(wire_box);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(wire_button), wire_popover);
   GtkWidget *colors_button=rr_gtk_routing_colors_button_new(TRUE);
   gtk_box_pack_start(GTK_BOX(settings_body),colors_button,FALSE,FALSE,0);
   GtkWidget *server_plugin_scan=gtk_button_new_with_label("Rescan Plugins (Server)");
   gtk_widget_set_tooltip_text(server_plugin_scan,
      "Refresh this server's native module catalog; owner permission required. "
      "This never reloads active DSP.");
   g_signal_connect(server_plugin_scan,"clicked",
                    G_CALLBACK(audio_native_plugin_rescan),NULL);
   gtk_box_pack_start(GTK_BOX(settings_body),server_plugin_scan,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(settings_popover), settings_body);
   gtk_widget_show_all(settings_body);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(settings), settings_popover);
   GtkWidget *refresh = gtk_button_new_with_label("Refresh");
   gtk_widget_set_tooltip_text(refresh, "Reload this server's live PCM graph");
   GtkWidget *scan_sdr = gtk_button_new_with_label("Scan RTL-SDRs");
   gtk_widget_set_tooltip_text(scan_sdr, "Force server USB discovery and republish detected receivers to the global catalog");
   g_signal_connect(scan_sdr, "clicked", G_CALLBACK(audio_sdr_rescan), NULL);
   GtkWidget *status_sdr = gtk_button_new_with_label("SDR Status");
   gtk_widget_set_tooltip_text(status_sdr, "View running server RTL-SDR workers and remove a receiver");
   g_signal_connect(status_sdr, "clicked", G_CALLBACK(audio_sdr_status_request), NULL);
   GtkWidget *add_button = gtk_button_new_with_label("Add");
   audio_add_button = add_button;
   gtk_widget_set_sensitive(add_button, FALSE);
   gtk_widget_set_tooltip_text(add_button, "Add devices to the server PCM graph; same menu on empty-canvas right click");
   g_signal_connect(add_button, "clicked", G_CALLBACK(audio_lock_edit_clicked), NULL);
   g_signal_connect(add_button, "clicked", G_CALLBACK(audio_add_button_clicked), NULL);
   GtkWidget *export_graph = gtk_button_new_with_label("Export");
   GtkWidget *import_graph = gtk_button_new_with_label("Import");
   GtkWidget *splices = gtk_button_new_with_label("Splices");
   gtk_widget_set_tooltip_text(splices, "Review and copy the server graph as editable text without applying changes");
   g_signal_connect(splices, "clicked", G_CALLBACK(audio_splices_clicked), NULL);
   g_signal_connect(export_graph, "clicked", G_CALLBACK(audio_export_graph), NULL);
   g_signal_connect(import_graph, "clicked", G_CALLBACK(audio_import_graph), NULL);
   audio_save_button = gtk_button_new_with_label("APPLY");
   gtk_widget_set_tooltip_text(audio_save_button,
      "Explicitly confirm staged audio-device configuration or retry a rejected graph revision. "
      "Other SrvRouting changes apply automatically.");
   GtkWidget *advanced = gtk_button_new_with_label("Advanced");
   gtk_widget_set_tooltip_text(advanced, "Stored server control graph (not yet executing)");
   gtk_widget_set_sensitive(audio_save_button, FALSE);
   /* The enclosing notebook owns the single Remote… launcher. */
   remote_draft_recovery_button=gtk_button_new_with_label("Recover Draft…");
   gtk_widget_set_tooltip_text(remote_draft_recovery_button,
      "Export or discard a draft retained after a server revision conflict.");
   gtk_widget_set_sensitive(remote_draft_recovery_button,FALSE);
   g_signal_connect(remote_draft_recovery_button,"clicked",
      G_CALLBACK(remote_host_recovery_clicked),NULL);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),remote_draft_recovery_button,-1);
   audio_lock_button=rr_icon_button("lock-keyhole-open");
   gtk_widget_set_tooltip_text(audio_lock_button,
      "Only one authenticated session may edit this server graph.");
   g_signal_connect(audio_lock_button,"clicked",G_CALLBACK(audio_lock_clicked),NULL);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),audio_lock_button,-1);
   if (!audio_lock_heartbeat_started) {
      audio_lock_heartbeat_started=TRUE;
      g_timeout_add_seconds(30,audio_lock_heartbeat,NULL);
   }
   rrui_gtk_patch_history_controls_t history_controls = rrui_gtk_patch_history_controls(
      GTK_FLOW_BOX(toolbar), G_CALLBACK(audio_history_clicked),
      G_CALLBACK(audio_history_clicked), NULL);
   audio_history_undo_button = history_controls.undo;
   audio_history_redo_button = history_controls.redo;
   g_object_add_weak_pointer(G_OBJECT(history_controls.undo), (gpointer *)&audio_history_undo_button);
   g_object_add_weak_pointer(G_OBJECT(history_controls.redo), (gpointer *)&audio_history_redo_button);
   GtkWidget *history_button = rr_icon_button("timeline");
   gtk_widget_set_tooltip_text(history_button, "Browse staged server graph undo and redo history");
   g_signal_connect(history_button, "clicked", G_CALLBACK(audio_history_show), NULL);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar), history_button, -1);
   audio_history_refresh();
   audio_pages_combo = gtk_combo_box_text_new();
   gtk_widget_set_tooltip_text(audio_pages_combo, "Server routing page; all pages share one authorized live graph");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(audio_pages_combo), "1", "Page 1");
   gtk_combo_box_set_active(GTK_COMBO_BOX(audio_pages_combo), 0);
   g_signal_connect(audio_pages_combo, "changed", G_CALLBACK(audio_page_changed), NULL);
   GtkWidget *pages_button = rrui_gtk_patch_pages_menu(
      G_CALLBACK(audio_page_edit), G_CALLBACK(audio_pages_manage), NULL);
   audio_add_page_button = pages_button;
   audio_edit_page_button = NULL;
   gtk_widget_set_sensitive(pages_button, FALSE);
   GtkWidget *view_selector=gtk_combo_box_text_new();
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view_selector),"Patchbay");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view_selector),"Rackbay");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(view_selector),"Schematic");
   /* Schematic is the third embedded view; no top-level window launcher. */
   gtk_combo_box_set_active(GTK_COMBO_BOX(view_selector),server_rackbay_view?1:0);
   gtk_widget_set_tooltip_text(view_selector,"Three views of the same server routing graph");
   g_signal_connect(view_selector,"changed",G_CALLBACK(server_view_changed),NULL);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),view_selector,-1);
   server_schematic_copy_button=gtk_button_new_with_label("Copy SVG");
   server_schematic_export_button=gtk_button_new_with_label("Export SVG");
   server_schematic_arrange_button=rrui_schematic_viewer_arrange_menu(
      G_CALLBACK(server_schematic_arrange_inline),NULL);
   g_signal_connect(server_schematic_copy_button,"clicked",
      G_CALLBACK(server_schematic_copy_inline),NULL);
   g_signal_connect(server_schematic_export_button,"clicked",
      G_CALLBACK(server_schematic_export_inline),NULL);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),server_schematic_copy_button,-1);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),server_schematic_export_button,-1);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar),server_schematic_arrange_button,-1);
   gtk_widget_set_no_show_all(server_schematic_copy_button,TRUE);
   gtk_widget_set_no_show_all(server_schematic_arrange_button,TRUE);
   GtkWidget *server_schematic_arrange_item=gtk_widget_get_parent(server_schematic_arrange_button);
   if (server_schematic_arrange_item) {
      gtk_widget_set_no_show_all(server_schematic_arrange_item,TRUE);
      gtk_widget_hide(server_schematic_arrange_item);
   }
   GtkWidget *server_schematic_copy_item=gtk_widget_get_parent(server_schematic_copy_button);
   GtkWidget *server_schematic_export_item=gtk_widget_get_parent(server_schematic_export_button);
   if (server_schematic_copy_item) {
      gtk_widget_set_no_show_all(server_schematic_copy_item,TRUE);
      gtk_widget_hide(server_schematic_copy_item);
   }
   if (server_schematic_export_item) {
      gtk_widget_set_no_show_all(server_schematic_export_item,TRUE);
      gtk_widget_hide(server_schematic_export_item);
   }
   gtk_widget_set_no_show_all(server_schematic_export_button,TRUE);
   gtk_widget_hide(server_schematic_copy_button);
   gtk_widget_hide(server_schematic_export_button);
   gtk_widget_hide(server_schematic_arrange_button);
   g_object_add_weak_pointer(G_OBJECT(server_schematic_copy_button),
      (gpointer *)&server_schematic_copy_button);
   g_object_add_weak_pointer(G_OBJECT(server_schematic_export_button),
      (gpointer *)&server_schematic_export_button);
   g_object_add_weak_pointer(G_OBJECT(server_schematic_arrange_button),
      (gpointer *)&server_schematic_arrange_button);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar), audio_pages_combo, -1);
   gtk_flow_box_insert(GTK_FLOW_BOX(toolbar), pages_button, -1);
   server_annotation_tools = toolbar;
   GtkWidget *setup = gtk_button_new_with_label("Setup Wizard");
   gtk_widget_set_tooltip_text(setup, "Open the RustyScript configuration wizard for the selected server");
   g_signal_connect(setup, "clicked", G_CALLBACK(audio_setup_wizard), NULL);
   GtkWidget *find_button = gtk_button_new_with_label("Find Block");
   gtk_widget_set_tooltip_text(find_button, "Browse blocks on this page or all pages; double-click to zoom and select");
   g_signal_connect(find_button, "clicked", G_CALLBACK(server_find_block_clicked), NULL);
   GtkWidget *graph_actions[] = {auto_button, settings, add_button, find_button, setup, refresh, scan_sdr,
                                 status_sdr,  export_graph, import_graph, splices, audio_save_button, advanced};
   for (guint i = 0; i < G_N_ELEMENTS(graph_actions); i++) {
      gtk_flow_box_insert(GTK_FLOW_BOX(toolbar), graph_actions[i], -1);
   }
   gtk_box_pack_start(GTK_BOX(page), toolbar, FALSE, FALSE, 0);

   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   audio_scroller = scroll;
   g_signal_connect(scroll, "size-allocate", G_CALLBACK(audio_scroller_resized), NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_ALWAYS, GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 240);
   gtk_widget_set_hexpand(scroll, TRUE);
   gtk_widget_set_vexpand(scroll, TRUE);
   g_object_set_data(G_OBJECT(scroll), "rr-scale-exempt", GINT_TO_POINTER(1));
   audio_canvas = gtk_drawing_area_new();
   g_object_set_data(G_OBJECT(audio_canvas), "rr-find-view-selector", view_selector);
   if (!srvgpio_status_timer)
      srvgpio_status_timer=g_timeout_add_seconds(2,srvgpio_status_tick,NULL);
   gtk_widget_set_can_focus(audio_canvas, TRUE);
   gtk_widget_set_has_tooltip(audio_canvas, TRUE);
   gtk_widget_add_events(audio_canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_TOUCH_MASK);
   GtkGesture *long_press=gtk_gesture_long_press_new(audio_canvas);
   gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(long_press),TRUE);
   g_signal_connect(long_press,"pressed",G_CALLBACK(audio_canvas_long_press),NULL);
   g_object_set_data_full(G_OBJECT(audio_canvas),"rr-long-press",long_press,g_object_unref);
   gtk_container_add(GTK_CONTAINER(scroll), audio_canvas);
   server_view_stack=gtk_stack_new();
   g_object_add_weak_pointer(G_OBJECT(server_view_stack),
      (gpointer *)&server_view_stack);
   gtk_widget_set_hexpand(server_view_stack,TRUE);
   gtk_widget_set_vexpand(server_view_stack,TRUE);
   gtk_stack_add_named(GTK_STACK(server_view_stack),scroll,"graph");
   /* Fixed GTK overlay lives outside the zoomed and scrolled graph canvas. */
   GtkWidget *server_clock_overlay = gtk_overlay_new();
   g_object_set_data(G_OBJECT(server_clock_overlay), "rr-patchbay-mdi-overlay", GINT_TO_POINTER(1));
   gtk_widget_set_hexpand(server_clock_overlay, TRUE);
   gtk_widget_set_vexpand(server_clock_overlay, TRUE);
   gtk_container_add(GTK_CONTAINER(server_clock_overlay), server_view_stack);
   GtkWidget *server_clock_host = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
   gtk_widget_set_halign(server_clock_host, GTK_ALIGN_END);
   gtk_widget_set_valign(server_clock_host, GTK_ALIGN_END);
   gtk_widget_set_margin_end(server_clock_host, 8);
   gtk_widget_set_margin_bottom(server_clock_host, 6);
   gtk_overlay_add_overlay(GTK_OVERLAY(server_clock_overlay), server_clock_host);
   g_object_set_data(G_OBJECT(page), "rr-routing-clock-host", server_clock_host);
   gtk_box_pack_start(GTK_BOX(page),server_clock_overlay,TRUE,TRUE,0);
   audio_size_canvas();

   /* A failed graph submission remains prominent until dismissed or a
    * successful subsequent PUT acknowledges a new graph. Ordinary status
    * notifications cannot erase this error or its History link. */
   audio_apply_alert = gtk_info_bar_new_with_buttons(
      "Open History", GTK_RESPONSE_APPLY, "Dismiss", GTK_RESPONSE_CLOSE, NULL);
   gtk_info_bar_set_message_type(GTK_INFO_BAR(audio_apply_alert), GTK_MESSAGE_ERROR);
   gtk_widget_set_no_show_all(audio_apply_alert, TRUE);
   audio_apply_alert_text = gtk_label_new("");
   gtk_label_set_xalign(GTK_LABEL(audio_apply_alert_text), 0);
   gtk_label_set_line_wrap(GTK_LABEL(audio_apply_alert_text), TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(audio_apply_alert_text), 110);
   gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(audio_apply_alert))),
                     audio_apply_alert_text);
   g_signal_connect(audio_apply_alert, "response",
                    G_CALLBACK(audio_apply_alert_response), NULL);
   gtk_box_pack_start(GTK_BOX(page), audio_apply_alert, FALSE, FALSE, 0);
   gtk_widget_show_all(gtk_info_bar_get_content_area(GTK_INFO_BAR(audio_apply_alert)));
   /* Identical bottom-right zoom controls; server revision and status share
    * the same footer, so nothing increases the vertical toolbar count. */
   GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
   audio_status = gtk_label_new("Open the tab to load the live server graph.");
   audio_revision_label = gtk_label_new("Revision: —");
   gtk_label_set_xalign(GTK_LABEL(audio_status), 0.);
   gtk_label_set_ellipsize(GTK_LABEL(audio_status), PANGO_ELLIPSIZE_END);
   gtk_widget_set_hexpand(audio_status, TRUE);
   gtk_box_pack_start(GTK_BOX(footer), audio_status, TRUE, TRUE, 0);
   audio_lock_label=gtk_label_new("Graph: read-only");
   gtk_widget_set_tooltip_text(audio_lock_label,
      "Exclusive server graph lock holder (username and server name)");
   gtk_label_set_ellipsize(GTK_LABEL(audio_lock_label),PANGO_ELLIPSIZE_END);
   gtk_label_set_max_width_chars(GTK_LABEL(audio_lock_label),58);
   gtk_box_pack_start(GTK_BOX(footer),audio_lock_label,FALSE,FALSE,4);
   gtk_box_pack_start(GTK_BOX(footer), audio_revision_label, FALSE, FALSE, 4);
   rrui_gtk_patch_zoom_bar_t zoom = rrui_gtk_patch_zoom_bar_new(
      audio_zoom,G_CALLBACK(audio_zoom_step),G_CALLBACK(audio_zoom_reset),
      G_CALLBACK(audio_zoom_changed),NULL);
   audio_zoom_slider = zoom.slider;
   gtk_box_pack_start(GTK_BOX(footer),zoom.bar,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(footer),
                      rr_gtk_routing_focus_zoom_button(page),FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(page), footer, FALSE, FALSE, 0);

   /* A remote-admin denial is a completed request failure, not a timeout. */
   extern bool rr_module_token_add(rr_event_token_t token);
   rr_event_token_t remote_error_token =
       event_on_domain_token("client.ui.srvrouting.error", audio_remote_error, NULL, "gtk");
   if (remote_error_token) rr_module_token_add(remote_error_token);
   server_changed_handler = g_signal_connect(server_entry, "changed", G_CALLBACK(server_changed), NULL);
   /* Server names are selected, never manually entered. The search box
    * filters choices without triggering routing changes. */
   g_signal_connect(page, "map", G_CALLBACK(audio_page_mapped), NULL);
   g_signal_connect(page, "unmap", G_CALLBACK(audio_page_unmapped), NULL);
   g_signal_connect(auto_button, "clicked", G_CALLBACK(audio_auto_layout), NULL);
   audio_wire_sag_handler = g_signal_connect(wire_controls.sag, "value-changed", G_CALLBACK(audio_wire_sag_changed), NULL);
   g_signal_connect(refresh, "clicked", G_CALLBACK(audio_fetch), NULL);
   g_signal_connect(audio_save_button, "clicked", G_CALLBACK(audio_save), NULL);
   g_signal_connect(advanced, "clicked", G_CALLBACK(advanced_graph_open), NULL);
   g_signal_connect(audio_canvas, "scroll-event", G_CALLBACK(audio_canvas_scroll), NULL);
   srvrouting_hotkeys_register();
   g_signal_connect(audio_canvas, "key-press-event", G_CALLBACK(audio_canvas_key), NULL);
   g_signal_connect(audio_canvas, "draw", G_CALLBACK(audio_draw), NULL);
   g_signal_connect(audio_canvas, "query-tooltip", G_CALLBACK(audio_canvas_tooltip), NULL);
   g_signal_connect(audio_canvas, "button-press-event", G_CALLBACK(audio_canvas_press), NULL);
   g_signal_connect(audio_canvas, "motion-notify-event", G_CALLBACK(audio_canvas_motion), NULL);
   g_signal_connect(audio_canvas, "button-release-event", G_CALLBACK(audio_canvas_release), NULL);
   /* The parent notebook attaches the shared focus behavior after this
    * page is inserted; its own toolbar remains the only editor toolbar. */
   g_object_set_data(G_OBJECT(page),"rr-focus-toolbar",toolbar);
   g_object_set_data(G_OBJECT(page),"rr-focus-canvas",audio_canvas);
   g_object_set_data(G_OBJECT(page),"rr-routing-show-extension",
                     (gpointer)&server_show_extension);
   return page;
}

gboolean gtk_server_routing_result(const char *table, const char *action, dict *row, const char *profile) {
   if (!g_strcmp0(table, "server-mesh-nodes")) {
      return routing_mesh_nodes_result(action, row, profile);
   }
   /* Lease acknowledgements may arrive after a different Remote tab has
    * become active. Always update the matching host session by immutable
    * profile and signed owner; only the current host owns the visible UI. */
   if (!g_strcmp0(table,"audio-routing-lock")) {
      if (!g_strcmp0(action,"status") && row && profile) {
         Log(LOG_INFO,"gtk.srvrouting",
            "Graph lease status received: transport=%s owner=%s result=%s mine=%d held=%d",
            profile,dict_get(row,"mesh.reply.owner",""),
            dict_get(row,"result","status"),
            dict_get_bool(row,"lock.mine",FALSE),
            dict_get_bool(row,"lock.held",FALSE));
         const gboolean relayed=dict_get_bool(row,"mesh.reply.relayed",FALSE);
         /* Direct results belong to their authenticated transport, even
          * when a new server includes its own node UUID as metadata.
          * Only signed relayed responses use a mesh owner as a tab key. */
         const char *reply_owner=relayed ?
            dict_get(row,"mesh.reply.owner","") : "";
         if (relayed && !*reply_owner) {
            Log(LOG_WARN,"gtk.srvrouting",
                "Rejected relayed graph lease reply without signed owner: transport=%s",
                profile);
            return TRUE;
         }
         if (remote_host_tabs) {
            for (guint i=0;i<remote_host_tabs->len;i++) {
               remote_host_tab_t *host=g_ptr_array_index(remote_host_tabs,i);
               if (strcmp(host->profile,profile) || strcmp(host->owner,reply_owner))
                  continue;
               host->lock_mine=dict_get_bool(row,"lock.mine",FALSE);
               host->lock_held=dict_get_bool(row,"lock.held",FALSE);
               const char *lease_result=dict_get(row,"result","status");
               if (strcmp(lease_result,"renewed") && strcmp(lease_result,"status"))
                  Log(LOG_INFO,"gtk.srvrouting",
                     "Edit lease result=%s host=%s held=%d mine=%d",
                     lease_result,host->display_title?host->display_title:profile,
                     host->lock_held,host->lock_mine);
               if (host->lock_held)
                  g_snprintf(host->lock_holder,sizeof(host->lock_holder),
                     "%s %s · server %s",
                     host->lock_mine?"Editing as":"Locked by",
                     dict_get(row,"lock.username","unknown"),
                     host->display_title?host->display_title:profile);
               else
                  g_strlcpy(host->lock_holder,
                     "Graph unlocked (read-only until acquired)",sizeof(host->lock_holder));
               if (!host->lock_mine) host->release_after_apply=FALSE;
               remote_host_lock_tab_update(host,row);
               if (!strcmp(profile,audio_profile) && !strcmp(reply_owner,audio_owner))
                  audio_lock_result(row,profile);
               return TRUE;
            }
         }
         if (!strcmp(profile,audio_profile) && !strcmp(reply_owner,audio_owner))
            audio_lock_result(row,profile);
         else
            Log(LOG_WARN,"gtk.srvrouting",
                "Unmatched graph lease response: profile=%s owner=%s relayed=%d active-profile=%s active-owner=%s",
                profile,*reply_owner?reply_owner:"(direct)",relayed,
                audio_profile,*audio_owner?audio_owner:"(direct)");
      }
      return TRUE;
   }
   /* Rejection events also need their signed-owner dispatch before the
    * selected-host gate; otherwise background A errors can mutate B. */
   if (!g_strcmp0(table,"server-audio-routing") &&
       !g_strcmp0(action,"rejected") &&
       remote_host_background_put_rejected(row,profile)) return TRUE;
   /* Graph snapshots are keyed by transport AND signed mesh owner. The
    * selected-owner filter below applies only to other event families:
    * running it first would drop a valid background host snapshot when two
    * tabs share the same transport. audio_result verifies the owner itself. */
   if (!g_strcmp0(table,"server-audio-routing") &&
       !g_strcmp0(action,"snapshot"))
      return audio_result(row,profile);
   /* A connection can carry responses from several mesh owners. Refuse
    * stale replies from a previously selected server before touching a
    * revision, hardware list, graph, or draft edit. */
   if (row && profile && !strcmp(profile, selected())) {
      const char *reply_owner = dict_get(row, "mesh.reply.owner", "");
      const char *wanted = routing_mesh_owner();
      if (*wanted) {
         if (strcmp(wanted, reply_owner)) {
            return TRUE;
         }
      } else if (*reply_owner && dict_get_bool(row, "mesh.reply.relayed", false) && routing_mesh_nodes) {
         for (guint i = 0; i < routing_mesh_nodes->len; i++) {
            const routing_mesh_node_t *node = g_ptr_array_index(routing_mesh_nodes, i);
            if (!strcmp(node->profile, profile) && !strcmp(node->owner, reply_owner)) {
               return TRUE;
            }
         }
      }
   }
   if (!g_strcmp0(table, "server-gpio")) return srvgpio_result(action,row,profile);
   if (!g_strcmp0(table, "server-midi")) return srvmidi_result(action,row,profile);
   if (!g_strcmp0(table, "audio-devices")) {
      return audio_devices_result(action, row, profile);
   }
   if (!g_strcmp0(table,"server-block-plugins")) {
      /* Multiple server profiles may share one transport. Never display a
       * background host's inventory as the active graph's result. */
      if(!profile || strcmp(profile,audio_profile) ||
         strcmp(profile,selected()))return TRUE;
      if (!g_strcmp0(action,"end")) {
         guint count=row?(guint)dict_get_uint(row,"count",0):0;
         char *message=g_strdup_printf(
            "Server native plugins: %u discovered module version%s (no running DSP changed)",
            count,count==1?"":"s");
         audio_status_set(message);
         g_free(message);
      } else if (!g_strcmp0(action,"error")) {
         audio_status_set(row?dict_get(row,"message","Plugin rescan rejected"):
                           "Plugin rescan rejected");
      }
      return TRUE;
   }
   if (!g_strcmp0(table, "server-audio-plugins")) {
      return audio_factory_catalog_result(action,row,profile);
   }
   if (!g_strcmp0(table, "server-pipelines")) {
      return pipeline_result(action, row, profile);
   }
   if (!g_strcmp0(table, "server-sdr-devices")) {
      return audio_sdr_inventory(action, row, profile);
   }
   if (!g_strcmp0(table, "server-sdr-config") &&
       (!g_strcmp0(action, "begin") || !g_strcmp0(action, "row") || !g_strcmp0(action, "end") || !g_strcmp0(action, "removed"))) {
      return audio_sdr_status_result(action, row, profile);
   }
   if (!g_strcmp0(table, "server-sdr-config")) {
      if (!g_strcmp0(profile, audio_profile) && !g_strcmp0(selected(), audio_profile) && !g_strcmp0(action, "saved") && row && audio_status) {
         const char *name = dict_get(row, "name", "RTL-SDR");
         const gboolean persisted = !g_strcmp0(dict_get(row, "persistent", "false"), "true");
         gchar *message = g_strdup_printf("%s saved (%s). Updating Srv Routing graph…", name, persisted ? "persistent SQLite" : "temporary RAM SQLite");
         audio_status_set( message);
         g_free(message);
         /* Kiwi's attach path automatically requests JOIN. A successfully
          * configured server RTL-SDR is an equivalent RX-only receiver:
          * join its server-issued room, then allow media.available and the
          * normal JOIN confirmation to drive automatic RX subscription. */
         const char *room = dict_get(row, "room", "");
         if (*room && !rrclient_room_request_join_on_server(profile, room)) {
            audio_status_set( "RTL-SDR saved, but automatic room JOIN could not be sent.");
         }
         audio_sdr_refresh_graph();
      }
      return TRUE;
   }
   if (!g_strcmp0(table, "server-audio-routing")) {
      if (!g_strcmp0(action, "rig-deleted") && row &&
          !g_strcmp0(profile, audio_profile)) {
         audio_pending_stop(NULL);
         const char *alias = dict_get(row, "alias", "rig");
         const char *uuid=dict_get(row,"id","");
         /* A server-confirmed deletion retires objects from the visible
          * graph immediately. A disabled-but-existing rig is different and
          * must retain its topology. Never paint deleted rigs as stale. */
         if(*uuid && audio_rigs) {
            server_audio_motion_clear();
            for(guint i=0;i<audio_rigs->len;) {
               const rr_server_audio_rig_view_t *rig=g_ptr_array_index(audio_rigs,i);
               if (g_ascii_strcasecmp(rig->id,uuid)) {
                  i++;
                  continue;
               }
               g_ptr_array_remove_index(audio_rigs,i);
            }
            if(audio_modems) {
               for(guint i=0;i<audio_modems->len;) {
                  const rr_server_audio_modem_view_t *modem=
                     g_ptr_array_index(audio_modems,i);
                  if (g_ascii_strcasecmp(modem->rig_uuid,uuid)) {
                     i++;
                     continue;
                  }
                  g_ptr_array_remove_index(audio_modems,i);
               }
            }
            if(audio_document)
               (void)rr_audio_route_document_remove_rig(audio_document,uuid,alias);
            memset(audio_selected_nodes,0,sizeof(audio_selected_nodes));
            if(audio_canvas) gtk_widget_queue_draw(audio_canvas);
         }
         if (dict_get_bool(row, "live", FALSE)) {
            gchar *notice = g_strdup_printf("Rig %s deleted. Reloading server graph…", alias);
            audio_status_set(notice);
            g_free(notice);
         } else {
            audio_status_set("Rig deletion saved, but live cleanup failed. Restart rrserver to finish retirement.");
         }
         audio_fetch(NULL, NULL);
         return TRUE;
      }
      if (!g_strcmp0(action, "status-rig") || !g_strcmp0(action, "status-tone") ||
          !g_strcmp0(action, "status-media"))
         return audio_status_runtime_result(action, row, profile);
      if (!g_strcmp0(action, "backend-probe") && row && !g_strcmp0(profile, audio_profile)) {
         gchar *msg = g_strdup_printf("CAT probe %s for %s; state: %s; flrig: %s%s%s. Watch the live connection badge.",
            dict_get_bool(row, "queued", FALSE) ? "queued" : "rejected",
            dict_get(row, "alias", "rig"), dict_get(row, "state", "unknown"),
            dict_get(row, "version", "unknown"),
            *dict_get(row, "last_error", "") ? "; last error: " : "",
            dict_get(row, "last_error", ""));
         audio_status_set(msg);
         g_free(msg);
         return TRUE;
      }
      if (!g_strcmp0(profile, audio_profile) && !g_strcmp0(selected(), audio_profile) && row &&
          (!g_strcmp0(action, "backend-failed") || !g_strcmp0(action, "rejected"))) {
         const gboolean backend = !g_strcmp0(action, "backend-failed");
         const gboolean loading_failed = !backend && !audio_loaded && audio_fetch_timer;
         if (loading_failed) {
            audio_fetch_stop();
            g_clear_pointer(&graph_editor_active->focus_block_id,g_free);
         }
         const gboolean deleting = !g_strcmp0(audio_pending_kind, "delete");
         const char *reason = dict_get(row, "message", "Server rejected the request");
         /* Tie failures to the *submitted* serialized graph, which might
          * already be behind newer staged edits. Never blame the newest edit
          * merely because it is the current undo-history cursor. */
         if (!backend && !deleting && !loading_failed && audio_pending_snapshot) {
            audio_history_capture();
            if (audio_history_ready) {
               gint rejected_index = audio_history_find(audio_pending_draft_snapshot ?
                                         audio_pending_draft_snapshot : audio_pending_snapshot);
               if (rejected_index >= 0)
                  rrui_patch_history_set_rejection(&audio_history, (guint)rejected_index, reason);
               audio_history_refresh();
            }
         }
         if (!backend && !deleting && !loading_failed && audio_pending_snapshot) {
            audio_auto_paused_for_rejection = TRUE;
            const char *submitted = audio_pending_draft_snapshot ?
                                    audio_pending_draft_snapshot : audio_pending_snapshot;
            audio_apply_alert_rejected(submitted, reason, FALSE);
         }
         if (deleting) audio_pending_stop("delete");
         else audio_pending_stop(backend ? "backend" : "routing");
         remote_host_tab_t *release_host=remote_host_active_session();
         if (release_host) release_host->release_after_apply=FALSE;
         if (backend && !deleting) {
            audio_add_card_clear();
         }
         gchar *message = g_strdup_printf("%s: %s",
                                           deleting ? "Delete Rig rejected" :
                                           backend ? "Rig backend rejected" : loading_failed ? "PCM graph load rejected" : "APPLY rejected",
                                           reason);
         if (audio_status)
            audio_status_set( message);
         g_free(message);
         /* A rejected graph PUT is not a snapshot: keep all unsaved cables
          * and the original revision so the operator can fix the error. */
         return TRUE;
      }
      if (!g_strcmp0(action, "backend-staged") && row && !g_strcmp0(profile, audio_profile)) {
         audio_pending_stop("backend");
         const gboolean new_rig = !g_strcmp0(dict_get(row, "new_rig", "false"), "true");
         const gboolean live = !g_strcmp0(dict_get(row, "live", "false"), "true");
         const gboolean graph_ready = !g_strcmp0(dict_get(row, "graph_ready", "false"), "true");
         const gboolean toggle_ack = dict_get_type(row, "enabled") != VAL_END;
         const char *warning = dict_get(row, "warning", "");
         if (audio_status) {
            audio_status_set(
                               *warning ? warning :
                               toggle_ack && live ? (dict_get_bool(row, "enabled", TRUE) ?
                                  "Rig enabled; server backend restarted and routing retained." :
                                  "Rig disabled; backend stopped, TX inhibited and routing retained.") :
                               new_rig && live ? "Rig activated with default RX/TX/PTT chain on the current graph page." :
                               live ? "Rig backend/type/VFO changes reloaded live; other rigs and graph preserved." :
                               new_rig && !live ? "Rig settings saved; backend startup failed. Check server logs." :
                               "Backend configuration saved but isolated live reload failed; rig remains halted for TX safety.");
         }
         if (!audio_dirty) {
            /* Refresh the authoritative rig inventory after BOTH new and
             * existing backend edits. Otherwise an edited Hamlib model
             * appears to revert because the dialog reuses stale rows.
             * The graph is preserved while the inventory catches up. */
            /* A running backend is authoritative independently of graph
             * provisioning. Refresh the live rig catalog even when the
             * server could not lay out its default patchbay blocks. */
            guint page = (guint)g_ascii_strtoull(dict_get(row, "page", "0"), NULL, 10);
            if (new_rig && graph_ready && page) audio_active_page = page;
            const char *uuid = dict_get(row, "id", "");
            const gboolean choose_card = new_rig && graph_ready && page && *uuid &&
               strlen(uuid) < sizeof(audio_add_card_uuid) &&
               audio_add_card_alias[0] && !strcmp(profile, audio_add_card_profile) &&
               (!audio_add_card_owner[0] || !strcmp(audio_add_card_owner, audio_owner)) &&
               !strcmp(dict_get(row, "alias", ""), audio_add_card_alias);
            if (new_rig && graph_ready && *uuid && !choose_card)
               g_strlcpy(audio_place_rig_uuid, uuid, sizeof(audio_place_rig_uuid));
            if (choose_card) {
               g_strlcpy(audio_add_card_uuid, uuid, sizeof(audio_add_card_uuid));
               audio_add_card_page = page;
               audio_add_card_deadline = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
            } else {
               audio_add_card_clear();
            }
            audio_fetch(NULL, NULL);
            if (choose_card) {
               audio_add_card_timer = g_timeout_add(100, audio_add_card_after_rig, NULL);
            }
            if (new_rig && live && !graph_ready && audio_status)
               audio_status_set(
                                  "Rig started; routing blocks are pending. Check server routing logs.");
         }
         return TRUE;
      }
      if (g_strcmp0(profile, audio_profile) || g_strcmp0(selected(), audio_profile) || !row) {
         return TRUE;
      }
      if (!g_strcmp0(action, "rig")) {
         audio_rig_update(row);
         return TRUE;
      }
      if (!g_strcmp0(action, "modem")) {
         audio_modem_update(row);
         return TRUE;
      }

      return TRUE;
   }
   if (g_strcmp0(table, "server-routing")) {
      return FALSE;
   }
   if (!row || !editor || !*requested_profile || g_strcmp0(action, "snapshot") || g_strcmp0(profile, requested_profile) ||
       g_strcmp0(selected(), requested_profile)) {
      return TRUE;
   }
   const char *data = dict_get(row, "data", "");
   const char *rev = dict_get(row, "revision", "0");
   char *end = NULL;
   gint64 number = g_ascii_strtoll(rev, &end, 10);
   if (!end || *end || number < 0) {
      return TRUE;
   }
   current_revision = number;
   may_edit = !g_strcmp0(dict_get(row, "writable", "false"), "true");
   loaded = TRUE;
   gtk_widget_set_sensitive(save_button, may_edit);
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
   gtk_text_buffer_set_text(buffer, data, -1);
   gchar *title = g_strdup_printf("Revision: 0x%llx", (unsigned long long)current_revision);
   gtk_label_set_text(GTK_LABEL(revision_label), title);
   g_free(title);
   set_status(may_edit ? "Server graph loaded (owner/superadmin; inactive until runtime integration)"
                       : "Server graph loaded read-only; owner/superadmin required to edit");
   return TRUE;
}

/* Server pipeline topology is not exposed by rrserver yet. Keep the
 * second server tab and its cluster selector separate from the client
 * GStreamer pipeline model: displaying client elements here would imply
 * they belong to the selected server. */
/* Inventory is fetched from rrserver, not guessed from client GStreamer. */
static GtkWidget *pipeline_server, *pipeline_status, *pipeline_text;
static char pipeline_profile[128];
static GString *pipeline_buffer;
static void pipeline_fetch(GtkButton *button, gpointer user) {
   (void)button;
   (void)user;
   GtkWidget *entry = gtk_bin_get_child(GTK_BIN(pipeline_server));
   const char *profile = gtk_entry_get_text(GTK_ENTRY(entry));
   if (!profile || !*profile) {
      return;
   }
   g_strlcpy(pipeline_profile, profile, sizeof(pipeline_profile));
   if (!pipeline_buffer) {
      pipeline_buffer = g_string_new("");
   }
   g_string_truncate(pipeline_buffer, 0);
   gtk_label_set_text(GTK_LABEL(pipeline_text), "Requesting worker list…");
   if (routing_admin_command_event(pipeline_status, profile, "pipeline-inventory", "", NULL, NULL)) {
      gtk_label_set_text(GTK_LABEL(pipeline_status), "Request sent to the selected server");
   } else {
      pipeline_profile[0] = 0;
      gtk_label_set_text(GTK_LABEL(pipeline_status), "Unable to request pipelines");
   }
}
static void pipeline_changed(GtkComboBox *combo, gpointer data) {
   (void)combo;
   (void)data;
   pipeline_profile[0] = 0;
   if (pipeline_text) {
      gtk_label_set_text(GTK_LABEL(pipeline_text), "Refresh to inspect this server");
   }
}
static gboolean pipeline_result(const char *action, dict *row, const char *profile) {
   if (!pipeline_server || !row || !*pipeline_profile || g_strcmp0(profile, pipeline_profile)) {
      return TRUE;
   }
   GtkWidget *entry = gtk_bin_get_child(GTK_BIN(pipeline_server));
   if (g_strcmp0(gtk_entry_get_text(GTK_ENTRY(entry)), pipeline_profile)) {
      return TRUE;
   }
   if (!pipeline_buffer) {
      pipeline_buffer = g_string_new("");
   }
   if (!strcmp(action, "row")) {
      g_string_append_printf(pipeline_buffer, "%s   PID %s   IN %s B   OUT %s B   WARN %s   ERR %s\n", dict_get(row, "name", "?"), dict_get(row, "pid", "?"),
                             dict_get(row, "input_bytes", "0"), dict_get(row, "output_bytes", "0"), dict_get(row, "warnings", "0"),
                             dict_get(row, "errors", "0"));
      gtk_label_set_text(GTK_LABEL(pipeline_text), pipeline_buffer->str);
   } else if (!strcmp(action, "end")) {
      if (!pipeline_buffer->len) {
         gtk_label_set_text(GTK_LABEL(pipeline_text), "No running fwdsp pipeline workers on this server.");
      }
      gtk_label_set_text(GTK_LABEL(pipeline_status), "Live server worker inventory received (read-only)");
   }
   return TRUE;
}
GtkWidget *gtk_server_pipelines_page(void) {
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   gtk_container_set_border_width(GTK_CONTAINER(page), 8);
   GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   GtkWidget *label = gtk_label_new("Server:");
   pipeline_server = gtk_server_routing_server_selector();
   GtkWidget *refresh = gtk_button_new_with_label("Refresh Workers");
   gtk_widget_set_hexpand(pipeline_server, TRUE);
   gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(row), pipeline_server, TRUE, TRUE, 0);
   gtk_box_pack_start(GTK_BOX(row), refresh, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(page), row, FALSE, FALSE, 0);
   GtkWidget *note = gtk_label_new("Running fwdsp processors on the selected server. "
                                   "This is live server state; editing and device selection will be added "
                                   "after the server publishes validated pipeline recipes.");
   gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
   gtk_label_set_xalign(GTK_LABEL(note), 0.);
   gtk_box_pack_start(GTK_BOX(page), note, FALSE, FALSE, 4);
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   pipeline_text = gtk_label_new("Choose a server, then Refresh Workers");
   rr_gtk_status_watch(pipeline_text,"gtk.server-pipelines.inventory",LOG_CRAZY);
   gtk_label_set_selectable(GTK_LABEL(pipeline_text), TRUE);
   gtk_label_set_xalign(GTK_LABEL(pipeline_text), 0.);
   gtk_label_set_yalign(GTK_LABEL(pipeline_text), 0.);
   gtk_container_add(GTK_CONTAINER(scroll), pipeline_text);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(page), scroll, TRUE, TRUE, 0);
   pipeline_status = gtk_label_new("");
   rr_gtk_status_watch(pipeline_status,"gtk.server-pipelines",LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(pipeline_status), 0.);
   gtk_box_pack_start(GTK_BOX(page), pipeline_status, FALSE, FALSE, 0);
   g_signal_connect(refresh, "clicked", G_CALLBACK(pipeline_fetch), NULL);
   g_signal_connect(pipeline_server, "changed", G_CALLBACK(pipeline_changed), NULL);
   return page;
}

/* RustyScript and the Properties dialog operate on the same staged graph.
 * No operation in this adapter directly changes the server's live graph. */
static bool server_graph_property_probe(const rr_property_descriptor_t *descriptor,void *user) {
   (void)descriptor;
   *(bool *)user=true;
   return false;
}
const rr_block_property_provider_t *gtk_server_routing_property_provider(const char *id) {
   if(!audio_loaded||!audio_document||!id) return NULL;
   bool found=false;
   rr_audio_route_document_property_provider.foreach(audio_document,id,
      server_graph_property_probe,&found);
   return found ? &rr_audio_route_document_property_provider : NULL;
}
void *gtk_server_routing_property_owner(const char *id) {
   return gtk_server_routing_property_provider(id) ? audio_document : NULL;
}
gboolean gtk_server_routing_property_can_write(const char *id) {
   return gtk_server_routing_property_provider(id) && audio_editable &&
      !*audio_pending_kind && !g_strcmp0(selected(),audio_profile);
}
void gtk_server_routing_property_changed(const char *id) {
   if(!gtk_server_routing_property_can_write(id)) return;
   audio_dirty=TRUE;
   audio_size_canvas();
   audio_history_capture();
}

/* One descriptor-driven GTK editor for every document-owned block. Widgets
 * are allocated dynamically; there is no fixed field-count or type catalog. */

/* One editor for every supported scalar property type. Integers are rendered
 * as text to preserve their entire native width (GtkSpinButton is double). */
typedef struct {
   char *name;
   char *original_string;
   val_type_t type;
   dict_value_t original;
   GtkWidget *widget;
   gboolean writable;
} graph_property_editor_row_t;
typedef struct {
   const rr_block_property_provider_t *provider;
   void *document;
   const char *id;
   GtkWidget *grid;
   GPtrArray *rows;
} graph_property_editor_t;
static void graph_property_editor_row_free(gpointer ptr) {
   graph_property_editor_row_t *row=ptr;
   if(!row) return;
   g_free(row->name);
   g_free(row->original_string);
   g_free(row);
}
static bool graph_property_integer_type(val_type_t type) {
   switch(type) {
      case VAL_CHAR: case VAL_INT: case VAL_UINT: case VAL_LONG: case VAL_ULONG:
      case VAL_LLONG: case VAL_ULLONG:return true;
      default:return false;
   }
}
static char *graph_property_integer_text(val_type_t type,const dict_value_t *value) {
   switch(type) {
      case VAL_CHAR:return g_strdup_printf("%d",(int)value->c);
      case VAL_INT:return g_strdup_printf("%d",value->i);
      case VAL_UINT:return g_strdup_printf("%u",value->ui);
      case VAL_LONG:return g_strdup_printf("%" G_GINT64_FORMAT,(gint64)value->l);
      case VAL_ULONG:return g_strdup_printf("%" G_GUINT64_FORMAT,(guint64)value->ul);
      case VAL_LLONG:return g_strdup_printf("%" G_GINT64_FORMAT,(gint64)value->ll);
      case VAL_ULLONG:return g_strdup_printf("%" G_GUINT64_FORMAT,(guint64)value->ull);
      default:return NULL;
   }
}
static bool graph_property_parse_integer(const char *text,val_type_t type,dict_value_t *out) {
   if(!text || !*text || !out) return false;
   errno=0;
   char *end=NULL;
   if(type==VAL_UINT || type==VAL_ULONG || type==VAL_ULLONG) {
      if(*text=='-') return false;
      guint64 value=g_ascii_strtoull(text,&end,10);
      if(errno==ERANGE || end==text || *end) return false;
      switch(type) {
         case VAL_UINT:if(value>UINT_MAX) return false;out->ui=(unsigned)value;break;
         case VAL_ULONG:if(value>ULONG_MAX) return false;out->ul=(unsigned long)value;break;
         case VAL_ULLONG:out->ull=(unsigned long long)value;break;
         default:return false;
      }
   } else {
      gint64 value=g_ascii_strtoll(text,&end,10);
      if(errno==ERANGE || end==text || *end) return false;
      switch(type) {
         case VAL_CHAR:if(value<CHAR_MIN||value>CHAR_MAX) return false;out->c=(char)value;break;
         case VAL_INT:if(value<INT_MIN||value>INT_MAX) return false;out->i=(int)value;break;
         case VAL_LONG:if(value<LONG_MIN||value>LONG_MAX) return false;out->l=(long)value;break;
         case VAL_LLONG:out->ll=(long long)value;break;
         default:return false;
      }
   }
   return true;
}
static int graph_property_store(dict *values,const char *key,val_type_t type,const dict_value_t *v) {
   switch(type) {
      case VAL_STR:return dict_add(values,key,v->s);
      case VAL_BOOL:return dict_add_bool(values,key,v->i!=0);
      case VAL_CHAR:return dict_add_char(values,key,v->c);
      case VAL_INT:return dict_add_int(values,key,v->i);
      case VAL_UINT:return dict_add_uint(values,key,v->ui);
      case VAL_LONG:return dict_add_long(values,key,v->l);
      case VAL_ULONG:return dict_add_ulong(values,key,v->ul);
      case VAL_LLONG:return dict_add_llong(values,key,v->ll);
      case VAL_ULLONG:return dict_add_ullong(values,key,v->ull);
      case VAL_FLOAT:return dict_add_float(values,key,v->f);
      case VAL_DOUBLE:return dict_add_double(values,key,v->d);
      default:return -1;
   }
}
static bool graph_property_equal(val_type_t type,const dict_value_t *a,const dict_value_t *b) {
   switch(type) {
      case VAL_STR:return !g_strcmp0(a->s,b->s);
      case VAL_BOOL:case VAL_INT:return a->i==b->i;
      case VAL_CHAR:return a->c==b->c;
      case VAL_UINT:return a->ui==b->ui;
      case VAL_LONG:return a->l==b->l;
      case VAL_ULONG:return a->ul==b->ul;
      case VAL_LLONG:return a->ll==b->ll;
      case VAL_ULLONG:return a->ull==b->ull;
      case VAL_FLOAT:return a->f==b->f;
      case VAL_DOUBLE:return a->d==b->d;
      default:return false;
   }
}
static bool graph_property_editor_visit(const rr_property_descriptor_t *p,void *user) {
   graph_property_editor_t *ctx=user;
   if(!p || !p->name || !p->readable) return true;
   rr_property_snapshot_t state={0};
   if(!ctx->provider->read(ctx->document,ctx->id,p->name,&state)) return false;
   if(!state.known || !state.available || state.value_type!=p->type) return true;
   graph_property_editor_row_t *row=g_new0(graph_property_editor_row_t,1);
   if(!row) return false;
   row->name=g_strdup(p->name);
   row->type=p->type;
   row->writable=p->writable;
   row->original=state.value;
   if(p->type==VAL_STR) {
      row->original_string=g_strdup(state.value.s?state.value.s:"");
      row->original.s=row->original_string;
   }
   const char *label_text=p->label?p->label:p->name;
   gchar *label=p->unit?g_strdup_printf("%s (%s)",label_text,p->unit):g_strdup(label_text);
   GtkWidget *title=gtk_label_new(label);
   g_free(label);
   gtk_label_set_xalign(GTK_LABEL(title),0.);
   gtk_grid_attach(GTK_GRID(ctx->grid),title,0,(gint)ctx->rows->len,1,1);
   GtkWidget *widget=NULL;
   if(p->type==VAL_BOOL) {
      widget=gtk_check_button_new();
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget),state.value.i!=0);
   } else if(p->type==VAL_STR && !g_strcmp0(p->editor,"color")) {
      /* GtkColorButton creates its own transient GtkDialog, which cannot
       * receive responses while this properties form owns an MDI grab.
       * Embed an expandable chooser instead; the surrounding form owns
       * the only OK/Cancel response and the transaction remains atomic. */
      GtkWidget *expander=gtk_expander_new("Choose color");
      widget=gtk_color_chooser_widget_new();
      GdkRGBA color={.red=1.,.green=1.,.blue=1.,.alpha=1.};
      if(state.value.s) (void)gdk_rgba_parse(&color,state.value.s);
      gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(widget),&color);
      gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(widget),TRUE);
      gtk_container_add(GTK_CONTAINER(expander),widget);
      gtk_widget_set_sensitive(expander,p->writable);
      if(p->description) gtk_widget_set_tooltip_text(expander,p->description);
      row->widget=widget;
      gtk_grid_attach(GTK_GRID(ctx->grid),expander,1,(gint)ctx->rows->len,1,1);
      g_ptr_array_add(ctx->rows,row);
      return true;
   } else if(p->type==VAL_STR && p->enum_values) {
      widget=gtk_combo_box_text_new();
      gchar **options=g_strsplit(p->enum_values," ",-1);
      for(guint i=0;options[i];i++) if(*options[i])
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(widget),options[i],options[i]);
      if(state.value.s && !gtk_combo_box_set_active_id(GTK_COMBO_BOX(widget),state.value.s)) {
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(widget),state.value.s,state.value.s);
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(widget),state.value.s);
      }
      g_strfreev(options);
   } else if(p->type==VAL_STR || graph_property_integer_type(p->type)) {
      widget=gtk_entry_new();
      gchar *value=p->type==VAL_STR?g_strdup(state.value.s?state.value.s:""):
         graph_property_integer_text(p->type,&state.value);
      gtk_entry_set_text(GTK_ENTRY(widget),value?value:"");
      g_free(value);
   } else if(p->type==VAL_DOUBLE || p->type==VAL_FLOAT) {
      double low=-1000000.,high=1000000.,step=1.;
      double current=p->type==VAL_DOUBLE?state.value.d:state.value.f;
      if(p->type==VAL_DOUBLE) {
         if(p->has_min) low=p->minimum.d;
         if(p->has_max) high=p->maximum.d;
         if(p->has_step) step=p->step.d;
      } else {
         if(p->has_min) low=p->minimum.f;
         if(p->has_max) high=p->maximum.f;
         if(p->has_step) step=p->step.f;
      }
      if(!p->has_min || !p->has_max || !isfinite(low) || !isfinite(high) || low>=high) {
         widget=gtk_entry_new();
         gchar value[G_ASCII_DTOSTR_BUF_SIZE];
         g_ascii_dtostr(value,sizeof(value),current);
         gtk_entry_set_text(GTK_ENTRY(widget),value);
      } else {
         widget=gtk_spin_button_new_with_range(low,high,step>0.?step:1.);
         guint digits=step>0. && step<1.?MIN(15,(guint)ceil(-log10(step))+1):0;
         gtk_spin_button_set_digits(GTK_SPIN_BUTTON(widget),digits);
         gtk_spin_button_set_value(GTK_SPIN_BUTTON(widget),current);
      }
   }
   if(!widget) {
      g_free(row->name);g_free(row->original_string);g_free(row);
      return false;
   }
   row->widget=widget;
   if(p->description) gtk_widget_set_tooltip_text(widget,p->description);
   gtk_widget_set_sensitive(widget,p->writable);
   gtk_grid_attach(GTK_GRID(ctx->grid),widget,1,(gint)ctx->rows->len,1,1);
   g_ptr_array_add(ctx->rows,row);
   return true;
}
static gboolean graph_property_editor_collect(const graph_property_editor_t *ctx,dict *changes) {
   for(guint i=0;i<ctx->rows->len;i++) {
      const graph_property_editor_row_t *row=g_ptr_array_index(ctx->rows,i);
      if(!row->writable) continue;
      dict_value_t value={0};
      gchar *temporary=NULL;
      gboolean valid=TRUE;
      switch(row->type) {
         case VAL_BOOL:
            value.i=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(row->widget))!=FALSE;break;
         case VAL_STR:
            if(GTK_IS_COLOR_CHOOSER(row->widget)) {
               GdkRGBA color;
               gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(row->widget),&color);
               temporary=gdk_rgba_to_string(&color);
               value.s=temporary;
            } else if(GTK_IS_COMBO_BOX(row->widget))
               value.s=gtk_combo_box_get_active_id(GTK_COMBO_BOX(row->widget));
            else value.s=gtk_entry_get_text(GTK_ENTRY(row->widget));
            valid=value.s!=NULL;
            break;
         case VAL_DOUBLE:case VAL_FLOAT: {
            double number=0.;
            if(GTK_IS_SPIN_BUTTON(row->widget)) {
               gtk_spin_button_update(GTK_SPIN_BUTTON(row->widget));
               number=gtk_spin_button_get_value(GTK_SPIN_BUTTON(row->widget));
            } else {
               const char *source=gtk_entry_get_text(GTK_ENTRY(row->widget));
               char *end=NULL;errno=0;
               number=g_ascii_strtod(source,&end);
               valid=end!=source && !*end && errno!=ERANGE;
            }
            valid=valid && isfinite(number);
            if(row->type==VAL_DOUBLE) value.d=number;
            else {
               valid=valid && fabs(number)<=FLT_MAX;
               value.f=(float)number;
            }
            break;
         }
         default:
            valid=graph_property_integer_type(row->type) &&
               graph_property_parse_integer(gtk_entry_get_text(GTK_ENTRY(row->widget)),row->type,&value);
            break;
      }
      if(valid && !graph_property_equal(row->type,&value,&row->original)) {
         rr_property_descriptor_t d={0};
         valid=ctx->provider->describe(ctx->document,ctx->id,row->name,&d) &&
            rr_block_property_validate(&d,row->type,&value)==RR_CONTROL_OK &&
            graph_property_store(changes,row->name,row->type,&value)==0;
      }
      g_free(temporary);
      if(!valid) {
         gtk_widget_grab_focus(row->widget);
         return FALSE;
      }
   }
   return TRUE;
}
static gboolean gtk_block_properties_edit_binding(
   const char *id,GtkWidget *parent,rr_block_property_binding_t binding) {
   const rr_block_property_provider_t *provider=binding.provider;
   void *document=binding.owner;
   if(!provider || !id) return FALSE;
   /* Build the actual property inventory first. A fixed 420x560
    * scroller made even empty/read-only blocks look like huge forms. */
   GtkWidget *grid=gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid),6);
   gtk_grid_set_column_spacing(GTK_GRID(grid),12);
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   graph_property_editor_t ctx={.provider=provider,.document=document,.id=id,
      .grid=grid,.rows=g_ptr_array_new_with_free_func(graph_property_editor_row_free)};
   bool ok=ctx.rows && provider->foreach(document,id,graph_property_editor_visit,&ctx);
   if(!ok) {
      if(ctx.rows) g_ptr_array_free(ctx.rows,TRUE);
      gtk_widget_destroy(grid);
      return FALSE;
   }
   gboolean editable=FALSE;
   for(guint i=0;i<ctx.rows->len;i++) {
      const graph_property_editor_row_t *row=g_ptr_array_index(ctx.rows,i);
      if(row->writable) {
         editable=TRUE;
         break;
      }
   }
   GtkWidget *top=parent?gtk_widget_get_toplevel(parent):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Block Properties",
      GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      editable?"_Cancel":"_Close",editable?GTK_RESPONSE_CANCEL:GTK_RESPONSE_CLOSE,
      NULL);
   if(editable) {
      gtk_dialog_add_button(GTK_DIALOG(dialog),"_OK",GTK_RESPONSE_OK);
   }
   GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   if(!ctx.rows->len) {
      gtk_widget_destroy(grid);
      GtkWidget *message=gtk_label_new(
         "This block has no editable properties. Its behavior is controlled "
         "by its graph inputs, outputs and connected blocks.");
      gtk_label_set_line_wrap(GTK_LABEL(message),TRUE);
      gtk_label_set_max_width_chars(GTK_LABEL(message),55);
      gtk_label_set_xalign(GTK_LABEL(message),0.);
      gtk_widget_set_margin_start(message,12);
      gtk_widget_set_margin_end(message,12);
      gtk_widget_set_margin_top(message,10);
      gtk_widget_set_margin_bottom(message,10);
      gtk_box_pack_start(GTK_BOX(content),message,FALSE,FALSE,0);
   } else {
      /* Shared MDI viewport is the only overflow container, for both
       * short and long Local/Remote property forms. */
      gtk_box_pack_start(GTK_BOX(content),grid,FALSE,FALSE,0);
   }
   if(binding.can_write && !binding.can_write(id,binding.userdata))
      gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog),GTK_RESPONSE_OK,FALSE);
   gtk_widget_show_all(content);
   gboolean accepted=FALSE;
   while(editable &&
         rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),parent?parent:audio_canvas)==GTK_RESPONSE_OK) {
      dict *changes=dict_new();
      rr_control_result_t result=RR_CONTROL_INVALID;
      gboolean has_changes=FALSE;
      if(changes && graph_property_editor_collect(&ctx,changes)) {
         int position=0;
         const char *key=NULL;
         dict_value_t value={0};
         val_type_t type=VAL_END;
         has_changes=dict_enumerate_typed(changes,position,&key,&value,&type)>=0;
         result=has_changes?rr_block_properties_configure(
            provider,document,id,changes,NULL,NULL):RR_CONTROL_OK;
      }
      dict_free(changes);
      if(result==RR_CONTROL_OK || result==RR_CONTROL_PENDING) {
         if(has_changes && binding.changed) binding.changed(id,binding.userdata);
         accepted=TRUE;
         break;
      }
      GtkWidget *error=gtk_message_dialog_new(GTK_WINDOW(dialog),GTK_DIALOG_MODAL,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Server graph property changes were rejected (status %d)",(int)result);
      rr_gtk_mdi_dialog_run(GTK_DIALOG(error), audio_canvas);
      gtk_widget_destroy(error);
   }
   if(!editable) {
      (void)rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),parent?parent:audio_canvas);
   }
   g_ptr_array_free(ctx.rows,TRUE);
   gtk_widget_destroy(dialog);
   return accepted;
}
gboolean gtk_block_properties_edit(const rr_block_property_provider_t *provider,
   void *owner,const char *id,GtkWidget *parent) {
   return gtk_block_properties_edit_binding(id,parent,
      (rr_block_property_binding_t){.provider=provider,.owner=owner});
}
gboolean gtk_block_properties_dialog(const char *id,GtkWidget *parent) {
   if (!id || !*id) {
      return FALSE;
   }
   /* The modal loop may process graph refresh/removal events. A control
    * or canvas menu can supply a borrowed instance ID. Keep our own copy
    * until the editor has finished. */
   char *stable_id = g_strdup(id);
   rr_block_property_binding_t binding = {0};
   gboolean accepted = rr_block_property_resolve(stable_id, &binding) &&
      gtk_block_properties_edit_binding(stable_id, parent, binding);
   g_free(stable_id);
   return accepted;
}
static void audio_graph_properties_menu(GtkMenuItem *item,gpointer unused) {
   (void)unused;
   gtk_block_properties_dialog(g_object_get_data(G_OBJECT(item),"graph-property-id"),audio_canvas);
}
static void audio_graph_properties_append(GtkWidget *menu,const char *id) {
   rr_block_property_binding_t binding={0};
   if(!id||!rr_block_property_resolve(id,&binding)) return;
   GtkWidget *item=gtk_menu_item_new_with_label("Properties");
   g_object_set_data_full(G_OBJECT(item),"graph-property-id",g_strdup(id),g_free);
   g_signal_connect(item,"activate",G_CALLBACK(audio_graph_properties_menu),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
}

gboolean gtk_server_routing_apply_staged(void) {
   if(!audio_loaded||!audio_document||!audio_editable||!audio_dirty ||
      !*audio_profile||g_strcmp0(selected(),audio_profile)||*audio_pending_kind)
      return FALSE;
   audio_save(NULL,NULL);
   return !strcmp(audio_pending_kind,"routing");
}
