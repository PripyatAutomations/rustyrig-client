// SPDX-License-Identifier: GPL-2.0-only
/* Independent local GStreamer IC workers. The same validated recipe compiler
 * and public typed-compound format are used by rrserver. Audio exists only
 * on explicitly saved parent-graph cables. */
#include <rrclient/ic.runtime.h>
#include <rrclient/rrclient.h>
#include <rrclient/audio.h>
#include <rrclient/database.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <libfwdspmgr/compound.recipe.h>
#include <libfwdspmgr/lv2.recipe.h>
#include <libfwdspmgr/lv2-midi-short.h>
#include <libfwdspmgr/lv2-aux-frame.h>
#include <librustyrig/compound.graph.h>
#include <librustyscript/signal.gate.h>
#include <librustyaxe/core.h>
#include <glib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define IC_MAX_WORKERS 64u
#define IC_MAX_ROUTES 128u
#define IC_MAX_QUEUE 64
typedef struct {
   char id[128], process[80];
   char definition[RR_COMPOUND_NAME_MAX];
   char pipeline_hash[65]; /* detect changed recipes at the same revision */
   unsigned rate;
   uint64_t revision;
   gint64 launched, last_attempt;
   gboolean wanted, ready;
} ic_worker_t;
typedef struct {
   char source[96], source_pin[64], target[96];
   char worker[80];
   unsigned rate;
   gboolean to_worker;
   guint8 input_channel; /* 0 mono/L, 1 explicitly selected R */
   guint8 source_channels; /* 1 for pcm, 2 for pcm.L / pcm.R */
} ic_route_t;
typedef struct {
   char worker[80];
   gint generation;
   unsigned bytes;
   int16_t data[960];
} ic_frame_t;
static GHashTable *ic_workers; /* page-qualified instance -> independent process */
static GHashTable *ic_ready_status; /* GTK-safe published PLAYING snapshot */
static ic_route_t ic_routes[IC_MAX_ROUTES];
static unsigned ic_route_count;
/* Saved typed parent-graph cables, reactor owned. Aux controls are not
 * audio PCM frames and never run on capture or fwdsp callback threads. */
typedef struct {
   char source[96],source_pin[64],instance[64],pin[64];
   char source_worker[80],source_node[64],source_internal_pin[64];
   unsigned page,signal;
   double last;
   gboolean sent;
} ic_aux_route_t;
static ic_aux_route_t ic_aux_routes[IC_MAX_ROUTES];
static unsigned ic_aux_count;
static GMutex ic_lock;
static GSource *ic_tick;
static volatile gint ic_generation, ic_queued, ic_stopping;
/* Per-interval diagnostics live outside ic_route_t: route snapshots and
 * memcmp describe topology only. fwdsp invokes the output callback from
 * its serialized manager reactor, not from the hardware audio clock. */
static guint64 ic_pcm_mixer_offered, ic_pcm_mixer_accepted, ic_pcm_mixer_rejected;
static guint64 ic_pcm_worker_offered, ic_pcm_worker_accepted, ic_pcm_worker_rejected;
static gint64 ic_pcm_diag_last_us;
static gboolean ic_pcm_failure_reported;
static void ic_pcm_diagnostics(const char *processor,const char *target,
                               unsigned rate,gboolean accepted,gboolean mixer) {
   if(mixer) {
      ic_pcm_mixer_offered++;
      if(accepted) ic_pcm_mixer_accepted++;
      else ic_pcm_mixer_rejected++;
   } else {
      ic_pcm_worker_offered++;
      if(accepted) ic_pcm_worker_accepted++;
      else ic_pcm_worker_rejected++;
   }
   const gint64 now=g_get_monotonic_time();
   if(!ic_pcm_diag_last_us || now<ic_pcm_diag_last_us)
      ic_pcm_diag_last_us=now;
   const gboolean failed=ic_pcm_mixer_rejected || ic_pcm_worker_rejected;
   const gboolean elapsed=now-ic_pcm_diag_last_us>=5*G_USEC_PER_SEC;
   if(!elapsed && (!failed || ic_pcm_failure_reported)) return;
   /* Only the first bad buffer produces an immediate warning. Subsequent
    * failures accumulate and are reported once per five-second window. */
   if(!accepted || elapsed) {
      Log(failed ? LOG_WARN : LOG_DEBUG,"ic.pcm",
          "IC PCM %s: last-source=%s last-destination=%s rate=%u Hz "
          "last-write=%s mixer buffers=%llu accepted=%llu rejected=%llu "
          "worker buffers=%llu accepted=%llu rejected=%llu; "
          "counters cover all IC routes in this %s window. "
          "If rejected, verify the saved typed cable, worker readiness "
          "and destination mixer format.",
          elapsed?"5s summary":"first delivery failure",
          processor,target,rate,accepted?"accepted":"rejected",
          (unsigned long long)ic_pcm_mixer_offered,
          (unsigned long long)ic_pcm_mixer_accepted,
          (unsigned long long)ic_pcm_mixer_rejected,
          (unsigned long long)ic_pcm_worker_offered,
          (unsigned long long)ic_pcm_worker_accepted,
          (unsigned long long)ic_pcm_worker_rejected,
          elapsed?"completed":"active");
      if(elapsed) {
         ic_pcm_mixer_offered=ic_pcm_mixer_accepted=ic_pcm_mixer_rejected=0;
         ic_pcm_worker_offered=ic_pcm_worker_accepted=ic_pcm_worker_rejected=0;
         ic_pcm_diag_last_us=now;
         ic_pcm_failure_reported=FALSE;
      } else ic_pcm_failure_reported=TRUE;
   }
}
static void ic_routes_clear(void) {
   ic_route_t previous[IC_MAX_ROUTES];
   unsigned count;
   g_mutex_lock(&ic_lock);
   count=ic_route_count;
   if(count) memcpy(previous,ic_routes,count*sizeof(previous[0]));
   ic_route_count=0;
   ic_aux_count=0;
   /* A removed/invalid catalog revokes both cables and readiness; GTK
    * must not paint a stale worker as PLAYING after graph deletion. */
   if(ic_ready_status) g_hash_table_remove_all(ic_ready_status);
   g_atomic_int_inc(&ic_generation);
   g_mutex_unlock(&ic_lock);
   for(unsigned i=0;i<count;i++)
      if(!previous[i].to_worker)
         rrclient_ic_pcm_mixer_disconnect(previous[i].source,
             previous[i].target,previous[i].rate);
}
static gboolean ic_frame_deliver(gpointer data) {
   ic_frame_t *frame=data;
   const gboolean running=!g_atomic_int_get(&ic_stopping);
   const gboolean current=frame->generation==g_atomic_int_get(&ic_generation);
   const gboolean ready=running && current &&
      fwdsp_audio_native_processor_ready(frame->worker);
   const gboolean delivered=ready &&
      fwdsp_processor_write(frame->worker,frame->data,frame->bytes);
   if(running && current && !delivered) {
      static gint64 last_failure_us;
      static guint dropped;
      const gint64 now=g_get_monotonic_time();
      dropped++;
      if(!last_failure_us || now-last_failure_us>=5*G_USEC_PER_SEC) {
         Log(LOG_WARN,"ic.local",
             "IC PCM input rejected: worker=%s ready=%d bytes=%u "
             "dropped=%u; check worker stderr and the typed PCM input cable",
             frame->worker,ready,frame->bytes,dropped);
         dropped=0;
         last_failure_us=now;
      }
   }
   g_atomic_int_add(&ic_queued,-1);
   return G_SOURCE_REMOVE;
}
/* A native reference must be an explicit typed port of the SAME root
 * graph. This is configuration authorization only: the PCM publisher below
 * supplies live samples exclusively from registered client producers. */
static gboolean ic_native_port(const rr_compound_graph_t *root,
   const char *node,const char *pin,gboolean output,unsigned rate) {
   gboolean registered=FALSE;
   for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
      rr_compound_node_view_t entry={0};
      if(!rr_compound_graph_node_at(root,i,&entry) ||
         !entry.instance_id || strcmp(entry.instance_id,node)) continue;
      registered=!entry.compound && entry.provider &&
         !strcmp(entry.provider,"rr-core") && entry.plugin_id &&
         !strcmp(entry.plugin_id,"rr-core:pcm");
      break;
   }
   if(!registered) return FALSE;
   for(size_t i=0;i<rr_compound_graph_port_count(root);i++) {
      rr_compound_port_view_t port={0};
      if(rr_compound_graph_port_at(root,i,&port) &&
         !strcmp(port.node_id,node) && !strcmp(port.port_id,pin) &&
         port.output==output && port.signal_type==3 &&
         port.rate_hz==rate) return TRUE;
   }
   return FALSE;
}
static gboolean ic_worker_pcm_pin(const rr_compound_catalog_t *cat,
                                   const ic_worker_t *worker,
                                   const char *pin,gboolean output) {
   if(!cat || !worker || !pin)return FALSE;
   const rr_compound_graph_t *g=
      rr_compound_catalog_graph(cat,worker->definition);
   for(size_t i=0;g && i<rr_compound_graph_interface_count(g);i++) {
      rr_compound_interface_view_t p={0};
      if(rr_compound_graph_interface_at(g,i,&p) &&
         p.output==output && p.signal_type==RR_SIGNAL_PCM &&
         (!p.rate_hz || p.rate_hz==worker->rate) &&
         !strcmp(p.id,pin))return TRUE;
   }
   return FALSE;
}
/* A serialized graph may bypass the editor's cycle check. Never let a
 * processor's asynchronous stdout feed back into its own stdin without
 * an explicit delay worker. Validate the *active* worker graph as well. */
static gboolean ic_feedback_cycle(const rr_compound_graph_t *root,
                                  const char *page,GHashTable *workers) {
   typedef struct {char source[96],target[96];} pair_t;
   pair_t edges[IC_MAX_ROUTES]={0};
   guint count=0;
   for(size_t i=0;root && i<rr_compound_graph_wire_count(root) &&
                   count<G_N_ELEMENTS(edges);i++) {
      rr_compound_wire_view_t wire={0};
      if(!rr_compound_graph_wire_at(root,i,&wire)) continue;
      char from[128],to[128];
      if(g_snprintf(from,sizeof(from),"%s/%s",page,wire.source)>=
           (int)sizeof(from) ||
         g_snprintf(to,sizeof(to),"%s/%s",page,wire.target)>=
           (int)sizeof(to)) continue;
      /* Include registered native PCM sources/sinks as intermediate
       * vertices. mixer -> IC -> mixer is feedback too, even though
       * neither native socket owns a GStreamer subprocess. */
      g_strlcpy(edges[count].source,wire.source,sizeof(edges[count].source));
      g_strlcpy(edges[count++].target,wire.target,sizeof(edges[0].target));
   }
   for(guint start=0;start<count;start++) {
      char key[128];
      if(g_snprintf(key,sizeof(key),"%s/%s",page,edges[start].source)>=
           (int)sizeof(key) || !g_hash_table_lookup(workers,key))
         continue; /* Only cycles involving an executing IC matter. */
      char reachable[IC_MAX_ROUTES][96]={{0}};
      guint used=1;
      g_strlcpy(reachable[0],edges[start].target,sizeof(reachable[0]));
      for(guint at=0;at<used;at++) {
         if(!strcmp(reachable[at],edges[start].source)) return TRUE;
         for(guint i=0;i<count;i++) {
            if(strcmp(edges[i].source,reachable[at])) continue;
            gboolean known=FALSE;
            for(guint j=0;j<used;j++)
               if(!strcmp(reachable[j],edges[i].target)) {
                  known=TRUE;break;
               }
            if(!known && used<G_N_ELEMENTS(reachable))
               g_strlcpy(reachable[used++],edges[i].target,
                         sizeof(reachable[0]));
         }
      }
   }
   return FALSE;
}
static gboolean ic_sink_allowed(const char *sink,unsigned rate) {
   if(rate==16000)
      return !strcmp(sink,"local.mix.rx.lq") ||
             !strcmp(sink,"local.mix.tx.lq");
   return (rate==44100 || rate==48000) &&
      (!strcmp(sink,"local.mix.rx.hq") ||
       !strcmp(sink,"local.mix.tx.hq"));
}
static void ic_output(const char *processor,const void *samples,
                      size_t bytes,void *unused) {
   (void)unused;
   if(!processor || !samples || !bytes || (bytes&1) ||
      g_atomic_int_get(&ic_stopping)) return;
   /* Manager callbacks are serialized on the core reactor. During
    * replacement or warm-up an old routing snapshot may still contain
    * this process name. It is not eligible to publish audio until the
    * NEW generation is acknowledged and reconciled. */
   gboolean permitted=FALSE;
   if(ic_workers) {
      GHashTableIter it;
      gpointer key,value;
      g_hash_table_iter_init(&it,ic_workers);
      while(g_hash_table_iter_next(&it,&key,&value)) {
         const ic_worker_t *worker=value;
         if(worker->wanted && worker->ready &&
            !strcmp(worker->process+5,processor) &&
            fwdsp_audio_native_processor_ready(worker->process)) {
            permitted=TRUE;
            break;
         }
      }
   }
   if(!permitted) return;
   ic_route_t targets[IC_MAX_ROUTES];
   unsigned count=0;
   g_mutex_lock(&ic_lock);
   for(unsigned i=0;i<ic_route_count;i++) {
      const ic_route_t *route=&ic_routes[i];
      /* The processor callback receives its unqualified fwdsp name. */
      if(g_str_has_prefix(route->source,"ic_") &&
         !strcmp(route->source,processor))
         targets[count++]=*route;
   }
   g_mutex_unlock(&ic_lock);
   for(unsigned i=0;i<count;i++) {
      if(targets[i].to_worker) {
         const gboolean accepted=
            fwdsp_audio_native_processor_ready(targets[i].worker) &&
            fwdsp_processor_write(targets[i].worker,samples,bytes);
         ic_pcm_diagnostics(processor,targets[i].worker,targets[i].rate,
                            accepted,FALSE);
      } else if(ic_sink_allowed(targets[i].target,targets[i].rate)) {
         const int16_t *pcm=samples;
         for(size_t offset=0;offset<bytes/sizeof(*pcm);) {
            size_t n=MIN((size_t)960,bytes/sizeof(*pcm)-offset);
            const gboolean accepted=rrclient_ic_pcm_mixer_sink(
               processor,targets[i].target,pcm+offset,n,targets[i].rate);
            ic_pcm_diagnostics(processor,targets[i].target,targets[i].rate,
                               accepted,TRUE);
            offset+=n;
         }
      }
   }
}
static void ic_worker_dispose(gpointer value) {
   ic_worker_t *worker=value;
   if(worker) {
      (void)fwdsp_processor_stop(worker->process);
      g_free(worker);
   }
}
static gboolean ic_aux_native_source(const rr_compound_catalog_t *cat,
                                             const rr_compound_graph_t *root,
                                             const char *node,const char *pin,
                                             unsigned signal) {
   const char *plugin=signal==RR_SIGNAL_NUMBER?"rr-core:number":
                      signal==RR_SIGNAL_MIDI?"rr-core:midi":NULL;
   const char *expected=signal==RR_SIGNAL_NUMBER?"value":"midi";
   if(!plugin)return FALSE;
   /* A published IC output is a legitimate typed source on the parent
    * page. The parent can see the public pin, never its internal nodes. */
   for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
      rr_compound_node_view_t n={0};
      if(!rr_compound_graph_node_at(root,i,&n) || !n.compound ||
         !n.instance_id || strcmp(n.instance_id,node) || !n.definition_id)
         continue;
      const rr_compound_graph_t *def=
         rr_compound_catalog_graph(cat,n.definition_id);
      for(size_t j=0;def && j<rr_compound_graph_interface_count(def);j++) {
         rr_compound_interface_view_t p={0};
         if(rr_compound_graph_interface_at(def,j,&p) &&
            p.output && p.signal_type==signal && !p.rate_hz &&
            !strcmp(p.id,pin))return TRUE;
      }
      return FALSE;
   }
   if(strcmp(pin,expected))return FALSE;
   gboolean found=FALSE;
   for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
      rr_compound_node_view_t n={0};
      if(rr_compound_graph_node_at(root,i,&n) && !n.compound &&
         n.instance_id && !strcmp(n.instance_id,node) &&
         n.provider && !strcmp(n.provider,"rr-core") &&
         n.plugin_id && !strcmp(n.plugin_id,plugin)) {
         found=TRUE;break;
      }
   }
   if(!found)return FALSE;
   for(size_t i=0;i<rr_compound_graph_port_count(root);i++) {
      rr_compound_port_view_t p={0};
      if(rr_compound_graph_port_at(root,i,&p) && p.output &&
         p.signal_type==signal && !p.rate_hz &&
         !strcmp(p.node_id,node) && !strcmp(p.port_id,pin))
         return TRUE;
   }
   return FALSE;
}
/* A deleted saved control cable must not leave a live LV2 gate/note
 * latched. This is teardown of a PREVIOUSLY authorized wire, not a
 * permission to create a new route after the graph has changed. */
static void ic_aux_release_removed(const rr_compound_catalog_t *cat,
                                    const ic_aux_route_t *old) {
   char qualified[128];
   if(g_snprintf(qualified,sizeof(qualified),"page.%u/%s",
                 old->page,old->instance)>=(int)sizeof(qualified))return;
   const ic_worker_t *worker=ic_workers?
      g_hash_table_lookup(ic_workers,qualified):NULL;
   if(!worker || !worker->wanted || !worker->ready)return;
   const rr_compound_graph_t *g=
      rr_compound_catalog_graph(cat,worker->definition);
   if(!g || rr_compound_graph_page_type(g)!=RR_COMPOUND_PAGE_LV2 ||
      rr_compound_catalog_revision(cat,worker->definition)!=worker->revision)
      return;
   for(size_t i=0;i<rr_compound_graph_binding_count(g);i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b) || b.output ||
         b.signal_type!=old->signal ||
         strcmp(b.external_id,old->pin))continue;
      if(old->signal==RR_SIGNAL_NUMBER && old->sent &&
         g_str_has_prefix(b.port_id,"cv:"))
         (void)fwdsp_lv2_processor_cv(worker->process,b.node_id,
                                       b.port_id+3,0.);
      else if(old->signal==RR_SIGNAL_MIDI &&
              g_str_has_prefix(b.port_id,"midi:") && b.port_id[5]) {
         for(unsigned channel=0;channel<16;channel++) {
            const uint8_t release[]={0xB0|(uint8_t)channel,123,0};
            (void)fwdsp_lv2_processor_midi(worker->process,
                                            b.node_id,b.port_id+5,
                                            release,sizeof(release));
         }
      }
   }
}
static void ic_aux_rebuild(const rr_compound_catalog_t *cat,
                           gboolean workers_changed) {
   ic_aux_route_t next[IC_MAX_ROUTES]={0};
   unsigned count=0;
   for(size_t d=0;d<rr_compound_catalog_definition_count(cat);d++) {
      const char *page=rr_compound_catalog_definition_at(cat,d);
      if(!page || !g_str_has_prefix(page,"page."))continue;
      char *end=NULL;
      guint64 number=g_ascii_strtoull(page+5,&end,10);
      if(!end || *end || !number || number>G_MAXUINT)continue;
      const rr_compound_graph_t *root=rr_compound_catalog_graph(cat,page);
      if(!root || rr_compound_graph_page_type(root)!=RR_COMPOUND_PAGE_GRAPH)
         continue;
      /* No explicit delay exists in the auxiliary event transport.
       * Feedback between placed IC workers could queue MIDI/CV forever. */
      if(ic_feedback_cycle(root,page,ic_workers))
         continue;
      for(size_t i=0;i<rr_compound_graph_wire_count(root) &&
                          count<IC_MAX_ROUTES;i++) {
         rr_compound_wire_view_t wire={0};
         if(!rr_compound_graph_wire_at(root,i,&wire))continue;
         char qualified[128];
         if(g_snprintf(qualified,sizeof(qualified),"%s/%s",
                       page,wire.target)>=(int)sizeof(qualified))continue;
         const ic_worker_t *worker=ic_workers?
            g_hash_table_lookup(ic_workers,qualified):NULL;
         if(!worker || !worker->wanted)continue;
         const rr_compound_graph_t *def=
            rr_compound_catalog_graph(cat,worker->definition);
         if(!def || rr_compound_graph_page_type(def)!=RR_COMPOUND_PAGE_LV2)
            continue;
         const unsigned aux_types[]={RR_SIGNAL_NUMBER,RR_SIGNAL_MIDI};
         for(unsigned t=0;t<G_N_ELEMENTS(aux_types);t++) {
            const unsigned signal=aux_types[t];
            if(!ic_aux_native_source(cat,root,wire.source,wire.output,signal))
               continue;
            gboolean valid=FALSE;
            for(size_t b=0;b<rr_compound_graph_interface_count(def);b++) {
               rr_compound_interface_view_t in={0};
               if(rr_compound_graph_interface_at(def,b,&in) &&
                  !in.output && !in.rate_hz &&
                  in.signal_type==signal && !strcmp(in.id,wire.input)) {
                  valid=TRUE;break;
               }
            }
            if(!valid)continue;
            ic_aux_route_t *route=&next[count++];
            if(g_strlcpy(route->source,wire.source,sizeof(route->source))>=
                  sizeof(route->source) ||
               g_strlcpy(route->source_pin,wire.output,sizeof(route->source_pin))>=
                  sizeof(route->source_pin) ||
               g_strlcpy(route->instance,wire.target,sizeof(route->instance))>=
                  sizeof(route->instance) ||
               g_strlcpy(route->pin,wire.input,sizeof(route->pin))>=
                  sizeof(route->pin)) {count--;continue;}
            route->page=(unsigned)number;
            route->signal=signal;
            if(g_str_has_prefix(route->source,"ic_")) {
               char source_qualified[128];
               if(g_snprintf(source_qualified,sizeof(source_qualified),
                              "%s/%s",page,route->source)>=
                  (int)sizeof(source_qualified)) {count--;continue;}
               const ic_worker_t *origin=
                  g_hash_table_lookup(ic_workers,source_qualified);
               const rr_compound_graph_t *srcdef=origin?
                  rr_compound_catalog_graph(cat,origin->definition):NULL;
               gboolean bound=FALSE;
               for(size_t b=0;srcdef &&
                        b<rr_compound_graph_binding_count(srcdef);b++) {
                  rr_compound_binding_view_t exported={0};
                  if(rr_compound_graph_binding_at(srcdef,b,&exported) &&
                     exported.output && exported.signal_type==signal &&
                     !strcmp(exported.external_id,route->source_pin) &&
                     origin->wanted) {
                     g_strlcpy(route->source_worker,origin->process+5,
                               sizeof(route->source_worker));
                     g_strlcpy(route->source_node,exported.node_id,
                               sizeof(route->source_node));
                     g_strlcpy(route->source_internal_pin,exported.port_id,
                               sizeof(route->source_internal_pin));
                     bound=TRUE;break;
                  }
               }
               if(!bound){count--;continue;}
            }
            if(!workers_changed)for(unsigned k=0;k<ic_aux_count;k++) {
               ic_aux_route_t *old=&ic_aux_routes[k];
               if(old->signal==route->signal && old->page==route->page &&
                  !strcmp(old->source,route->source) &&
                  !strcmp(old->source_pin,route->source_pin) &&
                  !strcmp(old->instance,route->instance) &&
                  !strcmp(old->pin,route->pin)) {
                  route->sent=old->sent;
                  route->last=old->last;
                  break;
               }
            }
            break;
         }
      }
   }
   for(unsigned i=0;i<ic_aux_count;i++) {
      const ic_aux_route_t *old=&ic_aux_routes[i];
      gboolean retained=FALSE;
      for(unsigned j=0;j<count;j++) {
         const ic_aux_route_t *now=&next[j];
         if(old->page==now->page && old->signal==now->signal &&
            !strcmp(old->source,now->source) &&
            !strcmp(old->source_pin,now->source_pin) &&
            !strcmp(old->instance,now->instance) &&
            !strcmp(old->pin,now->pin)) {retained=TRUE;break;}
      }
      if(!retained)ic_aux_release_removed(cat,old);
   }
   if(count)memcpy(ic_aux_routes,next,count*sizeof(next[0]));
   ic_aux_count=count;
}
/* The manager has already validated the typed subprocess frame. Only
 * a saved INSIDE output binding can publish it to the parent graph.
 * Lookup is performed on the core reactor (never in an audio callback). */
/* Reactor event callback. Saved INSIDE authorization is compiled
 * during graph reconciliation; never parse JSON or rebuild a worker
 * recipe for every MIDI note or CV tick. */
static void ic_lv2_aux_output(const char *processor,
                              const struct rr_lv2_aux_frame *event,
                              void *unused) {
   (void)unused;
   if(!processor || !rr_lv2_aux_valid(event) ||
      !ic_workers || g_atomic_int_get(&ic_stopping))return;
   gboolean source_live=FALSE;
   GHashTableIter it;gpointer key,value;
   g_hash_table_iter_init(&it,ic_workers);
   while(g_hash_table_iter_next(&it,&key,&value)) {
      const ic_worker_t *candidate=value;
      if(candidate->wanted && candidate->ready &&
         !strcmp(candidate->process+5,processor) &&
         fwdsp_audio_native_processor_ready(candidate->process)) {
         source_live=TRUE;break;
      }
   }
   if(!source_live)return;
   char pin[64];
   if(g_snprintf(pin,sizeof(pin),"%s:%s",
         event->type==RR_LV2_AUX_CV?"cv":"midi",
         event->port)>=(int)sizeof(pin))return;
   for(unsigned i=0;i<ic_aux_count;i++) {
      ic_aux_route_t *route=&ic_aux_routes[i];
      if(route->signal!=event->type ||
         strcmp(route->source_worker,processor) ||
         strcmp(route->source_node,event->node) ||
         strcmp(route->source_internal_pin,pin))continue;
      if(event->type==RR_LV2_AUX_CV) {
         if(rrclient_ic_runtime_cv(route->instance,route->page,
                                   route->pin,event->cv_value)) {
            route->sent=TRUE;route->last=event->cv_value;
         }
      } else if(event->type==RR_LV2_AUX_MIDI)
         (void)rrclient_ic_runtime_midi(route->instance,route->page,
                route->pin,event->midi,event->midi_length);
   }
}
static void ic_reconcile_graph(const rr_compound_catalog_t *cat) {
   if(!ic_workers)
      ic_workers=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,
                                      ic_worker_dispose);
   GHashTableIter it;
   gpointer key,value;
   gboolean workers_changed=FALSE;
   g_hash_table_iter_init(&it,ic_workers);
   while(g_hash_table_iter_next(&it,&key,&value))
      ((ic_worker_t *)value)->wanted=FALSE;
   for(size_t d=0;d<rr_compound_catalog_definition_count(cat);d++) {
      const char *page=rr_compound_catalog_definition_at(cat,d);
      if(!page || !g_str_has_prefix(page,"page.")) continue;
      const rr_compound_graph_t *root=rr_compound_catalog_graph(cat,page);
      if(!root || rr_compound_graph_page_type(root)!=RR_COMPOUND_PAGE_GRAPH)
         continue;
      for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
         rr_compound_node_view_t node={0};
         if(!rr_compound_graph_node_at(root,i,&node) ||
            !node.compound || !node.definition_id ||
            !node.instance_id || !g_str_has_prefix(node.instance_id,"ic_"))
            continue;
         const rr_compound_graph_t *definition=
            rr_compound_catalog_graph(cat,node.definition_id);
         if(!definition ||
            (rr_compound_graph_page_type(definition)!=RR_COMPOUND_PAGE_GSTREAMER &&
             rr_compound_graph_page_type(definition)!=RR_COMPOUND_PAGE_LV2))
            continue; /* GNU Radio needs a different execution backend. */
         char error[160]={0};
         unsigned rate=0;
         const gboolean native_lv2=
            rr_compound_graph_page_type(definition)==RR_COMPOUND_PAGE_LV2;
         char *pipeline=native_lv2?
            rr_pipeline_compound_lv2_compile(cat,node.definition_id,
                                             &rate,error,sizeof(error)):
            rr_pipeline_compound_gst_compile(cat,node.definition_id,
                                             &rate,error,sizeof(error));
         if(!pipeline) {
            Log(LOG_WARN,"ic.local","Cannot compile %s: %s",node.instance_id,
                *error?error:"unsupported GStreamer IC schematic");
            continue;
         }
         char qualified[128];
         if(g_snprintf(qualified,sizeof(qualified),"%s/%s",page,
                       node.instance_id)>=(int)sizeof(qualified)) {
            g_free(pipeline);continue;
         }
         /* Two pages can each contain ic_1: the page-qualified key
          * supplies a distinct child process and independent DSP state. */
         ic_worker_t *w=g_hash_table_lookup(ic_workers,qualified);
         const uint64_t rev=rr_compound_catalog_revision(cat,node.definition_id);
         gchar *fingerprint=g_compute_checksum_for_string(
            G_CHECKSUM_SHA256,pipeline,-1);
         if(w && (w->revision!=rev || w->rate!=rate ||
            strcmp(w->definition,node.definition_id) || !fingerprint ||
            strcmp(w->pipeline_hash,fingerprint))) {
            g_hash_table_remove(ic_workers,qualified);
            workers_changed=TRUE; /* drop queued frames from old DSP generation */
            w=NULL;
         }
         if(!w && g_hash_table_size(ic_workers)<IC_MAX_WORKERS) {
            w=g_new0(ic_worker_t,1);
            g_strlcpy(w->id,qualified,sizeof(w->id));
            gchar *digest=g_compute_checksum_for_string(
               G_CHECKSUM_SHA256,qualified,-1);
            if (!digest) {
               g_free(w);
               g_free(fingerprint);
               g_free(pipeline);
               continue;
            }
            g_snprintf(w->process,sizeof(w->process),"proc.ic_%.32s",digest);
            g_free(digest);
            w->revision=rev;
            w->rate=rate;
            g_strlcpy(w->definition,node.definition_id,sizeof(w->definition));
            if(fingerprint)
               g_strlcpy(w->pipeline_hash,fingerprint,sizeof(w->pipeline_hash));
            g_hash_table_insert(ic_workers,g_strdup(w->id),w);
            workers_changed=TRUE;
         }
         if(w) {
            w->wanted=TRUE;
            const gint64 now=g_get_monotonic_time();
            w->ready=fwdsp_audio_native_processor_ready(w->process);
            if(!w->ready && (!w->launched ||
               now-w->launched>10*G_TIME_SPAN_SECOND)) {
               if(w->launched) (void)fwdsp_processor_stop(w->process);
               if(!w->last_attempt ||
                  now-w->last_attempt>=15*G_TIME_SPAN_SECOND) {
                  w->last_attempt=now;
                  if((native_lv2?
                      fwdsp_lv2_processor_start(w->process,pipeline,ic_output,NULL):
                      fwdsp_audio_native_processor_start(w->process,pipeline,
                                                         ic_output,NULL))) {
                     w->launched=now;
                     if(native_lv2 &&
                        !fwdsp_lv2_set_aux_callback(w->process,
                                                   ic_lv2_aux_output,NULL)) {
                        Log(LOG_WARN,"ic.local",
                           "Cannot bind typed LV2 output callback for %s",qualified);
                        (void)fwdsp_processor_stop(w->process);
                        w->ready=FALSE;
                     }
                     /* A live appsrc may need a buffer to complete the
                      * asynchronous PLAYING transition. Do not wait for
                      * READY to send the single silent 20 ms preflight
                      * frame, or no input cable can ever become active.
                      * This does not create a graph route or grant TX. */
                     int16_t silence[960]={0};
                     const size_t warm_frames=rate/50u;
                     if(!warm_frames || warm_frames>G_N_ELEMENTS(silence) ||
                        !fwdsp_processor_write(w->process,silence,
                                              warm_frames*sizeof(silence[0]))) {
                        Log(LOG_WARN,"ic.local",
                            "IC worker %s could not accept initial PLAYING preroll; "
                            "will retry after cooldown",qualified);
                        (void)fwdsp_processor_stop(w->process);
                        w->ready=FALSE;
                     }
                  } else Log(LOG_WARN,"ic.local",
                           "IC worker start failed: instance=%s definition=%s rate=%u Hz; "
                           "check GStreamer stderr and plugin availability (retry after 15s)",
                           qualified,node.definition_id,rate);
               }
            }
         }
         g_free(fingerprint);
         g_free(pipeline);
      }
   }
   g_hash_table_iter_init(&it,ic_workers);
   while(g_hash_table_iter_next(&it,&key,&value))
      if(!((ic_worker_t *)value)->wanted) {
         g_hash_table_iter_remove(&it);
         workers_changed=TRUE;
      }
   ic_aux_rebuild(cat,workers_changed);
   /* Rebuild only from public, already type-checked root graph wires.
    * No arbitrary source names, implicit resampling, or PCM feedback. */
   ic_route_t next[IC_MAX_ROUTES]={0};
   unsigned count=0;
   for(size_t d=0;d<rr_compound_catalog_definition_count(cat) && count<IC_MAX_ROUTES;d++) {
      const char *page=rr_compound_catalog_definition_at(cat,d);
      if(!page || !g_str_has_prefix(page,"page.")) continue;
      const rr_compound_graph_t *root=rr_compound_catalog_graph(cat,page);
      if(!root || rr_compound_graph_page_type(root)!=RR_COMPOUND_PAGE_GRAPH)
         continue;
      if(ic_feedback_cycle(root,page,ic_workers)) {
         /* Reject the page as one transaction: no partial routing through
          * a malformed or stale serialized feedback cycle. Rate-limit the
          * explanation; the scheduler reconciles every two seconds. */
         static gint64 last_cycle_warning_us;
         const gint64 now=g_get_monotonic_time();
         if(now-last_cycle_warning_us>60*G_TIME_SPAN_SECOND) {
            Log(LOG_WARN,"ic.local",
                "PCM cables on %s form a feedback loop through an IC; "
                "worker routing disabled until a delay block or disconnection resolves it",
                page);
            last_cycle_warning_us=now;
         }
         continue;
      }
      for(size_t i=0;i<rr_compound_graph_wire_count(root) &&
                         count<IC_MAX_ROUTES;i++) {
         rr_compound_wire_view_t wire={0};
         if(!rr_compound_graph_wire_at(root,i,&wire)) continue;
         char from_id[128],to_id[128];
         if(g_snprintf(from_id,sizeof(from_id),"%s/%s",page,wire.source)>=
               (int)sizeof(from_id) ||
            g_snprintf(to_id,sizeof(to_id),"%s/%s",page,wire.target)>=
               (int)sizeof(to_id)) continue;
         ic_worker_t *from=g_hash_table_lookup(ic_workers,from_id);
         ic_worker_t *to=g_hash_table_lookup(ic_workers,to_id);
         const unsigned rate=from?from->rate:to?to->rate:0;
         if(!rate || (from && !from->ready) || (to && !to->ready) ||
            (from && to && from->rate!=to->rate) ||
            (from && !ic_worker_pcm_pin(cat,from,wire.output,TRUE)) ||
            (to && !ic_worker_pcm_pin(cat,to,wire.input,FALSE)))continue;
         if(!from && !ic_native_port(root,wire.source,wire.output,TRUE,rate))
            continue;
         if(!to && (!ic_sink_allowed(wire.target,rate) ||
                    !ic_native_port(root,wire.target,wire.input,FALSE,rate)))
            continue;
         ic_route_t *r=&next[count++];
         g_strlcpy(r->source,from?from->process+5:wire.source,
                   sizeof(r->source));
         g_strlcpy(r->source_pin,wire.output,sizeof(r->source_pin));
         g_strlcpy(r->target,wire.target,sizeof(r->target));
         r->to_worker=to!=NULL;
         r->rate=rate;
         /* The wire explicitly chooses which stereo lane is sent to a
          * mono worker; never silently sum or resample channels. */
         if(!from) {
            if(!strcmp(wire.output,"pcm.L")) {
               r->input_channel=0;
               r->source_channels=2;
            } else if(!strcmp(wire.output,"pcm.R")) {
               r->input_channel=1;
               r->source_channels=2;
            } else if(!strcmp(wire.output,"pcm")) {
               r->source_channels=1;
            } else {
               count--;
               continue;
            }
         }
         if(to) g_strlcpy(r->worker,to->process,sizeof(r->worker));
      }
   }
   ic_route_t removed[IC_MAX_ROUTES];
   unsigned removed_count=0;
   g_mutex_lock(&ic_lock);
   for(unsigned i=0;i<ic_route_count;i++) {
      const ic_route_t *old=&ic_routes[i];
      if(old->to_worker) continue;
      gboolean still_wired=FALSE;
      for(unsigned j=0;j<count;j++)
         if(!next[j].to_worker && old->rate==next[j].rate &&
            !strcmp(old->source,next[j].source) &&
            !strcmp(old->source_pin,next[j].source_pin) &&
            !strcmp(old->target,next[j].target)) {
            still_wired=TRUE;
            break;
         }
      if(!still_wired) removed[removed_count++]=*old;
   }
   /* Reconciliation polls every 2s, but a stable graph is NOT a new
    * generation: otherwise queued 20ms PCM is discarded periodically. */
   const gboolean changed=count!=ic_route_count ||
      (count && memcmp(ic_routes,next,count*sizeof(next[0]))!=0);
   if(changed) {
      if(count) memcpy(ic_routes,next,count*sizeof(next[0]));
      ic_route_count=count;
   }
   /* A worker can be replaced under the same public route and proc.* ID.
    * Generation must still advance: queued audio from the retired worker's
    * graph must never be written into its replacement. */
   if(changed || workers_changed)
      g_atomic_int_inc(&ic_generation);
   if(!ic_ready_status)
      ic_ready_status=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   g_hash_table_remove_all(ic_ready_status);
   GHashTableIter status_iter;
   gpointer status_key,status_value;
   g_hash_table_iter_init(&status_iter,ic_workers);
   while(g_hash_table_iter_next(&status_iter,&status_key,&status_value)) {
      const ic_worker_t *w=status_value;
      g_hash_table_insert(ic_ready_status,g_strdup(w->id),
                          GINT_TO_POINTER(w->ready?1:2));
   }
   g_mutex_unlock(&ic_lock);
   for(unsigned i=0;i<removed_count;i++)
      rrclient_ic_pcm_mixer_disconnect(removed[i].source,
          removed[i].target,removed[i].rate);
}
static gboolean ic_reconcile(gpointer unused) {
   (void)unused;
   if(g_atomic_int_get(&ic_stopping)) return G_SOURCE_REMOVE;
   char *text=rrclient_database_setting_get("audio.graph.compounds.v1");
   rr_compound_catalog_t *catalog=text && *text?
      rr_compound_catalog_parse(text,NULL,0):NULL;
   if(catalog) {
      ic_reconcile_graph(catalog);
      rr_compound_catalog_free(catalog);
   } else {
      ic_routes_clear();
      if(ic_workers) g_hash_table_remove_all(ic_workers);
   }
   g_free(text);
   return G_SOURCE_CONTINUE;
}
void rrclient_ic_runtime_start(void) {
   g_atomic_int_set(&ic_stopping,0);
   if(ic_tick) return;
   GSource *source=g_timeout_source_new_seconds(2);
   g_source_set_callback(source,ic_reconcile,NULL,NULL);
   g_source_attach(source,rrclient_core_context());
   ic_tick=source;
   /* No worker is activated before its saved graph is validated. */
   (void)ic_reconcile(NULL);
}
void rrclient_ic_runtime_stop(void) {
   g_atomic_int_set(&ic_stopping,1);
   ic_routes_clear();
   if(ic_tick) {
      g_source_destroy(ic_tick);
      g_source_unref(ic_tick);
      ic_tick=NULL;
   }
   if(ic_workers) {
      g_hash_table_destroy(ic_workers);
      ic_workers=NULL;
   }
   g_mutex_lock(&ic_lock);
   if(ic_ready_status) {
      g_hash_table_destroy(ic_ready_status);
      ic_ready_status=NULL;
   }
   g_mutex_unlock(&ic_lock);
}
bool rrclient_ic_runtime_ready(const char *instance,unsigned page) {
   if(!instance || !page || g_atomic_int_get(&ic_stopping)) return false;
   char qualified[128];
   if(g_snprintf(qualified,sizeof(qualified),"page.%u/%s",page,instance)>=
      (int)sizeof(qualified)) return false;
   g_mutex_lock(&ic_lock);
   const gboolean ready=ic_ready_status &&
      GPOINTER_TO_INT(g_hash_table_lookup(ic_ready_status,qualified))==1;
   g_mutex_unlock(&ic_lock);
   return ready;
}
/* Never dispatch controls using an arbitrary worker name supplied by a UI.
 * Resolve the instance through its saved root graph and the exact published
 * property alias. The worker remains independently owned by reconciliation. */
bool rrclient_ic_runtime_set_property(const char *instance,unsigned page,
                                      const char *public_property,double value) {
   if(!instance || !*instance || !page || !public_property ||
      !*public_property || !isfinite(value) ||
      g_atomic_int_get(&ic_stopping) ||
      !g_main_context_is_owner(rrclient_core_context())) return false;
   char page_id[40],qualified[128];
   g_snprintf(page_id,sizeof(page_id),"page.%u",page);
   if(g_snprintf(qualified,sizeof(qualified),"%s/%s",page_id,instance)>=
      (int)sizeof(qualified)) return false;
   ic_worker_t *worker=ic_workers?
      g_hash_table_lookup(ic_workers,qualified):NULL;
   if(!worker || !worker->wanted ||
      !fwdsp_audio_native_processor_ready(worker->process)) return false;
   char *saved=rrclient_database_setting_get("audio.graph.compounds.v1");
   rr_compound_catalog_t *catalog=saved && *saved?
      rr_compound_catalog_parse(saved,NULL,0):NULL;
   g_free(saved);
   if(!catalog) return false;
   bool allowed=false;
   const rr_compound_graph_t *root=rr_compound_catalog_graph(catalog,page_id);
   const rr_compound_graph_t *definition=rr_compound_catalog_graph(
      catalog,worker->definition);
   bool placed=false;
   for(size_t i=0;root && i<rr_compound_graph_node_count(root);i++) {
      rr_compound_node_view_t node={0};
      if(rr_compound_graph_node_at(root,i,&node) && node.compound &&
         !strcmp(node.instance_id,instance) && node.definition_id &&
         !strcmp(node.definition_id,worker->definition)) {
         placed=true;break;
      }
   }
   if(placed && definition &&
      rr_compound_catalog_revision(catalog,worker->definition)==worker->revision) {
      unsigned rate=0;
      const gboolean native_lv2=
         rr_compound_graph_page_type(definition)==RR_COMPOUND_PAGE_LV2;
      char *pipeline=native_lv2?
         rr_pipeline_compound_lv2_compile(catalog,worker->definition,
                                          &rate,NULL,0):
         rr_pipeline_compound_gst_compile(catalog,worker->definition,
                                          &rate,NULL,0);
      gchar *fingerprint=pipeline?
         g_compute_checksum_for_string(G_CHECKSUM_SHA256,pipeline,-1):NULL;
      if(pipeline && fingerprint && rate==worker->rate &&
         !strcmp(worker->pipeline_hash,fingerprint)) {
         for(size_t i=0;i<rr_compound_graph_property_count(definition);i++) {
            rr_compound_property_view_t p={0};
            if(!rr_compound_graph_property_at(definition,i,&p) ||
               strcmp(p.external_id,public_property)) continue;
            for(size_t j=0;j<rr_compound_graph_node_count(definition);j++) {
               rr_compound_node_view_t node={0};
               if(rr_compound_graph_node_at(definition,j,&node) &&
                  !node.compound && !strcmp(node.instance_id,p.node_id) &&
                  node.provider && (!strcmp(node.provider,"gst") ||
                                    !strcmp(node.provider,"lv2"))) {
                  allowed=fwdsp_processor_set_property(worker->process,
                                  p.node_id,p.property_id,value);
                  break;
               }
            }
            break;
         }
      }
      g_free(fingerprint);
      g_free(pipeline);
   }
   rr_compound_catalog_free(catalog);
   return allowed;
}
/* Public typed IC input -> exact native worker effect. UI, MIDI devices and
 * CV graph adapters may call this ONLY on the client core reactor thread.
 * Lookups are revision-checked against saved page+worker identity so a
 * renamed, retargeted or deleted block cannot receive stale events. */
static bool ic_native_aux_dispatch(const char *instance,unsigned page,
                                   const char *public_pin,unsigned signal,
                                   const uint8_t *midi,size_t midi_length,
                                   double number) {
   if(!instance || !*instance || !page || !public_pin || !*public_pin ||
      g_atomic_int_get(&ic_stopping) ||
      !g_main_context_is_owner(rrclient_core_context()))return false;
   char page_id[40],qualified[128];
   g_snprintf(page_id,sizeof(page_id),"page.%u",page);
   if(g_snprintf(qualified,sizeof(qualified),"%s/%s",page_id,instance)>=
      (int)sizeof(qualified))return false;
   ic_worker_t *worker=ic_workers?
      g_hash_table_lookup(ic_workers,qualified):NULL;
   if(!worker || !worker->wanted || !worker->ready ||
      !fwdsp_audio_native_processor_ready(worker->process))return false;
   char *saved=rrclient_database_setting_get("audio.graph.compounds.v1");
   rr_compound_catalog_t *catalog=saved && *saved?
      rr_compound_catalog_parse(saved,NULL,0):NULL;
   g_free(saved);
   if(!catalog)return false;
   bool authorized=false;
   const rr_compound_graph_t *root=rr_compound_catalog_graph(catalog,page_id);
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,worker->definition);
   if(!root || !g || rr_compound_graph_page_type(g)!=RR_COMPOUND_PAGE_LV2 ||
      rr_compound_catalog_revision(catalog,worker->definition)!=worker->revision)
      goto done;
   bool placed=false;
   for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
      rr_compound_node_view_t n={0};
      if(rr_compound_graph_node_at(root,i,&n) && n.compound &&
         !strcmp(n.instance_id,instance) && n.definition_id &&
         !strcmp(n.definition_id,worker->definition)) {
         placed=true;break;
      }
   }
   if(!placed)goto done;
   unsigned rate=0;
   char *recipe=rr_pipeline_compound_lv2_compile(catalog,worker->definition,
                                                 &rate,NULL,0);
   gchar *hash=recipe?
      g_compute_checksum_for_string(G_CHECKSUM_SHA256,recipe,-1):NULL;
   const bool matching=recipe && hash && worker->rate==rate &&
      !strcmp(worker->pipeline_hash,hash);
   g_free(hash);g_free(recipe);
   if(!matching)goto done;
   /* An explicit public binding is the only authorization to touch a
    * private effect's CV/MIDI input. Duplicate bindings fan out, never
    * bypass the same LV2 page boundary. */
   for(size_t i=0;i<rr_compound_graph_binding_count(g);i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b) ||
         b.output || b.signal_type!=signal ||
         strcmp(b.external_id,public_pin))continue;
      bool node_found=false;
      for(size_t j=0;j<rr_compound_graph_node_count(g);j++) {
         rr_compound_node_view_t n={0};
         if(rr_compound_graph_node_at(g,j,&n) &&
            !n.compound && n.provider && !strcmp(n.provider,"lv2") &&
            !strcmp(n.instance_id,b.node_id)) {
            node_found=true;break;
         }
      }
      if(!node_found)continue;
      if(signal==RR_SIGNAL_NUMBER && g_str_has_prefix(b.port_id,"cv:"))
         authorized|=fwdsp_lv2_processor_cv(worker->process,b.node_id,
                                             b.port_id+3,number);
      else if(signal==RR_SIGNAL_MIDI && g_str_has_prefix(b.port_id,"midi:") && b.port_id[5])
         authorized|=fwdsp_lv2_processor_midi(worker->process,b.node_id,
                                               b.port_id+5,midi,midi_length);
   }
done:
   rr_compound_catalog_free(catalog);
   return authorized;
}
bool rrclient_ic_runtime_cv(const char *instance,unsigned page,
                            const char *public_pin,double value) {
   return isfinite(value) &&
      ic_native_aux_dispatch(instance,page,public_pin,RR_SIGNAL_NUMBER,
                             NULL,0,value);
}
bool rrclient_ic_runtime_midi(const char *instance,unsigned page,
                              const char *public_pin,
                              const uint8_t *bytes,size_t count) {
   return rr_lv2_midi_short_valid(bytes,count) &&
      ic_native_aux_dispatch(instance,page,public_pin,RR_SIGNAL_MIDI,
                             bytes,count,0);
}
void rrclient_ic_runtime_cv_tick(void) {
   if(g_atomic_int_get(&ic_stopping) ||
      !g_main_context_is_owner(rrclient_core_context()))return;
   for(unsigned i=0;i<ic_aux_count;i++) {
      ic_aux_route_t *route=&ic_aux_routes[i];
      if(route->signal!=RR_SIGNAL_NUMBER)continue;
      /* IC-originated CV arrives as typed worker output callbacks.
       * Do not poll a fake rr-core numeric source for that route. */
      if(g_str_has_prefix(route->source,"ic_"))continue;
      double value=0.;
      if(!audio_numeric_source_value(route->source,&value) ||
         !isfinite(value)) {
         /* A disconnected controller must not leave a stale nonzero CV
          * gate held indefinitely. Send one neutral zero if previously
          * live; a reconnected source is always published afresh. */
         if(route->sent) {
            (void)rrclient_ic_runtime_cv(route->instance,route->page,
                                          route->pin,0.);
            route->sent=FALSE;
         }
         continue;
      }
      if(route->sent && route->last==value)continue;
      if(rrclient_ic_runtime_cv(route->instance,route->page,
                                route->pin,value)) {
         route->sent=TRUE;route->last=value;
      } else route->sent=FALSE;
   }
}
void rrclient_ic_runtime_midi_source(const char *source,
                                     const uint8_t *bytes,size_t count) {
   if(!source || !rr_lv2_midi_short_valid(bytes,count) ||
      g_atomic_int_get(&ic_stopping) ||
      !g_main_context_is_owner(rrclient_core_context()))return;
   for(unsigned i=0;i<ic_aux_count;i++) {
      const ic_aux_route_t *route=&ic_aux_routes[i];
      if(route->signal==RR_SIGNAL_MIDI &&
         !strcmp(route->source,source) &&
         !strcmp(route->source_pin,"midi"))
         (void)rrclient_ic_runtime_midi(route->instance,route->page,
                                        route->pin,bytes,count);
   }
}
void rrclient_ic_pcm_publish(const char *source,const void *samples,
                             size_t frames,const rr_pcm_stream_format_t *format) {
   if(!source || !samples || !frames || !format ||
      format->format!=RR_PCM_S16LE ||
      (format->channels!=1 && format->channels!=2) ||
      g_atomic_int_get(&ic_stopping)) return;
   ic_route_t targets[IC_MAX_ROUTES];
   unsigned count=0;
   gint epoch=0;
   g_mutex_lock(&ic_lock);
   epoch=g_atomic_int_get(&ic_generation);
   for(unsigned i=0;i<ic_route_count;i++) {
      const ic_route_t *r=&ic_routes[i];
      if(r->to_worker && r->rate==format->sample_rate_hz &&
         r->source_channels==format->channels &&
         !strcmp(r->source,source))
         targets[count++]=*r;
   }
   g_mutex_unlock(&ic_lock);
   /* PCM producers are not guaranteed to deliver 20 ms frames:
    * hardware, decoders and resamplers routinely publish 1024+ samples.
    * Chunk rather than dropping an entire valid buffer on the floor.
    * Each queued chunk is mono S16LE; stereo never gets implicitly mixed. */
   for(unsigned i=0;i<count;i++) {
      for(size_t offset=0;offset<frames;offset+=G_N_ELEMENTS(((ic_frame_t *)0)->data)) {
         if(g_atomic_int_get(&ic_queued)>=IC_MAX_QUEUE) {
            /* PCM overflow is a real TX dropout, not ordinary graph
             * inactivity. Aggregate this producer-side error safely even
             * when hardware threads call the publisher concurrently. */
            static volatile gint last_overflow_s, dropped_chunks;
            g_atomic_int_inc(&dropped_chunks);
            const gint at=(gint)(g_get_monotonic_time()/G_USEC_PER_SEC);
            const gint last=g_atomic_int_get(&last_overflow_s);
            if((!last || at-last>=5) &&
               g_atomic_int_compare_and_exchange(&last_overflow_s,last,at)) {
               const gint dropped=g_atomic_int_get(&dropped_chunks);
               g_atomic_int_add(&dropped_chunks,-dropped);
               Log(LOG_WARN,"ic.local",
                   "IC input queue full (%u chunks): source=%s destination=%s "
                   "rate=%u Hz dropped-at-least=%d; check IC worker speed and "
                   "client core event-loop latency",
                   IC_MAX_QUEUE,source,targets[i].worker,
                   format->sample_rate_hz,dropped);
            }
            break;
         }
         const size_t n=MIN(frames-offset,
                           G_N_ELEMENTS(((ic_frame_t *)0)->data));
         ic_frame_t *frame=g_new0(ic_frame_t,1);
         frame->bytes=(unsigned)(n*sizeof(int16_t));
         frame->generation=epoch;
         g_strlcpy(frame->worker,targets[i].worker,sizeof(frame->worker));
         if(format->channels==1)
            memcpy(frame->data,(const int16_t *)samples+offset,frame->bytes);
         else {
            const int16_t *interleaved=samples;
            for(size_t s=0;s<n;s++)
               frame->data[s]=interleaved[(offset+s)*2+targets[i].input_channel];
         }
         g_atomic_int_inc(&ic_queued);
         /* g_main_context_invoke_full may execute inline on the producer.
          * A dedicated idle source always defers subprocess I/O. */
         GSource *idle=g_idle_source_new();
         g_source_set_callback(idle,ic_frame_deliver,frame,g_free);
         g_source_attach(idle,rrclient_core_context());
         g_source_unref(idle);
      }
   }
}
