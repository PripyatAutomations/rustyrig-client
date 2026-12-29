/* SPDX-License-Identifier: GPL-2.0-only */
/* PCM execution adapter for the existing gate.N control-graph identities.
 * All topology changes occur on core under rx_source_epoch_lock. Audio
 * callbacks see a stable snapshot, never touch GTK, SQLite or the mutable
 * control model. A gate is an actual PCM processor, not a source mute. */
#define RR_LOGIC_PCM_CHUNK 960u
typedef struct {
   char id[64], source[64];
   rr_pcm_stream_format_t format;
   rr_audio_engine_t *engine;
   rrpb_logic_signal_ramp ramp;
   volatile gint control; /* 0 invalid, 1 LOW, 2 HIGH; core-published */
} rr_logic_pcm_instance_t;
static rr_logic_pcm_instance_t logic_pcm_instances[MAX_UI_GATES];
static unsigned logic_pcm_count;
/* A corrupt restored graph may contain a cycle even if new bindings are
 * rejected. Cap synchronous fanout depth instead of recursing forever. */
static GPrivate logic_pcm_depth=G_PRIVATE_INIT(NULL);
static void audio_logic_gate_poll(void) {
   for (unsigned i=0;i<logic_pcm_count;i++) {
      bool valid=false, high=false;
      rr_logic_output(logic_pcm_instances[i].id,&valid,&high);
      g_atomic_int_set(&logic_pcm_instances[i].control,
                       valid ? (high ? 2 : 1) : 0);
   }
}
/* Core-owned 20ms control snapshot; never evaluate the mutable logic graph
 * from a PCM callback. GPIO, decoder and timer changes all converge here. */
static gboolean audio_logic_gate_poll_tick(gpointer unused) {
   (void)unused;
   if(logic_pcm_count)audio_logic_gate_poll();
   return G_SOURCE_CONTINUE;
}
static void audio_logic_gate_graph(rr_audio_graph_t *graph) {
   rr_logic_pcm_instance_t next[MAX_UI_GATES]={0};
   unsigned count=0;
   g_rec_mutex_lock(&rx_source_epoch_lock);
   /* Publish every identity before connecting its inputs, so a gate can
    * consume another gate independently of their creation order. */
   for(unsigned i=0;i<rr_logic_block_count;i++) {
      const gate_view_t *b=&rr_logic_blocks[i];
      if(!b->constant && !b->timer && !b->sign && !b->slew)
         rr_audio_graph_add_node(graph,b->id,RR_AG_PROCESSOR);
   }
   for(unsigned i=0;i<rr_logic_block_count && count<MAX_UI_GATES;i++) {
      const gate_view_t *b=&rr_logic_blocks[i];
      if(b->constant || b->timer || b->sign || b->slew)continue;
      /* The node was predeclared; its existing control-face identity wins. */
      rr_audio_graph_set_input_policy(graph,b->id,RR_AG_INPUT_SINGLE);
      rr_logic_pcm_instance_t *item=&next[count++];
      g_strlcpy(item->id,b->id,sizeof(item->id));
      g_strlcpy(item->source,b->pcm_source,sizeof(item->source));
      rr_pcm_stream_format_t fmt={0};
      rr_audio_engine_t *upstream=b->pcm_source[0] ?
         audio_stream_engine(b->pcm_source) : NULL;
      if(upstream)rr_audio_engine_stream_format(upstream,b->pcm_source,&fmt);
      rr_audio_engine_t *engine=fmt.sample_rate_hz<=16000 ? rx_engine : hq_engine;
      const gboolean compatible=fmt.sample_rate_hz &&
         (fmt.sample_rate_hz==16000 || fmt.sample_rate_hz==44100 ||
          fmt.sample_rate_hz==48000) &&
         fmt.channels>=1 && fmt.channels<=2 &&
         fmt.format==RR_PCM_S16LE && engine &&
         rr_audio_engine_sample_rate(engine)==fmt.sample_rate_hz;
      if(compatible) {
         rr_pcm_stream_format_t existing={0};
         rr_audio_engine_t *old=audio_stream_engine(b->id);
         if(old && old!=engine)rr_audio_engine_remove_stream(old,b->id);
         if(!rr_audio_engine_stream_format(engine,b->id,&existing) ||
            existing.sample_rate_hz!=fmt.sample_rate_hz ||
            existing.channels!=fmt.channels || existing.format!=fmt.format) {
            if(existing.sample_rate_hz)rr_audio_engine_remove_stream(engine,b->id);
            if(!rr_audio_engine_add_stream_format(engine,b->id,&fmt))
               engine=NULL;
         }
      } else {
         rr_audio_engine_t *stale=audio_stream_engine(b->id);
         if(stale)rr_audio_engine_remove_stream(stale,b->id);
         engine=NULL;
      }
      item->engine=engine;
      item->format=fmt;
      rr_audio_graph_set_pcm_rates(graph,b->id,
         compatible ? fmt.sample_rate_hz : 0,
         compatible ? fmt.sample_rate_hz : 0);
      rr_audio_graph_port_register_named(graph,b->id,0x6701u,RR_SIGNAL_PCM,
         FALSE,compatible ? fmt.sample_rate_hz : 0,FALSE,"DATA IN");
      rr_audio_graph_port_register_named(graph,b->id,0x6702u,RR_SIGNAL_PCM,
         TRUE,compatible ? fmt.sample_rate_hz : 0,TRUE,"DATA OUT");
      rr_audio_graph_set_health(graph,b->id,
         b->pcm_source[0] && engine ? RR_AG_HEALTHY : RR_AG_STOPPED);
      if(b->pcm_source[0] && engine) {
         rr_audio_graph_add_channel_link(graph,b->pcm_source,b->id,RR_AG_NORMAL,
            fmt.channels==2 ? RR_AG_CHANNEL_STEREO : RR_AG_CHANNEL_LEFT);
      }
      char *key=g_strdup_printf("audio.graph.%s.route",b->id);
      char *setting=rrclient_database_setting_get(key);
      const char route=setting && !setting[1] && strchr("LRSM",setting[0]) ?
         setting[0] : 'M';
      g_free(setting);
      g_free(key);
      if(engine)rr_audio_engine_route(engine,b->id,route);
      rr_audio_graph_set_route(graph,b->id,route);
      if(route!='M' && engine)
         rr_audio_graph_add_channel_link(graph,b->id,
            fmt.sample_rate_hz==16000 ? "local.mix.rx.lq" : "local.mix.rx.hq",
            RR_AG_NORMAL,route=='S' ? RR_AG_CHANNEL_STEREO :
            route=='L' ? RR_AG_CHANNEL_LEFT : RR_AG_CHANNEL_RIGHT);
      for(unsigned j=0;j<logic_pcm_count;j++) {
         const rr_logic_pcm_instance_t *old=&logic_pcm_instances[j];
         if(!strcmp(old->id,item->id) && !strcmp(old->source,item->source) &&
            old->format.sample_rate_hz==fmt.sample_rate_hz &&
            old->format.channels==fmt.channels) {
            item->ramp=old->ramp;
            g_atomic_int_set(&item->control,g_atomic_int_get(&old->control));
            break;
         }
      }
   }
   /* Retire streams belonging to deleted gates. Their PCM identity must
    * not survive a removal and accidentally feed a later instance. */
   for(unsigned old=0;old<logic_pcm_count;old++) {
      const rr_logic_pcm_instance_t *previous=&logic_pcm_instances[old];
      bool found=false;
      for(unsigned cur=0;cur<count;cur++)
         if(!strcmp(previous->id,next[cur].id)){found=true;break;}
      if(!found && previous->engine)
         rr_audio_engine_remove_stream(previous->engine,previous->id);
   }
   memcpy(logic_pcm_instances,next,sizeof(next));
   logic_pcm_count=count;
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   audio_logic_gate_poll();
}
static void audio_logic_gate_feed(const char *source,const void *pcm,
                                  size_t frames,
                                  const rr_pcm_stream_format_t *format) {
   if(!source || !pcm || !format || format->format!=RR_PCM_S16LE ||
      format->channels<1 || format->channels>2 || !frames)return;
   /* Nested signal-gate subscriptions are allowed, but cycles are
    * rejected by the model binder before they reach the executor. */
   const unsigned depth=GPOINTER_TO_UINT(g_private_get(&logic_pcm_depth));
   if(depth>=MAX_UI_GATES)return;
   g_private_set(&logic_pcm_depth,GUINT_TO_POINTER(depth+1));
   g_rec_mutex_lock(&rx_source_epoch_lock);
   for(unsigned i=0;i<logic_pcm_count;i++) {
      rr_logic_pcm_instance_t *gate=&logic_pcm_instances[i];
      if(strcmp(gate->source,source) || !gate->engine ||
         gate->format.sample_rate_hz!=format->sample_rate_hz ||
         gate->format.channels!=format->channels)continue;
      const unsigned channels=format->channels;
      const int16_t *samples=pcm;
      const int state=g_atomic_int_get(&gate->control);
      const uint32_t fade=MAX(1u,(format->sample_rate_hz*5u)/1000u);
      float input[RR_LOGIC_PCM_CHUNK*2u],processed[RR_LOGIC_PCM_CHUNK*2u];
      int16_t output[RR_LOGIC_PCM_CHUNK*2u];
      for(size_t offset=0;offset<frames;offset+=RR_LOGIC_PCM_CHUNK) {
         const size_t count=MIN((size_t)RR_LOGIC_PCM_CHUNK,frames-offset);
         for(size_t n=0;n<count*channels;n++)
            input[n]=(float)samples[offset*channels+n]*(1.f/32768.f);
         const rrpb_logic_signal_input in={
            RRPB_LOGIC_PCM_F32,channels,(uint32_t)count,
            input,count*channels*sizeof(float),true
         };
         rrpb_logic_signal_output out={
            processed,sizeof(processed),0,false
         };
         const bool ok=rr_logic_signal_process_level(state!=0,state==2,
            &in,&out,&gate->ramp,fade) && out.valid;
         if(!ok)memset(processed,0,count*channels*sizeof(float));
         for(size_t n=0;n<count*channels;n++)
            output[n]=(int16_t)lrintf(CLAMP(processed[n],-1.f,32767.f/32768.f)*32768.f);
         audio_pcm_publish_subscribers(gate->id,output,count,format);
         rr_audio_engine_push_pcm(gate->engine,gate->id,output,count);
      }
   }
   g_rec_mutex_unlock(&rx_source_epoch_lock);
   g_private_set(&logic_pcm_depth,GUINT_TO_POINTER(depth));
}
