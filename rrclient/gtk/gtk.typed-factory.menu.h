// SPDX-License-Identifier: GPL-2.0-only
/* One registry-driven typed-page Add palette for Local and Remote editors.
 * Factories here are graph metadata, never permission to execute a worker. */
#ifndef RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#define RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#include <gtk/gtk.h>
#include <librustyrig/audio.route.model.h>
#include <librustyui/gtk.patchbay.editor.h>

typedef struct {
   char *factory, *klass, *description, *plugin, *pads;
} rr_gtk_typed_factory_row_t;
static inline void rr_gtk_typed_factory_row_free(gpointer p) {
   rr_gtk_typed_factory_row_t *r=p;
   if(!r) return;
   g_free(r->factory);g_free(r->klass);
   g_free(r->description);g_free(r->plugin);g_free(r->pads);g_free(r);
}
typedef struct {
   GPtrArray *rows;
   rr_audio_page_type_t type;
} rr_gtk_typed_factory_scan_t;
/* Compact, bounded, host-authored PCM pad-template metadata. A row only
 * describes sockets; adding an element never connects or starts it. */
typedef struct {GString *text;} rr_gtk_typed_pad_buffer_t;
static inline bool rr_gtk_typed_pad_collect(
   const rr_audio_gst_pad_info_t *pad,void *user) {
   rr_gtk_typed_pad_buffer_t *data=user;
   if(!pad || !pad->name_template || strlen(pad->name_template)>80 ||
      data->text->len>3000) return false;
   for(const unsigned char *p=(const unsigned char *)pad->name_template;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-' && *p!='%')
         return true;
   g_string_append_printf(data->text,"%s,%u,%u;",
      pad->name_template,(unsigned)pad->output,(unsigned)pad->request);
   return data->text->len<=3000;
}
static inline bool rr_gtk_typed_gr_pad_collect(
   const rr_audio_gr_port_info_t *port,void *user) {
   rr_gtk_typed_pad_buffer_t *data=user;
   if(!port || !port->id || strlen(port->id)>80 ||
      data->text->len>3000) return false;
   for(const unsigned char *p=(const unsigned char *)port->id;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-') return true;
   g_string_append_printf(data->text,"%s,%u,0,%u;",
      port->id,(unsigned)port->output,(unsigned)port->signal_type);
   return data->text->len<=3000;
}
static inline char *rr_gtk_typed_gr_pads(const char *filename) {
   GString *data=g_string_new(NULL);
   rr_gtk_typed_pad_buffer_t buffer={.text=data};
   rr_audio_gr_port_foreach(filename,rr_gtk_typed_gr_pad_collect,&buffer);
   return g_string_free(data,FALSE);
}
static inline char *rr_gtk_typed_factory_pads(const char *factory) {
   GString *data=g_string_new(NULL);
   rr_gtk_typed_pad_buffer_t buffer={.text=data};
   rr_audio_gst_pad_foreach(factory,rr_gtk_typed_pad_collect,&buffer);
   return g_string_free(data,FALSE);
}
static inline guint rr_gtk_typed_install_pads(rr_compound_graph_t *graph,
   const char *instance,const char *serialized,guint requests) {
   if(!graph || !instance || !serialized || strlen(serialized)>4096) return 0;
   gchar **entries=g_strsplit(serialized,";",65);
   guint added=0;
   for(guint i=0;entries[i];i++) {
      if(!*entries[i]) continue;
      gchar **fields=g_strsplit(entries[i],",",5);
      const guint field_count=g_strv_length(fields);
      const gboolean has_type=field_count==4 && *fields[3];
      const guint type=has_type?(guint)g_ascii_strtoull(fields[3],NULL,10):3u;
      if((field_count==3 || field_count==4) &&
         (!strcmp(fields[1],"0") || !strcmp(fields[1],"1")) &&
         (!strcmp(fields[2],"0") || !strcmp(fields[2],"1")) &&
         (!has_type || (!strcmp(fields[3],"7") || !strcmp(fields[3],"8"))) &&
         *fields[0] && strlen(fields[0])<RR_COMPOUND_NAME_MAX) {
         const gboolean output=!strcmp(fields[1],"1");
         const gboolean request=!strcmp(fields[2],"1");
         const char *marker=request?strstr(fields[0],"%u"):NULL;
         if(request && !marker) marker=strstr(fields[0],"%d");
         if(marker && !strchr(marker+2,'%')) {
            for(guint n=0;n<MIN(requests,16u);n++) {
               gchar *name=g_strdup_printf("%.*s%u%s",
                  (int)(marker-fields[0]),fields[0],n,marker+2);
               if(rr_compound_graph_add_port(graph,instance,name,type,0,
                     output,FALSE)) added++;
               g_free(name);
            }
         } else if(!strchr(fields[0],'%') &&
                   rr_compound_graph_add_port(graph,instance,fields[0],type,0,
                      output,FALSE)) added++;
      }
      g_strfreev(fields);
   }
   g_strfreev(entries);
   return added;
}
static inline bool rr_gtk_typed_factory_collect(
   const rr_audio_gst_factory_info_t *f,void *user) {
   rr_gtk_typed_factory_scan_t *scan=user;
   if(!f || !f->factory || !*f->factory) return true;
   const bool lv2=!g_strcmp0(f->plugin,"lv2");
   if((scan->type==RR_AUDIO_PAGE_LV2)!=lv2) return true;
   if(scan->rows->len>=4096) return false;
   rr_gtk_typed_factory_row_t *r=g_new0(rr_gtk_typed_factory_row_t,1);
   r->factory=g_strdup(f->factory);
   r->klass=g_strdup(f->klass);
   r->description=g_strdup(f->description);
   r->plugin=g_strdup(f->plugin);
   r->pads=rr_gtk_typed_factory_pads(f->factory);
   g_ptr_array_add(scan->rows,r);
   return true;
}
static inline bool rr_gtk_typed_gr_collect(
   const rr_audio_gr_block_info_t *info,void *user) {
   rr_gtk_typed_factory_scan_t *scan=user;
   if(!info || !info->id || !*info->id || scan->rows->len>=4096) return false;
   rr_gtk_typed_factory_row_t *row=g_new0(rr_gtk_typed_factory_row_t,1);
   row->factory=g_strdup(info->id);
   row->klass=g_strdup(info->category?info->category:"Other");
   row->description=g_strdup(info->label?info->label:"");
   row->plugin=g_strdup("grc");
   row->pads=rr_gtk_typed_gr_pads(info->filename);
   g_ptr_array_add(scan->rows,row);
   return true;
}
static inline gint rr_gtk_typed_factory_order(gconstpointer ap,gconstpointer bp) {
   const rr_gtk_typed_factory_row_t *a=*(rr_gtk_typed_factory_row_t *const *)ap;
   const rr_gtk_typed_factory_row_t *b=*(rr_gtk_typed_factory_row_t *const *)bp;
   gint by_class=g_ascii_strcasecmp(a->klass,b->klass);
   return by_class?by_class:g_ascii_strcasecmp(a->factory,b->factory);
}
/* Callback reads rr-typed-provider / rr-typed-factory / rr-typed-class from
 * the activated GtkMenuItem. The discovered factory has no executable path. */
static inline guint rr_gtk_typed_factory_menu_rows(GtkWidget *menu,
   rr_audio_page_type_t type,GCallback activate,GPtrArray *rows) {
   if(!menu || !activate || type==RR_AUDIO_PAGE_ROUTING) return 0;
   const char *title=type==RR_AUDIO_PAGE_GSTREAMER?"GStreamer":
      type==RR_AUDIO_PAGE_LV2?"LV2":"GNU Radio";
   GtkWidget *root=rr_gtk_graph_menu_category(menu,title);
   if(!rows) return 0;
   g_ptr_array_sort(rows,rr_gtk_typed_factory_order);
   GHashTable *categories=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   guint count=0;
   for(guint i=0;i<rows->len;i++) {
      const rr_gtk_typed_factory_row_t *f=g_ptr_array_index(rows,i);
      const bool lv2=!strcmp(f->plugin,"lv2");
      const bool gr=!strcmp(f->plugin,"grc");
      if((type==RR_AUDIO_PAGE_LV2 && !lv2) ||
         (type==RR_AUDIO_PAGE_GNURADIO && !gr) ||
         (type==RR_AUDIO_PAGE_GSTREAMER && (lv2 || gr))) continue;
      count++;
      /* Gst klass can contain multiple slash-separated facets. Use the
       * first two as Type / Subtype rather than flattening thousands of
       * factories into one menu. */
      gchar **parts=g_strsplit(f->klass,"/",3);
      const char *first=parts[0]&&*parts[0]?parts[0]:"Other";
      const char *second=parts[1]&&*parts[1]?parts[1]:"General";
      char *path=g_strdup_printf("%s/%s",first,second);
      GtkWidget *group=g_hash_table_lookup(categories,path);
      if(!group) {
         GtkWidget *top=g_hash_table_lookup(categories,first);
         if(!top) {
            top=rr_gtk_graph_menu_category(root,first);
            g_hash_table_insert(categories,g_strdup(first),top);
         }
         group=rr_gtk_graph_menu_category(top,second);
         g_hash_table_insert(categories,g_strdup(path),group);
      }
      GtkWidget *item=gtk_menu_item_new_with_label(f->factory);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-provider",
         g_strdup(type==RR_AUDIO_PAGE_LV2?"lv2":
            type==RR_AUDIO_PAGE_GNURADIO?"gr":"gst"),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-factory",
         g_strdup(f->factory),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-class",
         g_strdup(f->klass),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-pads",
         g_strdup(f->pads?f->pads:""),g_free);
      gtk_widget_set_tooltip_text(item,f->description);
      g_signal_connect(item,"activate",activate,NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(group),item);
      g_free(path);
      g_strfreev(parts);
   }
   if(!count) {
      GtkWidget *none=gtk_menu_item_new_with_label(
         "No installed blocks discovered on this host");
      gtk_widget_set_sensitive(none,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(root),none);
   }
   g_hash_table_unref(categories);
   return count;
}
static inline guint rr_gtk_typed_factory_menu(GtkWidget *menu,
   rr_audio_page_type_t type,GCallback activate) {
   if(!menu || type==RR_AUDIO_PAGE_ROUTING) return 0;
   rr_gtk_typed_factory_scan_t scan={
      .rows=g_ptr_array_new_with_free_func(rr_gtk_typed_factory_row_free),
      .type=type};
   if(type==RR_AUDIO_PAGE_GNURADIO)
      rr_audio_gr_block_foreach(rr_gtk_typed_gr_collect,&scan);
   else
      rr_audio_gst_factory_foreach(rr_gtk_typed_factory_collect,&scan);
   guint result=rr_gtk_typed_factory_menu_rows(menu,type,activate,scan.rows);
   g_ptr_array_unref(scan.rows);
   return result;
}

/* Every typed GUI page is backed by a portable compound definition.
 * Local and Remote serialize exactly the same catalog schema; the caller
 * owns committing that text to its authoritative local DB or server graph.
 * Adding a native element never invents ports, wires or execution. */
static inline char *rr_gtk_typed_page_factory_insert(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   const char *factory,const char *provider,const char *pads,
   double x,double y,gboolean local_registry,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!page || !factory || !*factory || !provider ||
      (type!=RR_AUDIO_PAGE_GSTREAMER && type!=RR_AUDIO_PAGE_LV2 &&
       type!=RR_AUDIO_PAGE_GNURADIO) ||
      (type==RR_AUDIO_PAGE_GSTREAMER && strcmp(provider,"gst")) ||
      (type==RR_AUDIO_PAGE_LV2 && strcmp(provider,"lv2")) ||
      (type==RR_AUDIO_PAGE_GNURADIO && strcmp(provider,"gr"))) {
      if(error && capacity) g_strlcpy(error,"Factory/page domain mismatch",capacity);
      return NULL;
   }
   for(const unsigned char *p=(const unsigned char *)factory;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-') {
         if(error && capacity) g_strlcpy(error,"Invalid factory identifier",capacity);
         return NULL;
      }
   rr_compound_catalog_t *catalog=saved && *saved?
      rr_compound_catalog_parse(saved,error,capacity):
      rr_compound_catalog_new();
   if(!catalog) return NULL;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *existing=rr_compound_catalog_graph(catalog,definition);
   rr_compound_graph_t *graph=existing?
      rr_compound_graph_clone(existing):rr_compound_graph_new();
   if(!graph) {rr_compound_catalog_free(catalog);return NULL;}
   gboolean ok=!existing?
      rr_compound_graph_set_page_type(graph,(rr_compound_page_type_t)type):
      rr_compound_graph_page_type(graph)==(rr_compound_page_type_t)type;
   char plugin[192],instance[RR_COMPOUND_NAME_MAX];
   g_snprintf(plugin,sizeof(plugin),"%s:%s",provider,factory);
   if(strlen(factory)+strlen(provider)+2>sizeof(plugin)) ok=FALSE;
   for(unsigned serial=1;ok && serial<100000;serial++) {
      g_snprintf(instance,sizeof(instance),"element_%u",serial);
      gboolean used=FALSE;
      for(size_t i=0;i<rr_compound_graph_node_count(graph);i++) {
         rr_compound_node_view_t row={0};
         if(rr_compound_graph_node_at(graph,i,&row) &&
            !strcmp(row.instance_id,instance)) used=TRUE;
      }
      if(used) continue;
      ok=rr_compound_graph_add_native(graph,instance,plugin,provider) &&
         rr_compound_graph_set_position(graph,instance,x,y);
      /* The row comes from either the selected server or the local
       * plugin registry. Never substitute local plugin pads on Remote. */
      if(ok && (type==RR_AUDIO_PAGE_GSTREAMER ||
                type==RR_AUDIO_PAGE_LV2 ||
                type==RR_AUDIO_PAGE_GNURADIO)) {
         char *discovered=local_registry && (!pads || !*pads)?
            rr_gtk_typed_factory_pads(factory):NULL;
         rr_gtk_typed_install_pads(graph,instance,
            discovered?discovered:(pads?pads:""),2);
         g_free(discovered);
      }
      break;
   }
   const uint64_t revision=rr_compound_catalog_revision(catalog,definition)+1;
   if(ok) ok=rr_compound_catalog_publish(catalog,definition,revision,
      graph,error,capacity);
   if(!ok) {
      rr_compound_graph_free(graph);
      if(error && capacity && !*error)
         g_strlcpy(error,"Cannot save factory on the typed page",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   char *result=rr_compound_catalog_format(catalog);
   rr_compound_catalog_free(catalog);
   return result;
}


/* Shared presentation for native plugin nodes on either host. It derives
 * all geometry, pins and explicit wires from the portable compound graph.
 * The underlying editor retains ownership of its document and gestures. */
static inline void rr_gtk_typed_page_draw(cairo_t *cr,const char *saved,
   unsigned page,rr_audio_page_type_t type,gboolean remote) {
   if(!cr || !saved || !*saved || !page ||
      type==RR_AUDIO_PAGE_ROUTING) return;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return;
   char name[RR_COMPOUND_NAME_MAX];
   g_snprintf(name,sizeof(name),"page.%u",page);
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,name);
   if(!g || rr_compound_graph_page_type(g)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);return;
   }
   const guint count=(guint)MIN(rr_compound_graph_node_count(g),256u);
   const guint wires=(guint)MIN(rr_compound_graph_wire_count(g),1024u);
   if(!count) {rr_compound_catalog_free(catalog);return;}
   const guint pins_per_node=32;
   rr_gtk_graph_node_t *nodes=g_new0(rr_gtk_graph_node_t,count);
   rr_gtk_graph_port_t *pins=g_new0(rr_gtk_graph_port_t,count*pins_per_node);
   rr_gtk_graph_edge_t *edges=g_new0(rr_gtk_graph_edge_t,MAX(wires,1u));
   rr_compound_node_view_t *identity=g_new0(rr_compound_node_view_t,count);
   guint edge_count=0;
   for(guint i=0;i<count;i++) {
      if(!rr_compound_graph_node_at(g,i,&identity[i])) continue;
      rr_gtk_graph_node_t *n=&nodes[i];
      n->x=identity[i].x;
      n->y=identity[i].y;
      n->title=identity[i].instance_id;
      n->subtitle=identity[i].plugin_id;
      n->shape=RR_GTK_GRAPH_SHAPE_RECT;
      n->ports=&pins[i*pins_per_node];
   }
   const guint ports=(guint)rr_compound_graph_port_count(g);
   for(guint i=0;i<ports;i++) {
      rr_compound_port_view_t p={0};
      if(!rr_compound_graph_port_at(g,i,&p)) continue;
      for(guint n=0;n<count;n++) {
         if(strcmp(identity[n].instance_id,p.node_id) ||
            nodes[n].port_count>=pins_per_node) continue;
         const guint index=nodes[n].port_count++;
         rr_gtk_graph_port_t *socket=&pins[n*pins_per_node+index];
         *socket=(rr_gtk_graph_port_t){
            .name=p.port_id,
            .signal=rr_gtk_compound_signal(p.signal_type),
            .output=p.output,
            .x=p.output?RR_GTK_GRAPH_NODE_W:0.,
            .y=64.+23.*index
         };
         break;
      }
   }
   for(guint i=0;i<wires;i++) {
      rr_compound_wire_view_t w={0};
      if(!rr_compound_graph_wire_at(g,i,&w)) continue;
      gint src=-1,dst=-1,from=-1,to=-1;
      for(guint n=0;n<count;n++) {
         if(!strcmp(identity[n].instance_id,w.source)) src=(gint)n;
         if(!strcmp(identity[n].instance_id,w.target)) dst=(gint)n;
      }
      if(src<0 || dst<0) continue;
      for(guint p=0;p<nodes[src].port_count;p++) {
         const rr_gtk_graph_port_t *pin=&nodes[src].ports[p];
         if(pin->output && pin->name && !strcmp(pin->name,w.output)) from=(gint)p;
      }
      for(guint p=0;p<nodes[dst].port_count;p++) {
         const rr_gtk_graph_port_t *pin=&nodes[dst].ports[p];
         if(!pin->output && pin->name && !strcmp(pin->name,w.input)) to=(gint)p;
      }
      if(from>=0 && to>=0)
         edges[edge_count++]=(rr_gtk_graph_edge_t){
            .from=(guint)src,.to=(guint)dst,
            .kind=RR_GTK_GRAPH_NORMAL,.exact_ports=TRUE,
            .from_port=(guint16)from,.to_port=(guint16)to};
   }
   GdkRGBA tint={.red=.36,.green=.7,.blue=.9,.alpha=1.};
   rr_gtk_page_color_read(rr_gtk_page_color_index(type,remote),&tint);
   cairo_save(cr);
   for(guint i=0;i<count;i++) {
      const rr_gtk_graph_node_t *n=&nodes[i];
      const double height=rr_gtk_graph_node_height(n);
      /* Colored shadow follows the page's configured tint, not a hardcoded
       * provider palette. The faceplate itself stays in the shared style. */
      cairo_set_source_rgba(cr,tint.red,tint.green,tint.blue,.27);
      cairo_set_line_width(cr,9.);
      cairo_rectangle(cr,n->x-2.,n->y-2.,
         RR_GTK_GRAPH_NODE_W+4.,height+4.);
      cairo_stroke(cr);
   }
   rr_gtk_graph_draw_foreground(cr,nodes,count,edges,edge_count);
   for(guint i=0;i<count;i++) {
      const rr_gtk_graph_node_t *n=&nodes[i];
      cairo_set_source_rgba(cr,tint.red,tint.green,tint.blue,.95);
      cairo_set_line_width(cr,2.);
      cairo_rectangle(cr,n->x-1.,n->y-1.,
         RR_GTK_GRAPH_NODE_W+2.,rr_gtk_graph_node_height(n)+2.);
      cairo_stroke(cr);
   }
   cairo_restore(cr);
   g_free(identity);g_free(edges);g_free(pins);g_free(nodes);
   rr_compound_catalog_free(catalog);
}

#endif
