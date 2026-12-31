// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
// Exercise the real GTK selectors against an isolated subscribed-stream catalog.
#include <assert.h>
#include "gtk_test_events.h"
/* The routing fixture owns a deterministic utility inventory without
 * spawning DSP workers. Exercise the real production gesture resolver. */
#define rr_audio_utility_get fixture_utility_get
#define rr_audio_utility_port_mask fixture_utility_port_mask
#define rr_local_modem_get fixture_modem_get
#define rr_local_modem_request fixture_modem_request
#include <rrclient/gtk/gtk.audio-routing.c>
#undef rr_audio_utility_get
#undef rr_audio_utility_port_mask
#undef rr_local_modem_get
#undef rr_local_modem_request
static unsigned fixture_generator_rate;
static unsigned fixture_beep_rate;
static unsigned fixture_switch_rate;
static unsigned fixture_af_rate;
static gboolean fixture_af_auto;
static const char *fixture_modem_engine;
static rr_local_modem_request_t fixture_last_modem_request;
static unsigned fixture_modem_requests;
void fixture_modem_request(const rr_local_modem_request_t *request) {
   assert(request);
   fixture_last_modem_request = *request;
   fixture_modem_requests++;
}
bool fixture_modem_get(unsigned slot, rr_local_modem_entry_t *out) {
   if (!fixture_modem_engine || slot != 1 || !out) return false;
   *out = (rr_local_modem_entry_t){.slot = slot, .running = false};
   g_strlcpy(out->engine, fixture_modem_engine, sizeof(out->engine));
   return true;
}
/* These tests do not join a remote rig. Boolean room sources are inert. */
bool rr_roomtx_control_source(const char *transport_id, unsigned output_pin,
                              char *out, size_t capacity) {
   (void)transport_id;
   (void)output_pin;
   if (capacity) {
      out[0] = 0;
   }
   return false;
}
bool rr_roomtx_ptt_binding(const char *transport_id, char *out, size_t capacity) {
   (void)transport_id;
   if (capacity) {
      out[0] = 0;
   }
   return false;
}

bool fixture_utility_get(unsigned slot, rr_audio_utility_info_t *out) {
   if(!out)return false;
   if (slot == 5 && fixture_af_rate) {
      *out=(rr_audio_utility_info_t){.active=true,
         .kind=RR_UTILITY_AF_VIEW,.rate_hz=fixture_af_rate,
         .rate_auto=fixture_af_auto,.route='M'};
      return true;
   }
   if (slot == 4 && fixture_switch_rate) {
      *out = (rr_audio_utility_info_t){.active = true, .kind = 'Z',
         .rate_hz = fixture_switch_rate, .route = 'M'};
      return true;
   }
   if(slot==3 && fixture_beep_rate) {
      *out=(rr_audio_utility_info_t){
         .active=true,.kind='F',.rate_hz=fixture_beep_rate,.route='M'
      };
      return true;
   }
   if (!fixture_generator_rate || slot != 2)
      return false;
   *out = (rr_audio_utility_info_t){.active = true, .kind = '5',
      .rate_hz = fixture_generator_rate, .route = 'M'};
   return true;
}
unsigned fixture_utility_port_mask(char kind) {
   if(kind==RR_UTILITY_AF_VIEW)return RR_UTILITY_IN_A|RR_UTILITY_IN_B;
   return rr_audio_utility_testgen(kind) ?
      RR_UTILITY_OUT_A | rr_audio_utility_generator_mask(kind) : 0;
}
GtkWidget *main_window, *main_notebook, *rx_vol_slider, *rx_rig_vol_slider;
void gtk_help_context_refresh(void) { /* Test has no help window. */
}
void gtk_server_routing_auto_highlight_sync(gboolean enabled) {
   (void)enabled;
}

GtkWidget *create_volbox(void) {
   return gtk_label_new("Volume");
}

bool audio_set_rx_volume(int percent) {
   return true;
}

bool audio_set_rx_channel_volume(unsigned channel, int percent) {
   return true;
}

GtkWidget *gtk_tabs_panel_restore_add(GtkNotebook *notebook, const char *title, GCallback callback, gpointer data) {
   return NULL;
}

void gtk_tabs_panel_restore_remove(GtkWidget *tab) {
}

static struct rrclient_rx_stream catalog[4];
static size_t catalog_count;
static unsigned writes, shows;
size_t audio_rx_streams(struct rrclient_rx_stream *streams, size_t capacity) {
   if (streams) {
      memcpy(streams, catalog, MIN(capacity, catalog_count) * sizeof(*streams));
   }

   return catalog_count;
}

bool audio_set_rx_stream_route(const char *id, char output) {
   for (size_t i = 0; i < catalog_count; i++) {
      if (!strcmp(catalog[i].id, id)) {
         if (catalog[i].output != output) {
            catalog[i].output = output;
            writes++;
            event_emit("client.audio.route.changed", NULL, NULL);
         }

         return true;
      }
   }

   return false;
}

static void flush(void) {
   while (g_main_context_pending(NULL)) {
      g_main_context_iteration(NULL, false);
   }
}

static void catalog_changed(void) {
   event_emit("client.audio.streams.changed", NULL, NULL);
   flush();
}

/* Audio Routing now uses a compact floating Volume widget plus a separate
 * graph page. The old ear_combo/split-receiver selector UI was removed. */
/* A failed/offline sibling must never poison another live PCM branch.
 * On recovery its saved wire becomes eligible without losing topology. */
static void test_independent_pcm_wire_states(void) {
   rr_audio_graph_snapshot_t *g=g_new0(rr_audio_graph_snapshot_t,1);
   g->node_count=3;
   for(unsigned i=0;i<3;i++) {
      g->nodes[i].health=RR_AG_HEALTHY;
      g->nodes[i].rate_hz=48000;
      g->nodes[i].downstream_rate_hz=48000;
      graph_missing_since[i]=0;
   }
   g_strlcpy(g->nodes[0].id,"test.sdr",sizeof(g->nodes[0].id));
   g_strlcpy(g->nodes[1].id,"local.mix.rx.hq",sizeof(g->nodes[1].id));
   g_strlcpy(g->nodes[2].id,"test.other",sizeof(g->nodes[2].id));
   rr_ag_view_link_t healthy={
      .src=0,.dst=1,.kind=RR_AG_NORMAL,
      .src_channels=RR_AG_CHANNEL_LEFT,
      .dst_channels=RR_AG_CHANNEL_LEFT
   };
   rr_ag_view_link_t sibling=healthy;
   sibling.dst=2;
   assert(!routing_link_invalid(g,&healthy,0));
   assert(!routing_link_invalid(g,&sibling,0));
   graph_missing_since[2]=g_get_monotonic_time();
   assert(!routing_link_invalid(g,&healthy,0));
   assert(routing_link_invalid(g,&sibling,0));
   graph_missing_since[2]=0;
   g->nodes[2].health=RR_AG_STOPPED;
   assert(!routing_link_invalid(g,&healthy,0));
   assert(routing_link_invalid(g,&sibling,0));
   g->nodes[2].health=RR_AG_HEALTHY;
   assert(!routing_link_invalid(g,&sibling,0));
   g->nodes[1].health=RR_AG_FAILED;
   assert(routing_link_invalid(g,&healthy,0));
   assert(!routing_link_invalid(g,&sibling,0));
   g->nodes[1].health=RR_AG_HEALTHY;
   /* SDR clock switch: only the 16k detector branch goes red. The HQ
    * mixer branch remains live. It recovers as soon as rates agree. */
   g_strlcpy(g->nodes[2].id,"proc.utility.3",sizeof(g->nodes[2].id));
   rr_audio_graph_snapshot_t *saved=graph_snapshot;
   graph_snapshot=g;
   fixture_beep_rate=16000;
   assert(!routing_link_invalid(g,&healthy,0));
   assert(routing_link_invalid(g,&sibling,0));
   fixture_beep_rate=48000;
   g->nodes[2].rate_hz=48000;
   assert(!routing_link_invalid(g,&healthy,0));
   assert(!routing_link_invalid(g,&sibling,0));
   fixture_beep_rate=16000;
   graph_snapshot=saved;
   fixture_beep_rate=0;
   graph_missing_since[0]=graph_missing_since[1]=graph_missing_since[2]=0;
   g_free(g);
}
static void test_active_drag_remap(void) {
   const guint reorder[]={1,2,0};
   graph_node_drag=1;
   graph_node_moved=TRUE;
   graph_group_member[0]=TRUE;
   graph_group_member[1]=TRUE;
   graph_group_origin_x[0]=111.;
   graph_group_origin_y[0]=222.;
   graph_group_origin_x[1]=333.;
   graph_group_origin_y[1]=444.;
   assert(routing_graph_drag_remap(reorder,3,3));
   assert(graph_node_drag==2 && graph_node_moved);
   assert(graph_group_member[1] && graph_group_member[2]);
   assert(graph_group_origin_x[1]==111. && graph_group_origin_y[1]==222.);
   assert(graph_group_origin_x[2]==333. && graph_group_origin_y[2]==444.);
   const guint removed[]={G_MAXUINT,0,1};
   graph_node_drag=0;
   assert(!routing_graph_drag_remap(removed,3,3));
   assert(graph_node_drag==-1 && !graph_node_moved);
   assert(!graph_group_member[1] && !graph_group_member[2]);
}
int main(int argc, char **argv) {
   test_active_drag_remap();
   test_independent_pcm_wire_states();
   gtk_test_events_init();
   gtk_init(&argc, &argv);
   main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *overlay = gtk_overlay_new();
   main_notebook = gtk_notebook_new();
   gtk_container_add(GTK_CONTAINER(overlay), main_notebook);
   gtk_container_add(GTK_CONTAINER(main_window), overlay);
   gtk_widget_show_all(main_window);

   gtk_audio_routing_init();
   flush();
   /* The stable worker is named "time", but the picker must expose both
    * radio stations; CHU uses a different over-the-air time format. */
   const rr_modem_descriptor_t *wwv = rr_modem_descriptor_find("time");
   const rr_modem_ui_descriptor_t *wwv_modes = rr_modem_ui_find("time");
   assert(wwv && !strcmp(wwv->executable, "rrmodem-time"));
   assert((wwv->capabilities & RR_MODEM_CAP_RX) && !(wwv->capabilities & RR_MODEM_CAP_TX_AUDIO));
   assert(wwv_modes && rr_modem_ui_has_mode_choice(wwv_modes));
   assert(!strcmp(rr_modem_ui_default_mode(wwv_modes), "WWV"));
   /* PCM eligibility is a port/format capability, not a SOURCE block
    * category. Generators, filters and SRCs expose processor outputs. */
   rr_ag_view_node_t producer = {0};
   g_strlcpy(producer.id, "proc.utility.1", sizeof(producer.id));
   producer.type = RR_AG_PROCESSOR;
   producer.pcm_output = TRUE;
   producer.channels = 1;
   producer.sample_format = RR_PCM_S16LE;
   const unsigned pcm_rates[] = {16000u, 44100u, 48000u};
   for (unsigned i = 0; i < G_N_ELEMENTS(pcm_rates); i++) {
      producer.rate_hz = producer.downstream_rate_hz = pcm_rates[i];
      assert(routing_modem_source(&producer));
      assert(routing_lv2_source(&producer));
   }
   producer.pcm_output = FALSE;
   assert(!routing_modem_source(&producer));
   assert(!routing_lv2_source(&producer));
   producer.pcm_output = TRUE;
   producer.channels = 2;
   assert(!routing_modem_source(&producer));
   producer.channels = 1;
   producer.rate_hz = producer.downstream_rate_hz = 8000;
   assert(!routing_modem_source(&producer));
   assert(routing_panel && routing_window && GTK_IS_WIDGET(routing_window));
   assert(!gtk_widget_get_visible(routing_window));
   assert(split_rx && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(split_rx)));
   assert(ear_volume[0] && ear_volume[1]);
   assert(show_token && snapshot_token && graph_token && routes_token);

   /* A mono source can terminate at L, R or the center Y socket. Test
    * the actual routing geometry, not a hardcoded screen coordinate. */
   const double yl=RR_GTK_GRAPH_PIN_L_Y,yr=RR_GTK_GRAPH_PIN_R_Y;
   assert(routing_mono_stereo_drop(yl)==0);
   assert(routing_mono_stereo_drop((yl+yr)*.5)==2);
   assert(routing_mono_stereo_drop(yr)==1);
   assert(routing_stereo_drop_y(2)==(yl+yr)*.5);
   /* Full editor hit tests: source -> Y input and Y input -> source
    * must both resolve to the same paired L+R destination. */
   rr_audio_graph_snapshot_t *before_y=graph_snapshot;
   rr_audio_graph_snapshot_t *yv=g_new0(rr_audio_graph_snapshot_t,1);
   yv->node_count=2;
   g_strlcpy(yv->nodes[0].id,"test.mono",sizeof(yv->nodes[0].id));
   yv->nodes[0].type=RR_AG_SOURCE;
   yv->nodes[0].health=RR_AG_HEALTHY;
   yv->nodes[0].channels=1;
   yv->nodes[0].rate_hz=16000;
   yv->nodes[0].downstream_rate_hz=16000;
   yv->nodes[0].pcm_output=TRUE;
   g_strlcpy(yv->nodes[1].id,"local.mix.rx.lq",sizeof(yv->nodes[1].id));
   yv->nodes[1].type=RR_AG_MIXER;
   yv->nodes[1].health=RR_AG_HEALTHY;
   yv->nodes[1].channels=2;
   graph_snapshot=yv;
   graph_missing_since[0]=graph_missing_since[1]=0;
   routing_position_t *mono_pos=routing_position("test.mono");
   routing_position_t *mixer_pos=routing_position("local.mix.rx.lq");
   mono_pos->x=20;mono_pos->y=25;
   mixer_pos->x=360;mixer_pos->y=25;
   const double middle=mixer_pos->y+routing_stereo_drop_y(2);
   gint hit_node=0,hit_channel=-1;
   gboolean input=FALSE;
   assert(graph_port_at(mixer_pos->x,middle,&hit_node,&hit_channel,&input));
   assert(hit_node==-2 && hit_channel==2 && input);
   double sx=0,sy=0;gint resolved=-1;
   graph_drag_source=0;graph_drag_channel=0;graph_drag_mixer=FALSE;
   assert(routing_drag_target(mixer_pos->x,middle,&resolved,&sx,&sy));
   assert(resolved==0 && graph_drag_dest_channel==2 && sy==middle);
   graph_drag_source=-2;graph_drag_channel=2;graph_drag_mixer=TRUE;
   assert(routing_drag_target(mono_pos->x+RR_GTK_GRAPH_NODE_W,
                              mono_pos->y+RR_GTK_GRAPH_PIN_MONO_Y,
                              &resolved,&sx,&sy));
   assert(resolved==0 && graph_drag_dest_channel==2);
   /* A saved RX endpoint remains patchable while its producer is absent.
    * These routes are blueprint-only, never live PCM operations. */
   g_strlcpy(yv->nodes[0].id, "saved.rx.1234567890abcdef", sizeof(yv->nodes[0].id));
   routing_position_t *saved_pos = routing_position(yv->nodes[0].id);
   saved_pos->x = mono_pos->x;
   saved_pos->y = mono_pos->y;
   yv->nodes[0].health = RR_AG_STOPPED;
   yv->nodes[0].read_only = TRUE;
   graph_missing_since[0] = g_get_monotonic_time();
   routing_show_inactive_blocks = TRUE;
   assert(routing_offline_source(0));
   assert(routing_endpoint_inactive(0));
   graph_missing_since[0]=0;
   assert(routing_endpoint_inactive(0)); /* STOPPED, but not missing */
   graph_missing_since[0]=g_get_monotonic_time();
   assert(graph_port_at(mono_pos->x + RR_GTK_GRAPH_NODE_W,
                        mono_pos->y + RR_GTK_GRAPH_PIN_L_Y, &hit_node, &hit_channel, &input));
   assert(hit_node == 0 && hit_channel == 0 && !input);
   graph_drag_source = 0;
   graph_drag_channel = 0;
   graph_drag_mixer = FALSE;
   assert(routing_drag_target(mixer_pos->x, mixer_pos->y + RR_GTK_GRAPH_PIN_L_Y,
                              &resolved, &sx, &sy));
   assert(resolved == 0);
   graph_set_channel(0, 0, TRUE);
   assert(yv->link_count == 1 && yv->links[0].src == 0 && yv->links[0].dst == 1);
   assert(yv->links[0].dst_channels == RR_AG_CHANNEL_LEFT);
   graph_set_channel(0, 1, TRUE);
   assert(yv->link_count == 1 && yv->links[0].dst_channels == RR_AG_CHANNEL_STEREO);
   assert(routing_disconnect_link(0, 0));
   assert(yv->link_count == 1 && yv->links[0].dst_channels == RR_AG_CHANNEL_RIGHT);
   assert(routing_disconnect_link(0, 1));
   assert(yv->link_count == 0);
   /* A registered but disconnected receiver uses the same saved-wire
    * planner in either direction. */
   graph_missing_since[0] = 0;
   graph_drag_source=0; graph_drag_channel=0; graph_drag_mixer=FALSE;
   assert(routing_drag_target(mixer_pos->x,mixer_pos->y+RR_GTK_GRAPH_PIN_L_Y,&resolved,&sx,&sy));
   assert(routing_offline_target==1 && routing_offline_src_mask==RR_AG_CHANNEL_LEFT);
   graph_drag_source=-2; graph_drag_channel=0; graph_drag_mixer=TRUE;
   assert(routing_drag_target(mono_pos->x+RR_GTK_GRAPH_NODE_W,mono_pos->y+RR_GTK_GRAPH_PIN_L_Y,&resolved,&sx,&sy));
   assert(routing_offline_target==1 && routing_offline_dst_mask==RR_AG_CHANNEL_LEFT);
   routing_offline_target=-1;
   graph_missing_since[0] = 0;
   graph_drag_source=graph_drag_channel=-1;graph_drag_mixer=FALSE;
   graph_snapshot=before_y;
   g_free(yv);
   assert(!strcmp(routing_connection_short_reason(
      "Modem PCM socket or connection handler unavailable (OUT 16000 Hz/1 ch, IN 16000 Hz/1 ch; pins 0 -> 0)"),
      "Modem socket unavailable"));
   assert(!strcmp(routing_connection_short_reason(
      "Modem does not accept this sample rate (OUT 16000 Hz/1 ch, IN 48000 Hz/1 ch; pins 0 -> 0)"),
      "Incompatible sample rates"));
   /* A spare output and an RX sink with only aggregate format metadata
    * must wire in both directions, including a stopped configured modem. */
   rr_audio_graph_snapshot_t *mv = g_new0(rr_audio_graph_snapshot_t, 1);
   mv->node_count = 3;
   graph_snapshot = mv;
   graph_missing_since[0] = graph_missing_since[1] = graph_missing_since[2] = 0;
   g_strlcpy(mv->nodes[2].id, "proc.utility.4", sizeof(mv->nodes[2].id));
   mv->nodes[2].type = RR_AG_PROCESSOR;
   mv->nodes[2].health = RR_AG_HEALTHY;
   g_strlcpy(mv->nodes[0].id, "proc.utility.4.N1", sizeof(mv->nodes[0].id));
   mv->nodes[0].type = RR_AG_SOURCE;
   mv->nodes[0].health = RR_AG_HEALTHY;
   g_strlcpy(mv->nodes[1].id, "modem1.rx", sizeof(mv->nodes[1].id));
   mv->nodes[1].type = RR_AG_SINK;
   mv->nodes[1].health = RR_AG_HEALTHY;
   mv->nodes[1].channels = 1;
   mv->nodes[1].rate_hz = 16000;
   fixture_modem_engine = "ft8";
   routing_position_t *sp = routing_position("proc.utility.4.N1");
   routing_position_t *mp = routing_position("modem1.rx");
   sp->x = 20; sp->y = 25; mp->x = 600; mp->y = 25;
   for (unsigned i = 0; i < G_N_ELEMENTS(pcm_rates); i++) {
      fixture_switch_rate = pcm_rates[i];
      guint count = 0;
      const rr_gtk_graph_port_t *out = routing_face_ports(&mv->nodes[0], &count);
      assert(out && count == 1 && !out->unbound && out->output);
      assert(!strcmp(out->name, "SPARE") && out->socket_id == 1);
      assert(out->x == RR_GTK_GRAPH_NODE_W);
      double ox = routing_node_x(&mv->nodes[0]) + out->x;
      double oy = routing_node_y(&mv->nodes[0]) + out->y;
      const rr_gtk_graph_port_t *in = routing_face_ports(&mv->nodes[1], &count);
      assert(in && count == 1 && in->signal == RR_GTK_GRAPH_SIGNAL_AUDIO);
      double ix = routing_node_x(&mv->nodes[1]) + in->x;
      double iy = routing_node_y(&mv->nodes[1]) + in->y;
      gint picked = -1, ordinal = -1;
      gboolean input = TRUE;
      assert(graph_port_at(ox, oy, &picked, &ordinal, &input));
      assert(picked == 0 && ordinal == 0 && !input);
      graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
      routing_meter_pcm_slot = 1;
      graph_drag_utility_pcm_action = 'i';
      graph_drag_utility_slot = 3;
      routing_roomtx_target = 0;
      assert(routing_drag_target(ix, iy, &resolved, &sx, &sy));
      assert(!routing_meter_pcm_slot && !graph_drag_utility_pcm_action &&
             !graph_drag_utility_slot && routing_roomtx_target == -1);
      assert(resolved == 0 && graph_drag_modem_target == 1 && graph_drag_modem_source_pin == 0);
      const unsigned requests = fixture_modem_requests;
      routing_graph_commit_connected_target(resolved);
      assert(fixture_modem_requests == requests + 1);
      assert(fixture_last_modem_request.action == RR_LOCAL_MODEM_ROUTE);
      assert(fixture_last_modem_request.slot == 1);
      assert(!strcmp(fixture_last_modem_request.source, "proc.utility.4.N1"));
      graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
      assert(routing_drag_target(ox, oy, &resolved, &sx, &sy));
      assert(resolved == 0 && graph_drag_modem_target == 1 && graph_drag_modem_source_pin == 0);
      routing_graph_commit_connected_target(resolved);
      assert(fixture_modem_requests == requests + 2);
      assert(fixture_last_modem_request.slot == 1);
      assert(!strcmp(fixture_last_modem_request.source, "proc.utility.4.N1"));
   }
   fixture_modem_engine = "acars";
   fixture_switch_rate = 16000;
   graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(!routing_drag_target(routing_node_x(&mv->nodes[1]),
      routing_node_y(&mv->nodes[1]) + RR_GTK_GRAPH_PIN_MONO_Y, &resolved, &sx, &sy));
   fixture_switch_rate = 48000;
   assert(routing_drag_target(routing_node_x(&mv->nodes[1]),
      routing_node_y(&mv->nodes[1]) + RR_GTK_GRAPH_PIN_MONO_Y, &resolved, &sx, &sy));
   fixture_switch_rate = 0;
   fixture_modem_engine = NULL;
   graph_drag_source = graph_drag_channel = -1; graph_drag_mixer = FALSE;
   graph_drag_modem_target = -1;
   graph_snapshot = before_y;
   g_free(mv);
   /* Both TX buses must have real draggable output and input sockets.
    * The HQ path is not an alias for the 16k PCM transport. */
   rr_audio_graph_snapshot_t *txv = g_new0(rr_audio_graph_snapshot_t, 1);
   txv->node_count = 2;
   graph_snapshot = txv;
   graph_missing_since[0] = graph_missing_since[1] = 0;
   for (guint mode = 0; mode < 2; mode++) {
      const char *mix = mode ? "local.mix.tx.hq" : "local.mix.tx.lq";
      const char *transport = mode ? "local.transport.tx.hq" : "local.transport.tx.lq";
      g_strlcpy(txv->nodes[0].id, mix, sizeof(txv->nodes[0].id));
      g_strlcpy(txv->nodes[1].id, transport, sizeof(txv->nodes[1].id));
      txv->nodes[0].type = RR_AG_MIXER;
      txv->nodes[0].pcm_output = TRUE;
      txv->nodes[0].channels = 2;
      txv->nodes[0].health = RR_AG_HEALTHY;
      txv->nodes[1].type = RR_AG_PROCESSOR;
      txv->nodes[1].channels = mode ? 2 : 1;
      txv->nodes[1].health = RR_AG_HEALTHY;
      routing_position_t *mp = routing_position(mix);
      routing_position_t *tp = routing_position(transport);
      mp->x = 15; mp->y = 20;
      tp->x = 370; tp->y = 20;
      double mx = mp->x + RR_GTK_GRAPH_NODE_W;
      double my = mp->y + RR_GTK_GRAPH_PIN_L_Y;
      double tx = tp->x;
      double ty = tp->y + RR_GTK_GRAPH_PIN_MONO_Y;
      graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
      assert(routing_drag_target(tx, ty, &resolved, &sx, &sy));
      assert(resolved == 0 && routing_tx_transport_hq == !!mode);
      graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
      assert(routing_drag_target(mx, my, &resolved, &sx, &sy));
      assert(resolved == 0 && routing_tx_transport_hq == !!mode);
   }
   /* Native microphone -> HQ mixer remains independent of the LQ path. */
   g_strlcpy(txv->nodes[0].id, "local.dsp0.mic.hq", sizeof(txv->nodes[0].id));
   txv->nodes[0].type = RR_AG_SOURCE;
   txv->nodes[0].channels = 1;
   g_strlcpy(txv->nodes[1].id, "local.mix.tx.hq", sizeof(txv->nodes[1].id));
   txv->nodes[1].type = RR_AG_MIXER;
   txv->nodes[1].channels = 2;
   routing_position_t *hq_mic = routing_position("local.dsp0.mic.hq");
   routing_position_t *hq_mix = routing_position("local.mix.tx.hq");
   hq_mic->x = 15; hq_mic->y = 20;
   hq_mix->x = 370; hq_mix->y = 20;
   graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(routing_drag_target(hq_mix->x, hq_mix->y + RR_GTK_GRAPH_PIN_L_Y,
                              &resolved, &sx, &sy));
   assert(routing_tx_hq_mic_target == 0);
   graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
   assert(routing_drag_target(hq_mic->x + RR_GTK_GRAPH_NODE_W,
                              hq_mic->y + RR_GTK_GRAPH_PIN_MONO_Y,
                              &resolved, &sx, &sy));
   assert(routing_tx_hq_mic_target == 1);
   graph_drag_source = graph_drag_channel = -1;
   graph_drag_mixer = FALSE;
   graph_snapshot = before_y;
   g_free(txv);
   /* A stopped block is still part of the editor's saved view. Hiding
    * inactive blocks must affect visibility only, not the graph itself. */
   rr_audio_graph_snapshot_t *saved_view = graph_snapshot;
   rr_audio_graph_snapshot_t *inactive_view = g_new0(rr_audio_graph_snapshot_t, 1);
   inactive_view->node_count = 1;
   g_strlcpy(inactive_view->nodes[0].id, "test.inactive.audio", sizeof(inactive_view->nodes[0].id));
   inactive_view->nodes[0].type = RR_AG_SOURCE;
   inactive_view->nodes[0].health = RR_AG_STOPPED;
   graph_snapshot = inactive_view;
   gint64 previous_missing = graph_missing_since[0];
   graph_missing_since[0] = g_get_monotonic_time() - (60 * G_USEC_PER_SEC);
   routing_show_inactive_blocks = TRUE;
   assert(routing_pcm_node_visible(&graph_snapshot->nodes[0]));
   routing_show_inactive_blocks = FALSE;
   assert(!routing_pcm_node_visible(&graph_snapshot->nodes[0]));
   /* Hidden blocks still reserve their exact location for later restarts. */
   assert(routing_pcm_node_reserved(&graph_snapshot->nodes[0]));
   routing_show_inactive_blocks = TRUE;
   /* Explicit Delete can retire an offline placeholder and its intended
    * cables, but must refuse to delete a live worker via the view model. */
   inactive_view->node_count = 2;
   rr_ag_view_node_t *live = &inactive_view->nodes[1];
   g_strlcpy(live->id, "test.running.audio", sizeof(live->id));
   live->type = RR_AG_SOURCE;
   live->health = RR_AG_HEALTHY;
   inactive_view->link_count = 1;
   inactive_view->links[0].src = 0;
   inactive_view->links[0].dst = 1;
   inactive_view->links[0].kind = RR_AG_NORMAL;
   graph_missing_since[1] = 0;
   assert(!routing_forget_inactive_block("test.running.audio"));
   assert(routing_forget_inactive_block("test.inactive.audio"));
   assert(graph_snapshot->node_count == 1 && graph_snapshot->link_count == 0);
   assert(!strcmp(graph_snapshot->nodes[0].id, "test.running.audio"));
   g_free(graph_snapshot);
   graph_missing_since[0] = previous_missing;
   graph_snapshot = saved_view;


   /* A wire is requested by stable endpoint identity, not by a process-local
    * client-rx index. Reconnect, refresh, and deletion must not duplicate or
    * resurrect that request. */
   GPtrArray *prior_intents = routing_wire_intents;
   routing_wire_intents = NULL;
   rr_audio_graph_snapshot_t *intent_graph = g_new0(rr_audio_graph_snapshot_t, 1);
   intent_graph->node_count = 2;
   g_strlcpy(intent_graph->nodes[0].id, "client-rx-12", sizeof(intent_graph->nodes[0].id));
   g_strlcpy(intent_graph->nodes[0].stream_profile, "rplywv00", sizeof(intent_graph->nodes[0].stream_profile));
   g_strlcpy(intent_graph->nodes[0].stream_room, "#rig0", sizeof(intent_graph->nodes[0].stream_room));
   g_strlcpy(intent_graph->nodes[1].id, "local.mix.rx.lq", sizeof(intent_graph->nodes[1].id));
   intent_graph->links[0] = (rr_ag_view_link_t){.src = 0, .dst = 1,
      .kind = RR_AG_NORMAL, .src_channels = 1, .dst_channels = 1, .channels = 1};
   intent_graph->link_count = 1;
   routing_intent_add(intent_graph, &intent_graph->links[0]);
   assert(routing_wire_intents && routing_wire_intents->len == 1);
   GKeyFile *wire_file = g_key_file_new();
   routing_intents_save(wire_file);
   g_ptr_array_set_size(routing_wire_intents, 0);
   routing_intents_restore(wire_file, intent_graph);
   assert(routing_wire_intents->len == 1);
   g_key_file_unref(wire_file);
   g_strlcpy(intent_graph->nodes[0].id, "client-rx-83", sizeof(intent_graph->nodes[0].id));
   intent_graph->link_count = 0;
   rr_audio_graph_snapshot_t *wire_runtime = g_new0(rr_audio_graph_snapshot_t, 1);
   wire_runtime->node_count = 2;
   memcpy(wire_runtime->nodes, intent_graph->nodes, 2 * sizeof(intent_graph->nodes[0]));
   routing_intents_merge(intent_graph, wire_runtime);
   assert(intent_graph->link_count == 1);
   assert(((routing_wire_intent_t *)g_ptr_array_index(routing_wire_intents, 0))->pending);
   routing_intents_merge(intent_graph, wire_runtime);
   assert(intent_graph->link_count == 1);
   assert(((routing_wire_intent_t *)g_ptr_array_index(routing_wire_intents, 0))->pending);
   wire_runtime->links[0] = intent_graph->links[0];
   wire_runtime->link_count = 1;
   routing_intents_merge(intent_graph, wire_runtime);
   assert(!((routing_wire_intent_t *)g_ptr_array_index(routing_wire_intents, 0))->pending);
   routing_intent_remove(intent_graph, &intent_graph->links[0]);
   assert(routing_wire_intents->len == 0);
   intent_graph->link_count = 0;
   wire_runtime->link_count = 0;
   routing_intents_merge(intent_graph, wire_runtime);
   assert(intent_graph->link_count == 0);
   g_free(wire_runtime);
   g_free(intent_graph);
   g_ptr_array_unref(routing_wire_intents);
   routing_wire_intents = prior_intents;

   /* A previous build's automatic modem converter is not an authored
    * block. Keep the source-to-modem cable and the selected source lane. */
   rr_audio_graph_snapshot_t *legacy = g_new0(rr_audio_graph_snapshot_t, 1);
   legacy->node_count = 3;
   g_strlcpy(legacy->nodes[0].id, "proc.utility.4.N2", sizeof(legacy->nodes[0].id));
   g_strlcpy(legacy->nodes[1].id, "auto.resample.modem2.rx", sizeof(legacy->nodes[1].id));
   g_strlcpy(legacy->nodes[2].id, "modem2.rx", sizeof(legacy->nodes[2].id));
   legacy->link_count = 2;
   legacy->links[0] = (rr_ag_view_link_t){.src=0,.dst=1,.kind=RR_AG_NORMAL,
      .src_channels=RR_AG_CHANNEL_LEFT,.dst_channels=RR_AG_CHANNEL_LEFT};
   legacy->links[1] = (rr_ag_view_link_t){.src=1,.dst=2,.kind=RR_AG_NORMAL,
      .src_channels=RR_AG_CHANNEL_LEFT,.dst_channels=RR_AG_CHANNEL_LEFT};
   assert(routing_retired_modem_converter(legacy->nodes[1].id, NULL));
   assert(!routing_retired_modem_converter("auto.resample.modem2.rx.extra", NULL));
   assert(!routing_retired_modem_converter("local.resample.rx.hq", NULL));
   assert(!routing_pcm_node_reserved(&legacy->nodes[1]));
   routing_migrate_modem_converter_links(legacy);
   assert(legacy->links[0].src==0 && legacy->links[0].dst==2);
   assert(legacy->links[0].src_channels==RR_AG_CHANNEL_LEFT);
   g_free(legacy);

   /* An unknown plugin kind has no bespoke GTK type case: the typed
    * descriptor controls its named socket order, payload and direction. */
   rr_audio_graph_snapshot_t *prior_plugin_view = graph_snapshot;
   rr_audio_graph_snapshot_t *plugin_view = g_new0(rr_audio_graph_snapshot_t, 1);
   plugin_view->node_count = 2;
   g_strlcpy(plugin_view->nodes[0].id, "plugin.generator", sizeof(plugin_view->nodes[0].id));
   g_strlcpy(plugin_view->nodes[1].id, "plugin.receiver", sizeof(plugin_view->nodes[1].id));
   plugin_view->typed_port_count = 3;
   plugin_view->typed_ports[0] = (rr_ag_view_port_t){
      .node = 0, .socket_id = 71, .signal_type = RR_SIGNAL_IQ, .output = TRUE};
   g_strlcpy(plugin_view->typed_ports[0].label, "I/Q", sizeof(plugin_view->typed_ports[0].label));
   plugin_view->typed_ports[1] = (rr_ag_view_port_t){
      .node = 0, .socket_id = 72, .signal_type = RR_SIGNAL_BOOL, .output = TRUE};
   plugin_view->typed_ports[2] = (rr_ag_view_port_t){
      .node = 1, .socket_id = 499, .signal_type = RR_SIGNAL_IQ, .output = FALSE};
   graph_snapshot = plugin_view;
   guint count = 0;
   const rr_gtk_graph_port_t *plugin_ports = routing_plugin_descriptors(&plugin_view->nodes[0], &count);
   assert(plugin_ports && count == 2 && plugin_ports[0].output);
   assert(plugin_ports[0].signal == RR_GTK_GRAPH_SIGNAL_IQ &&
          !strcmp(plugin_ports[0].name, "I/Q"));
   assert(plugin_ports[1].signal == RR_GTK_GRAPH_SIGNAL_BOOLEAN);
   assert(routing_plugin_socket_position(0, 71) == 0);
   assert(routing_plugin_socket_position(0, 72) == 1);
   assert(routing_plugin_socket_position(1, 499) == 0);
   assert(routing_plugin_socket_position(1, 71) == -1);
   routing_position_t *pgen = routing_position("plugin.generator");
   routing_position_t *psink = routing_position("plugin.receiver");
   pgen->x = 100.;
   pgen->y = 100.;
   psink->x = 500.;
   psink->y = 100.;
   graph_missing_since[0] = graph_missing_since[1] = 0;
   routing_show_inactive_blocks = TRUE;
   gint found_node = -1, found_pin = -1;
   gboolean found_input = TRUE;
   assert(graph_port_at(pgen->x + plugin_ports[0].x,
                        pgen->y + plugin_ports[0].y,
                        &found_node, &found_pin, &found_input));
   assert(found_node == 0 && found_pin == 0 && !found_input);
   assert(graph_port_at(psink->x + RR_GTK_GRAPH_NODE_W * .09,
                        psink->y + 55.,
                        &found_node, &found_pin, &found_input));
   assert(found_node == -2 && found_pin == 0 && found_input);
   graph_snapshot = prior_plugin_view;
   g_free(plugin_view);

   /* Primary microphone: all three blocks have real PCM sockets.
    * The two SRC edges must resolve independently, from EITHER end. */
   rr_audio_graph_snapshot_t *before_mic = graph_snapshot;
   rr_audio_graph_snapshot_t *mic_view = g_new0(rr_audio_graph_snapshot_t, 1);
   const char *mic_ids[] = {"local.dsp0.mic.hq",
                            "local.dsp0.mic.resample.lq",
                            "local.dsp0.mic.lq"};
   mic_view->node_count = 3;
   for (unsigned i = 0; i < 3; i++) {
      rr_ag_view_node_t *node = &mic_view->nodes[i];
      g_strlcpy(node->id, mic_ids[i], sizeof(node->id));
      node->type = i ? RR_AG_PROCESSOR : RR_AG_SOURCE;
      node->health = RR_AG_HEALTHY;
      node->pcm_output = TRUE;
      node->channels = 1;
      node->rate_hz = i == 2 ? 16000 : 48000;
      node->downstream_rate_hz = i == 0 ? 48000 : 16000;
      routing_position_t *position = routing_position(mic_ids[i]);
      position->x = 40. + i * 320.;
      position->y = 40.;
      graph_missing_since[i] = 0;
      if (!routing_block_pages)
         routing_block_pages = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      g_hash_table_replace(routing_block_pages, g_strdup(mic_ids[i]),
                           GUINT_TO_POINTER(rr_logic_canvas_get_page()));
   }
   mic_view->typed_port_count = 6;
   mic_view->typed_ports[0] = (rr_ag_view_port_t){
      .node = 0, .socket_id = RR_AUDIO_SOURCE_MUTE_SOCKET,
      .signal_type = RR_SIGNAL_BOOL, .output = FALSE};
   g_strlcpy(mic_view->typed_ports[0].label, "MUTE",
             sizeof(mic_view->typed_ports[0].label));
   mic_view->typed_ports[1] = (rr_ag_view_port_t){
      .node = 0, .socket_id = RR_AUDIO_CHAT_SOURCE_PCM_SOCKET,
      .signal_type = RR_SIGNAL_PCM, .output = TRUE};
   mic_view->typed_ports[2] = (rr_ag_view_port_t){
      .node = 1, .socket_id = 0x6d01u,
      .signal_type = RR_SIGNAL_PCM, .output = FALSE};
   mic_view->typed_ports[3] = (rr_ag_view_port_t){
      .node = 1, .socket_id = 0x6d02u,
      .signal_type = RR_SIGNAL_PCM, .output = TRUE};
   mic_view->typed_ports[4] = (rr_ag_view_port_t){
      .node = 2, .socket_id = 0x6d03u,
      .signal_type = RR_SIGNAL_PCM, .output = FALSE};
   mic_view->typed_ports[5] = (rr_ag_view_port_t){
      .node = 2, .socket_id = RR_AUDIO_CHAT_SOURCE_PCM_SOCKET,
      .signal_type = RR_SIGNAL_PCM, .output = TRUE};
   graph_snapshot = mic_view;
   routing_show_inactive_blocks = TRUE;
   routing_position_t *hq_pos = routing_position(mic_ids[0]);
   routing_position_t *src_pos = routing_position(mic_ids[1]);
   routing_position_t *lq_pos = routing_position(mic_ids[2]);
   gint src_hit = -1, dst_hit = -1;
   gboolean is_input = FALSE;
   const double mono_y = RR_GTK_GRAPH_PIN_MONO_Y;
   assert(graph_port_at(hq_pos->x + RR_GTK_GRAPH_NODE_W, hq_pos->y + mono_y,
                        &src_hit, &dst_hit, &is_input));
   assert(src_hit == 0 && !is_input && dst_hit == 0);
   assert(graph_port_at(src_pos->x, src_pos->y + mono_y,
                        &src_hit, &dst_hit, &is_input));
   assert(src_hit == -2 && is_input && dst_hit == 0);
   graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(routing_drag_target(src_pos->x, src_pos->y + mono_y,
                              &resolved, &sx, &sy));
   assert(resolved == 0 && routing_mic_rate_input_edge);
   graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
   assert(routing_drag_target(hq_pos->x + RR_GTK_GRAPH_NODE_W,
                              hq_pos->y + mono_y, &resolved, &sx, &sy));
   assert(resolved == 0 && routing_mic_rate_input_edge);
   graph_drag_source = 1; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(routing_drag_target(lq_pos->x, lq_pos->y + mono_y,
                              &resolved, &sx, &sy));
   assert(resolved == 1 && !routing_mic_rate_input_edge);
   graph_drag_source = -3; graph_drag_channel = 0; graph_drag_mixer = TRUE;
   assert(routing_drag_target(src_pos->x + RR_GTK_GRAPH_NODE_W,
                              src_pos->y + mono_y, &resolved, &sx, &sy));
   assert(resolved == 1 && !routing_mic_rate_input_edge);
   /* Native HQ cannot be an executable direct input to the 16k TX mixer. */
   assert(!routing_tx_pcm_device_source(&mic_view->nodes[0]));
   assert(!routing_tx_pcm_device_source(&mic_view->nodes[1]));
   assert(routing_tx_pcm_device_source(&mic_view->nodes[2]));
   /* Every secondary mic uses the SAME two independently identified
    * cables and the canonical local.dspN.mic.lq source ID. */
   char secondary_root[64];
   gboolean secondary_input = FALSE;
   assert(routing_secondary_rate_edge("local.dsp1.mic.hq",
      "local.dsp1.mic.resample.lq", secondary_root, &secondary_input));
   assert(secondary_input && !strcmp(secondary_root, "local.dsp1.mic.lq"));
   assert(routing_secondary_rate_edge("local.dsp1.mic.resample.lq",
      "local.dsp1.mic.lq", secondary_root, &secondary_input));
   assert(!secondary_input && !strcmp(secondary_root, "local.dsp1.mic.lq"));
   assert(!routing_secondary_rate_edge("local.dsp1.mic.hq",
      "local.dsp1.mic.lq", secondary_root, &secondary_input));
   routing_mic_rate_target = -1;
   graph_drag_source = graph_drag_channel = -1;
   graph_drag_mixer = FALSE;
   graph_snapshot = before_mic;
   g_free(mic_view);

   /* The TX mixer-to-transport wire is a real mono PCM destination,
    * editable from the mixer's OUT or the encoder's IN. */
   rr_audio_graph_snapshot_t *before_tx = graph_snapshot;
   rr_audio_graph_snapshot_t *tx_view = g_new0(rr_audio_graph_snapshot_t, 1);
   tx_view->node_count = 2;
   g_strlcpy(tx_view->nodes[0].id, "local.mix.tx.lq", sizeof(tx_view->nodes[0].id));
   g_strlcpy(tx_view->nodes[1].id, "local.transport.tx.lq", sizeof(tx_view->nodes[1].id));
   tx_view->nodes[0].type = RR_AG_MIXER;
   tx_view->nodes[0].channels = 2;
   tx_view->nodes[0].pcm_output = TRUE;
   tx_view->nodes[1].type = RR_AG_PROCESSOR;
   tx_view->nodes[1].channels = 1;
   for (unsigned i = 0; i < 2; i++) {
      tx_view->nodes[i].rate_hz = 16000;
      tx_view->nodes[i].downstream_rate_hz = 16000;
      tx_view->nodes[i].health = RR_AG_HEALTHY;
      graph_missing_since[i] = 0;
      g_hash_table_replace(routing_block_pages,
         g_strdup(tx_view->nodes[i].id), GUINT_TO_POINTER(rr_logic_canvas_get_page()));
   }
   tx_view->typed_port_count = 2;
   tx_view->typed_ports[0] = (rr_ag_view_port_t){
      .node = 1, .socket_id = RR_AUDIO_TX_TRANSPORT_IN_SOCKET,
      .signal_type = RR_SIGNAL_PCM, .output = FALSE};
   tx_view->typed_ports[1] = (rr_ag_view_port_t){
      .node = 1, .socket_id = RR_AUDIO_TX_TRANSPORT_OUT_SOCKET,
      .signal_type = RR_SIGNAL_PCM, .output = TRUE};
   graph_snapshot = tx_view;
   routing_position_t *tx_mix_pos = routing_position("local.mix.tx.lq");
   routing_position_t *tx_transport_pos = routing_position("local.transport.tx.lq");
   tx_mix_pos->x = 50.; tx_mix_pos->y = 50.;
   tx_transport_pos->x = 400.; tx_transport_pos->y = 50.;
   graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(routing_drag_target(tx_transport_pos->x,
      tx_transport_pos->y + RR_GTK_GRAPH_PIN_MONO_Y, &resolved, &sx, &sy));
   assert(resolved == 0 && routing_tx_transport_target == 0);
   graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
   assert(routing_drag_target(tx_mix_pos->x + RR_GTK_GRAPH_NODE_W,
      tx_mix_pos->y + RR_GTK_GRAPH_PIN_R_Y, &resolved, &sx, &sy));
   assert(resolved == 0 && routing_tx_transport_target == 1);
   routing_tx_transport_target = -1;
   graph_drag_source = graph_drag_channel = -1;
   graph_drag_mixer = FALSE;
   graph_snapshot = before_tx;
   g_free(tx_view);

   /* Pink noise is an ordinary mono PCM producer. The actual rendered
    * output socket must connect to either native mixer input or the room
    * transport, from either direction. A rate mismatch plans an SRC. */
   rr_audio_graph_snapshot_t *before_pcm = graph_snapshot;
   rr_audio_graph_snapshot_t *patch = g_new0(rr_audio_graph_snapshot_t, 1);
   patch->node_count = 3;
   const char *ids[] = {"proc.utility.2", "local.mix.tx.lq",
      "room.audio.92255e28-6276-836c-8c9a-94fc8ec46da2.transport.lq"};
   for (unsigned i = 0; i < 3; i++) {
      rr_ag_view_node_t *node = &patch->nodes[i];
      g_strlcpy(node->id, ids[i], sizeof(node->id));
      node->type = i == 1 ? RR_AG_MIXER : RR_AG_PROCESSOR;
      node->health = RR_AG_HEALTHY;
      node->channels = i == 0 ? 1 : 2;
      node->sample_format = RR_PCM_S16LE;
      node->rate_hz = 16000;
      node->downstream_rate_hz = i == 2 ? 0 : 16000;
      node->pcm_output = i != 2;
      graph_missing_since[i] = 0;
      g_hash_table_replace(routing_block_pages, g_strdup(ids[i]),
                           GUINT_TO_POINTER(rr_logic_canvas_get_page()));
   }
   patch->typed_port_count = 3;
   for (unsigned i = 0; i < 3; i++) {
      patch->typed_ports[i] = (rr_ag_view_port_t){
         .node = 2, .socket_id = 0x7200u + i,
         .signal_type = i == 2 ? RR_SIGNAL_BOOL : RR_SIGNAL_PCM,
         .rate_hz = i == 2 ? 0 : 16000, .output = FALSE};
      g_strlcpy(patch->typed_ports[i].label,
                i == 0 ? "L IN" : i == 1 ? "R IN" : "PTT IN",
                sizeof(patch->typed_ports[i].label));
   }
   graph_snapshot = patch;
   fixture_generator_rate = 16000;
   for (unsigned i = 0; i < 3; i++) {
      routing_position_t *pos = routing_position(ids[i]);
      pos->x = 50. + 420. * i;
      pos->y = 60.;
      pos->pinned = TRUE;
   }
   const rr_ag_view_node_t *gen = &patch->nodes[0];
   const rr_ag_view_node_t *mix = &patch->nodes[1];
   const rr_ag_view_node_t *room = &patch->nodes[2];
   guint out_count = 0, room_count = 0;
   const rr_gtk_graph_port_t *out_ports = routing_utility_ports('5', 2, &out_count);
   const rr_gtk_graph_port_t *room_ports = routing_plugin_descriptors(room, &room_count);
   assert(out_count == 2 && room_count == 3);
   const double out_x = routing_node_x(gen) + out_ports[0].x;
   const double out_y = routing_node_y(gen) + out_ports[0].y;
   const double mix_x = routing_node_x(mix);
   const double mix_y = routing_node_y(mix) + RR_GTK_GRAPH_PIN_L_Y;
   const double room_x = routing_node_x(room) + room_ports[0].x;
   const double room_y = routing_node_y(room) + room_ports[0].y;
   graph_drag_source = 0; graph_drag_channel = 0; graph_drag_mixer = FALSE;
   assert(routing_drag_target(mix_x, mix_y, &resolved, &sx, &sy));
   assert(resolved == 0 && graph_drag_utility_pcm_action == 't');
   assert(graph_drag_utility_pcm_src_rate == graph_drag_utility_pcm_dst_rate);
   assert(routing_drag_target(room_x, room_y, &resolved, &sx, &sy));
   assert(resolved == 0 && graph_drag_utility_pcm_action == 'x');
   graph_drag_source = -2; graph_drag_channel = 0; graph_drag_mixer = TRUE;
   assert(routing_drag_target(out_x, out_y, &resolved, &sx, &sy));
   assert(resolved == 0 && graph_drag_utility_pcm_action == 't');
   graph_drag_source = -3;
   assert(routing_drag_target(out_x, out_y, &resolved, &sx, &sy));
   assert(resolved == 0 && graph_drag_utility_pcm_action == 'x');
   fixture_generator_rate = patch->nodes[0].rate_hz = patch->nodes[0].downstream_rate_hz = 48000;
   assert(routing_drag_target(out_x, out_y, &resolved, &sx, &sy));
   assert(graph_drag_utility_pcm_src_rate == 48000 && graph_drag_utility_pcm_dst_rate == 16000);
   assert(!routing_mono_pcm_target(0, 0, 2, 2)); /* PTT is not a PCM input. */
   fixture_generator_rate = 0;
   graph_drag_source = graph_drag_channel = -1;
   graph_drag_mixer = FALSE;
   graph_drag_utility_pcm_slot = 0;
   graph_drag_utility_pcm_action = 0;
   graph_snapshot = before_pcm;
   g_free(patch);

   /* AF waterfall is a passive input: Auto and a matching fixed
    * clock are valid; a mismatched fixed clock must appear inactive. */
   rr_audio_graph_snapshot_t *af_test=g_new0(rr_audio_graph_snapshot_t,1);
   af_test->node_count=2;
   g_strlcpy(af_test->nodes[0].id,"proc.utility.3",
             sizeof(af_test->nodes[0].id));
   g_strlcpy(af_test->nodes[1].id,"proc.utility.5",
             sizeof(af_test->nodes[1].id));
   af_test->nodes[0].rate_hz=af_test->nodes[0].downstream_rate_hz=48000;
   af_test->nodes[1].rate_hz=16000;
   fixture_beep_rate=48000;
   fixture_af_rate=16000;
   fixture_af_auto=TRUE;
   assert(!routing_native_dsp_wire_rate_invalid(af_test,0,1,0));
   fixture_af_auto=FALSE;
   assert(routing_native_dsp_wire_rate_invalid(af_test,0,1,0));
   fixture_af_rate=48000;
   assert(!routing_native_dsp_wire_rate_invalid(af_test,0,1,0));
   fixture_af_rate=fixture_beep_rate=0;
   g_free(af_test);

   /* Reentrant initialization must not create a second panel or event hooks. */
   GtkWidget *first_panel = routing_window;
   gtk_audio_routing_init();
   assert(routing_window == first_panel);

   gtk_volume_toggle();
   flush();
   assert(gtk_widget_get_visible(routing_window));
   gtk_volume_toggle();
   flush();
   assert(!gtk_widget_get_visible(routing_window));

   catalog[0] = (struct rrclient_rx_stream){.id = "rx1", .server = "first", .room = "#rig0", .uuid = "uuid1", .codec = "pc16", .output = 'S'};
   catalog_count = 1;
   unsigned before = writes;
   event_emit("client.audio.route.changed", NULL, NULL);
   flush();
   assert(writes == before);

   gtk_audio_routing_shutdown();
   assert(!routing_panel && !routing_window && !routing_watchdog_source);
   assert(!show_token && !snapshot_token && !graph_token && !routes_token);
   gtk_widget_destroy(main_window);
   main_window = main_notebook = NULL;
   puts("PASS: Routing volume panel init, toggle, event refresh and shutdown");
   return 0;
}
