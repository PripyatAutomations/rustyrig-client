/* SPDX-License-Identifier: GPL-2.0-only */
/* TCI CAT listener for numbered virtual rigs. Local opt-in. 
 * Socket worker never touches a radio, UI, serial binding or graph directly:
 * CAT commands are marshalled to the owning client main context. */
#include <rrclient/tci.listener.h>
#include <rrclient/sercom.h>
#include <rrclient/database.h>
#include <librustyrig/tci.session.h>
#include <gio/gio.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
typedef struct {
   GSocketService *service;
   GSocketConnection *client; /* main-thread owning ref */
   unsigned port;
   char bind[64];
   bool tls, connected;
   guint64 generation; /* Invalidate queued CAT after disconnect/rebind. */
   GTlsCertificate *certificate;
} slot_t;
static slot_t slots[RR_SERCOM_VRIG_MAX];
static char *tci_setting(unsigned slot,const char *name) {
   char key[120];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.%s",slot,name);
   return rrclient_database_setting_get(key);
}
static bool tci_setting_save(unsigned slot,const char *name,const char *value) {
   char key[120];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.%s",slot,name);
   return rrclient_database_setting_set(key,value);
}
void rrclient_tci_listener_config_get(unsigned slot,rrclient_tci_listener_config_t *out) {
   if(!out)return;
   memset(out,0,sizeof(*out));
   if(slot>=RR_SERCOM_VRIG_MAX)return;
   out->port=50001u+slot;
   g_strlcpy(out->bind,"127.0.0.1",sizeof(out->bind));
   g_strlcpy(out->cert_file,"/etc/rustyrig/cert.pem",sizeof(out->cert_file));
   g_strlcpy(out->key_file,"/etc/rustyrig/key.pem",sizeof(out->key_file));
   char *saved=tci_setting(slot,"enabled");
   out->enabled=saved && !strcmp(saved,"true");
   g_free(saved);
   saved=tci_setting(slot,"bind");
   if(saved && *saved)g_strlcpy(out->bind,saved,sizeof(out->bind));
   g_free(saved);
   saved=tci_setting(slot,"port");
   if(saved && *saved) {
      char *end=NULL;guint64 value=g_ascii_strtoull(saved,&end,10);
      if(end && !*end && value>=1024 && value<=65535)out->port=(unsigned)value;
   }
   g_free(saved);
   saved=tci_setting(slot,"tls");
   out->tls=saved && !strcmp(saved,"true");
   g_free(saved);
   saved=tci_setting(slot,"cert-file");
   if(saved && *saved)g_strlcpy(out->cert_file,saved,sizeof(out->cert_file));
   g_free(saved);
   saved=tci_setting(slot,"key-file");
   if(saved && *saved)g_strlcpy(out->key_file,saved,sizeof(out->key_file));
   g_free(saved);
}
static bool tci_config_valid(const rrclient_tci_listener_config_t *c) {
   if(!c || c->port<1024u || c->port>65535u ||
      !c->bind[0] || !memchr(c->bind,0,sizeof(c->bind)) ||
      !memchr(c->cert_file,0,sizeof(c->cert_file)) ||
      !memchr(c->key_file,0,sizeof(c->key_file)))return false;
   GInetAddress *ip=g_inet_address_new_from_string(c->bind);
   if(!ip && !g_ascii_strcasecmp(c->bind,"localhost"))
      ip=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
   if(!ip)return false;
   /* The listener URL is an explicit bind selection. Localhost, LAN
    * interface and VPN interface addresses are valid. Do not silently
    * widen a requested interface to 0.0.0.0; that is a separate explicit
    * choice. Firewall/WAN exposure remains the administrator's policy. */
   g_object_unref(ip);
   return !c->tls || (g_path_is_absolute(c->cert_file) &&
                      g_path_is_absolute(c->key_file));
}
bool rrclient_tci_listener_config_set(unsigned slot,const rrclient_tci_listener_config_t *c) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) ||
      !tci_config_valid(c))return false;
   char port[12];g_snprintf(port,sizeof(port),"%u",c->port);
   return tci_setting_save(slot,"bind",c->bind) &&
      tci_setting_save(slot,"port",port) &&
      tci_setting_save(slot,"tls",c->tls?"true":"false") &&
      tci_setting_save(slot,"cert-file",c->cert_file) &&
      tci_setting_save(slot,"key-file",c->key_file) &&
      tci_setting_save(slot,"enabled",c->enabled?"true":"false");
}
bool rrclient_tci_listener_address(unsigned slot,char *address,size_t length,
                                  bool *tls,bool *connected) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   const slot_t *state=&slots[slot];
   if(tls)*tls=state->service && state->tls;
   if(connected)*connected=state->service && state->connected;
   if(address && length)
      g_snprintf(address,length,"%s:%u",
         state->service?state->bind:"",state->service?state->port:0u);
   return state->service!=NULL;
}

bool rrclient_tci_listener_tx_enabled(unsigned slot) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   char key[96];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.tx-enabled",slot);
   char *saved=rrclient_database_setting_get(key);
   /* No arbitrary TCI transmit veto: the bound rig backend's TX setting
    * and server authorization determine actual transmit capability. */
   bool enabled=!saved || strcmp(saved,"false");
   g_free(saved);
   return enabled;
}
bool rrclient_tci_listener_tx_set(unsigned slot,bool enabled) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot))return false;
   char key[96];
   g_snprintf(key,sizeof(key),"routing.vrig.%u.tci.tx-enabled",slot);
   return rrclient_database_setting_set(key,enabled?"true":"false");
}

typedef struct {
   GSocketConnection *conn; /* owned by the worker */
   unsigned slot;
   guint64 generation;
   GTlsCertificate *certificate;
} peer_t;
typedef struct {
   unsigned slot;
   guint64 generation;
   rr_tci_request_t request;
} dispatch_t;
static gboolean dispatch_main(gpointer data) {
   dispatch_t *d=data;
   unsigned slot=d->slot;
   rr_tci_request_t *r=&d->request;
   if(!rr_vrig_present(slot) || !slots[slot].service ||
      !slots[slot].connected ||
      d->generation!=slots[slot].generation || r->receiver!=0 ||
      (r->operation!=RR_TCI_SET_VFO &&
       r->operation!=RR_TCI_SET_MODE &&
       r->operation!=RR_TCI_REQUEST_TRX)) {
      g_free(d);return G_SOURCE_REMOVE;
   }
   char name[32],cmd[64]={0};
   g_snprintf(name,sizeof(name),"ttyCAT%u",slot);
   if(r->operation==RR_TCI_SET_VFO) {
      /* The CAT emulator only exports its two stable VFO aliases. */
      if(r->frequency_hz && r->frequency_hz<=999999999ULL &&
         r->channel<=1u)
         g_snprintf(cmd,sizeof(cmd),"%s%09llu;",
            r->channel?"FB":"FA",
            (unsigned long long)r->frequency_hz);
   } else if(r->operation==RR_TCI_REQUEST_TRX) {
      if(rrclient_tci_listener_tx_enabled(slot) || !r->transmit)
         g_snprintf(cmd,sizeof(cmd),"TX%d;",r->transmit?1:0);
   } else {
      int mode=-1;
      if(!g_ascii_strcasecmp(r->modulation,"USB"))mode=2;
      else if(!g_ascii_strcasecmp(r->modulation,"LSB"))mode=1;
      else if(!g_ascii_strcasecmp(r->modulation,"CW"))mode=3;
      else if(!g_ascii_strcasecmp(r->modulation,"FM") ||
              !g_ascii_strcasecmp(r->modulation,"NFM"))mode=4;
      else if(!g_ascii_strcasecmp(r->modulation,"DIGL"))mode=8;
      else if(!g_ascii_strcasecmp(r->modulation,"DIGU"))mode=9;
      if(mode>0)g_snprintf(cmd,sizeof(cmd),"MD0%d;",mode);
   }
   if(cmd[0] && !rr_sercom_console_send(name,cmd,strlen(cmd)))
      g_warning("TCI vrig%u: CAT request rejected by bound routing",slot);
   g_free(d);return G_SOURCE_REMOVE;
}
static gboolean peer_removed(gpointer data) {
   peer_t *p=data;
   slot_t *s=&slots[p->slot];
   if(s->client==p->conn) {
      g_object_unref(s->client);
      s->client=NULL;
      s->connected=false;
      ++s->generation;
   }
   g_object_unref(p->conn);
   g_free(p);
   return G_SOURCE_REMOVE;
}
static bool write_all(GOutputStream *out,const void *data,size_t size) {
   size_t written=0;
   return g_output_stream_write_all(out,data,size,&written,NULL,NULL) &&
      written==size;
}
static bool frame_send(GOutputStream *out,unsigned opcode,
                       const void *payload,size_t size) {
   if(size>65535u)return false;
   uint8_t h[4]={(uint8_t)(0x80u|opcode),
                 (uint8_t)(size<126u?size:126u),0,0};
   size_t hs=2;
   if(size>=126u) {
      h[2]=(uint8_t)(size>>8);h[3]=(uint8_t)size;hs=4;
   }
   return write_all(out,h,hs) && (!size || write_all(out,payload,size));
}
static bool read_exact(GInputStream *in,void *p,size_t length) {
   size_t count=0;
   return g_input_stream_read_all(in,p,length,&count,NULL,NULL) &&
      count==length;
}
/* Header names and Upgrade/Connection tokens are case-insensitive in HTTP.
 * Match a real header field rather than an arbitrary substring. */
static bool ws_header_value(const char *request,const char *name,
                            const char **value,size_t *length) {
   const char *line=strstr(request,"\r\n");
   if(!line)return false;
   line+=2;
   const size_t name_len=strlen(name);
   while(*line && strncmp(line,"\r\n",2)) {
      const char *end=strstr(line,"\r\n");
      if(!end)return false;
      const char *colon=memchr(line,':',(size_t)(end-line));
      if(colon && (size_t)(colon-line)==name_len &&
         !g_ascii_strncasecmp(line,name,name_len)) {
         const char *start=colon+1;
         while(start<end && (*start==' ' || *start=='\t'))start++;
         while(end>start && (end[-1]==' ' || end[-1]=='\t'))end--;
         *value=start;*length=(size_t)(end-start);
         return true;
      }
      line=end+2;
   }
   return false;
}
static bool ws_header_token(const char *request,const char *header,
                            const char *token) {
   const char *value=NULL;
   size_t len=0;
   if(!ws_header_value(request,header,&value,&len))return false;
   const size_t toklen=strlen(token);
   const char *end=value+len;
   while(value<end) {
      while(value<end && (*value==',' || *value==' ' || *value=='\t'))
         value++;
      const char *next=memchr(value,',',(size_t)(end-value));
      if(!next)next=end;
      const char *last=next;
      while(last>value && (last[-1]==' ' || last[-1]=='\t'))last--;
      if((size_t)(last-value)==toklen &&
         !g_ascii_strncasecmp(value,token,toklen))return true;
      value=next<end?next+1:end;
   }
   return false;
}
static bool handshake(GInputStream *input,GOutputStream *output) {
   char request[4097]={0};
   size_t n=0;
   for(;n<4096u;n++) {
      if(!read_exact(input,request+n,1u))return false;
      if(n>=3 && !memcmp(request+n-3,"\r\n\r\n",4))break;
   }
   if(n>=4096 || strncmp(request,"GET /",5) ||
      !ws_header_token(request,"Upgrade","websocket") ||
      !ws_header_token(request,"Connection","Upgrade"))return false;
   const char *key=NULL;
   size_t key_len=0;
   if(!ws_header_value(request,"Sec-WebSocket-Key",&key,&key_len) ||
      key_len!=24u)return false;
   const char *end=key+key_len;
   char source[96];
   g_snprintf(source,sizeof(source),"%.*s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
              (int)(end-key),key);
   GChecksum *checksum=g_checksum_new(G_CHECKSUM_SHA1);
   if(!checksum)return false;
   g_checksum_update(checksum,(const guchar*)source,strlen(source));
   uint8_t digest[20];
   gsize digest_length=sizeof(digest);
   g_checksum_get_digest(checksum,digest,&digest_length);
   g_checksum_free(checksum);
   char *accept=g_base64_encode(digest,digest_length);
   char response[300];
   int count=g_snprintf(response,sizeof(response),
      "HTTP/1.1 101 Switching Protocols\r\n"
      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
      "Sec-WebSocket-Accept: %s\r\n\r\n",accept);
   g_free(accept);
   return count>0 && (size_t)count<sizeof(response) &&
      write_all(output,response,(size_t)count);
}
static gpointer run_peer(gpointer userdata) {
   peer_t *p=userdata;
   GIOStream *stream=G_IO_STREAM(p->conn);
   GTlsServerConnection *tls_conn=NULL;
   if(p->certificate) {
      GError *error=NULL;
      tls_conn=G_TLS_SERVER_CONNECTION(g_tls_server_connection_new(stream,
                                   p->certificate,&error));
      g_clear_error(&error);
      g_object_unref(p->certificate);
      if(!tls_conn || !g_tls_connection_handshake(G_TLS_CONNECTION(tls_conn),
                                                  NULL,&error)) {
         g_clear_error(&error);
         if(tls_conn)g_object_unref(tls_conn);
         g_io_stream_close(G_IO_STREAM(p->conn),NULL,NULL);
         g_main_context_invoke(NULL,peer_removed,p);
         return NULL;
      }
      stream=G_IO_STREAM(tls_conn);
   }
   GInputStream *input=g_io_stream_get_input_stream(stream);
   GOutputStream *output=g_io_stream_get_output_stream(stream);
   GSocket *socket=g_socket_connection_get_socket(p->conn);
   g_socket_set_timeout(socket,10);
   if(handshake(input,output)) {
      const char *hello="protocol:ExpertSDR3,1.9;device:RustyRig;";
      /* Separate TCI messages, never a fabricated rig state snapshot. */
      frame_send(output,1,hello,strlen(hello));
      for(;;) {
         uint8_t h[2];
         if(!read_exact(input,h,2))break;
         if(!(h[0]&0x80u) || !(h[1]&0x80u))break;
         unsigned op=h[0]&15u;
         size_t length=h[1]&127u;
         if(length==126u) {
            uint8_t ext[2];
            if(!read_exact(input,ext,2))break;
            length=((size_t)ext[0]<<8)|ext[1];
         } else if(length==127u)break;
         if(length>131072u)break;
         uint8_t mask[4];
         if(!read_exact(input,mask,4))break;
         uint8_t *payload=g_malloc(length+1);
         if(!payload)break;
         bool ok=read_exact(input,payload,length);
         for(size_t i=0;ok && i<length;i++)payload[i]^=mask[i&3u];
         payload[length]=0;
         if(ok && op==9u)ok=frame_send(output,10,payload,length);
         if(ok && op==1u && length<=RR_TCI_MAX_TEXT) {
            size_t start=0;
            while(start<length) {
               uint8_t *semi=memchr(payload+start,';',length-start);
               if(!semi)break;
               size_t chunk=(size_t)(semi-(payload+start))+1u;
               rr_tci_command_t c;
               rr_tci_request_t request={0};
               if(rr_tci_command_parse((const char*)payload+start,chunk,&c)) {
                  rr_tci_operation_t operation=
                     rr_tci_request_decode(&c,&request);
                  if(operation==RR_TCI_REQUEST_TRX ||
                     operation==RR_TCI_SET_VFO ||
                     operation==RR_TCI_SET_MODE) {
                     dispatch_t *d=g_new0(dispatch_t,1);
                     d->slot=p->slot;d->generation=p->generation;
                     d->request=request;
                     g_main_context_invoke(NULL,dispatch_main,d);
                  } /* PTT, audio and IQ never acquire an implicit path. */
               }
               start+=chunk;
            }
         }
         g_free(payload);
         if(!ok || op==8u)break;
      }
   }
   g_io_stream_close(stream,NULL,NULL);
   if(tls_conn)g_object_unref(tls_conn);
   g_main_context_invoke(NULL,peer_removed,p);
   return NULL;
}
static gboolean incoming(GSocketService *service,GSocketConnection *connection,
                         GObject *source,gpointer userdata) {
   (void)service;(void)source;
   unsigned slot=GPOINTER_TO_UINT(userdata);
   slot_t *s=&slots[slot];
   if(s->client || !rr_vrig_present(slot))return FALSE;
   peer_t *p=g_new0(peer_t,1);
   p->slot=slot;p->generation=++s->generation;
   p->conn=g_object_ref(connection);
   p->certificate=s->certificate?g_object_ref(s->certificate):NULL;
   s->client=g_object_ref(connection);
   s->connected=true;
   GThread *thread=g_thread_new("rr-tci-listener",run_peer,p);
   g_thread_unref(thread);
   return TRUE;
}
static bool tci_start_config(unsigned slot,const rrclient_tci_listener_config_t *c) {
   if(slot>=RR_SERCOM_VRIG_MAX || !rr_vrig_present(slot) ||
      slots[slot].service || !tci_config_valid(c))return false;
   GTlsCertificate *certificate=NULL;
   if(c->tls) {
      GError *error=NULL;
      certificate=g_tls_certificate_new_from_files(c->cert_file,c->key_file,&error);
      if(!certificate) {
         g_warning("TCI vrig%u TLS certificate: %s",
                   slot,error?error->message:"unavailable");
         g_clear_error(&error);
         return false;
      }
   }
   GInetAddress *ip=g_inet_address_new_from_string(c->bind);
   if(!ip && !g_ascii_strcasecmp(c->bind,"localhost"))
      ip=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
   if(!ip) {
      if(certificate)g_object_unref(certificate);
      return false;
   }
   GSocketAddress *addr=g_inet_socket_address_new(ip,(guint16)c->port);
   GSocketService *service=g_socket_service_new();
   GError *error=NULL;
   gboolean ok=g_socket_listener_add_address(G_SOCKET_LISTENER(service),
       addr,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_TCP,NULL,NULL,&error);
   if(!ok)g_warning("TCI vrig%u bind %s:%u: %s",slot,c->bind,c->port,
                    error?error->message:"address unavailable");
   g_clear_error(&error);
   g_object_unref(addr);g_object_unref(ip);
   if(!ok) {
      if(certificate)g_object_unref(certificate);
      g_object_unref(service);return false;
   }
   slot_t *state=&slots[slot];
   state->service=service;
   state->certificate=certificate;
   state->port=c->port;
   state->tls=c->tls;
   g_strlcpy(state->bind,c->bind,sizeof(state->bind));
   g_signal_connect(service,"incoming",G_CALLBACK(incoming),GUINT_TO_POINTER(slot));
   g_socket_service_start(service);
   return true;
}
bool rrclient_tci_listener_start(unsigned slot,unsigned port) {
   rrclient_tci_listener_config_t c;
   rrclient_tci_listener_config_get(slot,&c);
   c.port=port;
   c.enabled=true;
   if(!rrclient_tci_listener_config_set(slot,&c))return false;
   return tci_start_config(slot,&c);
}
bool rrclient_tci_listener_apply(unsigned slot) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   rrclient_tci_listener_config_t c;
   rrclient_tci_listener_config_get(slot,&c);
   rrclient_tci_listener_stop(slot);
   return !c.enabled || tci_start_config(slot,&c);
}
void rrclient_tci_listener_stop(unsigned slot) {
   if(slot>=RR_SERCOM_VRIG_MAX)return;
   slot_t *s=&slots[slot];
   ++s->generation; /* Revoke requests queued by the previous socket. */
   if(s->service) {
      g_socket_service_stop(s->service);
      g_socket_listener_close(G_SOCKET_LISTENER(s->service));
      g_object_unref(s->service);s->service=NULL;
   }
   if(s->client)
      g_io_stream_close(G_IO_STREAM(s->client),NULL,NULL);
   if(s->certificate) {
      g_object_unref(s->certificate);s->certificate=NULL;
   }
   s->port=0;
   s->bind[0]=0;
   s->tls=false;
}
void rrclient_tci_listener_shutdown(void) {
   for(unsigned i=0;i<RR_SERCOM_VRIG_MAX;i++)
      rrclient_tci_listener_stop(i);
}
bool rrclient_tci_listener_status(unsigned slot,unsigned *port) {
   if(slot>=RR_SERCOM_VRIG_MAX)return false;
   if(port)*port=slots[slot].port;
   return slots[slot].service!=NULL;
}
