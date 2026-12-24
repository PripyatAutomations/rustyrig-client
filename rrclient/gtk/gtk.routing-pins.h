// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_ROUTING_PINS_H
#define RRCLIENT_GTK_ROUTING_PINS_H
#include <rrclient/audio.graph.h>
#include <string.h>

/* Physical audio connectors use pin 0=L/mono and pin 1=R.
 * On modem TX and rig.sink, pin 1 is instead the red PTT/control pin.
 * Keep UI pin numbers separate from graph link channel masks. */
static inline gboolean rr_routing_pin_matches_link(const rr_audio_graph_snapshot_t *snapshot, const rr_ag_view_link_t *link, guint node, gboolean incoming,
                                                   gint pin) {
   if (!snapshot || !link || node >= snapshot->node_count || link->src >= snapshot->node_count || link->dst >= snapshot->node_count || pin < 0 || pin > 2 ||
       (incoming ? link->dst : link->src) != node) {
      return FALSE;
   }
   const char *id = snapshot->nodes[node].id;
   /* UI ordinals and graph channel masks are different namespaces. */
   if (incoming && g_str_has_prefix(id, "meter.voltage.")) {
      return link->kind == RR_AG_NUMBER || link->kind == RR_AG_CONTROL ?
         pin == 0 : link->kind == RR_AG_NORMAL && pin == 1;
   }
   if (link->kind == RR_AG_NUMBER) {
      if (incoming) {
         return pin == link->control_pin && (g_str_has_prefix(snapshot->nodes[node].id, "osc.") || g_str_has_prefix(snapshot->nodes[node].id, "soundboard.") ||
                                             (pin == 0 && g_str_has_prefix(snapshot->nodes[node].id, "meter.voltage.")));
      }
      return pin == 0 && g_str_has_prefix(snapshot->nodes[node].id, "control.");
   }
   if (pin > 1) {
      return FALSE;
   }

   gboolean ptt_pin = !strcmp(id, "rig.sink") ||
      (g_str_has_prefix(id, "rig.") && g_str_has_suffix(id, ".tx")) ||
      (g_str_has_prefix(id, "modem") && g_str_has_suffix(id, ".tx"));

   if (link->kind == RR_AG_CONTROL) {
      return ptt_pin && pin == 1;
   }
   if (ptt_pin && pin != 0) {
      return FALSE;
   }
   unsigned mask = incoming ? link->dst_channels : link->src_channels;
   if (!mask) {
      mask = link->channels; /* legacy/synthetic snapshots */
   }
   return !!(mask & (pin ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT));
}
/* Destination channel is independent of the clicked physical connector.
 * E.g. a right oscillator output may feed a left mono input. */
static inline gint rr_routing_disconnect_lane(const rr_ag_view_link_t *link, gint clicked) {
   if (link->kind == RR_AG_NUMBER) {
      return link->control_pin;
   }
   if (link->kind == RR_AG_CONTROL) {
      return 0;
   }
   unsigned mask = link->dst_channels ? link->dst_channels : link->channels;
   if (mask == RR_AG_CHANNEL_LEFT) {
      return 0;
   }
   if (mask == RR_AG_CHANNEL_RIGHT) {
      return 1;
   }
   return clicked == 0 || clicked == 1 ? clicked : -1;
}
#endif
