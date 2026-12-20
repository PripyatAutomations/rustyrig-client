// SPDX-License-Identifier: GPL-2.0-only
/* One registry-driven typed-page Add palette for Local and Remote editors.
 * Factories here are graph metadata, never permission to execute a worker. */
#ifndef RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#define RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#include <gtk/gtk.h>
#include <librustyrig/audio.route.model.h>
#include <librustyui/gtk.patchbay.editor.h>

typedef struct {
   char *factory, *klass, *description, *plugin;
} rr_gtk_typed_factory_row_t;
static inline void rr_gtk_typed_factory_row_free(gpointer p) {
   rr_gtk_typed_factory_row_t *r=p;
   if(!r) return;
   g_free(r->factory);g_free(r->klass);
   g_free(r->description);g_free(r->plugin);g_free(r);
}
typedef struct {
   GPtrArray *rows;
   rr_audio_page_type_t type;
} rr_gtk_typed_factory_scan_t;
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
   g_ptr_array_add(scan->rows,r);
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
   if(type==RR_AUDIO_PAGE_GNURADIO) {
      GtkWidget *empty=gtk_menu_item_new_with_label(
         "GNU Radio block registry not connected");
      gtk_widget_set_sensitive(empty,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(root),empty);
      return 0;
   }
   if(!rows) return 0;
   g_ptr_array_sort(rows,rr_gtk_typed_factory_order);
   GHashTable *categories=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   for(guint i=0;i<rows->len;i++) {
      const rr_gtk_typed_factory_row_t *f=g_ptr_array_index(rows,i);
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
         g_strdup(type==RR_AUDIO_PAGE_LV2?"lv2":"gst"),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-factory",
         g_strdup(f->factory),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-typed-class",
         g_strdup(f->klass),g_free);
      gtk_widget_set_tooltip_text(item,f->description);
      g_signal_connect(item,"activate",activate,NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(group),item);
      g_free(path);
      g_strfreev(parts);
   }
   if(!rows->len) {
      GtkWidget *none=gtk_menu_item_new_with_label(
         "No installed factories discovered on this host");
      gtk_widget_set_sensitive(none,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(root),none);
   }
   guint count=rows->len;
   g_hash_table_unref(categories);
   return count;
}
static inline guint rr_gtk_typed_factory_menu(GtkWidget *menu,
   rr_audio_page_type_t type,GCallback activate) {
   if(!menu || type==RR_AUDIO_PAGE_ROUTING) return 0;
   rr_gtk_typed_factory_scan_t scan={
      .rows=g_ptr_array_new_with_free_func(rr_gtk_typed_factory_row_free),
      .type=type};
   if(type!=RR_AUDIO_PAGE_GNURADIO)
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
   const char *factory,const char *provider,double x,double y,
   char *error,size_t capacity) {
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

#endif
