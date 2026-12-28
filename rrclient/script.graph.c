/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only RustyScript PCM/control graph introspection. */
#include "script.graph.h"
#include <rrscript/host.h>
#include <librustyrig/script.gui.h>
#include <rrclient/database.h>
#include <rrclient/hotkeys.h>
#include <rrclient/channel.presets.h>
#include <rrclient/cmd.h>
#include <rrclient/audio.h>
#include <rrclient/audio.blocks.h>
#include <librustyrig/audio.route.model.h>
#include <librustyrig/audio.graph.h>
#include <rrclient/soundboard.h>
#include <rrclient/logic.model.h>
#include <rrclient/sercom.h>
#include <rrclient/vrig.audio.h>
#include <rrclient/rig.group.h>
#include <rrclient/local.modem.h>
#include <rrpb/provenance.h>
#include <rrclient/modem.ui.h>
#include <rrclient/receiver.connect.h>
#include <rrclient/receiver.directory.h>
#include <rrclient/rrclient.h>
#include <rrclient/ui.h>
#include <rrclient/ui.layout.h>
#include <librustyrig/audio-device-uri.h>
#include <rrclient/connman.h>
#include <librustyaxe/event-bus.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/frontend.h>
#include <librustyscript/runtime.h>
#include <librustyaxe/core.h>
#include <librustyaxe/maidenhead.h>
#include <glib.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>

/* Read-only core-owned PCM graph view for RustyScript.
 * The client audio core publishes a bounded value-copy snapshot. Scripts
 * never hold GTK pointers, live DSP memory, or a permission to wire PTT. */
static GMutex script_pcm_graph_lock;
static rr_audio_graph_snapshot_t script_pcm_graph_snapshot;
static gboolean script_pcm_graph_ready;
static rr_event_token_t script_pcm_graph_token;
static void script_pcm_graph_received(const rr_event_message_t *message,void *user) {
   (void)user;
   if(!message || !message->payload ||
      message->length!=sizeof(script_pcm_graph_snapshot))return;
   const rr_audio_graph_snapshot_t *src=message->payload;
   if(src->node_count>RR_AUDIO_GRAPH_MAX_NODES ||
      src->link_count>RR_AUDIO_GRAPH_MAX_LINKS)return;
   g_mutex_lock(&script_pcm_graph_lock);
   memcpy(&script_pcm_graph_snapshot,src,sizeof(*src));
   script_pcm_graph_ready=TRUE;
   g_mutex_unlock(&script_pcm_graph_lock);
}
static void script_graph_put(rrs_value_t *obj,const char *key,
                             rrs_value_t *value) {
   if(!value)return;
   rrs_dict_put(obj,key,value);
   rrs_value_free(value);
}
static rrs_value_t *script_graph_node(const rr_ag_view_node_t *n,
                                      unsigned depth) {
   rrs_value_t *v=rrs_dictionary();
   if(!v)return NULL;
   static const char *types[]={"source","processor","mixer","sink"};
   static const char *health[]={"stopped","starting","healthy","failed"};
   script_graph_put(v,"id",rrs_string(n->id));
   script_graph_put(v,"type",rrs_string((unsigned)n->type<4?types[n->type]:"unknown"));
   script_graph_put(v,"health",rrs_string((unsigned)n->health<4?health[n->health]:"unknown"));
   script_graph_put(v,"identity",rrs_string(n->rig));
   script_graph_put(v,"rate_hz",rrs_integer(n->rate_hz));
   script_graph_put(v,"channels",rrs_integer(n->channels));
   script_graph_put(v,"pcm_output",rrs_boolean(n->pcm_output));
   script_graph_put(v,"read_only",rrs_boolean(n->read_only));
   script_graph_put(v,"depth",rrs_integer(depth));
   /* A display identity isn't proof of a specific upstream site or grid. */
   script_graph_put(v,"site_verified",rrs_boolean(FALSE));
   if(n->stream_profile[0])
      script_graph_put(v,"server_profile",rrs_string(n->stream_profile));
   if(n->stream_room[0])
      script_graph_put(v,"room",rrs_string(n->stream_room));
   script_graph_put(v,"receiver_room_confirmed",
      rrs_boolean(n->receiver_room_confirmed));
   if(n->receiver_room_confirmed && n->receiver_url[0])
      script_graph_put(v,"receiver_url",rrs_string(n->receiver_url));
   if(n->receiver_room_confirmed && n->receiver_grid[0])
      script_graph_put(v,"declared_grid",rrs_string(n->receiver_grid));
   return v;
}
/* Stable, script-addressable PCM endpoint names. Graph links retain
 * their authoritative channel masks; names are a read-only projection
 * and do not mutate existing connections or old utility port IDs. */
static char *script_graph_audio_address(const rr_ag_view_node_t *n,
                                        gboolean output,unsigned channel) {
   char address[128];
   return rr_audio_graph_pcm_port_address(n,output,channel,address,sizeof(address))
      ? g_strdup(address) : NULL;
}
static rrs_value_t *script_graph_audio_port(const rr_ag_view_node_t *n,
                                           gboolean output,unsigned channel) {
   rrs_value_t *item=rrs_dictionary();
   if (!item) return NULL;
   char *address=script_graph_audio_address(n,output,channel);
   if (!address) {
      rrs_value_free(item);
      return NULL;
   }
   script_graph_put(item,"address",rrs_string(address));
   script_graph_put(item,"node",rrs_string(n->id));
   script_graph_put(item,"pin",rrs_string(address+strlen(n->id)+1));
   script_graph_put(item,"signal",rrs_string("audio"));
   script_graph_put(item,"direction",rrs_string(output?"output":"input"));
   script_graph_put(item,"channel",rrs_string(n->channels==1?"mono":
      channel==RR_AG_CHANNEL_RIGHT?"right":"left"));
   g_free(address);
   return item;
}
static void script_graph_link_addresses(rrs_value_t *item,
   const rr_ag_view_node_t *node,unsigned mask,gboolean output,
   const char *key) {
   rrs_value_t *ports=rrs_array();
   if (!ports) return;
   /* Stereo edges represent two independent mono endpoints. */
   for (unsigned channel=RR_AG_CHANNEL_LEFT;channel<=RR_AG_CHANNEL_RIGHT;channel<<=1) {
      if (!(mask & channel) || (node->channels==1 && channel==RR_AG_CHANNEL_RIGHT))
         continue;
      char *address=script_graph_audio_address(node,output,channel);
      rrs_value_t *value=address?rrs_string(address):NULL;
      if (value) (void)rrs_array_append(ports,value);
      rrs_value_free(value);
      g_free(address);
   }
   script_graph_put(item,key,ports);
}
static rrs_value_t *script_graph_link(
   const rr_audio_graph_snapshot_t *snap,const rr_ag_view_link_t *edge) {
   if(edge->src>=snap->node_count || edge->dst>=snap->node_count)return NULL;
   rrs_value_t *item=rrs_dictionary();
   if(!item)return NULL;
   script_graph_put(item,"from",rrs_string(snap->nodes[edge->src].id));
   script_graph_put(item,"to",rrs_string(snap->nodes[edge->dst].id));
   script_graph_put(item,"type",rrs_string(
      edge->kind==RR_AG_NORMAL?"pcm":
      edge->kind==RR_AG_BYPASS?"bypass":
      edge->kind==RR_AG_CONTROL?"control":
      edge->kind==RR_AG_NUMBER?"number":"unknown"));
   script_graph_put(item,"signal_family",rrs_string(
      edge->kind==RR_AG_NORMAL || edge->kind==RR_AG_BYPASS?"pcm":
      edge->kind==RR_AG_CONTROL?"control":
      edge->kind==RR_AG_NUMBER?"number":"unknown"));
   script_graph_put(item,"link_role",rrs_string(
      edge->kind==RR_AG_BYPASS?"bypass":"normal"));
   script_graph_put(item,"source_channels",rrs_integer(edge->src_channels));
   script_graph_put(item,"destination_channels",rrs_integer(edge->dst_channels));
   script_graph_put(item,"control_pin",rrs_integer(edge->control_pin));
   if (edge->kind==RR_AG_NORMAL || edge->kind==RR_AG_BYPASS) {
      unsigned src=edge->src_channels?edge->src_channels:edge->channels;
      unsigned dst=edge->dst_channels?edge->dst_channels:edge->channels;
      script_graph_link_addresses(item,&snap->nodes[edge->src],src,TRUE,"from_pins");
      script_graph_link_addresses(item,&snap->nodes[edge->dst],dst,FALSE,"to_pins");
   }
   return item;
}
rrs_value_t *native_routing_graph(rrs_vm_t *vm,int argc,
      const rrs_value_t *const args[],void *userdata) {
   unsigned op=GPOINTER_TO_UINT(userdata);
   if(op==1) {
      if (argc) {
         rrs_vm_raise(vm,"routing.graph.ready()");
         return NULL;
      }
      g_mutex_lock(&script_pcm_graph_lock);
      gboolean ready=script_pcm_graph_ready;
      g_mutex_unlock(&script_pcm_graph_lock);
      return rrs_boolean(ready);
   }
   if((op==2 || op==3) && argc) {
      rrs_vm_raise(vm,"routing.graph.nodes()/links() take no arguments");
      return NULL;
   }
   if(op==8 && (argc!=1 || rrs_value_type(args[0])!=RRS_STRING ||
       !*rrs_value_string(args[0]))) {
      rrs_vm_raise(vm,"routing.graph.ports(id)");
      return NULL;
   }
   if(op>=4 && op!=8 && (argc<1 || argc>2 ||
      rrs_value_type(args[0])!=RRS_STRING || !*rrs_value_string(args[0]))) {
      rrs_vm_raise(vm,op<=5?
         "routing.graph.upstream/downstream(id[, max_depth])":
         "routing.graph.incoming/outgoing(id[, channel_mask])");
      return NULL;
   }
   unsigned max_depth=RR_AUDIO_GRAPH_MAX_NODES;
   unsigned channel_mask=RR_AG_CHANNEL_STEREO;
   if(op>=4 && op!=8 && argc==2) {
      if(rrs_value_type(args[1])!=RRS_INT ||
         rrs_value_int(args[1])<1 ||
         rrs_value_int(args[1])>(op<=5?32:3)) {
         rrs_vm_raise(vm,op<=5?
            "Graph trace max_depth must be 1..32":
            "PCM channel_mask must be 1 (L), 2 (R) or 3 (stereo)");
         return NULL;
      }
      if(op<=5)max_depth=(unsigned)rrs_value_int(args[1]);
      else channel_mask=(unsigned)rrs_value_int(args[1]);
   }
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   if(!snap)return NULL;
   g_mutex_lock(&script_pcm_graph_lock);
   gboolean ready=script_pcm_graph_ready;
   if(ready)memcpy(snap,&script_pcm_graph_snapshot,sizeof(*snap));
   g_mutex_unlock(&script_pcm_graph_lock);
   if(!ready) {
      g_free(snap);
      rrs_vm_raise(vm,"Graph snapshot not received yet; use routing.graph.ready()");
      return NULL;
   }
   rrs_value_t *list=rrs_array();
   if (!list) {
      g_free(snap);
      return NULL;
   }
   if(op==8) {
      for(guint i=0;i<snap->node_count;i++) {
         const rr_ag_view_node_t *n=&snap->nodes[i];
         if(strcmp(n->id,rrs_value_string(args[0])))continue;
         for(unsigned dir=0;dir<2;dir++) {
            if((!dir && n->type==RR_AG_SOURCE) ||
               (dir && (n->type==RR_AG_SINK || !n->pcm_output)))continue;
            for(unsigned ch=RR_AG_CHANNEL_LEFT;ch<=RR_AG_CHANNEL_RIGHT;ch<<=1) {
               if(n->channels==1 && ch==RR_AG_CHANNEL_RIGHT)continue;
               rrs_value_t *port=script_graph_audio_port(n,dir!=0,ch);
               if(!port || !rrs_array_append(list,port)) {
                  rrs_value_free(port);rrs_value_free(list);g_free(snap);return NULL;
               }
               rrs_value_free(port);
            }
         }
         break;
      }
   } else if(op==2) {
      for(guint i=0;i<snap->node_count;i++) {
         rrs_value_t *node=script_graph_node(&snap->nodes[i],0);
         if(!node || !rrs_array_append(list,node)) {
            rrs_value_free(node);rrs_value_free(list);g_free(snap);return NULL;
         }
         rrs_value_free(node);
      }
   } else if(op==3 || op==6 || op==7) {
      /* Direct, direction-specific pin inspection is a safe building
       * block for provenance tracing. Do not invent cross-process edges. */
      const char *id=op>=6?rrs_value_string(args[0]):NULL;
      gboolean found=op==3;
      for(guint i=0;i<snap->link_count;i++) {
         const rr_ag_view_link_t *edge=&snap->links[i];
         if(edge->src>=snap->node_count || edge->dst>=snap->node_count)continue;
         if(op==6) {
            if(strcmp(snap->nodes[edge->dst].id,id))continue;
            found=TRUE;
            unsigned mask=edge->dst_channels?edge->dst_channels:edge->channels;
            if((mask&channel_mask)==0)continue;
         } else if(op==7) {
            if(strcmp(snap->nodes[edge->src].id,id))continue;
            found=TRUE;
            unsigned mask=edge->src_channels?edge->src_channels:edge->channels;
            if((mask&channel_mask)==0)continue;
         }
         rrs_value_t *item=script_graph_link(snap,edge);
         if(!item || !rrs_array_append(list,item)) {
            rrs_value_free(item);rrs_value_free(list);g_free(snap);return NULL;
         }
         rrs_value_free(item);
      }
      /* Unknown node IDs yield an empty direct-link list consistently.
       * They must never be interpreted as an authoritative remote source. */
      (void)found;
   } else {
      /* Shared validated core walk, identical to the provenance collector.
       * Numeric/PTT/control edges remain out of an ordinary PCM trace. */
      rr_ag_trace_visit_t visits[RR_AUDIO_GRAPH_MAX_NODES];
      size_t n=rr_audio_graph_snapshot_walk(snap,
         rrs_value_string(args[0]),op==4,max_depth,
         (1u<<RR_AG_NORMAL)|(1u<<RR_AG_BYPASS),
         visits,G_N_ELEMENTS(visits));
      for(size_t i=0;i<n;i++) {
         const rr_ag_trace_visit_t *item=&visits[i];
         rrs_value_t *node=script_graph_node(&snap->nodes[item->node],
            item->depth);
         if(!node || !rrs_array_append(list,node)) {
            rrs_value_free(node);rrs_value_free(list);g_free(snap);return NULL;
         }
         rrs_value_free(node);
      }
   }
   g_free(snap);
   return list;
}

/* Script-facing RF provenance uses the same headless graph walker as native
 * consumers. This constructs directed PCM dependencies from a core-owned
 * immutable graph snapshot. Port labels and page coordinates are irrelevant.
 *
 * A host must publish explicit trunk/IC edges to the snapshot to make them
 * traversable. We deliberately do not infer hidden remote topology from
 * receiver URL, visual proximity or the currently selected VFO.
 */
rrs_value_t *native_pcm_provenance(rrs_vm_t *vm,int argc,
   const rrs_value_t *const args[],void *user) {
   const unsigned op=GPOINTER_TO_UINT(user); /* 0=status dict, 1=VFO id, 2=Hz */
   if(argc!=1 || rrs_value_type(args[0])!=RRS_STRING ||
      !*rrs_value_string(args[0])) {
      rrs_vm_raise(vm,"pcm.provenance(stream_id), pcm.vfo(stream_id), pcm.frequency(stream_id)");
      return NULL;
   }
   const char *requested=rrs_value_string(args[0]);
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   if(!snap)return NULL;
   g_mutex_lock(&script_pcm_graph_lock);
   const gboolean ready=script_pcm_graph_ready;
   if(ready)memcpy(snap,&script_pcm_graph_snapshot,sizeof(*snap));
   g_mutex_unlock(&script_pcm_graph_lock);
   if(!ready || snap->node_count>RR_AUDIO_GRAPH_MAX_NODES ||
      snap->link_count>RR_AUDIO_GRAPH_MAX_LINKS) {
      g_free(snap);
      rrs_vm_raise(vm,"PCM graph not available; use routing.graph.ready()");
      return NULL;
   }
   /* Some producers have a single graph stream identity; do not interpret
    * a dangling textual socket as another stream, or accidentally trace a
    * similarly prefixed block. */
   guint destination=G_MAXUINT;
   for(guint i=0;i<snap->node_count;i++) {
      if(!strcmp(requested,snap->nodes[i].id)) {destination=i;break;}
   }
   if(destination==G_MAXUINT) {
      g_free(snap);
      return op?rrs_null():rrs_null();
   }
   const size_t max_edges=(size_t)snap->link_count+snap->node_count;
   rrpb_provenance_edge *edges=g_new0(rrpb_provenance_edge,MAX(max_edges,1));
   rrpb_provenance_origin *roots=g_new0(rrpb_provenance_origin,MAX((size_t)snap->node_count,1));
   char (*vfo_ids)[128]=g_malloc0_n(MAX((size_t)snap->node_count,1),sizeof(*vfo_ids));
   if(!edges || !roots || !vfo_ids) {
      g_free(vfo_ids);g_free(roots);g_free(edges);g_free(snap);return NULL;
   }
   size_t nedge=0,nroot=0;
   for(guint i=0;i<snap->link_count;i++) {
      const rr_ag_view_link_t *link=&snap->links[i];
      if(link->src>=snap->node_count || link->dst>=snap->node_count ||
         link->inactive || (link->kind!=RR_AG_NORMAL && link->kind!=RR_AG_BYPASS))
         continue;
      edges[nedge++]=(rrpb_provenance_edge){
         .source={snap->nodes[link->src].id,"output"},
         .target={snap->nodes[link->dst].id,"input"}};
   }
   for(guint i=0;i<snap->node_count;i++) {
      const rr_ag_view_node_t *node=&snap->nodes[i];
      if(node->type==RR_AG_SOURCE) {
         uint64_t hz=0;
         if(rr_local_modem_source_vfo(node->id,vfo_ids[nroot],
                sizeof(vfo_ids[nroot]),&hz)) {
            roots[nroot]=(rrpb_provenance_origin){
               .output={node->id,"output"},
               .vfo_id=vfo_ids[nroot],.dial_hz=hz};
            ++nroot;
         }
      } else if(node->pcm_output || node->type==RR_AG_PROCESSOR ||
                node->type==RR_AG_MIXER) {
         edges[nedge++]=(rrpb_provenance_edge){
            .source={node->id,"input"},.target={node->id,"output"}};
      }
   }
   const rrpb_provenance_result result=rrpb_provenance_trace(
      edges,nedge,roots,nroot,(rrpb_provenance_endpoint){snap->nodes[destination].id,
         snap->nodes[destination].type==RR_AG_SOURCE?"output":"input"},0);
   const char *status=result.status==RRPB_PROVENANCE_UNIQUE?"unique":
      result.status==RRPB_PROVENANCE_AMBIGUOUS?"ambiguous":
      result.status==RRPB_PROVENANCE_CYCLE?"cycle":
      result.status==RRPB_PROVENANCE_LIMIT?"limit":
      result.status==RRPB_PROVENANCE_UNRESOLVED?"unresolved":
      result.status==RRPB_PROVENANCE_INVALID?"invalid":"unknown";
   rrs_value_t *out=NULL;
   if(op==1)
      out=result.status==RRPB_PROVENANCE_UNIQUE && result.vfo_id?
         rrs_string(result.vfo_id):rrs_null();
   else if(op==2)
      out=result.status==RRPB_PROVENANCE_UNIQUE && result.dial_hz?
         rrs_integer((int64_t)result.dial_hz):rrs_null();
   else {
      out=rrs_dictionary();
      if(out) {
         script_graph_put(out,"requested",rrs_string(requested));
         script_graph_put(out,"status",rrs_string(status));
         script_graph_put(out,"vfo",result.status==RRPB_PROVENANCE_UNIQUE &&
            result.vfo_id?rrs_string(result.vfo_id):rrs_null());
         script_graph_put(out,"frequency_hz",result.status==RRPB_PROVENANCE_UNIQUE &&
            result.dial_hz?rrs_integer((int64_t)result.dial_hz):rrs_null());
         script_graph_put(out,"origins_found",rrs_integer(result.origins_found));
         script_graph_put(out,"visited",rrs_integer(result.visited));
         script_graph_put(out,"unresolved_leaves",rrs_integer(result.unresolved_leaves));
         script_graph_put(out,"complete",rrs_boolean(
            result.status==RRPB_PROVENANCE_UNIQUE));
         script_graph_put(out,"ptt_authorized",rrs_boolean(FALSE));
      }
   }
   g_free(vfo_ids);g_free(roots);g_free(edges);g_free(snap);
   return out;
}

/* Read-only candidate origins, never a claim of verified RF provenance.
 * The channel mask constrains the final hop into the requested node;
 * channel transformations upstream can still introduce other sources.
 * A mix, bypass, or hidden remote segment makes a single result only
 * a candidate, not an authoritative site identity. */
rrs_value_t *native_routing_graph_origins(rrs_vm_t *vm,int argc,
   const rrs_value_t *const args[],void *unused) {
   (void)unused;
   if(argc<1 || argc>2 || rrs_value_type(args[0])!=RRS_STRING ||
      !*rrs_value_string(args[0]) ||
      (argc==2 && (rrs_value_type(args[1])!=RRS_INT ||
                   rrs_value_int(args[1])<1 || rrs_value_int(args[1])>3))) {
      rrs_vm_raise(vm,"routing.graph.origins(id[, channel_mask]): mask 1=L, 2=R, 3=both");
      return NULL;
   }
   const char *id=rrs_value_string(args[0]);
   unsigned mask=argc==2?(unsigned)rrs_value_int(args[1]):3u;
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   if(!snap)return NULL;
   g_mutex_lock(&script_pcm_graph_lock);
   gboolean ready=script_pcm_graph_ready;
   if(ready)memcpy(snap,&script_pcm_graph_snapshot,sizeof(*snap));
   g_mutex_unlock(&script_pcm_graph_lock);
   if(!ready || snap->node_count>RR_AUDIO_GRAPH_MAX_NODES ||
      snap->link_count>RR_AUDIO_GRAPH_MAX_LINKS) {
      g_free(snap);
      rrs_vm_raise(vm,"Graph snapshot not received yet; use routing.graph.ready()");
      return NULL;
   }
   rr_ag_origins_t candidates={0};
   if(!rr_audio_graph_snapshot_origins(snap,id,mask,&candidates)) {
      g_free(snap);
      return rrs_null();
   }
   rrs_value_t *out=rrs_dictionary(),*sources=rrs_array();
   if(!out || !sources) {
      rrs_value_free(out);rrs_value_free(sources);g_free(snap);return NULL;
   }
   for(guint i=0;i<candidates.candidate_count;i++) {
      rrs_value_t *node=script_graph_node(
         &snap->nodes[candidates.nodes[i]],0);
      if(!node || !rrs_array_append(sources,node)) {
         rrs_value_free(node);rrs_value_free(sources);
         rrs_value_free(out);g_free(snap);return NULL;
      }
      rrs_value_free(node);
   }
   script_graph_put(out,"requested",rrs_string(id));
   script_graph_put(out,"channel_mask",rrs_integer(mask));
   script_graph_put(out,"domain",rrs_string("local-pcm-snapshot"));
   script_graph_put(out,"status",rrs_string(
      candidates.status==RR_AG_ORIGIN_SINGLE_CANDIDATE?
         "single_candidate":
      candidates.status==RR_AG_ORIGIN_AMBIGUOUS?
         "ambiguous_multiple_sources":"unknown"));
   script_graph_put(out,"sources",sources);
   script_graph_put(out,"candidate_count",rrs_integer(candidates.candidate_count));
   script_graph_put(out,"visited_nodes",rrs_integer(candidates.visited_nodes));
   script_graph_put(out,"truncated",rrs_boolean(FALSE));
   script_graph_put(out,"unresolved_boundary",rrs_boolean(candidates.unresolved_boundary));
   script_graph_put(out,"site_verified",rrs_boolean(FALSE));
   script_graph_put(out,"complete",rrs_boolean(FALSE));
   script_graph_put(out,"ptt_authorized",rrs_boolean(FALSE));
   g_free(snap);
   return out;
}

/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only RustyScript selectors over the core-owned local PCM snapshot.
 * Selectors: exact ID, "re:<GLib regex>", or arrays mixing both.
 * No graph or DSP objects escape the snapshot.
 */
static gboolean script_graph_selector_valid(rrs_vm_t *vm,
                                             const rrs_value_t *selector) {
   if(!selector)return TRUE;
   if(rrs_value_type(selector)==RRS_ARRAY) {
      if(rrs_array_length(selector)>256) {
         rrs_vm_raise(vm,"Graph selector array too large (max 256)");
         return FALSE;
      }
      for(size_t i=0;i<rrs_array_length(selector);i++) {
         const rrs_value_t *item=rrs_array_get(selector,i);
         if(!item) {
            rrs_vm_raise(vm,"Null graph selector element");
            return FALSE;
         }
         if(!script_graph_selector_valid(vm,item))return FALSE;
      }
      return TRUE;
   }
   if(rrs_value_type(selector)==RRS_DICT) {
      static const char *text_keys[]={"id","type","health"};
      static const char *int_keys[]={"rate_hz","channels"};
      static const char *bool_keys[]={"pcm_output","read_only"};
      gboolean seen=FALSE;
      for(size_t i=0;i<G_N_ELEMENTS(text_keys);i++) {
         const rrs_value_t *v=rrs_value_field(selector,text_keys[i]);
         if(!v)continue;
         seen=TRUE;
         if(rrs_value_type(v)!=RRS_STRING && rrs_value_type(v)!=RRS_ARRAY) {
            rrs_vm_raise(vm,"Text graph filter requires a string or string array");
            return FALSE;
         }
         if(rrs_value_type(v)==RRS_ARRAY) {
            for(size_t j=0;j<rrs_array_length(v);j++)
               if(rrs_value_type(rrs_array_get(v,j))!=RRS_STRING) {
                  rrs_vm_raise(vm,"Text graph filter arrays must contain strings");
                  return FALSE;
               }
         }
         if(!script_graph_selector_valid(vm,v))return FALSE;
      }
      for(size_t i=0;i<G_N_ELEMENTS(int_keys);i++) {
         const rrs_value_t *v=rrs_value_field(selector,int_keys[i]);
         if(!v)continue;
         seen=TRUE;
         if(rrs_value_type(v)!=RRS_INT) {
            rrs_vm_raise(vm,"Numeric graph filter requires an integer");
            return FALSE;
         }
      }
      for(size_t i=0;i<G_N_ELEMENTS(bool_keys);i++) {
         const rrs_value_t *v=rrs_value_field(selector,bool_keys[i]);
         if(!v)continue;
         seen=TRUE;
         if(rrs_value_type(v)!=RRS_BOOL) {
            rrs_vm_raise(vm,"Boolean graph filter requires a boolean");
            return FALSE;
         }
      }
      if(!seen)rrs_vm_raise(vm,"Empty or unsupported graph filter");
      return seen;
   }
   if(rrs_value_type(selector)!=RRS_STRING) {
      rrs_vm_raise(vm,"Graph selector must be a string, descriptor or array");
      return FALSE;
   }
   const char *s=rrs_value_string(selector);
   if(!s || strlen(s)>1024) {
      rrs_vm_raise(vm,"Graph selector exceeds 1024 bytes");
      return FALSE;
   }
   if(g_str_has_prefix(s,"re:")) {
      GError *error=NULL;
      GRegex *regex=g_regex_new(s+3,G_REGEX_OPTIMIZE,0,&error);
      if(error) {
         rrs_vm_raise(vm,"Invalid graph selector regular expression");
         g_error_free(error);
         return FALSE;
      }
      if(regex)g_regex_unref(regex);
      else {
         rrs_vm_raise(vm,"Cannot compile graph selector");
         return FALSE;
      }
   }
   return TRUE;
}
static gboolean script_graph_selector_matches(const rrs_value_t *selector,
                                               const char *id) {
   if(!selector)return TRUE;
   if(rrs_value_type(selector)==RRS_ARRAY) {
      for(size_t i=0;i<rrs_array_length(selector);i++)
         if(script_graph_selector_matches(rrs_array_get(selector,i),id))
            return TRUE;
      return FALSE;
   }
   const char *s=rrs_value_string(selector);
   if(g_str_has_prefix(s,"re:"))
      return g_regex_match_simple(s+3,id,0,0);
   return !strcmp(s,id);
}
/* A block selection may also be a descriptor previously returned by
 * blocks(), or an array of those descriptors. Compare immutable IDs and
 * snapshot properties; never retain graph object pointers. */
static gboolean script_graph_block_matches(const rrs_value_t *selector,
                                             const rr_ag_view_node_t *node) {
   if(!selector)return TRUE;
   if(rrs_value_type(selector)==RRS_ARRAY) {
      for(size_t i=0;i<rrs_array_length(selector);i++)
         if(script_graph_block_matches(rrs_array_get(selector,i),node))
            return TRUE;
      return FALSE;
   }
   if(rrs_value_type(selector)==RRS_STRING)
      return script_graph_selector_matches(selector,node->id);
   if(rrs_value_type(selector)!=RRS_DICT)return FALSE;
   const rrs_value_t *id=rrs_value_field(selector,"id");
   /* Descriptors returned by blocks() carry depth. When reused as handles,
    * match only their immutable ID, never transient health/rate fields. */
   if(id && rrs_value_field(selector,"depth"))
      return script_graph_selector_matches(id,node->id);
   const rrs_value_t *type=rrs_value_field(selector,"type");
   const rrs_value_t *health=rrs_value_field(selector,"health");
   const rrs_value_t *rate=rrs_value_field(selector,"rate_hz");
   const rrs_value_t *channels=rrs_value_field(selector,"channels");
   const rrs_value_t *output=rrs_value_field(selector,"pcm_output");
   const rrs_value_t *readonly=rrs_value_field(selector,"read_only");
   static const char *types[]={"source","processor","mixer","sink"};
   static const char *healths[]={"stopped","starting","healthy","failed"};
   if(id && !script_graph_selector_matches(id,node->id))return FALSE;
   if(type && (node->type>=G_N_ELEMENTS(types) ||
      !script_graph_selector_matches(type,types[node->type])))return FALSE;
   if(health && (node->health>=G_N_ELEMENTS(healths) ||
      !script_graph_selector_matches(health,healths[node->health])))return FALSE;
   if(rate && rrs_value_int(rate)!=(gint64)node->rate_hz)return FALSE;
   if(channels && rrs_value_int(channels)!=(gint64)node->channels)return FALSE;
   if(output && rrs_value_bool(output)!=node->pcm_output)return FALSE;
   if(readonly && rrs_value_bool(readonly)!=node->read_only)return FALSE;
   return TRUE;
}
/* Typed sockets have stable module-local numeric IDs; their labels are
 * presentation metadata, never lookup keys. */
static rrs_value_t *script_graph_typed_port(
   const rr_ag_view_node_t *node,const rr_ag_view_port_t *port) {
   rrs_value_t *item=rrs_dictionary();
   if(!item)return NULL;
   char *name=g_strdup_printf("socket.%u",port->socket_id);
   char *address=g_strdup_printf("%s/%s",node->id,name);
   script_graph_put(item,"address",rrs_string(address));
   script_graph_put(item,"node",rrs_string(node->id));
   script_graph_put(item,"pin",rrs_string(name));
   script_graph_put(item,"label",rrs_string(port->label));
   script_graph_put(item,"socket_id",rrs_integer(port->socket_id));
   script_graph_put(item,"signal_type",rrs_integer(port->signal_type));
   script_graph_put(item,"signal",rrs_string("typed"));
   script_graph_put(item,"direction",rrs_string(port->output?"output":"input"));
   script_graph_put(item,"rate_hz",rrs_integer(port->rate_hz));
   script_graph_put(item,"allow_mix",rrs_boolean(port->allow_mix));
   g_free(name);
   g_free(address);
   return item;
}
rrs_value_t *native_routing_graph_select(rrs_vm_t *vm,int argc,
   const rrs_value_t *const args[],void *user) {
   /* 1=blocks, 2=block, 3=pins, 4=pin. */
   unsigned op=GPOINTER_TO_UINT(user);
   if((op==2 || op==4) &&
      (argc!=1 || rrs_value_type(args[0])!=RRS_STRING ||
       !*rrs_value_string(args[0]) ||
       g_str_has_prefix(rrs_value_string(args[0]),"re:"))) {
      rrs_vm_raise(vm,"graph.block(id) / graph.pin(address) require an exact string");
      return NULL;
   }
   if((op==1 && argc>1) || (op==3 && argc>2)) {
      rrs_vm_raise(vm,"graph.blocks([selector]) / graph.pins([blocks[, pins]])");
      return NULL;
   }
   for(int i=0;i<argc;i++)
      if(!script_graph_selector_valid(vm,args[i]))return NULL;
   /* Pin-name filters select strings only; descriptor dictionaries are block
    * filters, not names, and must never reach the string matcher. */
   if(op==3 && argc==2) {
      const rrs_value_t *s=args[1];
      if(rrs_value_type(s)==RRS_DICT) {
         rrs_vm_raise(vm,"Pin selector must be a name or array of names");
         return NULL;
      }
      if(rrs_value_type(s)==RRS_ARRAY) {
         for(size_t i=0;i<rrs_array_length(s);i++)
            if(rrs_value_type(rrs_array_get(s,i))!=RRS_STRING) {
               rrs_vm_raise(vm,"Pin selector array must contain names");
               return NULL;
            }
      }
   }
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   if(!snap)return NULL;
   g_mutex_lock(&script_pcm_graph_lock);
   gboolean ready=script_pcm_graph_ready;
   if(ready)memcpy(snap,&script_pcm_graph_snapshot,sizeof(*snap));
   g_mutex_unlock(&script_pcm_graph_lock);
   if(!ready || snap->node_count>RR_AUDIO_GRAPH_MAX_NODES ||
      snap->typed_port_count>RR_AUDIO_GRAPH_MAX_TYPED_PORTS) {
      g_free(snap);
      rrs_vm_raise(vm,"Graph snapshot not received yet; use routing.graph.ready()");
      return NULL;
   }
   rrs_value_t *result=(op==2 || op==4)?NULL:rrs_array();
   if ((op==1 || op==3) && !result) {
      g_free(snap);
      return NULL;
   }
   const rrs_value_t *block_selector=argc?args[0]:NULL;
   const rrs_value_t *pin_selector=(op==3 && argc==2)?args[1]:NULL;
   for(guint i=0;i<snap->node_count;i++) {
      const rr_ag_view_node_t *n=&snap->nodes[i];
      if(op==4) {
         /* Exact full address: avoid treating a slash-containing block ID
          * as a delimiter by comparing generated canonical addresses. */
      } else if(!script_graph_block_matches(block_selector,n))
         continue;
      if(op<=2) {
         rrs_value_t *item=script_graph_node(n,0);
         if(!item)goto failure;
         if (op==2) {
            result=item;
            break;
         }
         gboolean ok=rrs_array_append(result,item);
         rrs_value_free(item);
         if(!ok)goto failure;
      } else {
         for(unsigned dir=0;dir<2;dir++) {
            if((!dir && n->type==RR_AG_SOURCE) ||
               (dir && (n->type==RR_AG_SINK || !n->pcm_output)))continue;
            for(unsigned ch=RR_AG_CHANNEL_LEFT;ch<=RR_AG_CHANNEL_RIGHT;ch<<=1) {
               if(n->channels==1 && ch==RR_AG_CHANNEL_RIGHT)continue;
               char *address=script_graph_audio_address(n,dir!=0,ch);
               if(!address)goto failure;
               const char *name=address+strlen(n->id)+1;
               gboolean matched=op==4?!strcmp(address,rrs_value_string(args[0])):
                  script_graph_selector_matches(pin_selector,name);
               g_free(address);
               if(!matched)continue;
               rrs_value_t *item=script_graph_audio_port(n,dir!=0,ch);
               if(!item)goto failure;
               if (op==4) {
                  result=item;
                  goto finished;
               }
               gboolean ok=rrs_array_append(result,item);
               rrs_value_free(item);
               if(!ok)goto failure;
            }
         }
      }
      if(op>=3) {
         for(guint j=0;j<snap->typed_port_count && j<RR_AUDIO_GRAPH_MAX_TYPED_PORTS;j++) {
            const rr_ag_view_port_t *port=&snap->typed_ports[j];
            if(port->node!=i)continue;
            char *name=g_strdup_printf("socket.%u",port->socket_id);
            char *address=g_strdup_printf("%s/%s",n->id,name);
            gboolean matched=op==4?!strcmp(address,rrs_value_string(args[0])):
               script_graph_selector_matches(pin_selector,name);
            g_free(address);
            g_free(name);
            if(!matched)continue;
            rrs_value_t *item=script_graph_typed_port(n,port);
            if(!item)goto failure;
            if (op==4) {
               result=item;
               goto finished;
            }
            gboolean ok=rrs_array_append(result,item);
            rrs_value_free(item);
            if(!ok)goto failure;
         }
      }
   }
finished:
   g_free(snap);
   return result?result:rrs_null();
failure:
   rrs_value_free(result);
   g_free(snap);
   return NULL;
}

/* routing.trace(from, to) is a read-only directed path search.
 * Domains remain distinct: a control wire cannot magically create an
 * audio or PTT route. Bounded DFS enumerates at most 16 simple paths. */
#define RR_SCRIPT_TRACE_LIMIT 16u
#define RR_SCRIPT_TRACE_HOPS 32u
static const char *script_trace_kind(rr_ag_link_type_t kind) {
   switch(kind) {
   case RR_AG_NORMAL:return "pcm";
   case RR_AG_BYPASS:return "pcm-bypass";
   case RR_AG_CONTROL:return "control";
   case RR_AG_NUMBER:return "number";
   default:return "unknown";
   }
}
static void script_trace_append_str(rrs_value_t *array,const char *str) {
   rrs_value_t *v=rrs_string(str);
   if (v) {
      rrs_array_append(array,v);
      rrs_value_free(v);
   }
}
typedef struct {
   const rr_audio_graph_snapshot_t *graph;
   unsigned origin,destination;
   gboolean visited[RR_AUDIO_GRAPH_MAX_NODES];
   unsigned nodes[RR_SCRIPT_TRACE_HOPS+1],links[RR_SCRIPT_TRACE_HOPS];
   rrs_value_t *paths;
   unsigned count;
} script_trace_pcm_t;
static void script_trace_pcm_record(script_trace_pcm_t *t,unsigned hops) {
   rrs_value_t *path=rrs_dictionary(),*nodes=rrs_array(),*edges=rrs_array();
   if(!path || !nodes || !edges)goto fail;
   for(unsigned k=0;k<=hops;k++)
      script_trace_append_str(nodes,t->graph->nodes[t->nodes[k]].id);
   for(unsigned k=0;k<hops;k++) {
      const rr_ag_view_link_t *link=&t->graph->links[t->links[k]];
      rrs_value_t *edge=rrs_dictionary();
      if(!edge)goto fail;
      script_graph_put(edge,"from",rrs_string(t->graph->nodes[link->src].id));
      script_graph_put(edge,"to",rrs_string(t->graph->nodes[link->dst].id));
      script_graph_put(edge,"signal",rrs_string(script_trace_kind(link->kind)));
      script_graph_put(edge,"signal_family",rrs_string(
         link->kind==RR_AG_NORMAL || link->kind==RR_AG_BYPASS?"pcm":
         link->kind==RR_AG_CONTROL?"control":
         link->kind==RR_AG_NUMBER?"number":"unknown"));
      script_graph_put(edge,"link_role",rrs_string(
         link->kind==RR_AG_BYPASS?"bypass":"normal"));
      script_graph_put(edge,"source_channels",rrs_integer(link->src_channels));
      script_graph_put(edge,"destination_channels",rrs_integer(link->dst_channels));
      script_graph_put(edge,"control_pin",rrs_integer(link->control_pin));
      rrs_array_append(edges,edge);rrs_value_free(edge);
   }
   script_graph_put(path,"domain",rrs_string("pcm-graph"));
   script_graph_put(path,"from",rrs_string(t->graph->nodes[t->origin].id));
   script_graph_put(path,"to",rrs_string(t->graph->nodes[t->destination].id));
   script_graph_put(path,"hops",rrs_integer(hops));
   script_graph_put(path,"nodes",nodes);nodes=NULL;
   script_graph_put(path,"edges",edges);edges=NULL;
   script_graph_put(path,"verified",rrs_boolean(TRUE));
   /* This represents topology only; wiring does not confer TX/PTT rights. */
   script_graph_put(path,"ptt_authorized",rrs_boolean(FALSE));
   rrs_array_append(t->paths,path);t->count++;
fail:
   rrs_value_free(nodes);rrs_value_free(edges);rrs_value_free(path);
}
static void script_trace_pcm_walk(script_trace_pcm_t *t,unsigned at,
                                   unsigned depth) {
   if(t->count>=RR_SCRIPT_TRACE_LIMIT)return;
   t->nodes[depth]=at;
   if (at==t->destination) {
      script_trace_pcm_record(t,depth);
      return;
   }
   if(depth>=RR_SCRIPT_TRACE_HOPS)return;
   for(unsigned i=0;i<t->graph->link_count && t->count<RR_SCRIPT_TRACE_LIMIT;i++) {
      const rr_ag_view_link_t *link=&t->graph->links[i];
      if(link->src!=at || link->dst>=t->graph->node_count ||
         t->visited[link->dst])continue;
      t->visited[link->dst]=TRUE;t->links[depth]=i;
      script_trace_pcm_walk(t,link->dst,depth+1);
      t->visited[link->dst]=FALSE;
   }
}
static void script_trace_pcm(rrs_value_t *paths,const char *src,const char *dst,
                             const rr_audio_graph_snapshot_t *snap) {
   gint from=-1,to=-1;
   for(guint i=0;i<snap->node_count;i++) {
      if(!strcmp(snap->nodes[i].id,src))from=(gint)i;
      if(!strcmp(snap->nodes[i].id,dst))to=(gint)i;
   }
   if(from<0 || to<0)return;
   script_trace_pcm_t ctx={.graph=snap,.origin=(unsigned)from,
      .destination=(unsigned)to,.paths=paths};
   ctx.visited[from]=TRUE;
   script_trace_pcm_walk(&ctx,(unsigned)from,0);
}
typedef struct {
   const char *source_requested,*target_requested;
   unsigned source,target;
   gboolean visited[MAX_UI_GATES];
   unsigned nodes[RR_SCRIPT_TRACE_HOPS+1],wires[RR_SCRIPT_TRACE_HOPS];
   rrs_value_t *paths;
   unsigned count;
} script_trace_logic_t;
static gboolean script_trace_logic_parent(const char *id,
                                           char out[RR_CONTROL_NAME_LEN]) {
   if(!id || strlen(id)>=RR_CONTROL_NAME_LEN)return FALSE;
   g_strlcpy(out,id,RR_CONTROL_NAME_LEN);
   char *suffix=strrchr(out,'.');
   if(suffix && (!strcmp(suffix,".dusk") || !strcmp(suffix,".dawn")))
      *suffix=0;
   return TRUE;
}
static void script_trace_logic_record(script_trace_logic_t *t,unsigned hops) {
   rrs_value_t *path=rrs_dictionary(),*nodes=rrs_array(),*edges=rrs_array();
   if(!path || !nodes || !edges)goto fail;
   for(unsigned i=0;i<=hops;i++)
      script_trace_append_str(nodes,rr_logic_blocks[t->nodes[i]].id);
   for(unsigned i=0;i<hops;i++) {
      const wire_view_t *w=&rr_logic_wires[t->wires[i]];
      rrs_value_t *edge=rrs_dictionary();
      if(!edge)goto fail;
      script_graph_put(edge,"from",rrs_string(w->from));
      script_graph_put(edge,"to",rrs_string(w->to));
      script_graph_put(edge,"signal",rrs_string("boolean"));
      script_graph_put(edge,"signal_family",rrs_string("boolean"));
      script_graph_put(edge,"link_role",rrs_string("normal"));
      char pin[16];
      if(rr_control_graph_port_name(FALSE,w->pin,pin,sizeof(pin)))
         script_graph_put(edge,"to_pin",rrs_string(pin));
      rrs_array_append(edges,edge);rrs_value_free(edge);
   }
   script_graph_put(path,"domain",rrs_string("control-graph"));
   script_graph_put(path,"from",rrs_string(t->source_requested));
   script_graph_put(path,"to",rrs_string(t->target_requested));
   script_graph_put(path,"hops",rrs_integer(hops));
   script_graph_put(path,"nodes",nodes);nodes=NULL;
   script_graph_put(path,"edges",edges);edges=NULL;
   script_graph_put(path,"verified",rrs_boolean(TRUE));
   script_graph_put(path,"ptt_authorized",rrs_boolean(FALSE));
   rrs_array_append(t->paths,path);t->count++;
fail:
   rrs_value_free(nodes);rrs_value_free(edges);rrs_value_free(path);
}
static void script_trace_logic_walk(script_trace_logic_t *t,unsigned at,
                                     unsigned depth) {
   if(t->count>=RR_SCRIPT_TRACE_LIMIT)return;
   t->nodes[depth]=at;
   if (at==t->target) {
      script_trace_logic_record(t,depth);
      return;
   }
   if(depth>=RR_SCRIPT_TRACE_HOPS)return;
   for(unsigned i=0;i<rr_logic_wire_count && t->count<RR_SCRIPT_TRACE_LIMIT;i++) {
      const wire_view_t *wire=&rr_logic_wires[i];
      char parent[RR_CONTROL_NAME_LEN];
      if(!script_trace_logic_parent(wire->from,parent) ||
         strcmp(parent,rr_logic_blocks[at].id))continue;
      /* A source such as timer.3.dusk requests only that output. */
      if(depth==0 && strcmp(t->source_requested,rr_logic_blocks[at].id) &&
         strcmp(t->source_requested,wire->from))continue;
      for(unsigned next=0;next<rr_logic_block_count;next++) {
         if(strcmp(rr_logic_blocks[next].id,wire->to) || t->visited[next])
            continue;
         t->visited[next]=TRUE;t->wires[depth]=i;
         script_trace_logic_walk(t,next,depth+1);
         t->visited[next]=FALSE;
      }
   }
}
static void script_trace_logic(rrs_value_t *paths,const char *src,
                                const char *dst) {
   char from_parent[RR_CONTROL_NAME_LEN],to_parent[RR_CONTROL_NAME_LEN];
   if(!script_trace_logic_parent(src,from_parent) ||
      !script_trace_logic_parent(dst,to_parent))return;
   gint from=-1,to=-1;
   for(unsigned i=0;i<rr_logic_block_count;i++) {
      if(!strcmp(rr_logic_blocks[i].id,from_parent))from=(gint)i;
      if(!strcmp(rr_logic_blocks[i].id,to_parent))to=(gint)i;
   }
   if(from<0 || to<0)return;
   script_trace_logic_t ctx={.source_requested=src,.target_requested=dst,
      .source=(unsigned)from,.target=(unsigned)to,.paths=paths};
   ctx.visited[from]=TRUE;
   script_trace_logic_walk(&ctx,(unsigned)from,0);
}
rrs_value_t *native_routing_trace(rrs_vm_t *vm,int argc,
   const rrs_value_t *const args[],void *unused) {
   (void)unused;
   if(argc!=2 || rrs_value_type(args[0])!=RRS_STRING ||
      rrs_value_type(args[1])!=RRS_STRING ||
      !*rrs_value_string(args[0]) || !*rrs_value_string(args[1])) {
      rrs_vm_raise(vm,"routing.trace(from_block, to_block): expected 2 IDs");
      return NULL;
   }
   const char *from=rrs_value_string(args[0]),*to=rrs_value_string(args[1]);
   rrs_value_t *list=rrs_array();
   if(!list)return NULL;
   /* Existing control topology can be examined even before PCM arrives. */
   rr_logic_model_init();
   script_trace_logic(list,from,to);
   rr_audio_graph_snapshot_t *snapshot=g_new0(rr_audio_graph_snapshot_t,1);
   if(snapshot) {
      g_mutex_lock(&script_pcm_graph_lock);
      gboolean ready=script_pcm_graph_ready;
      if(ready)memcpy(snapshot,&script_pcm_graph_snapshot,sizeof(*snapshot));
      g_mutex_unlock(&script_pcm_graph_lock);
      if(ready && snapshot->node_count<=RR_AUDIO_GRAPH_MAX_NODES &&
         snapshot->link_count<=RR_AUDIO_GRAPH_MAX_LINKS)
         script_trace_pcm(list,from,to,snapshot);
      g_free(snapshot);
   }
   return list;
}


void rrclient_script_graph_init(void) {
   script_pcm_graph_token = event_on_message_domain_token(RRCLIENT_AUDIO_GRAPH_RESULT, script_pcm_graph_received, NULL, "core");
}
void rrclient_script_graph_shutdown(void) {
   if (script_pcm_graph_token) {
      event_off_token(script_pcm_graph_token);
      script_pcm_graph_token = 0;
   }
   g_mutex_lock(&script_pcm_graph_lock);
   script_pcm_graph_ready = FALSE;
   g_mutex_unlock(&script_pcm_graph_lock);
}
