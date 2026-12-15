/* SPDX-License-Identifier: GPL-2.0-only */
#include "gtk.patchbay-flows.store.h"
#include <rrclient/database.h>
#include <rrclient/logic.model.h>
#include <string.h>

GPtrArray *routing_flows;
guint routing_flow_next;

static void routing_flow_free(gpointer data) {
   routing_flow_t *f=data;
   if(f->members)g_ptr_array_unref(f->members);
   g_free(f);
}
void routing_flows_load(void) {
   if(routing_flows)return;
   routing_flows=g_ptr_array_new_with_free_func(routing_flow_free);
   gchar *text=rrclient_database_setting_get("audio.graph.flows.v1");
   if(!text)return;
   GKeyFile *k=g_key_file_new();
   if(g_key_file_load_from_data(k,text,-1,G_KEY_FILE_NONE,NULL)) {
      routing_flow_next=MAX(0,g_key_file_get_integer(k,"flows","serial",NULL));
      gint n=CLAMP(g_key_file_get_integer(k,"flows","count",NULL),0,96);
      for(gint i=0;i<n;i++) {
         char group[40];g_snprintf(group,sizeof(group),"flow.%d",i);
         gchar *id=g_key_file_get_string(k,group,"id",NULL);
         gchar *name=g_key_file_get_string(k,group,"name",NULL);
         if(id && name && *id && *name && strlen(id)<48 &&
            strlen(name)<96 && g_utf8_validate(name,-1,NULL)) {
            routing_flow_t *f=g_new0(routing_flow_t,1);
            g_strlcpy(f->id,id,sizeof(f->id));
            g_strlcpy(f->name,name,sizeof(f->name));
            f->members=g_ptr_array_new_with_free_func(g_free);
            gsize count=0;
            gchar **members=g_key_file_get_string_list(k,group,"members",&count,NULL);
            for(gsize m=0;members && m<MIN(count,256);m++)
               if(members[m] && *members[m] && strlen(members[m])<RR_CONTROL_NAME_LEN)
                  g_ptr_array_add(f->members,g_strdup(members[m]));
            g_strfreev(members);
            g_ptr_array_add(routing_flows,f);
         }
         g_free(id);g_free(name);
      }
   }
   g_key_file_unref(k);g_free(text);
}
void routing_flows_save(void) {
   routing_flows_load();
   GKeyFile *k=g_key_file_new();
   g_key_file_set_integer(k,"flows","version",1);
   g_key_file_set_integer(k,"flows","serial",(gint)routing_flow_next);
   g_key_file_set_integer(k,"flows","count",(gint)routing_flows->len);
   for(guint i=0;i<routing_flows->len;i++) {
      routing_flow_t *f=g_ptr_array_index(routing_flows,i);
      char group[40];g_snprintf(group,sizeof(group),"flow.%u",i);
      g_key_file_set_string(k,group,"id",f->id);
      g_key_file_set_string(k,group,"name",f->name);
      g_key_file_set_string_list(k,group,"members",
         (const gchar *const *)f->members->pdata,f->members->len);
   }
   gchar *data=g_key_file_to_data(k,NULL,NULL);
   if(data)rrclient_database_setting_set("audio.graph.flows.v1",data);
   g_free(data);g_key_file_unref(k);
}
routing_flow_t *routing_flow_find(const char *id) {
   routing_flows_load();
   for(guint i=0;i<routing_flows->len;i++) {
      routing_flow_t *f=g_ptr_array_index(routing_flows,i);
      if(!g_strcmp0(f->id,id))return f;
   }
   return NULL;
}
