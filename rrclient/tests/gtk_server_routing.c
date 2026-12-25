// SPDX-License-Identifier: GPL-2.0-only
/* Real server-routing UI state, hit tests, revision ownership and staged
 * per-rig PCM patchbay changes. No physical rig, display server or PTT. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <gtk/gtk.h>
#include <librustyaxe/core.h>
#include <librustyui/confirm.h>
#include <rrclient/gtk/gtk.graph.h>
static unsigned graph_draw_calls, graph_draw_nodes, graph_draw_edges;
static double ic_inside_spare_x[2],ic_inside_spare_y[2];
static double graph_wire_sag;
static gboolean auto_highlight;
gboolean rr_gtk_routing_auto_highlight_get(void) {
   return auto_highlight;
}
void rr_gtk_routing_auto_highlight_set(gboolean value) {
   auto_highlight = value;
}
void rr_gtk_graph_draw_highlight(cairo_t *cr, const rr_gtk_graph_node_t *nodes, guint count, const rr_gtk_graph_edge_t *edges, guint links) {
   (void)cr;
   (void)nodes;
   (void)count;
   (void)edges;
   (void)links;
}
void rr_gtk_routing_wire_sag_set(double sag) {
   graph_wire_sag = sag;
}
/* Shared renderer accepts appearance settings without reading host cfg. */
void rr_gtk_graph_set_appearance(const char *style, const char *detail) {
   (void)style;
   (void)detail;
}
void rr_gtk_graph_set_wire_sag(double sag) {
   graph_wire_sag = sag;
}
double rr_gtk_graph_wire_sag(void) {
   return graph_wire_sag;
}
static gboolean fixture_rackbay;
void rr_gtk_graph_set_rackbay_style(gboolean enabled) {
   fixture_rackbay = enabled;
}
gboolean rr_gtk_graph_rackbay_style(void) {
   return fixture_rackbay;
}
/* Standalone GTK fixture: the production collision algorithm lives in
 * gtk.graph.c and is exercised separately by the geometry checks. */
gboolean rr_gtk_graph_shove(rr_gtk_graph_shove_box_t *boxes, guint count, double dx, double dy, double gap, double limit_x, double limit_y) {
   (void)gap;
   for (guint i = 0; i < count; i++) {
      if (!boxes[i].selected) {
         continue;
      }
      double nx = boxes[i].x + dx, ny = boxes[i].y + dy;
      if (nx < 0 || ny < 0 || nx + boxes[i].w > limit_x || ny + boxes[i].h > limit_y) {
         return FALSE;
      }
      boxes[i].x = nx;
      boxes[i].y = ny;
   }
   return TRUE;
}
gboolean rr_gtk_graph_trunk_node(const rrui_trunk_block_t *trunk, rr_gtk_graph_node_t *node, rr_gtk_graph_port_t *ports, guint capacity) {
   if (!trunk || !node || !ports || !trunk->count || trunk->count > capacity) {
      return FALSE;
   }
   memset(node, 0, sizeof(*node));
   node->x = trunk->x;
   node->y = trunk->y;
   node->title = trunk->is_a ? "Trunk A" : "Trunk B";
   node->detail = trunk->label;
   node->ports = ports;
   node->port_count = (guint)trunk->count;
   node->trunk_rows = (guint)trunk->count;
   for (guint i = 0; i < trunk->count; i++) {
      ports[i] = (rr_gtk_graph_port_t){.name = trunk->pins[i].label,
                                       .output = trunk->pins[i].direction == RRS_PATCH_OUTPUT,
                                       .x = trunk->pins[i].x,
                                       .y = trunk->pins[i].y,
                                       .unbound = trunk->pins[i].spare};
   }
   return TRUE;
}
gboolean rr_gtk_graph_trunk_label_edit(GtkWindow *parent, const char *current,
                                       char output[RRS_PATCH_TRUNK_LABEL_MAX]) {
   (void)parent;
   (void)current;
   g_strlcpy(output, "Audio / CAT trunk", RRS_PATCH_TRUNK_LABEL_MAX);
   return TRUE;
}
void rr_gtk_graph_draw(cairo_t *cr, const rr_gtk_graph_node_t *nodes, guint node_count, const rr_gtk_graph_edge_t *edges, guint edge_count) {
   (void)cr;
   assert(nodes && edges);
   graph_draw_calls++;
   graph_draw_nodes = node_count;
   graph_draw_edges = edge_count;
   /* Inside the typed IC is one trunk-shaped interface with a SPARE on
    * each side. The outside package gets exactly its two exposed sockets. */
   if(node_count && nodes[0].title &&
      !strcmp(nodes[0].title,"IC Interface")) {
      assert(nodes[0].compound_symbol);
      assert(nodes[0].port_count>=2 && nodes[0].port_count<=64);
      assert(nodes[0].trunk_rows==nodes[0].port_count);
      guint named=0,spare_left=0,spare_right=0;
      for(guint i=0;i<nodes[0].port_count;i++) {
         const rr_gtk_graph_port_t *pin=&nodes[0].ports[i];
         if(!strcmp(pin->name,"SPARE")) {
            assert(pin->unbound);
            const guint side=pin->output?1:0;
            ic_inside_spare_x[side]=nodes[0].x+pin->x;
            ic_inside_spare_y[side]=nodes[0].y+pin->y;
            if(side) spare_right++;else spare_left++;
         } else {
            assert(!pin->unbound);
            named++;
         }
      }
      assert(named==nodes[0].port_count-2 &&
         spare_left==1 && spare_right==1);
   }
}
/* This UI-only fixture stubs the graph library. Layout geometry is
 * independently tested by test_graph_auto_layout.sh against gtk.graph.c. */
void rr_gtk_graph_draw_foreground(cairo_t *cr, const rr_gtk_graph_node_t *nodes, guint n, const rr_gtk_graph_edge_t *edges, guint links) {
   rr_gtk_graph_draw(cr, nodes, n, edges, links);
}
void rr_gtk_graph_auto_layout(rr_gtk_graph_node_t *nodes, guint count, const rr_gtk_graph_edge_t *edges, guint links, double gap_x, double gap_y) {
   (void)edges;
   (void)links;
   for (guint i = 0; i < count; i++) {
      if (nodes[i].hidden) {
         continue;
      }
      nodes[i].x = 40. + (i % 5u) * (RR_GTK_GRAPH_NODE_W + gap_x);
      nodes[i].y = 40. + (i / 5u) * (RR_GTK_GRAPH_NODE_H + gap_y);
   }
}
gboolean rr_gtk_graph_hit(const rr_gtk_graph_node_t *nodes, guint count, double x, double y, double radius, rr_gtk_graph_hit_t *hit) {
   for (guint n = count; n > 0; n--) {
      const rr_gtk_graph_node_t *node = &nodes[n - 1];
      for (guint p = 0; p < node->port_count; p++) {
         const rr_gtk_graph_port_t *port = &node->ports[p];
         if (port->disabled) {
            continue;
         }
         if (hypot(node->x + port->x - x, node->y + port->y - y) <= radius) {
            *hit = (rr_gtk_graph_hit_t){.node = n - 1, .port = p, .on_port = TRUE};
            return TRUE;
         }
      }
   }
   for (guint n = count; n > 0; n--) {
      const rr_gtk_graph_node_t *node = &nodes[n - 1];
      if (x >= node->x && y >= node->y && x < node->x + RR_GTK_GRAPH_NODE_W && y < node->y + RR_GTK_GRAPH_NODE_H) {
         *hit = (rr_gtk_graph_hit_t){.node = n - 1};
         return TRUE;
      }
   }
   return FALSE;
}
/* The standalone UI fixture has no live client database. Keep settings
 * isolated in memory while retaining the real routing editor behavior. */
static GHashTable *test_settings;
char *rrclient_database_setting_get(const char *key) {
   return test_settings ? g_strdup(g_hash_table_lookup(test_settings, key)) : NULL;
}
bool rrclient_database_setting_set(const char *key, const char *value) {
   if (!test_settings) {
      test_settings = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
   }
   if (!key || !value) {
      return false;
   }
   g_hash_table_replace(test_settings, g_strdup(key), g_strdup(value));
   return true;
}
/* These GTK menu constructors are deliberately equivalent to the shared
 * graph helpers; this isolated fixture already stubs drawing/hit-testing. */
GtkWidget *rr_gtk_graph_toolbar_new(void) {
   GtkWidget *flow = gtk_flow_box_new();
   gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
   return flow;
}
void rr_gtk_graph_annotation_toolbar(GtkFlowBox *flow, const GdkRGBA *color, double width, GCallback tool, GCallback paint, GCallback stroke,
                                     GPtrArray *items) {
   (void)tool;
   (void)paint;
   (void)stroke;
   GtkWidget *button = gtk_radio_button_new_with_label(NULL, "Select");
   gtk_flow_box_insert(flow, button, -1);
   if (items) {
      g_ptr_array_add(items, gtk_widget_get_parent(button));
   }
   GtkWidget *cb = gtk_color_button_new_with_rgba(color);
   gtk_flow_box_insert(flow, cb, -1);
   if (items) {
      g_ptr_array_add(items, gtk_widget_get_parent(cb));
   }
   GtkWidget *spin = gtk_spin_button_new_with_range(.5, 30., .5);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), width);
   gtk_flow_box_insert(flow, spin, -1);
   if (items) {
      g_ptr_array_add(items, gtk_widget_get_parent(spin));
   }
}
GtkWidget *rr_gtk_graph_menu_category(GtkWidget *parent, const char *label) {
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   GtkWidget *submenu = gtk_menu_new();
   gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), submenu);
   gtk_menu_shell_append(GTK_MENU_SHELL(parent), item);
   return submenu;
}
GtkWidget *rr_gtk_graph_menu_item(GtkWidget *parent, const char *label, GCallback callback, gpointer user) {
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   if (callback) {
      g_signal_connect(item, "activate", callback, user);
   }
   gtk_menu_shell_append(GTK_MENU_SHELL(parent), item);
   return item;
}

GtkWidget *rr_gtk_graph_annotations_menu(GtkWidget *parent, GCallback activate, gpointer user) {
   GtkWidget *submenu = rr_gtk_graph_menu_category(parent, "Annotations");
   static const char *labels[] = {"Select / Move", "Pencil", "Divider", "Box", "Text Note", "Section", "Eraser", "Color…", "Stroke Width…"};
   for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
      if (i == 7) {
         gtk_menu_shell_append(GTK_MENU_SHELL(submenu), gtk_separator_menu_item_new());
      }
      GtkWidget *item = rr_gtk_graph_menu_item(submenu, labels[i], activate, user);
      g_object_set_data(G_OBJECT(item), "mark-tool-action", GUINT_TO_POINTER(i + 1));
   }
   return submenu;
}
static gboolean allow_confirmation = TRUE;
static gboolean test_confirm(GtkWindow *parent, const rrui_confirm_spec_t *spec) {
   (void)parent;
   assert(rrui_confirm_valid(spec));
   assert(spec->severity == RRUI_CONFIRM_PRIVILEGED);
   return allow_confirmation;
}
#define rr_gtk_confirm_operation test_confirm
static char autojoin_profile[128], autojoin_room[128];
static unsigned autojoin_count;
bool rrclient_room_request_join_on_server(const char *profile, const char *room) {
   g_strlcpy(autojoin_profile, profile, sizeof(autojoin_profile));
   g_strlcpy(autojoin_room, room, sizeof(autojoin_room));
   autojoin_count++;
   return true;
}
#include <rrclient/gtk/gtk.server-routing.c>
/* The server editor uses application-wide presentation helpers supplied by
 * Routing and the GTK hotkey controller. Keep this headless fixture focused
 * on SrvRouting state rather than linking a second full patchbay frontend. */
static gboolean fixture_wire_knob;
void rr_gtk_routing_shadows_get(double *bs, double *bo, double *ws, double *wo) {
   if (bs) *bs = 1.;
   if (bo) *bo = 4.;
   if (ws) *ws = 1.;
   if (wo) *wo = 3.;
}
void rr_gtk_routing_shadows_set(double bs, double bo, double ws, double wo) {
   (void)bs; (void)bo; (void)ws; (void)wo;
}
gboolean rr_gtk_routing_shadows_enabled_get(void) {
   return TRUE;
}
void rr_gtk_routing_shadows_enabled_set(gboolean enabled) {
   (void)enabled;
}
void rr_gtk_routing_wire_style_restore(void) {
}
void rr_gtk_routing_wire_style_controls(GtkWidget *box) {
   (void)box;
}
double rr_gtk_routing_wire_sag_get(void) {
   return graph_wire_sag;
}
gboolean gtk_patchbay_wire_knob_visible(void) {
   return fixture_wire_knob;
}
void gtk_patchbay_wire_knob_set_visible(gboolean visible) {
   fixture_wire_knob = visible;
}
bool rr_hotkey_register(const char *id, const char *label, const char *keys,
                        const char *windows, const char *owner,
                        rr_hotkey_handler_t handler, void *data) {
   (void)id; (void)label; (void)keys; (void)windows;
   (void)owner; (void)handler; (void)data;
   return true;
}
gboolean gtk_hotkey_dispatch_canvas(GtkWidget *widget, GdkEventKey *event) {
   (void)widget; (void)event;
   return FALSE;
}
/* The real digit VFO is linked into rrclient; this standalone patchbay test
 * stubs its widget surface while verifying admin request payloads below. */
GType gtk_freq_entry_get_type(void) {
   return GTK_TYPE_BOX;
}
GtkWidget *gtk_freq_entry_new(int digits) {
   (void)digits;
   return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
}
void gtk_freq_entry_set_frequency(GtkFreqEntry *fe, unsigned long hz) {
   (void)fe;
   (void)hz;
}
unsigned long gtk_freq_entry_get_frequency(GtkFreqEntry *fe) {
   (void)fe;
   return 0;
}
void gtk_freq_entry_set_tune_callback(GtkFreqEntry *fe, GtkFreqTuneFunc fn, void *user) {
   (void)fe;
   (void)fn;
   (void)user;
}

static char last_profile[128], last_action[64], last_tail[16384];
static char last_mesh_owner[37];
static unsigned requests, status_subscriptions, status_unsubscriptions;
static char last_status_rate[32];
static gboolean selector_b_known = TRUE, selector_a_online = TRUE;
static const char *fixture_active_server = "node-a";
static rrconn_t selector_a = {.is_ws = true, .authenticated = true};
static rrconn_t selector_b = {.is_ws = true, .authenticated = true};
const char *rrclient_connection_iter(unsigned i) {
   return i == 0 ? "node-a" : i == 1 && selector_b_known ? "node-b" : NULL;
}
rrconn_t *rrclient_connection_find(const char *name) {
   if (!g_strcmp0(name, "node-a")) {
      return &selector_a;
   }
   if (!g_strcmp0(name, "node-b") && selector_b_known) {
      return &selector_b;
   }
   return NULL;
}
int rrclient_connection_state(const char *name) {
   if (!g_strcmp0(name, "node-a")) {
      return selector_a_online ? 1 : 0;
   }
   if (!g_strcmp0(name, "node-b")) {
      return selector_b_known ? 1 : 0;
   }
   return 0;
}
const char *gtk_admin_selected_profile(void) {
   return "node-a";
}
const char *rrclient_selected_server(void) {
   return fixture_active_server;
}
bool gtk_admin_command_event(GtkWidget *label, const char *profile, const char *action, const char *tail, const char *target, dict *fields) {
   (void)label;
   (void)target;
   g_strlcpy(last_mesh_owner, fields ? dict_get(fields, "mesh.owner", "") : "",
             sizeof(last_mesh_owner));
   g_strlcpy(last_profile, profile ? profile : "", sizeof(last_profile));
   g_strlcpy(last_action, action ? action : "", sizeof(last_action));
   g_strlcpy(last_tail, tail ? tail : "", sizeof(last_tail));
   if (!g_strcmp0(action, "audio-routing-subscribe")) {
      status_subscriptions++;
      g_strlcpy(last_status_rate, tail ? tail : "", sizeof(last_status_rate));
   } else if (!g_strcmp0(action, "audio-routing-unsubscribe")) {
      status_unsubscriptions++;
   }
   requests++;
   return true;
}
gchar *rr_logic_canvas_export(void) {
   return g_strdup("graph");
}
gboolean rr_logic_canvas_import(const char *text) {
   (void)text;
   return TRUE;
}
bool rr_control_graph_text_validate(const char *text, char **error) {
   (void)error;
   return text && *text;
}
static void choose(const char *name) {
   gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(server_entry))), name);
}
static void audio_reply(const char *profile, const char *revision, gboolean writable, gboolean remote, gboolean serial) {
   rr_audio_route_document_t *document = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_init(document);
   document->defaults.remote_rx = remote;
   document->defaults.serial_rx = serial;
   char *data = rr_audio_route_document_format(document);
   assert(data);
   g_free(document);
   dict *row = dict_new();
   dict_add(row, "revision", revision);
   dict_add(row, "writable", writable ? "true" : "false");
   dict_add(row, "data", data);
   assert(gtk_server_routing_result("server-audio-routing", "snapshot", row, profile));
   dict_free(row);
   g_free(data);
}
static void rig_reply(const char *profile, const char *id, const char *alias) {
   dict *row = dict_new();
   dict_add(row, "id", id);
   dict_add(row, "alias", alias);
   dict_add(row, "backend_type", "hamlib");
   dict_add(row, "capture_device", "alsa_input.rig0");
   dict_add(row, "playback_device", "alsa_output.rig0");
   dict_add(row, "rx_capable", "true");
   dict_add(row, "tx_capable", "true");
   dict_add(row, "device_rate_hz", "48000");
   assert(gtk_server_routing_result("server-audio-routing", "rig", row, profile));
   dict_free(row);
}
static void modem_reply(const char *profile, const char *rig_uuid, gboolean online, gboolean pcm_output) {
   dict *row = dict_new();
   dict_add(row, "id", "modem.test-fwdsp");
   dict_add(row, "name", "test-fwdsp");
   dict_add(row, "rig_uuid", rig_uuid);
   dict_add(row, "online", online ? "true" : "false");
   dict_add(row, "pcm_output_available", pcm_output ? "true" : "false");
   assert(gtk_server_routing_result("server-audio-routing", "modem", row, profile));
   dict_free(row);
}
static void drag_wire(guint source, guint destination, gboolean reverse, gboolean remove) {
   server_audio_view_t graph;
   server_audio_view_build(&graph);
   assert(source < SB_COUNT && destination < SB_COUNT);
   const rr_gtk_graph_node_t *src = &graph.nodes[source];
   const rr_gtk_graph_node_t *dst = &graph.nodes[destination];
   const rr_gtk_graph_port_t *out = NULL, *in = NULL;
   for (guint p = 0; p < src->port_count; p++) {
      if (src->ports[p].output && !src->ports[p].disabled) {
         out = &src->ports[p];
         break;
      }
   }
   for (guint p = 0; p < dst->port_count; p++) {
      if (!dst->ports[p].output && !dst->ports[p].disabled) {
         in = &dst->ports[p];
         break;
      }
   }
   assert(out && in);
   GdkEventButton press = {0}, release = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = (reverse ? dst->x + in->x : src->x + out->x) * audio_zoom;
   press.y = (reverse ? dst->y + in->y : src->y + out->y) * audio_zoom;
   release.type = GDK_BUTTON_RELEASE;
   release.button = GDK_BUTTON_PRIMARY;
   release.state = remove ? GDK_CONTROL_MASK : 0;
   release.x = (reverse ? src->x + out->x : dst->x + in->x) * audio_zoom;
   release.y = (reverse ? src->y + out->y : dst->y + in->y) * audio_zoom;
   server_audio_view_clear(&graph);
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   assert(audio_canvas_release(audio_canvas, &release, NULL));
}
/* The TX HQ mixer has three ports, with L OUT at y=44 (not 56). */
/* PTT admission is an inhibit-only rig-backend property, never a key-down command. */
static void toggle_authorized_ptt(void) {
   GtkWidget *item = gtk_menu_item_new();
   g_object_set_data(G_OBJECT(item), "rig", GUINT_TO_POINTER(1));
   audio_menu_ptt_gate(GTK_MENU_ITEM(item), NULL);
   gtk_widget_destroy(item);
}
static void double_click_wire(guint from, guint to) {
   server_audio_view_t view;
   server_audio_view_build(&view);
   gint edge_index = -1;
   for (guint i = 0; i < view.edge_count; i++) {
      if (view.edges[i].from == from && view.edges[i].to == to) {
         edge_index = (gint)i;
         break;
      }
   }
   assert(edge_index >= 0);
   const rr_gtk_graph_node_t *a = &view.nodes[from];
   const rr_gtk_graph_node_t *b = &view.nodes[to];
   const rr_gtk_graph_port_t *out = audio_wire_port(a, TRUE, 0);
   const rr_gtk_graph_port_t *in = audio_wire_port(b, FALSE, 0);
   double x0 = a->x + (out ? out->x : RR_GTK_GRAPH_NODE_W);
   double y0 = a->y + (out ? out->y : 56.);
   double x1 = b->x + (in ? in->x - 8. : -9.);
   double y1 = b->y + (in ? in->y : 56.);
   GdkEventButton event = {0};
   event.type = GDK_2BUTTON_PRESS;
   event.button = GDK_BUTTON_PRIMARY;
   gboolean found = FALSE;
   for (unsigned t = 15; t <= 85; t += 5) {
      double x, y;
      rr_patchbay_wire_point(x0, y0, x1, y1, rr_gtk_graph_wire_sag(), (double)t / 100., &x, &y);
      rr_gtk_graph_hit_t block;
      if (rr_gtk_graph_hit(view.nodes, view.count, x, y, 13., &block) || audio_wire_hit(&view, x, y) != edge_index) {
         continue;
      }
      event.x = x * audio_zoom;
      event.y = y * audio_zoom;
      found = TRUE;
      break;
   }
   assert(found);
   server_audio_view_clear(&view);
   assert(audio_canvas_press(audio_canvas, &event, NULL));
}
static void drag_to_modem_input(gboolean remove) {
   double sx, sy, dx, dy;
   guint rig_index = 0;
   audio_block_position(0, SB_GAIN_SERIAL, &sx, &sy);
   assert(audio_modem_position(0, &dx, &dy, &rig_index));
   assert(rig_index == 0);
   GdkEventButton press = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = (sx + 145.6) * audio_zoom;
   press.y = (sy + 56.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   GdkEventButton release = {0};
   release.button = GDK_BUTTON_PRIMARY;
   release.state = remove ? GDK_CONTROL_MASK : 0;
   release.x = (dx + 14.4) * audio_zoom;
   release.y = (dy + 56.) * audio_zoom;
   assert(audio_canvas_release(audio_canvas, &release, NULL));
}
static void drag_modem_wire(guint destination, gboolean remove) {
   double sx, sy, dx, dy;
   guint rig_index = 0;
   assert(audio_modem_position(0, &sx, &sy, &rig_index));
   assert(rig_index == 0);
   audio_block_position(0, destination, &dx, &dy);
   GdkEventButton press = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = (sx + 145.6) * audio_zoom;
   press.y = (sy + 56.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   GdkEventButton release = {0};
   release.button = GDK_BUTTON_PRIMARY;
   release.state = remove ? GDK_CONTROL_MASK : 0;
   release.x = (dx + 14.4) * audio_zoom;
   release.y = (dy + 56.) * audio_zoom;
   assert(audio_canvas_release(audio_canvas, &release, NULL));
}
static void drag_block(void) {
   double x, y;
   audio_block_position(0, SB_GAIN_CODEC, &x, &y);
   GdkEventButton press = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = x + 60.;
   press.y = y + 70.;
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   GdkEventMotion motion = {0};
   motion.state = GDK_BUTTON1_MASK;
   motion.x = x + 98.;
   motion.y = y + 103.;
   assert(audio_canvas_motion(audio_canvas, &motion, NULL));
   GdkEventButton release = {0};
   release.button = GDK_BUTTON_PRIMARY;
   release.x = motion.x;
   release.y = motion.y;
   assert(audio_canvas_release(audio_canvas, &release, NULL));
   rr_audio_route_rig_t *rig = audio_edit_override("a1234567-1234-1234-1234-123456789abc");
   assert(rig && rig->placed[SB_GAIN_CODEC]);
   assert(rig->x[SB_GAIN_CODEC] == x + 38.);
   assert(rig->y[SB_GAIN_CODEC] == y + 33.);
}
/* A click on the rig title is a group gesture; a subsequent plain
 * child-body click detaches that child from the implicit selection. */
static void drag_rig_title_then_child(void) {
   server_audio_view_t v;
   server_audio_view_build(&v);
   double title_x=0., title_y=0.;
   gboolean title_found=FALSE;
   /* Each spatial island has its own label; search the neighborhood of
    * each owned block rather than assuming every island shares a top row. */
   for (guint i=0;i<v.count && !title_found;i++) {
      if (v.nodes[i].hidden || rig_visual_owner(&v,i)!=1) continue;
      for (double ty=v.nodes[i].y-72.;ty<v.nodes[i].y+12. && !title_found;ty+=4.) {
         for (double tx=v.nodes[i].x-48.;tx<v.nodes[i].x+RR_GTK_GRAPH_NODE_W+48.;tx+=4.) {
            rr_gtk_graph_hit_t block;
            if (audio_rig_group_at(&v,tx,ty,NULL,1)==0 &&
                !rr_gtk_graph_hit(v.nodes,v.count,tx,ty,13.,&block)) {
               title_x=tx; title_y=ty;
               title_found=TRUE;
               break;
            }
         }
      }
   }
   server_audio_view_clear(&v);
   assert(title_found);
   GdkEventButton title={0};
   title.type=GDK_BUTTON_PRESS;
   title.button=GDK_BUTTON_PRIMARY;
   title.x=title_x*audio_zoom;
   title.y=title_y*audio_zoom;
   assert(audio_canvas_press(audio_canvas,&title,NULL));
   assert(audio_rig_title_selection);
   assert(audio_selected_nodes[SB_RIG] && audio_selected_nodes[SB_GAIN_CODEC]);
   assert(audio_drag_node>=0);
   double rig_x=0., rig_y=0., gain_x=0., gain_y=0.;
   audio_block_position(0,SB_RIG,&rig_x,&rig_y);
   audio_block_position(0,SB_GAIN_CODEC,&gain_x,&gain_y);
   GdkEventMotion title_move={0};
   title_move.state=GDK_BUTTON1_MASK;
   title_move.x=title.x+40.*audio_zoom;
   title_move.y=title.y+24.*audio_zoom;
   assert(audio_canvas_motion(audio_canvas,&title_move,NULL));
   GdkEventButton title_up={0};
   title_up.button=GDK_BUTTON_PRIMARY;
   title_up.x=title_move.x; title_up.y=title_move.y;
   assert(audio_canvas_release(audio_canvas,&title_up,NULL));
   double new_rig_x=0.,new_rig_y=0.,new_gain_x=0.,new_gain_y=0.;
   audio_block_position(0,SB_RIG,&new_rig_x,&new_rig_y);
   audio_block_position(0,SB_GAIN_CODEC,&new_gain_x,&new_gain_y);
   assert(new_rig_x>rig_x && new_gain_x>gain_x);
   assert(new_rig_x-rig_x==new_gain_x-gain_x);
   assert(new_rig_y-rig_y==new_gain_y-gain_y);

   GdkEventButton child={0};
   child.type=GDK_BUTTON_PRESS;
   child.button=GDK_BUTTON_PRIMARY;
   child.x=(new_gain_x+60.)*audio_zoom;
   child.y=(new_gain_y+70.)*audio_zoom;
   assert(audio_canvas_press(audio_canvas,&child,NULL));
   assert(audio_selected_nodes[SB_GAIN_CODEC] && !audio_selected_nodes[SB_RIG]);
   assert(!audio_rig_title_selection && audio_drag_node==SB_GAIN_CODEC);
   GdkEventMotion child_move={0};
   child_move.state=GDK_BUTTON1_MASK;
   child_move.x=child.x+24.*audio_zoom;
   child_move.y=child.y+16.*audio_zoom;
   assert(audio_canvas_motion(audio_canvas,&child_move,NULL));
   GdkEventButton child_up={0};
   child_up.button=GDK_BUTTON_PRIMARY;
   child_up.x=child_move.x; child_up.y=child_move.y;
   assert(audio_canvas_release(audio_canvas,&child_up,NULL));
   double alone_x=0.,alone_y=0.,rig_still_x=0.,rig_still_y=0.;
   audio_block_position(0,SB_GAIN_CODEC,&alone_x,&alone_y);
   audio_block_position(0,SB_RIG,&rig_still_x,&rig_still_y);
   assert(alone_x!=new_gain_x || alone_y!=new_gain_y);
   assert(rig_still_x==new_rig_x && rig_still_y==new_rig_y);
}
/* Backend and authorization widgets must use stable rig layout slots 0/14.
 * Exercise real drag events, not just model serialization. */
static void drag_control_block(guint slot) {
   double x = 0., y = 0.;
   audio_block_position(0, slot, &x, &y);
   GdkEventButton press = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = (x + 60.) * audio_zoom;
   press.y = (y + 70.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   assert(audio_drag_node == (gint)slot);
   GdkEventMotion motion = {0};
   motion.state = GDK_BUTTON1_MASK;
   motion.x = press.x + 28. * audio_zoom;
   motion.y = press.y + 22. * audio_zoom;
   assert(audio_canvas_motion(audio_canvas, &motion, NULL));
   GdkEventButton release = {0};
   release.type = GDK_BUTTON_RELEASE;
   release.button = GDK_BUTTON_PRIMARY;
   release.x = motion.x;
   release.y = motion.y;
   assert(audio_canvas_release(audio_canvas, &release, NULL));
   const rr_audio_route_rig_t *rig = audio_override("a1234567-1234-1234-1234-123456789abc");
   assert(rig && rig->placed[slot]);
   assert(rig->x[slot] == x + 28. && rig->y[slot] == y + 22.);
}
/* Selection, synchronized movement and panning use only local GTK state.
 * A graph save still requires the explicit revision-checked Apply action. */
static void drag_selected_blocks(void) {
   GdkEventKey select = {0};
   select.state = GDK_CONTROL_MASK;
   select.keyval = GDK_KEY_a;
   assert(audio_canvas_key(audio_canvas, &select, NULL));
   assert(audio_selected_nodes[SB_GAIN_CODEC]);
   assert(audio_selected_nodes[SB_TX_HQ]);
   double x, y, px, py;
   audio_block_position(0, SB_GAIN_CODEC, &x, &y);
   audio_block_position(0, SB_TX_HQ, &px, &py);
   GdkEventButton press = {0};
   press.type = GDK_BUTTON_PRESS;
   press.button = GDK_BUTTON_PRIMARY;
   press.x = (x + 60.) * audio_zoom;
   press.y = (y + 70.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &press, NULL));
   GdkEventMotion motion = {0};
   motion.state = GDK_BUTTON1_MASK;
   motion.x = press.x + 40. * audio_zoom;
   motion.y = press.y + 28. * audio_zoom;
   assert(audio_canvas_motion(audio_canvas, &motion, NULL));
   GdkEventButton release = {0};
   release.button = GDK_BUTTON_PRIMARY;
   release.x = motion.x;
   release.y = motion.y;
   assert(audio_canvas_release(audio_canvas, &release, NULL));
   double x2, y2, px2, py2;
   audio_block_position(0, SB_GAIN_CODEC, &x2, &y2);
   audio_block_position(0, SB_TX_HQ, &px2, &py2);
   assert(x2 == x + 40. && y2 == y + 28.);
   assert(px2 == px + 40. && py2 == py + 28.);
   select.state = 0;
   select.keyval = GDK_KEY_Escape;
   assert(audio_canvas_key(audio_canvas, &select, NULL));
   assert(!audio_selected_nodes[SB_GAIN_CODEC]);
   assert(!audio_selected_nodes[SB_TX_HQ]);

   GdkEventButton pan = {0};
   pan.type = GDK_BUTTON_PRESS;
   pan.button = GDK_BUTTON_MIDDLE;
   pan.x_root = 100.;
   pan.y_root = 100.;
   assert(audio_canvas_press(audio_canvas, &pan, NULL));
   assert(audio_panning);
   GdkEventMotion pan_motion = {0};
   pan_motion.state = GDK_BUTTON2_MASK;
   pan_motion.x_root = 80.;
   pan_motion.y_root = 70.;
   assert(audio_canvas_motion(audio_canvas, &pan_motion, NULL));
   pan.type = GDK_BUTTON_RELEASE;
   assert(audio_canvas_release(audio_canvas, &pan, NULL));
   assert(!audio_panning);
}
int main(void) {
   /* Portable plugin pad descriptors must expand REQUEST templates into
    * individually addressable IC terminals, never into hidden tee wires. */
   rr_compound_graph_t *tee_ports=rr_compound_graph_new();
   assert(tee_ports && rr_compound_graph_set_page_type(
      tee_ports,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(tee_ports,"split","gst:tee","gst"));
   assert(rr_gtk_typed_install_pads(tee_ports,"split",
      "sink,0,0;src_%u,1,1;",2)==3);
   assert(rr_gtk_typed_install_pads(tee_ports,"split",
      "sink,0,0;src_%u,1,1;",2)==0);
   assert(rr_compound_graph_port_count(tee_ports)==3);
   rr_compound_port_view_t discovered={0};
   assert(rr_compound_graph_port_at(tee_ports,1,&discovered));
   assert(discovered.output && !strcmp(discovered.port_id,"src_0"));
   assert(rr_compound_graph_port_at(tee_ports,2,&discovered));
   assert(discovered.output && !strcmp(discovered.port_id,"src_1"));
   assert(rr_gtk_typed_install_pads(tee_ports,"split",
      "invalid,0,0,7,EXTRA;",2)==0);
   rr_compound_graph_free(tee_ports);
   rr_compound_graph_t *gr_ports=rr_compound_graph_new();
   assert(gr_ports && rr_compound_graph_set_page_type(
      gr_ports,RR_COMPOUND_PAGE_GNURADIO));
   assert(rr_compound_graph_add_native(gr_ports,"demod","gr:demod","gr"));
   assert(rr_gtk_typed_install_pads(gr_ports,"demod",
      "iq_in,0,0,7;audio_out,1,0,8;",2)==2);
   assert(rr_compound_graph_port_at(gr_ports,0,&discovered));
   assert(discovered.signal_type==7 && !discovered.output);
   assert(rr_compound_graph_port_at(gr_ports,1,&discovered));
   assert(discovered.signal_type==8 && discovered.output);
   rr_compound_graph_free(gr_ports);
   /* Even a newly created, otherwise empty GST page has a usable
    * inside IC Interface with its two editor SPAREs. Outside definitions
    * remain empty until an explicit exposure is accepted. */
   char initial_error[256]={0};
   char *empty_page=rr_gtk_typed_page_ensure(
      NULL,99,RR_AUDIO_PAGE_GSTREAMER,initial_error,sizeof(initial_error));
   assert(empty_page);
   rr_compound_catalog_t *empty_cat=rr_compound_catalog_parse(
      empty_page,initial_error,sizeof(initial_error));
   assert(empty_cat);
   const rr_compound_graph_t *empty_graph=rr_compound_catalog_graph(
      empty_cat,"page.99");
   assert(empty_graph && rr_compound_graph_interface_count(empty_graph)==0);
   assert(rr_compound_graph_port_count(empty_graph)==0);
   rr_compound_catalog_free(empty_cat);
   rr_compound_catalog_text_free(empty_page);
   /* Typed pages expose pins and add internal wires directly from Add.
    * Publishing one reusable definition must never start a worker or
    * synthesize an external PCM cable. */
   rr_compound_catalog_t *icdefs=rr_compound_catalog_new();
   rr_compound_graph_t *inside=rr_compound_graph_new();
   assert(icdefs && inside);
   assert(rr_compound_graph_set_page_type(
      inside,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(inside,"filt0","gst:volume","gst"));
   assert(rr_compound_graph_add_native(inside,"filt1","gst:volume","gst"));
   assert(rr_gtk_typed_install_pads(inside,"filt0",
      "sink,0,0;src,1,0;",0)==2);
   assert(rr_gtk_typed_install_pads(inside,"filt1",
      "sink,0,0;src,1,0;",0)==2);
   char ic_error[256]={0};
   assert(rr_compound_catalog_publish(icdefs,"page.7",1,inside,
      ic_error,sizeof(ic_error)));
   char *ictext=rr_compound_catalog_format(icdefs);
   assert(ictext);
   char *changed=rr_gtk_typed_page_expose_pin(ictext,7,
      RR_AUDIO_PAGE_GSTREAMER,"filt0","sink",FALSE,
      ic_error,sizeof(ic_error));
   assert(changed);
   rr_compound_catalog_text_free(ictext);
   ictext=changed;
   changed=rr_gtk_typed_page_expose_pin(ictext,7,
      RR_AUDIO_PAGE_GSTREAMER,"filt1","src",TRUE,
      ic_error,sizeof(ic_error));
   assert(changed);
   rr_compound_catalog_text_free(ictext);
   ictext=changed;
   const rr_gtk_typed_wire_choice_t connection={
      .src="filt0",.out="src",.dst="filt1",.in="sink"};
   changed=rr_gtk_typed_page_connect(ictext,7,
      RR_AUDIO_PAGE_GSTREAMER,&connection,ic_error,sizeof(ic_error));
   assert(changed);
   rr_compound_catalog_text_free(ictext);
   ictext=changed;
   cairo_surface_t *ic_surface=cairo_image_surface_create(
      CAIRO_FORMAT_ARGB32,1200,750);
   cairo_t *ic_cr=cairo_create(ic_surface);
   rr_gtk_typed_page_draw(ic_cr,ictext,7,RR_AUDIO_PAGE_GSTREAMER,FALSE);
   assert(graph_draw_nodes==3 && graph_draw_edges==3);
   gboolean output=FALSE;
   assert(rr_gtk_typed_page_spare_hit(ictext,7,RR_AUDIO_PAGE_GSTREAMER,
      ic_inside_spare_x[0],ic_inside_spare_y[0],&output) && output);
   assert(rr_gtk_typed_page_spare_hit(ictext,7,RR_AUDIO_PAGE_GSTREAMER,
      ic_inside_spare_x[1],ic_inside_spare_y[1],&output) && !output);
   assert(!rr_gtk_typed_page_spare_hit(ictext,7,RR_AUDIO_PAGE_GSTREAMER,
      ic_inside_spare_x[0]+120.,ic_inside_spare_y[0],&output));
   cairo_destroy(ic_cr);
   cairo_surface_destroy(ic_surface);
   rr_compound_catalog_t *reloaded=rr_compound_catalog_parse(
      ictext,ic_error,sizeof(ic_error));
   assert(reloaded);
   const rr_compound_graph_t *public_ic=
      rr_compound_catalog_graph(reloaded,"page.7");
   assert(public_ic &&
      rr_compound_graph_interface_count(public_ic)==2 &&
      rr_compound_graph_wire_count(public_ic)==1);
   rr_compound_catalog_free(reloaded);
   /* Two placements of the same IC must be two distinct root instances;
    * editing either runtime's state cannot key off the shared definition. */
   char first_ic[RR_COMPOUND_NAME_MAX]={0};
   char second_ic[RR_COMPOUND_NAME_MAX]={0};
   changed=rr_gtk_typed_local_ic_place(ictext,1,"page.7",
      120.,100.,first_ic,sizeof(first_ic),ic_error,sizeof(ic_error));
   assert(changed && first_ic[0]);
   rr_compound_catalog_text_free(ictext);
   ictext=changed;
   changed=rr_gtk_typed_local_ic_place(ictext,1,"page.7",
      340.,100.,second_ic,sizeof(second_ic),ic_error,sizeof(ic_error));
   assert(changed && second_ic[0] && strcmp(first_ic,second_ic));
   rr_compound_catalog_text_free(ictext);
   ictext=changed;
   reloaded=rr_compound_catalog_parse(ictext,ic_error,sizeof(ic_error));
   assert(reloaded);
   const rr_compound_graph_t *outer=rr_compound_catalog_graph(
      reloaded,"page.1");
   assert(outer && rr_compound_graph_node_count(outer)==2);
   rr_compound_node_view_t one={0},two={0};
   assert(rr_compound_graph_node_at(outer,0,&one));
   assert(rr_compound_graph_node_at(outer,1,&two));
   assert(one.compound && two.compound &&
      !strcmp(one.definition_id,"page.7") &&
      !strcmp(two.definition_id,"page.7") &&
      strcmp(one.instance_id,two.instance_id) &&
      one.x==120. && two.x==340.);
   rr_compound_catalog_free(reloaded);
   rr_compound_catalog_free(icdefs);
   rr_compound_catalog_text_free(ictext);
   /* Sound card channel tabs must never overlap. Stereo playback input
    * pitch is the same as stereo capture output pitch; an eight-channel
    * device grows vertically without affecting a standard stereo node. */
   assert(audio_card_pin_y(1, 0) == RR_GTK_GRAPH_PIN_MONO_Y);
   assert(audio_card_pin_y(2, 0) == RR_GTK_GRAPH_PIN_L_Y);
   assert(audio_card_pin_y(2, 1) == RR_GTK_GRAPH_PIN_R_Y);
   assert(audio_card_pin_y(2, 1) - audio_card_pin_y(2, 0) >= 34.);
   assert(audio_card_visual_height(2, 2) == RR_GTK_GRAPH_COMPACT_H);
   assert(audio_card_visual_height(8, 2) > RR_GTK_GRAPH_NODE_H);
   rr_gtk_graph_port_t eight[8] = {0};
   for (unsigned lane = 0; lane < 8; lane++) {
      eight[lane].name = "CH";
      eight[lane].y = audio_card_pin_y(8, lane);
      eight[lane].signal = RR_GTK_GRAPH_SIGNAL_AUDIO;
   }
   rr_gtk_graph_node_t eight_channel = {.ports = eight, .port_count = 8};
   assert(rr_gtk_graph_node_height(&eight_channel) == audio_card_visual_height(8, 2));
   /* Server export now uses the graph document, not executable scripts. */
   rr_audio_route_document_t *fixture = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_init(fixture);
   gchar *encoded = rr_audio_route_document_format(fixture);
   assert(encoded);
   rr_audio_route_document_t *decoded = g_new0(rr_audio_route_document_t, 1);
   assert(rr_audio_route_document_parse(encoded, decoded, NULL, 0));
   gchar *roundtrip = rr_audio_route_document_format(decoded);
   assert(roundtrip && !strcmp(roundtrip, encoded));
   g_free(roundtrip);
   assert(!rr_audio_route_document_parse("dangerous();", decoded, NULL, 0));
   g_free(encoded);
   g_free(decoded);
   g_free(fixture);
   if (!gtk_init_check(NULL, NULL)) {
      puts("SKIP: GTK display unavailable");
      return 0;
   }
   /* An inactive tab must name its own target when its fetch expires. */
   graph_editor_state_t *timed_out = g_new0(graph_editor_state_t, 1);
   timed_out->fetch_status = gtk_label_new(NULL);
   g_object_ref_sink(timed_out->fetch_status);
   g_strlcpy(timed_out->fetch_profile, "node-a", sizeof(timed_out->fetch_profile));
   g_strlcpy(timed_out->fetch_owner, "00000000-0000-4000-8000-000000000001",
             sizeof(timed_out->fetch_owner));
   timed_out->focus_block_id = g_strdup("rig.alpha.mix.rx.hq");
   assert(audio_fetch_timed_out(timed_out) == G_SOURCE_REMOVE);
   const char *timeout_text = gtk_label_get_text(GTK_LABEL(timed_out->fetch_status));
   assert(strstr(timeout_text, "00000000-0000-4000-8000-000000000001 via node-a"));
   assert(strstr(timeout_text, "15 seconds") && strstr(timeout_text, "rig.alpha.mix.rx.hq"));
   assert(strstr(timeout_text, "relay") && strstr(timeout_text, "Refresh"));
   assert(!timed_out->focus_block_id);
   g_object_unref(timed_out->fetch_status);
   g_free(timed_out);
   /* Automatic SrvRouting keeps non-device page, wire and geometry
    * changes live without activating staged sound-card configuration. */
   audio_applied_devices = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_init(audio_applied_devices);
   audio_applied_devices->sink_count = 1;
   /* A v7 playback endpoint must belong to a real sound-card block. */
   audio_applied_devices->capture_count = 1;
   audio_applied_devices->captures[0].sink_ref = 1;
   g_strlcpy(audio_applied_devices->sinks[0].name, "pulse:confirmed",
             sizeof(audio_applied_devices->sinks[0].name));
   audio_applied_devices->sinks[0].channels = 2;
   audio_applied_devices->sinks[0].sample_rate_hz = 48000;
   audio_document = g_memdup2(audio_applied_devices, sizeof(*audio_document));
   audio_document->defaults.remote_rx = true;
   audio_document->sinks[0].x = 235.;
   g_strlcpy(audio_document->sinks[0].name, "pulse:unconfirmed",
             sizeof(audio_document->sinks[0].name));
   unsigned moved_page = 0;
   assert(rr_audio_route_page_add(audio_document, "Remote DSP", "", &moved_page));
   assert(rr_audio_route_page_move(audio_document, "rig.alpha.mix.rx.hq", moved_page));
   assert(audio_devices_changed());
   rr_audio_route_document_t *automatic = audio_automatic_document();
   assert(automatic);
   assert(automatic->defaults.remote_rx);
   assert(automatic->sinks[0].x == 235.);
   assert(!strcmp(automatic->sinks[0].name, "pulse:confirmed"));
   assert(rr_audio_route_page_of(automatic, "rig.alpha.mix.rx.hq") == moved_page);
   char *candidate_text = rr_audio_route_document_format(automatic);
   rr_audio_route_document_t *verified_auto = g_new0(rr_audio_route_document_t, 1);
   assert(candidate_text &&
          rr_audio_route_document_parse(candidate_text, verified_auto, NULL, 0));
   g_free(candidate_text);
   g_free(verified_auto);
   g_free(automatic);
   /* Adding a physical sink must never retarget an index-based cable in
    * the automatically applied revision. */
   audio_document->sink_count = 2;
   g_strlcpy(audio_document->sinks[1].name, "pulse:new-card",
             sizeof(audio_document->sinks[1].name));
   audio_document->sinks[1].channels = 2;
   audio_document->sinks[1].sample_rate_hz = 48000;
   automatic = audio_automatic_document();
   assert(automatic && automatic->sink_count == 1);
   assert(!strcmp(automatic->sinks[0].name, "pulse:confirmed"));
   assert(automatic->defaults.remote_rx);
   g_free(automatic);
   g_clear_pointer(&audio_document, g_free);
   g_clear_pointer(&audio_applied_devices, g_free);
   /* The Add Sound Device selector must retain the entire ALSA/Pulse
    * description, including suffixes after the old 36-character cutoff.
    * Its selected full name and endpoint ID must also remain readable. */
   GPtrArray *saved_inputs = audio_capture_devices;
   GPtrArray *saved_outputs = audio_playback_devices;
   audio_capture_devices = g_ptr_array_new_with_free_func(g_free);
   audio_playback_devices = g_ptr_array_new_with_free_func(g_free);
   server_pulse_device_t *alsa_device = g_new0(server_pulse_device_t, 1);
   g_strlcpy(alsa_device->backend, "alsa", sizeof(alsa_device->backend));
   g_strlcpy(alsa_device->name, "hw:CARD=MYLONGUSBDEVICE,DEV=0", sizeof(alsa_device->name));
   g_strlcpy(alsa_device->uri, "alsa://hw:CARD=MYLONGUSBDEVICE,DEV=0", sizeof(alsa_device->uri));
   g_strlcpy(alsa_device->description,
      "USB Audio Interface with a very long shared name — unique capture suffix 123",
      sizeof(alsa_device->description));
   g_ptr_array_add(audio_capture_devices, alsa_device);
   server_pulse_device_t *pulse_device = g_new0(server_pulse_device_t, 1);
   g_strlcpy(pulse_device->backend, "pulse", sizeof(pulse_device->backend));
   g_strlcpy(pulse_device->name, "alsa_output.usb_Long_Device_Name.analog-stereo", sizeof(pulse_device->name));
   g_strlcpy(pulse_device->uri, "pulse://alsa_output.usb_Long_Device_Name.analog-stereo", sizeof(pulse_device->uri));
   g_strlcpy(pulse_device->description,
      "PipeWire USB Audio Interface with a very long shared name — unique playback suffix 456",
      sizeof(pulse_device->description));
   g_ptr_array_add(audio_playback_devices, pulse_device);
   for (unsigned direction = 0; direction < 2; direction++) {
      const server_pulse_device_t *device = direction ? pulse_device : alsa_device;
      GtkWidget *combo = gtk_combo_box_text_new();
      GtkWidget *details = audio_picker_details_label(combo, direction == 0);
      audio_card_device_options(GTK_COMBO_BOX_TEXT(combo), !direction, device->uri);
      gchar *name = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
      assert(name && strstr(name, direction ? "suffix 456" : "suffix 123"));
      g_free(name);
      audio_picker_selection_details(GTK_COMBO_BOX(combo));
      assert(strstr(gtk_label_get_text(GTK_LABEL(details)), device->description));
      assert(strstr(gtk_label_get_text(GTK_LABEL(details)), device->name));
      gtk_widget_destroy(combo);
      gtk_widget_destroy(details);
   }
   g_ptr_array_unref(audio_capture_devices);
   g_ptr_array_unref(audio_playback_devices);
   audio_capture_devices = saved_inputs;
   audio_playback_devices = saved_outputs;
   GtkWidget *page = gtk_server_routing_page();
   assert(page && audio_canvas && audio_save_button);
   assert(audio_add_button && audio_add_page_button);
   assert(!gtk_widget_get_sensitive(audio_add_button));
   assert(!gtk_widget_get_sensitive(audio_add_page_button));
   /* The selector is refreshed from online, authenticated RustyRig profiles,
    * not the stale connection list captured when the page was constructed. */
   GtkTreeModel *servers = gtk_combo_box_get_model(GTK_COMBO_BOX(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 2);
   assert(!strcmp(selected(), "node-a"));
   /* Active connection changes must appear on tab activation, without
    * opening the combo box. Deliberate manual selections remain pinned. */
   fixture_active_server = "node-b";
   audio_page_mapped(page, NULL);
   assert(!strcmp(selected(), "node-b"));
   fixture_active_server = "node-a";
   audio_page_mapped(page, NULL);
   assert(!strcmp(selected(), "node-a"));
   selector_b_known = FALSE;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 1);
   selector_b_known = TRUE;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 2);
   selector_a_online = FALSE;
   audio_dirty = TRUE;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 1);
   assert(!strcmp(selected(), "node-a")); /* preserve a staged draft */
   audio_dirty = FALSE;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(!strcmp(selected(), "node-b"));
   selector_b.authenticated = false;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 0);
   assert(!*selected());
   selector_b.authenticated = true;
   selector_a_online = TRUE;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 2);
   assert(!strcmp(selected(), "node-a"));
   selector_b.is_ws = false;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 1);
   selector_b.is_ws = true;
   server_selector_refresh(GTK_COMBO_BOX_TEXT(server_entry));
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 2);
   /* A mesh alias is not a connection profile; owner UUID is routed
    * separately from the local authenticated session. */
   dict *mesh_node = dict_new();
   dict_add(mesh_node, "uuid", "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
   dict_add(mesh_node, "alias", "rplywv00");
   dict_add(mesh_node, "via", "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
   assert(gtk_server_routing_result("server-mesh-nodes", "begin", NULL, "node-a"));
   assert(gtk_server_routing_result("server-mesh-nodes", "row", mesh_node, "node-a"));
   assert(gtk_server_routing_result("server-mesh-nodes", "end", NULL, "node-a"));
   dict_free(mesh_node);
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 3);
   const routing_mesh_node_t *mesh = g_ptr_array_index(routing_mesh_nodes, 0);
   gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(server_entry))), mesh->label);
   assert(!strcmp(selected(), "node-a"));
   assert(!strcmp(routing_mesh_owner(), "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
   assert(routing_admin_command_event(NULL, selected(), "audio-routing-get", "", NULL, NULL));
   assert(!strcmp(last_profile, "node-a") && !strcmp(last_mesh_owner, mesh->owner));
   gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(server_entry))), "node-a");
   assert(!*routing_mesh_owner());
   assert(routing_admin_command_event(NULL, selected(), "audio-routing-get", "", NULL, NULL));
   assert(!*last_mesh_owner);
   /* Two transport profiles may both reach one UUID; never route the
    * selected target via the first matching profile. */
   mesh_node = dict_new();
   dict_add(mesh_node, "uuid", "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
   dict_add(mesh_node, "alias", "rplywv00");
   dict_add(mesh_node, "via", "bbbbbbbb-bbbb-4ccc-8ddd-eeeeeeeeeeee");
   assert(gtk_server_routing_result("server-mesh-nodes", "begin", NULL, "node-b"));
   assert(gtk_server_routing_result("server-mesh-nodes", "row", mesh_node, "node-b"));
   assert(gtk_server_routing_result("server-mesh-nodes", "end", NULL, "node-b"));
   dict_free(mesh_node);
   assert(gtk_tree_model_iter_n_children(servers, NULL) == 4);
   assert(gtk_server_routing_open_target("node-b",
          "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", "rplywv00"));
   assert(!strcmp(selected(), "node-b"));
   assert(!strcmp(routing_mesh_owner(), "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
   assert(routing_admin_command_event(NULL, selected(), "audio-routing-get", "", NULL, NULL));
   assert(!strcmp(last_profile, "node-b") &&
          !strcmp(last_mesh_owner, "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
   /* A signed response from another mesh node on the same transport
    * must never replace the active graph or its revision. */
   dict *stale = dict_new();
   dict_add(stale, "mesh.reply.owner", "bbbbbbbb-bbbb-4ccc-8ddd-eeeeeeeeeeee");
   dict_add(stale, "revision", "999999");
   dict_add(stale, "data", "not a valid graph");
   gint64 before_stale_revision = audio_revision;
   gboolean before_stale_loaded = audio_loaded;
   assert(gtk_server_routing_result("server-audio-routing", "snapshot", stale, "node-b"));
   assert(audio_revision == before_stale_revision && audio_loaded == before_stale_loaded);
   dict_free(stale);
   unsigned unsubscribed = status_unsubscriptions;
   unsigned subscribed = status_subscriptions;
   audio_view_subscription("node-b");
   assert(status_subscriptions == subscribed + 1 && !strcmp(last_mesh_owner,
          "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
   gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(server_entry))), "node-a");
   audio_view_subscription("node-a");
   assert(status_unsubscriptions == unsubscribed + 1);
   assert(status_subscriptions == subscribed + 2 && !*last_mesh_owner);
   /* Toolbar and empty-canvas context share the exact menu builder. */
   GtkWidget *add_menu = audio_add_menu_items();
   GList *categories = gtk_container_get_children(GTK_CONTAINER(add_menu));
   assert(g_list_length(categories) == 5);
   const char *expected_categories[] = {"Devices", "Audio", "External", "Routing", "Annotations"};
   for (guint i = 0; i < G_N_ELEMENTS(expected_categories); i++) {
      GtkWidget *category = g_list_nth_data(categories, i);
      assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(category)), expected_categories[i]));
   }
   GtkWidget *audio_category = g_list_nth_data(categories, 1);
   GtkWidget *audio_submenu = gtk_menu_item_get_submenu(GTK_MENU_ITEM(audio_category));
   GList *audio_actions = gtk_container_get_children(GTK_CONTAINER(audio_submenu));
   assert(g_list_length(audio_actions) == 4);
   assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(audio_actions, 0))), rrui_patch_audio_device_label(RRUI_PATCH_AUDIO_PHYSICAL)));
   assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(audio_actions, 1))), rrui_patch_audio_device_label(RRUI_PATCH_AUDIO_VIRTUAL)));
   assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(audio_actions, 2))), "Manage Sound Devices"));
   assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(audio_actions, 3))), "Tone Detector"));
   g_list_free(audio_actions);
   GtkWidget *annotation_category = g_list_nth_data(categories, 4);
   assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(annotation_category)), "Annotations"));
   GtkWidget *annotation_menu = gtk_menu_item_get_submenu(GTK_MENU_ITEM(annotation_category));
   GList *annotation_entries = gtk_container_get_children(GTK_CONTAINER(annotation_menu));
   assert(g_list_length(annotation_entries) == 10); /* tools, separator, style */
   GtkWidget *pencil = g_list_nth_data(annotation_entries, 1);
   g_signal_emit_by_name(pencil, "activate");
   assert(server_marks && server_marks->tool == RR_MARK_PEN);
   g_list_free(annotation_entries);
   g_list_free(categories);
   gtk_widget_destroy(add_menu);
   assert(server_marks && server_annotation_tools);
   assert(server_annotations_visible);
   rr_marks_checkpoint(server_marks);
   RRMark *note = rr_mark_new(RR_MARK_LABEL, 45., 55.);
   note->text = g_strdup("Server annotation");
   g_ptr_array_add(server_marks->items, note);
   server_annotations_set_visible(FALSE);
   assert(!server_annotations_visible);
   /* Actions remain visible without a dedicated annotation toolbar. */
   assert(server_annotation_tools && !gtk_widget_get_no_show_all(server_annotation_tools));
   assert(server_marks->items->len == 1);
   GdkEventButton locked_event = {0};
   locked_event.button = GDK_BUTTON_PRIMARY;
   locked_event.x = 45.;
   locked_event.y = 55.;
   assert(!server_mark_press(&locked_event));
   assert(server_marks->items->len == 1);
   server_annotations_set_visible(TRUE);
   assert(server_annotations_visible);
   assert(server_marks->items->len == 1);
   assert(!gtk_widget_get_sensitive(audio_save_button));
   assert(!strcmp(selected(), "node-a"));
   /* Opening the server subtab fetches the live graph, with no manual
    * Refresh click; the same path handles reopening an unloaded tab. */
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   gtk_container_add(GTK_CONTAINER(window), page);
   gtk_widget_show_all(window);
   while (gtk_events_pending()) {
      gtk_main_iteration();
   }
   /* The explicit mesh subscription above remains active when mapped.
    * Mapping an already subscribed tab must not create a duplicate. */
   assert(status_subscriptions == subscribed + 2 && !strcmp(last_status_rate, "1"));
   /* Earlier explicit mesh subscriptions/graph requests are included in
    * this counter; the mapped tab must end by fetching its graph. */
   assert(requests >= 2 && !strcmp(last_action, "audio-routing-get"));
   /* The rest of the fixture counts graph requests, independently of
    * the one initial mapped-tab telemetry subscription. */
   requests = 1;
   audio_reply("node-b", "2", TRUE, FALSE, FALSE);
   assert(!audio_loaded);
   assert(!gtk_widget_get_sensitive(audio_add_button));
   audio_reply("node-a", "3", TRUE, TRUE, FALSE);
   assert(audio_loaded && audio_editable && audio_revision == 3);
   assert(gtk_widget_get_sensitive(audio_add_button));
   assert(gtk_widget_get_sensitive(audio_add_page_button));
   rig_reply("node-a", "a1234567-1234-1234-1234-123456789abc", "rig0");
   assert(audio_rigs && audio_rigs->len == 1);
   /* A marquee begins only on empty space; selection survives the redraw.
    * Ctrl+Shift extends the previous selection, just like Client Routing. */
   server_audio_view_t marquee_view;
   server_audio_view_build(&marquee_view);
   assert(marquee_view.count >= 2);
   server_annotations_set_visible(FALSE);
   drag_rig_title_then_child();
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   double x0 = marquee_view.nodes[0].x, y0 = marquee_view.nodes[0].y;
   GdkEventButton marquee_down = {0};
   marquee_down.type = GDK_BUTTON_PRESS;
   marquee_down.button = GDK_BUTTON_PRIMARY;
   marquee_down.state = GDK_SHIFT_MASK;
   /* Rig-group frames extend beyond block bounds. Start outside the
    * group header rather than hitting the draggable green group frame. */
   marquee_down.x = (x0 - 96.) * audio_zoom;
   marquee_down.y = (y0 - 96.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &marquee_down, NULL));
   assert(audio_marquee_active);
   GdkEventMotion marquee_move = {0};
   marquee_move.state = GDK_BUTTON1_MASK;
   marquee_move.x = (x0 + RR_GTK_GRAPH_NODE_W + 8.) * audio_zoom;
   marquee_move.y = (y0 + RR_GTK_GRAPH_NODE_H + 8.) * audio_zoom;
   assert(audio_canvas_motion(audio_canvas, &marquee_move, NULL));
   assert(audio_selected_nodes[0]);
   GdkEventButton marquee_up = {0};
   marquee_up.type = GDK_BUTTON_RELEASE;
   marquee_up.button = GDK_BUTTON_PRIMARY;
   marquee_up.x = marquee_move.x;
   marquee_up.y = marquee_move.y;
   assert(audio_canvas_release(audio_canvas, &marquee_up, NULL));
   assert(!audio_marquee_active && audio_selected_nodes[0]);
   /* Shift alone replaces, while Ctrl+Shift preserves the original. */
   audio_marquee_active = TRUE;
   audio_marquee_additive = TRUE;
   memcpy(audio_marquee_base, audio_selected_nodes, sizeof(audio_marquee_base));
   guint next_visible = 1;
   while (next_visible < marquee_view.count && marquee_view.nodes[next_visible].hidden) {
      next_visible++;
   }
   assert(next_visible < marquee_view.count);
   audio_marquee_x0 = marquee_view.nodes[next_visible].x - 8.;
   audio_marquee_y0 = marquee_view.nodes[next_visible].y - 8.;
   audio_marquee_x1 = marquee_view.nodes[next_visible].x + RR_GTK_GRAPH_NODE_W + 8.;
   audio_marquee_y1 = marquee_view.nodes[next_visible].y +
                       rr_gtk_graph_node_height(&marquee_view.nodes[next_visible]) + 8.;
   audio_marquee_update();
   assert(audio_selected_nodes[0] && audio_selected_nodes[next_visible]);
   audio_marquee_end();
   memset(audio_selected_nodes, 0, sizeof(audio_selected_nodes));
   server_annotations_set_visible(TRUE);
   server_audio_view_clear(&marquee_view);
   const rr_server_audio_rig_view_t *backend_rig = g_ptr_array_index(audio_rigs, 0);
   assert(!strcmp(backend_rig->backend_type, "hamlib"));
   assert(!strcmp(backend_rig->capture_device, "alsa_input.rig0"));
   assert(!strcmp(backend_rig->playback_device, "alsa_output.rig0"));
   /* SDR inventory is server-scoped. A remote node's USB serials must
    * never show up in the selected node's device chooser. */
   dict *sdr_row = dict_new();
   dict_add(sdr_row, "serial", "00000042");
   dict_add(sdr_row, "manufacturer", "Generic");
   dict_add(sdr_row, "product", "RTL2832");
   assert(audio_sdr_inventory("begin", NULL, "node-a"));
   assert(audio_sdr_inventory("device", sdr_row, "node-b"));
   assert(audio_sdr_devices && audio_sdr_devices->len == 0);
   assert(audio_sdr_inventory("device", sdr_row, "node-a"));
   assert(audio_sdr_devices->len == 1);
   const server_sdr_device_t *sdr = g_ptr_array_index(audio_sdr_devices, 0);
   assert(!strcmp(sdr->serial, "00000042"));
   /* Hardware now comes exclusively from the owning server's catalog.
    * Add uses a non-editable chooser, never raw USB serial input. */
   GtkWidget *serial_picker = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_picker), "00000042", "Generic RTL2832 (00000042)");
   gtk_combo_box_set_active(GTK_COMBO_BOX(serial_picker), 0);
   assert(!strcmp(gtk_combo_box_get_active_id(GTK_COMBO_BOX(serial_picker)), "00000042"));
   assert(!gtk_combo_box_get_has_entry(GTK_COMBO_BOX(serial_picker)));
   gtk_widget_destroy(serial_picker);
   dict_free(sdr_row);
   /* Managed worker inventory remains server-scoped as well. Do not
    * open the modal status dialog during the headless GTK fixture. */
   dict *sdr_managed = dict_new();
   dict_add(sdr_managed, "name", "rtl0");
   dict_add(sdr_managed, "serial", "00000042");
   dict_add(sdr_managed, "rig_alias", "rig0");
   dict_add(sdr_managed, "center_hz", "146520000");
   dict_add(sdr_managed, "tune_hz", "146520000");
   dict_add(sdr_managed, "mode", "NFM");
   dict_add(sdr_managed, "online", "true");
   dict_add(sdr_managed, "connected", "true");
   assert(gtk_server_routing_result("server-sdr-config", "begin", NULL, "node-a"));
   assert(gtk_server_routing_result("server-sdr-config", "row", sdr_managed, "node-b"));
   assert(audio_sdr_status_rows && audio_sdr_status_rows->len == 0);
   assert(gtk_server_routing_result("server-sdr-config", "row", sdr_managed, "node-a"));
   assert(audio_sdr_status_rows->len == 1);
   assert(((server_sdr_status_t *)g_ptr_array_index(audio_sdr_status_rows, 0))->connected);
   dict_free(sdr_managed);
   cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1200, 580);
   cairo_t *cr = cairo_create(surface);
   rr_gtk_graph_set_wire_sag(16.);
   unsigned draws_before = graph_draw_calls;
   audio_draw(audio_canvas, cr, NULL);
   assert(graph_draw_calls == draws_before + 1);
   assert(graph_wire_sag == 16.); /* server canvas never rewrites local settings */
   assert(graph_draw_nodes == SB_COUNT);
   assert(graph_draw_edges > 0);
   server_audio_view_t view;
   server_audio_view_build(&view);
   assert(!strcmp(view.nodes[SB_NET_RX].title, "rig0.transport.rx"));
   assert(!strcmp(view.nodes[SB_NET_TX].title, "rig0.transport.tx"));
   assert(view.nodes[SB_NET_RX].io == RR_GTK_GRAPH_IO_SINK);
   assert(view.nodes[SB_NET_TX].io == RR_GTK_GRAPH_IO_SOURCE);
   /* The RX transport exposes the PCM sink plus an independent read-only
    * monitoring tap. Neither is an implicit TX path. */
   assert(view.nodes[SB_NET_RX].port_count == 2);
   assert(!view.nodes[SB_NET_RX].ports[0].output);
   assert(!strcmp(view.nodes[SB_NET_RX].ports[0].name, "RX TO NET"));
   assert(view.nodes[SB_NET_RX].ports[1].output);
   assert(!strcmp(view.nodes[SB_NET_RX].ports[1].name, "MONITOR"));
   assert(view.nodes[SB_NET_TX].port_count == 1 && view.nodes[SB_NET_TX].ports[0].output);
   assert(strstr(view.ids[SB_NET_RX], ".transport.rx"));
   assert(strstr(view.ids[SB_NET_TX], ".transport.tx"));
   for (guint e = 0; e < view.edge_count; e++) {
      const rr_gtk_graph_edge_t *wire = &view.edges[e];
      assert(!(wire->from == SB_NET_RX && wire->to == SB_NET_TX));
      assert(!(wire->from == SB_NET_RX && wire->to == SB_TX_16));
      assert(!(wire->from == SB_NET_TX && wire->to == SB_NET_RX));
   }
   /* Physical sound devices are only explicit blocks, never rig-owned slots. */
   assert(!strcmp(view.nodes[SB_RIG].title, "rig0.backend"));
   assert(view.nodes[SB_RIG].port_count == rr_audio_route_rig_control_port_count());
   assert(!strcmp(view.nodes[SB_RIG].ports[0].name, "PTT"));
   assert(view.nodes[SB_RIG].ports[0].x == 0.);
   assert(view.nodes[SB_RIG].ports[0].y == 68.);
   assert(view.nodes[SB_RIG].ports[1].x == RR_GTK_GRAPH_NODE_W);
   assert(view.nodes[SB_RIG].ports[1].y == 68.);
   /* The backend owns PTT; there is no separate Authorized PTT source node. */
   assert(view.count == SB_COUNT);
   /* All six backend control sockets remain on the rectangular block,
    * with matching input/output rows and no phantom pin below its edge. */
   for (guint pin_index = 0; pin_index < view.nodes[SB_RIG].port_count; pin_index++) {
      const rr_gtk_graph_port_t *pin = &view.nodes[SB_RIG].ports[pin_index];
      assert(pin->y >= 0. && pin->y <= RR_GTK_GRAPH_NODE_H);
      assert(pin->x == (pin->output ? RR_GTK_GRAPH_NODE_W : 0.));
   }
   assert(view.nodes[SB_RIG].ports[0].y == view.nodes[SB_RIG].ports[1].y);
   assert(view.nodes[SB_RIG].ports[3].y == view.nodes[SB_RIG].ports[5].y);
   assert(!strcmp(view.nodes[SB_RIG].ports[1].name, "COS"));
   assert(view.nodes[SB_RIG].ports[0].signal == RR_GTK_GRAPH_SIGNAL_BOOLEAN);
   assert(view.nodes[SB_RIG].ports[1].output);
   assert(!view.nodes[SB_RIG].ports[0].output);
   assert(!strcmp(view.nodes[SB_RIG].ports[2].name, "FREQ"));
   assert(!strcmp(view.nodes[SB_RIG].ports[3].name, "MODE"));
   assert(view.nodes[SB_RIG].ports[2].signal == RR_GTK_GRAPH_SIGNAL_NUMBER);
   /* The PTT input is a real Boolean cable target for Authorized PTT,
    * not a direct key-down action. A click without a source must leave the
    * graph unchanged, and mouse release must clear drag state. */
   GdkEventButton ptt_click = {0};
   ptt_click.type = GDK_BUTTON_PRESS;
   ptt_click.button = GDK_BUTTON_PRIMARY;
   ptt_click.x = view.nodes[SB_RIG].x * audio_zoom;
   ptt_click.y = (view.nodes[SB_RIG].y + view.nodes[SB_RIG].ports[0].y) * audio_zoom;
   const gboolean ptt_before = audio_rig_state(((rr_server_audio_rig_view_t *)g_ptr_array_index(audio_rigs, 0))->id).ptt_control_enabled;
   assert(audio_canvas_press(audio_canvas, &ptt_click, NULL));
   assert(audio_drag_source < 0 && audio_drag_target == SB_RIG && audio_drag_node < 0);
   GdkEventButton ptt_release = ptt_click;
   ptt_release.type = GDK_BUTTON_RELEASE;
   assert(audio_canvas_release(audio_canvas, &ptt_release, NULL));
   /* Click-to-wire intentionally arms an input socket on button release.
    * A second click on that same socket must cancel the pending cable. */
   assert(audio_wire_armed && audio_drag_target == SB_RIG && audio_drag_node < 0);
   assert(audio_canvas_press(audio_canvas, &ptt_click, NULL));
   assert(!audio_wire_armed && audio_drag_source < 0 &&
          audio_drag_target < 0 && audio_drag_node < 0);
   assert(audio_rig_state(((rr_server_audio_rig_view_t *)g_ptr_array_index(audio_rigs, 0))->id).ptt_control_enabled == ptt_before);
   const rr_gtk_graph_node_t *modem = &view.nodes[SB_SERIAL];
   assert(modem->port_count == 3);
   assert(!strcmp(modem->ports[0].name, "PCM_IN"));
   assert(!modem->ports[0].output);
   assert(!strcmp(modem->ports[1].name, "PCM_OUT"));
   assert(modem->ports[1].output);
   assert(modem->ports[0].signal == RR_GTK_GRAPH_SIGNAL_AUDIO);
   assert(modem->ports[1].signal == RR_GTK_GRAPH_SIGNAL_AUDIO);
   assert(!strcmp(modem->ports[2].name, "MONITOR"));
   assert(modem->ports[2].output && modem->ports[2].signal == RR_GTK_GRAPH_SIGNAL_AUDIO);
   server_audio_view_clear(&view);
   /* A real worker's PCM pins are rendered as separate inventory-backed
    * blocks, not fabricated rig slots or implicit PTT endpoints. */
   modem_reply("node-b", "a1234567-1234-1234-1234-123456789abc", TRUE, TRUE);
   assert(!audio_modems || !audio_modems->len);
   modem_reply("node-a", "a1234567-1234-1234-1234-123456789abc", TRUE, TRUE);
   assert(audio_modems && audio_modems->len == 1);
   server_audio_view_build(&view);
   assert(view.count == SB_COUNT + 1);
   assert(!strcmp(view.nodes[SB_COUNT].title, "rig0.modem.test-fwdsp"));
   assert(view.nodes[SB_COUNT].port_count == 2);
   assert(!view.nodes[SB_COUNT].hidden && !view.nodes[SB_COUNT].stale);
   assert(view.nodes[SB_COUNT].ports[0].output == FALSE);
   assert(view.nodes[SB_COUNT].ports[1].output == TRUE);
   double mx = view.nodes[SB_COUNT].x, my = view.nodes[SB_COUNT].y;
   server_audio_view_clear(&view);
   /* Verify independent worker placement without magnetic rig-group docking.
    * Docking behavior has separate coverage in the grouped-drag test. */
   const gboolean previous_dock_enabled = audio_dock_enabled;
   audio_dock_enabled = FALSE;
   GdkEventButton modem_press = {0};
   modem_press.type = GDK_BUTTON_PRESS;
   modem_press.button = GDK_BUTTON_PRIMARY;
   modem_press.x = (mx + 60.) * audio_zoom;
   modem_press.y = (my + 70.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &modem_press, NULL));
   assert(audio_drag_node == SB_COUNT && audio_drag_source < 0 && audio_drag_target < 0);
   GdkEventMotion modem_move = {0};
   modem_move.state = GDK_BUTTON1_MASK;
   modem_move.x = (mx + 100.) * audio_zoom;
   modem_move.y = (my + 110.) * audio_zoom;
   assert(audio_canvas_motion(audio_canvas, &modem_move, NULL));
   GdkEventButton modem_release = {0};
   modem_release.button = GDK_BUTTON_PRIMARY;
   modem_release.x = modem_move.x;
   modem_release.y = modem_move.y;
   assert(audio_canvas_release(audio_canvas, &modem_release, NULL));
   double moved_x = 0., moved_y = 0.;
   assert(audio_modem_position(0, &moved_x, &moved_y, NULL));
   if (!(moved_x > mx && moved_y > my)) {
      fprintf(stderr, "modem drag: before=(%.1f,%.1f) after=(%.1f,%.1f) limits=(%.1f,%.1f) dock=%d obstacles=%u snap=%d\\n",
              mx, my, moved_x, moved_y, audio_drag_limit_x, audio_drag_limit_y,
              audio_dock_enabled, audio_obstacle_mode, audio_snap_enabled);
   }
   assert(moved_x > mx && moved_y > my);
   audio_dock_enabled = previous_dock_enabled;
   rr_audio_route_modem_t *position_only = rr_audio_route_document_modem(audio_document, "a1234567-1234-1234-1234-123456789abc", "test-fwdsp", FALSE);
   assert(position_only && position_only->placed);
   assert(position_only->inherit_routing);
   /* Drag a modem together with its rig's serial anchor. The initially
    * derived worker position must not receive the group delta twice. */
   GdkEventKey all_blocks = {0};
   all_blocks.state = GDK_CONTROL_MASK;
   all_blocks.keyval = GDK_KEY_a;
   assert(audio_canvas_key(audio_canvas, &all_blocks, NULL));
   assert(audio_selected_nodes[SB_SERIAL] && audio_selected_nodes[SB_COUNT]);
   double anchor_x = 0., anchor_y = 0.;
   audio_block_position(0, SB_SERIAL, &anchor_x, &anchor_y);
   GdkEventButton group_press = {0};
   group_press.type = GDK_BUTTON_PRESS;
   group_press.button = GDK_BUTTON_PRIMARY;
   group_press.x = (moved_x + 60.) * audio_zoom;
   group_press.y = (moved_y + 70.) * audio_zoom;
   assert(audio_canvas_press(audio_canvas, &group_press, NULL));
   assert(audio_drag_node == SB_COUNT);
   GdkEventMotion group_move = {0};
   group_move.state = GDK_BUTTON1_MASK;
   group_move.x = group_press.x + 40. * audio_zoom;
   group_move.y = group_press.y + 20. * audio_zoom;
   assert(audio_canvas_motion(audio_canvas, &group_move, NULL));
   GdkEventButton group_release = {0};
   group_release.button = GDK_BUTTON_PRIMARY;
   group_release.x = group_move.x;
   group_release.y = group_move.y;
   assert(audio_canvas_release(audio_canvas, &group_release, NULL));
   double anchor_x2 = 0., anchor_y2 = 0., moved_x2 = 0., moved_y2 = 0.;
   audio_block_position(0, SB_SERIAL, &anchor_x2, &anchor_y2);
   assert(audio_modem_position(0, &moved_x2, &moved_y2, NULL));
   assert(anchor_x2 > anchor_x && anchor_y2 > anchor_y);
   assert(moved_x2 - moved_x == anchor_x2 - anchor_x);
   assert(moved_y2 - moved_y == anchor_y2 - anchor_y);
   all_blocks.state = 0;
   all_blocks.keyval = GDK_KEY_Escape;
   assert(audio_canvas_key(audio_canvas, &all_blocks, NULL));
   drag_modem_wire(SB_GAIN_CODEC, FALSE);
   rr_audio_route_modem_t *modem_override = rr_audio_route_document_modem(audio_document, "a1234567-1234-1234-1234-123456789abc", "test-fwdsp", FALSE);
   assert(modem_override && modem_override->network);
   assert(modem_override->placed && !modem_override->inherit_routing);
   drag_modem_wire(SB_TX_16, FALSE);
   assert(modem_override->playback);
   drag_modem_wire(SB_GAIN_CODEC, TRUE);
   assert(!modem_override->network && modem_override->playback);
   drag_wire(SB_RX_16, SB_GAIN_SERIAL, FALSE, FALSE);
   rr_audio_route_rig_t *rig = audio_edit_override("a1234567-1234-1234-1234-123456789abc");
   assert(rig && rig->state.serial_rx);
   assert(rig->state.modem_input_enabled);
   assert(rig->state.ptt_control_enabled);
   toggle_authorized_ptt();
   assert(!rig->state.ptt_control_enabled);
   toggle_authorized_ptt();
   assert(rig->state.ptt_control_enabled);
   drag_to_modem_input(TRUE);
   assert(!rig->state.modem_input_enabled);
   drag_to_modem_input(FALSE);
   assert(rig->state.modem_input_enabled);
   assert(rig->state.playback_to_device);
   double_click_wire(SB_RX_16, SB_GAIN_SERIAL);
   assert(!rig->state.serial_rx);
   drag_wire(SB_RX_16, SB_GAIN_SERIAL, FALSE, FALSE);
   assert(rig->state.serial_rx);
   drag_wire(SB_RX_16, SB_GAIN_SERIAL, FALSE, TRUE);
   assert(!rig->state.serial_rx);
   drag_wire(SB_RX_16, SB_GAIN_SERIAL, TRUE, FALSE);
   assert(rig->state.serial_rx);
   /* Optional modem audio is a PCM feed, never a serial byte stream. */
   drag_wire(SB_NET_TX, SB_GAIN_SERIAL, FALSE, FALSE);
   assert(rig->state.talkback_to_serial);
   drag_wire(SB_NET_TX, SB_GAIN_SERIAL, FALSE, TRUE);
   assert(!rig->state.talkback_to_serial);
   drag_wire(SB_RX_HQ, SB_TX_HQ, FALSE, FALSE);
   assert(rig->state.capture_monitor);
   drag_wire(SB_RX_HQ, SB_TX_HQ, FALSE, TRUE);
   assert(!rig->state.capture_monitor);
   /* A modem is an ordinary 16k PCM source that may branch into the
    * network mixer. Feedback through the same duplex worker is rejected. */
   drag_wire(SB_SERIAL, SB_GAIN_CODEC, FALSE, FALSE);
   assert(rig->state.aux_to_transport);
   assert(!audio_link_edit(0, SB_NET_TX, SB_GAIN_SERIAL, TRUE));
   assert(!rig->state.talkback_to_serial);
   drag_wire(SB_SERIAL, SB_GAIN_CODEC, FALSE, TRUE);
   assert(!rig->state.aux_to_transport);
   drag_wire(SB_SERIAL, SB_TX_16, FALSE, FALSE);
   assert(rig->state.aux_to_playback);
   drag_wire(SB_SERIAL, SB_TX_16, FALSE, TRUE);
   assert(!rig->state.aux_to_playback);
   assert(!audio_link_edit(0, SB_NET_RX, SB_GAIN_SERIAL, TRUE));
   rig = audio_edit_override("a1234567-1234-1234-1234-123456789abc");
   assert(rig && rig->state.serial_rx);
   rig->state.remote_gain_percent = 75;
   /* Exercise the existing server Pulse discovery protocol feeding the
    * same canvas's device picker and serialized rig configuration. */
   audio_devices_pending = TRUE;
   /* A modal Add Sound Device picker must be updated by server inventory
    * replies even if Manage Sound Devices was never opened. */
   GtkWidget *device_mic = gtk_combo_box_text_new_with_entry();
   GtkWidget *device_speaker = gtk_combo_box_text_new_with_entry();
   GtkWidget *device_notice = gtk_label_new("");
   audio_picker_source = device_mic;
   audio_picker_speaker = device_speaker;
   audio_picker_notice = device_notice;
   audio_card_device_options(GTK_COMBO_BOX_TEXT(device_mic), TRUE, "default");
   audio_card_device_options(GTK_COMBO_BOX_TEXT(device_speaker), FALSE, "none");
   /* A duplex physical card is one chooser entry, including its actual
    * multichannel profile, capture pins and playback channel map. */
   audio_device_rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
   dict *card = dict_new();
   assert(audio_devices_result("begin", NULL, "node-a"));
   dict_add(card, "kind", "card");
   dict_add(card, "card_index", "7");
   dict_add(card, "name", "alsa_card.usb-test");
   dict_add(card, "description", "Test full-duplex sound card");
   dict_add(card, "active_profile", "output:analog-stereo");
   dict_add(card, "saved_profile", "output:analog-surround-51");
   dict_add(card, "selected", "false");
   assert(audio_devices_result("row", card, "node-a"));
   dict_free(card);
   card = dict_new();
   dict_add(card, "kind", "profile");
   dict_add(card, "card_index", "7");
   dict_add(card, "name", "output:analog-stereo");
   dict_add(card, "description", "Stereo");
   assert(audio_devices_result("row", card, "node-a"));
   dict_free(card);
   card = dict_new();
   dict_add(card, "kind", "profile");
   dict_add(card, "card_index", "7");
   dict_add(card, "name", "output:analog-surround-51");
   dict_add(card, "description", "5.1 surround");
   assert(audio_devices_result("row", card, "node-a"));
   dict_free(card);
   assert(audio_cards && audio_cards->len == 1);
   assert(audio_cards->len == 1 && ((server_pulse_card_t *)g_ptr_array_index(audio_cards, 0))->profiles->len == 2);
   dict *device = dict_new();
   dict_add(device, "direction", "capture");
   dict_add(device, "name", "alsa_input.test_rig");
   dict_add(device, "description", "Rig sound input");
   assert(audio_devices_result("row", device, "node-a"));
   dict_free(device);
   device = dict_new();
   dict_add(device, "direction", "playback");
   dict_add(device, "backend", "alsa");
   dict_add(device, "name", "hw:3,0");
   dict_add(device, "description", "Server USB speaker");
   assert(audio_devices_result("row", device, "node-a"));
   dict_free(device);
   device = dict_new();
   dict_add(device, "complete", "true");
   assert(audio_devices_result("end", device, "node-a"));
   dict_free(device);
   assert(audio_devices_ready && audio_capture_devices->len == 1 && audio_playback_devices && audio_playback_devices->len == 1);
   /* The server's stable endpoint IDs (including ALSA prefix) are now
    * selectable without closing the dialog or losing a prior choice. */
   assert(!strcmp(gtk_combo_box_get_active_id(GTK_COMBO_BOX(device_mic)), "default"));
   assert(gtk_combo_box_set_active_id(GTK_COMBO_BOX(device_mic), "pulse://alsa_input.test_rig"));
   assert(gtk_combo_box_set_active_id(GTK_COMBO_BOX(device_speaker), "alsa://hw:3,0"));
   char normalized[256];
   assert(rr_audio_device_uri_normalize(audio_picker_value(device_speaker), normalized, sizeof(normalized)));
   assert(!strcmp(normalized, "alsa:hw:3,0"));
   assert(audio_card_endpoint(normalized, FALSE) != NULL);
   GtkWidget *entry = gtk_bin_get_child(GTK_BIN(device_mic));
   gtk_entry_set_text(GTK_ENTRY(entry), "alsa://hw:CARD=USB,DEV=0");
   assert(rr_audio_device_uri_normalize(audio_picker_value(device_mic), normalized, sizeof(normalized)));
   assert(!strcmp(normalized, "alsa:hw:CARD=USB,DEV=0"));
   assert(!rr_audio_device_uri_normalize("invalid://device", normalized, sizeof(normalized)));
   assert(strstr(gtk_label_get_text(GTK_LABEL(device_notice)), "1 capture device(s), 1 playback device(s)"));
   audio_picker_source = audio_picker_speaker = audio_picker_notice = NULL;
   gtk_widget_destroy(device_mic);
   gtk_widget_destroy(device_speaker);
   gtk_widget_destroy(device_notice);
   GList *card_rows = gtk_container_get_children(GTK_CONTAINER(audio_device_rows));
   GtkWidget *card_frame = card_rows->data;
   GtkWidget *card_check = g_object_get_data(G_OBJECT(card_frame), "pa-check");
   GtkWidget *card_mode = g_object_get_data(G_OBJECT(card_frame), "pa-mode");
   assert(card_check && card_mode);
   assert(!gtk_widget_get_sensitive(card_mode));
   assert(!strcmp(gtk_combo_box_get_active_id(GTK_COMBO_BOX(card_mode)), "output:analog-surround-51"));
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(card_check), TRUE);
   assert(gtk_widget_get_sensitive(card_mode));
   g_list_free(card_rows);
   gtk_widget_destroy(audio_device_rows);
   audio_device_rows = NULL;
   g_strlcpy(rig->capture_device, "alsa_input.test_rig", sizeof(rig->capture_device));
   audio_dirty = TRUE;
   drag_block();
   drag_control_block(SB_RIG);
   drag_selected_blocks();
   draws_before = graph_draw_calls;
   audio_draw(audio_canvas, cr, NULL);
   assert(graph_draw_calls == draws_before + 1 && graph_draw_edges > 0);
   allow_confirmation = FALSE;
   audio_save(NULL, NULL);
   assert(requests == 1);
   allow_confirmation = TRUE;
   audio_save(NULL, NULL);
   assert(requests == 2 && !strcmp(last_action, "audio-routing-put"));
   assert(strstr(last_tail, "version=7"));
   assert(strstr(last_tail, "talkback_to_codec=true"));
   assert(strstr(last_tail, "talkback_to_serial=false"));
   assert(strstr(last_tail, "capture_monitor=false"));
   assert(strstr(last_tail, "aux_to_transport=false"));
   assert(strstr(last_tail, "aux_to_playback=false"));
   assert(strstr(last_tail, "[modem.0]"));
   assert(strstr(last_tail, "name=test-fwdsp"));
   assert(strstr(last_tail, "network=false"));
   assert(strstr(last_tail, "playback=true"));
   assert(strstr(last_tail, "remote_gain_percent=75"));
   assert(strstr(last_tail, "serial_gain_percent=100"));
   assert(strstr(last_tail, "capture_device=alsa_input.test_rig"));
   assert(strstr(last_tail, "playback_to_device=true"));
   assert(strstr(last_tail, "modem_input_enabled=true"));
   assert(strstr(last_tail, "ptt_control_enabled=true"));
   assert(strstr(last_tail, "x5="));
   assert(strstr(last_tail, "x0=") && strstr(last_tail, "y0="));
   assert(strstr(last_tail, "x13=") && strstr(last_tail, "y13="));
   /* The server can reject Apply Routing after it was successfully
    * enqueued. Never replace the draft or advance its base revision. */
   rr_audio_route_document_t *draft_before_rejection = audio_document;
   gint64 revision_before_rejection = audio_revision;
   dict *rejected = dict_new();
   dict_add(rejected, "message", "Invalid graph test refusal");
   assert(gtk_server_routing_result("server-audio-routing", "rejected", rejected, "node-a"));
   assert(audio_dirty && audio_document == draft_before_rejection && audio_revision == revision_before_rejection);
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_status)), "Invalid graph test refusal"));
   assert(audio_auto_paused_for_rejection);
   const unsigned rejected_requests = requests;
   audio_live_last_edit_us = g_get_monotonic_time() - G_USEC_PER_SEC;
   audio_history_tick(NULL);
   assert(requests == rejected_requests); /* edit remains local after rejection */
   assert(GTK_IS_INFO_BAR(audio_apply_alert) && gtk_widget_get_visible(audio_apply_alert));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_apply_alert_text)), "SERVER REJECTED APPLY"));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_apply_alert_text)), "Invalid graph test refusal"));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_apply_alert_text)), "not a proven individual cause"));
   gint rejected_entry = audio_history_find(audio_pending_draft_snapshot);
   assert(rejected_entry >= 0);
   assert(rrui_patch_history_rejection(&audio_history, (guint)rejected_entry));
   assert(!strcmp(rrui_patch_history_rejection(&audio_history, (guint)rejected_entry),
                  "Invalid graph test refusal"));
   dict_free(rejected);
   /* A non-device edit is sent automatically even while a rig's hardware
    * selection remains unconfirmed. The submitted graph never activates
    * that selection; the full draft remains staged for explicit APPLY. */
   const unsigned requests_before_auto = requests;
   audio_live_apply_dispatch = TRUE;
   audio_save(NULL, NULL);
   audio_live_apply_dispatch = FALSE;
   assert(requests == requests_before_auto + 1);
   assert(!strcmp(last_action, "audio-routing-put"));
   assert(audio_auto_paused_for_rejection); /* manually invoked PUT does not implicitly resume auto */
   assert(audio_pending_snapshot && audio_pending_draft_snapshot);
   rr_audio_route_document_t *auto_sent = g_new0(rr_audio_route_document_t, 1);
   assert(rr_audio_route_document_parse(last_tail, auto_sent, NULL, 0));
   rr_audio_route_rig_t *auto_rig =
      rr_audio_route_document_ensure(auto_sent, "a1234567-1234-1234-1234-123456789abc");
   assert(auto_rig && !*auto_rig->capture_device);
   assert(!strcmp(rig->capture_device, "alsa_input.test_rig"));
   g_free(auto_sent);
   audio_pending_stop("routing");
   /* An ordinary status change cannot dismiss the red rejection notice. */
   audio_status_set("Another worker reported a status update.");
   assert(gtk_widget_get_visible(audio_apply_alert));
   gtk_info_bar_response(GTK_INFO_BAR(audio_apply_alert), GTK_RESPONSE_CLOSE);
   assert(!gtk_widget_get_visible(audio_apply_alert));
   /* Backend-stage failures have their own typed reply: the "awaiting"
    * message must not remain forever after rrserver rejects the request. */
   dict *backend_failure = dict_new();
   dict_add(backend_failure, "message", "PTT active");
   assert(gtk_server_routing_result("server-audio-routing", "backend-failed", backend_failure, "node-a"));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_status)), "Add Rig rejected"));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_status)), "PTT active"));
   dict_free(backend_failure);
   dict *backend_success = dict_new();
   dict_add(backend_success, "worker_restarted", "true");
   dict_add(backend_success, "live", "true");
   assert(gtk_server_routing_result("server-audio-routing", "backend-staged", backend_success, "node-a"));
   assert(strstr(gtk_label_get_text(GTK_LABEL(audio_status)), "reloaded live"));
   dict_free(backend_success);
   rr_audio_route_document_t *persisted_controls = g_new0(rr_audio_route_document_t, 1);
   assert(rr_audio_route_document_parse(last_tail, persisted_controls, NULL, 0));
   const rr_audio_route_rig_t *restored_rig = rr_audio_route_document_ensure(persisted_controls, "a1234567-1234-1234-1234-123456789abc");
   assert(restored_rig && restored_rig->placed[SB_RIG]);
   const rr_audio_route_rig_t *before_restore = audio_override("a1234567-1234-1234-1234-123456789abc");
   assert(before_restore);
   assert(restored_rig->x[SB_RIG] == before_restore->x[SB_RIG] && restored_rig->y[SB_RIG] == before_restore->y[SB_RIG]);
   g_free(persisted_controls);
   /* Worker-layout reset never discards an explicit PCM override, while
    * inheriting routes never discards an already placed worker. */
   GtkWidget *worker_action = gtk_menu_item_new();
   g_object_set_data(G_OBJECT(worker_action), "modem", GUINT_TO_POINTER(1));
   const char *uuid = "a1234567-1234-1234-1234-123456789abc";
   rr_audio_route_modem_t *saved_worker = rr_audio_route_document_modem(audio_document, uuid, "test-fwdsp", false);
   assert(saved_worker && saved_worker->placed && !saved_worker->inherit_routing);
   const double saved_x = saved_worker->x, saved_y = saved_worker->y;
   const bool saved_network = saved_worker->network;
   const bool saved_playback = saved_worker->playback;
   audio_modem_menu_reset(GTK_MENU_ITEM(worker_action), NULL);
   saved_worker = rr_audio_route_document_modem(audio_document, uuid, "test-fwdsp", false);
   assert(saved_worker && !saved_worker->placed && saved_worker->network == saved_network && saved_worker->playback == saved_playback);
   saved_worker->placed = true;
   saved_worker->x = saved_x;
   saved_worker->y = saved_y;
   audio_modem_menu_inherit(GTK_MENU_ITEM(worker_action), NULL);
   assert(saved_worker->placed && saved_worker->inherit_routing && saved_worker->x == saved_x && saved_worker->y == saved_y);
   bool inherited_network = false, inherited_playback = false;
   rr_audio_route_document_modem_state(audio_document, uuid, "test-fwdsp", &inherited_network, &inherited_playback);
   const rr_audio_route_state_t inherited_rig = audio_rig_state(uuid);
   assert(inherited_network == inherited_rig.aux_to_transport && inherited_playback == inherited_rig.aux_to_playback);
   audio_modem_menu_reset(GTK_MENU_ITEM(worker_action), NULL);
   assert(!rr_audio_route_document_modem(audio_document, uuid, "test-fwdsp", false));
   gtk_widget_destroy(worker_action);
   /* A remote SDR has a dedicated source/mixer/codec/transport route with
    * no rig UUID or edges into a physical rig, even if one is present. */
   dict *sdr_source = dict_new();
   dict_add(sdr_source, "id", "sdr0.slice0");
   dict_add(sdr_source, "name", "sdr0.slice0");
   dict_add(sdr_source, "rig_uuid", "");
   dict_add(sdr_source, "kind", "sdr-source");
   dict_add(sdr_source, "online", "true");
   dict_add(sdr_source, "pcm_output_available", "true");
   assert(gtk_server_routing_result("server-audio-routing", "modem", sdr_source, "node-a"));
   dict_free(sdr_source);
   assert(audio_modems && audio_modems->len == 2);
   server_audio_view_build(&view);
   assert(view.count == SB_COUNT + 5);
   const guint source = SB_COUNT + 1;
   const guint mix = SB_COUNT + 2;
   const guint codec = SB_COUNT + 3;
   const guint transport = SB_COUNT + 4;
   assert(!strcmp(view.nodes[source].title, "sdr0.slice0"));
   assert(!strcmp(view.nodes[source].subtitle, "Remote RTL-SDR RX"));
   assert(view.nodes[source].port_count == 3 && view.nodes[source].ports[0].output && !view.nodes[source].ports[1].output &&
          !view.nodes[source].ports[2].output);
   assert(!strcmp(view.nodes[mix].title, "sdr0.slice0.local.mix.rx.lq"));
   assert(!strcmp(view.nodes[codec].title, "sdr0.slice0.rx.codec"));
   assert(!strcmp(view.nodes[transport].title, "sdr0.slice0.transport.rx"));
   unsigned chain_edges = 0;
   for (guint i = 0; i < view.edge_count; i++) {
      const rr_gtk_graph_edge_t *e = &view.edges[i];
      if (e->from == source) {
         assert(e->to == mix);
         chain_edges++;
      } else if (e->from == mix) {
         assert(e->to == codec);
         chain_edges++;
      } else if (e->from == codec) {
         assert(e->to == transport);
         chain_edges++;
      }
      /* A receiver may not borrow a rig's RX codec or playback mixer. */
      if (e->from == source || e->from == mix || e->from == codec) {
         assert(e->to >= SB_COUNT + 2);
      }
   }
   assert(chain_edges == 3);
   assert(!audio_modem_link_edit(1, SB_GAIN_CODEC, TRUE));
   assert(!audio_modem_link_edit(1, SB_TX_16, TRUE));
   server_audio_view_clear(&view);
   /* Two slices belonging to the same USB receiver still get distinct
    * source/mixer/codec/transport blocks and no paths into rig0. */
   dict *second_slice = dict_new();
   dict_add(second_slice, "id", "sdr0.slice1");
   dict_add(second_slice, "name", "sdr0.slice1");
   dict_add(second_slice, "rig_uuid", "");
   dict_add(second_slice, "kind", "sdr-source");
   dict_add(second_slice, "online", "true");
   dict_add(second_slice, "pcm_output_available", "true");
   assert(gtk_server_routing_result("server-audio-routing", "modem", second_slice, "node-a"));
   dict_free(second_slice);
   server_audio_view_build(&view);
   assert(view.count == SB_COUNT + 9);
   assert(!strcmp(view.nodes[SB_COUNT + 2].title, "sdr0.slice1"));
   assert(!strcmp(view.nodes[SB_COUNT + 3].title, "sdr0.slice0.local.mix.rx.lq"));
   assert(!strcmp(view.nodes[SB_COUNT + 4].title, "sdr0.slice0.rx.codec"));
   assert(!strcmp(view.nodes[SB_COUNT + 5].title, "sdr0.slice0.transport.rx"));
   assert(!strcmp(view.nodes[SB_COUNT + 6].title, "sdr0.slice1.local.mix.rx.lq"));
   assert(!strcmp(view.nodes[SB_COUNT + 7].title, "sdr0.slice1.rx.codec"));
   assert(!strcmp(view.nodes[SB_COUNT + 8].title, "sdr0.slice1.transport.rx"));
   unsigned slice0_edges = 0, slice1_edges = 0;
   for (guint i = 0; i < view.edge_count; i++) {
      const rr_gtk_graph_edge_t *edge = &view.edges[i];
      if (edge->from == SB_COUNT + 1 || edge->from == SB_COUNT + 3 || edge->from == SB_COUNT + 4) {
         assert(edge->to == SB_COUNT + 3 || edge->to == SB_COUNT + 4 || edge->to == SB_COUNT + 5);
         slice0_edges++;
      }
      if (edge->from == SB_COUNT + 2 || edge->from == SB_COUNT + 6 || edge->from == SB_COUNT + 7) {
         assert(edge->to == SB_COUNT + 6 || edge->to == SB_COUNT + 7 || edge->to == SB_COUNT + 8);
         slice1_edges++;
      }
   }
   assert(slice0_edges == 3 && slice1_edges == 3);
   server_audio_view_clear(&view);
   /* Removing one slice's mixer→codec cable cannot touch the other slice. */
   assert(audio_sdr_edge_edit(SB_COUNT + 3, SB_COUNT + 4, FALSE));
   assert(!rr_audio_route_document_sdr_edge(audio_document, "sdr0.slice0", 1));
   assert(rr_audio_route_document_sdr_edge(audio_document, "sdr0.slice1", 1));
   server_audio_view_build(&view);
   unsigned disconnected_edges = 0;
   for (guint i = 0; i < view.edge_count; i++) {
      if (view.edges[i].from == SB_COUNT + 3 && view.edges[i].to == SB_COUNT + 4) {
         disconnected_edges++;
      }
   }
   assert(disconnected_edges == 0);
   server_audio_view_clear(&view);
   assert(audio_sdr_edge_edit(SB_COUNT + 3, SB_COUNT + 4, TRUE));
   /* All four nodes support independent persisted positions. */
   rr_audio_route_sdr_t *sdr_layout = rr_audio_route_document_sdr(audio_document, "sdr0.slice0", false);
   assert(sdr_layout);
   for (unsigned part = 0; part < RR_AUDIO_ROUTE_SDR_BLOCKS; part++) {
      sdr_layout->placed[part] = true;
      sdr_layout->x[part] = 200. + part * 210.;
      sdr_layout->y[part] = 860. + part * 40.;
   }
   char *sdr_saved = rr_audio_route_document_format(audio_document);
   assert(sdr_saved);
   rr_audio_route_document_t *sdr_loaded = g_new0(rr_audio_route_document_t, 1);
   assert(rr_audio_route_document_parse(sdr_saved, sdr_loaded, NULL, 0));
   rr_audio_route_sdr_t *readback = rr_audio_route_document_sdr(sdr_loaded, "sdr0.slice0", false);
   assert(readback);
   for (unsigned part = 0; part < RR_AUDIO_ROUTE_SDR_BLOCKS; part++) {
      assert(readback->placed[part] && readback->x[part] == sdr_layout->x[part] && readback->y[part] == sdr_layout->y[part]);
   }
   g_free(sdr_loaded);
   g_free(sdr_saved);
   /* Typed backend VFO_OUT -> receiver FREQ_IN is a persisted control wire.
    * A PCM pin or unrelated control pin cannot masquerade as frequency. */
   assert(!audio_sdr_control_link_edit(SB_RIG, 0, SB_COUNT + 1, 1, TRUE));
   assert(!audio_sdr_control_link_edit(SB_RIG, 4, SB_COUNT + 1, 0, TRUE));
   assert(audio_sdr_control_link_edit(SB_RIG, 4, SB_COUNT + 1, 1, TRUE));
   rr_audio_route_sdr_t *tuned = rr_audio_route_document_sdr(audio_document, "sdr0.slice0", FALSE);
   assert(tuned && !strcmp(tuned->frequency_source_rig, "a1234567-1234-1234-1234-123456789abc"));
   server_audio_view_build(&view);
   gboolean found_control = FALSE;
   for (guint e = 0; e < view.edge_count; e++) {
      if (view.edges[e].from == SB_RIG && view.edges[e].to == SB_COUNT + 1 && view.edges[e].exact_ports && view.edges[e].from_port == 4 &&
          view.edges[e].to_port == 1) {
         found_control = TRUE;
         break;
      }
   }
   assert(found_control);
   server_audio_view_clear(&view);
   assert(audio_sdr_control_link_edit(SB_RIG, 4, SB_COUNT + 1, 1, FALSE));
   assert(!tuned->frequency_source_rig[0]);
   assert(audio_sdr_control_link_edit(SB_RIG, 5, SB_COUNT + 1, 2, TRUE));
   assert(!strcmp(tuned->mode_source_rig, "a1234567-1234-1234-1234-123456789abc"));
   assert(!audio_sdr_control_link_edit(SB_RIG, 5, SB_COUNT + 1, 1, TRUE));
   server_audio_view_build(&view);
   gboolean found_mode = FALSE;
   for (guint e = 0; e < view.edge_count; e++) {
      if (view.edges[e].from == SB_RIG && view.edges[e].to == SB_COUNT + 1 && view.edges[e].exact_ports && view.edges[e].from_port == 5 &&
          view.edges[e].to_port == 2) {
         found_mode = TRUE;
         break;
      }
   }
   assert(found_mode);
   server_audio_view_clear(&view);
   assert(audio_sdr_control_link_edit(SB_RIG, 5, SB_COUNT + 1, 2, FALSE));
   assert(!tuned->mode_source_rig[0]);
   /* Confirmed server add automatically re-fetches its fresh graph; never
    * refresh on mere submission, and never discard dirty cable edits. */
   audio_dirty = FALSE;
   unsigned before_sdr_save = requests;
   dict *saved_receiver = dict_new();
   dict_add(saved_receiver, "name", "sdr0");
   dict_add(saved_receiver, "room", "#sdr-1234abcd");
   dict_add(saved_receiver, "persistent", "true");
   const unsigned joins_before = autojoin_count;
   assert(gtk_server_routing_result("server-sdr-config", "saved", saved_receiver, "node-b"));
   assert(requests == before_sdr_save && autojoin_count == joins_before);
   assert(gtk_server_routing_result("server-sdr-config", "saved", saved_receiver, "node-a"));
   assert(autojoin_count == joins_before + 1 && !strcmp(autojoin_room, "#sdr-1234abcd") && !strcmp(autojoin_profile, "node-a"));
   assert(requests == before_sdr_save + 1 && !strcmp(last_action, "audio-routing-get") && !strcmp(last_profile, "node-a"));
   audio_reply("node-a", "31", TRUE, TRUE, TRUE);
   assert(audio_loaded && !audio_dirty);
   audio_dirty = TRUE;
   unsigned before_draft = requests;
   assert(gtk_server_routing_result("server-sdr-config", "saved", saved_receiver, "node-a"));
   assert(requests == before_draft + 1 && !strcmp(last_action, "audio-routing-get"));
   audio_reply("node-a", "32", TRUE, TRUE, TRUE);
   assert(audio_dirty);
   dict_free(saved_receiver);
   choose("node-b");
   assert(!audio_loaded && audio_rigs->len == 0);
   assert(audio_modems && audio_modems->len == 0);
   audio_reply("node-a", "4", TRUE, TRUE, TRUE);
   assert(!audio_loaded);
   audio_fetch(NULL, NULL);
   assert(requests == before_draft + 2 && !strcmp(last_profile, "node-b"));
   audio_reply("node-b", "5", FALSE, FALSE, TRUE);
   assert(audio_loaded && !audio_editable);
   assert(!gtk_widget_get_sensitive(audio_add_button));
   assert(!gtk_widget_get_sensitive(audio_add_page_button));
   assert(!gtk_widget_get_sensitive(audio_save_button));
   audio_save(NULL, NULL);
   assert(requests == before_draft + 2);
   /* The same GTK VFO digits used for rig CAT now send a slice-scoped SDR
    * tune request, retaining the selected server and hardware bounds. */
   rr_server_sdr_vfo_t remote_vfo = {0};
   g_strlcpy(remote_vfo.name, "sdr0.slice0", sizeof(remote_vfo.name));
   g_strlcpy(remote_vfo.profile, "node-a", sizeof(remote_vfo.profile));
   remote_vfo.center_hz = 145700000;
   remote_vfo.mode_combo = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(remote_vfo.mode_combo), "AM", "AM");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(remote_vfo.mode_combo), "NFM", "NFM");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(remote_vfo.mode_combo), "NFM");
   assert(audio_sdr_vfo_tune(145800000, &remote_vfo));
   assert(requests == before_draft + 3 && !strcmp(last_action, "sdr-tune") && !strcmp(last_profile, "node-a"));
   GKeyFile *tune_payload = g_key_file_new();
   assert(g_key_file_load_from_data(tune_payload, last_tail, -1, G_KEY_FILE_NONE, NULL));
   gchar *tuned_name = g_key_file_get_string(tune_payload, "sdr", "name", NULL);
   gchar *tuned_mode = g_key_file_get_string(tune_payload, "sdr", "mode", NULL);
   assert(!strcmp(tuned_name, "sdr0.slice0") && !strcmp(tuned_mode, "NFM") && g_key_file_get_integer(tune_payload, "sdr", "frequency", NULL) == 145800000);
   g_free(tuned_name);
   g_free(tuned_mode);
   g_key_file_unref(tune_payload);
   assert(!audio_sdr_vfo_tune(148000000, &remote_vfo));
   assert(requests == before_draft + 3);
   gtk_widget_destroy(remote_vfo.mode_combo);
   /* Two real rig backend nodes accept typed observational control wiring.
    * A reverse edge would make a frequency cycle and must be rejected. */
   choose("node-a");
   audio_fetch(NULL, NULL);
   audio_reply("node-a", "42", TRUE, TRUE, TRUE);
   rig_reply("node-a", "a1234567-1234-1234-1234-123456789abc", "rig0");
   rig_reply("node-a", "b1234567-1234-1234-1234-123456789abc", "rig1");
   assert(audio_rigs && audio_rigs->len == 2);
   /* Adding a rig may reuse one dspN endpoint for mic and speaker: no new
    * audio device is spawned, and all four stereo cables are explicit. */
   rr_audio_route_document_t *device_backup = g_memdup2(audio_document, sizeof(*audio_document));
   const gboolean dirty_backup = audio_dirty;
   unsigned dsp_slot = 0, dsp_capture = 0;
   assert(rr_audio_route_document_add_virtual_sound(audio_document, "rrserver",
                                                    &dsp_slot, &dsp_capture));
   const unsigned dsp_sink = audio_document->captures[dsp_capture].sink_ref - 1;
   assert(audio_server_card_page(audio_document, dsp_capture) == 1);
   assert(audio_document->captures[dsp_capture].channels == 2);
   assert(audio_document->sinks[dsp_sink].channels == 2);
   audio_dirty = FALSE;
   audio_add_capture_choice = (gint)dsp_capture;
   audio_add_sink_choice = (gint)dsp_sink;
   audio_add_capture_slot = dsp_slot + 1;
   g_strlcpy(audio_add_capture_name, audio_document->captures[dsp_capture].name,
             sizeof(audio_add_capture_name));
   g_strlcpy(audio_add_sink_name, audio_document->sinks[dsp_sink].name,
             sizeof(audio_add_sink_name));
   g_strlcpy(audio_add_card_profile, "node-a", sizeof(audio_add_card_profile));
   g_strlcpy(audio_add_card_uuid, "b1234567-1234-1234-1234-123456789abc",
             sizeof(audio_add_card_uuid));
   audio_add_card_deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
   audio_add_card_page = 1;
   assert(audio_add_card_after_rig(NULL) == G_SOURCE_REMOVE);
   assert(audio_document->capture_edge_count == device_backup->capture_edge_count + 2);
   assert(audio_document->sink_edge_count == device_backup->sink_edge_count + 2);
   assert(audio_document->capture_count == device_backup->capture_count + 1);
   assert(audio_document->sink_count == device_backup->sink_count + 1);
   assert(audio_dirty);
   /* A changed device identity after the server revision must not wire a
    * different soundcard at a reused array index. */
   const guint safe_cables = audio_document->capture_edge_count;
   audio_dirty = FALSE;
   audio_add_capture_choice = (gint)dsp_capture;
   audio_add_capture_slot = dsp_slot + 1;
   g_strlcpy(audio_add_capture_name, "unrelated endpoint", sizeof(audio_add_capture_name));
   g_strlcpy(audio_add_card_profile, "node-a", sizeof(audio_add_card_profile));
   g_strlcpy(audio_add_card_uuid, "b1234567-1234-1234-1234-123456789abc",
             sizeof(audio_add_card_uuid));
   audio_add_card_deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
   audio_add_card_page = 1;
   assert(audio_add_card_after_rig(NULL) == G_SOURCE_REMOVE);
   assert(audio_document->capture_edge_count == safe_cables && !audio_dirty);
   /* A server that reuses a connection profile must never receive a
    * previous server's deferred mic/speaker selection. */
   audio_add_capture_choice = (gint)dsp_capture;
   audio_add_capture_slot = dsp_slot + 1;
   g_strlcpy(audio_add_capture_name, audio_document->captures[dsp_capture].name,
             sizeof(audio_add_capture_name));
   g_strlcpy(audio_add_card_profile, "node-a", sizeof(audio_add_card_profile));
   g_strlcpy(audio_add_card_owner, "other-server", sizeof(audio_add_card_owner));
   g_strlcpy(audio_add_card_uuid, "b1234567-1234-1234-1234-123456789abc",
             sizeof(audio_add_card_uuid));
   audio_add_card_deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
   audio_add_card_page = 1;
   assert(audio_add_card_after_rig(NULL) == G_SOURCE_REMOVE);
   assert(audio_document->capture_edge_count == safe_cables && !audio_dirty);
   /* A selected SERVER dspN on another page is never refused: build a
    * visible A/B bridge for each PCM lane, sharing one trunk for RX+TX.
    * The flat executor edges remain exactly the four original links. */
   unsigned another_page = 0;
   assert(rr_audio_route_page_add(audio_document, "Device page", "", &another_page));
   char *virtual_id = g_strdup_printf("virtual:rrserver-dsp%u", dsp_slot);
   assert(rr_audio_route_page_move(audio_document, virtual_id, another_page));
   assert(audio_server_card_page(audio_document, dsp_capture) == another_page);
   g_free(virtual_id);
   audio_dirty = FALSE;
   audio_add_capture_choice = (gint)dsp_capture;
   audio_add_sink_choice = (gint)dsp_sink;
   audio_add_capture_slot = dsp_slot + 1;
   g_strlcpy(audio_add_capture_name, audio_document->captures[dsp_capture].name,
             sizeof(audio_add_capture_name));
   g_strlcpy(audio_add_sink_name, audio_document->sinks[dsp_sink].name,
             sizeof(audio_add_sink_name));
   g_strlcpy(audio_add_card_profile, "node-a", sizeof(audio_add_card_profile));
   g_strlcpy(audio_add_card_uuid, "b1234567-1234-1234-1234-123456789abc",
             sizeof(audio_add_card_uuid));
   audio_add_card_deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
   audio_add_card_page = 1;
   const guint previous_trunks = audio_document->trunk_count;
   const guint previous_sinks = audio_document->sink_edge_count;
   assert(audio_add_card_after_rig(NULL) == G_SOURCE_REMOVE);
   assert(audio_dirty);
   assert(audio_document->trunk_count == previous_trunks + 1);
   assert(audio_document->capture_edge_count == safe_cables);
   assert(audio_document->sink_edge_count == previous_sinks);
   const rr_audio_route_trunk_t *bridge = &audio_document->trunks[previous_trunks];
   assert(bridge->page[0] == another_page && bridge->page[1] == 1);
   assert(bridge->circuits == 4);
   for (guint lane = 0; lane < 2; lane++) {
      assert(bridge->channel[lane].direction == 1);
      assert(bridge->channel[lane].type == RR_SIGNAL_PCM);
      assert(bridge->channel[lane].source_pin == 2 + lane);
      assert(bridge->channel[lane].destination_pin == (lane ? 2u : 0u));
      assert(bridge->channel[lane + 2].direction == 2);
      assert(bridge->channel[lane + 2].type == RR_SIGNAL_PCM);
      assert(bridge->channel[lane + 2].source_pin == lane + 1);
      assert(bridge->channel[lane + 2].destination_pin == lane);
   }
   char wire_error[256] = {0};
   char *wire_snapshot = rr_audio_route_document_format(audio_document);
   rr_audio_route_document_t *wire_restored = g_new0(rr_audio_route_document_t, 1);
   assert(wire_snapshot && wire_restored &&
          rr_audio_route_document_parse(wire_snapshot, wire_restored,
                                        wire_error, sizeof(wire_error)));
   assert(wire_restored->trunk_count == audio_document->trunk_count);
   g_free(wire_restored);
   g_free(wire_snapshot);
   /* The two short visible cables replace every otherwise invisible
    * cross-page direct line; the PCM executor still uses original edges. */
   server_audio_view_t bridged_view = {0};
   server_audio_view_build(&bridged_view);
   const guint dev_node = audio_capture_base() + dsp_capture;
   const guint rx_node = SB_COUNT + SB_RX_HQ;
   const guint tx_node = SB_COUNT + SB_TX_HQ;
   guint trunk_short_wires = 0;
   for (guint e = 0; e < bridged_view.edge_count; e++) {
      const rr_gtk_graph_edge_t *wire = &bridged_view.edges[e];
      assert(!(wire->from == dev_node && wire->to == rx_node));
      assert(!(wire->from == tx_node && wire->to == dev_node));
      if (wire->from == dev_node || wire->to == dev_node)
         if (wire->from >= audio_trunk_base() || wire->to >= audio_trunk_base())
            trunk_short_wires++;
   }
   assert(trunk_short_wires == 4);
   server_audio_view_clear(&bridged_view);
   *audio_document = *device_backup;
   audio_dirty = dirty_backup;
   g_free(device_backup);
   const guint target_rig = SB_COUNT + SB_RIG;
   /* Exercise the actual GTK wire-drag path, not only the editing helper.
    * This previously refused every backend VFO pin before mouse release. */
   server_audio_view_build(&view);
   const rr_gtk_graph_node_t *source_node = &view.nodes[SB_RIG];
   const rr_gtk_graph_node_t *target_node = &view.nodes[target_rig];
   GdkEventButton control_press = {0}, control_release = {0};
   control_press.type = GDK_BUTTON_PRESS;
   control_press.button = GDK_BUTTON_PRIMARY;
   control_press.x = (source_node->x + source_node->ports[4].x) * audio_zoom;
   control_press.y = (source_node->y + source_node->ports[4].y) * audio_zoom;
   control_release.button = GDK_BUTTON_PRIMARY;
   control_release.x = (target_node->x + target_node->ports[2].x) * audio_zoom;
   control_release.y = (target_node->y + target_node->ports[2].y) * audio_zoom;
   server_audio_view_clear(&view);
   assert(audio_canvas_press(audio_canvas, &control_press, NULL));
   assert(audio_drag_source == SB_RIG && audio_drag_source_pin == 4);
   assert(audio_canvas_release(audio_canvas, &control_release, NULL));
   const rr_audio_route_rig_t *linked = audio_override("b1234567-1234-1234-1234-123456789abc");
   assert(linked && !strcmp(linked->frequency_source_rig, "a1234567-1234-1234-1234-123456789abc"));
   /* Adjacent PCM sockets must be distinguishable at actual canvas
    * coordinates; an 18px hit radius selected neighboring 18px rows. */
   server_audio_view_build(&view);
   rr_gtk_graph_hit_t lane_hit = {0};
   for (guint lane = 0; lane < 3; lane++) {
      const rr_gtk_graph_port_t *pin = &view.nodes[SB_RX_HQ].ports[lane];
      assert(rr_gtk_graph_hit(view.nodes, view.count,
                             view.nodes[SB_RX_HQ].x + pin->x,
                             view.nodes[SB_RX_HQ].y + pin->y, 11., &lane_hit));
      assert(lane_hit.node == SB_RX_HQ && lane_hit.on_port && lane_hit.port == lane);
   }
   server_audio_view_clear(&view);
   /* A selected annotation drawing tool must not intercept socket clicks.
    * Exercise source click/release, then destination click/release. */
   assert(audio_rig_control_link_edit(SB_RIG, 4, target_rig, 2, FALSE));
   server_annotations_visible = TRUE;
   server_marks->tool = RR_MARK_PEN;
   guint marks_before = server_marks->items->len;
   assert(audio_canvas_press(audio_canvas, &control_press, NULL));
   GdkEventButton same_release = control_press;
   same_release.type = GDK_BUTTON_RELEASE;
   assert(audio_canvas_release(audio_canvas, &same_release, NULL));
   assert(audio_wire_armed && audio_drag_source == SB_RIG);
   control_release.type = GDK_BUTTON_PRESS;
   assert(audio_canvas_press(audio_canvas, &control_release, NULL));
   assert(!audio_wire_armed && audio_drag_source < 0);
   assert(server_marks->items->len == marks_before);
   assert(!strcmp(linked->frequency_source_rig, "a1234567-1234-1234-1234-123456789abc"));
   server_marks->tool = RR_MARK_SELECT;
   server_annotations_visible = FALSE;
   assert(audio_rig_control_link_edit(SB_RIG, 4, target_rig, 2, FALSE));
   assert(!audio_rig_control_link_edit(SB_RIG, 1, target_rig, 2, TRUE));
   assert(audio_rig_control_link_edit(SB_RIG, 4, target_rig, 2, TRUE));
   assert(audio_rig_control_link_edit(SB_RIG, 5, target_rig, 3, TRUE));
   server_audio_view_build(&view);
   unsigned control_links = 0;
   for (guint e = 0; e < view.edge_count; e++) {
      if (view.edges[e].from == SB_RIG && view.edges[e].to == target_rig && view.edges[e].exact_ports &&
          ((view.edges[e].from_port == 4 && view.edges[e].to_port == 2) || (view.edges[e].from_port == 5 && view.edges[e].to_port == 3))) {
         control_links++;
      }
   }
   assert(control_links == 2);
   server_audio_view_clear(&view);
   assert(!audio_rig_control_link_edit(target_rig, 4, SB_RIG, 2, TRUE));
   assert(audio_rig_control_link_edit(SB_RIG, 4, target_rig, 2, FALSE));
   assert(audio_rig_control_link_edit(SB_RIG, 5, target_rig, 3, FALSE));
   /* Trunk endpoints are created together, move independently, and
    * resolve to the same server policy as an authorized direct PCM cable. */
   unsigned page2 = 0, trunk_index = 0;
   assert(rr_audio_route_page_add(audio_document, "DSP", "", &page2));
   assert(rr_audio_route_trunk_add(audio_document, 1, 300., 300., &trunk_index));
   audio_trunk_properties(trunk_index);
   assert(!strcmp(audio_document->trunks[trunk_index].label, "Audio / CAT trunk"));
   assert(rr_audio_route_trunk_move(audio_document, trunk_index, 1, page2));
   server_audio_view_t tv;
   server_audio_view_build(&tv);
   guint src_node = SB_RX_16, dst_node = SB_GAIN_CODEC;
   guint src_pin = G_MAXUINT, dst_pin = G_MAXUINT;
   for (guint p = 0; p < tv.nodes[src_node].port_count; p++) {
      if (tv.nodes[src_node].ports[p].output) {
         src_pin = p;
         break;
      }
   }
   for (guint p = 0; p < tv.nodes[dst_node].port_count; p++) {
      if (!tv.nodes[dst_node].ports[p].output) {
         dst_pin = p;
         break;
      }
   }
   assert(src_pin != G_MAXUINT && dst_pin != G_MAXUINT);
   assert(rr_audio_route_page_move(audio_document, tv.ids[dst_node], page2));
   guint a_node = audio_trunk_base() + trunk_index * 2u;
   guint b_node = a_node + 1;
   assert(!strcmp(tv.nodes[a_node].detail, "Audio / CAT trunk"));
   assert(!strcmp(tv.nodes[b_node].detail, "Audio / CAT trunk"));
   assert(tv.nodes[a_node].ports[0].x == 0.);
   assert(tv.nodes[b_node].ports[0].x == RR_GTK_GRAPH_NODE_W);
   assert(audio_trunk_attach(&tv, a_node, 0, src_node, src_pin));
   assert(audio_document->trunks[trunk_index].circuits == 1);
   assert(audio_document->trunks[trunk_index].channel[0].direction == 1);
   assert(audio_document->trunks[trunk_index].channel[0].source[0]);
   server_audio_view_clear(&tv);
   server_audio_view_build(&tv);
   assert(audio_trunk_attach(&tv, b_node, 0, dst_node, dst_pin));
   assert(audio_document->trunks[trunk_index].channel[0].destination[0]);
   server_audio_view_clear(&tv);
   server_audio_view_build(&tv);
   guint trunk_edge = G_MAXUINT;
   for (guint e = 0; e < tv.edge_count; e++) {
      if (tv.edges[e].from == a_node || tv.edges[e].from == b_node || tv.edges[e].to == a_node || tv.edges[e].to == b_node) {
         trunk_edge = e;
         break;
      }
   }
   assert(trunk_edge != G_MAXUINT);
   assert(audio_trunk_disconnect(&tv, trunk_edge));
   server_audio_view_clear(&tv);
   char *saved_trunk = rr_audio_route_document_format(audio_document);
   assert(saved_trunk);
   rr_audio_route_document_t *trunk_parsed = g_new0(rr_audio_route_document_t, 1);
   char parse_err[256];
   assert(rr_audio_route_document_parse(saved_trunk, trunk_parsed, parse_err, sizeof(parse_err)));
   assert(trunk_parsed->trunk_count == 1);
   assert(trunk_parsed->trunks[0].page[0] == 1);
   assert(trunk_parsed->trunks[0].page[1] == page2);
   assert(!strcmp(trunk_parsed->trunks[0].label, "Audio / CAT trunk"));
   g_free(saved_trunk);
   g_free(trunk_parsed);
   /* Remote readback changes only the view. No graph revision, dirty
    * bit or staged trunk wiring can be changed by a status packet. */
   assert(audio_rigs && audio_rigs->len);
   /* Exactly one rig-group picker is offered by the shared page-menu
    * path, and specialist connections remain children of Wires. */
   GtkWidget *context_menu = gtk_menu_new();
   audio_page_menu_append(context_menu, "test.block");
   GList *menu_items = gtk_container_get_children(GTK_CONTAINER(context_menu));
   unsigned rig_group_entries = 0;
   for (GList *it = menu_items; it; it = it->next) {
      const char *label = gtk_menu_item_get_label(GTK_MENU_ITEM(it->data));
      if (label && !g_ascii_strcasecmp(label, "Add to rig group"))
         rig_group_entries++;
   }
   g_list_free(menu_items);
   assert(rig_group_entries == 1);
   gtk_widget_destroy(context_menu);
   GtkWidget *wire_submenu = gtk_menu_new();
   GtkWidget *disconnect_choice = gtk_menu_item_new_with_label("Disconnect PCM output");
   GPtrArray *wire_choices = g_ptr_array_new();
   g_ptr_array_add(wire_choices, disconnect_choice);
   audio_wire_choices_append(wire_submenu, wire_choices);
   assert(gtk_widget_get_parent(disconnect_choice) == wire_submenu);
   gtk_widget_destroy(wire_submenu);
   const gboolean draft_was_dirty = audio_dirty;
   const gint64 revision_before_status = audio_revision;
   dict *live_status = dict_new();
   rr_server_audio_rig_view_t *live_rig = g_ptr_array_index(audio_rigs, 0);
   dict_add(live_status, "id", live_rig->id);
   dict_add(live_status, "capture_runtime", "ready");
   dict_add(live_status, "playback_runtime", "opening");
   assert(gtk_server_routing_result("server-audio-routing", "status-rig", live_status, audio_profile));
   assert(!strcmp(live_rig->capture_runtime, "ready"));
   assert(!strcmp(live_rig->playback_runtime, "opening"));
   assert(audio_dirty == draft_was_dirty && audio_revision == revision_before_status);
   dict_free(live_status);
   /* The slider must update the active subscription, not request a
    * routing snapshot; hiding the tab must send no subsequent updates. */
   GtkWidget *rate = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, .1, 5., .1);
   gtk_range_set_value(GTK_RANGE(rate), 2.5);
   audio_status_rate_changed(GTK_RANGE(rate), NULL);
   audio_status_rate_timer_cancel();
   const unsigned subs_before_rate = status_subscriptions;
   (void)audio_status_rate_send(NULL);
   assert(status_subscriptions == subs_before_rate + 1 && !strcmp(last_status_rate, "2.5"));
   gtk_widget_destroy(rate);
   const unsigned before_close = status_unsubscriptions;
   gtk_widget_hide(window);
   assert(status_unsubscriptions == before_close + 1);
   gtk_widget_show_all(window);
   assert(status_subscriptions == subs_before_rate + 2);
   cairo_destroy(cr);
   cairo_surface_destroy(surface);
   gtk_widget_destroy(window);
   puts("PASS: auto-loading server PCM patchbay, grouped drag, panning and revision isolation");
   return 0;
}
