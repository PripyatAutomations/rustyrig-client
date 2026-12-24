// SPDX-License-Identifier: GPL-2.0-only
/* Native read-only faces for the existing voltage probes. GTK owns geometry
 * and appearance; the core supplies immutable sample snapshots. */
typedef struct {
   RRFloatPanel *panel;
   GtkWidget *display, *unit, *status;
   rr_voltage_sample_t sample;
   unsigned digits;
   bool audio;
   GdkRGBA color;
   char color_text[96];
   bool hidden, configured;
} routing_voltage_face_t;
static routing_voltage_face_t voltage_faces[RR_AUDIO_VOLT_METER_MAX];
static rr_event_token_t voltage_sample_token;

static unsigned voltage_face_slot(const char *id) {
   unsigned slot;
   char extra;
   if (id && sscanf(id, "meter.voltage.%u%c", &slot, &extra) == 1 &&
       slot && slot <= RR_AUDIO_VOLT_METER_MAX) {
      return slot;
   }
   return 0;
}
static char *voltage_face_setting(unsigned slot, const char *field) {
   char key[96];
   g_snprintf(key, sizeof(key), "audio.voltmeter.%u.display.%s", slot, field);
   return rrclient_database_setting_get(key);
}
static void voltage_face_save(unsigned slot, const char *field, const char *value) {
   char key[96];
   g_snprintf(key, sizeof(key), "audio.voltmeter.%u.display.%s", slot, field);
   rrclient_database_setting_set(key, value);
}
static routing_voltage_face_t *voltage_face_get(unsigned slot) {
   routing_voltage_face_t *f = &voltage_faces[slot - 1];
   if (!f->configured) {
      char *digits = voltage_face_setting(slot, "digits");
      char *color = voltage_face_setting(slot, "color");
      char *hidden = voltage_face_setting(slot, "hidden");
      f->digits = 4;
      if (digits && strlen(digits) == 1 && *digits >= '2' && *digits <= '6') {
         f->digits = (unsigned)(*digits - '0');
      }
      if (!color || !gdk_rgba_parse(&f->color, color)) {
         gdk_rgba_parse(&f->color, "#ff3030");
      }
      f->color.alpha = 1.;
      char *normalized = gdk_rgba_to_string(&f->color);
      g_strlcpy(f->color_text, normalized, sizeof(f->color_text));
      g_free(normalized);
      f->hidden = !g_strcmp0(hidden, "true");
      f->configured = true;
      g_free(digits);
      g_free(color);
      g_free(hidden);
   }
   return f;
}
/* A,B,C,D,E,F,G, clockwise from top. Unlit segments remain faintly visible. */
static unsigned voltage_segments(char c) {
   static const unsigned masks[] = {0x3f,0x06,0x5b,0x4f,0x66,
      0x6d,0x7d,0x07,0x7f,0x6f};
   if (c >= '0' && c <= '9') {
      return masks[c - '0'];
   }
   switch (c) {
      case '-': return 0x40;
      case 'H': return 0x76;
      case 'I': return 0x06;
      case 'L': return 0x38;
      case 'O': return 0x3f;
      default: return 0;
   }
}
static void voltage_segment(cairo_t *cr, double x, double y, bool vertical) {
   cairo_save(cr);
   cairo_translate(cr, x, y);
   if (vertical) {
      cairo_rotate(cr, G_PI / 2.);
   }
   cairo_move_to(cr, 0, 0);
   cairo_line_to(cr, 3, -3);
   cairo_line_to(cr, 19, -3);
   cairo_line_to(cr, 22, 0);
   cairo_line_to(cr, 19, 3);
   cairo_line_to(cr, 3, 3);
   cairo_close_path(cr);
   cairo_fill(cr);
   cairo_restore(cr);
}
static void voltage_face_text(const routing_voltage_face_t *f, char out[16]) {
   if (!f->sample.connected || !f->sample.source[0] || !f->sample.valid || !isfinite(f->sample.volts)) {
      memset(out, '-', f->digits);
      out[f->digits] = 0;
   } else if (f->sample.volts > 10.) {
      g_strlcpy(out, "HI", 16);
   } else if (f->sample.volts < 0.) {
      g_strlcpy(out, "LO", 16);
   } else {
      char format[16];
      g_snprintf(format, sizeof(format), "%%.%uf", f->digits - 2);
      g_ascii_formatd(out, 16, format, f->sample.volts == 0. ? 0. : f->sample.volts);
   }
}
static gboolean voltage_face_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
   routing_voltage_face_t *f = data;
   const double width = gtk_widget_get_allocated_width(widget);
   const double height = gtk_widget_get_allocated_height(widget);
   cairo_set_source_rgb(cr, .055, .06, .065);
   cairo_paint(cr);
   char text[16];
   voltage_face_text(f, text);
   unsigned count = 0;
   for (const char *p = text; *p; p++) {
      count += *p != '.';
   }
   double scale = MIN((width - 10.) / (34. * f->digits), (height - 8.) / 56.);
   if (scale <= 0.) {
      return FALSE;
   }
   cairo_translate(cr, (width - 34. * f->digits * scale) / 2.,
      (height - 56. * scale) / 2.);
   cairo_scale(cr, scale, scale);
   const unsigned offset = count < f->digits ? f->digits - count : 0;
   const char *p = text;
   static const double xy[7][2] = {{4,4},{28,6},{28,30},{4,52},{2,30},{2,6},{4,28}};
   for (unsigned i = 0; i < f->digits; i++) {
      char c = i < offset || !*p ? ' ' : *p++;
      bool dot = i >= offset && *p == '.';
      if (dot) {
         p++;
      }
      unsigned mask = voltage_segments(c);
      cairo_save(cr);
      cairo_translate(cr, 34. * i, 0);
      for (unsigned seg = 0; seg < 7; seg++) {
         cairo_set_source_rgba(cr, f->color.red, f->color.green, f->color.blue,
            mask & (1u << seg) ? 1. : .10);
         voltage_segment(cr, xy[seg][0], xy[seg][1],
            seg == 1 || seg == 2 || seg == 4 || seg == 5);
      }
      cairo_set_source_rgba(cr, f->color.red, f->color.green, f->color.blue, dot ? 1. : .10);
      cairo_arc(cr, 32, 52, 1.7, 0, 2. * G_PI);
      cairo_fill(cr);
      cairo_restore(cr);
   }
   return FALSE;
}
static void voltage_face_resize(routing_voltage_face_t *f) {
   if (f->display) {
      gtk_widget_set_size_request(f->display, 34 * (gint)f->digits + 12, 68);
      gtk_widget_queue_draw(f->display);
      rr_floating_panel_fit_content(f->panel);
   }
}
static void voltage_face_unit_update(routing_voltage_face_t *f) {
   if (f->unit) {
      gtk_label_set_text(GTK_LABEL(f->unit), f->audio ? "V AC" : "V");
      gtk_widget_set_tooltip_text(f->unit, f->audio
         ? "Audio peak voltage, in volts AC (not RMS)"
         : "Control voltage, in volts DC");
   }
}
static void voltage_face_close(gpointer data) {
   unsigned slot = GPOINTER_TO_UINT(data);
   routing_voltage_face_t *f = voltage_face_get(slot);
   f->hidden = true;
   voltage_face_save(slot, "hidden", "true");
}
static gboolean voltage_face_context(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   if (event->button != 3 && !(event->button == 1 && event->type == GDK_2BUTTON_PRESS)) {
      return FALSE;
   }
   char id[64];
   g_snprintf(id, sizeof(id), "meter.voltage.%u", GPOINTER_TO_UINT(data));
   gtk_block_properties_dialog(id, widget);
   return TRUE;
}
static void voltage_face_open(unsigned slot, routing_voltage_face_t *f) {
   if (f->panel || !GTK_IS_OVERLAY(routing_overlay) || !GTK_IS_NOTEBOOK(main_notebook)) {
      return;
   }
   char id[64], title[64];
   g_snprintf(id, sizeof(id), "voltmeter-display-%u", slot);
   g_snprintf(title, sizeof(title), "Meter %u", slot);
   f->panel = rr_floating_panel_new(GTK_OVERLAY(routing_overlay), GTK_NOTEBOOK(main_notebook), id, title);
   if (!f->panel) {
      return;
   }
   rr_floating_panel_set_initial_position(f->panel, 24 + (slot - 1) % 4 * 175,
      90 + (slot - 1) / 4 * 115);
   rr_floating_panel_require_shrinkwrap(f->panel);
   rr_floating_panel_set_close_callback(f->panel, voltage_face_close, GUINT_TO_POINTER(slot));
   GtkWidget *body = rr_floating_panel_body(f->panel);
   GtkWidget *readout = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   gtk_widget_set_halign(readout, GTK_ALIGN_CENTER);
   f->display = gtk_drawing_area_new();
   gtk_widget_add_events(f->display, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(f->display, "draw", G_CALLBACK(voltage_face_draw), f);
   g_signal_connect(f->display, "button-press-event", G_CALLBACK(voltage_face_context), GUINT_TO_POINTER(slot));
   gtk_widget_set_tooltip_text(f->display, "Right-click or double-click for display properties");
   gtk_box_pack_start(GTK_BOX(readout), f->display, FALSE, FALSE, 0);
   f->unit = gtk_label_new(f->audio ? "V AC" : "V");
   gtk_widget_set_valign(f->unit, GTK_ALIGN_CENTER);
   gtk_widget_set_margin_start(f->unit, 2);
   gtk_style_context_add_class(gtk_widget_get_style_context(f->unit), "dim-label");
   gtk_box_pack_start(GTK_BOX(readout), f->unit, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(body), readout, TRUE, TRUE, 0);
   voltage_face_unit_update(f);
   f->status = gtk_label_new("No signal");
   gtk_label_set_ellipsize(GTK_LABEL(f->status), PANGO_ELLIPSIZE_END);
   gtk_label_set_max_width_chars(GTK_LABEL(f->status), 22);
   gtk_box_pack_start(GTK_BOX(body), f->status, FALSE, FALSE, 0);
   voltage_face_resize(f);
   gtk_widget_show_all(body);
   if (f->hidden) {
      rr_floating_panel_hide(f->panel);
   } else {
      rr_floating_panel_show(f->panel);
   }
}
static void voltage_face_drop(routing_voltage_face_t *f) {
   if (f->panel) {
      rr_floating_panel_destroy(f->panel);
   }
   *f = (routing_voltage_face_t){0};
}
static void voltage_face_samples(const rr_event_message_t *msg, void *unused) {
   (void)unused;
   if (!msg || !msg->payload || msg->length != sizeof(rr_voltage_samples_t)) {
      return;
   }
   const rr_voltage_samples_t *samples = msg->payload;
   for (unsigned i = 0; i < RR_AUDIO_VOLT_METER_MAX; i++) {
      const rr_voltage_sample_t *s = &samples->meter[i];
      if (!s->active) {
         if (voltage_faces[i].configured) {
            voltage_face_drop(&voltage_faces[i]);
         }
         continue;
      }
      routing_voltage_face_t *f = voltage_face_get(i + 1);
      bool audio = audio_voltage_meter_pcm(i + 1, NULL);
      bool unit_changed = f->audio != audio;
      bool redraw = f->sample.connected != s->connected ||
         strcmp(f->sample.source, s->source) ||
         f->sample.valid != s->valid || f->sample.volts != s->volts;
      bool relabel = f->sample.valid != s->valid || f->sample.connected != s->connected ||
         strcmp(f->sample.source, s->source);
      f->audio = audio;
      f->sample = *s;
      bool new_panel = !f->panel;
      voltage_face_open(i + 1, f);
      if (f->display && (redraw || new_panel)) {
         gtk_widget_queue_draw(f->display);
      }
      if (f->unit && (unit_changed || new_panel)) {
         voltage_face_unit_update(f);
      }
      if (f->status && (relabel || new_panel)) {
         gtk_label_set_text(GTK_LABEL(f->status), !s->connected ? "Disconnected" :
            !s->valid ? "No valid signal" : s->source);
         gtk_widget_set_tooltip_text(f->status, s->source);
      }
   }
}
static const rr_property_descriptor_t voltage_face_properties[] = {
   {.name="digits", .label="Display digits (2–6)", .type=VAL_INT,
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=2},.has_max=true,.maximum={.i=6}},
   {.name="color", .label="LED color", .type=VAL_STR,
      .readable=true, .writable=true, .editor="color"},
   {.name="visible", .label="Show floating display", .type=VAL_BOOL,
      .readable=true, .writable=true}
};
static bool voltage_face_foreach(void *owner, const char *id, rr_property_iter_fn visit, void *user) {
   (void)owner;
   if (!voltage_face_slot(id) || !visit) {
      return false;
   }
   for (unsigned i = 0; i < G_N_ELEMENTS(voltage_face_properties); i++) {
      if (!visit(&voltage_face_properties[i], user)) {
         return false;
      }
   }
   return true;
}
static bool voltage_face_describe(void *owner, const char *id, const char *name, rr_property_descriptor_t *out) {
   (void)owner;
   if (!voltage_face_slot(id) || !name || !out) {
      return false;
   }
   for (unsigned i = 0; i < G_N_ELEMENTS(voltage_face_properties); i++) {
      if (!strcmp(name, voltage_face_properties[i].name)) {
         *out = voltage_face_properties[i];
         return true;
      }
   }
   return false;
}
static bool voltage_face_read(void *owner, const char *id, const char *name, rr_property_snapshot_t *out) {
   unsigned slot = voltage_face_slot(id);
   rr_property_descriptor_t d;
   if (!slot || !out || !voltage_face_describe(owner,id,name,&d)) {
      return false;
   }
   routing_voltage_face_t *f = voltage_face_get(slot);
   *out = (rr_property_snapshot_t){.value_type=d.type,.known=true,.available=true,.observed=true};
   if (!strcmp(name,"digits")) {
      out->value.i=f->digits;
   } else if (!strcmp(name,"color")) {
      out->value.s=f->color_text;
   } else {
      out->value.i=!f->hidden;
   }
   return true;
}
static rr_control_result_t voltage_face_configure(void *owner, const char *id, const dict *changes,
      rr_block_property_complete_fn complete, void *user) {
   (void)user;
   unsigned slot = voltage_face_slot(id);
   if (!slot || !changes) {
      return RR_CONTROL_NOT_FOUND;
   }
   if (complete) {
      return RR_CONTROL_UNSUPPORTED;
   }
   routing_voltage_face_t *f = voltage_face_get(slot);
   unsigned digits = f->digits;
   GdkRGBA color = f->color;
   bool hidden = f->hidden;
   int rank = 0;
   const char *name = NULL;
   dict_value_t v = {0};
   val_type_t type = VAL_END;
   while ((rank=dict_enumerate_typed((dict *)changes,rank,&name,&v,&type)) >= 0) {
      rr_property_descriptor_t d;
      if (!voltage_face_describe(owner,id,name,&d)) {
         return RR_CONTROL_NOT_FOUND;
      }
      rr_control_result_t status=rr_block_property_validate(&d,type,&v);
      if (status != RR_CONTROL_OK) {
         return status;
      }
      if (!strcmp(name,"digits")) {
         if (v.i < 2 || v.i > 6) {
            return RR_CONTROL_INVALID;
         }
         digits = (unsigned)v.i;
      } else if (!strcmp(name,"color")) {
         if (!gdk_rgba_parse(&color,v.s)) {
            return RR_CONTROL_INVALID;
         }
         color.alpha=1.;
      } else {
         hidden=!v.i;
      }
   }
   f->digits=digits;
   f->color=color;
   f->hidden=hidden;
   char *normalized=gdk_rgba_to_string(&color);
   g_strlcpy(f->color_text,normalized,sizeof(f->color_text));
   g_free(normalized);
   char digit_text[8];
   g_snprintf(digit_text,sizeof(digit_text),"%u",digits);
   voltage_face_save(slot,"digits",digit_text);
   voltage_face_save(slot,"color",f->color_text);
   voltage_face_save(slot,"hidden",hidden?"true":"false");
   if (f->panel) {
      voltage_face_resize(f);
      if (hidden) {
         rr_floating_panel_hide(f->panel);
      } else {
         rr_floating_panel_present(f->panel);
      }
   }
   return RR_CONTROL_OK;
}
static rr_control_result_t voltage_face_write(void *owner,const char *id,const char *name,
   val_type_t type,const dict_value_t *v,rr_block_property_complete_fn complete,void *user) {
   if (!v || !name) {
      return RR_CONTROL_INVALID;
   }
   dict *changes=dict_new();
   if (!changes) {
      return RR_CONTROL_BACKEND_FAILED;
   }
   int status=type==VAL_STR?dict_add(changes,name,v->s):
      type==VAL_BOOL?dict_add_bool(changes,name,v->i!=0):
      type==VAL_INT?dict_add_int(changes,name,v->i):-1;
   rr_control_result_t result=status?RR_CONTROL_TYPE_MISMATCH:
      voltage_face_configure(owner,id,changes,complete,user);
   dict_free(changes);
   return result;
}
static const rr_block_property_provider_t voltage_face_provider={
   .foreach=voltage_face_foreach,.describe=voltage_face_describe,.read=voltage_face_read,
   .write=voltage_face_write,.configure=voltage_face_configure
};
static void voltage_faces_shutdown(void) {
   if (voltage_sample_token) {
      event_off_token(voltage_sample_token);
      voltage_sample_token=NULL;
   }
   for (unsigned i=0;i<RR_AUDIO_VOLT_METER_MAX;i++) {
      voltage_face_drop(&voltage_faces[i]);
   }
}
