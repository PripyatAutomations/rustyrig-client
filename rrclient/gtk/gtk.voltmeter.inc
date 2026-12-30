// SPDX-License-Identifier: GPL-2.0-only
/* Native read-only faces for the existing voltage probes. GTK owns geometry
 * and appearance; the core supplies immutable sample snapshots. */
typedef struct {
   RRFloatPanel *panel;
   GtkWidget *display, *status;
   rr_voltage_sample_t sample;
   unsigned digits;
   bool audio;
   GdkRGBA color;
   char color_text[96];
   bool bar, tri_color;
   unsigned led_count, green_leds, yellow_leds, red_leds;
   double scale_min, scale_max;
   double green_min, green_max, yellow_min, yellow_max, red_min, red_max;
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
static unsigned voltage_face_load_uint(unsigned slot, const char *field,
                                        unsigned fallback, unsigned minimum,
                                        unsigned maximum) {
   char *text = voltage_face_setting(slot, field);
   char *end = NULL;
   unsigned long long value = text && *text ? g_ascii_strtoull(text, &end, 10) : 0;
   gboolean valid = text && end != text && !*end &&
                    value >= minimum && value <= maximum;
   g_free(text);
   return valid ? (unsigned)value : fallback;
}
static double voltage_face_load_double(unsigned slot, const char *field,
                                       double fallback) {
   char *text = voltage_face_setting(slot, field);
   char *end = NULL;
   double value = text && *text ? g_ascii_strtod(text, &end) : fallback;
   gboolean valid = text && end != text && !*end && isfinite(value) &&
                    value >= -100. && value <= 100.;
   g_free(text);
   return valid ? value : fallback;
}
static void voltage_face_save_double(unsigned slot, const char *field, double value) {
   char text[G_ASCII_DTOSTR_BUF_SIZE];
   g_ascii_dtostr(text, sizeof(text), value);
   voltage_face_save(slot, field, text);
}
static gboolean voltage_face_ranges_valid(const unsigned counts[3],
                                          const double minimums[3],
                                          const double maximums[3]) {
   gboolean have_previous = FALSE;
   double previous_maximum = 0.;
   for (unsigned i = 0; i < 3; i++) {
      if (!isfinite(minimums[i]) || !isfinite(maximums[i]) ||
          minimums[i] < -100. || maximums[i] > 100.) {
         return FALSE;
      }
      if (!counts[i]) {
         continue;
      }
      if (minimums[i] >= maximums[i] ||
          (have_previous && minimums[i] < previous_maximum)) {
         return FALSE;
      }
      previous_maximum = maximums[i];
      have_previous = TRUE;
   }
   return have_previous;
}
static routing_voltage_face_t *voltage_face_get(unsigned slot) {
   routing_voltage_face_t *f = &voltage_faces[slot - 1];
   if (!f->configured) {
      char *digits = voltage_face_setting(slot, "digits");
      char *color = voltage_face_setting(slot, "color");
      char *hidden = voltage_face_setting(slot, "hidden");
      char *display = voltage_face_setting(slot, "display");
      char *led_mode = voltage_face_setting(slot, "led_mode");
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
      f->bar = !g_strcmp0(display, "bar");
      f->tri_color = !g_strcmp0(led_mode, "tri-color");
      f->led_count = voltage_face_load_uint(slot, "led_count", 16, 1, 24);
      f->green_leds = voltage_face_load_uint(slot, "green_leds", 8, 0, 24);
      f->yellow_leds = voltage_face_load_uint(slot, "yellow_leds", 4, 0, 24);
      f->red_leds = voltage_face_load_uint(slot, "red_leds", 4, 0, 24);
      f->scale_min = voltage_face_load_double(slot, "scale_min", 0.);
      f->scale_max = voltage_face_load_double(slot, "scale_max", 10.);
      f->green_min = voltage_face_load_double(slot, "green_min", 0.);
      f->green_max = voltage_face_load_double(slot, "green_max", 6.);
      f->yellow_min = voltage_face_load_double(slot, "yellow_min", 6.);
      f->yellow_max = voltage_face_load_double(slot, "yellow_max", 8.);
      f->red_min = voltage_face_load_double(slot, "red_min", 8.);
      f->red_max = voltage_face_load_double(slot, "red_max", 10.);
      if (f->scale_min >= f->scale_max) {
         f->scale_min = 0.;
         f->scale_max = 10.;
      }
      const unsigned tri_counts[] = {f->green_leds, f->yellow_leds, f->red_leds};
      const double tri_minimums[] = {f->green_min, f->yellow_min, f->red_min};
      const double tri_maximums[] = {f->green_max, f->yellow_max, f->red_max};
      if (!voltage_face_ranges_valid(tri_counts, tri_minimums, tri_maximums)) {
         f->green_min = 0.;
         f->green_max = 6.;
         f->yellow_min = 6.;
         f->yellow_max = 8.;
         f->red_min = 8.;
         f->red_max = 10.;
      }
      if (f->green_leds + f->yellow_leds + f->red_leds < 1 ||
          f->green_leds + f->yellow_leds + f->red_leds > 24) {
         f->green_leds = 8;
         f->yellow_leds = 4;
         f->red_leds = 4;
      }
      f->hidden = !g_strcmp0(hidden, "true");
      f->configured = true;
      g_free(digits);
      g_free(color);
      g_free(hidden);
      g_free(display);
      g_free(led_mode);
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
static void voltage_face_round_rect(cairo_t *cr, double x, double y,
                                      double width, double height, double radius) {
   radius = MIN(radius, MIN(width, height) * .5);
   cairo_new_sub_path(cr);
   cairo_arc(cr, x + width - radius, y + radius, radius, -G_PI_2, 0.);
   cairo_arc(cr, x + width - radius, y + height - radius, radius, 0., G_PI_2);
   cairo_arc(cr, x + radius, y + height - radius, radius, G_PI_2, G_PI);
   cairo_arc(cr, x + radius, y + radius, radius, G_PI, 3. * G_PI_2);
   cairo_close_path(cr);
}
static unsigned voltage_face_lit_count(double value, double minimum,
                                       double maximum, unsigned count) {
   if (!count || !isfinite(value) || value <= minimum) {
      return 0;
   }
   if (value >= maximum) {
      return count;
   }
   return MIN(count, (unsigned)ceil((value - minimum) /
                                   (maximum - minimum) * count));
}
static void voltage_face_led(cairo_t *cr, double x, double y,
                             double width, double height,
                             const GdkRGBA *color, gboolean lit) {
   voltage_face_round_rect(cr, x, y, width, height, 2.);
   cairo_set_source_rgba(cr, color->red, color->green, color->blue,
                         lit ? .98 : .13);
   cairo_fill_preserve(cr);
   cairo_set_line_width(cr, .65);
   cairo_set_source_rgba(cr, color->red, color->green, color->blue,
                         lit ? .95 : .28);
   cairo_stroke(cr);
   if (lit && height > 5.) {
      cairo_set_line_width(cr, .7);
      cairo_set_source_rgba(cr, 1., 1., 1., .20);
      cairo_move_to(cr, x + 2., y + 1.2);
      cairo_line_to(cr, x + width - 2., y + 1.2);
      cairo_stroke(cr);
   }
}
static void voltage_face_draw_bar(cairo_t *cr, const routing_voltage_face_t *f,
                                  double width, double height) {
   static const GdkRGBA green = {.red=.12, .green=.92, .blue=.36, .alpha=1.};
   static const GdkRGBA yellow = {.red=1., .green=.78, .blue=.12, .alpha=1.};
   static const GdkRGBA red = {.red=1., .green=.16, .blue=.16, .alpha=1.};
   const gboolean valid = f->sample.connected && f->sample.source[0] &&
                          f->sample.valid && isfinite(f->sample.volts);
   const double value = valid ? f->sample.volts : NAN;
   const unsigned counts[] = {f->green_leds, f->yellow_leds, f->red_leds};
   const double minimums[] = {f->green_min, f->yellow_min, f->red_min};
   const double maximums[] = {f->green_max, f->yellow_max, f->red_max};
   const GdkRGBA *colors[] = {&green, &yellow, &red};
   const unsigned total = f->tri_color ? counts[0] + counts[1] + counts[2] :
                                         f->led_count;
   if (!total) {
      return;
   }
   const double margin = 7.;
   const double gap = total > 20 ? 1.8 : 2.2;
   const double led_width = MAX(1., (width - 2. * margin -
                                  gap * (total - 1)) / total);
   const double led_height = MAX(1., height - 12.);
   const double y = (height - led_height) * .5;
   double x = margin;
   if (!f->tri_color) {
      const unsigned lit = valid ? voltage_face_lit_count(value,
         f->scale_min, f->scale_max, total) : 0;
      for (unsigned i = 0; i < total; i++) {
         voltage_face_led(cr, x, y, led_width, led_height, &f->color, i < lit);
         x += led_width + gap;
      }
      return;
   }
   for (unsigned group = 0; group < G_N_ELEMENTS(counts); group++) {
      const unsigned lit = valid ? voltage_face_lit_count(value,
         minimums[group], maximums[group], counts[group]) : 0;
      for (unsigned i = 0; i < counts[group]; i++) {
         voltage_face_led(cr, x, y, led_width, led_height, colors[group], i < lit);
         x += led_width + gap;
      }
   }
}
static gboolean voltage_face_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
   routing_voltage_face_t *f = data;
   const double width = gtk_widget_get_allocated_width(widget);
   const double height = gtk_widget_get_allocated_height(widget);
   cairo_set_source_rgb(cr, .055, .06, .065);
   cairo_paint(cr);
   if (f->bar) {
      voltage_face_draw_bar(cr, f, width, height);
      return FALSE;
   }
   char text[16];
   voltage_face_text(f, text);
   unsigned count = 0;
   for (const char *p = text; *p; p++) {
      count += *p != '.';
   }
   /* Give the decimal its own gutter instead of drawing over segment C.
    * Reserve a constant gutter even for HI/LO/disconnected readouts so
    * switching values does not resize the face. Scale to the allocation. */
   const double pitch = 36., gutter = 14.;
   const double face_width = pitch * f->digits + gutter;
   const double scale = MIN((width - 8.) / face_width, (height - 6.) / 56.);
   if (scale <= 0.) {
      return FALSE;
   }
   cairo_translate(cr, (width - face_width * scale) / 2.,
      (height - 56. * scale) / 2.);
   cairo_scale(cr, scale, scale);
   const unsigned offset = count < f->digits ? f->digits - count : 0;
   double x = strchr(text, '.') ? 0. : gutter * .5;
   const char *p = text;
   static const double xy[7][2] = {{4,4},{28,6},{28,30},{4,52},{2,30},{2,6},{4,28}};
   for (unsigned i = 0; i < f->digits; i++) {
      char c = i < offset || !*p ? ' ' : *p++;
      bool dot = i >= offset && c != ' ' && *p == '.';
      if (dot) {
         p++;
      }
      unsigned mask = voltage_segments(c);
      cairo_save(cr);
      cairo_translate(cr, x, 0);
      for (unsigned seg = 0; seg < 7; seg++) {
         cairo_set_source_rgba(cr, f->color.red, f->color.green, f->color.blue,
            mask & (1u << seg) ? 1. : .10);
         voltage_segment(cr, xy[seg][0], xy[seg][1],
            seg == 1 || seg == 2 || seg == 4 || seg == 5);
      }
      if (dot) {
         cairo_set_source_rgba(cr, f->color.red, f->color.green, f->color.blue, 1.);
         cairo_arc(cr, pitch + gutter * .5 - 3., 50., 4., 0, 2. * G_PI);
         cairo_fill(cr);
      }
      cairo_restore(cr);
      x += pitch + (dot ? gutter : 0.);
   }
   return FALSE;
}
static void voltage_face_resize(routing_voltage_face_t *f) {
   if (f->display) {
      /* The allocation, not the number of digits, determines the scale.
       * Preserve the user's window geometry when changing meter properties. */
      gtk_widget_queue_draw(f->display);
   }
}
static void voltage_face_unit_update(routing_voltage_face_t *f) {
   if (f->display) {
      gtk_widget_set_tooltip_text(f->display, f->audio ?
         "Audio peak voltage (V AC, not RMS). Right-click for properties." :
         "Control voltage (V DC). Right-click for properties.");
   }
}
static void voltage_face_close(gpointer data) {
   unsigned slot = GPOINTER_TO_UINT(data);
   routing_voltage_face_t *f = voltage_face_get(slot);
   f->hidden = true;
   voltage_face_save(slot, "hidden", "true");
}
static void voltage_face_properties_open(GtkWidget *widget, gpointer data) {
   char id[64];
   g_snprintf(id, sizeof(id), "meter.voltage.%u", GPOINTER_TO_UINT(data));
   gtk_block_properties_dialog(id, widget);
}
static gboolean voltage_face_context(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   if (event->button == GDK_BUTTON_SECONDARY) {
      routing_voltage_face_t *f = voltage_face_get(GPOINTER_TO_UINT(data));
      return rr_floating_panel_popup_context_menu(f->panel, event);
   }
   if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
      g_object_set_data(G_OBJECT(widget), "rr-meter-properties-on-release", NULL);
   }
   if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS) {
      g_object_set_data(G_OBJECT(widget), "rr-meter-properties-on-release", GINT_TO_POINTER(1));
      return TRUE;
   }
   return FALSE;
}
static gboolean voltage_face_release(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   if (event->button != GDK_BUTTON_PRIMARY ||
       !g_object_get_data(G_OBJECT(widget), "rr-meter-properties-on-release")) {
      return FALSE;
   }
   g_object_set_data(G_OBJECT(widget), "rr-meter-properties-on-release", NULL);
   routing_voltage_face_t *f = voltage_face_get(GPOINTER_TO_UINT(data));
   rr_floating_panel_request_properties(f->panel);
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
   rr_floating_panel_set_resizable(f->panel, TRUE);
   rr_floating_panel_set_never_scroll(f->panel);
   rr_floating_panel_set_default_dimensions(f->panel, MAX(200, 36 * (gint)f->digits + 36), 135);
   rr_floating_panel_set_close_callback(f->panel, voltage_face_close, GUINT_TO_POINTER(slot));
   rr_floating_panel_set_properties_callback(f->panel, voltage_face_properties_open, GUINT_TO_POINTER(slot));
   /* The meter's graph node has a stable slot ID, independent of the
    * floating display's title or saved window identity. Use the shared
    * Show in graph action for both the display and the panel chrome. */
   char graph_id[64];
   g_snprintf(graph_id,sizeof(graph_id),"meter.voltage.%u",slot);
   rr_floating_panel_set_graph_callback(f->panel,
                                        routing_panel_show_graph,graph_id,NULL);
   GtkWidget *body = rr_floating_panel_body(f->panel);
   f->display = gtk_drawing_area_new();
   gtk_widget_set_size_request(f->display, 48, 24);
   gtk_widget_set_hexpand(f->display, TRUE);
   gtk_widget_set_vexpand(f->display, TRUE);
   gtk_widget_set_halign(f->display, GTK_ALIGN_FILL);
   gtk_widget_set_valign(f->display, GTK_ALIGN_FILL);
   gtk_widget_add_events(f->display, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
   g_signal_connect(f->display, "draw", G_CALLBACK(voltage_face_draw), f);
   g_signal_connect(f->display, "button-press-event", G_CALLBACK(voltage_face_context), GUINT_TO_POINTER(slot));
   g_signal_connect(f->display, "button-release-event", G_CALLBACK(voltage_face_release), GUINT_TO_POINTER(slot));
   gtk_box_pack_start(GTK_BOX(body), f->display, TRUE, TRUE, 0);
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
      if (f->display && (unit_changed || new_panel)) {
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
   {.name="display", .label="Display", .type=VAL_STR , .group="Display",
      .readable=true, .writable=true, .enum_values="digital bar"},
   {.name="digits", .label="Digital digits (2–6)", .type=VAL_INT , .group="Display",
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=2},.has_max=true,.maximum={.i=6}},
   {.name="color", .label="Single-color LED", .type=VAL_STR , .group="Display",
      .readable=true, .writable=true, .editor="color"},
   {.name="led_mode", .label="Bar LED color mode", .type=VAL_STR , .group="LED bar",
      .readable=true, .writable=true, .enum_values="single tri-color"},
   {.name="led_count", .label="Single-color LED count", .type=VAL_INT , .group="LED bar",
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=1},.has_max=true,.maximum={.i=24}},
   {.name="scale_min", .label="Single-color scale minimum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="scale_max", .label="Single-color scale maximum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="green_leds", .label="Green LEDs", .type=VAL_INT , .group="LED bar",
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=0},.has_max=true,.maximum={.i=24}},
   {.name="green_min", .label="Green minimum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="green_max", .label="Green maximum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="yellow_leds", .label="Yellow LEDs", .type=VAL_INT , .group="LED bar",
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=0},.has_max=true,.maximum={.i=24}},
   {.name="yellow_min", .label="Yellow minimum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="yellow_max", .label="Yellow maximum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="red_leds", .label="Red LEDs", .type=VAL_INT , .group="LED bar",
      .readable=true, .writable=true,
      .has_min=true,.minimum={.i=0},.has_max=true,.maximum={.i=24}},
   {.name="red_min", .label="Red minimum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="red_max", .label="Red maximum", .type=VAL_DOUBLE , .group="LED bar",
      .unit="V", .readable=true, .writable=true,
      .has_min=true,.minimum={.d=-100.},.has_max=true,.maximum={.d=100.},
      .has_step=true,.step={.d=.1}},
   {.name="visible", .label="Show floating display", .type=VAL_BOOL , .group="Display",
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
   if (!strcmp(name, "display")) {
      out->value.s = f->bar ? "bar" : "digital";
   } else if (!strcmp(name, "digits")) {
      out->value.i = f->digits;
   } else if (!strcmp(name, "color")) {
      out->value.s = f->color_text;
   } else if (!strcmp(name, "led_mode")) {
      out->value.s = f->tri_color ? "tri-color" : "single";
   } else if (!strcmp(name, "led_count")) {
      out->value.i = f->led_count;
   } else if (!strcmp(name, "green_leds")) {
      out->value.i = f->green_leds;
   } else if (!strcmp(name, "yellow_leds")) {
      out->value.i = f->yellow_leds;
   } else if (!strcmp(name, "red_leds")) {
      out->value.i = f->red_leds;
   } else if (!strcmp(name, "scale_min")) {
      out->value.d = f->scale_min;
   } else if (!strcmp(name, "scale_max")) {
      out->value.d = f->scale_max;
   } else if (!strcmp(name, "green_min")) {
      out->value.d = f->green_min;
   } else if (!strcmp(name, "green_max")) {
      out->value.d = f->green_max;
   } else if (!strcmp(name, "yellow_min")) {
      out->value.d = f->yellow_min;
   } else if (!strcmp(name, "yellow_max")) {
      out->value.d = f->yellow_max;
   } else if (!strcmp(name, "red_min")) {
      out->value.d = f->red_min;
   } else if (!strcmp(name, "red_max")) {
      out->value.d = f->red_max;
   } else {
      out->value.i = !f->hidden;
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
   bool bar = f->bar, tri_color = f->tri_color;
   unsigned led_count = f->led_count;
   unsigned green_leds = f->green_leds;
   unsigned yellow_leds = f->yellow_leds;
   unsigned red_leds = f->red_leds;
   double scale_min = f->scale_min, scale_max = f->scale_max;
   double green_min = f->green_min, green_max = f->green_max;
   double yellow_min = f->yellow_min, yellow_max = f->yellow_max;
   double red_min = f->red_min, red_max = f->red_max;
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
      if (!strcmp(name, "display")) {
         if (!strcmp(v.s, "digital")) {
            bar = false;
         } else if (!strcmp(v.s, "bar")) {
            bar = true;
         } else {
            return RR_CONTROL_INVALID;
         }
      } else if (!strcmp(name, "digits")) {
         digits = (unsigned)v.i;
      } else if (!strcmp(name, "color")) {
         if (!gdk_rgba_parse(&color, v.s)) {
            return RR_CONTROL_INVALID;
         }
         color.alpha = 1.;
      } else if (!strcmp(name, "led_mode")) {
         if (!strcmp(v.s, "single")) {
            tri_color = false;
         } else if (!strcmp(v.s, "tri-color")) {
            tri_color = true;
         } else {
            return RR_CONTROL_INVALID;
         }
      } else if (!strcmp(name, "led_count")) {
         led_count = (unsigned)v.i;
      } else if (!strcmp(name, "green_leds")) {
         green_leds = (unsigned)v.i;
      } else if (!strcmp(name, "yellow_leds")) {
         yellow_leds = (unsigned)v.i;
      } else if (!strcmp(name, "red_leds")) {
         red_leds = (unsigned)v.i;
      } else if (!strcmp(name, "scale_min")) {
         scale_min = v.d;
      } else if (!strcmp(name, "scale_max")) {
         scale_max = v.d;
      } else if (!strcmp(name, "green_min")) {
         green_min = v.d;
      } else if (!strcmp(name, "green_max")) {
         green_max = v.d;
      } else if (!strcmp(name, "yellow_min")) {
         yellow_min = v.d;
      } else if (!strcmp(name, "yellow_max")) {
         yellow_max = v.d;
      } else if (!strcmp(name, "red_min")) {
         red_min = v.d;
      } else if (!strcmp(name, "red_max")) {
         red_max = v.d;
      } else {
         hidden = !v.i;
      }
   }
   const unsigned tri_total = green_leds + yellow_leds + red_leds;
   const unsigned tri_counts[] = {green_leds, yellow_leds, red_leds};
   const double tri_minimums[] = {green_min, yellow_min, red_min};
   const double tri_maximums[] = {green_max, yellow_max, red_max};
   if (digits < 2 || digits > 6 || led_count < 1 || led_count > 24 ||
       green_leds > 24 || yellow_leds > 24 || red_leds > 24 ||
       (tri_color && (tri_total < 1 || tri_total > 24 ||
        !voltage_face_ranges_valid(tri_counts, tri_minimums, tri_maximums))) ||
       !isfinite(scale_min) || !isfinite(scale_max) || scale_min >= scale_max ||
       scale_min < -100. || scale_max > 100.) {
      return RR_CONTROL_INVALID;
   }
   f->digits = digits;
   f->color = color;
   f->hidden = hidden;
   f->bar = bar;
   f->tri_color = tri_color;
   f->led_count = led_count;
   f->green_leds = green_leds;
   f->yellow_leds = yellow_leds;
   f->red_leds = red_leds;
   f->scale_min = scale_min;
   f->scale_max = scale_max;
   f->green_min = green_min;
   f->green_max = green_max;
   f->yellow_min = yellow_min;
   f->yellow_max = yellow_max;
   f->red_min = red_min;
   f->red_max = red_max;
   char *normalized = gdk_rgba_to_string(&color);
   g_strlcpy(f->color_text, normalized, sizeof(f->color_text));
   g_free(normalized);
   char digit_text[8], count_text[8];
   g_snprintf(digit_text, sizeof(digit_text), "%u", digits);
   voltage_face_save(slot, "display", bar ? "bar" : "digital");
   voltage_face_save(slot, "digits", digit_text);
   voltage_face_save(slot, "color", f->color_text);
   voltage_face_save(slot, "led_mode", tri_color ? "tri-color" : "single");
   g_snprintf(count_text, sizeof(count_text), "%u", led_count);
   voltage_face_save(slot, "led_count", count_text);
   g_snprintf(count_text, sizeof(count_text), "%u", green_leds);
   voltage_face_save(slot, "green_leds", count_text);
   g_snprintf(count_text, sizeof(count_text), "%u", yellow_leds);
   voltage_face_save(slot, "yellow_leds", count_text);
   g_snprintf(count_text, sizeof(count_text), "%u", red_leds);
   voltage_face_save(slot, "red_leds", count_text);
   voltage_face_save_double(slot, "scale_min", scale_min);
   voltage_face_save_double(slot, "scale_max", scale_max);
   voltage_face_save_double(slot, "green_min", green_min);
   voltage_face_save_double(slot, "green_max", green_max);
   voltage_face_save_double(slot, "yellow_min", yellow_min);
   voltage_face_save_double(slot, "yellow_max", yellow_max);
   voltage_face_save_double(slot, "red_min", red_min);
   voltage_face_save_double(slot, "red_max", red_max);
   voltage_face_save(slot, "hidden", hidden ? "true" : "false");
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
   int status = type == VAL_STR ? dict_add(changes, name, v->s) :
      type == VAL_BOOL ? dict_add_bool(changes, name, v->i != 0) :
      type == VAL_INT ? dict_add_int(changes, name, v->i) :
      type == VAL_DOUBLE ? dict_add_double(changes, name, v->d) :
      type == VAL_FLOAT ? dict_add_double(changes, name, v->f) : -1;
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
