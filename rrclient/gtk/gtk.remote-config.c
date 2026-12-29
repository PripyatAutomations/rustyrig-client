/* SPDX-License-Identifier: GPL-2.0-only
 * Remote configuration uses rrserver's existing authenticated, allowlisted
 * server-config-catalog protocol. No config file or credentials are copied. */
#define __RRCLI 1
#include "gtk.remote-config.h"
#include "gtk.admin.command.h"
#include <rrclient/connman.h>
#include <rrclient/connection.state.h>
#include <librustyaxe/json.h>
#include <glib.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
   GtkWidget *page, *server, *owner_input, *status, *rows;
   char profile[128], owner[37];
   guint count;
} remote_cfg_view_t;
static remote_cfg_view_t view;

typedef struct {
   char *key, *expected, *profile, *owner;
   GtkWidget *entry;
} remote_cfg_row_t;

static void remote_cfg_row_free(gpointer data) {
   remote_cfg_row_t *r=data;
   g_free(r->key);
   g_free(r->expected);
   g_free(r->profile);
   g_free(r->owner);
   g_free(r);
}
static void remote_cfg_status(const char *message) {
   if(GTK_IS_LABEL(view.status))
      gtk_label_set_text(GTK_LABEL(view.status),message?message:"");
}
static void remote_cfg_clear(void) {
   if(!GTK_IS_CONTAINER(view.rows))return;
   GList *children=gtk_container_get_children(GTK_CONTAINER(view.rows));
   for(GList *p=children;p;p=p->next)
      gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(children);
   view.count=0;
}
static void remote_cfg_selected(GtkComboBox *selector,gpointer unused) {
   (void)selector;(void)unused;
   view.profile[0]=0;
   view.owner[0]=0;
   remote_cfg_clear();
   remote_cfg_status("Refresh to load configuration from the selected server.");
}
static void remote_cfg_owner_changed(GtkEditable *entry,gpointer unused) {
   (void)entry;(void)unused;
   view.profile[0]=0;
   view.owner[0]=0;
   remote_cfg_clear();
   remote_cfg_status("Refresh to load settings from the selected node.");
}
static void remote_cfg_refresh(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   if(!GTK_IS_COMBO_BOX(view.server))return;
   const gchar *profile=gtk_combo_box_get_active_id(GTK_COMBO_BOX(view.server));
   if(!profile || !*profile || !strcmp(profile,"none")) {
      remote_cfg_status("Select an authenticated server connection.");
      return;
   }
   const char *owner=GTK_IS_ENTRY(view.owner_input)?
      gtk_entry_get_text(GTK_ENTRY(view.owner_input)):"";
   if(*owner && !g_uuid_string_is_valid(owner)) {
      remote_cfg_status("Mesh target must be a valid server node UUID.");
      return;
   }
   g_strlcpy(view.profile,profile,sizeof(view.profile));
   g_strlcpy(view.owner,owner,sizeof(view.owner));
   remote_cfg_clear();
   remote_cfg_status("Requesting server settings (admin/owner permission required)...");
   dict *route=dict_new();
   if(!route) {
      remote_cfg_status("Unable to allocate remote request.");
      return;
   }
   if(*view.owner)dict_add(route,"mesh.owner",view.owner);
   if(!gtk_admin_command_event(view.status,profile,
         "server-config-catalog-get","",NULL,route))
      remote_cfg_status("Unable to send configuration request to this server.");
   dict_free(route);
}
static void remote_cfg_servers(GtkButton *button,gpointer unused) {
   (void)button;(void)unused;
   if(!GTK_IS_COMBO_BOX_TEXT(view.server))return;
   gchar *previous=g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(view.server)));
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(view.server));
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(view.server),
                             "none","Choose server...");
   guint available=0;
   for(unsigned i=0;;i++) {
      const char *profile=rrclient_connection_iter(i);
      if(!profile)break;
      const rrconn_t *connection=rrclient_connection_find(profile);
      if(connection && connection->is_ws && connection->authenticated) {
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(view.server),
                                   profile,profile);
         available++;
      }
   }
   const char *selected=previous && *previous && strcmp(previous,"none")?
                         previous:gtk_admin_selected_profile();
   if(!selected || !*selected ||
      !gtk_combo_box_set_active_id(GTK_COMBO_BOX(view.server),selected))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(view.server),"none");
   remote_cfg_status(available?
      "Select a server, then Refresh. Changes are validated and staged for restart.":
      "No authenticated server connections. Connect to a server first.");
   g_free(previous);
}
static void remote_cfg_save(GtkButton *button,gpointer data) {
   (void)button;
   remote_cfg_row_t *r=data;
   if(!r || !r->entry || !r->profile || !*r->profile)return;
   const char *value=gtk_entry_get_text(GTK_ENTRY(r->entry));
   dict *fields=dict_new();
   if(!fields)return;
   dict_add(fields,"key",r->key);
   dict_add(fields,"expected",r->expected);
   dict_add(fields,"value",value?value:"");
   char *payload=dict2json(fields);
   dict *route=dict_new();
   if(route && r->owner && *r->owner)
      dict_add(route,"mesh.owner",r->owner);
   if(!route || !payload ||
      !gtk_admin_command_event(view.status,r->profile,
          "server-config-setting-put",payload,NULL,route))
      remote_cfg_status("Could not send the setting update; nothing was saved.");
   dict_free(route);
   free(payload);
   dict_free(fields);
}
static void remote_cfg_add(dict *item) {
   if(!GTK_IS_BOX(view.rows) || !item)return;
   const char *key=dict_get(item,"key","");
   if(!*key || strlen(key)>128)return;
   const char *label=dict_get(item,"label",key);
   const char *saved=dict_get(item,"value","");
   const char *active=dict_get(item,"active","");
   const gboolean writable=dict_get_bool(item,"writable",false);
   const gboolean restart=dict_get_bool(item,"restart_required",false);
   GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
   gtk_container_set_border_width(GTK_CONTAINER(line),3);
   GtkWidget *name=gtk_label_new(label);
   gtk_label_set_xalign(GTK_LABEL(name),0.);
   gtk_label_set_ellipsize(GTK_LABEL(name),PANGO_ELLIPSIZE_END);
   gtk_widget_set_tooltip_text(name,key);
   gtk_widget_set_size_request(name,175,-1);
   gtk_box_pack_start(GTK_BOX(line),name,FALSE,FALSE,0);
   GtkWidget *entry=gtk_entry_new();
   /* Show the complete authoritative saved value; a fixed GTK entry limit
    * could silently truncate it and cause an accidental staged overwrite. */
   gtk_entry_set_text(GTK_ENTRY(entry),saved);
   gtk_widget_set_sensitive(entry,writable);
   gtk_widget_set_hexpand(entry,TRUE);
   gtk_widget_set_tooltip_text(entry,
      "Saved setting. Server validation and a matching previous value are required.");
   gtk_box_pack_start(GTK_BOX(line),entry,TRUE,TRUE,0);
   GtkWidget *state=gtk_label_new(restart?"Restart needed":"");
   gtk_box_pack_start(GTK_BOX(line),state,FALSE,FALSE,0);
   GtkWidget *save=gtk_button_new_with_label("Stage");
   gtk_widget_set_sensitive(save,writable);
   gtk_box_pack_start(GTK_BOX(line),save,FALSE,FALSE,0);
   remote_cfg_row_t *r=g_new0(remote_cfg_row_t,1);
   r->key=g_strdup(key);
   r->expected=g_strdup(saved);
   r->profile=g_strdup(view.profile);
   r->owner=g_strdup(view.owner);
   r->entry=entry;
   g_object_set_data_full(G_OBJECT(line),"remote-config-row",r,
                          remote_cfg_row_free);
   g_signal_connect(save,"clicked",G_CALLBACK(remote_cfg_save),r);
   if(restart)gtk_widget_set_tooltip_text(state,active);
   gtk_box_pack_start(GTK_BOX(view.rows),line,FALSE,FALSE,0);
   gtk_widget_show_all(line);
   view.count++;
}
gboolean gtk_remote_config_result(const char *table,const char *action,
                                  dict *row,const char *profile) {
   if(g_strcmp0(table,"server-config-catalog"))return FALSE;
   /* Admin responses are target-scoped; don't display another profile's
    * replies or a response relayed from a different destination node. */
   if(!view.page || !*view.profile || g_strcmp0(view.profile,profile))
      return TRUE;
   const char *from=row?dict_get(row,"mesh.reply.owner",""):"";
   if(*view.owner) {
      if(!*from || g_ascii_strcasecmp(from,view.owner))return TRUE;
   } else if(*from)return TRUE;
   if(!g_strcmp0(action,"begin")) {
      remote_cfg_clear();
      remote_cfg_status("Receiving remote configuration catalog...");
   } else if(!g_strcmp0(action,"setting") ||
             !g_strcmp0(action,"module")) {
      remote_cfg_add(row);
   } else if(!g_strcmp0(action,"end")) {
      gchar *text=g_strdup_printf("%u server settings loaded; Stage saves for next server start.",
                                  view.count);
      remote_cfg_status(text);
      g_free(text);
   } else if(!g_strcmp0(action,"setting-result")) {
      const char *message=row?dict_get(row,"message",""):"";
      remote_cfg_status(message);
      if(row && dict_get_bool(row,"ok",false))
         remote_cfg_refresh(NULL,NULL);
   }
   return TRUE;
}
static void remote_cfg_destroy(GtkWidget *widget,gpointer unused) {
   (void)unused;
   if(view.page==widget)memset(&view,0,sizeof(view));
}
GtkWidget *gtk_remote_config_page(void) {
   GtkWidget *page=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
   view.page=page;
   GtkWidget *toolbar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   gtk_container_set_border_width(GTK_CONTAINER(toolbar),6);
   view.server=gtk_combo_box_text_new();
   g_signal_connect(view.server,"changed",G_CALLBACK(remote_cfg_selected),NULL);
   gtk_widget_set_hexpand(view.server,TRUE);
   gtk_box_pack_start(GTK_BOX(toolbar),view.server,TRUE,TRUE,0);
   GtkWidget *servers=gtk_button_new_with_label("Servers");
   g_signal_connect(servers,"clicked",G_CALLBACK(remote_cfg_servers),NULL);
   gtk_box_pack_start(GTK_BOX(toolbar),servers,FALSE,FALSE,0);
   GtkWidget *refresh=gtk_button_new_with_label("Refresh");
   g_signal_connect(refresh,"clicked",G_CALLBACK(remote_cfg_refresh),NULL);
   gtk_box_pack_start(GTK_BOX(toolbar),refresh,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(page),toolbar,FALSE,FALSE,0);
   GtkWidget *mesh=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
   gtk_container_set_border_width(GTK_CONTAINER(mesh),6);
   gtk_box_pack_start(GTK_BOX(mesh),
       gtk_label_new("Target node UUID (optional):"),FALSE,FALSE,0);
   view.owner_input=gtk_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(view.owner_input),
       "Blank = directly connected server");
   gtk_entry_set_max_length(GTK_ENTRY(view.owner_input),36);
   gtk_widget_set_hexpand(view.owner_input,TRUE);
   gtk_box_pack_start(GTK_BOX(mesh),view.owner_input,TRUE,TRUE,0);
   gtk_box_pack_start(GTK_BOX(page),mesh,FALSE,FALSE,0);
   g_signal_connect(view.owner_input,"changed",
                    G_CALLBACK(remote_cfg_owner_changed),NULL);
   view.status=gtk_label_new("Select an authenticated server.");
   gtk_label_set_xalign(GTK_LABEL(view.status),0.);
   gtk_label_set_line_wrap(GTK_LABEL(view.status),TRUE);
   gtk_box_pack_start(GTK_BOX(page),view.status,FALSE,FALSE,6);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                  GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_vexpand(scroll,TRUE);
   view.rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   gtk_container_add(GTK_CONTAINER(scroll),view.rows);
   gtk_box_pack_start(GTK_BOX(page),scroll,TRUE,TRUE,0);
   g_signal_connect(page,"destroy",G_CALLBACK(remote_cfg_destroy),NULL);
   remote_cfg_servers(NULL,NULL);
   return page;
}
