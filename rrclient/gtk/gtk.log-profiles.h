/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RR_GTK_LOG_PROFILES_H
#define RR_GTK_LOG_PROFILES_H

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <rrclient/log.presets.h>

/* Server recipes are temporary verbosity increases for named, allowlisted
 * subsystems. No local wildcard baseline or protected categories. */
typedef struct {
   const char *name, *rules, *server_rules, *hint;
} LogPreset;
static const LogPreset log_presets[] = {
   /* An empty, explicitly selected server recipe restores local policy. */
   {"Normal", RRCLIENT_LOG_NORMAL_RULES, "",
    "Client: return to normal logging. Server: load and apply to end temporary diagnostics."},
   {"Transmit audio / PTT",
    "*:warn,audio.roomtx:debug,audio.tx.graph:debug,audio.tx.path:debug,audio.capture:debug,audio.graph.rate:debug,"
    "ic.pcm:debug,ic.worker:debug,ptt:debug,ptt.*:debug,modem:debug,modem.*:debug,cat.*:debug,"
    "media.codec:debug,media.direct:debug,media.talker:debug,media.decoder:debug,ws.media:debug,fwdsp.*:debug",
    "audio.graph:debug,audio.graph.playback:debug,audio.device:debug,audio.ic:debug,audio.testgen:debug,media.talker:debug,"
    "media.decoder:debug,media.direct:debug,ws.media:debug,fwdsp.*:debug",
    "Key once and follow the first missing step: audio input, PTT grant, codec, network, or server playback."},
   {"Audio devices / no sound",
    "*:warn,gtk.audio-devices:debug,gtk.srvrouting.devices:debug,audio.device:debug,audio.capture:debug,"
    "audio.playback:debug,audio.rx.path:debug,media.encoder:debug,fwdsp.*:info",
    "audio.device:debug,audio.graph.capture:debug,audio.graph.playback:debug,audio.virtual:debug,"
    "routing:debug,media.encoder:debug,fwdsp.*:info",
    "Refresh devices or try one playback/capture operation. Check the machine where the device is plugged in."},
   {"Remote Routing / Apply",
    "*:warn,gtk.srvrouting.*:debug,gtk.server-routing:debug,rrproto.admin:debug,relay.admin:debug",
    "routing:debug,routing.*:debug,rrproto.admin:debug,audio.graph:debug,audio.graph.*:debug,backend.*:info",
    "Open the Remote tab or apply one edit. Look for the first failed request, validation, or live activation."},
   {"Codec / media transport",
    "*:warn,ws.media:debug,media.codec:debug,media.direct:debug,media.rtp:debug,audio.roomtx:debug,fwdsp.*:debug",
    "ws.media:debug,media.encoder:debug,media.decoder:debug,media.direct:debug,media.rtp:debug,fwdsp.*:debug",
    "Reproduce one codec switch or compare direct and relayed audio without enabling unrelated traffic."},
   {"Radio control / CAT",
    "*:warn,gtk.srvrouting.backend:debug,backend.*:debug,rig.*:debug,cat.*:debug,serial.*:debug",
    "backend:debug,backend.*:debug,rig.*:debug,rrproto.admin:info",
    "Run the rig's CAT test once. Check the backend address or serial settings mentioned in the reply."},
   {"Connection / sign-in",
    "*:warn,connman.*:debug,auth.*:info,rrproto.auth:info,mesh.identity:info",
    NULL, "Reconnect once and look for the first failed stage: transport, trust, or sign-in. Client only."},
   /* A cross-subsystem report with latency, audio quality and stall context.
    * Keep unrelated network, chat and hardware traffic at WARN. */
   {"Profiling / performance", "*:warn,profiling.*:debug,profile.*:debug,core.scheduler:debug,core.thread:debug,core.event:debug,audio.*:info,fwdsp.*:info,gtk."
                               "*:info,local.bridge:info,local.bridge.*:info,profile.media.rtp:debug",
    "profile.*:debug,profiling.*:debug,core.scheduler:debug", NULL},
   {"Core stalls / freezes", "*:warn,core.scheduler:debug,core.thread:debug,core.event:debug,profiling.gtk:debug", "core.scheduler:debug,core.thread:debug,core.event:debug", NULL},
   {"SDR connection / directory", "*:warn,receiver.*:debug,sdr.*:debug,local.bridge.*:debug,bridge:debug", "receiver.*:debug,sdr.*:debug,local.bridge:debug", NULL},
   {"Audio / underruns", "*:warn,audio.*:debug,profiling.audio:debug,core.scheduler:debug,fwdsp.*:debug,profile.media.rtp:debug,media.rtp:debug,ws.media:debug", "audio.*:debug,profiling.audio:debug,fwdsp.*:debug,media.rtp:debug,ws.media:debug", NULL},
   {"Patchbay / DSP", "*:warn,audio.*:debug,profiling.audio:debug,routing.*:debug,gtk.routing:debug,core.scheduler:debug", "audio.*:debug,routing.*:debug,profiling.audio:debug", NULL},
   {"Modems / decoders", "*:warn,modem.*:debug,decoder.*:debug,audio.*:info", NULL, NULL},
   /* Setup recipes: only the subsystem groups needed to investigate the
    * chosen task get DEBUG, while unrelated GTK, scheduler and directory
    * activity remains WARN+. These also apply to a selected server. */
   {"New rig troubleshooting",
    "*:warn,rig.*:debug,backend.*:debug,cat.*:debug,flrig.*:debug,hamlib.*:debug,"
    "serial.*:info,ptt.*:debug,media.*:debug,ws.media:debug,audio.*:info,audio.tx.graph:debug,audio.rx.path:debug,"
    "pcm.*:debug,fwdsp.*:info,routing.*:debug,gtk.routing:info,"
    "gtk.server-routing:debug,gtk.srvrouting:debug,rrproto.admin:debug,"
    "rrproto.wire:debug,rrproto.srv:warn", "rig.*:debug,backend.*:debug,media.*:debug,audio.*:info,routing.*:debug,fwdsp.*:info", NULL},
   {"New Station T/S",
    "*:warn,auth.*:info,rrproto.auth:debug,rrproto.wire:debug,rrproto.admin:debug,"
    "connman.*:debug,connman:debug,mesh.identity:info,media.*:debug,ws.media:debug,"
    "audio.device:debug,audio.capture:debug,audio.playback:debug,audio.tx:debug,audio.tx.graph:debug,audio.rx.path:debug,"
    "routing.*:debug,gtk.server-routing:debug,gtk.srvrouting:debug,"
    "fwdsp.*:info,backend.*:info,ptt.*:info", "backend.*:info,audio.*:debug,routing.*:debug,media.*:debug,ws.media:debug", NULL},
   {"New Cluster T/S",
    "*:warn,mesh.*:debug,relay.*:debug,rrproto.*:debug,auth.*:info,"
    "connman.*:debug,connman:debug,ws.cap:debug,ws.media:debug,"
    "media.rtp:debug,media.direct:debug,media.*:info,"
    "routing.*:info,gtk.server-routing:debug,gtk.srvrouting:debug,"
    "core.scheduler:warn", "ws.media:debug,media.direct:debug,media.rtp:debug,rrproto.admin:debug,routing.*:info", NULL},
   {"Network / cluster", "*:warn,connman.*:debug,media.*:debug,mesh.*:debug,ws.*:debug", "ws.media:debug,media.*:debug,rrproto.admin:debug", NULL},
   {"GTK UI / windows", "*:warn,gtk.*:debug,profiling.gtk:debug,core.scheduler:debug", NULL, NULL},
   {"Everything (very verbose)", "*:debug", NULL, NULL}
};

/* Only the deliberately loaded Normal recipe may clear an override.
 * An empty draft or whitespace-only edit is not a server command. */
typedef enum {
   RR_SERVER_LOG_NEEDS_RULES,
   RR_SERVER_LOG_APPLY,
   RR_SERVER_LOG_RESET
} RrServerLogAction;

static inline RrServerLogAction rr_server_log_action(const char *rules, bool reset_loaded) {
   if (rules && *rules) {
      for (const unsigned char *p = (const unsigned char *)rules; *p; ++p) {
         if (!isspace(*p)) {
            return RR_SERVER_LOG_APPLY;
         }
      }
      return RR_SERVER_LOG_NEEDS_RULES;
   }
   return reset_loaded ? RR_SERVER_LOG_RESET : RR_SERVER_LOG_NEEDS_RULES;
}

#endif
