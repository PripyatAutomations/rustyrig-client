// SPDX-License-Identifier: GPL-2.0-only
/* Actionable satellite pass alerts (GTK domain only).
 * The global satellite.pass.alert event is still delivered to scripts and
 * the client builtin; this widget adds an optional receive-only tuning path.
 */
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <librrprotocol/rrprotocol.h>
#include <librustyaxe/core.h>
#include <librustyaxe/event-bus.h>
#include <rrclient/satellite.events.h>
#include <rrclient/connman.h>
#include <rrclient/vfo.h>
#include <rrclient/media.h>
#include <rrclient/local.bridge.h>
#include <rrclient/gtk/gtk.chat.h>
#include "gtk.satellite-alert.h"

typedef struct {
   GtkWidget *dialog, *frequency;
   gchar *event_id, *satellite;
   gchar *observer;
} SatellitePassDialog;

static rr_event_token_t pass_alert_token;
static GHashTable *pass_dialogs;

/* Run on the GTK domain, not on the core/event-transport thread. */
static void satellite_pass_dialog_destroy(GtkWidget *widget, gpointer data) {
   SatellitePassDialog *alert=data;
   (void)widget;
   if(pass_dialogs && alert->event_id)
      g_hash_table_remove(pass_dialogs,alert->event_id);
   g_free(alert->event_id);
   g_free(alert->satellite);
   g_free(alert->observer);
   g_free(alert);
}
static void satellite_pass_dialog_response(GtkDialog *dialog,gint response,
                                            gpointer data) {
   SatellitePassDialog *alert=data;
   if(response!=GTK_RESPONSE_ACCEPT) {
      gtk_widget_destroy(GTK_WIDGET(dialog));
      return;
   }
   /* No authoritative transponder/downlink frequency is present in the
    * current orbit feed. Require the user to enter one explicitly. */
   double mhz=gtk_spin_button_get_value(GTK_SPIN_BUTTON(alert->frequency));
   if(!isfinite(mhz) || mhz<0.001 || mhz>4294.) {
      GtkWidget *msg=gtk_message_dialog_new(GTK_WINDOW(dialog),
         GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Enter a valid receive frequency in MHz before tuning.");
      g_signal_connect_swapped(msg,"response",G_CALLBACK(gtk_widget_destroy),msg);
      gtk_widget_show(msg);
      return;
   }
   unsigned long hz=(unsigned long)llround(mhz*1000000.);
   const char *room=gtk_chat_controls_room();
   if(!room || !*room) {
      GtkWidget *msg=gtk_message_dialog_new(GTK_WINDOW(dialog),
         GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
         "Select an active rig or SDR room before tuning.");
      g_signal_connect_swapped(msg,"response",G_CALLBACK(gtk_widget_destroy),msg);
      gtk_widget_show(msg);
      return;
   }
   /* The map's observer can differ from the active control room. Avoid
    * silently tuning the wrong radio. For explicit rig targets, require
    * the corresponding room to be active when Tune Rig is pressed. */
   if(alert->observer && g_str_has_prefix(alert->observer,"rig:")) {
      const char *slash=strchr(alert->observer+4,'/');
      if(slash && slash[1] && g_strcmp0(slash+1,room)) {
         GtkWidget *msg=gtk_message_dialog_new(GTK_WINDOW(dialog),
            GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,
            "The pass uses a different rig. Select that rig's room before tuning.");
         g_signal_connect_swapped(msg,"response",G_CALLBACK(gtk_widget_destroy),msg);
         gtk_widget_show(msg);
         return;
      }
   }
   gboolean sent=FALSE;
   if(rrclient_media_sdr_vfo(room,NULL,0,NULL,NULL,NULL)) {
      sent=hz<=UINT32_MAX && rrclient_media_sdr_tune(room,(uint32_t)hz,NULL);
   } else if(!g_ascii_strcasecmp(room,"&local-sdr")) {
      sent=rrclient_local_bridge_request_tune(RR_LOCAL_TUNE_FREQUENCY,0,hz,NULL);
   } else {
      const char *profile=rrclient_selected_server();
      rrconn_t *connection=profile && *profile ?
         rrclient_connection_find(profile) : NULL;
      char vfo[2]={vfo_state_get_active(),0};
      if(connection)sent=ws_send_freq_cmd_in_room(connection,vfo,hz,room);
   }
   if(sent) {
      gtk_widget_destroy(GTK_WIDGET(dialog));
   } else {
      GtkWidget *msg=gtk_message_dialog_new(GTK_WINDOW(dialog),
         GTK_DIALOG_MODAL,GTK_MESSAGE_ERROR,GTK_BUTTONS_CLOSE,
         "The rig did not accept the frequency request. Check its connection and tuning permissions.");
      g_signal_connect_swapped(msg,"response",G_CALLBACK(gtk_widget_destroy),msg);
      gtk_widget_show(msg);
   }
}
static void satellite_pass_alert_event(const char *event,const char *data,
                                        rrconn_t *connection,void *unused) {
   (void)event;(void)connection;(void)unused;
   if(!data || !*data || strlen(data)>4096 || !pass_dialogs)return;
   dict *record=json2dict(data);
   if(!record)return;
   const char *kind=dict_get(record,"kind","");
   const char *source=dict_get(record,"source","");
   const char *name=dict_get(record,"name","Satellite");
   const char *event_id=dict_get(record,"event_id","");
   const char *aos=dict_get(record,"aos_unix","0");
   const char *observer=dict_get(record,"observer","auto");
   const char *peak=dict_get(record,"maximum_elevation_deg","?");
   if(strcmp(kind,"aos_warning") || strcmp(source,"sgp4_omm") ||
      !*event_id || strlen(event_id)>128 ||
      !g_utf8_validate(name,-1,NULL) ||
      strlen(name)>160 || !g_utf8_validate(observer,-1,NULL) ||
      strlen(observer)>512 || g_hash_table_contains(pass_dialogs,event_id) ||
      g_hash_table_size(pass_dialogs)>=3) {
      dict_free(record);return;
   }
   gchar *end=NULL;
   gint64 when=g_ascii_strtoll(aos,&end,10);
   if(end==aos || *end || when<=0) {dict_free(record);return;}
   GDateTime *dt=g_date_time_new_from_unix_local(when);
   gchar *time=dt?g_date_time_format(dt,"%a %b %d, %H:%M"):g_strdup("soon");
   SatellitePassDialog *alert=g_new0(SatellitePassDialog,1);
   alert->event_id=g_strdup(event_id);
   alert->satellite=g_strdup(name);
   alert->observer=g_strdup(observer);
   GtkWidget *dialog=gtk_dialog_new_with_buttons("Satellite pass alert",NULL,
      GTK_DIALOG_DESTROY_WITH_PARENT,
      "Dismiss",GTK_RESPONSE_CLOSE,"Tune Rig",GTK_RESPONSE_ACCEPT,NULL);
   alert->dialog=dialog;
   g_object_set_data(G_OBJECT(dialog),"rr-satellite-pass-alert",GINT_TO_POINTER(1));
   gtk_window_set_resizable(GTK_WINDOW(dialog),FALSE);
   gtk_window_set_position(GTK_WINDOW(dialog),GTK_WIN_POS_CENTER);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   gtk_container_set_border_width(GTK_CONTAINER(body),12);
   gtk_box_set_spacing(GTK_BOX(body),8);
   gchar *description=g_strdup_printf(
      "%s\nAOS: %s local\nPeak elevation: %s°\nObserver: %s",
      name,time,peak,observer);
   GtkWidget *label=gtk_label_new(description);
   gtk_label_set_xalign(GTK_LABEL(label),0.);
   gtk_label_set_line_wrap(GTK_LABEL(label),TRUE);
   gtk_box_pack_start(GTK_BOX(body),label,FALSE,FALSE,0);
   g_free(description);
   GtkWidget *hint=gtk_label_new(
      "No verified satellite downlink frequency is available yet.\n"
      "Enter a receive frequency manually to tune the active rig.");
   gtk_label_set_xalign(GTK_LABEL(hint),0.);
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_box_pack_start(GTK_BOX(body),hint,FALSE,FALSE,0);
   GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
   gtk_box_pack_start(GTK_BOX(row),gtk_label_new("Frequency (MHz)"),FALSE,FALSE,0);
   alert->frequency=gtk_spin_button_new_with_range(0.,4294.,0.000001);
   gtk_spin_button_set_digits(GTK_SPIN_BUTTON(alert->frequency),6);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(alert->frequency),0.);
   gtk_box_pack_start(GTK_BOX(row),alert->frequency,FALSE,FALSE,0);
   gtk_box_pack_start(GTK_BOX(body),row,FALSE,FALSE,0);
   g_hash_table_add(pass_dialogs,g_strdup(event_id));
   g_signal_connect(dialog,"response",G_CALLBACK(satellite_pass_dialog_response),alert);
   g_signal_connect(dialog,"destroy",G_CALLBACK(satellite_pass_dialog_destroy),alert);
   gtk_widget_show_all(dialog);
   g_free(time);
   if(dt)g_date_time_unref(dt);
   dict_free(record);
}
void gtk_satellite_alert_init(void) {
   if(pass_dialogs)return;
   pass_dialogs=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   pass_alert_token=event_on_domain_token(RRCLIENT_SATELLITE_PASS_ALERT_EVENT,
                                          satellite_pass_alert_event,NULL,"gtk");
}
void gtk_satellite_alert_shutdown(void) {
   if(pass_alert_token){event_off_token(pass_alert_token);pass_alert_token=0;}
   if(!pass_dialogs)return;
   /* Destroy dialogs while the GTK domain still exists. The destroy
    * callbacks remove their own hash entries. */
   GList *toplevels=gtk_window_list_toplevels();
   for(GList *p=toplevels;p;p=p->next)
      if(GTK_IS_DIALOG(p->data) &&
         g_object_get_data(G_OBJECT(p->data),"rr-satellite-pass-alert"))
         gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(toplevels);
   g_hash_table_destroy(pass_dialogs);pass_dialogs=NULL;
}
