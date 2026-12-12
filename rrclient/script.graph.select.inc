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
static rrs_value_t *native_routing_graph_select(rrs_vm_t *vm,int argc,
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
   if((op==1 || op==3) && !result){g_free(snap);return NULL;}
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
         if(op==2) {result=item;break;}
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
               if(op==4) {result=item;goto finished;}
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
            if(op==4) {result=item;goto finished;}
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
