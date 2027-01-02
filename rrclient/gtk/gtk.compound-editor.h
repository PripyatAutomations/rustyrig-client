// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_GTK_COMPOUND_EDITOR_H
#define RRCLIENT_GTK_COMPOUND_EDITOR_H
/* Common client/SrvRouting compound workbench. Both hosts pass an existing
 * serialized catalog and an owner-authorized commit callback; the workbench
 * cannot activate PCM, run code, or grant PTT. All geometry and gestures
 * belong to the shared RustyUI patchbay editor and renderer. */
#include <gtk/gtk.h>
#include "gtk.mdi-dialog.h"
#include <librustyrig/compound.graph.h>
#include <librustyrig/audio.route.model.h>
#include <librustyaxe/config.h>
#include <rrclient/config.layers.h>
#include <librustyui/gtk.patchbay.editor.h>
#include <librustyui/gtk.patchbay.render.h>
#include <librustyui/patchbay.h>
#include <string.h>
#include <stdlib.h>
#include <librustyaxe/json.h>

typedef gboolean (*rr_gtk_compound_commit_fn)(const char *serialized,void *user);
/* Returned metadata is g_free-owned. Remote must query the signed owner,
 * not the local GStreamer/LV2/GR registry. NULL means factory unknown. */
typedef gchar *(*rr_gtk_compound_pad_lookup_fn)(
   const char *factory,const char *provider,void *user);
typedef struct {
   GtkWidget *window,*canvas,*breadcrumb;
   GtkWidget *add_native_button,*add_gst_button,*add_lv2_button,*insert_compound_button,
             *expose_property_button;
   rr_compound_catalog_t *catalog;
   rr_compound_graph_t *draft;
   GPtrArray *parents;
   char current[RR_COMPOUND_NAME_MAX];
   gboolean modified,writable,remote_host;
   rr_gtk_compound_pad_lookup_fn pad_lookup;
   rr_gtk_compound_commit_fn commit;
   void *user;
   GDestroyNotify user_destroy;
   rr_gtk_graph_node_t *nodes;
   rr_gtk_graph_port_t *ports;
   rr_gtk_graph_edge_t *edges;
   rrui_patch_block_t *blocks;
   guint node_count,edge_count;
} rr_gtk_compound_workbench_t;
/* Page domains use an RGBA wash above the user's existing base color.
 * The grid is rendered afterward by the common patchbay painter. Local
 * and Remote Routing have independent colors; specialized domains share
 * one palette across both host types. */
static const char *const rr_gtk_page_color_keys[5]={
   "ui.theme.routing-page.bg-color",
   "ui.theme.remote-routing-page.bg-color",
   "ui.theme.lv2-page.bg-color",
   "ui.theme.gr-page.bg-color",
   "ui.theme.gst-page.bg-color"
};
static const char *const rr_gtk_page_color_labels[5]={
   "Local Routing","Remote Routing","LV2","GNU Radio","GStreamer"
};
static inline guint rr_gtk_page_color_index(rr_audio_page_type_t type,gboolean remote) {
   switch(type) {
      case RR_AUDIO_PAGE_LV2: return 2;
      case RR_AUDIO_PAGE_GNURADIO: return 3;
      case RR_AUDIO_PAGE_GSTREAMER: return 4;
      default:return remote ? 1 : 0;
   }
}
static inline gboolean rr_gtk_page_color_read(guint index,GdkRGBA *color) {
   const char *value=index<G_N_ELEMENTS(rr_gtk_page_color_keys)?
      cfg_get(rr_gtk_page_color_keys[index]):NULL;
   return value && gdk_rgba_parse(color,value);
}
static inline void rr_gtk_typed_page_tint(cairo_t *cr, int width, int height,
   rr_audio_page_type_t type,gboolean remote) {
   GdkRGBA c={0};
   if(!rr_gtk_page_color_read(rr_gtk_page_color_index(type,remote),&c) ||
      c.alpha<=0.) return;
   cairo_save(cr);
   cairo_set_source_rgba(cr,c.red,c.green,c.blue,c.alpha);
   cairo_rectangle(cr,0.,0.,MAX(width,0),MAX(height,0));
   cairo_fill(cr);
   cairo_restore(cr);
}
/* Both Routing settings buttons edit one client-wide config palette.
 * There is no per-server, per-tab or page-ID override for these tints. */
static void rr_gtk_page_colors_redraw_all(void) {
   GList *windows=gtk_window_list_toplevels();
   for(GList *it=windows;it;it=it->next)
      if(GTK_IS_WIDGET(it->data))
         gtk_widget_queue_draw(GTK_WIDGET(it->data));
   g_list_free(windows);
}
typedef struct {
   GtkWidget *chooser,*domain;
   gboolean updating;
} rr_gtk_page_colors_ui_t;
static void rr_gtk_page_colors_select(GtkComboBox *combo,gpointer user) {
   rr_gtk_page_colors_ui_t *ui=user;
   guint index=(guint)gtk_combo_box_get_active(combo);
   GdkRGBA color={0};
   if (!rr_gtk_page_color_read(index,&color)) return;
   ui->updating=TRUE;
   gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(ui->chooser),&color);
   ui->updating=FALSE;
}
static void rr_gtk_page_colors_changed(GObject *chooser,GParamSpec *pspec,gpointer user) {
   (void)pspec;
   rr_gtk_page_colors_ui_t *ui=user;
   if(ui->updating) return;
   gint index=gtk_combo_box_get_active(GTK_COMBO_BOX(ui->domain));
   if(index<0 || index >= (gint)G_N_ELEMENTS(rr_gtk_page_color_keys)) return;
   GdkRGBA color={0};
   gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(chooser),&color);
   gchar *rgba=gdk_rgba_to_string(&color);
   if(cfg_set_value(rr_gtk_page_color_keys[index],rgba)) {
      rrclient_config_mark_dirty();
      rr_gtk_page_colors_redraw_all();
   }
   g_free(rgba);
}
static void rr_gtk_page_colors_reset(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_page_colors_ui_t *ui=user;
   gint index=gtk_combo_box_get_active(GTK_COMBO_BOX(ui->domain));
   if(index<0 || index >= (gint)G_N_ELEMENTS(rr_gtk_page_color_keys)) return;
   const char *key=rr_gtk_page_color_keys[index];
   const defconfig_t *def=cfg_defconfig_find(key);
   GdkRGBA color={0};
   if(!def || !def->val || !gdk_rgba_parse(&color,def->val)) return;
   if(cfg_set_value(key,def->val)) {
      rrclient_config_mark_dirty();
      ui->updating=TRUE;
      gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(ui->chooser),&color);
      ui->updating=FALSE;
      rr_gtk_page_colors_redraw_all();
   }
}
static void rr_gtk_page_colors_open(GtkWidget *popover,gpointer user) {
   (void)popover;
   rr_gtk_page_colors_ui_t *ui=user;
   rr_gtk_page_colors_select(GTK_COMBO_BOX(ui->domain),ui);
}
static void rr_gtk_page_colors_close(GtkPopover *popover,gpointer user) {
   (void)popover;(void)user;
   /* Apply interactively while dragging RGBA controls; persist once when
    * the palette closes, to avoid continuous config DB writes. */
   if(rrclient_config_is_dirty())
      (void)rrclient_config_save();
}
static inline GtkWidget *rr_gtk_routing_colors_button_new(gboolean remote) {
   GtkWidget *button=gtk_menu_button_new();
   gtk_button_set_label(GTK_BUTTON(button),"Colors…");
   gtk_widget_set_tooltip_text(button,
      "RGBA page tints with alpha over the current theme or page background");
   GtkWidget *popover=gtk_popover_new(button);
   GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,7);
   gtk_container_set_border_width(GTK_CONTAINER(box),9);
   GtkWidget *domain=gtk_combo_box_text_new();
   for(guint i=0;i<G_N_ELEMENTS(rr_gtk_page_color_labels);i++)
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(domain),rr_gtk_page_color_labels[i]);
   GtkWidget *chooser=gtk_color_chooser_widget_new();
   gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(chooser),TRUE);
   gtk_widget_set_size_request(chooser,340,310);
   GtkWidget *reset=gtk_button_new_with_label("Restore default for selected page type");
   rr_gtk_page_colors_ui_t *ui=g_new0(rr_gtk_page_colors_ui_t,1);
   ui->chooser=chooser;ui->domain=domain;
   g_object_set_data_full(G_OBJECT(popover),"rr-page-colors-ui",ui,g_free);
   gtk_box_pack_start(GTK_BOX(box),domain,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(box),chooser,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(box),reset,FALSE,FALSE,0);
   gtk_container_add(GTK_CONTAINER(popover),box);
   g_signal_connect(domain,"changed",G_CALLBACK(rr_gtk_page_colors_select),ui);
   g_signal_connect(chooser,"notify::rgba",G_CALLBACK(rr_gtk_page_colors_changed),ui);
   g_signal_connect(reset,"clicked",G_CALLBACK(rr_gtk_page_colors_reset),ui);
   g_signal_connect(popover,"show",G_CALLBACK(rr_gtk_page_colors_open),ui);
   g_signal_connect(popover,"closed",G_CALLBACK(rr_gtk_page_colors_close),NULL);
   gtk_combo_box_set_active(GTK_COMBO_BOX(domain),remote ? 1 : 0);
   gtk_widget_show_all(box);
   gtk_menu_button_set_popover(GTK_MENU_BUTTON(button),popover);
   return button;
}
/* One shared Add Page prompt. Page type is metadata, independent of
 * runtime activation and of the ordinary graph node catalog. */
static inline const char *rr_gtk_page_domain_name(rr_audio_page_type_t type) {
   switch (type) {
      case RR_AUDIO_PAGE_GSTREAMER: return "GStreamer";
      case RR_AUDIO_PAGE_GNURADIO: return "GNU Radio";
      case RR_AUDIO_PAGE_LV2: return "LV2";
      default: return "Routing";
   }
}
static inline gboolean rr_gtk_typed_page_create(GtkWidget *owner,
   char *name, size_t name_size, char *description, size_t description_size,
   rr_audio_page_type_t *type, gboolean routing_only) {
   GtkWidget *top=owner?gtk_widget_get_toplevel(owner):NULL;
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Add Page",
      GTK_IS_WINDOW(top)?GTK_WINDOW(top):NULL,
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Create",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *grid=gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid),8);
   gtk_grid_set_column_spacing(GTK_GRID(grid),12);
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   GtkWidget *n=gtk_entry_new(), *d=gtk_entry_new();
   GtkWidget *domain=gtk_combo_box_text_new();
   gtk_entry_set_max_length(GTK_ENTRY(n),(gint)name_size-1);
   gtk_entry_set_max_length(GTK_ENTRY(d),(gint)description_size-1);
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(domain),"Routing");
   if (!routing_only) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(domain),"GStreamer");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(domain),"GNU Radio");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(domain),"LV2");
   }
   gtk_combo_box_set_active(GTK_COMBO_BOX(domain),0);
   gtk_grid_attach(GTK_GRID(grid),gtk_label_new("Name"),0,0,1,1);
   gtk_grid_attach(GTK_GRID(grid),n,1,0,1,1);
   gtk_grid_attach(GTK_GRID(grid),gtk_label_new("Description"),0,1,1,1);
   gtk_grid_attach(GTK_GRID(grid),d,1,1,1,1);
   gtk_grid_attach(GTK_GRID(grid),gtk_label_new("Page type"),0,2,1,1);
   gtk_grid_attach(GTK_GRID(grid),domain,1,2,1,1);
   gtk_box_pack_start(GTK_BOX(area),grid,FALSE,FALSE,0);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT);
   gtk_entry_set_activates_default(GTK_ENTRY(n),TRUE);
   gtk_widget_show_all(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
   gboolean accepted=rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog),owner)==GTK_RESPONSE_ACCEPT;
   if (accepted) {
      const char *text=gtk_entry_get_text(GTK_ENTRY(n));
      if (!*text || !g_utf8_validate(text,-1,NULL)) accepted=FALSE;
      else {
         g_strlcpy(name,text,name_size);
         g_strlcpy(description,gtk_entry_get_text(GTK_ENTRY(d)),description_size);
         *type=(rr_audio_page_type_t)gtk_combo_box_get_active(GTK_COMBO_BOX(domain));
      }
   }
   gtk_widget_destroy(dialog);
   return accepted;
}
#define RR_GTK_COMPOUND_MAX_PINS 64u
#define RR_GTK_COMPOUND_GLUE_IN "@compound.inside"
#define RR_GTK_COMPOUND_GLUE_OUT "@compound.inside"

static void rr_gtk_compound_rebuild(rr_gtk_compound_workbench_t *w);
static void rr_gtk_compound_refresh(rr_gtk_compound_workbench_t *w) {
   if(!w) return;
   if(w->breadcrumb) {
      const rr_compound_page_type_t type=rr_compound_graph_page_type(w->draft);
      const char *mode=type==RR_COMPOUND_PAGE_GSTREAMER?"GStreamer":
                       type==RR_COMPOUND_PAGE_GNURADIO?"GNU Radio":
                       type==RR_COMPOUND_PAGE_LV2?"LV2":"Routing";
      gchar *label=g_strdup_printf("%s  [%s]",
         *w->current?w->current:"Compound Library — create a definition",mode);
      gtk_label_set_text(GTK_LABEL(w->breadcrumb),label);
      g_free(label);
   }
   const rr_compound_page_type_t type=rr_compound_graph_page_type(w->draft);
   if(w->add_native_button)
      gtk_widget_set_sensitive(w->add_native_button,
         w->writable && w->draft && type!=RR_COMPOUND_PAGE_GSTREAMER);
   if(w->add_gst_button)
      gtk_widget_set_sensitive(w->add_gst_button,
         w->writable && w->draft && type==RR_COMPOUND_PAGE_GSTREAMER);
   if(w->add_lv2_button)
      gtk_widget_set_sensitive(w->add_lv2_button,
         w->writable && w->draft &&
         (type==RR_COMPOUND_PAGE_GSTREAMER || type==RR_COMPOUND_PAGE_LV2));
   if(w->insert_compound_button)
      gtk_widget_set_sensitive(w->insert_compound_button,
         w->writable && w->draft && type==RR_COMPOUND_PAGE_GRAPH);
   if(w->expose_property_button)
      gtk_widget_set_sensitive(w->expose_property_button,
         w->writable && w->draft);
   if(w->canvas) {
      rr_gtk_compound_rebuild(w);
      gtk_widget_queue_draw(w->canvas);
   }
}
static void rr_gtk_compound_clear_view(rr_gtk_compound_workbench_t *w) {
   g_clear_pointer(&w->nodes,g_free);
   g_clear_pointer(&w->ports,g_free);
   g_clear_pointer(&w->edges,g_free);
   g_clear_pointer(&w->blocks,g_free);
   w->node_count=w->edge_count=0;
}
static rr_gtk_graph_signal_t rr_gtk_compound_signal(guint32 type) {
   switch(type) {
      case 1: return RR_GTK_GRAPH_SIGNAL_BOOLEAN;
      case 2: return RR_GTK_GRAPH_SIGNAL_NUMBER;
      case 3: return RR_GTK_GRAPH_SIGNAL_AUDIO;
      case 4: return RR_GTK_GRAPH_SIGNAL_SERIAL;
      case 5: return RR_GTK_GRAPH_SIGNAL_SPECTRUM;
      case 6: return RR_GTK_GRAPH_SIGNAL_TEXT;
      case 7: return RR_GTK_GRAPH_SIGNAL_IQ;
      case 8: return RR_GTK_GRAPH_SIGNAL_REAL;
      default:return RR_GTK_GRAPH_SIGNAL_NUMBER;
   }
}
static void rr_gtk_compound_port(rr_gtk_compound_workbench_t *w,guint node,
   const char *name,guint32 signal,gboolean output) {
   if(node>=w->node_count || w->nodes[node].port_count>=RR_GTK_COMPOUND_MAX_PINS)
      return;
   rr_gtk_graph_node_t *n=&w->nodes[node];
   guint index=n->port_count++;
   rr_gtk_graph_port_t *p=&w->ports[node*RR_GTK_COMPOUND_MAX_PINS+index];
   *p=(rr_gtk_graph_port_t){.name=name,.signal=rr_gtk_compound_signal(signal),
      .output=output,.x=output?RR_GTK_GRAPH_NODE_W:0.,
      .y=45.+24.*index};
}
static guint rr_gtk_compound_node_index(const rr_gtk_compound_workbench_t *w,const char *id) {
   if(!id) return w->node_count;
   for(guint i=0;i<w->node_count;i++)
      if(w->blocks[i].id && !strcmp(w->blocks[i].id,id)) return i;
   return w->node_count;
}
static gint rr_gtk_compound_pin_index(const rr_gtk_compound_workbench_t *w,
   guint node,const char *port,gboolean output) {
   if(node>=w->node_count || !port) return -1;
   for(guint j=0;j<w->nodes[node].port_count;j++) {
      const rr_gtk_graph_port_t *p=&w->nodes[node].ports[j];
      if(p->output==output && p->name && !strcmp(p->name,port)) return (gint)j;
   }
   return -1;
}
static void rr_gtk_compound_edge(rr_gtk_compound_workbench_t *w,
   const char *source,const char *out,const char *target,const char *in) {
   guint a=rr_gtk_compound_node_index(w,source),b=rr_gtk_compound_node_index(w,target);
   if(a==w->node_count || b==w->node_count || w->edge_count>=1024) return;
   gint ap=rr_gtk_compound_pin_index(w,a,out,TRUE),
        bp=rr_gtk_compound_pin_index(w,b,in,FALSE);
   if(ap<0 || bp<0) return;
   w->edges[w->edge_count++]=(rr_gtk_graph_edge_t){
      .from=a,.to=b,.kind=RR_GTK_GRAPH_NORMAL,
      .exact_ports=TRUE,.from_port=(guint16)ap,.to_port=(guint16)bp};
}
/* Left inputs and right outputs keep independent pin rows, matching
 * ordinary routing blocks. Identical geometry is used in the library
 * workbench and on Local/Remote typed pages, including printed views. */
static inline void rr_gtk_compound_layout_ports(rr_gtk_graph_node_t *node) {
   if(!node || !node->ports) return;
   guint inputs=0,outputs=0;
   for(guint i=0;i<node->port_count;i++) {
      rr_gtk_graph_port_t *p=(rr_gtk_graph_port_t *)&node->ports[i];
      guint slot=p->output?outputs++:inputs++;
      p->x=p->output?RR_GTK_GRAPH_NODE_W:0.;
      p->y=49.+23.*slot;
   }
}
static void rr_gtk_compound_rebuild(rr_gtk_compound_workbench_t *w) {
   rr_gtk_compound_clear_view(w);
   if(!w->draft) return;
   guint children=(guint)rr_compound_graph_node_count(w->draft);
   w->node_count=children+1;
   w->nodes=g_new0(rr_gtk_graph_node_t,w->node_count);
   w->blocks=g_new0(rrui_patch_block_t,w->node_count);
   w->ports=g_new0(rr_gtk_graph_port_t,w->node_count*RR_GTK_COMPOUND_MAX_PINS);
   w->edges=g_new0(rr_gtk_graph_edge_t,1024);
   const char *special[]={RR_GTK_COMPOUND_GLUE_IN};
   const char *titles[]={"INSIDE"};
   for(guint j=0;j<1;j++) {
      rr_gtk_graph_node_t *n=&w->nodes[j];
      n->title=titles[j];
      n->detail="Master IC connector — public pins only";
      n->shape=RR_GTK_GRAPH_SHAPE_UTILITY;
      n->x=24.;
      n->y=90.;
      n->ports=&w->ports[j*RR_GTK_COMPOUND_MAX_PINS];
      w->blocks[j]=(rrui_patch_block_t){.id=special[j],
        .x=n->x,.y=n->y,.width=RR_GTK_GRAPH_NODE_W,.height=RR_GTK_GRAPH_COMPACT_H};
   }
   for(guint i=0;i<children;i++) {
      rr_compound_node_view_t item={0};
      if(!rr_compound_graph_node_at(w->draft,i,&item)) continue;
      guint index=i+1;
      rr_gtk_graph_node_t *n=&w->nodes[index];
      n->title=item.label && *item.label?item.label:item.instance_id;
      n->detail=item.compound?item.definition_id:item.plugin_id;
      n->compound_symbol=item.compound;
      n->shape=RR_GTK_GRAPH_SHAPE_UTILITY;
      n->x=item.x || item.y?item.x:302.+(i%3)*285.;
      n->y=item.x || item.y?item.y:90.+(i/3)*230.;
      n->ports=&w->ports[index*RR_GTK_COMPOUND_MAX_PINS];
      w->blocks[index]=(rrui_patch_block_t){.id=item.instance_id,
         .x=n->x,.y=n->y,.width=RR_GTK_GRAPH_NODE_W,.height=RR_GTK_GRAPH_COMPACT_H};
      if(item.compound) {
         const rr_compound_graph_t *child=rr_compound_catalog_graph(w->catalog,item.definition_id);
         for(size_t p=0;child && p<rr_compound_graph_interface_count(child);p++) {
            rr_compound_interface_view_t info;
            if(rr_compound_graph_interface_at(child,p,&info))
               rr_gtk_compound_port(w,index,info.id,info.signal_type,info.output);
         }
      } else for(size_t p=0;p<rr_compound_graph_port_count(w->draft);p++) {
         rr_compound_port_view_t info;
         if(rr_compound_graph_port_at(w->draft,p,&info) &&
            !strcmp(info.node_id,item.instance_id))
            rr_gtk_compound_port(w,index,info.port_id,info.signal_type,info.output);
      }
   }
   for(size_t i=0;i<rr_compound_graph_interface_count(w->draft);i++) {
      rr_compound_interface_view_t info;
      if(!rr_compound_graph_interface_at(w->draft,i,&info)) continue;
      rr_gtk_compound_port(w,0,info.id,info.signal_type,!info.output);
   }
   for(guint i=0;i<w->node_count;i++) {
      rr_gtk_graph_node_t *n=&w->nodes[i];
      rr_gtk_compound_layout_ports(n);
      w->blocks[i].height=rr_gtk_graph_node_height(n);
      rrui_gtk_patch_editor_t *editor=rrui_gtk_patch_editor_get(w->canvas);
      n->selected=editor && rrui_patch_selection_has(&editor->selection,w->blocks[i].id);
   }
   for(size_t i=0;i<rr_compound_graph_wire_count(w->draft);i++) {
      rr_compound_wire_view_t link;
      if(rr_compound_graph_wire_at(w->draft,i,&link))
         rr_gtk_compound_edge(w,link.source,link.output,link.target,link.input);
   }
   for(size_t i=0;i<rr_compound_graph_binding_count(w->draft);i++) {
      rr_compound_binding_view_t b;
      if(!rr_compound_graph_binding_at(w->draft,i,&b)) continue;
      if(b.output)
         rr_gtk_compound_edge(w,b.node_id,b.port_id,RR_GTK_COMPOUND_GLUE_OUT,b.external_id);
      else
         rr_gtk_compound_edge(w,RR_GTK_COMPOUND_GLUE_IN,b.external_id,b.node_id,b.port_id);
   }
}
static size_t rr_gtk_compound_nodes(void *user,const rrui_patch_block_t **out) {
   rr_gtk_compound_workbench_t *w=user;
   rr_gtk_compound_rebuild(w);
   if(out) *out=w->blocks;
   return w->node_count;
}
static void rr_gtk_compound_draw(cairo_t *cr,const rrui_patch_view_t *view,void *user) {
   (void)view;
   rr_gtk_compound_workbench_t *w=user;
   rr_gtk_compound_rebuild(w);
   rr_gtk_graph_draw(cr,w->nodes,w->node_count,w->edges,w->edge_count);
}
static rrui_patch_target_t rr_gtk_compound_hit(double x,double y,const char **id,void *user) {
   rr_gtk_compound_workbench_t *w=user;
   rr_gtk_compound_rebuild(w);
   rr_gtk_graph_hit_t hit={0};
   if(!rr_gtk_graph_hit(w->nodes,w->node_count,x,y,8.,&hit) ||
      hit.node>=w->node_count || hit.node<1) return RRUI_PATCH_EMPTY;
   if(id) *id=w->blocks[hit.node].id;
   return RRUI_PATCH_BLOCK;
}
static bool rr_gtk_compound_move_group(const rrui_patch_block_t *blocks,size_t count,void *user) {
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft || !blocks || !count) return FALSE;
   for(size_t i=0;i<count;i++)
      if(!blocks[i].id || rr_gtk_compound_node_index(w,blocks[i].id)<1) return FALSE;
   for(size_t i=0;i<count;i++)
      if(!rr_compound_graph_set_position(w->draft,blocks[i].id,blocks[i].x,blocks[i].y))
         return FALSE;
   w->modified=TRUE;
   rr_gtk_compound_refresh(w);
   return TRUE;
}
static bool rr_gtk_compound_move(const char *id,double x,double y,void *user) {
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft || !rr_compound_graph_set_position(w->draft,id,x,y))
      return false;
   w->modified=TRUE;
   rr_gtk_compound_refresh(w);
   return true;
}
static void rr_gtk_compound_alert(rr_gtk_compound_workbench_t *w,const char *text) {
   GtkWidget *dialog=gtk_message_dialog_new(GTK_WINDOW(w->window),GTK_DIALOG_MODAL,
      GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,"%s",text?text:"Compound operation rejected");
   gtk_dialog_run(GTK_DIALOG(dialog));
   gtk_widget_destroy(dialog);
}
static gchar *rr_gtk_compound_ask(rr_gtk_compound_workbench_t *w,
    const char *title,const char *caption,const char *initial) {
   GtkWidget *dlg=gtk_dialog_new_with_buttons(title,GTK_WINDOW(w->window),
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_OK",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   GtkWidget *label=gtk_label_new(caption);
   GtkWidget *entry=gtk_entry_new();
   gtk_widget_set_margin_start(label,12);gtk_widget_set_margin_end(label,12);
   gtk_widget_set_margin_top(label,12);
   gtk_widget_set_margin_start(entry,12);gtk_widget_set_margin_end(entry,12);
   gtk_widget_set_margin_bottom(entry,12);
   if(initial) gtk_entry_set_text(GTK_ENTRY(entry),initial);
   gtk_box_pack_start(GTK_BOX(area),label,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(area),entry,FALSE,FALSE,0);
   gtk_widget_show_all(dlg);
   gchar *result=NULL;
   if(gtk_dialog_run(GTK_DIALOG(dlg))==GTK_RESPONSE_ACCEPT)
      result=g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
   gtk_widget_destroy(dlg);
   return result;
}
/* LV2 discovery stays in rrlv2dsp: GTK never loads plugin code or
 * links Lilv. URI entry remains editable for plugins on remote hosts. */
static gchar *rr_gtk_compound_native_lv2_describe(const char *uri) {
   if(!uri || !*uri)return NULL;
   const gchar *configured=cfg_get("lv2:path");
   const gchar *choices[]={
      (configured && *configured && strcmp(configured,"auto"))?
         configured:NULL,
      "rrlv2dsp","/usr/libexec/rustyrig/rrlv2dsp",
      "/usr/local/libexec/rustyrig/rrlv2dsp","./rrlv2dsp",NULL};
   for(unsigned i=0;i<G_N_ELEMENTS(choices)-1;i++) {
      const gchar *exe=choices[i];
      if(!exe)continue;
      gchar *path=g_path_is_absolute(exe)?g_strdup(exe):
         g_find_program_in_path(exe);
      if(!path || !g_file_test(path,G_FILE_TEST_IS_EXECUTABLE)) {
         g_free(path);continue;
      }
      gchar *argv[]={path,(gchar *)"--describe",(gchar *)uri,NULL};
      gchar *out=NULL,*err=NULL;
      gint status=0;GError *error=NULL;
      gboolean ran=g_spawn_sync(NULL,argv,NULL,0,NULL,NULL,
                                &out,&err,&status,&error);
      g_clear_error(&error);g_free(err);g_free(path);
      if(ran && g_spawn_check_wait_status(status,NULL))return out;
      g_free(out);
   }
   return NULL;
}
static gchar *rr_gtk_compound_choose_native_lv2(
   rr_gtk_compound_workbench_t *w) {
   const gchar *configured=cfg_get("lv2:path");
   const gchar *candidates[]={
      (configured && *configured && strcmp(configured,"auto"))?
          configured:NULL,
      "rrlv2dsp",
      "/usr/libexec/rustyrig/rrlv2dsp",
      "/usr/local/libexec/rustyrig/rrlv2dsp",
      "./rrlv2dsp",NULL
   };
   gchar *text=NULL;
   for(unsigned i=0;i<G_N_ELEMENTS(candidates)-1 && !text;i++) {
      const gchar *exe=candidates[i];
      if(!exe)continue;
      gchar *found=g_path_is_absolute(exe)?g_strdup(exe):
          g_find_program_in_path(exe);
      if(!found || !g_file_test(found,G_FILE_TEST_IS_EXECUTABLE)) {
         g_free(found);continue;
      }
      gchar *argv[]={found,(gchar *)"--list",NULL};
      gchar *out=NULL,*err=NULL;
      int status=0;
      GError *error=NULL;
      gboolean ran=g_spawn_sync(NULL,argv,NULL,0,NULL,NULL,
                                &out,&err,&status,&error);
      g_clear_error(&error);g_free(err);g_free(found);
      if(ran && g_spawn_check_wait_status(status,NULL) && out && *out)
         text=out;
      else g_free(out);
   }
   if(!text)return rr_gtk_compound_ask(w,"Native LV2 Plugin",
      "Canonical LV2 plugin URI (rrlv2dsp --list unavailable)","");
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Native LV2 Plugin",
      GTK_WINDOW(w->window),GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Add",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *caption=gtk_label_new(
      "Select an installed LV2 plugin, or enter its canonical URI:");
   GtkWidget *combo=gtk_combo_box_text_new_with_entry();
   GtkWidget *entry=gtk_bin_get_child(GTK_BIN(combo));
   if(GTK_IS_ENTRY(entry))gtk_entry_set_width_chars(GTK_ENTRY(entry),48);
   gtk_widget_set_margin_start(caption,12);
   gtk_widget_set_margin_end(caption,12);
   gtk_widget_set_margin_top(caption,12);
   gtk_widget_set_margin_start(combo,12);
   gtk_widget_set_margin_end(combo,12);
   gtk_widget_set_margin_bottom(combo,12);
   gtk_box_pack_start(GTK_BOX(area),caption,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(area),combo,FALSE,FALSE,0);
   gchar **lines=g_strsplit(text,"\n",-1);
   unsigned count=0;
   for(unsigned i=0;lines[i] && count<2048;i++) {
      gchar *uri=g_strstrip(lines[i]);
      if(g_str_has_prefix(uri,"http://") ||
         g_str_has_prefix(uri,"https://") ||
         g_str_has_prefix(uri,"urn:")) {
         gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo),uri);
         count++;
      }
   }
   if(count)gtk_combo_box_set_active(GTK_COMBO_BOX(combo),0);
   gtk_widget_show_all(dialog);
   gchar *selection=NULL;
   if(gtk_dialog_run(GTK_DIALOG(dialog))==GTK_RESPONSE_ACCEPT &&
      GTK_IS_ENTRY(entry))
      selection=g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
   gtk_widget_destroy(dialog);
   g_strfreev(lines);g_free(text);
   return selection;
}
static gboolean rr_gtk_compound_publish_draft(rr_gtk_compound_workbench_t *w) {
   if(!w->modified || !w->draft || !*w->current) return TRUE;
   rr_compound_graph_t *copy=rr_compound_graph_clone(w->draft);
   char error[256]={0};
   guint64 revision=rr_compound_catalog_revision(w->catalog,w->current)+1;
   if(!copy || !rr_compound_catalog_publish(w->catalog,w->current,
                                           revision,copy,error,sizeof(error))) {
      rr_compound_graph_free(copy);
      rr_gtk_compound_alert(w,*error?error:"Compound definition validation failed");
      return FALSE;
   }
   w->modified=FALSE;
   return TRUE;
}
static gboolean rr_gtk_compound_open_definition(rr_gtk_compound_workbench_t *w,
    const char *definition,gboolean push) {
   if(!definition || !*definition || !rr_compound_catalog_graph(w->catalog,definition))
      return FALSE;
   if(!rr_gtk_compound_publish_draft(w)) return FALSE;
   if(push && *w->current)
      g_ptr_array_add(w->parents,g_strdup(w->current));
   rr_compound_graph_free(w->draft);
   w->draft=rr_compound_graph_clone(rr_compound_catalog_graph(w->catalog,definition));
   if(!w->draft) return FALSE;
   g_strlcpy(w->current,definition,sizeof(w->current));
   w->modified=FALSE;
   rrui_gtk_patch_editor_t *e=rrui_gtk_patch_editor_get(w->canvas);
   if(e) rrui_patch_selection_clear(&e->selection);
   rr_gtk_compound_refresh(w);
   return TRUE;
}
static bool rr_gtk_compound_is_compound(const char *id,void *user) {
   rr_gtk_compound_workbench_t *w=user;
   for(size_t i=0;w->draft && i<rr_compound_graph_node_count(w->draft);i++) {
      rr_compound_node_view_t n;
      if(rr_compound_graph_node_at(w->draft,i,&n) &&
         n.compound && !strcmp(id,n.instance_id)) return true;
   }
   return false;
}
static bool rr_gtk_compound_inside(void *user) {
   rr_gtk_compound_workbench_t *w=user;
   return w->parents && w->parents->len>0;
}
static bool rr_gtk_compound_writable(void *user) {
   rr_gtk_compound_workbench_t *w=user;
   return w->writable;
}
static bool rr_gtk_compound_command(rrui_gtk_patch_command_t command,
   const char *id,double x,double y,void *user) {
   (void)x;(void)y;
   rr_gtk_compound_workbench_t *w=user;
   if(command==RRUI_GTK_PATCH_COMPOUND_EXIT) {
      if(!w->parents->len) return false;
      char *parent=g_strdup(g_ptr_array_index(w->parents,w->parents->len-1));
      gboolean ok=rr_gtk_compound_open_definition(w,parent,FALSE);
      if(ok) g_ptr_array_remove_index(w->parents,w->parents->len-1);
      g_free(parent);
      return !!ok;
   }
   if(!id) return false;
   for(size_t i=0;w->draft && i<rr_compound_graph_node_count(w->draft);i++) {
      rr_compound_node_view_t n={0};
      if(!rr_compound_graph_node_at(w->draft,i,&n) || strcmp(id,n.instance_id) || !n.compound)
         continue;
      char definition[RR_COMPOUND_NAME_MAX];
      g_strlcpy(definition,n.definition_id,sizeof(definition));
      if(command==RRUI_GTK_PATCH_COMPOUND_ENTER ||
         command==RRUI_GTK_PATCH_COMPOUND_EDIT_DEFINITION)
         return !!rr_gtk_compound_open_definition(w,definition,TRUE);
      if(command==RRUI_GTK_PATCH_COMPOUND_EDIT_LABEL && w->writable) {
         gchar *label=rr_gtk_compound_ask(w,"Edit Instance Label",
            "Label for this IC placement only",
            n.label && *n.label?n.label:n.definition_id);
         if(!label)return false;
         bool ok=rr_compound_graph_set_instance_label(w->draft,id,label);
         if(ok) {
            w->modified=TRUE;
            rr_gtk_compound_refresh(w);
         } else rr_gtk_compound_alert(w,"Invalid IC instance label");
         g_free(label);
         return ok;
      }
      if(command==RRUI_GTK_PATCH_COMPOUND_INDEPENDENT && w->writable) {
         gchar *name=rr_gtk_compound_ask(w,"Make Independent Copy",
             "New unique definition ID","user.radio.copy");
         if(!name) return false;
         const rr_compound_graph_t *original=rr_compound_catalog_graph(w->catalog,definition);
         rr_compound_graph_t *copy=rr_compound_graph_clone(original);
         char error[256]={0};
         bool ok=copy && rr_compound_catalog_publish(w->catalog,name,1,copy,error,sizeof(error));
         if(!ok) rr_compound_graph_free(copy);
         if(ok) ok=rr_compound_graph_retarget_instance(w->draft,id,name);
         if (ok) {
            w->modified=TRUE;
            rr_gtk_compound_refresh(w);
         }
         else rr_gtk_compound_alert(w,*error?error:"Unable to copy compound definition");
         g_free(name);
         return ok;
      }
   }
   return false;
}
static bool rr_gtk_compound_collapse(const char *const *ids,size_t count,void *user) {
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft || count<1 ||
      rr_compound_graph_page_type(w->draft)!=RR_COMPOUND_PAGE_GRAPH) return false;
   gchar *definition=rr_gtk_compound_ask(w,"Collapse Selection",
      "New reusable definition ID","user.radio.module");
   if(!definition) return false;
   gchar *instance=rr_gtk_compound_ask(w,"Compound Instance",
      "Instance ID on this schematic","module0");
   char error[256]={0};
   bool ok=instance && rr_compound_graph_collapse_selection(w->catalog,&w->draft,
       ids,count,definition,instance,1,error,sizeof(error));
   if (ok) {
      w->modified=TRUE;
      rr_gtk_compound_refresh(w);
   }
   else rr_gtk_compound_alert(w,*error?error:"Selection cannot be collapsed");
   g_free(instance);g_free(definition);
   return ok;
}
static void rr_gtk_compound_new(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !rr_gtk_compound_publish_draft(w)) return;
   gchar *name=rr_gtk_compound_ask(w,"New Compound","Definition ID","user.radio.module");
   if(!name) return;
   GtkWidget *dlg=gtk_dialog_new_with_buttons("Page Execution Type",
      GTK_WINDOW(w->window),GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Create",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *type_combo=gtk_combo_box_text_new();
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(type_combo),"Graph — native RustyRig blocks");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(type_combo),"GStreamer — GStreamer and LV2 effects (one pipeline)");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(type_combo),"GNU Radio — GNU Radio blocks only");
   gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(type_combo),"LV2 — native rrlv2dsp subprocess page");
   gtk_combo_box_set_active(GTK_COMBO_BOX(type_combo),0);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))),
                      type_combo,FALSE,FALSE,12);
   gtk_widget_show_all(dlg);
   gint selected=gtk_dialog_run(GTK_DIALOG(dlg))==GTK_RESPONSE_ACCEPT ?
      gtk_combo_box_get_active(GTK_COMBO_BOX(type_combo)) : -1;
   gtk_widget_destroy(dlg);
   if (selected<0) {
      g_free(name);
      return;
   }
   rr_compound_graph_t *g=rr_compound_graph_new();
   char error[256]={0};
   bool ok=g && rr_compound_graph_set_page_type(g,
                   (rr_compound_page_type_t)selected) &&
                   rr_compound_catalog_publish(w->catalog,name,1,g,error,sizeof(error));
   if(!ok) rr_compound_graph_free(g);
   if(ok) rr_gtk_compound_open_definition(w,name,FALSE);
   else rr_gtk_compound_alert(w,*error?error:"Invalid or duplicate definition ID");
   g_free(name);
}
static void rr_gtk_compound_choose(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   GtkWidget *dlg=gtk_dialog_new_with_buttons("Open Compound Definition",
      GTK_WINDOW(w->window),GTK_DIALOG_MODAL,"_Cancel",GTK_RESPONSE_CANCEL,
      "_Open",GTK_RESPONSE_ACCEPT,NULL);
   GtkWidget *list=gtk_combo_box_text_new();
   for(size_t i=0;i<rr_compound_catalog_definition_count(w->catalog);i++) {
      const char *name=rr_compound_catalog_definition_at(w->catalog,i);
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(list),name);
   }
   gtk_combo_box_set_active(GTK_COMBO_BOX(list),0);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))),list,
                      FALSE,FALSE,12);
   gtk_widget_show_all(dlg);
   if(gtk_dialog_run(GTK_DIALOG(dlg))==GTK_RESPONSE_ACCEPT) {
      gchar *name=gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(list));
      if(name) rr_gtk_compound_open_definition(w,name,FALSE);
      g_free(name);
   }
   gtk_widget_destroy(dlg);
}
static inline guint rr_gtk_compound_install_pad_descriptors(rr_compound_graph_t *graph,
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
/* Root graph adapters are typed declarations only. The process source is
 * an existing core numeric control or normalized MIDI port, never an
 * implicitly created physical device or audio/PTT transport. */
static void rr_gtk_compound_add_core_source(rr_gtk_compound_workbench_t *w,
                                            gboolean midi) {
   if(!w || !w->writable || !w->draft ||
      rr_compound_graph_page_type(w->draft)!=RR_COMPOUND_PAGE_GRAPH)return;
   gchar *id=rr_gtk_compound_ask(w,midi?"MIDI Event Source":"Numeric CV Source",
      midi?"Existing MIDI source: midi.<alias>.ch<1-16>":
           "Existing numeric graph source ID (e.g. control.<name>)",
      midi?"midi.keys.ch1":"control.myknob");
   if(!id)return;
   const char *plugin=midi?"rr-core:midi":"rr-core:number";
   const char *pin=midi?"midi":"value";
   const uint32_t signal=midi?9u:2u; /* shared RR_SIGNAL_MIDI/NUMBER ABI */
   gboolean ok=rr_compound_graph_add_native(w->draft,id,plugin,"rr-core");
   if(ok && !rr_compound_graph_add_port(w->draft,id,pin,signal,0,TRUE,FALSE)) {
      rr_compound_graph_remove_instance(w->draft,id);
      ok=FALSE;
   }
   if(ok) {
      rr_compound_graph_set_position(w->draft,id,320.,
         80.+180.*rr_compound_graph_node_count(w->draft));
      w->modified=TRUE;rr_gtk_compound_refresh(w);
   } else rr_gtk_compound_alert(w,
       "Could not register source: duplicate or invalid source identity.");
   g_free(id);
}
static void rr_gtk_compound_add_cv_source(GtkMenuItem *button,gpointer user) {
   (void)button;rr_gtk_compound_add_core_source(user,FALSE);
}
static void rr_gtk_compound_add_midi_source(GtkMenuItem *button,gpointer user) {
   (void)button;rr_gtk_compound_add_core_source(user,TRUE);
}
static void rr_gtk_compound_add_native(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   gchar *id=rr_gtk_compound_ask(w,"Add Primitive","Instance ID","filter0");
   if(!id) return;
   const rr_compound_page_type_t type=rr_compound_graph_page_type(w->draft);
   const char *provider_name=type==RR_COMPOUND_PAGE_GNURADIO?"gr":
                             type==RR_COMPOUND_PAGE_GSTREAMER?"gst":
                             type==RR_COMPOUND_PAGE_LV2?"lv2":"rr-core";
   gchar *plugin=rr_gtk_compound_ask(w,"Add Primitive","Provider plugin ID",
                             type==RR_COMPOUND_PAGE_GNURADIO?"gr:filter":
                             type==RR_COMPOUND_PAGE_GSTREAMER?"gst:audioconvert":
                             type==RR_COMPOUND_PAGE_LV2?"lv2:plugin":
                             "rr-core:processor");
   gchar *provider=g_strdup(provider_name);
   gboolean ok=plugin && provider && rr_compound_graph_add_native(w->draft,id,plugin,provider);
   if(ok) {
      rr_compound_graph_set_position(w->draft,id,320.,80.+180.*rr_compound_graph_node_count(w->draft));
      if(w->remote_host && w->pad_lookup && type!=RR_COMPOUND_PAGE_GRAPH &&
         plugin && g_str_has_prefix(plugin,provider_name) &&
         plugin[strlen(provider_name)]==':') {
         gchar *pads=w->pad_lookup(plugin+strlen(provider_name)+1,provider_name,w->user);
         if(pads) {
            rr_gtk_compound_install_pad_descriptors(w->draft,id,pads,2);
            g_free(pads);
         }
      }
      w->modified=TRUE;rr_gtk_compound_refresh(w);
   } else rr_gtk_compound_alert(w,"Could not add primitive: invalid or duplicate instance ID");
   g_free(id);g_free(plugin);g_free(provider);
}

/* Local fwdsp inventory supplies provider metadata. The compound catalog
 * stores factory IDs, never in-process GstElement pointers. The
 * worker must revalidate these factories on its own host. */
static gboolean rr_gtk_compound_gst_visible(GtkTreeModel *model,GtkTreeIter *iter,gpointer user) {
   GtkEntry *search=GTK_ENTRY(user);
   const char *query=gtk_entry_get_text(search);
   if(!query || !*query) return TRUE;
   gchar *name=NULL,*klass=NULL,*description=NULL;
   gtk_tree_model_get(model,iter,0,&name,1,&klass,2,&description,-1);
   gchar *needle=g_utf8_casefold(query,-1);
   gchar *n=g_utf8_casefold(name?name:"",-1);
   gchar *k=g_utf8_casefold(klass?klass:"",-1);
   gchar *d=g_utf8_casefold(description?description:"",-1);
   gboolean match=strstr(n,needle)||strstr(k,needle)||strstr(d,needle);
   g_free(name);g_free(klass);g_free(description);
   g_free(needle);g_free(n);g_free(k);g_free(d);
   return match;
}
static void rr_gtk_compound_gst_search(GtkEditable *editable,gpointer user) {
   (void)editable;
   gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(user));
}
typedef struct {
   GtkListStore *store;
   gboolean lv2_only;
} rr_gtk_compound_factory_filter_t;
static bool rr_gtk_compound_gst_collect(const rr_audio_gst_factory_info_t *factory,void *user) {
   rr_gtk_compound_factory_filter_t *selection=user;
   if(selection->lv2_only &&
      (!factory->klass || !strstr(factory->klass,"LV2"))) return true;
   GtkListStore *store=selection->store;
   GtkTreeIter iter;
   gtk_list_store_append(store,&iter);
   gtk_list_store_set(store,&iter,
      0,factory->factory,
      1,factory->klass?factory->klass:"",
      2,factory->description?factory->description:"",-1);
   return true;
}
static gchar *rr_gtk_compound_gst_choose(rr_gtk_compound_workbench_t *w,
   gboolean lv2_only) {
   GError *error = NULL;
   GKeyFile *catalog = rr_audio_gst_catalog_snapshot(&error);
   if (!catalog) {
      rr_gtk_compound_alert(w, error ? error->message : "fwdsp catalog is unavailable");
      g_clear_error(&error);
      return NULL;
   }
   g_key_file_unref(catalog);
   GtkWidget *dlg=gtk_dialog_new_with_buttons(
       lv2_only?"LV2 Effect (GStreamer)":"GStreamer Element",GTK_WINDOW(w->window),
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Add",GTK_RESPONSE_ACCEPT,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg),620,440);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   GtkWidget *search=gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(search),
       lv2_only?"Search installed GStreamer LV2 effects":"Search installed GStreamer elements");
   gtk_box_pack_start(GTK_BOX(area),search,FALSE,FALSE,5);
   GtkListStore *store=gtk_list_store_new(3,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_STRING);
   /* Identical host-neutral discovery API to rrserver's published
    * element inventory. No separate GTK-side registry interpretation. */
   rr_gtk_compound_factory_filter_t selection={.store=store,.lv2_only=lv2_only};
   rr_audio_gst_factory_foreach(rr_gtk_compound_gst_collect,&selection);
   GtkTreeModel *filter=gtk_tree_model_filter_new(GTK_TREE_MODEL(store),NULL);
   gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(filter),
      rr_gtk_compound_gst_visible,search,NULL);
   g_signal_connect(search,"changed",G_CALLBACK(rr_gtk_compound_gst_search),filter);
   GtkWidget *view=gtk_tree_view_new_with_model(filter);
   GtkCellRenderer *renderer=gtk_cell_renderer_text_new();
   gtk_tree_view_append_column(GTK_TREE_VIEW(view),
      gtk_tree_view_column_new_with_attributes("Factory",renderer,"text",0,NULL));
   gtk_tree_view_append_column(GTK_TREE_VIEW(view),
      gtk_tree_view_column_new_with_attributes("Category",renderer,"text",1,NULL));
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_widget_set_vexpand(scroll,TRUE);
   gtk_container_add(GTK_CONTAINER(scroll),view);
   gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,4);
   gtk_widget_show_all(dlg);
   gchar *chosen=NULL;
   if(gtk_dialog_run(GTK_DIALOG(dlg))==GTK_RESPONSE_ACCEPT) {
      GtkTreeModel *model=NULL;
      GtkTreeIter iter;
      if(gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(view)),
                                         &model,&iter))
         gtk_tree_model_get(model,&iter,0,&chosen,-1);
   }
   gtk_widget_destroy(dlg);
   g_object_unref(filter);
   g_object_unref(store);
   return chosen;
}
/* Discover actual static GStreamer pad templates without instantiating a
 * processing element. REQUEST templates (notably tee.src_%u) are expanded
 * into explicitly named pads so two branches are separately wireable.
 * The destination fwdsp worker must revalidate pads against its registry.
 * ANY caps are admitted for the page's PCM domain; no format conversion
 * or connection is implied by the presence of these sockets. */
typedef struct {
   rr_compound_graph_t *graph;
   const char *instance;
   guint request_count, added;
} rr_gtk_compound_pad_scan_t;

static bool rr_gtk_compound_gst_pad(const rr_audio_gst_pad_info_t *pad, void *user) {
   rr_gtk_compound_pad_scan_t *scan = user;
   if (!pad->request) {
      if (!strchr(pad->name_template, '%') &&
          rr_compound_graph_add_port(scan->graph, scan->instance, pad->name_template,
             pad->signal_type, 0, pad->output, FALSE)) {
         scan->added++;
      }
      return true;
   }
   const char *marker = strstr(pad->name_template, "%u");
   if (!marker) {
      marker = strstr(pad->name_template, "%d");
   }
   if (!marker || strchr(marker + 2, '%') ||
       memchr(pad->name_template, '%', marker - pad->name_template)) {
      return true;
   }
   for (guint n = 0; n < MIN(scan->request_count, 16u); n++) {
      gchar *name = g_strdup_printf("%.*s%u%s",
         (int)(marker - pad->name_template), pad->name_template, n, marker + 2);
      if (rr_compound_graph_add_port(scan->graph, scan->instance, name,
            pad->signal_type, 0, pad->output, FALSE)) {
         scan->added++;
      }
      g_free(name);
   }
   return true;
}

static guint rr_gtk_compound_gst_discover_ports(rr_compound_graph_t *graph,
   const char *instance, const char *factory, guint request_count) {
   if (!graph || !instance || !factory) {
      return 0;
   }
   rr_gtk_compound_pad_scan_t scan = {
      .graph = graph, .instance = instance, .request_count = request_count
   };
   rr_audio_gst_pad_foreach(factory, rr_gtk_compound_gst_pad, &scan);
   return scan.added;
}
static void rr_gtk_compound_add_gst_factory(rr_gtk_compound_workbench_t *w,
   gboolean lv2_only) {
   if(!w->writable || !w->draft) return;
   if(rr_compound_graph_page_type(w->draft)!=RR_COMPOUND_PAGE_GSTREAMER &&
      !(lv2_only && rr_compound_graph_page_type(w->draft)==RR_COMPOUND_PAGE_LV2)) {
      rr_gtk_compound_alert(w,"GStreamer elements require a GStreamer page. Native LV2 effects run on an LV2 page through rrlv2dsp.");
      return;
   }
   const gboolean native_lv2=lv2_only &&
      rr_compound_graph_page_type(w->draft)==RR_COMPOUND_PAGE_LV2;
   gchar *factory=native_lv2?
      rr_gtk_compound_choose_native_lv2(w):
      w->remote_host?
      rr_gtk_compound_ask(w,
         lv2_only?"Remote LV2 Effect":"Remote GStreamer Element",
         "Factory from selected server GStreamer catalog",
         lv2_only?"lsp-plug-in-plugins-lv2-gate-lr":"tee"):
      rr_gtk_compound_gst_choose(w,lv2_only);
   if(!factory) return;
   gchar *remote_pads=!native_lv2 && w->remote_host && w->pad_lookup?
      w->pad_lookup(factory,"gst",w->user):NULL;
   if(!native_lv2 && w->remote_host && !remote_pads) {
      rr_gtk_compound_alert(w,"Factory not in selected server catalog. Refresh Remote Add and reopen workbench.");
      g_free(factory);
      return;
   }
   gchar *id=rr_gtk_compound_ask(w,
      lv2_only?"Add LV2 Effect":"Add GStreamer Element","Stable instance ID",
      native_lv2?"lv2_effect":factory);
   if(id) {
      unsigned native_rate=0;
      gboolean instrument=FALSE;
      if(native_lv2) {
         gchar *kind=rr_gtk_compound_ask(w,"LV2 Role",
            "Instrument/generator with no PCM audio input? yes/no","no");
         if(!kind) {
            g_free(id);g_free(factory);g_free(remote_pads);
            return;
         }
         instrument=!strcmp(kind,"yes");
         if(strcmp(kind,"no") && !instrument) {
            rr_gtk_compound_alert(w,"Enter yes or no for LV2 instrument role.");
            g_free(kind);g_free(id);g_free(factory);g_free(remote_pads);
            return;
         }
         g_free(kind);
         gchar *requested=rr_gtk_compound_ask(w,"Native LV2 Audio Clock",
            "PCM rate in Hz: 16000, 44100, or 48000 (no implicit default)","");
         char *end=NULL;
         unsigned long parsed=requested?strtoul(requested,&end,10):0;
         if(requested && end && !*end &&
            (parsed==16000 || parsed==44100 || parsed==48000))
            native_rate=(unsigned)parsed;
         g_free(requested);
         if(!native_rate) {
            rr_gtk_compound_alert(w,
               "Native LV2 requires a resolved PCM clock (16000/44100/48000 Hz).");
            g_free(id);g_free(factory);g_free(remote_pads);
            return;
         }
      }
      gchar *plugin=g_strdup_printf("%s:%s",lv2_only?"lv2":"gst",factory);
      if(rr_compound_graph_add_native(w->draft,id,plugin,lv2_only?"lv2":"gst")) {
         rr_compound_graph_set_position(w->draft,id,320.,
            80.+180.*rr_compound_graph_node_count(w->draft));
         /* tee creates two independent src_0/src_1 sockets initially.
          * Further REQUEST pads can be discovered without replacing wires. */
         if(native_lv2) {
            /* Normal effects have mono PCM IN/OUT. A synthesizer has
             * PCM OUT only and is clocked independently by rrlv2dsp.
             * Actual LV2 port availability is checked before READY. */
            if(!instrument)
               rr_compound_graph_add_port(w->draft,id,"sink",3,
                                          native_rate,FALSE,FALSE);
            rr_compound_graph_add_port(w->draft,id,"src",3,
                                       native_rate,TRUE,FALSE);
            /* Discover actual LV2 control/CV/Atom port symbols from the
             * isolated native worker, not GStreamer or Lilv in GTK.
             * Exposing them outside still requires INSIDE/Expose Pin. */
            gchar *ports=rr_gtk_compound_native_lv2_describe(factory);
            if(ports) {
               gchar **lines=g_strsplit(ports,"\n",-1);
               for(guint i=0;lines[i];i++) {
                  gchar **fields=g_strsplit(lines[i],"\t",3);
                  if(fields[0] && fields[1] && fields[2] &&
                     (!strcmp(fields[1],"in") ||
                      !strcmp(fields[1],"out"))) {
                     const gboolean output=!strcmp(fields[1],"out");
                     guint signal=0;
                     const char *prefix=NULL;
                     if(!strcmp(fields[0],"number")) {
                        signal=2;prefix="cv:";
                     } else if(!strcmp(fields[0],"midi")) {
                        signal=9;prefix="midi:";
                     }
                     if(prefix && fields[2][0]) {
                        gchar *pin=g_strconcat(prefix,fields[2],NULL);
                        (void)rr_compound_graph_add_port(w->draft,id,pin,
                                         signal,0,output,FALSE);
                        g_free(pin);
                     }
                  }
                  g_strfreev(fields);
               }
               g_strfreev(lines);g_free(ports);
            }
         } else if(w->remote_host)
            rr_gtk_compound_install_pad_descriptors(w->draft,id,remote_pads,2);
         else
            rr_gtk_compound_gst_discover_ports(w->draft,id,factory,2);
         w->modified=TRUE;
         rr_gtk_compound_refresh(w);
      } else rr_gtk_compound_alert(w,
         "Could not add element: duplicate instance, invalid factory, or incompatible page");
      g_free(plugin);
   }
   g_free(id);
   g_free(factory);
   g_free(remote_pads);
}
static void rr_gtk_compound_add_gstreamer(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_add_gst_factory(user,FALSE);
}
static void rr_gtk_compound_add_lv2(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_add_gst_factory(user,TRUE);
}
static void rr_gtk_compound_discover_pins(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft ||
      rr_compound_graph_page_type(w->draft)!=RR_COMPOUND_PAGE_GSTREAMER) return;
   gchar *instance=rr_gtk_compound_ask(w,"Discover GStreamer Pins",
      "Existing block instance ID","element_1");
   if(!instance) return;
   gchar *requested=rr_gtk_compound_ask(w,"Discover GStreamer Pins",
      "REQUEST pads per template (0-16; tee normally uses 2)","2");
   char *end=NULL;
   unsigned long count=requested?strtoul(requested,&end,10):17;
   if(!requested || !end || *end || count>16) {
      rr_gtk_compound_alert(w,"REQUEST pad count must be 0-16.");
   } else {
      for(size_t i=0;i<rr_compound_graph_node_count(w->draft);i++) {
         rr_compound_node_view_t n={0};
         if(!rr_compound_graph_node_at(w->draft,i,&n) ||
            strcmp(n.instance_id,instance) || n.compound || !n.plugin_id ||
            (strncmp(n.plugin_id,"gst:",4) && strncmp(n.plugin_id,"lv2:",4))) continue;
         guint added=0;
         if(w->remote_host) {
            gchar *pads=w->pad_lookup?
               w->pad_lookup(n.plugin_id+4,"gst",w->user):NULL;
            if(pads) {
               added=rr_gtk_compound_install_pad_descriptors(w->draft,
                  instance,pads,(guint)count);
               g_free(pads);
            }
         } else {
            added=rr_gtk_compound_gst_discover_ports(w->draft,instance,
               n.plugin_id+4,(guint)count);
         }
         if (added) {
            w->modified=TRUE;
            rr_gtk_compound_refresh(w);
         }
         else rr_gtk_compound_alert(w,
            "No new supported PCM pins; inspect this factory's templates.");
         break;
      }
   }
   g_free(requested);g_free(instance);
}
static void rr_gtk_compound_add_instance(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   /* Suggest an unused stable ID so multiple placements of the same
    * definition do not immediately collide with the first child0. */
   guint next=0;
   for(;;next++) {
      gchar *candidate=g_strdup_printf("child%u",next);
      gboolean used=FALSE;
      for(size_t i=0;i<rr_compound_graph_node_count(w->draft);i++) {
         rr_compound_node_view_t node;
         if(rr_compound_graph_node_at(w->draft,i,&node) &&
            !strcmp(node.instance_id,candidate)) {used=TRUE;break;}
      }
      if(!used) {
         gchar *id=rr_gtk_compound_ask(w,"Insert Complex Block","Instance ID",candidate);
         g_free(candidate);
         if(!id) return;
         gchar *definition=rr_gtk_compound_ask(w,"Insert Complex Block",
                                               "Existing definition ID","user.radio.module");
         if(!definition) {g_free(id);return;}
         gboolean ok=rr_compound_catalog_graph(w->catalog,definition) &&
            rr_compound_graph_add_instance(w->draft,id,definition);
         if(ok) {
            w->modified=TRUE;
            rr_gtk_compound_refresh(w);
         } else rr_gtk_compound_alert(w,"Cannot insert compound: check definition and instance IDs");
         g_free(id);g_free(definition);
         return;
      }
      g_free(candidate);
      if(next==G_MAXUINT) return;
   }
}
static void rr_gtk_compound_add_port(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   gchar *node=rr_gtk_compound_ask(w,"Port","Primitive instance ID","filter0");
   if(!node) return;
   gchar *type=rr_gtk_compound_ask(w,"Port",
      "Signal ID: 1 BOOL, 2 NUMBER/CV, 3 PCM, 4 SERIAL, 5 SPECTRUM, 6 STRING, 7 IQ, 8 REAL, 9 MIDI; 4097 MESSAGE/RPC. Other registered types use their numeric IDs.","3");
   char *end=NULL;
   unsigned long t=type?strtoul(type,&end,10):0;
   gboolean ok=type && end && !*end && t>=1 && t<=65535;
   gchar *port=rr_gtk_compound_ask(w,"Port",
      t==2 && rr_compound_graph_page_type(w->draft)==RR_COMPOUND_PAGE_LV2?
        "Stable CV pin ID: cv:<LV2 port symbol>":
      t==9 && rr_compound_graph_page_type(w->draft)==RR_COMPOUND_PAGE_LV2?
        "Stable MIDI pin ID: midi:<LV2 Atom port symbol>":"Stable pin ID (existing PCM input edits mixing)",
      t==2?"cv:cutoff":t==9?"midi:input":t==3?"sink":"iq_in");
   gchar *rate=rr_gtk_compound_ask(w,"Port",
      "Sample rate Hz (0 for event, scalar and message signals)",
      t==3||t==7||t==8?"48000":"0");
   gchar *direction=rr_gtk_compound_ask(w,"Port","Direction: input or output","input");
   unsigned long hz=0;
   if(ok) {
      end=NULL;hz=rate?strtoul(rate,&end,10):0;
      ok=rate && end && !*end && hz<=192000;
      if(ok && t!=3 && t!=5 && t!=7 && t!=8 && hz)ok=FALSE;
   }
   gboolean output=direction && !strcmp(direction,"output");
   gboolean input=direction && !strcmp(direction,"input");
   gchar *mix=NULL;
   if(ok && input)mix=rr_gtk_compound_ask(w,"Input Fan-In",
      "Allow multiple same-type producers on this pin? yes/no (only if the execution backend supports combining this signal)","no");
   gboolean allow_mix=mix && !strcmp(mix,"yes");
   if(ok && port && (input || output) &&
      (!mix || allow_mix || !strcmp(mix,"no"))) {
      ok=rr_compound_graph_add_port(w->draft,node,port,(guint32)t,
                                    (guint32)hz,output,allow_mix);
      /* Editing an input must not delete/recreate its stable socket
       * or incident cables. The core refuses disabling an active join. */
      if(!ok && input) {
         /* A reused socket may update fan-in only when the selected type
          * and clock still match that socket. Never let a failed Add Pin
          * silently mutate a different signal contract. */
         for(size_t i=0;i<rr_compound_graph_port_count(w->draft);i++) {
            rr_compound_port_view_t old={0};
            if(rr_compound_graph_port_at(w->draft,i,&old) &&
               !strcmp(old.node_id,node) && !strcmp(old.port_id,port) &&
               !old.output && old.signal_type==(guint32)t &&
               old.rate_hz==(guint32)hz) {
               ok=rr_compound_graph_set_input_mix(w->draft,node,port,allow_mix);
               break;
            }
         }
      }
   } else ok=FALSE;
   g_free(mix);
   if (ok) {
      w->modified=TRUE;
      rr_gtk_compound_refresh(w);
   }
   else rr_gtk_compound_alert(w,"Invalid or duplicate typed port");
   g_free(node);g_free(port);g_free(type);g_free(rate);g_free(direction);
}
static void rr_gtk_compound_add_wire(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   gchar *source=rr_gtk_compound_ask(w,"Wire","Source block","filter0");
   if(!source) return;
   gchar *out=rr_gtk_compound_ask(w,"Wire","Source output pin","out");
   gchar *target=rr_gtk_compound_ask(w,"Wire","Destination block","demod0");
   gchar *in=rr_gtk_compound_ask(w,"Wire","Destination input pin","in");
   gboolean ok=out && target && in &&
      rr_compound_graph_connect(w->draft,w->catalog,source,out,target,in);
   if (ok) {
      w->modified=TRUE;
      rr_gtk_compound_refresh(w);
   }
   else rr_gtk_compound_alert(w,"Wire rejected: incompatible types/rates or occupied input");
   g_free(source);g_free(out);g_free(target);g_free(in);
}
static void rr_gtk_compound_expose(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   gchar *node=rr_gtk_compound_ask(w,"Expose Pin","Internal block","filter0");
   if(!node) return;
   gchar *pin=rr_gtk_compound_ask(w,"Expose Pin","Internal pin","iq_in");
   gchar *public_id=rr_gtk_compound_ask(w,"Expose Pin","External stable pin ID","iq");
   gchar *direction=rr_gtk_compound_ask(w,"Expose Pin","External direction: input or output","input");
   gboolean ok=pin && public_id && direction &&
      (!strcmp(direction,"input")||!strcmp(direction,"output")) &&
      rr_compound_graph_expose(w->draft,w->catalog,public_id,
                               !strcmp(direction,"output"),node,pin);
   if (ok) {
      w->modified=TRUE;
      rr_gtk_compound_refresh(w);
   }
   else rr_gtk_compound_alert(w,"Cannot expose pin: unknown internal pin or conflicting interface");
   g_free(node);g_free(pin);g_free(public_id);g_free(direction);
}
static void rr_gtk_compound_expose_property(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !w->draft) return;
   gchar *node=rr_gtk_compound_ask(w,"Expose Property","Internal block","filter0");
   if(!node) return;
   gchar *property=rr_gtk_compound_ask(w,"Expose Property",
      "Existing provider property (for example bandwidth)","bandwidth");
   gchar *public_id=rr_gtk_compound_ask(w,"Expose Property",
      "Public property name","bandwidth");
   gboolean ok=property && public_id &&
       rr_compound_graph_expose_property(w->draft,public_id,node,property);
   if (ok) {
      w->modified=TRUE;
      rr_gtk_compound_refresh(w);
   }
   else rr_gtk_compound_alert(w,
      "Property alias rejected. The provider remains the sole owner of its typed descriptor.");
   g_free(node);g_free(property);g_free(public_id);
}
static void rr_gtk_compound_back(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_command(RRUI_GTK_PATCH_COMPOUND_EXIT,NULL,0.,0.,user);
}
/* Pure compile of the saved page's native blocks and explicit pin wires.
 * No DSP worker is launched and the config pipeline interface stays valid. */
static void rr_gtk_compound_preview_pipeline(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w || !w->draft) return;
   if(rr_compound_graph_page_type(w->draft)!=RR_COMPOUND_PAGE_GSTREAMER) {
      rr_gtk_compound_alert(w,"Open a GStreamer definition to generate a pipeline.");
      return;
   }
   const char *imported=rr_compound_graph_import_source(w->draft);
   char *pipeline=NULL;
   if(imported) {
      /* The imported graph displays real factory/pad wiring, but the
       * current model cannot yet reserialize every property and caps.
       * Never present a lossy reconstruction as an executable pipeline. */
      pipeline=g_strdup(imported);
   } else {
      char error[256]={0};
      rr_compound_plan_t *plan=rr_compound_plan_build(w->catalog,w->draft,
         error,sizeof(error));
      if(!plan) {
         rr_gtk_compound_alert(w,*error?error:"Graph compilation failed.");
         return;
      }
      pipeline=rr_gst_pipeline_generate(plan,error,sizeof(error));
      rr_compound_plan_free(plan);
      if(!pipeline) {
         rr_gtk_compound_alert(w,*error?error:"Cannot generate a GStreamer pipeline.");
         return;
      }
   }
   GtkWidget *dlg=gtk_dialog_new_with_buttons(
      imported?"Original Codec Configuration (reference)":"Generated GStreamer Pipeline",
      GTK_WINDOW(w->window),
      GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Close",GTK_RESPONSE_CLOSE,"_Copy",GTK_RESPONSE_APPLY,
      "_Export…",GTK_RESPONSE_YES,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dlg),740,240);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dlg));
   GtkWidget *label=gtk_label_new(imported?
      "Exact imported launch text; the displayed graph is a non-executing draft. "
      "Element properties/caps are not yet round-trip editable. "
      "Edits to the graph do not modify this archived source.":
      "From explicit graph wires. Preview only; no DSP worker is started.");
   gtk_label_set_xalign(GTK_LABEL(label),0.);
   gtk_box_pack_start(GTK_BOX(area),label,FALSE,FALSE,8);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_widget_set_vexpand(scroll,TRUE);
   GtkWidget *view=gtk_text_view_new();
   gtk_text_view_set_editable(GTK_TEXT_VIEW(view),FALSE);
   gtk_text_view_set_monospace(GTK_TEXT_VIEW(view),TRUE);
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view),GTK_WRAP_WORD_CHAR);
   gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)),
      pipeline,-1);
   gtk_container_add(GTK_CONTAINER(scroll),view);
   gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,5);
   gtk_widget_show_all(area);
   const gint action=gtk_dialog_run(GTK_DIALOG(dlg));
   if(action==GTK_RESPONSE_APPLY)
      gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
         pipeline,-1);
   else if(action==GTK_RESPONSE_YES) {
      GtkWidget *save=gtk_file_chooser_dialog_new("Export GStreamer Pipeline",
         GTK_WINDOW(dlg),GTK_FILE_CHOOSER_ACTION_SAVE,
         "_Cancel",GTK_RESPONSE_CANCEL,"_Save",GTK_RESPONSE_ACCEPT,NULL);
      gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(save),TRUE);
      gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(save),"pipeline.gst");
      if(gtk_dialog_run(GTK_DIALOG(save))==GTK_RESPONSE_ACCEPT) {
         char *filename=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(save));
         GError *write_error=NULL;
         if(!filename || !g_file_set_contents(filename,pipeline,-1,&write_error)) {
            rr_gtk_compound_alert(w,write_error?
               write_error->message:"Unable to export pipeline.");
            g_clear_error(&write_error);
         }
         g_free(filename);
      }
      gtk_widget_destroy(save);
   }
   gtk_widget_destroy(dlg);
   g_free(pipeline);
}

typedef struct { gchar *id,*launch; } rr_gtk_saved_codec_t;
static void rr_gtk_saved_codec_free(gpointer ptr) {
   rr_gtk_saved_codec_t *entry=ptr;
   if (entry) {
      g_free(entry->id);
      g_free(entry->launch);
      g_free(entry);
   }
}
static gboolean rr_gtk_saved_codec_id(const char *name) {
   if(!name || strlen(name)>90 ||
      !(g_str_has_suffix(name,".rx") || g_str_has_suffix(name,".tx")))
      return FALSE;
   const gsize length=strlen(name)-3;
   if(!length) return FALSE;
   for(gsize i=0;i<length;i++)
      if(!g_ascii_isalnum(name[i]) && name[i]!='_' && name[i]!='-')
         return FALSE;
   return TRUE;
}
/* The supplied cfg uses escaped physical line continuations, which are
 * NOT a GKeyFile multiline value. Preserve the complete GST value and
 * never infer implicit sinks, routes or codec defaults. */
static GPtrArray *rr_gtk_saved_codec_scan(const char *text,GError **error) {
   GPtrArray *found=g_ptr_array_new_with_free_func(rr_gtk_saved_codec_free);
   if(!text || strlen(text)>1024*1024) {
      g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
         "Codec configuration exceeds the 1 MiB import limit");
      g_ptr_array_unref(found);return NULL;
   }
   gchar **lines=g_strsplit(text,"\n",-1);
   gchar *current=NULL;
   GString *value=NULL;
   gboolean section=FALSE,continued=FALSE,ok=TRUE;
   for(guint i=0;lines[i] && ok;i++) {
      gchar *line=g_strstrip(lines[i]);
      if(!continued) {
         if(!*line || *line==';' || *line=='#') continue;
         if (*line=='[') {
            section=!strcmp(line,"[pipelines]");
            continue;
         }
         if(!section) continue;
         char *eq=strchr(line,'=');
         if(!eq) continue;
         *eq++=0;
         if(!rr_gtk_saved_codec_id(g_strstrip(line))) continue;
         current=g_strdup(line);
         value=g_string_new("");
         line=g_strstrip(eq);
      }
      const gsize len=strlen(line);
      continued=len && line[len-1]=='\\';
      if(continued) line[len-1]=0;
      line=g_strstrip(line);
      if(*line) {
         if(value->len) g_string_append_c(value,' ');
         g_string_append(value,line);
      }
      if(!continued) {
         if(!value->len || value->len>=8192) {
            g_set_error(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
               "%s: empty or oversized launch string",current);
            ok=FALSE;
         } else {
            for(guint k=0;k<found->len;k++) {
               const rr_gtk_saved_codec_t *e=g_ptr_array_index(found,k);
               if(!strcmp(e->id,current)) {
                  g_set_error(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
                     "%s: duplicate pipeline key",current);
                  ok=FALSE;break;
               }
            }
         }
         if(ok) {
            rr_gtk_saved_codec_t *e=g_new0(rr_gtk_saved_codec_t,1);
            e->id=g_steal_pointer(&current);
            e->launch=g_strdup(value->str);
            g_ptr_array_add(found,e);
         }
         g_clear_pointer(&current,g_free);
         g_string_free(value,TRUE);value=NULL;
      }
   }
   if(continued && ok) {
      g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
         "Unterminated codec pipeline continuation");
      ok=FALSE;
   }
   g_clear_pointer(&current,g_free);
   if(value) g_string_free(value,TRUE);
   g_strfreev(lines);
   if (!ok) {
      g_ptr_array_unref(found);
      return NULL;
   }
   return found;
}
static gboolean rr_gtk_import_has_port(rr_compound_graph_t *g,
   const char *node,const char *port,gboolean output) {
   for(size_t k=0;k<rr_compound_graph_port_count(g);k++) {
      rr_compound_port_view_t p={0};
      if(rr_compound_graph_port_at(g,k,&p) &&
         !strcmp(p.node_id,node) && !strcmp(p.port_id,port))
         return p.output==!!output;
   }
   return rr_compound_graph_add_port(g,node,port,
      RR_COMPOUND_GST_STREAM,0,output,FALSE);
}
/* Import the real Gst pad graph as an inert IC draft, not a worker recipe.
 * GST_STREAM is an opaque stream; it cannot silently become PCM signal 3.
 * The source string is archived so unsupported property/caps translation
 * cannot quietly rewrite the user's working static configuration. */
static rr_compound_graph_t *rr_gtk_import_codec_graph(const char *launch,
   GError **error, gboolean allow_partial, gboolean *incomplete) {
   if (incomplete) {
      *incomplete = FALSE;
   }
   gchar *json = rr_audio_gst_pipeline_inspect(launch, error);
   if (!json) {
      return NULL;
   }
   dict *parsed = json2dict(json);
   g_free(json);
   if (!parsed) {
      g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Invalid fwdsp pipeline graph");
      return NULL;
   }
   long long node_count = dict_get_llong(parsed, "node_count", -1);
   long long link_count = dict_get_llong(parsed, "link_count", -1);
   rr_compound_graph_t *graph = rr_compound_graph_new();
   gboolean ok = graph && node_count > 0 && node_count <= 128 &&
      link_count >= 0 && link_count <= 512 &&
      rr_compound_graph_set_page_type(graph, RR_COMPOUND_PAGE_GSTREAMER) &&
      rr_compound_graph_import_source_set(graph, launch);
   const char *names[128] = {0};
   unsigned levels[128] = {0}, columns[128] = {0};
   for (long long i = 0; ok && i < node_count; i++) {
      char key[64];
      g_snprintf(key, sizeof(key), "nodes[%lld].name", i);
      const char *name = dict_get(parsed, key, "");
      g_snprintf(key, sizeof(key), "nodes[%lld].factory", i);
      const char *factory = dict_get(parsed, key, "");
      gchar *provider = g_strdup_printf("gst:%s", factory);
      names[i] = name;
      ok = *name && *factory && rr_compound_graph_add_native(graph, name, provider, "gst");
      g_free(provider);
   }
   if (ok && node_count > 1 && link_count < node_count - 1) {
      if (incomplete) {
         *incomplete = TRUE;
      }
      if (!allow_partial) {
         ok = FALSE;
      }
   }
   unsigned from[512], to[512];
   for (long long i = 0; ok && i < link_count; i++) {
      char key[64];
      g_snprintf(key, sizeof(key), "links[%lld].src", i);
      long long src = dict_get_llong(parsed, key, -1);
      g_snprintf(key, sizeof(key), "links[%lld].dst", i);
      long long dst = dict_get_llong(parsed, key, -1);
      if (src < 0 || src >= node_count || dst < 0 || dst >= node_count) {
         ok = FALSE;
         break;
      }
      from[i] = (unsigned)src;
      to[i] = (unsigned)dst;
      g_snprintf(key, sizeof(key), "links[%lld].src_pad", i);
      const char *src_pad = dict_get(parsed, key, "");
      g_snprintf(key, sizeof(key), "links[%lld].dst_pad", i);
      const char *dst_pad = dict_get(parsed, key, "");
      ok = *src_pad && *dst_pad &&
         rr_gtk_import_has_port(graph, names[src], src_pad, TRUE) &&
         rr_gtk_import_has_port(graph, names[dst], dst_pad, FALSE) &&
         rr_compound_graph_connect(graph, NULL, names[src], src_pad, names[dst], dst_pad);
   }
   /* Arrange imported nodes by actual topology, using bounded relaxation
    * so a cyclic graph cannot trap the editor. */
   if (ok) {
      for (long long pass = 0; pass < node_count; pass++) {
         gboolean changed = FALSE;
         for (long long i = 0; i < link_count; i++) {
            unsigned level = MIN(levels[from[i]] + 1, (unsigned)node_count - 1);
            if (level > levels[to[i]]) {
               levels[to[i]] = level;
               changed = TRUE;
            }
         }
         if (!changed) {
            break;
         }
      }
      for (long long i = 0; ok && i < node_count; i++) {
         unsigned level = levels[i];
         ok = rr_compound_graph_set_position(graph, names[i],
            40. + 240. * columns[level]++, 40. + 170. * level);
      }
   }
   dict_free(parsed);
   if (!ok) {
      rr_compound_graph_free(graph);
      g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
         "Cannot represent all GStreamer elements and concrete pad wires; original configuration unchanged");
      return NULL;
   }
   return graph;
}
/* Populate the IC library from the *same* built-in recipes used by
 * headless fwdsp. No duplicated codec launch syntax or live activation.
 * Existing named definitions always take precedence. */
static guint rr_gtk_compound_add_builtin_codecs(rr_compound_catalog_t *catalog,
   gboolean inspect_local, GString *report) {
   if(!catalog) return 0;
   guint added=0;
   for(size_t i=0;i<rr_audio_codec_default_count();i++) {
      rr_audio_codec_template_t entry={0};
      if(!rr_audio_codec_default_at(i,&entry) || !entry.name || !entry.launch)
         continue;
      if(rr_compound_catalog_graph(catalog,entry.name)) continue;
      GError *parse_error=NULL;
      gboolean incomplete=FALSE;
      /* Remote pages must never claim local plugin availability. Until the
       * selected owner supports inspection RPC, retain exact source only. */
      rr_compound_graph_t *definition = inspect_local ?
         rr_gtk_import_codec_graph(entry.launch, &parse_error, TRUE, &incomplete) : NULL;
      /* Missing host plugins must not make the builtin codec name
       * disappear. Save an inert reference-only page rather than
       * fabricate links the installed GStreamer cannot resolve. */
      if(!definition) {
         definition=rr_compound_graph_new();
         if(!definition ||
            !rr_compound_graph_set_page_type(definition,RR_COMPOUND_PAGE_GSTREAMER) ||
            !rr_compound_graph_import_source_set(definition,entry.launch)) {
            rr_compound_graph_free(definition);
            definition=NULL;
         }
         incomplete=TRUE;
      }
      char reason[256]={0};
      if(definition && !rr_compound_catalog_publish(catalog,
          entry.name,1,definition,reason,sizeof(reason))) {
         rr_compound_graph_free(definition);
         definition=NULL;
      }
      if(definition) {
         added++;
         if(incomplete && report)
            g_string_append_printf(report,
               "%s: reference-only/partial graph (remote inspection, unresolved dynamic pads or missing plugins); no worker activation\n",
               entry.name);
      }
      else if(report) g_string_append_printf(report,"%s: %s\\n",entry.name,
         parse_error?parse_error->message:
         *reason?reason:"Unsupported GStreamer elements or dynamic links");
      g_clear_error(&parse_error);
   }
   return added;
}
static void rr_gtk_compound_builtin_codecs(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w || !w->writable || !rr_gtk_compound_publish_draft(w)) return;
   GString *report=g_string_new("");
   const guint added=rr_gtk_compound_add_builtin_codecs(w->catalog, !w->remote_host, report);
   if(added && (!w->draft || !*w->current)) {
      for(size_t i=0;i<rr_compound_catalog_definition_count(w->catalog);i++) {
         const char *id=rr_compound_catalog_definition_at(w->catalog,i);
         if(id && (g_str_has_suffix(id,".rx") || g_str_has_suffix(id,".tx"))) {
            (void)rr_gtk_compound_open_definition(w,id,FALSE);
            break;
         }
      }
   }
   gchar *summary=g_strdup_printf(
      "Added %u built-in codec IC page%s (PC16, Opus, Ogg/Vorbis, FLAC RX/TX). "
      "Already existing definitions were preserved. "
      "These are editable, non-executing drafts; Save to persist. "
      "Static config pipelines remain usable.\\n\\n%s",
      added,added==1?"":"s",report->str);
   rr_gtk_compound_alert(w,summary);
   g_free(summary);
   g_string_free(report,TRUE);
}
static void rr_gtk_compound_import_codecs(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w || !w->writable || !rr_gtk_compound_publish_draft(w)) return;
   if(w->remote_host) {
      rr_gtk_compound_alert(w,
         "Remote import requires server-side plugin/caps validation. Import locally, then transfer the definition to its target host.");
      return;
   }
   GtkWidget *chooser=gtk_file_chooser_dialog_new("Import Saved Codec Pipelines",
      GTK_WINDOW(w->window),GTK_FILE_CHOOSER_ACTION_OPEN,
      "_Cancel",GTK_RESPONSE_CANCEL,"_Import",GTK_RESPONSE_ACCEPT,NULL);
   if(gtk_dialog_run(GTK_DIALOG(chooser))!=GTK_RESPONSE_ACCEPT) {
      gtk_widget_destroy(chooser);return;
   }
   gchar *filename=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));
   gtk_widget_destroy(chooser);
   GError *error=NULL;
   gchar *source=NULL;
   if(!filename || !g_file_get_contents(filename,&source,NULL,&error)) {
      rr_gtk_compound_alert(w,error?error->message:"Cannot read configuration");
      g_clear_error(&error);g_free(filename);return;
   }
   g_free(filename);
   GPtrArray *entries=rr_gtk_saved_codec_scan(source,&error);
   g_free(source);
   if(!entries) {
      rr_gtk_compound_alert(w,error?error->message:"Cannot parse pipeline configuration");
      g_clear_error(&error);return;
   }
   if(!entries->len) {
      rr_gtk_compound_alert(w,"No codec.rx or codec.tx entries found in [pipelines].");
      g_ptr_array_unref(entries);return;
   }
   char *serialized=rr_compound_catalog_format(w->catalog);
   rr_compound_catalog_t *draft=serialized?
      rr_compound_catalog_parse(serialized,NULL,0):NULL;
   rr_compound_catalog_text_free(serialized);
   if(!draft) {
      rr_gtk_compound_alert(w,"Cannot create a safe import snapshot.");
      g_ptr_array_unref(entries);return;
   }
   guint overlaps=0;
   for(guint i=0;i<entries->len;i++) {
      const rr_gtk_saved_codec_t *entry=g_ptr_array_index(entries,i);
      if(rr_compound_catalog_graph(draft,entry->id)) overlaps++;
   }
   gboolean overwrite=FALSE;
   if(overlaps) {
      GtkWidget *dlg=gtk_message_dialog_new(GTK_WINDOW(w->window),
         GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
         GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
         "Replace %u existing codec IC definition%s?",overlaps,
         overlaps==1?"":"s");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
         "The configuration uses names already present in the IC library. "
         "Replacing them advances their definition revisions and affects "
         "every instance referencing those definitions. Unsupported "
         "imports preserve their previous version. "
         "Cancel leaves the existing definitions untouched while importing "
         "new names.");
      gtk_dialog_add_buttons(GTK_DIALOG(dlg),"_Keep existing",
         GTK_RESPONSE_CANCEL,"_Replace definitions",GTK_RESPONSE_ACCEPT,NULL);
      overwrite=rr_gtk_mdi_dialog_run(GTK_DIALOG(dlg),w->window)==GTK_RESPONSE_ACCEPT;
      gtk_widget_destroy(dlg);
   }
   guint imported=0,skipped=0;
   GString *report=g_string_new("");
   gchar *first=NULL;
   for(guint i=0;i<entries->len;i++) {
      const rr_gtk_saved_codec_t *entry=g_ptr_array_index(entries,i);
      const uint64_t old_revision=rr_compound_catalog_revision(draft,entry->id);
      if(old_revision && !overwrite) {
         g_string_append_printf(report,"%s: retained existing definition\n",entry->id);
         skipped++;continue;
      }
      GError *problem=NULL;
      rr_compound_graph_t *g=rr_gtk_import_codec_graph(entry->launch,&problem,FALSE,NULL);
      char cause[256]={0};
      if(g && !rr_compound_catalog_publish(draft,entry->id,
            old_revision+1,g,cause,sizeof(cause))) {
         rr_compound_graph_free(g);g=NULL;
      }
      if(g) {
         if(!first) first=g_strdup(entry->id);
         imported++;
      } else {
         g_string_append_printf(report,"%s: %s\n",entry->id,
            problem?problem->message:*cause?cause:"Graph exceeds catalog or is invalid");
         skipped++;
      }
      g_clear_error(&problem);
   }
   if(imported) {
      rr_compound_catalog_free(w->catalog);
      w->catalog=draft;draft=NULL;
      if(first) (void)rr_gtk_compound_open_definition(w,first,FALSE);
   }
   rr_compound_catalog_free(draft);
   gchar *summary=g_strdup_printf(
      "Imported %u reusable GStreamer IC definition%s, skipped %u.\n"
      "Definitions use exact codec names (pc16.rx, opus.tx). "
      "Imported graphs retain original launch text as a reference, not "
      "an executable replacement. Save to commit the catalog.\n\n%s",
      imported,imported==1?"":"s",skipped,report->str);
   rr_gtk_compound_alert(w,summary);
   g_free(summary);g_free(first);g_string_free(report,TRUE);
   g_ptr_array_unref(entries);
}

static void rr_gtk_compound_save(GtkButton *button,gpointer user) {
   (void)button;
   rr_gtk_compound_workbench_t *w=user;
   if(!w->writable || !rr_gtk_compound_publish_draft(w)) return;
   char *text=rr_compound_catalog_format(w->catalog);
   if(!text || !w->commit || !w->commit(text,w->user))
      rr_gtk_compound_alert(w,"Cannot commit compound catalog to the selected graph owner.");
   rr_compound_catalog_text_free(text);
}
static void rr_gtk_compound_destroy(GtkWidget *window,gpointer user) {
   (void)window;
   rr_gtk_compound_workbench_t *w=user;
   rr_gtk_compound_clear_view(w);
   rr_compound_graph_free(w->draft);
   rr_compound_catalog_free(w->catalog);
   g_ptr_array_free(w->parents,TRUE);
   if(w->user_destroy) w->user_destroy(w->user);
   g_free(w);
}
/* Keep LV2 and ordinary GStreamer as distinct Add categories while
 * sharing the same page execution domain and fwdsp factory catalog. */
static GtkWidget *rr_gtk_compound_add_menu(rr_gtk_compound_workbench_t *w) {
   GtkWidget *button=gtk_menu_button_new();
   gtk_button_set_label(GTK_BUTTON(button),"Add");
   GtkWidget *menu=gtk_menu_new();
   struct {
      const char *category,*action;
      GCallback callback;
      GtkWidget **slot;
   } entries[]={
      {"Routing","Primitive...",G_CALLBACK(rr_gtk_compound_add_native),&w->add_native_button},
      {"Routing","Numeric CV Source...",G_CALLBACK(rr_gtk_compound_add_cv_source),NULL},
      {"Routing","MIDI Event Source...",G_CALLBACK(rr_gtk_compound_add_midi_source),NULL},
      {"GStreamer","Element...",G_CALLBACK(rr_gtk_compound_add_gstreamer),&w->add_gst_button},
      {"LV2","Effect...",G_CALLBACK(rr_gtk_compound_add_lv2),&w->add_lv2_button}
   };
   for(guint i=0;i<G_N_ELEMENTS(entries);i++) {
      GtkWidget *parent=gtk_menu_item_new_with_label(entries[i].category);
      GtkWidget *submenu=gtk_menu_new();
      GtkWidget *action=gtk_menu_item_new_with_label(entries[i].action);
      g_signal_connect(action,"activate",entries[i].callback,w);
      gtk_menu_shell_append(GTK_MENU_SHELL(submenu),action);
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(parent),submenu);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),parent);
      if(entries[i].slot)*entries[i].slot=action;
   }
   gtk_widget_show_all(menu);
   gtk_menu_button_set_popup(GTK_MENU_BUTTON(button),menu);
   return button;
}
/* Single widget/workbench entry point for local Routing and SrvRouting.
 * Supplying the SERVER document's catalog is safe only if the server's
 * existing revisioned APPLY path remains the sole activation authority. */
static void G_GNUC_UNUSED rr_gtk_compound_library_open(GtkWidget *parent,const char *serialized,
    gboolean writable,gboolean remote_host,
    rr_gtk_compound_pad_lookup_fn pad_lookup,
    rr_gtk_compound_commit_fn commit,void *user,
    GDestroyNotify user_destroy) {
   rr_gtk_compound_workbench_t *w=g_new0(rr_gtk_compound_workbench_t,1);
   char error[256]={0};
   w->catalog=serialized && *serialized?
       rr_compound_catalog_parse(serialized,error,sizeof(error)):
       rr_compound_catalog_new();
   if(!w->catalog) {
      GtkWidget *dlg=gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(parent)),
         GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Saved compound definitions are invalid: %s",*error?error:"unknown error");
      gtk_dialog_run(GTK_DIALOG(dlg));
      gtk_widget_destroy(dlg);
      if(user_destroy) user_destroy(user);
      g_free(w);
      return;
   }
   /* Load codec drafts explicitly with Codec Defaults: first opening the
    * workbench must not issue eight synchronous worker requests. */
   w->parents=g_ptr_array_new_with_free_func(g_free);
   w->writable=writable;w->remote_host=remote_host;
   w->pad_lookup=pad_lookup;w->commit=commit;w->user=user;
   w->user_destroy=user_destroy;
   w->window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
   gtk_window_set_title(GTK_WINDOW(w->window),"Complex Block Schematics");
   gtk_window_set_default_size(GTK_WINDOW(w->window),1180,750);
   if(parent && GTK_IS_WINDOW(gtk_widget_get_toplevel(parent)))
      gtk_window_set_transient_for(GTK_WINDOW(w->window),
                                   GTK_WINDOW(gtk_widget_get_toplevel(parent)));
   GtkWidget *column=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
   gtk_container_add(GTK_CONTAINER(w->window),column);
   GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
   gtk_box_pack_start(GTK_BOX(column),row,FALSE,FALSE,5);
   struct {const char *label; GCallback callback; gboolean edit;} controls[]={
      {"Back",G_CALLBACK(rr_gtk_compound_back),FALSE},
      {"Definitions",G_CALLBACK(rr_gtk_compound_choose),FALSE},
      {"New",G_CALLBACK(rr_gtk_compound_new),TRUE},
      {"Add",NULL,TRUE},
      {"Discover GStreamer Pins",G_CALLBACK(rr_gtk_compound_discover_pins),TRUE},
      {"Codec Defaults",G_CALLBACK(rr_gtk_compound_builtin_codecs),TRUE},
      {"Import Saved Codecs…",G_CALLBACK(rr_gtk_compound_import_codecs),TRUE},
      {"Insert Complex Block",G_CALLBACK(rr_gtk_compound_add_instance),TRUE},
      {"Add Pin",G_CALLBACK(rr_gtk_compound_add_port),TRUE},
      {"Connect",G_CALLBACK(rr_gtk_compound_add_wire),TRUE},
      {"Expose Pin",G_CALLBACK(rr_gtk_compound_expose),TRUE},
      {"Expose Property",G_CALLBACK(rr_gtk_compound_expose_property),TRUE},
      {"Preview Pipeline",G_CALLBACK(rr_gtk_compound_preview_pipeline),FALSE},
      {"Save",G_CALLBACK(rr_gtk_compound_save),TRUE}
   };
   for(guint i=0;i<G_N_ELEMENTS(controls);i++) {
      GtkWidget *b=controls[i].callback?
         gtk_button_new_with_label(controls[i].label):
         rr_gtk_compound_add_menu(w);
      if(!strcmp(controls[i].label,"Insert Complex Block")) w->insert_compound_button=b;
      else if(!strcmp(controls[i].label,"Expose Property")) w->expose_property_button=b;
      gtk_widget_set_sensitive(b,!controls[i].edit || writable);
      if(controls[i].callback)
         g_signal_connect(b,"clicked",controls[i].callback,w);
      gtk_box_pack_start(GTK_BOX(row),b,FALSE,FALSE,0);
   }
   GtkWidget *notice=gtk_label_new(
      "Complex Block definitions are graph templates. Codec Defaults creates "
      "drafts until Save. Saving never starts "
      "DSP workers, connects hardware, or grants TX/PTT permissions.");
   gtk_label_set_line_wrap(GTK_LABEL(notice),TRUE);
   gtk_widget_set_halign(notice,GTK_ALIGN_START);
   gtk_widget_set_margin_start(notice,12);
   gtk_box_pack_start(GTK_BOX(column),notice,FALSE,FALSE,4);
   w->breadcrumb=gtk_label_new("");
   gtk_widget_set_halign(w->breadcrumb,GTK_ALIGN_START);
   gtk_widget_set_margin_start(w->breadcrumb,12);
   gtk_box_pack_start(GTK_BOX(column),w->breadcrumb,FALSE,FALSE,5);
   rrui_gtk_patch_backend_t backend={.nodes=rr_gtk_compound_nodes,
      .draw=rr_gtk_compound_draw,.hit=rr_gtk_compound_hit,
      .move=writable?rr_gtk_compound_move:NULL,
      .move_group=writable?rr_gtk_compound_move_group:NULL,
      .command=rr_gtk_compound_command,
      .is_compound=rr_gtk_compound_is_compound,
      .inside_compound=rr_gtk_compound_inside,
      .compound_writable=rr_gtk_compound_writable,
      .collapse_selection=writable?rr_gtk_compound_collapse:NULL};
   w->canvas=rrui_gtk_patch_editor_new(&backend,w);
   if(w->canvas) {
      gtk_widget_set_hexpand(w->canvas,TRUE);
      gtk_widget_set_vexpand(w->canvas,TRUE);
      gtk_box_pack_start(GTK_BOX(column),w->canvas,TRUE,TRUE,0);
   }
   g_signal_connect(w->window,"destroy",G_CALLBACK(rr_gtk_compound_destroy),w);
   if(rr_compound_catalog_definition_count(w->catalog))
      rr_gtk_compound_open_definition(w,rr_compound_catalog_definition_at(w->catalog,0),FALSE);
   else rr_gtk_compound_refresh(w);
   gtk_widget_show_all(w->window);
}
#endif
