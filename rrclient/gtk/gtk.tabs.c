// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
/* GTK-only tab presentation; the notebook remains the page/shortcut owner. */
#include <rrclient/gtk/gtk.tabs.h>
#include "gtk.toolbar-icons.h"
#include "gtk.clock.h"
/* GtkNotebook takes the maximum minimum-width of every page, including Explorer/Admin/etc when the user is looking at a narrow chat. That requisition can
 * prevent the XFCE window manager from half-screen tiling. Constrain the notebook's own minimum only; keep natural sizing and allow each page's scrollable
 * contents to negotiate their allocation. */
typedef struct {
   GtkNotebook parent;
} RRAdaptiveNotebook;
typedef struct {
   GtkNotebookClass parent_class;
} RRAdaptiveNotebookClass;
G_DEFINE_TYPE(RRAdaptiveNotebook, rr_adaptive_notebook, GTK_TYPE_NOTEBOOK)
static void rr_adaptive_notebook_width(GtkWidget *widget, gint *minimum, gint *natural) {
   GTK_WIDGET_CLASS(rr_adaptive_notebook_parent_class)->get_preferred_width(widget, minimum, natural);
   *minimum = MIN(*minimum, 1);
}

static void rr_adaptive_notebook_width_for_height(GtkWidget *widget, gint height, gint *minimum, gint *natural) {
   GtkWidgetClass *parent = GTK_WIDGET_CLASS(rr_adaptive_notebook_parent_class);

   if (parent->get_preferred_width_for_height) {
      parent->get_preferred_width_for_height(widget, height, minimum, natural);
   } else {
      parent->get_preferred_width(widget, minimum, natural);
   }
   *minimum = MIN(*minimum, 1);
}

/* Inactive pages (particularly the Routing graph) may have very tall
 * minimum requisitions. Without the same constraint on the vertical axis,
 * GtkNotebook allocates the active chat taller than its non-scrolling page
 * viewport and the message composer is clipped below the window. Allow the
 * notebook to shrink to the live MAIN viewport. Neither the minimum nor
 * the natural height of inactive pages may reserve extra screen space. */
static void rr_adaptive_notebook_height(GtkWidget *widget, gint *minimum, gint *natural) {
   GTK_WIDGET_CLASS(rr_adaptive_notebook_parent_class)->get_preferred_height(widget, minimum, natural);
   *minimum = MIN(*minimum, 64);
   /* Ignore content-driven natural height from inactive pages or wrapped
    * chat replay text. The viewport, not the page, owns the height. */
   *natural = MAX(*minimum, MIN(*natural, 192));
}

static void rr_adaptive_notebook_height_for_width(GtkWidget *widget, gint width, gint *minimum, gint *natural) {
   GtkWidgetClass *parent = GTK_WIDGET_CLASS(rr_adaptive_notebook_parent_class);
   if (parent->get_preferred_height_for_width) {
      parent->get_preferred_height_for_width(widget, width, minimum, natural);
   } else {
      parent->get_preferred_height(widget, minimum, natural);
   }
   *minimum = MIN(*minimum, 64);
   *natural = MAX(*minimum, MIN(*natural, 192));
}

/* GtkNotebook can still allocate its active child from the original page
 * requisition, even after this subclass has lowered the notebook's own
 * requested minimum. In a narrow window, height-for-width requests from
 * wrapped content can then put the composer below the visible MAIN pane.
 * The page allocation may not extend outside the rectangle we actually
 * received. Native side-tab notebooks retain GTK's own tab geometry. */
static void rr_adaptive_notebook_allocate(GtkWidget *widget,
                                          GtkAllocation *allocation) {
   GtkNotebook *book = GTK_NOTEBOOK(widget);
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                                  gtk_notebook_get_current_page(book));
   GtkWidget *chat = page ? g_object_get_data(G_OBJECT(page),
                                              "rr-chat-box") : NULL;
   GtkWidget *viewport = g_object_get_data(G_OBJECT(widget),
                                           "rr-chat-page-viewport");
   GtkAllocation bounded = *allocation;

   /* GtkScrolledWindow may offer its GtkViewport child the notebook's
    * content height rather than the visible MAIN height. In windowed mode
    * this can be one composer-row too tall, so the transcript's scrollbar
    * thinks the final lines are visible although they are clipped.
    * For chat only, bound the notebook BEFORE its single GTK allocation
    * pass, never shrink the page after GtkTextView has sized its scroll
    * adjustment. Tool pages retain their independent scrolling. */
   if (GTK_IS_WIDGET(chat) && GTK_IS_WIDGET(viewport) &&
       gtk_widget_get_allocated_height(viewport) > 1) {
      gint limit = gtk_widget_get_allocated_height(viewport);
      /* GtkScrolledWindow's allocation includes its frame and possible
       * scrollbar; the adjustment page_size is the actual content area. */
      if (GTK_IS_SCROLLED_WINDOW(viewport)) {
         GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
                                 GTK_SCROLLED_WINDOW(viewport));
         gdouble visible = gtk_adjustment_get_page_size(adj);
         if (visible > 1.)
            limit = MIN(limit, MAX(1, (gint)visible));
      }
      if (bounded.height > limit) {
         g_debug("gtk.tabs: notebook/chat bounded from %d to %d pixels",
                 bounded.height, limit);
         bounded.height = limit;
      }
   }
   GTK_WIDGET_CLASS(rr_adaptive_notebook_parent_class)->size_allocate(
      widget, &bounded);
}

static void rr_adaptive_notebook_class_init(RRAdaptiveNotebookClass *klass) {
   GtkWidgetClass *widget = GTK_WIDGET_CLASS(klass);
   widget->get_preferred_width = rr_adaptive_notebook_width;
   widget->get_preferred_width_for_height = rr_adaptive_notebook_width_for_height;
   widget->get_preferred_height = rr_adaptive_notebook_height;
   widget->get_preferred_height_for_width = rr_adaptive_notebook_height_for_width;
   widget->size_allocate = rr_adaptive_notebook_allocate;
}

static void rr_adaptive_notebook_init(RRAdaptiveNotebook *self) {
   (void)self;
}

GtkWidget *rr_adaptive_notebook_new(void) {
   return g_object_new(rr_adaptive_notebook_get_type(), NULL);
}

/* Native side tabs wrap their label in an event box; wrapped tabs keep it directly. */
static GtkWidget *tab_source_label(GtkNotebook *notebook, GtkWidget *page) {
   GtkWidget *label = gtk_notebook_get_tab_label(notebook, page);

   if (GTK_IS_EVENT_BOX(label)) {
      label = gtk_bin_get_child(GTK_BIN(label));
   }

   return GTK_IS_LABEL(label) ? label : NULL;
}

/* Topics belong to the tab selector, never the chat text view. */
void gtk_tabs_page_set_topic(GtkNotebook *notebook, GtkWidget *page, const char *topic) {
   if (!GTK_IS_NOTEBOOK(notebook) || !GTK_IS_WIDGET(page)) {
      return;
   }
   g_object_set_data_full(G_OBJECT(page), "rr-tab-topic", topic && *topic ? g_strdup(topic) : NULL, g_free);
   GtkWidget *native = gtk_notebook_get_tab_label(notebook, page);

   if (native) {
      gtk_widget_set_tooltip_text(native, topic && *topic ? topic : NULL);
   }
   GtkWidget *flow = g_object_get_data(G_OBJECT(notebook), "rr-tab-flow");

   if (!GTK_IS_FLOW_BOX(flow)) {
      return;
   }
   GList *children = gtk_container_get_children(GTK_CONTAINER(flow));

   for (GList *item = children; item; item = item->next) {
      GtkWidget *button = gtk_bin_get_child(GTK_BIN(item->data));

      if (g_object_get_data(G_OBJECT(button), "rr-tab-page") == page) {
         gtk_widget_set_tooltip_text(button, topic && *topic ? topic : NULL);
      }
   }

   g_list_free(children);
}

/* Reading a tab clears both ordinary unread and nickname-mention markers. */
static void tab_activity_read(GtkNotebook *notebook, GtkWidget *page, guint number, gpointer data) {
   (void)number;
   (void)data;
   const char *title = g_object_get_data(G_OBJECT(page), "rr-tab-base-title");
   GtkWidget *label = tab_source_label(notebook, page);

   if (title && label) {
      gtk_label_set_text(GTK_LABEL(label), title);
   }
   g_object_set_data(G_OBJECT(page), "rr-tab-unread", NULL);
}

/* Mark background messages without selecting pages or overriding server colors. */
void gtk_tabs_page_activity(GtkNotebook *notebook, GtkWidget *page, gboolean mention) {
   if (gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook)) == page) {
      return;
   }
   GtkWidget *label = tab_source_label(notebook, page);

   if (!label) {
      return;
   }
   const char *title = g_object_get_data(G_OBJECT(page), "rr-tab-base-title");

   if (!title) {
      title = g_strdup(gtk_label_get_text(GTK_LABEL(label)));
      g_object_set_data_full(G_OBJECT(page), "rr-tab-base-title", (gpointer)title, g_free);
   }
   int unread = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(page), "rr-tab-unread"));
   int next = mention || unread == 2 ? 2 : 1;

   if (unread == next) {
      return;
   }
   g_object_set_data(G_OBJECT(page), "rr-tab-unread", GINT_TO_POINTER(next));
   char *escaped = g_markup_escape_text(title, -1);
   char *marked = g_strdup_printf(next == 2 ? "<b>! %s</b>" : "• %s", escaped);
   gtk_label_set_markup(GTK_LABEL(label), marked);
   g_free(marked);
   g_free(escaped);
}

typedef struct tab_color {
   unsigned r, g, b;
   gboolean light;
} tab_color_t;

static guint32 tab_hash(const char *name) {
   guint32 hash = 2166136261u;

   for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
      hash = (hash ^ *p) * 16777619u;
   }

   /* Avalanche similar profile names before selecting hue and brightness. */
   hash ^= hash >> 16;
   hash *= 0x7feb352du;
   hash ^= hash >> 15;
   hash *= 0x846ca68bu;

   return hash ^ (hash >> 16);
}

static tab_color_t tab_color_candidate(guint32 hash, unsigned attempt) {
   unsigned hue = (hash % 360 + attempt * 137) % 360;
   gboolean light = ((hash >> 12) ^ attempt) & 1;
   unsigned saturation = light ? 25 + (hash >> 16) % 16 : 65 + (hash >> 16) % 21;
   /* White on dark: every component <= 110 (contrast >= 5.1:1). Black on light: every component >= 132 (contrast >= 5.6:1). Bounds guarantee readable text
    * without floating-point luminance work. */
   unsigned value = light ? 220 + (hash >> 24) % 26 : 90 + (hash >> 24) % 21;
   unsigned low = value * (100 - saturation) / 100;
   unsigned rising = low + (value - low) * (hue % 60) / 60;
   unsigned falling = value - (value - low) * (hue % 60) / 60;
   tab_color_t color = {.light = light};

   switch (hue / 60) {
      case 0: {
         color.r = value;
         color.g = rising;
         color.b = low;
         break;
      }
      case 1: {
         color.r = falling;
         color.g = value;
         color.b = low;
         break;
      }
      case 2: {
         color.r = low;
         color.g = value;
         color.b = rising;
         break;
      }
      case 3: {
         color.r = low;
         color.g = falling;
         color.b = value;
         break;
      }
      case 4: {
         color.r = rising;
         color.g = low;
         color.b = value;
         break;
      }
      default: {
         color.r = value;
         color.g = low;
         color.b = falling;
         break;
      }
   }

   return color;
}

static const tab_color_t *tab_server_color(GtkNotebook *notebook, const char *server) {
   GHashTable *palette = g_object_get_data(G_OBJECT(notebook), "rr-tab-palette");

   if (!palette) {
      palette = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
      g_object_set_data_full(G_OBJECT(notebook), "rr-tab-palette", palette, (GDestroyNotify)g_hash_table_destroy);
   }
   tab_color_t *stored = g_hash_table_lookup(palette, server);

   if (stored) {
      return stored;
   }
   guint32 hash = tab_hash(server);
   unsigned best_distance = 0;
   tab_color_t best = {0};

   for (unsigned attempt = 0; attempt < 32; attempt++) {
      tab_color_t candidate = tab_color_candidate(hash, attempt);
      unsigned nearest = G_MAXUINT;
      GHashTableIter iter;
      gpointer value;
      g_hash_table_iter_init(&iter, palette);
      while (g_hash_table_iter_next(&iter, NULL, &value)) {
         tab_color_t *other = value;
         int dr = (int)candidate.r - (int)other->r;
         int dg = (int)candidate.g - (int)other->g;
         int db = (int)candidate.b - (int)other->b;
         unsigned distance = dr * dr + dg * dg + db * db;
         nearest = MIN(nearest, distance);
      }

      if (nearest > best_distance) {
         best = candidate;
         best_distance = nearest;
      }

      if (nearest >= 48 * 48) {
         break;
      }
   }

   stored = g_new(tab_color_t, 1);
   *stored = best;
   g_hash_table_insert(palette, g_strdup(server), stored);

   return stored;
}

/* The selected page must read as selected regardless of its origin.
 * Some local pages (&localsdr, status, local device routing) intentionally
 * lack rr-server-name and previously inherited an unshaded theme toggle.
 * The shared selected rule lives on each tab's button, not its labels. */
static void tab_apply_color(GtkNotebook *notebook, GtkWidget *page, GtkWidget *widget) {
   const char *server = g_object_get_data(G_OBJECT(page), "rr-server-name");
   const tab_color_t *color = server && *server ?
                               tab_server_color(notebook, server) : NULL;
   const char *foreground = color ? (color->light ? "#000000" : "#ffffff") : "#f3f7fc";
   char css[1024];
   if (color) {
      g_snprintf(css, sizeof(css),
         "* {background-image:none; background-color:rgb(%u,%u,%u); color:%s;}"
         "button:checked {background-color:rgb(%u,%u,%u);"
         " box-shadow:inset 0 -3px %s, inset 0 0 0 1px %s; border-color:%s;}"
         "button:hover {border-color:%s;} button label {color:%s;}",
         color->r,color->g,color->b,foreground,
         color->r,color->g,color->b,foreground,foreground,
         foreground,foreground,foreground);
   } else {
      g_snprintf(css,sizeof(css),
         "button.tab:checked {background-image:none;"
         " background-color:rgba(90,151,188,.38);"
         " border-color:#79b9df;"
         " box-shadow:inset 0 -3px #9ad3f4, inset 0 0 0 1px #79b9df;}"
         "button.tab:checked label {color:%s;}",foreground);
   }
   GtkCssProvider *provider = gtk_css_provider_new();
   gtk_css_provider_load_from_data(provider, css, -1, NULL);
   gtk_style_context_add_provider(gtk_widget_get_style_context(widget),
      GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
   g_object_unref(provider);
   if(server && *server)gtk_widget_set_tooltip_text(widget, server);
}

static void tab_native_color(GtkNotebook *notebook, GtkWidget *page, guint number, gpointer data) {
   (void)number;
   (void)data;
   GtkWidget *label = gtk_notebook_get_tab_label(notebook, page);

   if (g_object_get_data(G_OBJECT(page), "rr-tab-hidden")) {
      if (label) {
         gtk_widget_set_no_show_all(label, TRUE);
         gtk_widget_hide(label);
      }

      return;
   }

   if (label) {
      if (!GTK_IS_EVENT_BOX(label)) {
         GtkWidget *events = gtk_event_box_new();
         g_object_ref(label);
         gtk_notebook_set_tab_label(notebook, page, events);
         gtk_container_add(GTK_CONTAINER(events), label);
         g_object_unref(label);
         gtk_tabs_bind_menu(events, notebook, page);
         gtk_widget_show_all(events);
         label = events;
      }
      tab_apply_color(notebook, page, label);
   }
}

static void tab_set_selected(GtkWidget *button, gboolean selected) {
   gulong handler = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(button), "rr-tab-click-handler"));
   /* GTK emits clicked when set_active changes a toggle. */
   g_signal_handler_block(button, handler);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), selected);
   g_signal_handler_unblock(button, handler);
}

static void tab_clicked(GtkButton *button, GtkNotebook *notebook) {
   GtkWidget *page = g_object_get_data(G_OBJECT(button), "rr-tab-page");
   int index = gtk_notebook_page_num(notebook, page);

   if (index >= 0) {
      gtk_notebook_set_current_page(notebook, index);
      /* Clicking the selected toggle must leave it selected, too. */
      tab_set_selected(GTK_WIDGET(button), TRUE);
   }
}

static void tabs_selected(GtkNotebook *notebook, GtkWidget *page, guint number, GtkWidget *flow) {
   (void)notebook;
   (void)number;
   GList *children = gtk_container_get_children(GTK_CONTAINER(flow));

   for (GList *item = children; item; item = item->next) {
      GtkWidget *button = gtk_bin_get_child(GTK_BIN(item->data));

      if (g_object_get_data(G_OBJECT(button), "rr-panel-restore")) {
         continue;
      }
      tab_set_selected(button, g_object_get_data(G_OBJECT(button), "rr-tab-page") == page);
   }

   g_list_free(children);
}

/* Preserve source markup, but replace legacy fixed shortcut prefixes with the page's current visual number. Sources without a prefix (room tabs) work too. */
static void tab_title_changed(GObject *source, GParamSpec *spec, GtkWidget *button) {
   (void)spec;
   const char *text = gtk_label_get_label(GTK_LABEL(source));
   const char *title = text;

   if (*title == '(') {
      const char *p = title + 1;
      gboolean underline = g_str_has_prefix(p, "<u>");

      if (underline) {
         p += 3;
      }
      const char *digits = p;
      while (g_ascii_isdigit(*p)) {
         p++;
      }

      if (p != digits) {
         if (underline && g_str_has_prefix(p, "</u>")) {
            p += 4;
         }

         if (g_str_has_prefix(p, ") ")) {
            title = p + 2;
         }
      }
   }
   GtkWidget *label = g_object_get_data(G_OBJECT(button), "rr-tab-title");

   /* Lowercase is only a visual treatment: source labels, page IDs and shortcut handling retain their original spelling. */
   char *lower = g_utf8_strdown(title, -1);

   if (gtk_label_get_use_markup(GTK_LABEL(source))) {
      gtk_label_set_markup(GTK_LABEL(label), lower);
   } else {
      gtk_label_set_text(GTK_LABEL(label), lower);
   }
   g_free(lower);
}

static gint tabs_compare(GtkFlowBoxChild *a, GtkFlowBoxChild *b, gpointer data) {
   GtkNotebook *notebook = data;
   GtkWidget *left = gtk_bin_get_child(GTK_BIN(a));
   GtkWidget *right = gtk_bin_get_child(GTK_BIN(b));

   if (g_object_get_data(G_OBJECT(left), "rr-panel-restore")) {
      return 1;
   }

   if (g_object_get_data(G_OBJECT(right), "rr-panel-restore")) {
      return -1;
   }

   return gtk_notebook_page_num(notebook, g_object_get_data(G_OBJECT(left), "rr-tab-page")) -
          gtk_notebook_page_num(notebook, g_object_get_data(G_OBJECT(right), "rr-tab-page"));
}

static void tabs_reordered(GtkNotebook *notebook, GtkWidget *page, guint number, GtkWidget *flow) {
   (void)page;
   (void)number;
   /* Keep the actual drag source alive: sorting reuses buttons. */
   gtk_flow_box_invalidate_sort(GTK_FLOW_BOX(flow));
   GList *children = gtk_container_get_children(GTK_CONTAINER(flow));

   for (GList *item = children; item; item = item->next) {
      GtkWidget *button = gtk_bin_get_child(GTK_BIN(item->data));

      if (g_object_get_data(G_OBJECT(button), "rr-panel-restore")) {
         continue;
      }
      GtkWidget *target = g_object_get_data(G_OBJECT(button), "rr-tab-page");
      int index = 0;

      for (int i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
         GtkWidget *candidate = gtk_notebook_get_nth_page(notebook, i);

         if (g_object_get_data(G_OBJECT(candidate), "rr-tab-hidden")) {
            continue;
         }
         index++;

         if (candidate == target) {
            break;
         }
      }

      GtkLabel *label = g_object_get_data(G_OBJECT(button), "rr-tab-number");
      char markup[48];

      if (index <= 10) {
         g_snprintf(markup, sizeof(markup), "(<u>%d</u>)", index == 10 ? 0 : index);
      } else {
         g_snprintf(markup, sizeof(markup), "(%d)", index);
      }
      gtk_label_set_markup(label, markup);
   }

   g_list_free(children);
}

static char tab_target_name[] = "application/x-rustyrig-tab";
static const GtkTargetEntry tab_target = {tab_target_name, GTK_TARGET_SAME_APP, 0};

static void tab_drag_data_get(GtkWidget *widget, GdkDragContext *context, GtkSelectionData *selection, guint info, guint time, gpointer data) {
   (void)widget;
   (void)context;
   (void)info;
   (void)time;
   (void)data;
   const guchar marker = 1;
   gtk_selection_data_set(selection, gtk_selection_data_get_target(selection), 8, &marker, 1);
}

static gboolean tab_move(GtkNotebook *notebook, GtkWidget *page, GtkWidget *target, gboolean after) {
   int from = gtk_notebook_page_num(notebook, page);
   int to = target ? gtk_notebook_page_num(notebook, target) : gtk_notebook_get_n_pages(notebook);

   if (from < 0 || to < 0) {
      return FALSE;
   }

   if (target && after) {
      to++;
   }

   if (from < to) {
      to--;
   }
   gtk_notebook_reorder_child(notebook, page, to);

   return TRUE;
}

static void tab_drag_received(GtkWidget *widget, GdkDragContext *context, gint x, gint y, GtkSelectionData *selection, guint info, guint time,
                              GtkNotebook *notebook) {
   (void)info;
   GtkWidget *source = gtk_drag_get_source_widget(context);
   gboolean success = FALSE;

   if (source && gtk_selection_data_get_length(selection) == 1 && g_object_get_data(G_OBJECT(source), "rr-tab-notebook") == notebook) {
      GtkWidget *page = g_object_get_data(G_OBJECT(source), "rr-tab-page");
      GtkWidget *target = widget;

      if (GTK_IS_FLOW_BOX(widget)) {
         GtkFlowBoxChild *child = gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(widget), x, y);
         target = child ? gtk_bin_get_child(GTK_BIN(child)) : NULL;

         if (target) {
            gint local_y;
            gtk_widget_translate_coordinates(widget, target, x, y, &x, &local_y);
         }
      }
      GtkWidget *target_page = target ? g_object_get_data(G_OBJECT(target), "rr-tab-page") : NULL;
      success = tab_move(notebook, page, target_page, target && x >= gtk_widget_get_allocated_width(target) / 2);
   }
   gtk_drag_finish(context, success, FALSE, time);
}

static void tabs_rebuild(GtkNotebook *notebook, GtkWidget *page, guint number, GtkWidget *flow) {
   (void)page;
   (void)number;
   GList *children = gtk_container_get_children(GTK_CONTAINER(flow));

   for (GList *item = children; item; item = item->next) {
      GtkWidget *button = gtk_bin_get_child(GTK_BIN(item->data));

      if (!g_object_get_data(G_OBJECT(button), "rr-panel-restore")) {
         gtk_widget_destroy(item->data);
      }
   }

   g_list_free(children);

   for (int i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
      GtkWidget *child = gtk_notebook_get_nth_page(notebook, i);

      if (g_object_get_data(G_OBJECT(child), "rr-tab-hidden")) {
         continue;
      }
      GtkWidget *source = gtk_notebook_get_tab_label(notebook, child);
      GtkWidget *button = gtk_toggle_button_new();
      GtkWidget *label = gtk_label_new(NULL);
      /* Long room/server names must not force the entire notebook wider. The full source title remains intact for tooltips and selection. */
      gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
      gtk_label_set_width_chars(GTK_LABEL(label), 1);
      gtk_label_set_max_width_chars(GTK_LABEL(label), 20);
      GtkWidget *number_label = gtk_label_new(NULL);
      GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
      g_object_set_data(G_OBJECT(button), "rr-tab-title", label);
      g_object_set_data(G_OBJECT(button), "rr-tab-number", number_label);

      if (GTK_IS_LABEL(source)) {
         tab_title_changed(G_OBJECT(source), NULL, button);
         g_signal_connect_object(source, "notify::label", G_CALLBACK(tab_title_changed), button, 0);
         g_signal_connect_object(source, "notify::use-markup", G_CALLBACK(tab_title_changed), button, 0);
      }
      gtk_box_pack_start(GTK_BOX(content), number_label, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(content), label, TRUE, TRUE, 0);
      gtk_container_add(GTK_CONTAINER(button), content);
      tab_apply_color(notebook, child, button);
      const char *topic = g_object_get_data(G_OBJECT(child), "rr-tab-topic");

      if (topic && *topic) {
         gtk_widget_set_tooltip_text(button, topic);
      }
      gtk_tabs_bind_menu(button, notebook, child);
      gtk_widget_set_focus_on_click(button, FALSE);
      gtk_style_context_add_class(gtk_widget_get_style_context(button), "tab");
      g_object_set_data(G_OBJECT(button), "rr-tab-page", child);
      g_object_set_data(G_OBJECT(button), "rr-tab-notebook", notebook);
      gulong handler = g_signal_connect_object(button, "clicked", G_CALLBACK(tab_clicked), notebook, 0);
      g_object_set_data(G_OBJECT(button), "rr-tab-click-handler", GSIZE_TO_POINTER(handler));
      gtk_drag_source_set(button, GDK_BUTTON1_MASK, &tab_target, 1, GDK_ACTION_MOVE);
      gtk_drag_dest_set(button, GTK_DEST_DEFAULT_ALL, &tab_target, 1, GDK_ACTION_MOVE);
      g_signal_connect(button, "drag-data-get", G_CALLBACK(tab_drag_data_get), NULL);
      g_signal_connect_object(button, "drag-data-received", G_CALLBACK(tab_drag_received), notebook, 0);
      gtk_container_add(GTK_CONTAINER(flow), button);
      gtk_widget_set_can_focus(gtk_widget_get_parent(button), FALSE);
   }

   gtk_flow_box_invalidate_sort(GTK_FLOW_BOX(flow));
   tabs_reordered(notebook, NULL, 0, flow);
   tabs_selected(notebook, gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook)), 0, flow);
   gtk_widget_show_all(flow);
}

/* A scrolled window doesn't implement the flow box's height-for-width requisition. Size the tab viewport from the actual wrapping height instead of reserving
 * the whole strip's unconstrained natural height. */
static void tabs_viewport_allocate(GtkWidget *container, GdkRectangle *allocation, GtkWidget *viewport) {
   GtkWidget *flow = g_object_get_data(G_OBJECT(viewport), "rr-tab-flow");

   if (!GTK_IS_FLOW_BOX(flow) || allocation->width <= 0) {
      return;
   }

   gint minimum = 0, natural = 0;
   /* Leave room for scrollbar chrome and GTK rounding at the last tab. */
   gint reserved = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(viewport), "rr-tab-reserved-width"));
   gint wrap_width = MAX(1, allocation->width - reserved -
                         gtk_widget_get_margin_end(viewport) -
                         gtk_widget_get_margin_end(flow) - 12);
   gtk_widget_get_preferred_height_for_width(flow, wrap_width, &minimum, &natural);
   /* The bottom strip must never consume the workspace because a
    * FlowBox reports an enormous natural height during reflow. Show up to
    * three tab rows; further rows remain scrollable in the strip. */
   gint ceiling = 96;
   gint wanted = CLAMP(natural, 32, ceiling);

   if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(viewport), "rr-tab-viewport-height")) != wanted) {
      g_object_set_data(G_OBJECT(viewport), "rr-tab-viewport-height", GINT_TO_POINTER(wanted));
      gtk_widget_set_size_request(viewport, -1, wanted);
   }
}

/* Log the actual page and widget requisition causing width pressure. GtkNotebook computes its minimum across *all* pages, including inactive Admin, Explorer
 * and SDR Directory tabs. A wide child can therefore break a narrow chat page without ever being visible. Keep diagnostics bounded. */
static void tabs_width_pressure_chain(GtkWidget *widget, GString *out) {
   for (guint depth = 0; widget && depth < 7; depth++) {
      gint minimum = 0, natural = 0;
      gtk_widget_get_preferred_width(widget, &minimum, &natural);
      const char *name = gtk_widget_get_name(widget);
      g_string_append_printf(out, "%s%s%s(min=%d,nat=%d)", depth ? " > " : "", G_OBJECT_TYPE_NAME(widget), name && *name ? ":" : "", minimum, natural);

      if (name && *name) {
         g_string_append_printf(out, "[%s]", name);
      }

      if (!GTK_IS_CONTAINER(widget)) {
         break;
      }
      GList *children = gtk_container_get_children(GTK_CONTAINER(widget));
      GtkWidget *widest = NULL;
      gint largest = 0;

      for (GList *it = children; it; it = it->next) {
         GtkWidget *child = it->data;

         if (!gtk_widget_get_visible(child)) {
            continue;
         }
         gint m = 0;
         gtk_widget_get_preferred_width(child, &m, NULL);

         if (m > largest) {
            largest = m;
            widest = child;
         }
      }

      g_list_free(children);
      widget = widest;
   }
}

static void tabs_page_width_diagnostic(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
   GtkWidget *viewport = GTK_WIDGET(data);
   gint visible = gtk_widget_get_allocated_width(viewport);
   gint excess = allocation->width - visible;
   /* Bucket the warnings to avoid logging every animation/resize frame. */
   static gint last_bucket = -1, last_page = -1, last_excess = -1;

   if (visible <= 1 || excess <= 8) {
      if (excess <= 8) {
         last_bucket = -1;
         last_page = -1;
         last_excess = -1;
      }

      return;
   }
   GtkNotebook *book = GTK_NOTEBOOK(widget);
   gint page_count = gtk_notebook_get_n_pages(book);
   gint culprit = -1, maximum = 0;

   for (gint i = 0; i < page_count; i++) {
      GtkWidget *page = gtk_notebook_get_nth_page(book, i);

      if (!gtk_widget_get_visible(page)) {
         continue;
      }
      gint m = 0;
      gtk_widget_get_preferred_width(page, &m, NULL);

      if (m > maximum) {
         maximum = m;
         culprit = i;
      }
   }

   gint bucket = visible / 100;

   if (bucket == last_bucket && culprit == last_page && ABS(excess - last_excess) < 100) {
      return;
   }
   last_bucket = bucket;
   last_page = culprit;
   last_excess = excess;
   g_debug("gtk.tabs: notebook=%d viewport=%d excess=%d; widest page=%d/%d min=%d", allocation->width, visible, excess, culprit, page_count, maximum);

   if (culprit >= 0) {
      GtkWidget *page = gtk_notebook_get_nth_page(book, culprit);
      GString *chain = g_string_new(NULL);
      tabs_width_pressure_chain(page, chain);
      g_debug("gtk.tabs: width culprit: %s", chain->str);
      g_string_free(chain, TRUE);
   }
}

static void tabs_keep_page_left(GtkAdjustment *adjustment, gpointer unused) {
   (void)unused;
   double left = gtk_adjustment_get_lower(adjustment);

   if (gtk_adjustment_get_value(adjustment) != left) {
      gtk_adjustment_set_value(adjustment, left);
   }
}
/* The transcript owns its own scrolling. The outer page viewport is only
 * needed when the top dock squeezes a chat below its preferred height.
 * Keep the Entry/Send composer visible when that viewport changes size;
 * other tabs keep their normal independent scroll position. */
static void tabs_keep_chat_composer_visible(GtkAdjustment *adjustment, gpointer user_data) {
   GtkNotebook *book = GTK_NOTEBOOK(user_data);
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                               gtk_notebook_get_current_page(book));
   GtkWidget *box = page ? g_object_get_data(G_OBJECT(page), "rr-chat-box") : NULL;
   GtkWidget *composer = GTK_IS_WIDGET(box) ?
      g_object_get_data(G_OBJECT(box), "rr-chat-composer") : NULL;
   if (!GTK_IS_WIDGET(composer) || !gtk_widget_get_visible(composer))
      return;
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
   if (!GTK_IS_WIDGET(viewport)) return;
   gint x = 0, y = 0;
   if (!gtk_widget_translate_coordinates(composer, viewport, 0, 0, &x, &y))
      return; /* A fresh fullscreen-to-windowed allocation is still pending. */
   const gint visible_height = gtk_widget_get_allocated_height(viewport);
   const gint composer_bottom = y + gtk_widget_get_allocated_height(composer);
   if (visible_height <= 1 || composer_bottom <= visible_height)
      return;
   g_debug("gtk.tabs: chat composer bottom=%d viewport=%d", composer_bottom, visible_height);
   const double low = gtk_adjustment_get_lower(adjustment);
   const double high = MAX(low, gtk_adjustment_get_upper(adjustment) -
                                        gtk_adjustment_get_page_size(adjustment));
   const double wanted = CLAMP(gtk_adjustment_get_value(adjustment) +
                               composer_bottom - visible_height + 4., low, high);
   if (wanted > gtk_adjustment_get_value(adjustment) + .5)
      gtk_adjustment_set_value(adjustment, wanted);
   else if (composer_bottom > visible_height + 4 &&
            high <= gtk_adjustment_get_value(adjustment) + .5)
      g_debug("gtk.tabs: composer clipped without remaining scroll range: "
              "notebook=%d viewport=%d composer_bottom=%d adjustment=%.1f/%.1f page=%.1f",
              gtk_widget_get_allocated_height(GTK_WIDGET(book)), visible_height,
              composer_bottom, gtk_adjustment_get_value(adjustment),
              gtk_adjustment_get_upper(adjustment),
              gtk_adjustment_get_page_size(adjustment));
}
/* Emit a bounded, actionable warning only if GTK still places the input
 * outside MAIN after the page and scroll adjustment have settled. */
static void tabs_diagnose_clipped_composer(GtkNotebook *book) {
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                                 gtk_notebook_get_current_page(book));
   GtkWidget *chat = page ? g_object_get_data(G_OBJECT(page),
                                               "rr-chat-box") : NULL;
   GtkWidget *editor = GTK_IS_WIDGET(chat) ?
      g_object_get_data(G_OBJECT(chat), "rr-chat-composer") : NULL;
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book),
                                             "rr-chat-page-viewport");
   /* Newly appended background/chat pages may still be 1x1 and unmapped.
    * They have no meaningful geometry yet: don't report clipping until
    * GTK has actually allocated and mapped the selected conversation. */
   if (!GTK_IS_WIDGET(editor) || !GTK_IS_WIDGET(viewport) ||
       !gtk_widget_get_mapped(editor) || !gtk_widget_get_mapped(page) ||
       gtk_widget_get_allocated_height(page) <= 1 ||
       gtk_widget_get_allocated_height(chat) <= 1 ||
       gtk_widget_get_allocated_height(editor) <= 1) return;
   gint x = 0, y = 0;
   if (!gtk_widget_translate_coordinates(editor, viewport, 0, 0, &x, &y))
      return;
   gint w = gtk_widget_get_allocated_width(viewport);
   gint h = gtk_widget_get_allocated_height(viewport);
   gint bottom = y + gtk_widget_get_allocated_height(editor);
   if (h <= 1 || (y >= 0 && bottom <= h)) return;
   static gint last_w = -1, last_h = -1, last_bottom = -1;
   if (last_w == w && last_h == h && ABS(last_bottom - bottom) < 8) return;
   last_w = w;
   last_h = h;
   last_bottom = bottom;
   g_warning("gtk.tabs: CHAT COMPOSER OUTSIDE MAIN viewport=%dx%d "
             "notebook=%dx%d page=%dx%d chat=%dx%d editor_y=%d "
             "editor_h=%d bottom=%d",
             w, h, gtk_widget_get_allocated_width(GTK_WIDGET(book)),
             gtk_widget_get_allocated_height(GTK_WIDGET(book)),
             gtk_widget_get_allocated_width(page),
             gtk_widget_get_allocated_height(page),
             gtk_widget_get_allocated_width(chat),
             gtk_widget_get_allocated_height(chat), y,
             gtk_widget_get_allocated_height(editor), bottom);
}

/* Recheck after GTK finishes allocating resized top/bottom docks: the
 * adjustment range may change before the final notebook allocation. */
static gboolean tabs_chat_layout_idle(gpointer user_data) {
   GtkNotebook *book = GTK_NOTEBOOK(user_data);
   g_object_set_data(G_OBJECT(book), "rr-chat-scroll-pending", NULL);
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
   if (GTK_IS_SCROLLED_WINDOW(viewport)) {
      GtkWidget *page=gtk_notebook_get_nth_page(book,
                                  gtk_notebook_get_current_page(book));
      GtkWidget *chat=page ? g_object_get_data(G_OBJECT(page),"rr-chat-box") : NULL;
      GtkWidget *composer=GTK_IS_WIDGET(chat) ?
         g_object_get_data(G_OBJECT(chat),"rr-chat-composer") : NULL;
      gint x=0,y=0;
      /* GTK can keep a 368px notebook-page allocation after a dock shrinks
       * MAIN to 228px. With POLICY_NEVER there is then no scroll range and
       * the composer disappears below the visible workspace. Recover by
       * enabling an outer scroll ONLY for this genuinely clipped case. */
      if(GTK_IS_WIDGET(composer) && gtk_widget_get_mapped(composer) &&
         gtk_widget_translate_coordinates(composer,viewport,0,0,&x,&y) &&
         y+gtk_widget_get_allocated_height(composer)>
            gtk_widget_get_allocated_height(viewport)+2) {
         GtkPolicyType horizontal,vertical;
         gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(viewport),
                                        &horizontal,&vertical);
         if(vertical==GTK_POLICY_NEVER) {
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewport),
                                           horizontal,GTK_POLICY_AUTOMATIC);
            gtk_widget_queue_resize(GTK_WIDGET(book));
            gtk_widget_queue_resize(viewport);
         }
      }
      tabs_keep_chat_composer_visible(
         gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(viewport)),book);
   }
   tabs_diagnose_clipped_composer(book);
   return G_SOURCE_REMOVE;
}
static void tabs_chat_viewport_allocate(GtkWidget *widget, GtkAllocation *allocation,
                                        gpointer user_data) {
   (void)widget; (void)allocation;
   GtkNotebook *book = GTK_NOTEBOOK(user_data);
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                               gtk_notebook_get_current_page(book));
   if (!page || !g_object_get_data(G_OBJECT(page), "rr-chat-box") ||
       g_object_get_data(G_OBJECT(book), "rr-chat-scroll-pending")) return;
   g_object_set_data(G_OBJECT(book), "rr-chat-scroll-pending", GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_HIGH_IDLE, tabs_chat_layout_idle,
                   g_object_ref(book), g_object_unref);
}
static void tabs_chat_page_selected(GtkNotebook *book, GtkWidget *page,
                                    guint index, gpointer user_data) {
   (void)index; (void)user_data;
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
   if (GTK_IS_SCROLLED_WINDOW(viewport)) {
      /* Keep an allocation recovery path even for an ordinary half-height
       * chat pane: parent docks can leave a stale notebook requisition. */
      /* The transcript alone scrolls on chat pages. A second vertical
       * scroller around GtkNotebook hides exactly a composer-height of
       * text after windowed resizing. Keep it for non-chat tool pages. */
      gboolean chat = page && g_object_get_data(G_OBJECT(page),
                                                "rr-chat-box") != NULL;
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewport),
                                     GTK_POLICY_AUTOMATIC,
                                     chat ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC);
      gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(
                               GTK_SCROLLED_WINDOW(viewport)), 0);
      gtk_widget_queue_resize(viewport);
      g_debug("gtk.tabs: page %u chat=%d; reset shared vertical viewport", index,
              page && g_object_get_data(G_OBJECT(page), "rr-chat-box") != NULL);
   }
   /* Switching out of Routing focus mode changes both notebook and WM
    * allocations. Defer composer reconciliation until GTK lays them out. */
   if (!g_object_get_data(G_OBJECT(book), "rr-chat-scroll-pending")) {
      g_object_set_data(G_OBJECT(book), "rr-chat-scroll-pending", GINT_TO_POINTER(1));
      g_idle_add_full(G_PRIORITY_HIGH_IDLE, tabs_chat_layout_idle,
                      g_object_ref(book), g_object_unref);
   }
}

/* The outer viewport may keep its exact allocation when a dock moves or a
 * tab becomes visible. The chat box is reallocated independently, so watch
 * that allocation too: relying on viewport size-allocate alone misses it. */
static void tabs_chat_box_allocate(GtkWidget *widget, GtkAllocation *allocation,
                                   gpointer user_data) {
   (void)allocation;
   GtkNotebook *book = GTK_NOTEBOOK(user_data);
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                                               gtk_notebook_get_current_page(book));
   if (!page || g_object_get_data(G_OBJECT(page), "rr-chat-box") != widget ||
       g_object_get_data(G_OBJECT(book), "rr-chat-scroll-pending")) return;
   GtkWidget *composer = g_object_get_data(G_OBJECT(widget), "rr-chat-composer");
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
   gint x = 0, y = 0;
   if (!GTK_IS_WIDGET(composer) || !GTK_IS_WIDGET(viewport) ||
       !gtk_widget_translate_coordinates(composer, viewport, 0, 0, &x, &y) ||
       y + gtk_widget_get_allocated_height(composer) <=
          gtk_widget_get_allocated_height(viewport)) return;
   g_object_set_data(G_OBJECT(book), "rr-chat-scroll-pending", GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_HIGH_IDLE, tabs_chat_layout_idle,
                   g_object_ref(book), g_object_unref);
}

static void tabs_chat_page_added(GtkNotebook *book, GtkWidget *page,
                                  guint index, gpointer unused) {
   (void)unused;
   GtkWidget *chat = g_object_get_data(G_OBJECT(page), "rr-chat-box");
   if (GTK_IS_WIDGET(chat))
      g_signal_connect_object(chat, "size-allocate",
                              G_CALLBACK(tabs_chat_box_allocate), book, 0);
   if ((gint)index == gtk_notebook_get_current_page(book)) {
      GtkWidget *viewport = g_object_get_data(G_OBJECT(book),
                                              "rr-chat-page-viewport");
      if (GTK_IS_SCROLLED_WINDOW(viewport))
         gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewport),
                    GTK_POLICY_AUTOMATIC,
                    GTK_IS_WIDGET(chat) ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC);
   }
}

/* Called when Routing/SrvRouting focus mode restores the shared tab strip.
 * A window-state transition can change allocations after switch-page; do
 * not assume the chat composer is still within the visible viewport. */
void gtk_tabs_chat_layout_recheck(GtkNotebook *book) {
   if (!GTK_IS_NOTEBOOK(book)) return;
   GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
   if (GTK_IS_WIDGET(viewport))
      gtk_widget_queue_resize(viewport);
   GtkWidget *page = gtk_notebook_get_nth_page(book,
                                              gtk_notebook_get_current_page(book));
   if (GTK_IS_WIDGET(page)) gtk_widget_queue_resize(page);
   if (!g_object_get_data(G_OBJECT(book), "rr-chat-scroll-pending")) {
      g_object_set_data(G_OBJECT(book), "rr-chat-scroll-pending", GINT_TO_POINTER(1));
      g_idle_add_full(G_PRIORITY_HIGH_IDLE, tabs_chat_layout_idle,
                      g_object_ref(book), g_object_unref);
   }
}

/* The status clock has one GTK owner/timer. Routing temporarily borrows
 * the existing widget into a fixed overlay above its zoom footer. The
 * bottom strip returns unchanged when leaving Routing/SrvRouting. */
void gtk_routing_clock_sync(GtkNotebook *main) {
   if (!GTK_IS_NOTEBOOK(main)) return;
   GtkWidget *bar = g_object_get_data(G_OBJECT(main), "rr-bottom-tab-bar");
   GtkWidget *strip = g_object_get_data(G_OBJECT(main), "rr-tab-strip-widget");
   GtkWidget *home = g_object_get_data(G_OBJECT(main), "rr-bottom-clock-cell");
   if (!GTK_IS_WIDGET(bar) || !GTK_IS_BOX(home)) return;
   GtkWidget *page = gtk_notebook_get_nth_page(main, gtk_notebook_get_current_page(main));
   GtkWidget *subtabs = page ? g_object_get_data(G_OBJECT(page), "rr-routing-clock-notebook") : NULL;
   GtkWidget *host = NULL;
   if (GTK_IS_NOTEBOOK(subtabs)) {
      GtkWidget *subpage = gtk_notebook_get_nth_page(GTK_NOTEBOOK(subtabs),
                                      gtk_notebook_get_current_page(GTK_NOTEBOOK(subtabs)));
      host = subpage ? g_object_get_data(G_OBJECT(subpage), "rr-routing-clock-host") : NULL;
   }
   GtkWidget *clock = gtk_clock_status_new();
   GtkWidget *destination = GTK_IS_BOX(host) ? host : home;
   if (gtk_widget_get_parent(clock) != destination) {
      g_object_ref(clock);
      GtkWidget *old = gtk_widget_get_parent(clock);
      if (GTK_IS_CONTAINER(old)) gtk_container_remove(GTK_CONTAINER(old), clock);
      gtk_box_pack_start(GTK_BOX(destination), clock, FALSE, FALSE, 0);
      g_object_unref(clock);
   }
   gtk_widget_set_halign(clock, GTK_ALIGN_CENTER);
   gtk_widget_set_valign(clock, GTK_ALIGN_CENTER);
   gtk_widget_set_vexpand(clock, destination == home);
   gtk_widget_show(clock);
   if (destination == home) {
      /* Focus mode may have set no-show-all on the tab strip after the
       * previous switch-page callback. Only Routing owns that hidden state;
       * restore normal global chrome unconditionally outside Routing. */
      gtk_widget_set_no_show_all(bar, FALSE);
      if (GTK_IS_WIDGET(strip)) {
         gtk_widget_set_no_show_all(strip, FALSE);
         gtk_widget_show_all(strip);
      }
      gtk_widget_show_all(bar);
   } else {
      /* Moving the clock onto Routing must not hide the global tab strip.
       * Only explicit focus mode (in gtk.window.c) may hide the strip. */
      gtk_widget_set_no_show_all(bar, FALSE);
      gtk_widget_show(bar);
   }
}

GtkWidget *gtk_wrapping_tabs_new(GtkNotebook *notebook, GtkPositionType position) {
   g_signal_connect(notebook, "switch-page", G_CALLBACK(tab_activity_read), NULL);
   gtk_notebook_set_tab_pos(notebook, position);

   if (position == GTK_POS_LEFT || position == GTK_POS_RIGHT) {
      g_signal_connect(notebook, "page-added", G_CALLBACK(tab_native_color), NULL);

      for (int i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
         tab_native_color(notebook, gtk_notebook_get_nth_page(notebook, i), i, NULL);
      }

      return GTK_WIDGET(notebook);
   }
   GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   gtk_widget_set_hexpand(box, TRUE);
   GtkWidget *flow = gtk_flow_box_new();
   g_object_set_data(G_OBJECT(notebook), "rr-floating-tab-strip", flow);
   gtk_widget_set_hexpand(flow, TRUE);
   gtk_widget_set_halign(flow, GTK_ALIGN_FILL);
   /* A dedicated clock cell reserves real width at the right of the strip.
    * The flow viewport itself owns its full remaining allocation. */
   gtk_widget_set_margin_end(flow, 0);
   /* GtkFlowBox's minimum width grows with its children when it is packed directly in a vbox. Give it a viewport of the allocated width so it wraps rows
    * instead of widening the notebook and pushing chat controls off the right edge. */
   GtkWidget *tab_scroll = gtk_scrolled_window_new(NULL, NULL);
   g_object_set_data(G_OBJECT(notebook), "rr-tab-strip-widget", tab_scroll);
   /* Permit the strip to shrink below the combined minimum of its tabs. */
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tab_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(tab_scroll), FALSE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(tab_scroll), 1);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(tab_scroll), FALSE);
   gtk_widget_set_size_request(tab_scroll, -1, 32);
   gtk_widget_set_hexpand(tab_scroll, TRUE);
   gtk_container_add(GTK_CONTAINER(tab_scroll), flow);
   gtk_widget_set_size_request(flow, 1, -1);
   g_object_set_data(G_OBJECT(tab_scroll), "rr-tab-flow", flow);
   g_object_set_data(G_OBJECT(notebook), "rr-tab-flow", flow);
   /* The final parent of each strip supplies its *own* width for wrapping,
    * never the notebook page or workspace height. */
   g_object_set_data(G_OBJECT(tab_scroll), "rr-tab-reserved-width", GINT_TO_POINTER(0));
   if (position == GTK_POS_TOP)
      g_signal_connect(tab_scroll, "size-allocate",
                       G_CALLBACK(tabs_viewport_allocate), tab_scroll);
   gtk_flow_box_set_sort_func(GTK_FLOW_BOX(flow), tabs_compare, notebook, NULL);
   gtk_drag_dest_set(flow, GTK_DEST_DEFAULT_ALL, &tab_target, 1, GDK_ACTION_MOVE);
   g_signal_connect_object(flow, "drag-data-received", G_CALLBACK(tab_drag_received), notebook, 0);
   gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
   gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 1);
   gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 1000);
   gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), FALSE);
   gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 0);
   gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 0);
   gtk_widget_set_valign(flow, GTK_ALIGN_START);
   /* FlowBox must wrap against the viewport, not its unconstrained requisition. */
   gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(flow), FALSE);
   gtk_notebook_set_show_tabs(notebook, FALSE);

   if (position == GTK_POS_TOP) {
      gtk_box_pack_start(GTK_BOX(box), tab_scroll, FALSE, FALSE, 0);
   }
   /* The tab strip must use the actual window width, never the natural width of a particularly wide notebook page. Only the page area gets a constrained
    * viewport; tab buttons continue to wrap normally. */
   GtkWidget *page_viewport = gtk_scrolled_window_new(NULL, NULL);
   /* The active notebook page must not impose a desktop-window minimum. */
   /* With NEVER, an oversized notebook child gets clipped below the top
    * dock and the chat message entry becomes unreachable. */
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page_viewport),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(page_viewport), 1);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(page_viewport), FALSE);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(page_viewport), FALSE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(page_viewport), 1);
   gtk_widget_set_hexpand(page_viewport, TRUE);
   gtk_widget_set_halign(page_viewport, GTK_ALIGN_FILL);
   gtk_widget_set_vexpand(page_viewport, TRUE);
   gtk_widget_set_valign(page_viewport, GTK_ALIGN_FILL);
   g_object_set_data(G_OBJECT(notebook), "rr-chat-page-viewport", page_viewport);
   g_signal_connect(page_viewport, "size-allocate",
                    G_CALLBACK(tabs_chat_viewport_allocate), notebook);
   /* Never offer horizontal panning of the entire notebook. Oversized leaf pages must manage their own width and scrolling. */
   g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(page_viewport)), "value-changed", G_CALLBACK(tabs_keep_page_left), NULL);
   g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page_viewport)),
                    "changed", G_CALLBACK(tabs_keep_chat_composer_visible), notebook);
   g_signal_connect(notebook, "switch-page",
                    G_CALLBACK(tabs_chat_page_selected), page_viewport);
   g_signal_connect(notebook, "page-added",
                    G_CALLBACK(tabs_chat_page_added), NULL);
   for (gint i = 0; i < gtk_notebook_get_n_pages(notebook); i++)
      tabs_chat_page_added(notebook,
                          gtk_notebook_get_nth_page(notebook, i), (guint)i, NULL);
   /* GtkNotebook's preferred width is the largest request of *all* pages, including inactive resource views. Prevent that requisition from setting a large
    * minimum for the room/chat layout. */
   gtk_widget_set_size_request(GTK_WIDGET(notebook), 1, -1);
   gtk_widget_set_hexpand(GTK_WIDGET(notebook), TRUE);
   gtk_widget_set_halign(GTK_WIDGET(notebook), GTK_ALIGN_FILL);
   g_signal_connect(notebook, "size-allocate", G_CALLBACK(tabs_page_width_diagnostic), page_viewport);
   gtk_container_add(GTK_CONTAINER(page_viewport), GTK_WIDGET(notebook));
   gtk_box_pack_start(GTK_BOX(box), page_viewport, TRUE, TRUE, 0);

   /* Keep clock outside the scrollable/wrapping flow. Its own fixed column
    * is unaffected by tab count or page width, and its vertical center tracks
    * the growing height of the bottom strip. */
   GtkWidget *bottom_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
   gtk_widget_set_hexpand(bottom_bar, TRUE);
   GtkWidget *clock_cell = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   gtk_widget_set_size_request(clock_cell, 140, -1);
   gtk_widget_set_valign(clock_cell, GTK_ALIGN_FILL);
   GtkWidget *clock = gtk_clock_status_new();
   if (clock) {
      /* Accommodate older toolbar construction that may have already
       * packed the clock: reparent it rather than duplicating timers. */
      GtkWidget *old_parent = gtk_widget_get_parent(clock);
      if (old_parent) {
         g_object_ref(clock);
         gtk_container_remove(GTK_CONTAINER(old_parent), clock);
      }
      gtk_widget_set_halign(clock, GTK_ALIGN_CENTER);
      gtk_widget_set_valign(clock, GTK_ALIGN_CENTER);
      gtk_widget_set_vexpand(clock, TRUE);
      gtk_box_pack_start(GTK_BOX(clock_cell), clock, TRUE, TRUE, 0);
      if (old_parent)
         g_object_unref(clock);
   }
   if (position == GTK_POS_BOTTOM) {
      gtk_box_pack_start(GTK_BOX(bottom_bar), tab_scroll, TRUE, TRUE, 0);
      g_signal_connect(bottom_bar, "size-allocate",
                       G_CALLBACK(tabs_viewport_allocate), tab_scroll);
   }
   gtk_box_pack_end(GTK_BOX(bottom_bar), clock_cell, FALSE, FALSE, 0);
   g_object_set_data(G_OBJECT(notebook), "rr-bottom-clock-cell", clock_cell);
   /* The bottom status bar is a sibling of the dock workspace, not part of
    * the dockable notebook. The main window packs it below the workspace. */
   gtk_widget_set_vexpand(bottom_bar, FALSE);
   g_object_set_data(G_OBJECT(notebook), "rr-bottom-tab-bar", bottom_bar);
   g_signal_connect_object(notebook, "page-added", G_CALLBACK(tabs_rebuild), flow, 0);
   g_signal_connect_object(notebook, "page-removed", G_CALLBACK(tabs_rebuild), flow, 0);
   g_signal_connect_object(notebook, "page-reordered", G_CALLBACK(tabs_reordered), flow, 0);
   g_signal_connect_object(notebook, "switch-page", G_CALLBACK(tabs_selected), flow, G_CONNECT_AFTER);
   tabs_rebuild(notebook, NULL, 0, flow);

   return box;
}

/* Numeric shortcuts and relative navigation only traverse visible tabs. Hidden Admin/Config pages remain selectable by the toolbar or by name. */
gboolean gtk_tabs_select(GtkNotebook *notebook, int number) {
   if (!notebook || number < 1) {
      return FALSE;
   }

   for (int i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
      GtkWidget *page = gtk_notebook_get_nth_page(notebook, i);

      if (g_object_get_data(G_OBJECT(page), "rr-tab-hidden")) {
         continue;
      }

      if (--number == 0) {
         gtk_notebook_set_current_page(notebook, i);

         return TRUE;
      }
   }

   return FALSE;
}

gboolean gtk_tabs_step(GtkNotebook *notebook, int direction) {
   if (!notebook) {
      return FALSE;
   }
   GArray *visible = g_array_new(FALSE, FALSE, sizeof(int));
   int current = gtk_notebook_get_current_page(notebook), selected = -1;

   for (int i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
      GtkWidget *page = gtk_notebook_get_nth_page(notebook, i);

      if (g_object_get_data(G_OBJECT(page), "rr-tab-hidden")) {
         continue;
      }

      if (i == current) {
         selected = (int)visible->len;
      }
      g_array_append_val(visible, i);
   }

   if (!visible->len) {
      g_array_free(visible, TRUE);

      return FALSE;
   }
   int target = selected < 0 ? (direction < 0 ? (int)visible->len - 1 : 0) : (selected + (direction < 0 ? (int)visible->len - 1 : 1)) % (int)visible->len;
   gtk_notebook_set_current_page(notebook, g_array_index(visible, int, target));
   g_array_free(visible, TRUE);

   return TRUE;
}

/* A minimized floating panel is a restore action at the end of the tab strip, not a notebook page (so it never steals a chat tab/shortcut). */
GtkWidget *gtk_tabs_panel_restore_add(GtkNotebook *notebook, const char *title, GCallback callback, gpointer user_data) {
   GtkWidget *flow = g_object_get_data(G_OBJECT(notebook), "rr-floating-tab-strip");

   if (!GTK_IS_FLOW_BOX(flow)) {
      return NULL;
   }
   /* Make the entire minimized tab a single restore button. A decorative icon stays visible, but the title and the whitespace are equally clickable and
    * keyboard-activatable. Avoid nested GTK buttons. */
   GtkWidget *tab = gtk_button_new();
   GtkWidget *contents = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
   GtkWidget *label = gtk_label_new(title);
   /* Keep minimized tabs compact while retaining the complete title on hover. */
   gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
   gtk_label_set_max_width_chars(GTK_LABEL(label), 24);
   gtk_widget_set_size_request(label, -1, -1);
   GtkWidget *icon = rr_icon_new("fullscreen");
   gtk_button_set_relief(GTK_BUTTON(tab), GTK_RELIEF_NONE);
   gtk_style_context_add_class(gtk_widget_get_style_context(tab), "tab");
   char *tip = g_strdup_printf("Restore %s", title && *title ? title : "floating panel");
   gtk_widget_set_tooltip_text(tab, tip);
   g_free(tip);
   gtk_box_pack_start(GTK_BOX(contents), label, FALSE, FALSE, 4);
   gtk_box_pack_end(GTK_BOX(contents), icon, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(tab), contents);
   g_object_set_data(G_OBJECT(tab), "rr-panel-restore", GINT_TO_POINTER(1));
   gtk_container_add(GTK_CONTAINER(flow), tab);
   g_signal_connect(tab, "clicked", callback, user_data);
   gtk_widget_show_all(tab);
   gtk_flow_box_invalidate_sort(GTK_FLOW_BOX(flow));

   return gtk_widget_get_parent(tab);
}

void gtk_tabs_panel_restore_remove(GtkWidget *tab) {
   if (GTK_IS_WIDGET(tab)) {
      gtk_widget_destroy(tab);
   }
}
