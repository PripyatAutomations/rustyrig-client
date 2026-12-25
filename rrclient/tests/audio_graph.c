// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <assert.h>
#include <stdio.h>
#include <rrclient/audio.graph.h>
#include <librustyrig/audio.engine.h>
#include <rrclient/signal.gate.h>

/* Legacy modem workers take 16 kHz, even when a receiver's native PCM
 * is 44.1 or 48 kHz. Verify the shared FIR accepts both source clocks
 * with continuous history and preserves the duplicated mono channel. */
static void modem_rate_bridge_test(void) {
   const unsigned rates[] = {44100, 48000};
   for (size_t r = 0; r < G_N_ELEMENTS(rates); r++) {
      rr_pcm_resampler_t *converter = rr_pcm_resampler_new(rates[r], 16000);
      assert(converter);
      const size_t frames = rates[r] / 50;
      int16_t stereo[960 * 2] = {0}, output[1024 * 2] = {0};
      for (size_t k = 0; k < frames; k++)
         stereo[k * 2] = stereo[k * 2 + 1] = (int16_t)(k % 400);
      size_t total = 0;
      for (unsigned block = 0; block < 5; block++) {
         size_t produced = 0;
         assert(rr_pcm_resampler_output_bound(converter, frames) <= 1024);
         assert(rr_pcm_resampler_process(converter, stereo, frames, output, 1024, &produced));
         assert(produced > 0 && produced <= 1024);
         total += produced;
         for (size_t k = 0; k < produced; k++)
            assert(output[k * 2] == output[k * 2 + 1]);
      }
      assert(total > 1500 && total < 1620);
      rr_pcm_resampler_free(converter);
   }
}

typedef struct {
   unsigned calls;
   guint32 socket;
   guint32 type;
   int number;
} typed_wire_test_t;
static gboolean typed_wire_receive(const char *dest, guint32 socket, guint32 type,
                                   const void *data, gsize bytes, void *user) {
   typed_wire_test_t *test = user;
   assert(dest && !strcmp(dest, "effect"));
   assert(type == RR_SIGNAL_NUMBER && bytes == sizeof(int));
   test->calls++;
   test->socket = socket;
   test->type = type;
   memcpy(&test->number, data, sizeof(int));
   return TRUE;
}
static void typed_port_graph_tests(void) {
   rr_audio_graph_t *g = rr_audio_graph_new();
   rr_audio_graph_t *server = rr_audio_graph_new();
   rr_audio_graph_snapshot_t *view = g_new0(rr_audio_graph_snapshot_t, 1);
   rr_audio_graph_snapshot_t *combined = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(g && server && view && combined);
   assert(rr_audio_graph_add_node(g, "generator", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "effect", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "monitor", RR_AG_SINK));
   assert(rr_audio_graph_port_register_named(g, "generator", 103, RR_SIGNAL_NUMBER, TRUE, 0, FALSE, "Control Voltage"));
   assert(rr_audio_graph_port_set_label(g, "generator", 103, "Loudness"));
   assert(rr_audio_graph_port_register(g, "generator", 104, RR_SIGNAL_PCM, TRUE, 16000, FALSE));
   assert(rr_audio_graph_port_register(g, "effect", 500, RR_SIGNAL_NUMBER, FALSE, 0, FALSE));
   assert(rr_audio_graph_port_register(g, "effect", 501, RR_SIGNAL_PCM, FALSE, 48000, FALSE));
   assert(rr_audio_graph_port_register(g, "effect", 502, RR_SIGNAL_PCM, FALSE, 16000, FALSE));
   assert(rr_audio_graph_port_register(g, "effect", 503, RR_SIGNAL_NUMBER, TRUE, 0, FALSE));
   assert(rr_audio_graph_port_register(g, "monitor", 9, RR_SIGNAL_NUMBER, FALSE, 0, TRUE));
   assert(!rr_audio_graph_port_register(g, "generator", 103, RR_SIGNAL_BOOL, TRUE, 0, FALSE));
   assert(!rr_audio_graph_port_connect(g, "generator", 104, "effect", 501, NULL)); /* Rate mismatch. */
   assert(!rr_audio_graph_port_connect(g, "generator", 103, "effect", 502, NULL)); /* Type mismatch. */
   guint64 first = 0, second = 0;
   assert(rr_audio_graph_port_connect(g, "generator", 103, "effect", 500, &first));
   assert(first);
   int payload = 123;
   typed_wire_test_t observed = {0};
   assert(rr_audio_graph_port_emit(g, "generator", 103, RR_SIGNAL_NUMBER,
                                   &payload, sizeof(payload), typed_wire_receive,
                                   &observed) == 1);
   assert(observed.calls == 1 && observed.socket == 500 &&
          observed.type == RR_SIGNAL_NUMBER && observed.number == 123);
   assert(rr_audio_graph_port_emit(g, "generator", 103, RR_SIGNAL_PCM,
                                   &payload, sizeof(payload), typed_wire_receive,
                                   &observed) == 0);
   assert(!rr_audio_graph_port_connect(g, "generator", 103, "effect", 500, NULL));
   assert(rr_audio_graph_port_connect(g, "effect", 503, "monitor", 9, &second));
   assert(second != first);
   assert(!rr_audio_graph_port_connect(g, "effect", 503, "generator", 103, NULL)); /* Wrong direction. */
   assert(rr_audio_graph_snapshot(g, view));
   assert(view->typed_port_count == 7 && view->typed_wire_count == 2);
   assert(!strcmp(view->typed_ports[0].label, "Loudness"));
   assert(view->typed_wires[0].source_socket == 103 &&
          view->typed_wires[0].destination_socket == 500 &&
          view->typed_wires[0].signal_type == RR_SIGNAL_NUMBER);
   assert(rr_audio_graph_append_pcm_snapshot(server, view, "rig0"));
   assert(rr_audio_graph_append_pcm_snapshot(server, view, "rig1"));
   assert(rr_audio_graph_snapshot(server, combined));
   assert(combined->typed_port_count == 14 && combined->typed_wire_count == 4);
   assert(!strcmp(combined->typed_ports[0].label, "Loudness"));
   assert(!strcmp(combined->typed_ports[7].label, "Loudness"));
   assert(combined->typed_wires[2].src == 3 && combined->typed_wires[2].dst == 4);
   assert(!rr_audio_graph_append_pcm_snapshot(server, view, "rig0"));
   assert(combined->typed_wires[0].wire_id != combined->typed_wires[2].wire_id);
   rr_audio_graph_t *recreated = rr_audio_graph_new();
   rr_audio_graph_snapshot_t *again = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(recreated && again);
   assert(rr_audio_graph_append_pcm_snapshot(recreated, view, "rig0"));
   assert(rr_audio_graph_snapshot(recreated, again));
   assert(again->typed_wires[0].wire_id == combined->typed_wires[0].wire_id);
   assert(again->typed_wires[1].wire_id == combined->typed_wires[1].wire_id);
   rr_audio_graph_free(recreated);
   g_free(again);
   guint64 pcm_wire = 0;
   assert(rr_audio_graph_port_connect(g, "generator", 104, "effect", 502, &pcm_wire));
   assert(rr_audio_graph_snapshot(g, view));
   rr_ag_origins_t origins = {0};
   assert(rr_audio_graph_snapshot_origins(view, "effect", RR_AG_CHANNEL_LEFT, &origins));
   assert(origins.status == RR_AG_ORIGIN_SINGLE_CANDIDATE);
   assert(origins.candidate_count == 1 &&
          !strcmp(view->nodes[origins.nodes[0]].id, "generator"));
   rr_ag_trace_visit_t trace[RR_AUDIO_GRAPH_MAX_NODES] = {{0}};
   assert(rr_audio_graph_snapshot_walk(view, "effect", true, 3,
                                      1u << RR_AG_NORMAL, trace,
                                      G_N_ELEMENTS(trace)) == 2);
   assert(trace[1].node == 0);
   assert(rr_audio_graph_port_disconnect(g, pcm_wire));
   assert(rr_audio_graph_port_disconnect(g, first));
   assert(!rr_audio_graph_port_disconnect(g, first));
   assert(rr_audio_graph_port_emit(g, "generator", 103, RR_SIGNAL_NUMBER,
                                   &payload, sizeof(payload), typed_wire_receive,
                                   &observed) == 0);
   assert(rr_audio_graph_snapshot(g, view));
   assert(view->typed_wire_count == 1 && view->typed_wires[0].wire_id == second);
   g_free(view);
   g_free(combined);
   rr_audio_graph_free(g);
   rr_audio_graph_free(server);
}
/* Actual listener mixer mute is per stream. One monitor can go
 * silent while a parallel PCM decoder sink retains its own queue and
 * receives the same source without any source-wide MUTE. */
static void talkback_engine_monitor_test(void) {
   rr_audio_engine_t *monitor = rr_audio_engine_new(NULL, NULL);
   rr_audio_engine_t *decoder = rr_audio_engine_new(NULL, NULL);
   assert(monitor && decoder);
   const char *source = "room.audio.test.rx";
   const rr_pcm_stream_format_t format = {16000, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_add_stream_format(monitor, source, &format));
   assert(rr_audio_engine_add_stream_format(decoder, source, &format));
   assert(rr_audio_engine_route(monitor, source, 'S'));
   assert(rr_audio_engine_route(decoder, source, 'S'));
   assert(rr_audio_engine_stream_mute(monitor, source, true));
   rr_audio_stream_status_t listen = {0}, process = {0};
   assert(rr_audio_engine_stream_status(monitor, source, &listen) &&
          listen.muted);
   assert(rr_audio_engine_stream_status(decoder, source, &process) &&
          !process.muted);
   int16_t pcm[320] = {1000};
   rr_audio_engine_t *outputs[] = {monitor, decoder};
   assert(rr_audio_engine_push_pcm_fanout(outputs, 2, source,
                                          pcm, G_N_ELEMENTS(pcm)) >= 1);
   assert(rr_audio_engine_stream_status(decoder, source, &process) &&
          !process.muted);
   assert(rr_audio_engine_stream_status(monitor, source, &listen) &&
          listen.muted);
   assert(rr_audio_engine_stream_mute(monitor, source, false));
   assert(rr_audio_engine_stream_status(monitor, source, &listen) &&
          !listen.muted);
   rr_audio_engine_free(monitor);
   rr_audio_engine_free(decoder);
}

/* Talkback opt-out belongs to the listener's monitor branch, NOT the
 * shared RX source. Control fanout must not disturb modem/decoder/recorder
 * PCM edges, even while the monitor receives a MUTE control signal. */
static void talkback_monitor_fanout_test(void) {
   rr_audio_graph_t *graph = rr_audio_graph_new();
   rr_audio_graph_snapshot_t *view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(graph && view);
   assert(rr_audio_graph_add_node(graph, "rig1.rx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(graph, "rig1.monitor", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(graph, "local.speaker", RR_AG_SINK));
   assert(rr_audio_graph_add_node(graph, "modem.decode", RR_AG_SINK));
   assert(rr_audio_graph_add_node(graph, "waterfall.af", RR_AG_SINK));
   assert(rr_audio_graph_add_node(graph, "recording.rx", RR_AG_SINK));
   assert(rr_audio_graph_add_node(graph, "control.ptt.active", RR_AG_SOURCE));
   assert(rr_audio_graph_set_pcm_rates(graph, "rig1.rx", 0, 16000));
   assert(rr_audio_graph_set_pcm_rates(graph, "rig1.monitor", 16000, 16000));
   const char *consumers[] = {"local.speaker", "modem.decode",
                              "waterfall.af", "recording.rx"};
   for (unsigned i = 0; i < G_N_ELEMENTS(consumers); i++) {
      assert(rr_audio_graph_set_pcm_rates(graph, consumers[i], 16000, 0));
   }
   assert(rr_audio_graph_add_link(graph, "rig1.rx", "rig1.monitor", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(graph, "rig1.monitor", "local.speaker", RR_AG_NORMAL));
   for (unsigned i = 1; i < G_N_ELEMENTS(consumers); i++) {
      assert(rr_audio_graph_add_link(graph, "rig1.rx", consumers[i], RR_AG_NORMAL));
   }
   assert(rr_audio_graph_port_register_named(graph, "control.ptt.active",
      101, RR_SIGNAL_BOOL, TRUE, 0, FALSE, "PTT ACTIVE"));
   assert(rr_audio_graph_port_register_named(graph, "rig1.monitor",
      102, RR_SIGNAL_BOOL, FALSE, 0, FALSE, "MUTE"));
   guint64 mute_wire = 0;
   assert(rr_audio_graph_port_connect(graph, "control.ptt.active", 101,
                                      "rig1.monitor", 102, &mute_wire));
   assert(mute_wire && rr_audio_graph_snapshot(graph, view));
   assert(view->typed_wire_count == 1);
   rr_ag_trace_visit_t hops[RR_AUDIO_GRAPH_MAX_NODES] = {{0}};
   for (unsigned i = 1; i < G_N_ELEMENTS(consumers); i++) {
      size_t count = rr_audio_graph_snapshot_walk(view, consumers[i], true,
         8, 1u << RR_AG_NORMAL, hops, G_N_ELEMENTS(hops));
      assert(count == 2);
      assert(!strcmp(view->nodes[hops[1].node].id, "rig1.rx"));
   }
   /* Disconnecting monitor MUTE never unplugs a decoder cable. */
   assert(rr_audio_graph_port_disconnect(graph, mute_wire));
   assert(rr_audio_graph_snapshot(graph, view));
   assert(view->typed_wire_count == 0);
   for (unsigned i = 1; i < G_N_ELEMENTS(consumers); i++) {
      size_t count = rr_audio_graph_snapshot_walk(view, consumers[i], true,
         8, 1u << RR_AG_NORMAL, hops, G_N_ELEMENTS(hops));
      assert(count == 2);
      assert(!strcmp(view->nodes[hops[1].node].id, "rig1.rx"));
   }
   rr_audio_graph_free(graph);
   g_free(view);
}

static void global_rig_graph_tests(void) {
   rr_audio_graph_t *source = rr_audio_graph_new();
   rr_audio_graph_t *server = rr_audio_graph_new();
   rr_audio_graph_snapshot_t *sample = g_new0(rr_audio_graph_snapshot_t, 1);
   rr_audio_graph_snapshot_t *combined = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(source && server && sample && combined);
   assert(rr_audio_graph_add_node(source, "rx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(source, "gain", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(source, "speaker", RR_AG_SINK));
   assert(rr_audio_graph_set_pcm_rates(source, "rx", 0, 16000));
   assert(rr_audio_graph_set_pcm_rates(source, "gain", 16000, 16000));
   assert(rr_audio_graph_set_pcm_rates(source, "speaker", 16000, 0));
   assert(rr_audio_graph_add_link(source, "rx", "gain", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(source, "gain", "speaker", RR_AG_NORMAL));
   assert(rr_audio_graph_snapshot(source, sample));
   assert(rr_audio_graph_append_pcm_snapshot(server, sample, "rig0"));
   assert(rr_audio_graph_append_pcm_snapshot(server, sample, "rig1"));
   assert(rr_audio_graph_node_count(server) == 6);
   assert(rr_audio_graph_link_count(server) == 4);
   assert(rr_audio_graph_snapshot(server, combined));
   assert(!strcmp(combined->nodes[0].id, "rig0.rx"));
   assert(!strcmp(combined->nodes[3].id, "rig1.rx"));
   assert(combined->links[2].src == 3 && combined->links[2].dst == 4);
   /* A duplicate is rejected atomically, without half a rig. */
   assert(!rr_audio_graph_append_pcm_snapshot(server, sample, "rig0"));
   assert(rr_audio_graph_node_count(server) == 6);
   assert(rr_audio_graph_link_count(server) == 4);
   assert(!rr_audio_graph_append_pcm_snapshot(server, sample, "this-rig-name-is-far-too-long-for-the-64-byte-node-id-buffer"));
   assert(rr_audio_graph_node_count(server) == 6);
   g_free(sample);
   g_free(combined);
   rr_audio_graph_free(source);
   rr_audio_graph_free(server);
}

static void clock_domain_tests(void) {
   rr_audio_graph_t *g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "capture.lq", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "mix.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "up.16to48", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "mix.48", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "down.48to16", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "playback.48", RR_AG_SINK));
   assert(rr_audio_graph_set_pcm_rates(g, "capture.lq", 0, 16000));
   assert(rr_audio_graph_set_pcm_rates(g, "mix.lq", 16000, 16000));
   assert(rr_audio_graph_set_pcm_rates(g, "up.16to48", 16000, 48000));
   assert(rr_audio_graph_set_pcm_rates(g, "mix.48", 48000, 48000));
   assert(rr_audio_graph_set_pcm_rates(g, "down.48to16", 48000, 16000));
   assert(rr_audio_graph_set_pcm_rates(g, "playback.48", 48000, 0));
   assert(!rr_audio_graph_set_pcm_rates(g, "mix.48", 16000, 48000));
   assert(!rr_audio_graph_add_link(g, "capture.lq", "mix.48", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "capture.lq", "mix.lq", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "mix.lq", "up.16to48", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "up.16to48", "mix.48", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "mix.48", "playback.48", RR_AG_NORMAL));
   /* A genuinely fixed 16k downstream consumer may require a second
    * boundary; the planner minimizes SRC, but validation permits it. */
   assert(rr_audio_graph_add_link(g, "mix.48", "down.48to16", RR_AG_NORMAL));
   /* Mixer inputs split the legacy stereo request into independently
    * editable L/R edges. The three single-input stages remain stereo. */
   assert(rr_audio_graph_link_count(g) == 7);
   rr_audio_graph_snapshot_t *snapshot = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, snapshot));
   assert(snapshot->nodes[2].rate_hz == 16000);
   assert(snapshot->nodes[2].downstream_rate_hz == 48000);
   assert(snapshot->nodes[2].resampling);
   assert(snapshot->nodes[3].rate_hz == 48000);
   assert(snapshot->links[0].src_channels == RR_AG_CHANNEL_LEFT);
   assert(snapshot->links[1].src_channels == RR_AG_CHANNEL_RIGHT);
   assert(snapshot->links[3].dst_channels == RR_AG_CHANNEL_LEFT);
   assert(snapshot->links[4].dst_channels == RR_AG_CHANNEL_RIGHT);
   g_free(snapshot);
   rr_audio_graph_free(g);

   /* Native 44.1k hardware should be reachable with one 16->44.1 SRC,
    * with no hardcoded 48k intermediate conversion. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "rx16", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "resample441", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "hq441", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "speaker441", RR_AG_SINK));
   assert(rr_audio_graph_set_pcm_rates(g, "rx16", 16000, 16000));
   assert(rr_audio_graph_set_pcm_rates(g, "resample441", 16000, 44100));
   assert(rr_audio_graph_set_pcm_rates(g, "hq441", 44100, 44100));
   assert(rr_audio_graph_set_pcm_rates(g, "speaker441", 44100, 0));
   assert(rr_audio_graph_add_link(g, "rx16", "resample441", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "resample441", "hq441", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "hq441", "speaker441", RR_AG_NORMAL));
   /* The 44.1 kHz mixer likewise has separate L/R connections. */
   assert(rr_audio_graph_link_count(g) == 4);
   rr_audio_graph_free(g);

   /* Configuring a graph after wiring permits a required second SRC
    * while preserving exact downstream clock validation. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "src", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "conv.a", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "conv.b", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "sink", RR_AG_SINK));
   assert(rr_audio_graph_add_link(g, "src", "conv.a", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "conv.a", "conv.b", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "conv.b", "sink", RR_AG_NORMAL));
   assert(rr_audio_graph_set_pcm_rates(g, "src", 0, 16000));
   assert(rr_audio_graph_set_pcm_rates(g, "conv.a", 16000, 48000));
   assert(rr_audio_graph_set_pcm_rates(g, "conv.b", 48000, 16000));
   assert(!rr_audio_graph_set_pcm_rates(g, "sink", 48000, 0));
   assert(rr_audio_graph_set_pcm_rates(g, "sink", 16000, 0));
   rr_audio_graph_free(g);
}
static void graph_capacity_test(void) {
   rr_audio_graph_t *g = rr_audio_graph_new();
   assert(g);
   char name[40];
   for (unsigned i = 0; i < RR_AUDIO_GRAPH_MAX_NODES; i++) {
      snprintf(name, sizeof(name), "capacity.%u", i);
      assert(rr_audio_graph_add_node(g, name, RR_AG_SOURCE));
   }
   assert(!rr_audio_graph_add_node(g, "capacity.overflow", RR_AG_SOURCE));
   rr_audio_graph_snapshot_t *view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, view));
   assert(view->node_count == RR_AUDIO_GRAPH_MAX_NODES);
   g_free(view);
   rr_audio_graph_free(g);
   /* Accept no more edges than the snapshot can faithfully represent. */
   g = rr_audio_graph_new();
   assert(g);
   for (unsigned i = 0; i < 30; i++) {
      snprintf(name, sizeof(name), "bus.%u", i);
      assert(rr_audio_graph_add_node(g, name, i == 0 ? RR_AG_SOURCE : RR_AG_MIXER));
   }
   unsigned added = 0, rejected = 0;
   for (unsigned i = 0; i < 30; i++) {
      for (unsigned j = i + 1; j < 30; j++) {
         char src[32], dst[32];
         snprintf(src, sizeof(src), "bus.%u", i);
         snprintf(dst, sizeof(dst), "bus.%u", j);
         gboolean linked = rr_audio_graph_add_channel_link(g, src, dst, RR_AG_NORMAL, RR_AG_CHANNEL_LEFT);
         if (added < RR_AUDIO_GRAPH_MAX_LINKS) {
            assert(linked);
            added++;
         } else {
            assert(!linked);
            rejected++;
         }
      }
   }
   assert(added == RR_AUDIO_GRAPH_MAX_LINKS && rejected > 0);
   view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, view));
   assert(view->link_count == RR_AUDIO_GRAPH_MAX_LINKS);
   g_free(view);
   rr_audio_graph_free(g);
}
int main(void) {
   talkback_engine_monitor_test();
   talkback_monitor_fanout_test();
   modem_rate_bridge_test();
   typed_port_graph_tests();
   global_rig_graph_tests();
   clock_domain_tests();
   graph_capacity_test();
   /* Soundboard is a mono source with a numeric selector input. The
    * selector must be a distinct typed edge, not a PCM connection. */
   rr_audio_graph_t *board_graph = rr_audio_graph_new();
   assert(board_graph);
   assert(rr_audio_graph_add_node(board_graph, "soundboard.1", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(board_graph, "control.pad", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(board_graph, "local.mix.rx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(board_graph, "local.mix.tx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_numeric_link(board_graph, "control.pad", "soundboard.1", 0));
   assert(!rr_audio_graph_add_numeric_link(board_graph, "control.pad", "soundboard.1", 0));
   assert(!rr_audio_graph_add_numeric_link(board_graph, "control.pad", "soundboard.1", 1));
   assert(rr_audio_graph_add_channel_link(board_graph, "soundboard.1", "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_STEREO));
   rr_audio_graph_snapshot_t *board_view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(board_graph, board_view));
   assert(board_view->node_count == 4 && board_view->link_count == 3);
   assert(board_view->links[0].kind == RR_AG_NUMBER);
   assert(board_view->links[0].control_pin == 0);
   assert(board_view->links[1].kind == RR_AG_NORMAL);
   assert(board_view->links[1].dst_channels == RR_AG_CHANNEL_LEFT);
   assert(board_view->links[2].kind == RR_AG_NORMAL);
   assert(board_view->links[2].dst_channels == RR_AG_CHANNEL_RIGHT);
   g_free(board_view);
   rr_audio_graph_free(board_graph);

   rr_audio_graph_t *g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "sdr", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "fallback", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "eq", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "sink", RR_AG_SINK));
   assert(!rr_audio_graph_add_node(g, "eq", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_channel_link(g, "sdr", "eq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_link(g, "fallback", "eq", RR_AG_BYPASS));
   assert(rr_audio_graph_add_link(g, "eq", "sink", RR_AG_NORMAL));
   assert(!rr_audio_graph_add_link(g, "fallback", "eq", RR_AG_NORMAL));
   assert(!rr_audio_graph_add_link(g, "eq", "sdr", RR_AG_NORMAL));
   assert(!rr_audio_graph_add_link(g, "eq", "sink", RR_AG_NORMAL));
   assert(rr_audio_graph_node_count(g) == 4);
   assert(rr_audio_graph_link_count(g) == 3);
   assert(rr_audio_graph_set_health(g, "sdr", RR_AG_HEALTHY));
   assert(rr_audio_graph_set_health(g, "fallback", RR_AG_HEALTHY));
   assert(!g_strcmp0(rr_audio_graph_input(g, "eq"), "sdr"));
   assert(rr_audio_graph_set_health(g, "sdr", RR_AG_FAILED));
   assert(!g_strcmp0(rr_audio_graph_input(g, "eq"), "fallback"));
   assert(rr_audio_graph_set_health(g, "fallback", RR_AG_FAILED));
   assert(rr_audio_graph_input(g, "eq") == NULL);
   assert(rr_audio_graph_set_health(g, "sdr", RR_AG_HEALTHY));
   assert(!g_strcmp0(rr_audio_graph_input(g, "eq"), "sdr"));
   rr_audio_graph_snapshot_t *view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_set_route(g, "sdr", 'L'));
   assert(rr_audio_graph_snapshot(g, view));
   assert(view->node_count == 4 && view->link_count == 3);
   assert(!g_strcmp0(view->nodes[0].id, "sdr"));
   assert(view->nodes[0].route == 'L');
   assert(view->links[0].channels == RR_AG_CHANNEL_LEFT);
   assert(view->links[1].kind == RR_AG_BYPASS);
   assert(view->links[1].channels == RR_AG_CHANNEL_STEREO);
   g_free(view);
   rr_audio_graph_free(g);
   /* Direct modem audio is a logical TX patch alongside the single real
    * transport input, but this special case must not weaken ordinary sink
    * single-input checks or merge independent PTT/control links. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "tx.transport", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "modem1.tx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "modem2.tx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "other", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "rig.sink", RR_AG_SINK));
   assert(rr_audio_graph_add_node(g, "ordinary.sink", RR_AG_SINK));
   assert(rr_audio_graph_add_link(g, "tx.transport", "rig.sink", RR_AG_NORMAL));
   assert(rr_audio_graph_add_channel_link(g, "modem1.tx", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "modem2.tx", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(!rr_audio_graph_add_channel_link(g, "modem1.tx", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(!rr_audio_graph_add_channel_link(g, "other", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "modem1.tx", "rig.sink", RR_AG_CONTROL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_link(g, "tx.transport", "ordinary.sink", RR_AG_NORMAL));
   assert(!rr_audio_graph_add_channel_link(g, "modem1.tx", "ordinary.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_link_count(g) == 5);
   rr_audio_graph_free(g);
   /* The same logical TX input graph must work whichever endpoint is
    * registered first; the transport is the only real encoder output. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "modem1.tx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "modem2.tx", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "tx.transport", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "rig.sink", RR_AG_SINK));
   assert(rr_audio_graph_add_channel_link(g, "modem1.tx", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "modem2.tx", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "tx.transport", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(!rr_audio_graph_add_channel_link(g, "tx.transport", "rig.sink", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_link_count(g) == 3);
   rr_audio_graph_free(g);
   /* A single mono source can fan out to both independent mixer ears,
    * without combining the two patch cables into one link. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "local.dsp0.mic.lq", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "local.mix.tx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_channel_link(g, "local.dsp0.mic.lq", "local.mix.tx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "local.dsp0.mic.lq", "local.mix.tx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_RIGHT));
   assert(rr_audio_graph_link_count(g) == 2);
   rr_audio_graph_snapshot_t *fanout = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, fanout));
   assert(fanout->links[0].src_channels == RR_AG_CHANNEL_LEFT);
   assert(fanout->links[0].dst_channels == RR_AG_CHANNEL_LEFT);
   assert(fanout->links[1].src_channels == RR_AG_CHANNEL_RIGHT);
   assert(fanout->links[1].dst_channels == RR_AG_CHANNEL_RIGHT);
   g_free(fanout);
   rr_audio_graph_free(g);
   /* LV2 slot IDs are not an execution order. The graph must accept
    * an effect output feeding a lower-numbered slot, provided all nodes
    * have been registered before connecting their edges. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "proc.lv2.1", RR_AG_PROCESSOR));
   assert(rr_audio_graph_set_input_policy(g, "proc.lv2.1", RR_AG_INPUT_PER_CHANNEL));
   assert(rr_audio_graph_add_node(g, "proc.lv2.4", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "local.mix.rx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_channel_link(g, "proc.lv2.4", "proc.lv2.1", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "proc.lv2.1", "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(!rr_audio_graph_add_channel_link(g, "proc.lv2.1", "proc.lv2.4", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_link_count(g) == 2);
   rr_audio_graph_free(g);
   /* Rate-bridged listening routes: RX16 already feeds HQ playback
    * through local.mix.rx.lq -> local.resample.rx.hq -> local.mix.rx.hq. HQ-to-RX16 is unsupported
    * without an explicit downsampler and must not silently misclock PCM. */
   assert(!strcmp(rr_audio_graph_listen_bus(16000, "local.mix.rx.lq"), "local.mix.rx.lq"));
   assert(!strcmp(rr_audio_graph_listen_bus(16000, "local.mix.rx.hq"), "local.mix.rx.lq"));
   assert(!strcmp(rr_audio_graph_listen_bus(8000, "local.mix.rx.hq"), "local.mix.rx.lq"));
   assert(!strcmp(rr_audio_graph_listen_bus(44100, "local.mix.rx.hq"), "local.mix.rx.hq"));
   assert(!strcmp(rr_audio_graph_listen_bus(48000, "local.mix.rx.hq"), "local.mix.rx.hq"));
   assert(rr_audio_graph_listen_bus(44100, "local.mix.rx.lq") == NULL);
   assert(rr_audio_graph_listen_bus(48000, "local.mix.tx.lq") == NULL);
   assert(rr_audio_graph_listen_bus(16000, "tx.transport") == NULL);
   assert(rr_audio_graph_listen_bus(16000, NULL) == NULL);
   assert(!strcmp(rr_audio_graph_listen_bus(32000, "local.mix.rx.hq"), "local.mix.rx.hq"));
   /* The graph shows the actual adapter path, never a phantom direct edge. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "test.rx16", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "local.mix.rx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "local.resample.rx.hq", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g, "local.mix.rx.hq", RR_AG_MIXER));
   assert(rr_audio_graph_add_channel_link(g, "test.rx16", "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_STEREO));
   assert(rr_audio_graph_add_link(g, "local.mix.rx.lq", "local.resample.rx.hq", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "local.resample.rx.hq", "local.mix.rx.hq", RR_AG_NORMAL));
   /* Each mixer input has independent L/R edges; the single-input
    * converter retains its atomic stereo link. */
   assert(rr_audio_graph_link_count(g) == 5);
   rr_audio_graph_free(g);
   /* Cross-port links must preserve I/Q source identity independently of
    * the LV2 destination channel; two sources cannot occupy one input. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "osc.1", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "proc.lv2.1", RR_AG_PROCESSOR));
   assert(rr_audio_graph_set_input_policy(g, "proc.lv2.1", RR_AG_INPUT_PER_CHANNEL));
   assert(rr_audio_graph_add_port_link(g, "osc.1", "proc.lv2.1", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_RIGHT));
   assert(rr_audio_graph_add_port_link(g, "osc.1", "proc.lv2.1", RR_AG_NORMAL, RR_AG_CHANNEL_RIGHT, RR_AG_CHANNEL_LEFT));
   assert(!rr_audio_graph_add_port_link(g, "osc.1", "proc.lv2.1", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_RIGHT));
   rr_audio_graph_snapshot_t *pins = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, pins) && pins->link_count == 2);
   assert(pins->links[0].src_channels == RR_AG_CHANNEL_LEFT);
   assert(pins->links[0].dst_channels == RR_AG_CHANNEL_RIGHT);
   assert(pins->links[1].src_channels == RR_AG_CHANNEL_RIGHT);
   assert(pins->links[1].dst_channels == RR_AG_CHANNEL_LEFT);
   g_free(pins);
   rr_audio_graph_free(g);
   /* Numeric controls do not masquerade as PCM or Boolean/PTT signals.
    * Each oscillator parameter accepts one independent numeric input. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "control.ctcss", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "control.level", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "osc.1", RR_AG_SOURCE));
   assert(rr_audio_graph_add_numeric_link(g, "control.ctcss", "osc.1", 0));
   assert(rr_audio_graph_add_numeric_link(g, "control.level", "osc.1", 1));
   assert(!rr_audio_graph_add_numeric_link(g, "control.level", "osc.1", 0));
   assert(!rr_audio_graph_add_numeric_link(g, "control.level", "osc.1", 3));
   rr_audio_graph_snapshot_t *numeric = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, numeric));
   assert(numeric->link_count == 2);
   assert(numeric->links[0].kind == RR_AG_NUMBER);
   assert(numeric->links[0].control_pin == 0);
   assert(numeric->links[1].control_pin == 1);
   g_free(numeric);
   rr_audio_graph_free(g);
   /* A secondary speaker never inherits the first speaker's wires.
    * An operator-created mixer owns independent receiver inputs. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "decoder.alpha", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "decoder.beta", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "local.dsp0.speaker.hq", RR_AG_SINK));
   assert(rr_audio_graph_add_node(g, "local.dsp1.speaker.hq", RR_AG_SINK));
   assert(rr_audio_graph_add_node(g, "local.dsp1.mix.speaker.hq", RR_AG_MIXER));
   assert(rr_audio_graph_add_link(g, "local.dsp1.mix.speaker.hq", "local.dsp1.speaker.hq", RR_AG_NORMAL));
   assert(rr_audio_graph_add_channel_link(g, "decoder.alpha", "local.dsp1.mix.speaker.hq", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_channel_link(g, "decoder.beta", "local.dsp1.mix.speaker.hq", RR_AG_NORMAL, RR_AG_CHANNEL_RIGHT));
   assert(rr_audio_graph_link_count(g) == 3);
   assert(rr_audio_graph_input(g, "local.dsp0.speaker.hq") == NULL);
   assert(!strcmp(rr_audio_graph_input(g, "local.dsp1.speaker.hq"), "local.dsp1.mix.speaker.hq"));
   rr_audio_graph_snapshot_t *devices = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, devices));
   assert(devices->link_count == 3);
   g_free(devices);
   rr_audio_graph_free(g);
   /* COS boolean signal is represented by a normalized control edge. */
   rr_audio_graph_t *cos_graph = rr_audio_graph_new();
   assert(cos_graph);
   assert(rr_audio_graph_add_node(cos_graph, "proc.utility.2", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(cos_graph, "proc.utility.3", RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_numeric_link(cos_graph, "proc.utility.2", "proc.utility.3", 0));
   assert(!rr_audio_graph_add_numeric_link(cos_graph, "proc.utility.2", "proc.utility.3", 0));
   rr_audio_graph_snapshot_t *cos_view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(cos_graph, cos_view));
   assert(cos_view->link_count == 1 && cos_view->links[0].kind == RR_AG_NUMBER);
   g_free(cos_view);
   rr_audio_graph_free(cos_graph);
   /* Utility A/B and normalized control pins must be genuine graph edges.
    * Crossed inputs and control values are distinct from audio routing. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "decoder.a", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "decoder.b", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "control.speech.1", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "proc.utility.1", RR_AG_PROCESSOR));
   assert(rr_audio_graph_set_input_policy(g, "proc.utility.1", RR_AG_INPUT_PER_CHANNEL));
   assert(rr_audio_graph_add_node(g, "local.mix.rx.lq", RR_AG_MIXER));
   assert(rr_audio_graph_add_port_link(g, "decoder.a", "proc.utility.1", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_port_link(g, "decoder.b", "proc.utility.1", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_RIGHT));
   assert(rr_audio_graph_add_numeric_link(g, "control.speech.1", "proc.utility.1", 0));
   assert(!rr_audio_graph_add_numeric_link(g, "control.speech.1", "proc.utility.1", 0));
   assert(rr_audio_graph_add_channel_link(g, "proc.utility.1", "local.mix.rx.lq", RR_AG_NORMAL, RR_AG_CHANNEL_STEREO));
   assert(!rr_audio_graph_add_channel_link(g, "proc.utility.1", "decoder.a", RR_AG_NORMAL, RR_AG_CHANNEL_LEFT));
   rr_audio_graph_snapshot_t *utility_view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(g, utility_view));
   assert(utility_view->node_count == 5 && utility_view->link_count == 5);
   assert(utility_view->links[0].dst_channels == RR_AG_CHANNEL_LEFT);
   assert(utility_view->links[1].dst_channels == RR_AG_CHANNEL_RIGHT);
   assert(utility_view->links[2].kind == RR_AG_NUMBER);
   assert(utility_view->links[2].control_pin == 0);
   /* Shared receiver provenance traversal must exclude numeric/PTT
    * control edges when following PCM upstream. */
   rr_ag_trace_visit_t hops[RR_AUDIO_GRAPH_MAX_NODES];
   size_t count = rr_audio_graph_snapshot_walk(utility_view, "local.mix.rx.lq", true, 32, (1u << RR_AG_NORMAL) | (1u << RR_AG_BYPASS), hops, G_N_ELEMENTS(hops));
   assert(count == 4);
   assert(!strcmp(utility_view->nodes[hops[0].node].id, "local.mix.rx.lq"));
   assert(!strcmp(utility_view->nodes[hops[1].node].id, "proc.utility.1"));
   for (size_t i = 0; i < count; i++) {
      assert(strcmp(utility_view->nodes[hops[i].node].id, "control.speech.1"));
   }
   count = rr_audio_graph_snapshot_walk(utility_view, "decoder.a", false, 32, (1u << RR_AG_NORMAL) | (1u << RR_AG_BYPASS), hops, G_N_ELEMENTS(hops));
   assert(count == 3);
   assert(!strcmp(utility_view->nodes[hops[2].node].id, "local.mix.rx.lq"));
   count = rr_audio_graph_snapshot_walk(utility_view, "missing", true, 32, (1u << RR_AG_NORMAL), hops, G_N_ELEMENTS(hops));
   assert(count == 0);

   /* One canonical origin collector feeds scripts and decoder image
    * metadata; it must preserve typed channel masks and report mixes. */
   rr_ag_origins_t origins = {0};
   assert(rr_audio_graph_snapshot_origins(utility_view, "local.mix.rx.lq", RR_AG_CHANNEL_STEREO, &origins));
   assert(origins.status == RR_AG_ORIGIN_AMBIGUOUS);
   assert(origins.candidate_count == 2);
   assert(origins.visited_nodes == 4); /* Numeric control is not PCM. */
   assert(!origins.unresolved_boundary);
   assert(rr_audio_graph_snapshot_origins(utility_view, "proc.utility.1", RR_AG_CHANNEL_LEFT, &origins));
   assert(origins.status == RR_AG_ORIGIN_SINGLE_CANDIDATE);
   assert(origins.candidate_count == 1);
   assert(!strcmp(utility_view->nodes[origins.nodes[0]].id, "decoder.a"));
   assert(rr_audio_graph_snapshot_origins(utility_view, "proc.utility.1", RR_AG_CHANNEL_RIGHT, &origins));
   assert(origins.status == RR_AG_ORIGIN_SINGLE_CANDIDATE);
   assert(origins.candidate_count == 1);
   assert(!strcmp(utility_view->nodes[origins.nodes[0]].id, "decoder.b"));
   assert(!rr_audio_graph_snapshot_origins(utility_view, "missing", RR_AG_CHANNEL_STEREO, &origins));
   assert(!rr_audio_graph_snapshot_origins(utility_view, "local.mix.rx.lq", 0, &origins));
   assert(rr_audio_graph_snapshot_origins(utility_view, "control.speech.1", RR_AG_CHANNEL_STEREO, &origins));
   assert(origins.status == RR_AG_ORIGIN_UNKNOWN);
   assert(origins.candidate_count == 0);
   assert(origins.unresolved_boundary);
   /* An orphaned processor is not a genuine PCM source candidate. */
   rr_audio_graph_snapshot_t *orphan = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(orphan);
   orphan->node_count = 1;
   g_strlcpy(orphan->nodes[0].id, "processor.orphan", sizeof(orphan->nodes[0].id));
   orphan->nodes[0].type = RR_AG_PROCESSOR;
   assert(rr_audio_graph_snapshot_origins(orphan, "processor.orphan", RR_AG_CHANNEL_STEREO, &origins));
   assert(origins.status == RR_AG_ORIGIN_UNKNOWN);
   assert(origins.candidate_count == 0);
   assert(origins.unresolved_boundary);
   g_free(orphan);
   g_free(utility_view);
   rr_audio_graph_free(g);
   /* VCV-like cable piggybacking is explicit source fan-out, never
    * inferred from geometry. Moving a module cannot retarget these IDs. */
   rr_audio_graph_t *mult = rr_audio_graph_new();
   assert(rr_audio_graph_add_node(mult, "cv.source", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(mult, "cv.destination.a", RR_AG_SINK));
   assert(rr_audio_graph_add_node(mult, "cv.destination.b", RR_AG_SINK));
   assert(rr_audio_graph_add_port_link(mult, "cv.source", "cv.destination.a", RR_AG_CONTROL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_port_link(mult, "cv.source", "cv.destination.b", RR_AG_CONTROL, RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   rr_audio_graph_snapshot_t *mult_view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(rr_audio_graph_snapshot(mult, mult_view));
   assert(mult_view->link_count == 2);
   assert(mult_view->links[0].src == 0 && mult_view->links[0].dst == 1);
   assert(mult_view->links[1].src == 0 && mult_view->links[1].dst == 2);
   g_free(mult_view);
   rr_audio_graph_free(mult);
   puts("PASS: explicit multi-destination wiring preserves source and pin masks");
   /* A meter is a passive number-only sink. Numeric fan-out is allowed
    * without modifying an oscillator or enabling any PCM/PTT path. */
   rr_audio_graph_t *voltage = rr_audio_graph_new();
   assert(voltage);
   assert(rr_audio_graph_add_node(voltage, "control.test.cv", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(voltage, "meter.voltage.1", RR_AG_SINK));
   assert(rr_audio_graph_add_node(voltage, "meter.voltage.2", RR_AG_SINK));
   assert(rr_audio_graph_add_node(voltage, "pcm.source", RR_AG_SOURCE));
   assert(rr_audio_graph_add_numeric_link(voltage, "control.test.cv", "meter.voltage.1", 0));
   assert(rr_audio_graph_add_numeric_link(voltage, "control.test.cv", "meter.voltage.2", 0));
   assert(!rr_audio_graph_add_numeric_link(voltage, "control.test.cv", "meter.voltage.1", 0));
   assert(!rr_audio_graph_add_numeric_link(voltage, "control.test.cv", "meter.voltage.1", 1));
   assert(!rr_audio_graph_add_numeric_link(voltage, "pcm.source", "meter.voltage.1", 0));
   rr_audio_graph_snapshot_t *voltage_view = g_new0(rr_audio_graph_snapshot_t, 1);
   assert(voltage_view && rr_audio_graph_snapshot(voltage, voltage_view));
   assert(voltage_view->link_count == 2);
   assert(voltage_view->links[0].kind == RR_AG_NUMBER);
   assert(voltage_view->links[0].control_pin == 0);
   g_free(voltage_view);
   rr_audio_graph_free(voltage);
   puts("audio graph bypass and direct modem TX routing passed");

   return 0;
}
