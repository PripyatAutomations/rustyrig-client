/* SPDX-License-Identifier: GPL-2.0-only */
/* Outgoing TCI client role. Connection and callbacks live on the GTK/client
 * GLib owner thread; no extra radio, audio or PTT routing is invented. */
#include <rrclient/tci.client.h>
#include <rrclient/sercom.h>
#include <rrclient/tci.listener.h>
#include <rrclient/database.h>
#include <librustyrig/tci.session.h>
#include <librustyaxe/transport.wss.h>
#include <glib.h>
#include <gio/gio.h>
#include <string.h>

typedef struct {
   rr_transport_t *transport;
   char *url,*pending_url;
   bool connected,closing;
} tci_client_t;
static tci_client_t peers[RR_SERCOM_VRIG_MAX];
static guint poll_source;
static bool tci_url_valid(const char *url) {
   if(!url || strlen(url)>1024)return false;
   GError *error=NULL;
   GUri *uri=g_uri_parse(url,G_URI_FLAGS_NONE,&error);
   g_clear_error(&error);
   if(!uri)return false;
   const char *scheme=g_uri_get_scheme(uri),*host=g_uri_get_host(uri);
   const int port=g_uri_get_port(uri);
   bool local=host && !g_ascii_strcasecmp(host,"localhost");
   GInetAddress *ip=host?g_inet_address_new_from_string(host):NULL;
   if(ip) {
      local=g_inet_address_get_is_loopback(ip);
      g_object_unref(ip);
   }
   const bool ok=scheme && host && *host && port>0 && port<=65535 &&
      (!g_ascii_strcasecmp(scheme,"wss") ||
       (!g_ascii_strcasecmp(scheme,"ws") && local)) &&
      !g_uri_get_userinfo(uri) && !g_uri_get_query(uri) &&
      !g_uri_get_fragment(uri);
   g_uri_unref(uri);
   return ok;
}
bool rrclient_tci_client_config_get(unsigned slot,char *url,size_t cap) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   char key[96];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.connect-url",slot);
   char *saved=rrclient_database_setting_get(key);
   if(url && cap)g_strlcpy(url,saved?saved:"",cap);
   bool configured=saved && *saved;
   g_free(saved);
   return configured;
}
bool rrclient_tci_client_config_set(unsigned slot,const char *url) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) ||
      (url && *url && !tci_url_valid(url)))return false;
   char key[96];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.connect-url",slot);
   return rrclient_database_setting_set(key,url?url:"");
}


static void tci_peer_event(rr_transport_t *transport,enum rr_transport_event event,
   rr_transport_channel_t *channel,const uint8_t *data,size_t size,void *user) {
   (void)transport;(void)channel;
   unsigned slot=GPOINTER_TO_UINT(user);
   if(slot>=RR_SERCOM_VRIG_MAX)return;
   tci_client_t *peer=&peers[slot];
   if(event==RR_TRANSPORT_EVENT_OPEN) {
      peer->connected=true;peer->closing=false;
      return;
   }
   if(event==RR_TRANSPORT_EVENT_CLOSE || event==RR_TRANSPORT_EVENT_ERROR) {
      peer->connected=false;peer->closing=true;return;
   }
   if(event!=RR_TRANSPORT_EVENT_MESSAGE || !data || size>RR_TCI_MAX_TEXT)
      return;
   size_t begin=0;
   while(begin<size) {
      const uint8_t *end=memchr(data+begin,';',size-begin);
      if(!end)break;
      size_t len=(size_t)(end-data)+1u-begin;
      rr_tci_command_t command;
      rr_tci_request_t request={0};
      if(rr_tci_command_parse((const char*)data+begin,len,&command)) {
         rr_tci_operation_t op=rr_tci_request_decode(&command,&request);
         /* An outgoing TCI peer can report receiver state, never key TX
          * through an unsolicited TRX observation. Local graph binding
          * remains authoritative for status and CAT routing. */
         if((op==RR_TCI_SET_VFO || op==RR_TCI_SET_MODE) &&
             request.receiver==0u && rr_vrig_present(slot)) {
            char target[32],cat[64]={0};
            g_snprintf(target,sizeof(target),"ttyCAT%u",slot);
            if(op==RR_TCI_SET_VFO && request.channel<=1u &&
               request.frequency_hz<=999999999ULL) {
               g_snprintf(cat,sizeof(cat),"%s%09llu;",
                  request.channel?"FB":"FA",
                  (unsigned long long)request.frequency_hz);
            } else if(op==RR_TCI_SET_MODE) {
               const char *m=request.modulation;
               int mode=!g_ascii_strcasecmp(m,"LSB")?1:
                  !g_ascii_strcasecmp(m,"USB")?2:
                  !g_ascii_strcasecmp(m,"CW")?3:
                  !g_ascii_strcasecmp(m,"NFM")?4:
                  !g_ascii_strcasecmp(m,"FM")?4:
                  !g_ascii_strcasecmp(m,"DIGL")?8:
                  !g_ascii_strcasecmp(m,"DIGU")?9:0;
               if(mode)g_snprintf(cat,sizeof(cat),"MD0%d;",mode);
            }
            if(cat[0])rr_sercom_console_send(target,cat,strlen(cat));
         }
      }
      begin+=len;
   }
}
static gboolean tci_client_poll(gpointer unused) {
   (void)unused;
   gboolean any=false;
   for(unsigned i=0;i<RR_SERCOM_VRIG_MAX;i++) {
      tci_client_t *peer=&peers[i];
      if(!peer->transport)continue;
      any=true;
      (void)rr_transport_poll(peer->transport,0);
      if(rr_transport_state(peer->transport)==RR_TRANSPORT_CLOSED) {
         rr_transport_wss_release(peer->transport);
         peer->transport=NULL;
         peer->connected=false;peer->closing=false;
         char *next=peer->pending_url;
         peer->pending_url=NULL;
         if(next && *next && !rrclient_tci_client_connect(i,next))
            g_warning("TCI vrig%u: reconnect to updated URL failed",i);
         g_free(next);
      }
   }
   if(any)return G_SOURCE_CONTINUE;
   poll_source=0;
   return G_SOURCE_REMOVE;
}
bool rrclient_tci_client_connect(unsigned slot,const char *url) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) ||
      !tci_url_valid(url) || peers[slot].transport)return false;
   /* Avoid a trivial self-connection where the same virtual rig's
    * inbound listener and outbound role drive one another indefinitely. */
   char local_addr[128]={0};
   bool local_tls=false;
   if(rrclient_tci_listener_address(slot,local_addr,sizeof(local_addr),
                                  &local_tls,NULL)) {
      char own_url[160];
      g_snprintf(own_url,sizeof(own_url),"%s://%s/",
                 local_tls?"wss":"ws",local_addr);
      if(!g_ascii_strcasecmp(own_url,url))return false;
   }
   rr_wss_client_options_secure_t options={.user_agent="RustyRig TCI client"};
   rr_transport_t *transport=rr_transport_wss_connect_secure(url,&options,
                                          tci_peer_event,GUINT_TO_POINTER(slot));
   if(!transport)return false;
   peers[slot].transport=transport;
   peers[slot].url=g_strdup(url);
   if(!poll_source)poll_source=g_timeout_add(30,tci_client_poll,NULL);
   return true;
}
bool rrclient_tci_client_apply(unsigned slot) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   char url[1025];
   bool configured=rrclient_tci_client_config_get(slot,url,sizeof(url));
   bool was_connected=peers[slot].transport!=NULL;
   rrclient_tci_client_disconnect(slot);
   if(was_connected) {
      if(configured)peers[slot].pending_url=g_strdup(url);
      return true; /* Poll reconnects after the old socket fully closes. */
   }
   return !configured || rrclient_tci_client_connect(slot,url);
}
bool rrclient_tci_client_send(unsigned slot,const char *wire) {
   if(slot>=RR_SERCOM_VRIG_MAX || !wire || !peers[slot].transport ||
      !peers[slot].connected)return false;
   size_t n=strlen(wire);
   rr_tci_command_t command;
   if(!rr_tci_command_parse(wire,n,&command))return false;
   return rr_transport_send_message(peers[slot].transport,wire,n)==
       RR_TRANSPORT_OK;
}
void rrclient_tci_client_disconnect(unsigned slot) {
   if(slot>=RR_SERCOM_VRIG_MAX)return;
   tci_client_t *peer=&peers[slot];
   if(peer->transport)rr_transport_close(peer->transport);
   peer->connected=false;
   g_clear_pointer(&peer->url,g_free);
   g_clear_pointer(&peer->pending_url,g_free);
}
bool rrclient_tci_client_status(unsigned slot,char *url,size_t cap,bool *connected) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   const tci_client_t *peer=&peers[slot];
   if(url && cap)g_strlcpy(url,peer->url?peer->url:"",cap);
   if(connected)*connected=peer->connected;
   return peer->transport!=NULL;
}
void rrclient_tci_client_shutdown(void) {
   for(unsigned slot=0;slot<RR_SERCOM_VRIG_MAX;slot++)
      rrclient_tci_client_disconnect(slot);
   /* The polling source drives transport shutdown to CLOSE. */
}
