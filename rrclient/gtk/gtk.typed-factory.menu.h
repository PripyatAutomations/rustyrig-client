// SPDX-License-Identifier: GPL-2.0-only
/* One registry-driven typed-page Add palette for Local and Remote editors.
 * Factories here are graph metadata, never permission to execute a worker. */
#ifndef RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#define RRCLIENT_GTK_TYPED_FACTORY_MENU_H
#include <gtk/gtk.h>
#include <math.h>
#include "gtk.mdi-dialog.h"
#include <librustyrig/audio.route.model.h>
#include <rrclient/ic.runtime.h>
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
   return rr_gtk_compound_install_pad_descriptors(graph,instance,serialized,requests);
}
static inline bool rr_gtk_typed_factory_collect(
   const rr_audio_gst_factory_info_t *f,void *user) {
   rr_gtk_typed_factory_scan_t *scan=user;
   if(!f || !f->factory || !*f->factory) return true;
   const bool lv2=!g_strcmp0(f->plugin,"lv2");
   /* Gst pages accept both normal elements and GStreamer-wrapped LV2
    * factories. Native LV2 pages accept LV2 only; GNU Radio uses its own
    * block registry. Keep the two Add categories visually separate. */
   if(scan->type==RR_AUDIO_PAGE_LV2 && !lv2) return true;
   if(scan->type!=RR_AUDIO_PAGE_LV2 &&
      scan->type!=RR_AUDIO_PAGE_GSTREAMER) return true;
   if(scan->rows->len>=4096) return false;
   rr_gtk_typed_factory_row_t *r=g_new0(rr_gtk_typed_factory_row_t,1);
   r->factory=g_strdup(f->factory);
   r->klass=g_strdup(f->klass);
   r->description=g_strdup(f->description);
   r->plugin=g_strdup(f->plugin);
   /* The registry can expose thousands of factories. Inspecting each pad
    * template while constructing Add blocks the GTK UI. The selected
    * factory's pads are discovered by rr_gtk_typed_page_factory_insert()
    * on actual insertion (local_registry=TRUE), never preloaded. */
   r->pads=NULL;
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
typedef struct {
   GPtrArray *rows;
   GCallback activate;
} rr_gtk_lv2_browser_t;
static inline void rr_gtk_lv2_browser_free(gpointer data) {
   rr_gtk_lv2_browser_t *b=data;
   g_ptr_array_unref(b->rows);
   g_free(b);
}
static inline gboolean rr_gtk_lv2_filter(GtkTreeModel *model, GtkTreeIter *iter, gpointer data) {
   const char *query=gtk_entry_get_text(GTK_ENTRY(data));
   gchar *name=NULL,*klass=NULL,*desc=NULL;
   gtk_tree_model_get(model,iter,0,&name,1,&klass,2,&desc,-1);
   char *all=g_strdup_printf("%s %s %s",name?name:"",klass?klass:"",desc?desc:"");
   char *hay=g_utf8_casefold(all,-1), *needle=g_utf8_casefold(query,-1);
   gboolean visible=strstr(hay,needle)!=NULL;
   g_free(name);g_free(klass);g_free(desc);g_free(all);g_free(hay);g_free(needle);
   return visible;
}
static inline void rr_gtk_lv2_search(GtkEditable *entry,gpointer data) {
   (void)entry;
   gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(data));
}
static inline void rr_gtk_lv2_selection(GtkTreeSelection *selection,gpointer data) {
   GtkWidget *details=data;
   GtkWidget *dialog=g_object_get_data(G_OBJECT(details),"rr-lv2-dialog");
   if(dialog)
      gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT,
         gtk_tree_selection_count_selected_rows(selection)>0);
   GtkTreeModel *model=NULL;
   GtkTreeIter iter;
   if(!gtk_tree_selection_get_selected(selection,&model,&iter)) {
      gtk_label_set_text(GTK_LABEL(details),"Select an effect to inspect its metadata.");
      return;
   }
   gchar *name=NULL,*klass=NULL,*desc=NULL;
   gtk_tree_model_get(model,&iter,0,&name,1,&klass,2,&desc,-1);
   char *s=g_strdup_printf("%s\nCategory: %s\n%s",name,klass,desc);
   gtk_label_set_text(GTK_LABEL(details),s);
   g_free(s);g_free(name);g_free(klass);g_free(desc);
}
static inline void rr_gtk_lv2_row_activated(GtkTreeView *view,
   GtkTreePath *path,GtkTreeViewColumn *column,gpointer data) {
   (void)path;(void)column;
   GtkWidget *dialog=data;
   GtkTreeSelection *selected=gtk_tree_view_get_selection(view);
   if(gtk_tree_selection_count_selected_rows(selected)>0)
      gtk_dialog_response(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT);
}
static inline void rr_gtk_lv2_browse(GtkMenuItem *item,gpointer data) {
   rr_gtk_lv2_browser_t *b=data;
   /* Hold the catalog across the nested MDI loop. */
   GPtrArray *rows=g_ptr_array_ref(b->rows);
   GCallback activate=b->activate;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Browse LV2 effects",NULL,
      GTK_DIALOG_MODAL,"_Cancel",GTK_RESPONSE_CANCEL,"_Add",GTK_RESPONSE_ACCEPT,NULL);
   /* Let the graph MDI overlay clamp to its viewport. Do not impose a
    * desktop-sized minimum on a small or fractionally scaled monitor. */
   gtk_window_set_default_size(GTK_WINDOW(dialog),540,400);
   gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT,FALSE);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *search=gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(search),"Search name, category or description");
   gtk_box_pack_start(GTK_BOX(area),search,FALSE,FALSE,6);
   GtkListStore *store=gtk_list_store_new(4,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_UINT);
   for(guint i=0;i<rows->len;i++) {
      const rr_gtk_typed_factory_row_t *r=g_ptr_array_index(rows,i);
      if(g_strcmp0(r->plugin,"lv2")) continue;
      GtkTreeIter iter;
      gtk_list_store_append(store,&iter);
      gtk_list_store_set(store,&iter,0,r->factory,1,r->klass,2,r->description,3,i,-1);
   }
   GtkTreeModel *filter=gtk_tree_model_filter_new(GTK_TREE_MODEL(store),NULL);
   gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(filter),rr_gtk_lv2_filter,search,NULL);
   g_signal_connect(search,"changed",G_CALLBACK(rr_gtk_lv2_search),filter);
   GtkWidget *view=gtk_tree_view_new_with_model(filter);
   const char *titles[]={"Effect","Category"};
   for(gint i=0;i<2;i++) {
      GtkCellRenderer *cell=gtk_cell_renderer_text_new();
      GtkTreeViewColumn *column=gtk_tree_view_column_new_with_attributes(titles[i],cell,"text",i,NULL);
      gtk_tree_view_column_set_resizable(column,TRUE);
      gtk_tree_view_append_column(GTK_TREE_VIEW(view),column);
   }
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll),320);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),160);
   gtk_container_add(GTK_CONTAINER(scroll),view);
   gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,0);
   GtkWidget *details=gtk_label_new("Select an effect to inspect its metadata.");
   gtk_label_set_xalign(GTK_LABEL(details),0.);
   gtk_label_set_line_wrap(GTK_LABEL(details),TRUE);
   gtk_label_set_max_width_chars(GTK_LABEL(details),56);
   gtk_box_pack_start(GTK_BOX(area),details,FALSE,FALSE,8);
   GtkTreeSelection *selection=gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
   g_object_set_data(G_OBJECT(details),"rr-lv2-dialog",dialog);
   g_signal_connect(selection,"changed",G_CALLBACK(rr_gtk_lv2_selection),details);
   g_signal_connect(view,"row-activated",G_CALLBACK(rr_gtk_lv2_row_activated),dialog);
   guint selected=G_MAXUINT;
   if(rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),GTK_WIDGET(item))==GTK_RESPONSE_ACCEPT) {
      GtkTreeIter iter;
      GtkTreeModel *model=NULL;
      if(gtk_tree_selection_get_selected(selection,&model,&iter)) {
         gtk_tree_model_get(model,&iter,3,&selected,-1);
      }
   }
   gtk_widget_destroy(dialog);
   g_object_unref(filter);
   g_object_unref(store);
   if(selected<rows->len) {
      const rr_gtk_typed_factory_row_t *r=g_ptr_array_index(rows,selected);
      GtkWidget *choice=gtk_menu_item_new();
      g_object_ref_sink(choice);
      g_object_set_data_full(G_OBJECT(choice),"rr-typed-provider",g_strdup("lv2"),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-typed-factory",g_strdup(r->factory),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-typed-class",g_strdup(r->klass),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-typed-pads",g_strdup(r->pads?r->pads:""),g_free);
      g_signal_connect(choice,"activate",activate,NULL);
      gtk_menu_item_activate(GTK_MENU_ITEM(choice));
      gtk_widget_destroy(choice);
      g_object_unref(choice);
   }
   g_ptr_array_unref(rows);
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
   if(type==RR_AUDIO_PAGE_LV2 || type==RR_AUDIO_PAGE_GSTREAMER) {
      guint lv2_count=0;
      for(guint i=0;i<rows->len;i++) {
         const rr_gtk_typed_factory_row_t *r=g_ptr_array_index(rows,i);
         if(!g_strcmp0(r->plugin,"lv2")) lv2_count++;
      }
      GtkWidget *lv2_menu=type==RR_AUDIO_PAGE_LV2?root:
         rr_gtk_graph_menu_category(menu,"LV2");
      GtkWidget *browse=gtk_menu_item_new_with_label(lv2_count?
         "Browse / Search Effects...":"No installed LV2 effects discovered");
      gtk_widget_set_sensitive(browse,lv2_count>0);
      rr_gtk_lv2_browser_t *b=g_new0(rr_gtk_lv2_browser_t,1);
      b->rows=g_ptr_array_ref(rows);
      b->activate=activate;
      g_object_set_data_full(G_OBJECT(browse),"rr-lv2-browser",b,rr_gtk_lv2_browser_free);
      g_signal_connect(browse,"activate",G_CALLBACK(rr_gtk_lv2_browse),b);
      gtk_menu_shell_append(GTK_MENU_SHELL(lv2_menu),browse);
      if(type==RR_AUDIO_PAGE_LV2) return lv2_count;
   }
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

/* Materialize the empty typed definition as soon as its graph page is
 * created. Without this, the otherwise empty page cannot draw its inside
 * IC Interface/SPARE block until an unrelated element is first inserted. */
static inline char *rr_gtk_typed_page_ensure(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!page || type==RR_AUDIO_PAGE_ROUTING) return NULL;
   rr_compound_catalog_t *cat=saved && *saved?
      rr_compound_catalog_parse(saved,error,capacity):
      rr_compound_catalog_new();
   if(!cat) return NULL;
   char id[RR_COMPOUND_NAME_MAX];
   g_snprintf(id,sizeof(id),"page.%u",page);
   const rr_compound_graph_t *existing=rr_compound_catalog_graph(cat,id);
   gboolean ok=TRUE;
   if(existing) ok=rr_compound_graph_page_type(existing)==
      (rr_compound_page_type_t)type;
   else {
      rr_compound_graph_t *new_page=rr_compound_graph_new();
      ok=new_page && rr_compound_graph_set_page_type(
         new_page,(rr_compound_page_type_t)type);
      if(ok) ok=rr_compound_catalog_publish(cat,id,1,
         new_page,error,capacity);
      if(!ok) rr_compound_graph_free(new_page);
   }
   if(!ok && error && capacity && !*error)
      g_strlcpy(error,"IC page type conflicts with its saved graph",capacity);
   char *text=ok?rr_compound_catalog_format(cat):NULL;
   rr_compound_catalog_free(cat);
   return text;
}
/* The typed graph page IS the IC editor. Exposing an existing native
 * pin publishes a stable external interface binding in this definition.
 * There is no separate workbench, implicit cable or worker activation. */
static inline char *rr_gtk_typed_page_expose_pin(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   const char *node,const char *port,bool output,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!saved || !*saved || !page || !node || !*node ||
      !port || !*port || type==RR_AUDIO_PAGE_ROUTING) return NULL;
   rr_compound_catalog_t *catalog=
      rr_compound_catalog_parse(saved,error,capacity);
   if(!catalog) return NULL;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *old=
      rr_compound_catalog_graph(catalog,definition);
   if(!old || rr_compound_graph_page_type(old)!=(rr_compound_page_type_t)type) {
      if(error && capacity) g_strlcpy(error,"Typed page definition unavailable",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   rr_compound_graph_t *draft=rr_compound_graph_clone(old);
   if (!draft) {
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   bool added=false;
   for(unsigned n=0;n<100 && !added;n++) {
      char external[RR_COMPOUND_NAME_MAX];
      /* Stable, readable port name; suffix only when names collide. */
      if(n) g_snprintf(external,sizeof(external),"%s_%s_%u",node,port,n);
      else g_snprintf(external,sizeof(external),"%s_%s",node,port);
      bool used=false;
      for(size_t i=0;i<rr_compound_graph_interface_count(draft);i++) {
         rr_compound_interface_view_t pin={0};
         if(rr_compound_graph_interface_at(draft,i,&pin) &&
            !strcmp(pin.id,external)) {
               used=true;
               break;
            }
      }
      if(!used) added=rr_compound_graph_expose(
         draft,catalog,external,output,node,port);
      if(!used && !added) break; /* Invalid pin/type, not a collision. */
   }
   if(added) added=rr_compound_catalog_publish(
      catalog,definition,rr_compound_catalog_revision(catalog,definition)+1,
      draft,error,capacity);
   if(!added) {
      rr_compound_graph_free(draft);
      if(error && capacity && !*error)
         g_strlcpy(error,"Unable to expose internal pin",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   char *updated=rr_compound_catalog_format(catalog);
   rr_compound_catalog_free(catalog);
   return updated;
}
/* Build Add > Interface from the actual page, not installed plugins:
 * each entry binds a selected internal pad to the public A/B connector. */
static inline guint rr_gtk_typed_page_interface_menu(
   GtkWidget *menu,const char *saved,unsigned page,
   rr_audio_page_type_t type,GCallback activate) {
   if(!menu || !activate || !saved || !*saved ||
      !page || type==RR_AUDIO_PAGE_ROUTING) return 0;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return 0;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *graph=
      rr_compound_catalog_graph(catalog,definition);
   if(!graph || rr_compound_graph_page_type(graph)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);
      return 0;
   }
   GtkWidget *interface=rr_gtk_graph_menu_category(menu,"Interface");
   GtkWidget *inputs=rr_gtk_graph_menu_category(interface,"Expose Input");
   GtkWidget *outputs=rr_gtk_graph_menu_category(interface,"Expose Output");
   GHashTable *groups[2]={
      g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL),
      g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL)};
   guint count[2]={0};
   for(size_t i=0;i<rr_compound_graph_port_count(graph);i++) {
      rr_compound_port_view_t pin={0};
      if(!rr_compound_graph_port_at(graph,i,&pin) ||
         !pin.node_id || !pin.port_id) continue;
      gboolean existing=FALSE;
      for(size_t k=0;k<rr_compound_graph_binding_count(graph);k++) {
         rr_compound_binding_view_t bound={0};
         if(rr_compound_graph_binding_at(graph,k,&bound) &&
            bound.output==pin.output &&
            !strcmp(bound.node_id,pin.node_id) &&
            !strcmp(bound.port_id,pin.port_id)) {
               existing=TRUE;
               break;
            }
      }
      if(existing) continue;
      const unsigned side=pin.output?1:0;
      GtkWidget *group=g_hash_table_lookup(groups[side],pin.node_id);
      if(!group) {
         group=rr_gtk_graph_menu_category(side?outputs:inputs,pin.node_id);
         g_hash_table_insert(groups[side],g_strdup(pin.node_id),group);
      }
      GtkWidget *item=gtk_menu_item_new_with_label(pin.port_id);
      g_object_set_data_full(G_OBJECT(item),"rr-ic-expose-node",
         g_strdup(pin.node_id),g_free);
      g_object_set_data_full(G_OBJECT(item),"rr-ic-expose-port",
         g_strdup(pin.port_id),g_free);
      g_object_set_data(G_OBJECT(item),"rr-ic-expose-output",
         GUINT_TO_POINTER(pin.output));
      g_signal_connect(item,"activate",activate,NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(group),item);
      count[side]++;
   }
   for(unsigned side=0;side<2;side++) {
      if(count[side]) continue;
      GtkWidget *empty=gtk_menu_item_new_with_label(
         "No unexposed internal pins");
      gtk_widget_set_sensitive(empty,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(side?outputs:inputs),empty);
   }
   g_hash_table_unref(groups[0]);
   g_hash_table_unref(groups[1]);
   rr_compound_catalog_free(catalog);
   return count[0]+count[1];
}
/* Hit-testing the two *inside-only* SPAREs uses the exact geometry of
 * rr_gtk_compound_layout_ports(): 49 + 23 per side. A SPARE click opens
 * the pin exposure palette; it is never an executable graph socket. */
static inline gboolean rr_gtk_typed_page_spare_hit(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   double x,double y,gboolean *public_output) {
   if(!saved || !*saved || !page || type==RR_AUDIO_PAGE_ROUTING)
      return FALSE;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return FALSE;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,definition);
   if(!graph || rr_compound_graph_page_type(graph)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);return FALSE;
   }
   const double face_x=20.;
   guint left=0,right=0;
   for(size_t i=0;i<rr_compound_graph_interface_count(graph);i++) {
      rr_compound_interface_view_t pin={0};
      if(!rr_compound_graph_interface_at(graph,i,&pin)) continue;
      if(left+right>=62) break; /* Preserve the two SPARE slots. */
      if(pin.output) left++;else right++;
   }
   const double left_y=80.+49.+23.*left;
   const double right_y=80.+49.+23.*right;
   const gboolean hit_left=hypot(x-face_x,y-left_y)<=14.;
   const gboolean hit_right=hypot(x-(face_x+RR_GTK_GRAPH_NODE_W),
                                    y-right_y)<=14.;
   rr_compound_catalog_free(catalog);
   if(!hit_left && !hit_right) return FALSE;
   if(public_output) *public_output=hit_left;
   return TRUE;
}
static inline gboolean rr_gtk_typed_page_spare_popup(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   gboolean public_output,GCallback activate,GdkEventButton *event) {
   if(!saved || !*saved || !page || !activate ||
      type==RR_AUDIO_PAGE_ROUTING) return FALSE;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return FALSE;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,definition);
   if(!g || rr_compound_graph_page_type(g)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);return FALSE;
   }
   GtkWidget *menu=gtk_menu_new();
   GHashTable *group=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   guint choices=0;
   for(size_t i=0;i<rr_compound_graph_port_count(g);i++) {
      rr_compound_port_view_t pin={0};
      if(!rr_compound_graph_port_at(g,i,&pin) ||
         pin.output!=public_output || !pin.node_id || !pin.port_id) continue;
      gboolean already_exposed=FALSE;
      for(size_t b=0;b<rr_compound_graph_binding_count(g);b++) {
         rr_compound_binding_view_t bind={0};
         if(rr_compound_graph_binding_at(g,b,&bind) &&
            bind.output==pin.output && !strcmp(bind.node_id,pin.node_id) &&
            !strcmp(bind.port_id,pin.port_id)) {
            already_exposed=TRUE;break;
         }
      }
      if(already_exposed) continue;
      GtkWidget *section=g_hash_table_lookup(group,pin.node_id);
      if(!section) {
         section=rr_gtk_graph_menu_category(menu,pin.node_id);
         g_hash_table_insert(group,g_strdup(pin.node_id),section);
      }
      GtkWidget *choice=gtk_menu_item_new_with_label(pin.port_id);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-expose-node",
         g_strdup(pin.node_id),g_free);
      g_object_set_data_full(G_OBJECT(choice),"rr-ic-expose-port",
         g_strdup(pin.port_id),g_free);
      g_object_set_data(G_OBJECT(choice),"rr-ic-expose-output",
         GUINT_TO_POINTER(public_output));
      g_signal_connect(choice,"activate",activate,NULL);
      gtk_menu_shell_append(GTK_MENU_SHELL(section),choice);
      choices++;
   }
   if(!choices) {
      GtkWidget *none=gtk_menu_item_new_with_label(
         "No unexposed compatible internal pins");
      gtk_widget_set_sensitive(none,FALSE);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),none);
   }
   g_hash_table_unref(group);
   rr_compound_catalog_free(catalog);
   g_signal_connect_swapped(menu,"selection-done",
      G_CALLBACK(gtk_widget_destroy),menu);
   gtk_widget_show_all(menu);
   gtk_menu_popup_at_pointer(GTK_MENU(menu),(GdkEvent *)event);
   return TRUE;
}
/* Internal connections stay on the typed page; the outer IC sees only
 * the pins explicitly exposed above. A failed validation never changes the
 * saved graph, and a successful edit doesn't start a subprocess. */
typedef struct {
   char src[RR_COMPOUND_NAME_MAX],out[RR_COMPOUND_NAME_MAX];
   char dst[RR_COMPOUND_NAME_MAX],in[RR_COMPOUND_NAME_MAX];
} rr_gtk_typed_wire_choice_t;
static inline char *rr_gtk_typed_page_connect(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   const rr_gtk_typed_wire_choice_t *wire,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!saved || !*saved || !page || !wire ||
      type==RR_AUDIO_PAGE_ROUTING) return NULL;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(
      saved,error,capacity);
   if(!catalog) return NULL;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *old=rr_compound_catalog_graph(catalog,definition);
   if(!old || rr_compound_graph_page_type(old)!=(rr_compound_page_type_t)type) {
      if(error && capacity) g_strlcpy(error,"Typed page definition unavailable",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   rr_compound_graph_t *draft=rr_compound_graph_clone(old);
   if (!draft) {
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   gboolean ok=rr_compound_graph_connect(draft,catalog,
      wire->src,wire->out,wire->dst,wire->in);
   if(ok) ok=rr_compound_catalog_publish(catalog,definition,
      rr_compound_catalog_revision(catalog,definition)+1,
      draft,error,capacity);
   if(!ok) {
      rr_compound_graph_free(draft);
      if(error && capacity && !*error) g_strlcpy(error,
         "Invalid, duplicate or incompatible internal connection",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   char *updated=rr_compound_catalog_format(catalog);
   rr_compound_catalog_free(catalog);
   return updated;
}
/* A compact, graph-scoped connection picker replaces the old independent
 * modal schematic editor. The dropdowns contain ONLY actual pins on the
 * selected typed page. Canvas pin dragging can later use the same model. */
static inline gboolean rr_gtk_typed_page_wire_choose(
   GtkWidget *canvas,const char *saved,unsigned page,
   rr_audio_page_type_t type,rr_gtk_typed_wire_choice_t *choice) {
   if(!saved || !choice || type==RR_AUDIO_PAGE_ROUTING) return FALSE;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return FALSE;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,definition);
   if(!graph || rr_compound_graph_page_type(graph)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);
      return FALSE;
   }
   GtkWidget *top=canvas?gtk_widget_get_toplevel(canvas):NULL;
   GtkWindow *owner=GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "Connect internal graph pins",owner,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Connect",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *label=gtk_label_new(
      "Connect two existing pins on this page. No outside IC pin or audio path is created.");
   gtk_label_set_line_wrap(GTK_LABEL(label),TRUE);
   GtkWidget *sources=gtk_combo_box_text_new();
   GtkWidget *targets=gtk_combo_box_text_new();
   guint ins=0,outs=0;
   for(size_t i=0;i<rr_compound_graph_port_count(graph);i++) {
      rr_compound_port_view_t pin={0};
      if(!rr_compound_graph_port_at(graph,i,&pin) ||
         !pin.node_id || !pin.port_id) continue;
      GtkComboBoxText *target=GTK_COMBO_BOX_TEXT(
         pin.output?sources:targets);
      char *value=g_strdup_printf("%s|%s",pin.node_id,pin.port_id);
      char *display=g_strdup_printf("%s : %s",pin.node_id,pin.port_id);
      gtk_combo_box_text_append(target,value,display);
      if(pin.output) outs++;else ins++;
      g_free(display);
      g_free(value);
   }
   if(outs) gtk_combo_box_set_active(GTK_COMBO_BOX(sources),0);
   if(ins) gtk_combo_box_set_active(GTK_COMBO_BOX(targets),0);
   gtk_widget_set_sensitive(gtk_dialog_get_widget_for_response(
      GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT),outs && ins);
   gtk_box_pack_start(GTK_BOX(box),label,FALSE,FALSE,5);
   gtk_box_pack_start(GTK_BOX(box),gtk_label_new("Source output"),FALSE,FALSE,3);
   gtk_box_pack_start(GTK_BOX(box),sources,FALSE,FALSE,3);
   gtk_box_pack_start(GTK_BOX(box),gtk_label_new("Destination input"),FALSE,FALSE,3);
   gtk_box_pack_start(GTK_BOX(box),targets,FALSE,FALSE,3);
   gtk_widget_show_all(box);
   const gboolean accepted=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),canvas)
      ==GTK_RESPONSE_ACCEPT;
   const char *src=accepted?gtk_combo_box_get_active_id(GTK_COMBO_BOX(sources)):NULL;
   const char *dst=accepted?gtk_combo_box_get_active_id(GTK_COMBO_BOX(targets)):NULL;
   gboolean valid=FALSE;
   if(src && dst) {
      const char *sp=strchr(src,'|'),*dp=strchr(dst,'|');
      if(sp && dp && sp>src && dp>dst &&
         (size_t)(sp-src)<sizeof(choice->src) &&
         (size_t)(dp-dst)<sizeof(choice->dst) &&
         strlen(sp+1)<sizeof(choice->out) &&
         strlen(dp+1)<sizeof(choice->in)) {
         memcpy(choice->src,src,sp-src);choice->src[sp-src]=0;
         memcpy(choice->dst,dst,dp-dst);choice->dst[dp-dst]=0;
         g_strlcpy(choice->out,sp+1,sizeof(choice->out));
         g_strlcpy(choice->in,dp+1,sizeof(choice->in));
         valid=TRUE;
      }
   }
   gtk_widget_destroy(dialog);
   rr_compound_catalog_free(catalog);
   return valid;
}
/* Local Routing stages each IC under its own instance ID in the same
 * portable compound catalog. The parent is metadata-only until the local
 * executor explicitly binds its public pins to the live PCM graph. */
static inline char *rr_gtk_typed_local_ic_place(
   const char *saved,unsigned page,const char *definition,double x,double y,
   char *instance,size_t instance_size,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!saved || !*saved || !page || !definition || !*definition) return NULL;
   char root_name[RR_COMPOUND_NAME_MAX];
   g_snprintf(root_name,sizeof(root_name),"page.%u",page);
   if(!strcmp(definition,root_name)) return NULL;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,error,capacity);
   if(!catalog) return NULL;
   const rr_compound_graph_t *child=rr_compound_catalog_graph(catalog,definition);
   if(!child) {
      if(error && capacity) g_strlcpy(error,
         "Choose a published IC page or definition",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   const rr_compound_graph_t *root=
      rr_compound_catalog_graph(catalog,root_name);
   rr_compound_graph_t *draft=root?rr_compound_graph_clone(root):
      rr_compound_graph_new();
   if (!draft) {
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   bool added=false;
   char id[RR_COMPOUND_NAME_MAX]={0};
   for(unsigned serial=1;serial<10000;serial++) {
      g_snprintf(id,sizeof(id),"ic_%u",serial);
      if(!rr_compound_graph_add_instance(draft,id,definition)) continue;
      added=rr_compound_graph_set_position(draft,id,MAX(0.,x),MAX(0.,y));
      break;
   }
   if(added) added=rr_compound_catalog_publish(catalog,
      root_name,
      rr_compound_catalog_revision(catalog,root_name)+1,
      draft,error,capacity);
   if(!added) {
      rr_compound_graph_free(draft);
      if(error && capacity && !*error)
         g_strlcpy(error,"Cannot stage an independent IC instance",capacity);
      rr_compound_catalog_free(catalog);
      return NULL;
   }
   if(instance && instance_size) g_strlcpy(instance,id,instance_size);
   char *result=rr_compound_catalog_format(catalog);
   rr_compound_catalog_free(catalog);
   return result;
}
/* Release-beta native patch adapter. Root graph wires remain the sole
 * authority: selecting a menu action changes a visible typed cable,
 * never installs a parallel microphone/speaker route. */
static inline gboolean rr_gtk_typed_ic_reaches(
   const rr_compound_graph_t *root,const char *start,const char *goal);
static inline char *rr_gtk_typed_local_ic_pcm_patch(
   const char *saved,unsigned page,const char *instance,const char *ic_pin,
   bool output,const char *native,const char *native_pin,unsigned native_rate,
   bool connect,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!saved || !*saved || !page || !instance || !ic_pin || !*ic_pin ||
      !native || !*native || !native_pin || !*native_pin) return NULL;
   rr_compound_catalog_t *cat=rr_compound_catalog_parse(saved,error,capacity);
   if(!cat) return NULL;
   char root_name[RR_COMPOUND_NAME_MAX];
   g_snprintf(root_name,sizeof(root_name),"page.%u",page);
   const rr_compound_graph_t *old=rr_compound_catalog_graph(cat,root_name);
   rr_compound_graph_t *root=old?rr_compound_graph_clone(old):NULL;
   const rr_compound_graph_t *definition=NULL;
   for(size_t i=0;old && i<rr_compound_graph_node_count(old);i++) {
      rr_compound_node_view_t node={0};
      if(rr_compound_graph_node_at(old,i,&node) && node.compound &&
         !strcmp(instance,node.instance_id)) {
         definition=rr_compound_catalog_graph(cat,node.definition_id);
         break;
      }
   }
   rr_compound_interface_view_t match={0};
   unsigned found=0;
   for(size_t i=0;definition &&
       i<rr_compound_graph_interface_count(definition);i++) {
      rr_compound_interface_view_t pin={0};
      if(rr_compound_graph_interface_at(definition,i,&pin) &&
         pin.output==output && pin.signal_type==3u &&
         pin.id && !strcmp(pin.id,ic_pin)) {
         match=pin;
         found++;
      }
   }
   if(!root || found!=1 ||
      (match.rate_hz!=0 && match.rate_hz!=16000 &&
       match.rate_hz!=44100 && match.rate_hz!=48000)) {
      if(error && capacity)
         g_strlcpy(error,"Selected IC pin must be mono PCM at 16/44.1/48 kHz",capacity);
      rr_compound_graph_free(root);
      rr_compound_catalog_free(cat);
      return NULL;
   }
   /* A standard unconstrained Gst pad uses the worker compiler's
    * 16 kHz default; no hidden conversion is introduced. */
   const unsigned rate=match.rate_hz?match.rate_hz:16000u;
   /* The public pin and the real native socket must agree on PCM clock;
    * the adapter does not silently downsample HQ or combine stereo. */
   if(rate!=native_rate ||
      (output?strcmp(native_pin,"pcm"):
       (strcmp(native_pin,"pcm") && strcmp(native_pin,"pcm.L") &&
        strcmp(native_pin,"pcm.R")))) {
      if(error && capacity)
         g_strlcpy(error,"IC/native PCM format or selected channel mismatch",capacity);
      rr_compound_graph_free(root);
      rr_compound_catalog_free(cat);
      return NULL;
   }
   const char *source=output?instance:native;
   const char *source_port=output?match.id:native_pin;
   const char *sink=output?native:instance;
   const char *sink_port=output?native_pin:match.id;
   bool ok=false;
   if(connect) {
      gboolean native_exists=FALSE,port_exists=FALSE;
      for(size_t i=0;i<rr_compound_graph_node_count(root);i++) {
         rr_compound_node_view_t node={0};
         if(rr_compound_graph_node_at(root,i,&node) &&
            !strcmp(node.instance_id,native) && !node.compound)
            native_exists=TRUE;
      }
      if(!native_exists)
         native_exists=rr_compound_graph_add_native(root,native,
                                                     "rr-core:pcm","rr-core");
      for(size_t i=0;native_exists && i<rr_compound_graph_port_count(root);i++) {
         rr_compound_port_view_t pin={0};
         if(rr_compound_graph_port_at(root,i,&pin) &&
            !strcmp(pin.node_id,native) && !strcmp(pin.port_id,native_pin) &&
            pin.output==!output && pin.signal_type==3u &&
            pin.rate_hz==rate)
            port_exists=TRUE;
      }
      if(native_exists && (!port_exists ?
         rr_compound_graph_add_port(root,native,native_pin,3u,
                                    rate,!output,false):TRUE) &&
         !rr_gtk_typed_ic_reaches(root,sink,source))
         ok=rr_compound_graph_connect(root,cat,source,source_port,sink,sink_port);
   } else
      ok=rr_compound_graph_disconnect(root,source,source_port,sink,sink_port);
   if(ok) ok=rr_compound_catalog_publish(cat,root_name,
        rr_compound_catalog_revision(cat,root_name)+1,
        root,error,capacity);
   if(!ok) {
      rr_compound_graph_free(root);
      if(error && capacity && !*error)
         g_strlcpy(error,connect?"PCM cable could not be staged":"PCM cable was not present",capacity);
      rr_compound_catalog_free(cat);
      return NULL;
   }
   char *result=rr_compound_catalog_format(cat);
   rr_compound_catalog_free(cat);
   return result;
}
/* The same root-graph connection API works for any compatible public
 * PCM pins on two placed ICs. This rejects zero-delay feedback before
 * committing the edited graph (the worker fanout has no delay buffer). */
static inline gboolean rr_gtk_typed_ic_reaches(
   const rr_compound_graph_t *root,const char *start,const char *goal) {
   char seen[128][RR_COMPOUND_NAME_MAX]={{0}};
   guint used=0;
   if(!root || !start || !goal) return FALSE;
   g_strlcpy(seen[used++],start,sizeof(seen[0]));
   for(guint i=0;i<used;i++) {
      if(!strcmp(seen[i],goal)) return TRUE;
      for(size_t j=0;j<rr_compound_graph_wire_count(root);j++) {
         rr_compound_wire_view_t wire={0};
         if(!rr_compound_graph_wire_at(root,j,&wire) ||
            strcmp(wire.source,seen[i])) continue;
         gboolean known=FALSE;
         for(guint k=0;k<used;k++)
            if (!strcmp(seen[k],wire.target)) {
               known=TRUE;
               break;
            }
         if(!known && used<G_N_ELEMENTS(seen))
            g_strlcpy(seen[used++],wire.target,sizeof(seen[0]));
      }
   }
   return FALSE;
}
static inline char *rr_gtk_typed_local_ic_link_patch(
   const char *saved,unsigned page,const char *source,const char *source_pin,
   const char *target,const char *target_pin,gboolean connect,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!saved || !source || !source_pin || !target || !target_pin ||
      !page || !strcmp(source,target)) return NULL;
   rr_compound_catalog_t *cat=rr_compound_catalog_parse(saved,error,capacity);
   if(!cat) return NULL;
   char page_id[RR_COMPOUND_NAME_MAX];
   g_snprintf(page_id,sizeof(page_id),"page.%u",page);
   const rr_compound_graph_t *original=rr_compound_catalog_graph(cat,page_id);
   rr_compound_graph_t *root=original?rr_compound_graph_clone(original):NULL;
   if (!root) {
      rr_compound_catalog_free(cat);
      return NULL;
   }
   const gboolean cycle=connect && rr_gtk_typed_ic_reaches(root,target,source);
   gboolean ok=!cycle && (connect ?
      rr_compound_graph_connect(root,cat,source,source_pin,target,target_pin) :
      rr_compound_graph_disconnect(root,source,source_pin,target,target_pin));
   if(ok) ok=rr_compound_catalog_publish(cat,page_id,
      rr_compound_catalog_revision(cat,page_id)+1,root,error,capacity);
   if(!ok) {
      if(error && capacity && !*error)
         g_strlcpy(error,cycle?"IC feedback requires an explicit delay block":
           "Incompatible, duplicate or missing public PCM cable",capacity);
      rr_compound_graph_free(root);
      rr_compound_catalog_free(cat);
      return NULL;
   }
   char *result=rr_compound_catalog_format(cat);
   rr_compound_catalog_free(cat);
   return result;
}
typedef gboolean (*rr_gtk_local_ic_native_pin_fn)(const char *id,
   gboolean output,double *x,double *y);
static inline void rr_gtk_typed_local_ic_draw(
   cairo_t *cr,const char *saved,unsigned page,
   rr_gtk_local_ic_native_pin_fn native_pin) {
   if(!cr || !saved || !*saved || !page) return;
   char root_name[RR_COMPOUND_NAME_MAX];
   g_snprintf(root_name,sizeof(root_name),"page.%u",page);
   rr_compound_catalog_t *cat=rr_compound_catalog_parse(saved,NULL,0);
   if(!cat) return;
   const rr_compound_graph_t *root=
      rr_compound_catalog_graph(cat,root_name);
   if(root && rr_compound_graph_page_type(root)!=RR_COMPOUND_PAGE_GRAPH)
      root=NULL;
   const guint count=root?
      MIN((guint)rr_compound_graph_node_count(root),256u):0;
   if (!count) {
      rr_compound_catalog_free(cat);
      return;
   }
   rr_gtk_graph_node_t *nodes=g_new0(rr_gtk_graph_node_t,count);
   rr_gtk_graph_port_t *ports=g_new0(rr_gtk_graph_port_t,count*32u);
   const char **instance_ids=g_new0(const char *,count);
   guint drawn=0;
   for(guint i=0;i<count;i++) {
      rr_compound_node_view_t instance={0};
      if(!rr_compound_graph_node_at(root,i,&instance) || !instance.compound)
         continue;
      const rr_compound_graph_t *child=rr_compound_catalog_graph(cat,
         instance.definition_id);
      if(!child) continue;
      rr_gtk_graph_node_t *face=&nodes[drawn];
      instance_ids[drawn]=instance.instance_id;
      rr_gtk_graph_port_t *pins=&ports[drawn*32u];
      *face=(rr_gtk_graph_node_t){
         .x=instance.x,.y=instance.y,
         .title=instance.label && *instance.label?instance.label:instance.definition_id,
         .subtitle=rrclient_ic_runtime_ready(instance.instance_id,page) ?
            "GStreamer IC READY - public PCM pins" :
            "IC OFFLINE / STARTING - saved pins inactive",
         .shape=RR_GTK_GRAPH_SHAPE_UTILITY,
         .compound_symbol=TRUE,
         .runtime_led=rrclient_ic_runtime_ready(instance.instance_id,page)?1:4,
         .ports=pins};
      guint ins=0,outs=0;
      for(size_t k=0;k<rr_compound_graph_interface_count(child) &&
                      face->port_count<32;k++) {
         rr_compound_interface_view_t port={0};
         if(!rr_compound_graph_interface_at(child,k,&port)) continue;
         pins[face->port_count++]=(rr_gtk_graph_port_t){
            .name=port.id,
            .signal=rr_gtk_compound_signal(port.signal_type),
            .output=port.output,
            .disabled=!rrclient_ic_runtime_ready(instance.instance_id,page),
            .x=port.output?RR_GTK_GRAPH_NODE_W:0.,
            .y=65.+30.*(port.output?outs++:ins++)};
      }
      rr_gtk_graph_ports_space_evenly(pins,face->port_count,82.,48.);
      drawn++;
   }
   /* Draw the same persistent graph cables the local executor consumes.
    * Native endpoints use the already rendered physical source/sink sockets,
    * not extra duplicated device blocks or hidden PCM paths. */
   for(size_t i=0;root && i<rr_compound_graph_wire_count(root);i++) {
      rr_compound_wire_view_t wire={0};
      if(!rr_compound_graph_wire_at(root,i,&wire)) continue;
      double sx=0.,sy=0.,dx=0.,dy=0.;
      gboolean src=FALSE,dst=FALSE;
      for(guint j=0;j<drawn;j++) {
         if(!strcmp(instance_ids[j],wire.source))
            for(guint k=0;k<nodes[j].port_count;k++) {
               const rr_gtk_graph_port_t *pin=&nodes[j].ports[k];
               if(pin->output && pin->name &&
                  !strcmp(pin->name,wire.output)) {
                  sx=nodes[j].x+pin->x;sy=nodes[j].y+pin->y;src=TRUE;
               }
            }
         if(!strcmp(instance_ids[j],wire.target))
            for(guint k=0;k<nodes[j].port_count;k++) {
               const rr_gtk_graph_port_t *pin=&nodes[j].ports[k];
               if(!pin->output && pin->name &&
                  !strcmp(pin->name,wire.input)) {
                  dx=nodes[j].x+pin->x;dy=nodes[j].y+pin->y;dst=TRUE;
               }
            }
      }
      if(!src && native_pin) src=native_pin(wire.source,TRUE,&sx,&sy);
      if(!dst && native_pin) dst=native_pin(wire.target,FALSE,&dx,&dy);
      if(!src || !dst) continue;
      cairo_save(cr);
      cairo_set_source_rgb(cr,.16,.76,.87);
      cairo_set_line_width(cr,2.2);
      double dashed[]={5.,4.};
      cairo_set_dash(cr,dashed,2,0);
      cairo_move_to(cr,sx,sy);
      cairo_curve_to(cr,sx+MAX(24.,fabs(dx-sx)*.3),sy,
                       dx-MAX(24.,fabs(dx-sx)*.3),dy,dx,dy);
      cairo_stroke(cr);
      cairo_restore(cr);
   }
   if(drawn) rr_gtk_graph_draw_foreground(cr,nodes,drawn,NULL,0);
   g_free(instance_ids);
   g_free(nodes);
   g_free(ports);
   rr_compound_catalog_free(cat);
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
      (type==RR_AUDIO_PAGE_GSTREAMER &&
       strcmp(provider,"gst") && strcmp(provider,"lv2")) ||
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
   if (!graph) {
      rr_compound_catalog_free(catalog);
      return NULL;
   }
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
         rr_compound_graph_set_position(graph,instance,MAX(300.,x),MAX(0.,y));
      /* The row comes from either the selected server or the local
       * plugin registry. Never substitute local plugin pads on Remote. */
      if(ok && (type==RR_AUDIO_PAGE_GSTREAMER ||
                type==RR_AUDIO_PAGE_LV2 ||
                type==RR_AUDIO_PAGE_GNURADIO)) {
         char *discovered=local_registry &&
            (type==RR_AUDIO_PAGE_GSTREAMER || type==RR_AUDIO_PAGE_LV2) &&
            (!pads || !*pads)?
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


/* Typed-page coordinates are absolute, shared by rendering, selection and
 * motion. Never rebase positions from the leftmost element while dragging. */
static inline gboolean rr_gtk_typed_page_block_hit(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   double x,double y,char *id,size_t id_capacity,
   double *origin_x,double *origin_y) {
   if(!saved || !*saved || !page || type==RR_AUDIO_PAGE_ROUTING) return FALSE;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return FALSE;
   char name[RR_COMPOUND_NAME_MAX];
   g_snprintf(name,sizeof(name),"page.%u",page);
   const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,name);
   gboolean found=FALSE;
   if(graph && rr_compound_graph_page_type(graph)==(rr_compound_page_type_t)type) {
      for(size_t i=rr_compound_graph_node_count(graph);i>0;i--) {
         rr_compound_node_view_t node={0};
         if(!rr_compound_graph_node_at(graph,i-1,&node) ||
            !node.instance_id) continue;
         guint inputs=0,outputs=0;
         for(size_t p=0;p<rr_compound_graph_port_count(graph);p++) {
            rr_compound_port_view_t port={0};
            if(!rr_compound_graph_port_at(graph,p,&port) ||
               strcmp(port.node_id,node.instance_id)) continue;
            if(port.output) outputs++; else inputs++;
         }
         const double nx=node.x,ny=node.y;
         /* Match ordinary faceplate body while excluding socket margins. */
         const double height=MAX(80.,60.+23.*MAX(inputs,outputs));
         if(x<nx+12. || x>nx+RR_GTK_GRAPH_NODE_W-12. ||
            y<ny+8. || y>ny+height) continue;
         if(id && id_capacity) g_strlcpy(id,node.instance_id,id_capacity);
         if(origin_x) *origin_x=node.x;
         if(origin_y) *origin_y=node.y;
         found=TRUE;
         break;
      }
   }
   rr_compound_catalog_free(catalog);
   return found;
}
/* Mutate a typed page's block position only. The original stays untouched
 * on failure, and remote owners still have to stage / Apply the result. */
static inline char *rr_gtk_typed_page_block_position(
   const char *saved,unsigned page,rr_audio_page_type_t type,
   const char *instance,double x,double y,
   char *reason,size_t capacity) {
   if(reason && capacity) *reason=0;
   if(!saved || !*saved || !page || !instance || !*instance ||
      !isfinite(x) || !isfinite(y) || type==RR_AUDIO_PAGE_ROUTING)
      return NULL;
   rr_compound_catalog_t *cat=rr_compound_catalog_parse(saved,reason,capacity);
   if(!cat) return NULL;
   char name[RR_COMPOUND_NAME_MAX];
   g_snprintf(name,sizeof(name),"page.%u",page);
   const rr_compound_graph_t *original=rr_compound_catalog_graph(cat,name);
   rr_compound_graph_t *draft=original?rr_compound_graph_clone(original):NULL;
   gboolean ok=draft &&
      rr_compound_graph_page_type(draft)==(rr_compound_page_type_t)type;
   gboolean exists=FALSE;
   for(size_t i=0;ok && i<rr_compound_graph_node_count(draft);i++) {
      rr_compound_node_view_t node={0};
      if(rr_compound_graph_node_at(draft,i,&node) &&
         !strcmp(node.instance_id,instance)) {exists=TRUE;break;}
   }
   ok=ok && exists && rr_compound_graph_set_position(draft,instance,
      MAX(0.,x),MAX(0.,y));
   if(ok) ok=rr_compound_catalog_publish(cat,name,
      rr_compound_catalog_revision(cat,name)+1,draft,reason,capacity);
   if(!ok) {
      rr_compound_graph_free(draft);
      rr_compound_catalog_free(cat);
      return NULL;
   }
   char *updated=rr_compound_catalog_format(cat);
   rr_compound_catalog_free(cat);
   return updated;
}
/* Resolve and draw a named, typed wire between native element pins and
 * the ONE trunk-like IC Interface block. Both logical glue endpoints land
 * on that same visual block; its public pins are inverted for the inside
 * schematic. No SPARE endpoint or implicit connection is created. */
static inline gboolean rr_gtk_typed_page_wire(rr_gtk_graph_node_t *nodes,
   const rr_compound_node_view_t *identity,guint count,
   const char *src,const char *out,const char *dst,const char *in,
   rr_gtk_graph_edge_t *edge) {
   gint from=!strcmp(src,"@IC_INPUT")?0:-1;
   gint to=!strcmp(dst,"@IC_OUTPUT")?0:-1;
   for(guint n=0;n<count;n++) {
      if(!strcmp(identity[n].instance_id,src)) from=(gint)n+1;
      if(!strcmp(identity[n].instance_id,dst)) to=(gint)n+1;
   }
   if(from<0 || to<0) return FALSE;
   gint src_pin=-1,dst_pin=-1;
   for(guint p=0;p<nodes[from].port_count;p++)
      if(nodes[from].ports[p].output && nodes[from].ports[p].name &&
         !strcmp(nodes[from].ports[p].name,out)) src_pin=(gint)p;
   for(guint p=0;p<nodes[to].port_count;p++)
      if(!nodes[to].ports[p].output && nodes[to].ports[p].name &&
         !strcmp(nodes[to].ports[p].name,in)) dst_pin=(gint)p;
   if(src_pin<0 || dst_pin<0) return FALSE;
   *edge=(rr_gtk_graph_edge_t){
      .from=(guint)from,.to=(guint)to,
      .kind=RR_GTK_GRAPH_NORMAL,.exact_ports=TRUE,
      .from_port=(guint16)src_pin,.to_port=(guint16)dst_pin};
   return TRUE;
}
/* The typed page uses one trunk-like IC Interface face. Inside input
 * terminals are outputs on its right, and inside output terminals are
 * inputs on its left. Each inside side gets one unbound SPARE as an
 * interface-editing affordance; SPARE is NEVER part of the published
 * definition or outside IC instance. Only explicitly exposed pins are
 * wired, and each placed IC still requires its own worker lifecycle. */
static inline void rr_gtk_typed_page_draw(cairo_t *cr,const char *saved,
   unsigned page,rr_audio_page_type_t type,gboolean remote,
   const char *selected) {
   if(!cr || !saved || !*saved || !page ||
      type==RR_AUDIO_PAGE_ROUTING) return;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(saved,NULL,0);
   if(!catalog) return;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",page);
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,definition);
   if(!g || rr_compound_graph_page_type(g)!=(rr_compound_page_type_t)type) {
      rr_compound_catalog_free(catalog);return;
   }
   const guint count=(guint)MIN(rr_compound_graph_node_count(g),256u);
   const guint wires=(guint)MIN(rr_compound_graph_wire_count(g),1024u);
   const guint bindings=(guint)MIN(rr_compound_graph_binding_count(g),128u);
   /* Show the interface shell even before its first pin is exposed.
    * It is a visible graph editing surface, not an instantiated worker. */
   const guint total=count+1,pins_per_node=64;
   rr_gtk_graph_node_t *nodes=g_new0(rr_gtk_graph_node_t,total);
   rr_gtk_graph_port_t *pins=g_new0(rr_gtk_graph_port_t,total*pins_per_node);
   rr_gtk_graph_edge_t *edges=g_new0(rr_gtk_graph_edge_t,MAX(wires+bindings,1u));
   rr_compound_node_view_t *identity=g_new0(rr_compound_node_view_t,MAX(count,1u));
   for(guint i=0;i<count;i++)
      (void)rr_compound_graph_node_at(g,i,&identity[i]);
   rr_gtk_graph_node_t *interface=&nodes[0];
   *interface=(rr_gtk_graph_node_t){
      .title="INSIDE",
      .subtitle="Master IC connector · edit public pins here",
      .shape=RR_GTK_GRAPH_SHAPE_UTILITY,
      .compound_symbol=TRUE,
      .x=20.,.y=80.,
      .ports=&pins[0]};
   for(guint i=0;i<count;i++) {
      rr_gtk_graph_node_t *n=&nodes[i+1];
      n->x=identity[i].x;
      n->y=identity[i].y;
      n->title=identity[i].instance_id;
      n->subtitle=identity[i].plugin_id;
      n->shape=RR_GTK_GRAPH_SHAPE_RECT;
      n->ports=&pins[(i+1)*pins_per_node];
   }
   for(size_t i=0;i<rr_compound_graph_port_count(g);i++) {
      rr_compound_port_view_t p={0};
      if(!rr_compound_graph_port_at(g,i,&p)) continue;
      for(guint n=0;n<count;n++) {
         if(strcmp(identity[n].instance_id,p.node_id) ||
            nodes[n+1].port_count>=pins_per_node) continue;
         rr_gtk_graph_node_t *block=&nodes[n+1];
         rr_gtk_graph_port_t *socket=&pins[(n+1)*pins_per_node+block->port_count++];
         *socket=(rr_gtk_graph_port_t){
            .name=p.port_id,.signal=rr_gtk_compound_signal(p.signal_type),
            .output=p.output,.x=p.output?RR_GTK_GRAPH_NODE_W:0.};
         break;
      }
   }
   for(size_t i=0;i<rr_compound_graph_interface_count(g);i++) {
      rr_compound_interface_view_t port={0};
      if(!rr_compound_graph_interface_at(g,i,&port)) continue;
      /* Leave two slots for the live, inside-only SPAREs, one per side. */
      if(interface->port_count>=pins_per_node-2) continue;
      rr_gtk_graph_port_t *socket=&pins[interface->port_count++];
      *socket=(rr_gtk_graph_port_t){
         .name=port.id,.signal=rr_gtk_compound_signal(port.signal_type),
         .output=!port.output,.x=port.output?0.:RR_GTK_GRAPH_NODE_W,
         .unbound=FALSE};
   }
   /* The neutral SPARE pins are editor controls, not model interfaces.
    * One on the left receives a new public output, and one on the right
    * emits a new public input into an internal element. */
   pins[interface->port_count++]=(rr_gtk_graph_port_t){
      .name="SPARE",.output=FALSE,.unbound=TRUE,.x=0.};
   pins[interface->port_count++]=(rr_gtk_graph_port_t){
      .name="SPARE",.output=TRUE,.unbound=TRUE,.x=RR_GTK_GRAPH_NODE_W};
   interface->trunk_rows=interface->port_count;
   for(guint i=0;i<total;i++)
      rr_gtk_compound_layout_ports(&nodes[i]);
   guint edges_used=0;
   for(guint i=0;i<wires;i++) {
      rr_compound_wire_view_t w={0};
      if(rr_compound_graph_wire_at(g,i,&w) &&
         rr_gtk_typed_page_wire(nodes,identity,count,
            w.source,w.output,w.target,w.input,&edges[edges_used]))
         edges_used++;
   }
   for(guint i=0;i<bindings;i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b)) continue;
      const gboolean linked=b.output?
         rr_gtk_typed_page_wire(nodes,identity,count,
            b.node_id,b.port_id,"@IC_OUTPUT",b.external_id,&edges[edges_used]):
         rr_gtk_typed_page_wire(nodes,identity,count,
            "@IC_INPUT",b.external_id,b.node_id,b.port_id,&edges[edges_used]);
      if(linked) edges_used++;
   }
   GdkRGBA tint={.red=.36,.green=.7,.blue=.9,.alpha=1.};
   rr_gtk_page_color_read(rr_gtk_page_color_index(type,remote),&tint);
   cairo_save(cr);
   for(guint i=0;i<total;i++) {
      const rr_gtk_graph_node_t *n=&nodes[i];
      const double height=rr_gtk_graph_node_height(n);
      cairo_set_source_rgba(cr,tint.red,tint.green,tint.blue,.27);
      cairo_set_line_width(cr,9.);
      cairo_rectangle(cr,n->x-2.,n->y-2.,RR_GTK_GRAPH_NODE_W+4.,height+4.);
      cairo_stroke(cr);
   }
   if(edges_used) rr_gtk_graph_draw_cables(cr,nodes,total,edges,edges_used);
   rr_gtk_graph_draw_foreground(cr,nodes,total,edges,edges_used);
   for(guint i=0;i<total;i++) {
      const rr_gtk_graph_node_t *n=&nodes[i];
      cairo_set_source_rgba(cr,tint.red,tint.green,tint.blue,.95);
      cairo_set_line_width(cr,2.);
      cairo_rectangle(cr,n->x-1.,n->y-1.,
         RR_GTK_GRAPH_NODE_W+2.,rr_gtk_graph_node_height(n)+2.);
      cairo_stroke(cr);
   }
   /* Selection is a view-only outline, never an audio graph mutation. */
   if(selected && *selected)
      for(guint i=0;i<count;i++) {
         if(!identity[i].instance_id ||
            strcmp(identity[i].instance_id,selected)) continue;
         cairo_set_source_rgba(cr,tint.red,tint.green,tint.blue,.95);
         cairo_set_line_width(cr,2.5);
         cairo_rectangle(cr,nodes[i+1].x-6.,nodes[i+1].y-6.,
            RR_GTK_GRAPH_NODE_W+12.,
            rr_gtk_graph_node_height(&nodes[i+1])+12.);
         cairo_stroke(cr);
         break;
      }
   cairo_restore(cr);
   g_free(identity);g_free(edges);g_free(pins);g_free(nodes);
   rr_compound_catalog_free(catalog);
}

#endif
