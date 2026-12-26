// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* Local serial, PTY and WSJT-X catalog projection; GTK owner thread only. */
#include "gtk.catalog.internal.h"
#include "gtk.serial.h"
#include <rrclient/wsjtx.h>
#include <rrclient/tci.listener.h>
#include <rrclient/tci.client.h>
#include <rrclient/sercom.h>
#include <rrclient/vrig.audio.h>
#include <rrclient/audio.route.model.h>
#include <rrclient/audio.ids.h>
#include <rrclient/database.h>
#include <librustyrig/midi.h>
#include <librustyaxe/core.h>
#include <sys/stat.h>
#include <string.h>
#include <stdio.h>

/* Local serial endpoints remain visible even when a server/resource disappears. */
struct local_scan {
   GHashTable *seen;
};
static void resource_local_named(const char *name, struct local_scan *scan) {
   if (!strcmp(name, "wsjtx")) {
      return;
   }
   rr_sercom_info_t info;
   bool attached = rr_sercom_info(name, &info);

   if (!attached) {
      char *key = g_strdup_printf("serial.%s", name);
      const char *service = cfg_get(key);
      g_free(key);
      key = g_strdup_printf("serial:%s.path", name);
      const char *path = cfg_get(key);
      g_free(key);
      info = (rr_sercom_info_t){name, service ? service : "none", "", path ? path : "Automatic PTY path", "Configured"};
   }
   g_hash_table_add(scan->seen, g_strdup(name));
   GtkTreeRowReference *reference = g_hash_table_lookup(browser->local_rows, name);
   GtkTreeIter iter;

   if (reference) {
      GtkTreePath *path = gtk_tree_row_reference_get_path(reference);

      if (!path) {
         return;
      }
      gtk_tree_model_get_iter(GTK_TREE_MODEL(browser->store), &iter, path);
      gtk_tree_path_free(path);
   } else {
      gtk_tree_store_append(browser->store, &iter, &browser->serial_root);
      GtkTreePath *path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &iter);
      reference = gtk_tree_row_reference_new(GTK_TREE_MODEL(browser->store), path);
      gtk_tree_path_free(path);
      g_hash_table_insert(browser->local_rows, g_strdup(name), reference);
      gtk_tree_store_set(browser->store, &iter, NAME, name, KIND, attached ? "attachment" : "local-port", BINDING, attached ? name : "", -1);
   }
   char *details = g_strdup_printf("%s → %s · %s", info.path, info.service, *info.profile ? info.profile : "follows active server");
   resource_set_string(&iter, DETAILS, details);
   resource_set_string(&iter, STATE, info.state);
   resource_set_string(&iter, KIND, attached ? "attachment" : "local-port");
   resource_set_string(&iter, BINDING, attached ? name : "");
   resource_set_string(&iter, OURS,
                       !attached                                                             ? "Not connected"
                       : !strcmp(info.state, "Attached") || !strcmp(info.state, "Connected") ? "Attached locally"
                                                                                             : "Not connected");
   resource_set_string(&iter, PROFILE, info.profile);
   resource_set_string(&iter, SERVICE, info.service);
   g_free(details);
}

/* Physical serial devices are discovered independently of configured PTYs. Do not open devices just to enumerate them. */
static void resource_local_device(const char *name, const char *path, struct local_scan *scan) {
   if (g_hash_table_contains(scan->seen, name)) {
      return;
   }
   g_hash_table_add(scan->seen, g_strdup(name));
   GtkTreeRowReference *reference = g_hash_table_lookup(browser->local_rows, name);
   GtkTreeIter iter;

   if (reference) {
      GtkTreePath *tree_path = gtk_tree_row_reference_get_path(reference);

      if (!tree_path) {
         return;
      }
      gtk_tree_model_get_iter(GTK_TREE_MODEL(browser->store), &iter, tree_path);
      gtk_tree_path_free(tree_path);
   } else {
      gtk_tree_store_append(browser->store, &iter, &browser->serial_root);
      GtkTreePath *tree_path = gtk_tree_model_get_path(GTK_TREE_MODEL(browser->store), &iter);
      reference = gtk_tree_row_reference_new(GTK_TREE_MODEL(browser->store), tree_path);
      gtk_tree_path_free(tree_path);
      g_hash_table_insert(browser->local_rows, g_strdup(name), reference);
   }
   resource_set_string(&iter, NAME, name);
   resource_set_string(&iter, KIND, "device");
   resource_set_string(&iter, STATE, "Available");
   resource_set_string(&iter, DETAILS, path);
   resource_set_string(&iter, BINDING, "");
   resource_set_string(&iter, SERVICE, "local.raw");
   resource_set_string(&iter, PROFILE, "");
   resource_set_string(&iter, OURS, "Physical serial device");
}

static bool resource_serial_device_name(const char *name) {
   static const char *prefixes[] = {"ttyS", "ttyUSB", "ttyACM", "ttyAMA", "ttyTHS", "ttyXRUSB", "rfcomm"};

   for (guint i = 0; i < G_N_ELEMENTS(prefixes); i++) {
      if (g_str_has_prefix(name, prefixes[i])) {
         return true;
      }
   }

   return false;
}

/* Legacy serial8250 registers placeholder ttyS ports on many PCs.
 * /proc/tty/driver/serial identifies these as uart:unknown; don't hide configured endpoints, only raw auto-discovered device nodes. */
static gboolean resource_serial_placeholder(const char *name) {
   if (!g_str_has_prefix(name, "ttyS")) {
      return FALSE;
   }
   const char *suffix = name + 4;

   if (!g_ascii_isdigit(*suffix)) {
      return FALSE;
   }

   for (const char *p = suffix; *p; ++p) {
      if (!g_ascii_isdigit(*p)) {
         return FALSE;
      }
   }

   gchar *contents = NULL;

   if (!g_file_get_contents("/proc/tty/driver/serial", &contents, NULL, NULL)) {
      return FALSE;
   }
   guint number = (guint)g_ascii_strtoull(suffix, NULL, 10);
   gboolean unknown = FALSE;
   gchar **lines = g_strsplit(contents, "\n", -1);

   for (guint i = 0; lines[i]; ++i) {
      char *p = lines[i];
      while (g_ascii_isspace(*p)) {
         ++p;
      }
      char *end = NULL;
      guint64 index = g_ascii_strtoull(p, &end, 10);

      if (end != p && *end == ':' && index == number) {
         unknown = strstr(end, "uart:unknown") != NULL;
         break;
      }
   }

   g_strfreev(lines);
   g_free(contents);

   return unknown;
}

static void resource_discover_devices(struct local_scan *scan) {
   GDir *dir = g_dir_open("/dev", 0, NULL);

   if (!dir) {
      return;
   }
   const char *name;
   while ((name = g_dir_read_name(dir))) {
      if (!resource_serial_device_name(name) || g_hash_table_contains(scan->seen, name) || resource_serial_placeholder(name)) {
         continue;
      }
      char *path = g_build_filename("/dev", name, NULL);
      struct stat st;

      if (stat(path, &st) == 0 && S_ISCHR(st.st_mode)) {
         resource_local_device(name, path, scan);
      }
      g_free(path);
   }
   g_dir_close(dir);
}

static void resource_local_port(rr_serial_t *port, void *data) {
   resource_local_named(rr_serial_name(port), data);
}

/* WSJT-X is a client-local UDP service. Reuse existing rows to avoid disturbing Explorer expansion and selection every two seconds. */
typedef struct {
   GtkTreeIter root;
} wsjtx_tree_context;
static GtkTreeIter wsjtx_tree_child(GtkTreeIter *parent, const char *name, const char *kind) {
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   GtkTreeIter child;

   for (gboolean ok = gtk_tree_model_iter_children(model, &child, parent); ok; ok = gtk_tree_model_iter_next(model, &child)) {
      char *old_name = NULL, *old_kind = NULL;
      gtk_tree_model_get(model, &child, NAME, &old_name, KIND, &old_kind, -1);
      gboolean match = !g_strcmp0(old_name, name) && !g_strcmp0(old_kind, kind);
      g_free(old_name);
      g_free(old_kind);

      if (match) {
         return child;
      }
   }

   gtk_tree_store_append(browser->store, &child, parent);
   gtk_tree_store_set(browser->store, &child, NAME, name, KIND, kind, -1);

   return child;
}

static void wsjtx_tree_field(const char *id, const char *group, const char *key, const char *value, void *data) {
   wsjtx_tree_context *ctx = data;
   GtkTreeIter peer = wsjtx_tree_child(&ctx->root, id, "network-service");
   GtkTreeIter folder = wsjtx_tree_child(&peer, group, "group");
   GtkTreeIter field = wsjtx_tree_child(&folder, key, "network-service");
   resource_set_string(&field, STATE, value);
}

/* Local VRig and virtual sound device inventory is read directly from the
 * public core registries, never inferred from saved graph labels or a remote
 * catalog. Preserve rows across ticks so expansion/selection survives. */
static GtkTreeIter resource_virtual_group(const char *name) {
   return wsjtx_tree_child(&browser->local_root,name,"group");
}
static void resource_virtual_prune(GtkTreeIter *group, const gboolean *present) {
   GtkTreeIter row;
   GtkTreeModel *model=GTK_TREE_MODEL(browser->store);
   for(gboolean more=gtk_tree_model_iter_children(model,&row,group);more;) {
      gchar *binding=NULL;
      gtk_tree_model_get(model,&row,BINDING,&binding,-1);
      gchar *end=NULL;
      guint64 slot=binding && *binding?g_ascii_strtoull(binding,&end,10):G_MAXUINT;
      gboolean keep=end && !*end && slot<RR_SERCOM_VRIG_MAX && present[slot];
      g_free(binding);
      if(keep) more=gtk_tree_model_iter_next(model,&row);
      else more=gtk_tree_store_remove(browser->store,&row);
   }
}
static void resource_local_virtual_update(void) {
   GtkTreeIter rigs=resource_virtual_group("Virtual Rigs");
   GtkTreeIter cards=resource_virtual_group("Virtual Sound Cards");
   gboolean present[RR_SERCOM_VRIG_MAX]={0};
   guint rig_count=0,export_count=0,ready_count=0;
   for(unsigned slot=0;slot<RR_SERCOM_VRIG_MAX;slot++) {
      if(!rr_vrig_present(slot)) continue;
      present[slot]=TRUE;
      rig_count++;
      gboolean enabled=rr_vrig_audio_enabled(slot);
      gboolean ready=rr_vrig_audio_ready(slot);
      guint channels=rr_vrig_audio_channels(slot);
      if(enabled) export_count++;
      if(ready) ready_count++;
      const char *export_state=!enabled?"Export disabled":
         ready?"Audio ready":"Audio starting / unavailable";
      gchar *rig_name=g_strdup_printf("vrig%u",slot);
      gchar *slot_key=g_strdup_printf("%u",slot);
      GtkTreeIter rig=wsjtx_tree_child(&rigs,rig_name,"local");
      gchar *rig_details=g_strdup_printf(
         "Virtual rig slot %u · local CAT/GPS/PCM block · %s · %u channel%s · "
         "virtual sound export: rrclient-vrig%u",
         slot,export_state,channels,channels==1?"":"s",slot);
      resource_set_string(&rig,STATE,export_state);
      resource_set_string(&rig,DETAILS,rig_details);
      resource_set_string(&rig,BINDING,slot_key);
      resource_set_string(&rig,PROFILE,"");
      g_free(rig_details);
      /* Numbered CAT/GPS endpoints belong to the VRig even when unbound.
       * Reuse the existing serial registry rather than inventing PTY paths. */
      for(unsigned p=0;p<2;p++) {
         gchar *port_name=g_strdup_printf("tty%s%u",p?"GPS":"CAT",slot);
         rr_sercom_info_t port={0};
         gboolean available=rr_sercom_info(port_name,&port);
         GtkTreeIter endpoint=wsjtx_tree_child(&rig,port_name,"local-port");
         gchar *summary=available?
            g_strdup_printf("%s · %s",port.path?port.path:"Path unavailable",
               port.service?port.service:"") :
            g_strdup("Serial endpoint not currently registered");
         resource_set_string(&endpoint,STATE,available?port.state:"Unavailable");
         resource_set_string(&endpoint,DETAILS,summary);
         resource_set_string(&endpoint,BINDING,port_name);
         resource_set_string(&endpoint,SERVICE,available?port.service:"");
         resource_set_string(&endpoint,PROFILE,available?port.profile:"");
         g_free(summary);
         g_free(port_name);
      }
      /* These are actual configured source references; do not invent wires. */
      size_t rx=rr_vrig_rx_sources(slot,NULL,0);
      size_t tx=rr_vrig_tx_sources(slot,NULL,0);
      gchar *routing=g_strdup_printf("RX sources: %zu · TX sources: %zu",rx,tx);
      GtkTreeIter inputs=wsjtx_tree_child(&rig,"Audio routing","group");
      resource_set_string(&inputs,STATE,routing);
      resource_set_string(&inputs,DETAILS,
         "Counts of configured local VRig source references, including offline endpoints.");
      g_free(routing);
      GtkTreeIter card=wsjtx_tree_child(&cards,rig_name,"device");
      gchar *card_details=g_strdup_printf(
         "Pulse/PipeWire virtual full-duplex device · 48 kHz · %u channel%s · "
         "application playback: rrclient-vrig%u-tx · "
         "application recording: rrclient-vrig%u-rx · "
         "internal monitor sink: rrclient-vrig%u-rx-internal",
         channels,channels==1?"":"s",slot,slot,slot);
      resource_set_string(&card,STATE,export_state);
      resource_set_string(&card,DETAILS,card_details);
      resource_set_string(&card,BINDING,slot_key);
      resource_set_string(&card,SERVICE,"pulse");
      resource_set_string(&card,PROFILE,"");
      g_free(card_details);
      /* Endpoint rows use literal device names so Find can match them.
       * Their state follows the owner export; no host probe is performed. */
      const char *suffixes[]={"tx","rx","rx-internal"};
      const char *roles[]={"Playback (application TX)","Recording (application RX)",
                           "Internal monitor sink"};
      for(guint i=0;i<G_N_ELEMENTS(suffixes);i++) {
         gchar *name=g_strdup_printf("rrclient-vrig%u-%s",slot,suffixes[i]);
         GtkTreeIter endpoint=wsjtx_tree_child(&card,name,"device");
         resource_set_string(&endpoint,STATE,export_state);
         resource_set_string(&endpoint,DETAILS,roles[i]);
         resource_set_string(&endpoint,BINDING,name);
         resource_set_string(&endpoint,PROFILE,"");
         g_free(name);
      }
      g_free(rig_name);g_free(slot_key);
   }
   resource_virtual_prune(&rigs,present);
   resource_virtual_prune(&cards,present);
   gchar *summary=g_strdup_printf("%u configured virtual rigs",rig_count);
   resource_set_string(&rigs,STATE,summary);g_free(summary);
   summary=g_strdup_printf("%u enabled exports · %u ready",export_count,ready_count);
   resource_set_string(&cards,STATE,summary);g_free(summary);
}

/* Device configuration creates graph identities, not audio cables.
 * Show the selected physical hardware and its DSP children even while the
 * workers are idle; the runtime graph remains authoritative for health. */
static unsigned resource_local_audio_slot(const char *device, bool capture) {
   char *identity = g_strdup_printf("%s:%s", capture ? "capture" : "playback", device);
   char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
   char *key = g_strdup_printf("audio.device.identity.%s.slot", hash);
   char *saved = rrclient_database_setting_get(key);
   char *end = NULL;
   guint64 number = saved && *saved ? g_ascii_strtoull(saved, &end, 10) : 0;
   unsigned slot = end && !*end && number > 0 && number < G_MAXUINT ?
                   (unsigned)number : 0;
   if (slot) {
      char *owner_key = g_strdup_printf("audio.device.slot.%u.owner", slot);
      char *owner = rrclient_database_setting_get(owner_key);
      if (g_strcmp0(owner, identity)) slot = 0;
      g_free(owner); g_free(owner_key);
   }
   g_free(saved); g_free(key); g_free(hash); g_free(identity);
   return slot;
}
static void resource_local_audio_update(void) {
   GtkTreeIter group = wsjtx_tree_child(&browser->local_root,
                                       "Physical Audio DSP", "group");
   GPtrArray *choices = rr_audio_route_devices_collect(
      cfg_get("audio.capture-devices"), cfg_get("audio.playback-devices"),
      cfg_get("audio.capture-device"), cfg_get("audio.playback-device"));
   GString *signature = g_string_new("");
   if (choices) for (guint i = 0; i < choices->len; i++) {
      const rr_audio_route_device_selection_t *choice = g_ptr_array_index(choices, i);
      const char *device = choice->name;
      unsigned slot = 0;
      if (!choice->primary) {
         slot = resource_local_audio_slot(device, choice->capture);
      }
      g_string_append_printf(signature, "%s:%s:%u:%u;",
         choice->capture ? "in" : "out", device, choice->primary, slot);
   }
   static char *previous;
   GtkTreeIter first;
   const gboolean children_missing =
      !gtk_tree_model_iter_children(GTK_TREE_MODEL(browser->store), &first, &group);
   if (g_strcmp0(previous, signature->str) ||
       (choices && choices->len && children_missing)) {
      g_free(previous);
      previous = g_string_free(signature, FALSE);
      GtkTreeIter child;
      while (gtk_tree_model_iter_children(GTK_TREE_MODEL(browser->store), &child, &group))
         gtk_tree_store_remove(browser->store, &child);
      if (choices) for (guint i = 0; i < choices->len; i++) {
         const rr_audio_route_device_selection_t *choice = g_ptr_array_index(choices, i);
         const char *device = choice->name;
         unsigned slot = 0;
         if (!choice->primary) {
            slot = resource_local_audio_slot(device, choice->capture);
            if (!slot) continue; /* Register at Apply before advertising an ID. */
         }
         char id[64];
         g_snprintf(id, sizeof(id), "local.dsp%u.%s.%s", slot,
            choice->capture ? "mic" : "speaker",
            choice->capture ? "lq" : "hq");
         GtkTreeIter node = wsjtx_tree_child(&group, id, "device");
         resource_set_string(&node, DETAILS, device);
         resource_set_string(&node, STATE, "Selected; PCM requires explicit cables");
         resource_set_string(&node, BINDING, id);
         if (choice->capture) {
            char hq[64], src[64];
            g_snprintf(hq, sizeof(hq), "local.dsp%u.mic.hq", slot);
            g_snprintf(src, sizeof(src), "local.dsp%u.mic.resample.lq", slot);
            GtkTreeIter native = wsjtx_tree_child(&node, hq, "source");
            resource_set_string(&native, STATE, "Native-rate capture");
            GtkTreeIter converter = wsjtx_tree_child(&node, src, "processor");
            resource_set_string(&converter, STATE, "HQ → 16 kHz; wiring manual");
         } else if (choice->primary) {
            GtkTreeIter mixer = wsjtx_tree_child(&node, "local.mix.rx.hq", "mixer");
            resource_set_string(&mixer, STATE, "RX mix; sink cable is manual");
         } else {
            char *mix = rr_client_speaker_mixer_id(id);
            if (mix) {
               GtkTreeIter mixer = wsjtx_tree_child(&node, mix, "mixer");
               resource_set_string(&mixer, STATE, "Disconnected until wired");
               g_free(mix);
            }
         }
      }
   } else {
      g_string_free(signature, TRUE);
   }
   char *status = g_strdup_printf("%u selected hardware endpoint%s; cables manual",
                                 choices ? choices->len : 0,
                                 choices && choices->len == 1 ? "" : "s");
   resource_set_string(&group, STATE, status);
   g_free(status);
   if (choices) g_ptr_array_unref(choices);
}
/* Local MIDI inventory uses the same catalog device kind as remote
 * servers. Refresh at a modest interval, and keep tree row selections stable
 * unless the actual port/mapping set changes. No device input is opened. */
static void resource_midi_alias_row(const char *key, const char *value,
                                    void *user) {
   GHashTable *aliases = user;
   if (key && value && *value &&
       g_str_has_prefix(key, "midi.device.")) {
      g_hash_table_replace(aliases, g_strdup(value),
                           g_strdup(key + strlen("midi.device.")));
   }
}

static void resource_local_midi_update(void) {
   static gint64 last_scan_us;
   static char *last_snapshot;
   static gboolean backend_missing;
   const gint64 now = g_get_monotonic_time();
   /* Avoid scanning optional module locations every ten seconds on the
    * overwhelming majority of clients that have no MIDI package. */
   const gint64 interval = backend_missing ?
      60 * G_USEC_PER_SEC : 10 * G_USEC_PER_SEC;
   if (last_scan_us && now - last_scan_us < interval) {
      return;
   }
   last_scan_us = now;

   char reason[192] = {0};
   rr_midi_host_t *host = rr_midi_host_load_installed(
      reason, sizeof(reason));
   backend_missing = host == NULL;
   const size_t total = host ? rr_midi_host_enumerate(host, NULL, 0) : 0;
   const size_t cap = MIN(total, 128u);
   rr_midi_device_t *devices = g_new0(
      rr_midi_device_t, cap ? cap : 1u);
   const size_t count = host ?
      MIN(rr_midi_host_enumerate(host, devices, cap), cap) : 0;
   GHashTable *aliases = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, g_free);
   rrclient_database_setting_foreach_prefix(
      "midi.device.", resource_midi_alias_row, aliases);

   GString *inventory = g_string_new(host ?
      rr_midi_host_platform(host) : "unavailable");
   for (size_t i = 0; i < count; i++) {
      const rr_midi_device_t *device = &devices[i];
      const char *alias = g_hash_table_lookup(aliases, device->id);
      g_string_append_printf(inventory, "\n%s:%s:%s",
                             device->id, device->name,
                             alias ? alias : "");
   }
   char *digest = g_compute_checksum_for_string(
      G_CHECKSUM_SHA256, inventory->str, -1);
   g_string_free(inventory, TRUE);

   GtkTreeIter group, node;
   GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
   gboolean found = FALSE;
   for (gboolean child = gtk_tree_model_iter_children(
          model, &group, &browser->local_root);
        child; child = gtk_tree_model_iter_next(model, &group)) {
      char *name = NULL, *kind = NULL;
      gtk_tree_model_get(model, &group,
                         NAME, &name, KIND, &kind, -1);
      found = !g_strcmp0(name, "MIDI Devices") &&
              !g_strcmp0(kind, "group");
      g_free(name);
      g_free(kind);
      if (found) {
         break;
      }
   }
   if (!found) {
      gtk_tree_store_append(browser->store, &group, &browser->local_root);
      gtk_tree_store_set(browser->store, &group,
         NAME, "MIDI Devices", KIND, "group", PROFILE, "", -1);
   }
   if (found && !g_strcmp0(digest, last_snapshot)) {
      g_free(digest);
      g_hash_table_destroy(aliases);
      g_free(devices);
      if (host) {
         rr_midi_host_unload(host);
      }
      return;
   }
   g_free(last_snapshot);
   last_snapshot = digest;

   while (gtk_tree_model_iter_children(model, &node, &group)) {
      gtk_tree_store_remove(browser->store, &node);
   }
   char state[192];
   if (!host) {
      g_snprintf(state, sizeof(state),
         "Optional MIDI backend unavailable — install rustyrig-midi");
   } else {
      g_snprintf(state, sizeof(state), "%zu input port%s · %s",
                 count, count == 1 ? "" : "s",
                 rr_midi_host_platform(host));
   }
   gtk_tree_store_set(browser->store, &group, STATE, state,
                      DETAILS, host ? "USB MIDI and keyboard inputs on this PC"
                                    : reason, -1);
   for (size_t i = 0; i < count; i++) {
      const rr_midi_device_t *device = &devices[i];
      const char *alias = g_hash_table_lookup(aliases, device->id);
      char *label = g_strdup_printf("%s (%s)", device->name, device->id);
      char *details = g_strdup_printf(
         "MIDI input on this client. Host port: %s. "
         "Controller mapping: %s. "
         "Manage in Local Routing > Add > External > MIDI Controller. "
         "Discovery never opens the device or changes PTT.",
         device->id, alias ? alias : "(not configured)");
      gtk_tree_store_append(browser->store, &node, &group);
      gtk_tree_store_set(browser->store, &node,
         NAME, label, KIND, "midi-device", STATE, "Available",
         DETAILS, details, SERVICE, device->id, PROFILE, "", -1);
      g_free(label);
      g_free(details);
   }
   g_hash_table_destroy(aliases);
   g_free(devices);
   if (host) {
      rr_midi_host_unload(host);
   }
}

void resource_local_update(void) {
   resource_local_virtual_update();
   resource_local_audio_update();
   resource_local_midi_update();
   struct local_scan scan = {g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL)};
   rr_serial_foreach(resource_local_port, &scan);
   GList *configured = gtk_serial_configured_names();

   for (GList *item = configured; item; item = item->next) {
      if (!g_hash_table_contains(scan.seen, item->data)) {
         resource_local_named(item->data, &scan);
      }
   }

   g_list_free_full(configured, g_free);
   resource_discover_devices(&scan);

   /* Each virtual rig owns one stable TCI listener resource, independently
    * of serial discovery and the shared WSJT-X reporter. */
   {
      GtkTreeIter root=wsjtx_tree_child(&browser->network_root,
         "TCI listeners","group");
      guint configured=0,online=0;
      for(unsigned slot=0;slot<RR_SERCOM_VRIG_MAX;slot++) {
         if(!rr_vrig_present(slot))continue;
         rrclient_tci_listener_config_t config;
         rrclient_tci_listener_config_get(slot,&config);
         char address[128]={0};
         bool tls=false,connected=false;
         gboolean running=rrclient_tci_listener_address(slot,address,
                                   sizeof(address),&tls,&connected);
         if(config.enabled)configured++;
         if(running)online++;
         gchar *name=g_strdup_printf("vrig%u TCI",slot);
         GtkTreeIter service=wsjtx_tree_child(&root,name,"network-service");
         gchar *url=g_strdup_printf("%s://%s:%u/",
            config.tls?"wss":"ws",config.bind,config.port);
         gchar *details=g_strdup_printf(
            "Virtual rig vrig%u · %s · %s · TCI CAT/PTT control via ttyCAT%u. "
            "TX follows the virtual-rig backend and bound server permissions.",
            slot,url,
            config.tls?"TLS certificate enabled":"Plain WebSocket",slot);
         resource_set_string(&service,STATE,
            running?(connected?"Connected":"Listening"):
            config.enabled?"Cannot bind":"Disabled");
         resource_set_string(&service,DETAILS,details);
         resource_set_string(&service,SERVICE,url);
         resource_set_string(&service,BINDING,name);
         resource_set_string(&service,PROFILE,"");
         resource_set_string(&service,OURS,connected?"1 client":
                                   running?"Awaiting connection":"");
         gchar *outbound_name=g_strdup_printf("vrig%u outbound",slot);
         GtkTreeIter outbound=wsjtx_tree_child(&root,outbound_name,
                                                "network-service");
         g_free(outbound_name);
         char remote[1025]={0};
         bool connected_out=false;
         const bool running_out=rrclient_tci_client_status(slot,remote,
                                   sizeof(remote),&connected_out);
         char saved_url[1025]={0};
         const bool configured_out=rrclient_tci_client_config_get(slot,
                                   saved_url,sizeof(saved_url));
         resource_set_string(&outbound,STATE,running_out?
            (connected_out?"Connected":"Connecting"):
            configured_out?"Configured (offline)":"Disabled");
         resource_set_string(&outbound,DETAILS,configured_out?saved_url:
            "Optional TCI server connection for this virtual rig.");
         resource_set_string(&outbound,SERVICE,configured_out?saved_url:"");
         resource_set_string(&outbound,PROFILE,"");
         g_free(name);g_free(url);g_free(details);
      }
      gchar *state=g_strdup_printf("%u enabled · %u listening",
                                   configured,online);
      resource_set_string(&root,STATE,state);
      g_free(state);
   }
   {
      GtkTreeIter service;
      GtkTreeModel *model = GTK_TREE_MODEL(browser->store);
      gboolean found = FALSE;

      for (gboolean more = gtk_tree_model_iter_children(model, &service, &browser->network_root); more; more = gtk_tree_model_iter_next(model, &service)) {
         char *name = NULL;
         gtk_tree_model_get(model, &service, NAME, &name, -1);
         found = !g_strcmp0(name, "WSJTX Reporting");
         g_free(name);

         if (found) {
            break;
         }
      }

      if (!found) {
         gtk_tree_store_append(browser->store, &service, &browser->network_root);
         gtk_tree_store_set(browser->store, &service, NAME, "WSJTX Reporting", KIND, "network-service", -1);
      }
      char status[64], connection[128], details[640];
      rrclient_wsjtx_status(status, sizeof(status), connection, sizeof(connection), details, sizeof(details));
      resource_set_string(&service, STATE, status);
      resource_set_string(&service, OURS, connection);
      resource_set_string(&service, DETAILS, details);
      wsjtx_tree_context ctx = {.root = service};
      rrclient_wsjtx_foreach_field(wsjtx_tree_field, &ctx);
   }
   GHashTableIter cursor;
   gpointer name, value;
   g_hash_table_iter_init(&cursor, browser->local_rows);
   while (g_hash_table_iter_next(&cursor, &name, &value)) {
      if (g_hash_table_contains(scan.seen, name)) {
         continue;
      }
      GtkTreePath *path = gtk_tree_row_reference_get_path(value);
      GtkTreeIter iter;

      if (path && gtk_tree_model_get_iter(GTK_TREE_MODEL(browser->store), &iter, path)) {
         gtk_tree_store_remove(browser->store, &iter);
      }

      if (path) {
         gtk_tree_path_free(path);
      }
      g_hash_table_iter_remove(&cursor);
   }
   char *count = g_strdup_printf("%u serial endpoints", g_hash_table_size(scan.seen));
   resource_set_string(&browser->local_root, OURS, count);
   g_free(count);
   g_hash_table_destroy(scan.seen);
}
