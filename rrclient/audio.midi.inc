// SPDX-License-Identifier: GPL-2.0-only
/* MIDI is a core-owned producer of the existing numeric graph.
 * Native threads enqueue fixed-size packets; they never touch GTK, graph
 * state, the database, radio control, or the PCM threads. */
#define MIDI_PORTS 16
#define MIDI_WIDGETS 128
#define MIDI_OUTPUTS 48
#define MIDI_QUEUE 2048

typedef struct {
   char alias[25], device[RR_MIDI_DEVICE_ID_MAX];
   rr_midi_host_t *host;
   bool online, keep, has_note[16];
   gint64 retry;
   unsigned generation;
   rr_midi_voice_t voice[16];
} midi_port_t;
typedef struct {
   unsigned slot, generation;
   char type;
   bool present;
   rr_midi_event_t event;
} midi_packet_t;
typedef struct {
   char uuid[40], source[96], alias[25], target[64];
   char worker[64], element[96], property[96];
   unsigned channel, cc, lane;
   bool port, invert, dirty, button, toggle, down;
   rr_midi_kind_t kind;
   double minimum, maximum, step, fallback;
   rr_midi_cc_mode_t mode;
   rr_midi_cc_state_t state;
   gint64 save_at;
} midi_widget_t;
typedef struct {
   char id[64], alias[25], pin[16];
   unsigned channel, cc;
   rr_midi_kind_t kind;
   bool event_source, keep;
} midi_output_t;
static midi_port_t midi_ports[MIDI_PORTS];
static midi_widget_t midi_widgets[MIDI_WIDGETS];
static unsigned midi_widget_count;
static midi_output_t midi_outputs[MIDI_OUTPUTS];
static GMutex midi_queue_lock;
static bool midi_queue_ready, midi_overflow, midi_reload_pending;
static midi_packet_t midi_queue[MIDI_QUEUE];
static unsigned midi_head, midi_count;
static GSource *midi_timer;
static rr_event_token_t midi_reload_token, midi_learn_token;
static char midi_learn_uuid[40];
static gint64 midi_learn_until;
static void midi_ic_route(midi_port_t *p,const rr_midi_event_t *event);

static void midi_packet_push(midi_port_t *p, char type,
                             const rr_midi_event_t *e, bool present) {
   g_mutex_lock(&midi_queue_lock);
   if (midi_count >= MIDI_QUEUE) {
      midi_overflow = true;
   } else if (!midi_overflow) {
      midi_packet_t *q = &midi_queue[(midi_head + midi_count++) % MIDI_QUEUE];
      *q = (midi_packet_t){.slot = (unsigned)(p - midi_ports),
         .generation = p->generation, .type = type, .present = present};
      if (e) {
         q->event = *e;
      }
   }
   g_mutex_unlock(&midi_queue_lock);
}
static void midi_native_event(const rr_midi_event_t *e, void *user) {
   midi_packet_push(user, 'E', e, false);
}
static void midi_native_present(const char *device, bool present, void *user) {
   (void)device;
   midi_packet_push(user, 'P', NULL, present);
}
static void midi_publish(const char *id, double value, char action) {
   rr_audio_osc_control_request_t req = {.action = action, .value = value};
   g_strlcpy(req.source, id, sizeof(req.source));
   const rr_event_message_t msg = {.payload = &req, .length = sizeof(req)};
   audio_osc_control_request(&msg, NULL);
}
static void midi_observe(const midi_widget_t *w, double value, char action) {
   rr_client_midi_widget_event_t event = {.value = value, .action = action};
   g_strlcpy(event.uuid, w->uuid, sizeof(event.uuid));
   g_strlcpy(event.source, w->source, sizeof(event.source));
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_MIDI_WIDGET,
      .payload = &event, .length = sizeof(event)});
}
static void midi_widget_apply(midi_widget_t *w, double value) {
   char id[64];
   g_snprintf(id, sizeof(id), "control.%s", w->uuid);
   midi_publish(id, value, 'V');
   /* Exactly the explicit destination used by the manual compact control.
    * An unconnected control changes only its own graph output. */
   if (*w->worker) {
      audio_request_effect_parameter(w->worker, w->element, w->property, value);
   } else if (*w->target && !g_str_has_prefix(w->target, "U|")) {
      if (w->port) {
         audio_request_port_gain(w->target, w->lane, value);
      } else {
         audio_request_rx_input_gain(w->target, w->lane, value);
      }
   }
   w->fallback = value;
   w->dirty = !w->button; /* never persist a hardware gate as HIGH */
   w->save_at = g_get_monotonic_time() + 750 * 1000;
   midi_observe(w, value, 'V');
}
static void midi_widget_flush(midi_widget_t *w) {
   if (!w->dirty) {
      return;
   }
   char id[64], key[128], number[G_ASCII_DTOSTR_BUF_SIZE];
   g_snprintf(id, sizeof(id), "control.%s", w->uuid);
   double value;
   if (audio_numeric_source_value(id, &value)) {
      g_ascii_dtostr(number, sizeof(number), value);
      g_snprintf(key, sizeof(key), "audio.control.%s.value", w->uuid);
      rrclient_database_setting_set(key, number);
      midi_publish(id, value, 'S');
   }
   w->dirty = false;
}
static void midi_output_update(midi_port_t *p, unsigned channel) {
   const rr_midi_voice_t *v = &p->voice[channel];
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      const midi_output_t *c = &midi_outputs[i];
      if (!*c->id || c->event_source || c->channel != channel || strcmp(c->alias, p->alias)) {
         continue;
      }
      double value = 0.;
      if (!strcmp(c->pin, "pitch")) {
         value = v->out.pitch;
      } else if (!strcmp(c->pin, "frequency")) {
         if (p->online && p->has_note[channel]) {
            value = 440. * pow(2., ((double)v->out.note - 69. +
               (v->out.bend - 5.) * v->bend_semitones / 5.) / 12.);
         }
      } else if (!strcmp(c->pin, "gate")) {
         value = v->out.gate;
      } else if (!strcmp(c->pin, "velocity")) {
         value = v->out.velocity;
      } else if (!strcmp(c->pin, "bend")) {
         value = v->out.bend;
      } else if (!strcmp(c->pin, "modulation")) {
         value = v->out.modulation;
      } else if (!strcmp(c->pin, "pressure")) {
         value = v->out.pressure;
      }
      rr_osc_numeric_t *source = audio_osc_numeric_slot(c->id, FALSE);
      if (!source || !source->valid || source->value != value) {
         midi_publish(c->id, value, 'V');
      }
   }
}
static void midi_port_presence(midi_port_t *p, bool online) {
   const bool changed = p->online != online;
   p->online = online;
   for (unsigned ch = 0; ch < 16; ch++) {
      rr_midi_voice_present(&p->voice[ch], online);
      if (!online) {
         p->has_note[ch] = false;
      }
      midi_output_update(p, ch);
   }
   if (!online) {
      /* A detached keyboard must not leave a synth holding notes.
       * Messages cross only previously saved, typed MIDI-to-IC cables. */
      for(unsigned ch=0;ch<16;ch++) {
         const rr_midi_event_t release={
            .kind=RR_MIDI_CC,.channel=(uint8_t)ch,
            .number=123,.value=0};
         midi_ic_route(p,&release);
      }
      for (unsigned i = 0; i < midi_widget_count; i++) {
         if (!strcmp(midi_widgets[i].alias, p->alias)) {
            midi_widgets[i].state = (rr_midi_cc_state_t){0};
            midi_widgets[i].down = false;
            if (midi_widgets[i].button) {
               midi_widget_apply(&midi_widgets[i], 0.);
            }
         }
      }
      for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
         if (midi_outputs[i].event_source && !strcmp(midi_outputs[i].alias, p->alias)) {
            midi_publish(midi_outputs[i].id, 0., 'V');
         }
      }
   }
   if (changed) {
      Log(LOG_INFO, "midi", "Controller '%s' %s (%s)", p->alias,
          online ? "connected" : "disconnected", p->device);
      event_emit("client.audio.route.changed", NULL, NULL);
   }
}
static void midi_port_close(midi_port_t *p) {
   if (p->host) {
      rr_midi_host_unload(p->host);
      p->host = NULL;
   }
   p->generation++;
   midi_port_presence(p, false);
}
static void midi_port_visit(const char *key, const char *device, void *unused) {
   (void)unused;
   const char *alias = key + strlen("midi.device.");
   char probe[96];
   g_snprintf(probe, sizeof(probe), "midi.%s.ch1.cc000", alias);
   if (strlen(alias) > 24 || !rr_midi_cc_source_parse(probe, NULL, NULL, NULL) ||
       !*device || strlen(device) >= RR_MIDI_DEVICE_ID_MAX) {
      return;
   }
   midi_port_t *p = NULL;
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      if (!strcmp(midi_ports[i].alias, alias)) {
         p = &midi_ports[i];
         break;
      }
      if (!p && !*midi_ports[i].alias) {
         p = &midi_ports[i];
      }
   }
   if (!p) {
      return;
   }
   p->keep = true;
   if (!strcmp(p->device, device) && !strcmp(p->alias, alias)) {
      return;
   }
   if (*p->alias) {
      midi_port_close(p);
   }
   g_strlcpy(p->alias, alias, sizeof(p->alias));
   g_strlcpy(p->device, device, sizeof(p->device));
   for (unsigned ch = 0; ch < 16; ch++) {
      rr_midi_voice_init(&p->voice[ch], device, ch, 12, 2.);
   }
   p->retry = 0;
}
static bool midi_output_parse(const char *id, midi_output_t *c) {
   if (!g_str_has_prefix(id, "control.midi.") || strlen(id) >= sizeof(c->id)) {
      return false;
   }
   unsigned ch;
   int used = 0;
   if (sscanf(id, "control.midi.%24[^.].ch%2u.%15s%n", c->alias, &ch, c->pin, &used) != 3 ||
       !used || id[used] || ch < 1 || ch > 16) {
      return false;
   }
   char probe[96], canonical[64];
   g_snprintf(probe, sizeof(probe), "midi.%s.ch%u.cc000", c->alias, ch);
   if (!rr_midi_cc_source_parse(probe, NULL, NULL, NULL)) {
      return false;
   }
   g_snprintf(canonical, sizeof(canonical), "control.midi.%s.ch%u.%s", c->alias, ch, c->pin);
   if (strcmp(canonical, id)) {
      return false;
   }
   const char *pins[] = {"pitch", "frequency", "gate", "velocity", "bend", "modulation", "pressure"};
   bool known = false;
   for (unsigned i = 0; i < G_N_ELEMENTS(pins); i++) {
      known |= !strcmp(c->pin, pins[i]);
   }
   if (!known) {
      c->event_source = rr_midi_source_parse(id + 8, NULL, NULL, &c->kind, &c->cc);
      if (!c->event_source) {
         return false;
      }
   }
   c->channel = ch - 1;
   g_strlcpy(c->id, id, sizeof(c->id));
   return true;
}
static bool audio_midi_source_online(const char *source) {
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      if (strcmp(midi_outputs[i].id, source)) {
         continue;
      }
      for (unsigned j = 0; j < MIDI_PORTS; j++) {
         if (!strcmp(midi_outputs[i].alias, midi_ports[j].alias)) {
            return midi_ports[j].online;
         }
      }
   }
   return false;
}
static void midi_output_visit(const char *key, const char *value, void *unused) {
   (void)unused;
   midi_output_t parsed = {0};
   if (strcmp(value, "1") || !midi_output_parse(key + strlen("midi.cv."), &parsed)) {
      return;
   }
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      if (!strcmp(midi_outputs[i].id, parsed.id)) {
         midi_outputs[i].keep = true;
         return;
      }
   }
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      if (!*midi_outputs[i].id) {
         parsed.keep = true;
         midi_outputs[i] = parsed;
         midi_publish(parsed.id, 0., 'V');
         return;
      }
   }
}
static char *midi_field(const char *uuid, const char *field) {
   char key[128];
   g_snprintf(key, sizeof(key), "audio.control.%s.%s", uuid, field);
   return rrclient_database_setting_get(key);
}
static void midi_text(const char *uuid, const char *field, char *out, size_t size) {
   char *text = midi_field(uuid, field);
   g_strlcpy(out, text ? text : "", size);
   g_free(text);
}
static double midi_number(const char *uuid, const char *field, double fallback) {
   char *s = midi_field(uuid, field), *end = NULL;
   double value = s ? g_ascii_strtod(s, &end) : fallback;
   if (!s || end == s || *end || !isfinite(value)) {
      value = fallback;
   }
   g_free(s);
   return value;
}
static rr_midi_cc_mode_t midi_mode(const char *mode) {
   if (!strcmp(mode, "pickup")) {
      return RR_MIDI_CC_PICKUP;
   }
   if (!strcmp(mode, "relative-twos")) {
      return RR_MIDI_CC_TWOS_COMPLEMENT;
   }
   if (!strcmp(mode, "relative-offset")) {
      return RR_MIDI_CC_BINARY_OFFSET;
   }
   if (!strcmp(mode, "relative-sign")) {
      return RR_MIDI_CC_SIGN_MAGNITUDE;
   }
   return RR_MIDI_CC_ABSOLUTE;
}
static bool midi_widget_read(const char *uuid, midi_widget_t *w) {
   char kind[16], mode[32], invert[8];
   if (!g_uuid_string_is_valid(uuid)) {
      return false;
   }
   midi_text(uuid, "kind", kind, sizeof(kind));
   if (strcmp(kind, "knob") && strcmp(kind, "horizontal") &&
       strcmp(kind, "vertical") && strcmp(kind, "selector") && strcmp(kind, "toggle")) {
      return false;
   }
   g_strlcpy(w->uuid, uuid, sizeof(w->uuid));
   midi_text(uuid, "midi-source", w->source, sizeof(w->source));
   w->button = !strcmp(kind, "toggle");
   if (!rr_midi_source_parse(w->source, w->alias, &w->channel, &w->kind, &w->cc) ||
       (w->button ? (w->kind != RR_MIDI_CC && w->kind != RR_MIDI_NOTE_ON) :
         (w->kind != RR_MIDI_CC && w->kind != RR_MIDI_PITCH_BEND &&
          w->kind != RR_MIDI_CHANNEL_PRESSURE && w->kind != RR_MIDI_POLY_PRESSURE &&
          w->kind != RR_MIDI_PROGRAM_CHANGE))) {
      return false;
   }
   midi_text(uuid, "midi-mode", mode, sizeof(mode));
   char momentary[8];
   midi_text(uuid, "momentary", momentary, sizeof(momentary));
   w->toggle = w->button && !strcmp(mode, "button-toggle") && strcmp(momentary, "true");
   midi_text(uuid, "midi-invert", invert, sizeof(invert));
   w->mode = midi_mode(mode);
   if (w->kind != RR_MIDI_CC && w->mode > RR_MIDI_CC_PICKUP) {
      w->mode = RR_MIDI_CC_ABSOLUTE;
   }
   w->invert = !strcmp(invert, "true");
   midi_text(uuid, "target", w->target, sizeof(w->target));
   midi_text(uuid, "worker", w->worker, sizeof(w->worker));
   midi_text(uuid, "element", w->element, sizeof(w->element));
   midi_text(uuid, "property", w->property, sizeof(w->property));
   w->port = midi_number(uuid, "port", 0.) == 1.;
   w->lane = midi_number(uuid, "channel", 0.) == 1. ? 1 : 0;
   w->minimum = midi_number(uuid, "min", *w->worker ?
      midi_number(uuid, "hint-min", -60.) : *w->target ? -60. : 0.);
   w->maximum = midi_number(uuid, "max", *w->worker ?
      midi_number(uuid, "hint-max", 12.) : *w->target ? 12. :
      !strcmp(kind, "selector") ? 7. : 100.);
   w->step = midi_number(uuid, "step", *w->worker ?
      midi_number(uuid, "hint-step", 1.) : 1.);
   w->fallback = midi_number(uuid, "value", 0.);
   if (w->button) {
      w->minimum = 0.;
      w->maximum = w->step = 1.;
      w->fallback = 0.;
   }
   return isfinite(w->maximum - w->minimum) && w->maximum > w->minimum &&
      w->step > 0.;
}
static void midi_reload_config(void) {
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      midi_ports[i].keep = false;
   }
   rrclient_database_setting_foreach_prefix("midi.device.", midi_port_visit, NULL);
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      midi_port_t *p = &midi_ports[i];
      if (*p->alias && !p->keep) {
         midi_port_close(p);
         p->alias[0] = p->device[0] = 0;
      }
   }
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      midi_outputs[i].keep = false;
   }
   rrclient_database_setting_foreach_prefix("midi.cv.", midi_output_visit, NULL);
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      if (*midi_outputs[i].id && !midi_outputs[i].keep) {
         midi_publish(midi_outputs[i].id, 0., 'D');
         midi_outputs[i] = (midi_output_t){0};
      }
   }
   midi_widget_t *old = g_new(midi_widget_t, MIDI_WIDGETS);
   memcpy(old, midi_widgets, sizeof(midi_widgets));
   unsigned old_count = midi_widget_count;
   midi_widget_count = 0;
   char *ids = rrclient_database_setting_get("audio.controls.ids");
   char **parts = g_strsplit(ids ? ids : "", ",", MIDI_WIDGETS + 1);
   for (unsigned i = 0; parts[i] && midi_widget_count < MIDI_WIDGETS; i++) {
      midi_widget_t w = {0};
      if (!midi_widget_read(parts[i], &w)) {
         continue;
      }
      bool same = false;
      for (unsigned j = 0; j < old_count; j++) {
         midi_widget_t *o = &old[j];
         if (!strcmp(o->uuid, w.uuid) && !strcmp(o->source, w.source) &&
             o->mode == w.mode && o->invert == w.invert && o->toggle == w.toggle &&
             o->minimum == w.minimum && o->maximum == w.maximum && o->step == w.step) {
            same = true;
            w.state = o->state;
            w.down = o->down;
            w.dirty = o->dirty;
            w.save_at = o->save_at;
            w.fallback = o->fallback;
            break;
         }
      }
      midi_widgets[midi_widget_count++] = w;
      char source[64];
      g_snprintf(source, sizeof(source), "control.%s", w.uuid);
      double value = w.fallback;
      if (w.button && !same) {
         value = 0.;
         midi_publish(source, value, 'V');
      } else if (!audio_numeric_source_value(source, &value)) {
         midi_publish(source, value, 'V');
      }
      midi_observe(&w, value, 'V');
   }
   g_strfreev(parts);
   g_free(ids);
   /* An unbound switch must not leave a former hardware gate asserted.
    * A deleted widget no longer has a live source; do not recreate it. */
   for (unsigned j = 0; j < old_count; j++) {
      midi_widget_t *o = &old[j];
      if (!o->button) {
         continue;
      }
      bool found = false;
      for (unsigned i = 0; i < midi_widget_count; i++) {
         if (!strcmp(o->uuid, midi_widgets[i].uuid)) {
            found = true;
            break;
         }
      }
      char source[64];
      g_snprintf(source, sizeof(source), "control.%s", o->uuid);
      if (!found && audio_osc_numeric_slot(source, FALSE)) {
         midi_publish(source, 0., 'V');
      }
   }
   g_free(old);
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      if (*midi_ports[i].alias) {
         for (unsigned ch = 0; ch < 16; ch++) {
            midi_output_update(&midi_ports[i], ch);
         }
      }
   }
}
static void midi_reload_core(const rr_event_message_t *msg, void *unused) {
   (void)msg;
   (void)unused;
   midi_reload_pending = true;
}
static void midi_learn_core(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   midi_learn_uuid[0] = 0;
   if (!msg || !msg->payload || msg->length != 40 ||
       !memchr(msg->payload, 0, 40) || !g_uuid_string_is_valid(msg->payload)) {
      return;
   }
   g_strlcpy(midi_learn_uuid, msg->payload, sizeof(midi_learn_uuid));
   midi_learn_until = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
}
void audio_midi_reload_request(void) {
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_MIDI_RELOAD});
}
void audio_midi_learn_request(const char *uuid) {
   char id[40] = {0};
   if (uuid) {
      g_strlcpy(id, uuid, sizeof(id));
   }
   event_emit_message(&(rr_event_message_t){.name = RRCLIENT_MIDI_LEARN,
      .payload = id, .length = sizeof(id)});
}
static bool midi_learn_event(midi_port_t *p, const rr_midi_event_t *e) {
   if (!*midi_learn_uuid || g_get_monotonic_time() >= midi_learn_until) {
      return false;
   }
   char kind[16];
   midi_text(midi_learn_uuid, "kind", kind, sizeof(kind));
   const bool button = !strcmp(kind, "toggle");
   const bool cc = e->kind == RR_MIDI_CC && e->number < 120;
   const bool continuous = e->kind == RR_MIDI_PITCH_BEND ||
      e->kind == RR_MIDI_CHANNEL_PRESSURE || e->kind == RR_MIDI_POLY_PRESSURE ||
      e->kind == RR_MIDI_PROGRAM_CHANGE;
   if (!cc && !(button ? e->kind == RR_MIDI_NOTE_ON && e->value :
                continuous)) {
      return false;
   }
   char *ids = rrclient_database_setting_get("audio.controls.ids");
   char **parts = g_strsplit(ids ? ids : "", ",", MIDI_WIDGETS + 1);
   bool found = false;
   for (unsigned i = 0; parts[i]; i++) {
      if (!strcmp(parts[i], midi_learn_uuid)) {
         found = true;
         break;
      }
   }
   g_strfreev(parts);
   g_free(ids);
   if (found) {
      midi_widget_t learned = {0};
      g_strlcpy(learned.uuid, midi_learn_uuid, sizeof(learned.uuid));
      rr_midi_source_id_named(e, p->alias, learned.source, sizeof(learned.source));
      char key[128];
      g_snprintf(key, sizeof(key), "audio.control.%s.midi-source", learned.uuid);
      if (rrclient_database_setting_set(key, learned.source)) {
         midi_observe(&learned, 0., 'L');
         midi_reload_pending = true;
      }
   }
   midi_learn_uuid[0] = 0;
   return true;
}
static void midi_release_note_gates(midi_port_t *p, unsigned channel) {
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      midi_output_t *o = &midi_outputs[i];
      if (o->event_source && o->kind == RR_MIDI_NOTE_ON &&
          o->channel == channel && !strcmp(o->alias, p->alias)) {
         midi_publish(o->id, 0., 'V');
      }
   }
   for (unsigned i = 0; i < midi_widget_count; i++) {
      midi_widget_t *w = &midi_widgets[i];
      if (w->button && w->kind == RR_MIDI_NOTE_ON &&
          w->channel == channel && !strcmp(w->alias, p->alias)) {
         w->down = false;
         midi_widget_apply(w, 0.);
      }
   }
}
/* Translate normalized backend messages back to exact MIDI 1.0 short
 * packets on the core reactor. External graph pins are typed MIDI, never
 * SERIAL or fabricated CV. No SysEx/running status; no implicit IC route. */
static void midi_ic_route(midi_port_t *p,const rr_midi_event_t *e) {
   if(!p || !e || !*p->alias || e->channel>=16)return;
   uint8_t packet[3]={0};
   size_t len=3;
   const uint8_t channel=e->channel;
   switch(e->kind) {
      case RR_MIDI_NOTE_OFF:
         packet[0]=0x80|channel;packet[1]=e->number;packet[2]=(uint8_t)e->value;break;
      case RR_MIDI_NOTE_ON:
         packet[0]=0x90|channel;packet[1]=e->number;packet[2]=(uint8_t)e->value;break;
      case RR_MIDI_POLY_PRESSURE:
         packet[0]=0xA0|channel;packet[1]=e->number;packet[2]=(uint8_t)e->value;break;
      case RR_MIDI_CC:
         packet[0]=0xB0|channel;packet[1]=e->number;packet[2]=(uint8_t)e->value;break;
      case RR_MIDI_PROGRAM_CHANGE:
         packet[0]=0xC0|channel;packet[1]=e->number;len=2;break;
      case RR_MIDI_CHANNEL_PRESSURE:
         packet[0]=0xD0|channel;packet[1]=(uint8_t)e->value;len=2;break;
      case RR_MIDI_PITCH_BEND:
         packet[0]=0xE0|channel;packet[1]=(uint8_t)(e->value&0x7f);
         packet[2]=(uint8_t)((e->value>>7)&0x7f);break;
      default:return;
   }
   char source[64];
   g_snprintf(source,sizeof(source),"midi.%s.ch%u",p->alias,channel+1);
   rrclient_ic_runtime_midi_source(source,packet,len);
}
static void midi_process(midi_port_t *p, const rr_midi_event_t *e) {
   if (!p->online || e->channel >= 16 || strcmp(e->device, p->device)) {
      return;
   }
   if (rr_midi_voice_event(&p->voice[e->channel], e)) {
      if (e->kind == RR_MIDI_NOTE_ON && e->value) {
         p->has_note[e->channel] = true;
      }
      midi_output_update(p, e->channel);
   }
   if (e->number > 127 || e->value > (e->kind == RR_MIDI_PITCH_BEND ? 16383 : 127)) {
      return;
   }
   midi_ic_route(p,e); /* only if a typed rr-core:midi cable exists */
   if (e->kind == RR_MIDI_CC && (e->number == 120 || e->number == 123)) {
      midi_release_note_gates(p, e->channel);
   }
   /* Learning suppresses widget changes on this packet, not already wired
    * explicit graph sources. Never drop a gate transition on a live wire. */
   bool learning = midi_learn_event(p, e);
   for (unsigned i = 0; i < MIDI_OUTPUTS; i++) {
      const midi_output_t *c = &midi_outputs[i];
      if (c->event_source && c->channel == e->channel &&
          rr_midi_source_matches(c->kind, c->cc, e) && !strcmp(c->alias, p->alias)) {
         const double value = c->kind == RR_MIDI_NOTE_ON ?
            (rr_midi_gate(e) ? 10. : 0.) : rr_midi_voltage(e);
         midi_publish(c->id, value, 'V');
      }
   }
   if (learning) {
      return;
   }
   for (unsigned i = 0; i < midi_widget_count; i++) {
      midi_widget_t *w = &midi_widgets[i];
      if (w->channel != e->channel || !rr_midi_source_matches(w->kind, w->cc, e) ||
          strcmp(w->alias, p->alias)) {
         continue;
      }
      char id[64];
      g_snprintf(id, sizeof(id), "control.%s", w->uuid);
      double current = w->fallback, value;
      audio_numeric_source_value(id, &current);
      if (w->button) {
         bool next;
         if (rr_midi_button_apply(&w->down, w->toggle, rr_midi_gate(e), current >= .5, &next)) {
            midi_widget_apply(w, next ? 1. : 0.);
         }
         continue;
      }
      unsigned raw_max = e->kind == RR_MIDI_PITCH_BEND ? 16383 : 127;
      if (rr_midi_cc_apply_range(&w->state, w->mode, e->value, raw_max, w->invert,
                           w->minimum, w->maximum, w->step, current, &value) &&
          value != current) {
         midi_widget_apply(w, value);
      }
   }
}
static gboolean midi_tick(gpointer unused) {
   (void)unused;
   gint64 now_us = g_get_monotonic_time();
   if (midi_reload_pending) {
      midi_reload_pending = false;
      midi_reload_config();
   }
   g_mutex_lock(&midi_queue_lock);
   bool overflow = midi_overflow;
   if (overflow) {
      midi_head = midi_count = 0;
      midi_overflow = false;
   }
   g_mutex_unlock(&midi_queue_lock);
   if (overflow) {
      Log(LOG_WARN, "midi", "MIDI queue overflow; releasing notes and reopening inputs");
      for (unsigned i = 0; i < MIDI_PORTS; i++) {
         if (*midi_ports[i].alias) {
            midi_port_close(&midi_ports[i]);
            midi_ports[i].retry = now_us + G_USEC_PER_SEC;
         }
      }
   }
   for (unsigned n = 0; n < 256; n++) {
      midi_packet_t q;
      g_mutex_lock(&midi_queue_lock);
      if (!midi_count) {
         g_mutex_unlock(&midi_queue_lock);
         break;
      }
      q = midi_queue[midi_head];
      midi_head = (midi_head + 1) % MIDI_QUEUE;
      midi_count--;
      g_mutex_unlock(&midi_queue_lock);
      midi_port_t *p = &midi_ports[q.slot];
      if (q.generation != p->generation || !*p->alias) {
         continue;
      }
      if (q.type == 'P') {
         midi_port_presence(p, q.present);
         if (!q.present) {
            midi_port_close(p);
            p->retry = now_us + 5 * G_USEC_PER_SEC;
         }
      } else {
         midi_process(p, &q.event);
      }
      if (midi_reload_pending) {
         midi_reload_pending = false;
         midi_reload_config();
      }
   }
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      midi_port_t *p = &midi_ports[i];
      if (!*p->alias || p->host || p->retry > now_us) {
         continue;
      }
      char error[256];
      p->retry = now_us + 5 * G_USEC_PER_SEC;
      p->host = rr_midi_host_load_installed(error, sizeof(error));
      if (!p->host) {
         p->retry = now_us + 60 * G_USEC_PER_SEC;
      } else if (!rr_midi_host_open_input(p->host, p->device,
            midi_native_event, midi_native_present, p)) {
         midi_port_close(p);
      }
   }
   if (*midi_learn_uuid && now_us >= midi_learn_until) {
      midi_learn_uuid[0] = 0;
   }
   for (unsigned i = 0; i < midi_widget_count; i++) {
      if (midi_widgets[i].dirty && midi_widgets[i].save_at <= now_us) {
         midi_widget_flush(&midi_widgets[i]);
      }
   }
   return G_SOURCE_CONTINUE;
}
static void audio_midi_start(void) {
   if (midi_timer) {
      return;
   }
   if (!midi_queue_ready) {
      g_mutex_init(&midi_queue_lock);
      midi_queue_ready = true;
   }
   midi_reload_token = event_on_message_domain_token(RRCLIENT_MIDI_RELOAD,
      midi_reload_core, NULL, "core");
   midi_learn_token = event_on_message_domain_token(RRCLIENT_MIDI_LEARN,
      midi_learn_core, NULL, "core");
   midi_reload_pending = true;
   midi_timer = g_timeout_source_new(10);
   g_source_set_callback(midi_timer, midi_tick, NULL, NULL);
   g_source_attach(midi_timer, rrclient_core_context());
}
static void audio_midi_stop(void) {
   if (!midi_timer) {
      return;
   }
   g_source_destroy(midi_timer);
   g_source_unref(midi_timer);
   midi_timer = NULL;
   event_off_token(midi_reload_token);
   event_off_token(midi_learn_token);
   for (unsigned i = 0; i < MIDI_PORTS; i++) {
      if (*midi_ports[i].alias) {
         midi_port_close(&midi_ports[i]);
      }
   }
   for (unsigned i = 0; i < midi_widget_count; i++) {
      midi_widget_flush(&midi_widgets[i]);
   }
   memset(midi_ports, 0, sizeof(midi_ports));
   memset(midi_outputs, 0, sizeof(midi_outputs));
   midi_widget_count = 0;
   midi_learn_uuid[0] = 0;
   g_mutex_lock(&midi_queue_lock);
   midi_head = midi_count = 0;
   midi_overflow = false;
   g_mutex_unlock(&midi_queue_lock);
}
