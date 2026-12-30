// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <assert.h>
#include <string.h>
#include <math.h>
#ifdef HAVE_XTEST
#include <gdk/gdkx.h>
#include <X11/extensions/XTest.h>
#endif
#include <rrclient/gtk/gtk.tabs.c>
#include <rrclient/gtk/gtk.chat-layout.h>
#include <rrclient/gtk/gtk.tabs.menu.c>

/* Tabs own clock placement, not the modem time correction runtime. */
GtkWidget *gtk_clock_status_new(void) {
   return gtk_label_new("LOCAL 00:00:00\nUTC 00:00:00");
}

static void settle(void) {
   for (int i = 0; i < 30; i++) {
      while (gtk_events_pending()) {
         gtk_main_iteration();
      }
      g_usleep(10000);
   }
}

static GtkWidget *button_at(GtkWidget *flow, int index) {
   return gtk_bin_get_child(GTK_BIN(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), index)));
}

#ifdef HAVE_XTEST
static void drag_tab(GtkWidget *source, GtkWidget *target) {
   GtkWidget *window = gtk_widget_get_toplevel(source);
   Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(window));
   int root_x, root_y, from_x, from_y, to_x, to_y;
   gdk_window_get_origin(gtk_widget_get_window(window), &root_x, &root_y);
   gtk_widget_translate_coordinates(source, window, gtk_widget_get_allocated_width(source) / 2, gtk_widget_get_allocated_height(source) / 2, &from_x, &from_y);
   gtk_widget_translate_coordinates(target, window, gtk_widget_get_allocated_width(target) * 3 / 4, gtk_widget_get_allocated_height(target) / 2, &to_x, &to_y);
   XTestFakeMotionEvent(display, -1, root_x + from_x, root_y + from_y, 0);
   XTestFakeButtonEvent(display, 1, True, 0);
   XFlush(display);
   settle();

   for (int step = 1; step <= 8; step++) {
      XTestFakeMotionEvent(display, -1, root_x + from_x + (to_x - from_x) * step / 8, root_y + from_y + (to_y - from_y) * step / 8, 0);
      XFlush(display);
      settle();
   }

   XTestFakeButtonEvent(display, 1, False, 0);
   XFlush(display);
   settle();
}

#endif

/* The MAIN allocation is authoritative at every window width. Even when a
 * different notebook page has a huge requisition and text reflows in the
 * transcript, Entry/Send must stay inside the visible MAIN viewport. */
static void test_chat_half_width_composer(void) {
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *top_dock = gtk_label_new("Top dock");
   gtk_widget_set_size_request(top_dock, 1, 165);
   gtk_box_pack_start(GTK_BOX(root), top_dock, FALSE, FALSE, 0);

   GtkWidget *book = rr_adaptive_notebook_new();
   GtkWidget *tabs = gtk_wrapping_tabs_new(GTK_NOTEBOOK(book), GTK_POS_BOTTOM);
   gtk_box_pack_start(GTK_BOX(root), tabs, TRUE, TRUE, 0);
   GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *chat = rr_bounded_chat_box_new();
   GtkWidget *transcript = gtk_scrolled_window_new(NULL, NULL);
   GtkWidget *view = gtk_text_view_new();
   gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
   GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
   GString *lines = g_string_new(NULL);
   for (guint i = 0; i < 90; ++i)
      g_string_append_printf(lines, "This receiver message should reflow when narrow: %u abcdefghijklmnopqrstuvwxyz\n", i);
   gtk_text_buffer_set_text(buffer, lines->str, -1);
   g_string_free(lines, TRUE);
   gtk_container_add(GTK_CONTAINER(transcript), view);
   gtk_widget_set_size_request(transcript, 1, 1);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(transcript),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
   g_object_set_data(G_OBJECT(chat), "rr-chat-transcript", transcript);
   gtk_box_pack_start(GTK_BOX(chat), transcript, TRUE, TRUE, 0);

   GtkWidget *composer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   GtkWidget *entry = gtk_entry_new();
   GtkWidget *send = gtk_button_new_with_label("Send");
   gtk_box_pack_start(GTK_BOX(composer), entry, TRUE, TRUE, 0);
   gtk_box_pack_end(GTK_BOX(composer), send, FALSE, FALSE, 0);
   gtk_box_pack_end(GTK_BOX(chat), composer, FALSE, FALSE, 0);
   g_object_set_data(G_OBJECT(chat), "rr-chat-composer", composer);
   g_object_set_data(G_OBJECT(page), "rr-chat-box", chat);
   gtk_box_pack_start(GTK_BOX(page), chat, TRUE, TRUE, 0);
   gtk_notebook_append_page(GTK_NOTEBOOK(book), page, gtk_label_new("Room"));

   GtkWidget *inactive = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *huge = gtk_label_new("Large inactive Routing page");
   gtk_widget_set_size_request(huge, 950, 1050);
   gtk_box_pack_start(GTK_BOX(inactive), huge, TRUE, TRUE, 0);
   gtk_notebook_append_page(GTK_NOTEBOOK(book), inactive, gtk_label_new("Routing"));
   gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 0);
   /* Mirror the actual outer zoom scroller and fixed window chrome;
    * testing a bare GtkNotebook missed the windowed-only clipping case. */
   GtkWidget *main_scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(main_scroll),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(main_scroll), 1);
   gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(main_scroll), 1);
   gtk_container_add(GTK_CONTAINER(main_scroll), root);
   gtk_container_add(GTK_CONTAINER(window), main_scroll);
   gtk_window_set_default_size(GTK_WINDOW(window), 1000, 650);
   gtk_widget_show_all(window);

   const gint widths[] = {1000, 540, 380, 480, 1000};
   for (guint i = 0; i < G_N_ELEMENTS(widths); i++) {
      gtk_window_resize(GTK_WINDOW(window), widths[i], 650);
      settle();
      GtkWidget *viewport = g_object_get_data(G_OBJECT(book), "rr-chat-page-viewport");
      GtkPolicyType hpolicy, vpolicy;
      gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(viewport),
                                      &hpolicy, &vpolicy);
      assert(vpolicy == GTK_POLICY_NEVER);
      /* The notebook must fit the visible viewport itself; otherwise the
       * transcript scrollbar stops one composer-row above the final line. */
      assert(gtk_widget_get_allocated_height(book) <=
             gtk_widget_get_allocated_height(viewport) + 2);
      GtkAdjustment *outer_adj = gtk_scrolled_window_get_vadjustment(
                                      GTK_SCROLLED_WINDOW(viewport));
      assert(gtk_widget_get_allocated_height(book) <=
             MAX(1., gtk_adjustment_get_page_size(outer_adj)) + 2.);
      assert(gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(
             GTK_SCROLLED_WINDOW(viewport))) == 0.);
      gint x = 0, y = 0;
      assert(gtk_widget_translate_coordinates(composer, viewport, 0, 0, &x, &y));
      gint bottom = y + gtk_widget_get_allocated_height(composer);
      gint limit = gtk_widget_get_allocated_height(viewport);
      if (y < 0 || bottom > limit)
         g_printerr("chat composer clipped: width=%d viewport=%d top=%d bottom=%d\n",
                    widths[i], limit, y, bottom);
      assert(y >= 0 && bottom <= limit);

      /* The transcript must scroll to its actual final line after every
       * width-dependent reflow. A second manual child allocation used to
       * leave GtkTextView's scroll page size larger than its visible area. */
      GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(
                               GTK_SCROLLED_WINDOW(transcript));
      gtk_adjustment_set_value(vadj, gtk_adjustment_get_lower(vadj));
      settle();
      double max_scroll = MAX(gtk_adjustment_get_lower(vadj),
           gtk_adjustment_get_upper(vadj) - gtk_adjustment_get_page_size(vadj));
      assert(max_scroll > gtk_adjustment_get_lower(vadj) + 1.);
      gtk_adjustment_set_value(vadj, max_scroll);
      settle();
      GtkTextIter last;
      GdkRectangle last_rect, visible_rect;
      gtk_text_buffer_get_end_iter(buffer, &last);
      gtk_text_view_get_iter_location(GTK_TEXT_VIEW(view), &last, &last_rect);
      gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(view), &visible_rect);
      if (last_rect.y + last_rect.height > visible_rect.y + visible_rect.height + 3)
         g_printerr("chat scroll stopped short: width=%d upper=%.1f page=%.1f "
                    "value=%.1f end=%d visible_end=%d\\n", widths[i],
                    gtk_adjustment_get_upper(vadj),
                    gtk_adjustment_get_page_size(vadj),
                    gtk_adjustment_get_value(vadj),
                    last_rect.y + last_rect.height,
                    visible_rect.y + visible_rect.height);
      assert(last_rect.y + last_rect.height <=
             visible_rect.y + visible_rect.height + 3);
   }
   /* Non-chat tools still need the outer page's scroll fallback. */
   gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 1);
   settle();
   GtkWidget *outer = g_object_get_data(G_OBJECT(book),
                                          "rr-chat-page-viewport");
   GtkPolicyType hp, vp;
   gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(outer), &hp, &vp);
   assert(vp == GTK_POLICY_AUTOMATIC);
   gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 0);
   settle();
   gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(outer), &hp, &vp);
   assert(vp == GTK_POLICY_NEVER);

   gtk_widget_destroy(window);
   settle();
}

static double channel_luminance(unsigned value) {
   double s = value / 255.0;

   return s <= 0.04045 ? s / 12.92 : pow((s + 0.055) / 1.055, 2.4);
}

static void test_colors(GtkNotebook *notebook) {
   const char *names[] = {"libera", "localirc", "localhost", "server1", "server2", "server3", "server4"};

   for (unsigned i = 0; i < G_N_ELEMENTS(names); i++) {
      const tab_color_t *color = tab_server_color(notebook, names[i]);
      assert(color == tab_server_color(notebook, names[i]));
      double luminance = .2126 * channel_luminance(color->r) + .7152 * channel_luminance(color->g) + .0722 * channel_luminance(color->b);
      double contrast = color->light ? (luminance + .05) / .05 : 1.05 / (luminance + .05);
      assert(contrast >= 4.5);

      for (unsigned j = 0; j < i; j++) {
         const tab_color_t *other = tab_server_color(notebook, names[j]);
         int dr = (int)color->r - (int)other->r, dg = (int)color->g - (int)other->g, db = (int)color->b - (int)other->b;
         assert(dr * dr + dg * dg + db * db >= 48 * 48);
      }
   }
}

int main(int argc, char **argv) {
   gtk_init(&argc, &argv);
   /* Retire the synthetic nested viewport from the old composer layout.
    * Retain wrapping, ordering, contrast and navigation regressions. */

   for (int top = 0; top < 2; top++) {
      GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
      GtkNotebook *notebook = GTK_NOTEBOOK(gtk_notebook_new());
      test_colors(notebook);
      GtkWidget *box = gtk_wrapping_tabs_new(notebook, top ? GTK_POS_TOP : GTK_POS_BOTTOM);
      GList *children = gtk_container_get_children(GTK_CONTAINER(box));
      GtkWidget *flow = g_object_get_data(G_OBJECT(notebook), "rr-tab-flow");
      assert(GTK_IS_FLOW_BOX(flow));
      /* The page viewport must never clip a chat composer below the dock;
       * horizontal policy remains independently constrained. */
      GtkWidget *tab_strip = g_object_get_data(G_OBJECT(notebook), "rr-tab-strip-widget");
      GtkWidget *page_viewport = NULL;
      for (GList *it = children; it; it = it->next)
         if (GTK_IS_SCROLLED_WINDOW(it->data) && it->data != tab_strip)
            page_viewport = it->data;
      assert(GTK_IS_SCROLLED_WINDOW(page_viewport));
      GtkPolicyType horizontal, vertical;
      gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(page_viewport), &horizontal, &vertical);
      assert(horizontal == GTK_POLICY_AUTOMATIC && vertical == GTK_POLICY_AUTOMATIC);
      g_list_free(children);
      /* Match the real window's zoom viewport, including auto scrollbars. */
      GtkWidget *viewport = gtk_scrolled_window_new(NULL, NULL);
      gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(viewport), 320);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewport), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
      gtk_container_add(GTK_CONTAINER(viewport), box);
      gtk_container_add(GTK_CONTAINER(window), viewport);
      gtk_window_set_default_size(GTK_WINDOW(window), 380, 350);

      for (int i = 0; i < 12; i++) {
         char title[32];
         g_snprintf(title, sizeof(title), "(%d) Receiver", i + 1);
         GtkWidget *page = gtk_label_new("content");
         g_object_set_data_full(G_OBJECT(page), "rr-server-name", g_strdup(i % 2 ? "libera" : "localirc"), g_free);
         gtk_notebook_append_page(notebook, page, gtk_label_new(title));
      }

      gtk_widget_show_all(window);
      settle();
      GtkStyleContext *style = gtk_widget_get_style_context(button_at(flow, 0));
      GdkRGBA foreground, *background = NULL;
      gtk_style_context_get_color(style, gtk_style_context_get_state(style), &foreground);
      gtk_style_context_get(style, gtk_style_context_get_state(style), "background-color", &background, NULL);
      const tab_color_t *applied = tab_server_color(notebook, "localirc");
      assert(background && fabs(background->red * 255 - applied->r) < 1);
      assert(fabs(background->green * 255 - applied->g) < 1 && fabs(background->blue * 255 - applied->b) < 1);
      assert(foreground.red == (applied->light ? 0 : 1));
      gdk_rgba_free(background);
      /* &localsdr has no server palette metadata. Its selected state
       * must be reflected by the same tab toggle mechanism. */
      GtkWidget *local_page=gtk_label_new("Local SDR content");
      gtk_notebook_append_page(notebook,local_page,gtk_label_new("&localsdr"));
      settle();
      gtk_notebook_set_current_page(notebook,12);
      settle();
      GtkWidget *local_button=NULL;
      GList *tab_children=gtk_container_get_children(GTK_CONTAINER(flow));
      for(GList *it=tab_children;it;it=it->next) {
         GtkWidget *candidate=gtk_bin_get_child(GTK_BIN(it->data));
         if(g_object_get_data(G_OBJECT(candidate),"rr-tab-page")==local_page)
            local_button=candidate;
      }
      g_list_free(tab_children);
      assert(GTK_IS_TOGGLE_BUTTON(local_button));
      assert(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(local_button)));
      assert(gtk_style_context_has_class(gtk_widget_get_style_context(local_button),"tab"));
      gtk_notebook_set_current_page(notebook,0);
      settle();
      assert(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(local_button)));
      int narrow_height = gtk_widget_get_allocated_height(flow);
      GtkAllocation first, last;
      gtk_widget_get_allocation(GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 0)), &first);
      gtk_widget_get_allocation(GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 11)), &last);
      assert(last.y > first.y); /* actual multi-row layout */
#ifdef HAVE_XTEST
      GtkWidget *dragged_page = gtk_notebook_get_nth_page(notebook, 0);
      drag_tab(button_at(flow, 0), button_at(flow, 7));
      assert(gtk_notebook_get_nth_page(notebook, 7) == dragged_page);
      assert(gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook)) == dragged_page);
#endif
      gtk_window_resize(GTK_WINDOW(window), 1000, 350);
      settle();
      assert(gtk_widget_get_allocated_height(flow) < narrow_height);
      gtk_button_clicked(GTK_BUTTON(button_at(flow, 8)));
      assert(gtk_notebook_get_current_page(notebook) == 8);
      gtk_button_clicked(GTK_BUTTON(button_at(flow, 8)));
      assert(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button_at(flow, 8))));
      gtk_notebook_set_current_page(notebook, 2);
      assert(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button_at(flow, 2))));
      assert(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button_at(flow, 8))));
      GtkWidget *page = gtk_notebook_get_nth_page(notebook, 2);
      gtk_label_set_markup(GTK_LABEL(gtk_notebook_get_tab_label(notebook, page)), "<b>Unread</b>");
      GtkWidget *label = g_object_get_data(G_OBJECT(button_at(flow, 2)), "rr-tab-title");
      assert(!strcmp(gtk_label_get_text(GTK_LABEL(label)), "unread")); /* Compact tab labels intentionally lowercase titles. */
      assert(gtk_label_get_use_markup(GTK_LABEL(label)));
      /* Drop a tab across rows, before then after other tabs. The drag source widget survives reordering, and every selector uses the visible order. */
      GtkWidget *drag_button = button_at(flow, 2);
      GtkWidget *last_page = gtk_notebook_get_nth_page(notebook, 11);
      assert(tab_move(notebook, page, last_page, TRUE));
      assert(button_at(flow, 11) == drag_button);
      assert(gtk_notebook_get_nth_page(notebook, 11) == page);
      assert(gtk_tabs_select(notebook, 12)); /* /win 12 */
      assert(gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook)) == page);
      assert(gtk_tabs_step(notebook, 1)); /* Alt-Right wraps */
      assert(gtk_notebook_get_current_page(notebook) == 0);
      assert(gtk_tabs_step(notebook, -1)); /* Alt-Left wraps */
      assert(gtk_notebook_get_current_page(notebook) == 11);
      assert(tab_move(notebook, page, gtk_notebook_get_nth_page(notebook, 0), FALSE));
      assert(button_at(flow, 0) == drag_button);
      assert(gtk_tabs_select(notebook, 1)); /* Alt-1 /win 1 */
      assert(gtk_notebook_get_nth_page(notebook, 0) == page);
      GtkLabel *number_label = g_object_get_data(G_OBJECT(drag_button), "rr-tab-number");
      assert(!strcmp(gtk_label_get_text(number_label), "(1)"));
      number_label = g_object_get_data(G_OBJECT(button_at(flow, 9)), "rr-tab-number");
      assert(!strcmp(gtk_label_get_text(number_label), "(0)"));
      assert(gtk_tabs_select(notebook, 10)); /* Alt-0 */
      assert(gtk_notebook_get_current_page(notebook) == 9);
      assert(!gtk_tabs_select(notebook, 0) && !gtk_tabs_select(notebook, 13));
      gtk_button_clicked(GTK_BUTTON(button_at(flow, 0)));
      assert(gtk_notebook_get_current_page(notebook) == 0);
      gtk_notebook_remove_page(notebook, 0);
      number_label = g_object_get_data(G_OBJECT(button_at(flow, 0)), "rr-tab-number");
      assert(!strcmp(gtk_label_get_text(number_label), "(1)"));
      assert(!gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 11));
      gtk_widget_destroy(window);
      settle();
   }

   GtkNotebook *side = GTK_NOTEBOOK(gtk_notebook_new());
   g_object_ref_sink(side);
   assert(gtk_wrapping_tabs_new(side, GTK_POS_LEFT) == GTK_WIDGET(side));
   assert(gtk_notebook_get_show_tabs(side));
   gtk_widget_destroy(GTK_WIDGET(side));
   g_object_unref(side);
   g_print("PASS: multi-row tab dragging, numbering, navigation, labels and removal\n");

   return 0;
}
