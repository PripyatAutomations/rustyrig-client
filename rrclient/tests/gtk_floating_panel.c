// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include "../gtk/gtk.floating-panel.c"
#include "../gtk/gtk.mdi-dialog.h"

static unsigned property_calls;
static unsigned graph_calls;
static void test_graph_focus(const char *identity,gpointer unused) {
   (void)unused;
   g_assert_cmpstr(identity,==,"control.fixture");
   graph_calls++;
}
static void test_properties(GtkWidget *widget, gpointer user) {
   (void)user;
   g_assert_true(gtk_widget_get_mapped(widget));
   g_assert_null(gtk_grab_get_current());
   property_calls++;
}
static gboolean hide_mdi_overlay(gpointer data) {
   GtkWidget *overlay = GTK_WIDGET(data);
   GtkWidget *shade = gtk_grab_get_current();
   g_assert_nonnull(shade);
   g_assert_nonnull(g_object_get_data(G_OBJECT(shade), "rr-mdi-dialog-shade"));
   panel_raise(floating_panels->data);
   GList *children = gtk_container_get_children(GTK_CONTAINER(overlay));
   g_assert_true(g_list_last(children)->data == shade);
   g_list_free(children);
   gtk_widget_hide(overlay);
   return G_SOURCE_REMOVE;
}

typedef struct {
   GtkWidget *dialog;
   gboolean overflow;
} mdi_fit_test_t;
static gboolean check_mdi_fit(gpointer user) {
   mdi_fit_test_t *test = user;
   GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(test->dialog));
   GtkWidget *scroll = gtk_widget_get_ancestor(content, GTK_TYPE_SCROLLED_WINDOW);
   g_assert_nonnull(scroll);
   GtkPolicyType horizontal, vertical;
   gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(scroll), &horizontal, &vertical);
   g_assert_cmpint(horizontal, ==, test->overflow ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER);
   g_assert_cmpint(vertical, ==, test->overflow ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER);
   gtk_dialog_response(GTK_DIALOG(test->dialog), GTK_RESPONSE_CLOSE);
   return G_SOURCE_REMOVE;
}

GtkWidget *gtk_tabs_panel_restore_add(GtkNotebook *notebook, const char *title, GCallback callback, gpointer user_data) {
   (void)notebook;
   (void)title;
   (void)callback;
   (void)user_data;

   return NULL;
}

void gtk_tabs_panel_restore_remove(GtkWidget *tab) {
   (void)tab;
}

static void drain_events(void) {
   /* GTK3 schedules size allocation on its next frame clock tick.
    * Draining only already-queued events can inspect the previous size. */
   const gint64 deadline = g_get_monotonic_time() + 50000;
   do {
      while (gtk_events_pending()) {
         gtk_main_iteration();
      }
      g_usleep(1000);
   } while (g_get_monotonic_time() < deadline);
}

int main(int argc, char **argv) {
   gtk_init(&argc, &argv);
   /* Expanded top/bottom docks may never consume the composer area.
    * Short windows cap the reservation at the available viewport. */
   g_assert_cmpint(workspace_center_min_height(NULL, 0, 800), ==, 200);
   g_assert_cmpint(workspace_center_min_height(NULL, 90, 800), ==, 200);
   g_assert_cmpint(workspace_center_min_height(NULL, 230, 800), ==, 248);
   g_assert_cmpint(workspace_center_min_height(NULL, 0, 160), ==, 160);
   GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   GtkWidget *overlay = gtk_overlay_new();
   GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *upper = gtk_label_new("Toolbar");
   GtkWidget *tabs = gtk_notebook_new();
   GtkWidget *lower = gtk_label_new("Tab strip");
   gtk_widget_set_size_request(upper, -1, 40);
   gtk_widget_set_size_request(lower, -1, 50);
   gtk_window_set_default_size(GTK_WINDOW(window), 1000, 800);
   gtk_box_pack_start(GTK_BOX(content), upper, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(content), tabs, TRUE, TRUE, 0);
   gtk_box_pack_start(GTK_BOX(content), lower, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(overlay), content);
   gtk_container_add(GTK_CONTAINER(window), overlay);
   gtk_widget_show_all(window);
   drain_events();
   rr_floating_panel_set_reserved_widgets(GTK_OVERLAY(overlay), upper, NULL, lower, RR_FLOATING_PANEL_SCROLLBAR_INSET);

   RRFloatPanel *first = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "first", "First panel");
   RRFloatPanel *second = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "second", "Second panel");
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(first)), gtk_label_new("First panel body"), FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(second)), gtk_label_new("Second panel body"), FALSE, FALSE, 0);
   rr_floating_panel_show(first);
   rr_floating_panel_show(second);
   drain_events();

   GtkWidget *first_frame = rr_floating_panel_widget(first);
   GtkWidget *second_frame = rr_floating_panel_widget(second);
   int first_x = gtk_widget_get_margin_start(first_frame);
   int first_y = gtk_widget_get_margin_top(first_frame);
   int second_x = gtk_widget_get_margin_start(second_frame);
   int second_y = gtk_widget_get_margin_top(second_frame);
   int first_width = gtk_widget_get_allocated_width(first_frame);
   int first_height = gtk_widget_get_allocated_height(first_frame);
   int second_width = gtk_widget_get_allocated_width(second_frame);
   int second_height = gtk_widget_get_allocated_height(second_frame);
   g_assert_cmpint(first_width, >, 0);
   g_assert_cmpint(first_height, >, 0);
   g_assert_cmpint(second_width, >, 0);
   g_assert_cmpint(second_height, >, 0);

   /* CV SELECT and every other compact widget retain the shared
    * overflow menu even while their usual panel header is suppressed. */
   GtkWidget *compact_handle=gtk_event_box_new();
   gtk_container_add(GTK_CONTAINER(compact_handle),
                     gtk_label_new("CV SELECT"));
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(second)),
                      compact_handle,FALSE,FALSE,0);
   rr_floating_panel_set_compact(second,compact_handle);
   gtk_widget_show_all(rr_floating_panel_body(second));
   drain_events();
   g_assert_false(gtk_widget_get_visible(second->header));
   g_assert_nonnull(second->compact_menu_button);
   g_assert_true(gtk_widget_get_mapped(second->compact_menu_button));
   g_assert_true(gtk_menu_button_get_popover(
      GTK_MENU_BUTTON(second->compact_menu_button))==second->menu);
   /* A compact widget never exposes the obsolete roll icon. The overflow
    * action changes label with the actual roll state, and rolled widgets
    * expose their header menu so they can be expanded again. */
   g_assert_null(gtk_widget_get_parent(second->roll));
   GtkWidget *roll_action = g_object_get_data(
      G_OBJECT(second->menu), "rr-roll-action");
   g_assert_true(GTK_IS_BUTTON(roll_action));
   g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(roll_action)), ==, "Roll Up");
   panel_menu_action(GTK_BUTTON(roll_action), second);
   drain_events();
   g_assert_true(second->rolled);
   g_assert_true(gtk_widget_get_visible(second->header));
   g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(roll_action)), ==, "Roll Down");
   panel_menu_action(GTK_BUTTON(roll_action), second);
   drain_events();
   g_assert_false(second->rolled);
   g_assert_false(gtk_widget_get_visible(second->header));
   g_assert_true(gtk_widget_get_mapped(second->compact_menu_button));
   rr_floating_panel_set_graph_callback(second,
      test_graph_focus,"control.fixture",NULL);
   g_assert_true(gtk_widget_get_visible(second->menu_show_graph));
   panel_menu_action(GTK_BUTTON(second->menu_show_graph),second);
   g_assert_cmpuint(graph_calls,==,1);

   /* Properties requests must coalesce and run only after dispatch. */
   rr_floating_panel_set_properties_callback(first, test_properties, NULL);
   rr_floating_panel_request_properties(first);
   rr_floating_panel_request_properties(first);
   g_assert_cmpuint(property_calls, ==, 0);
   drain_events();
   g_assert_cmpuint(property_calls, ==, 1);

   /* A hidden editor cannot own a modal dialog or its GTK grab. */
   GtkWidget *plain = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   GtkWidget *editor = gtk_overlay_new();
   g_object_set_data(G_OBJECT(editor), "rr-patchbay-mdi-overlay", GINT_TO_POINTER(1));
   g_object_set_data(G_OBJECT(overlay), "rr-mdi-workspace-overlay", GINT_TO_POINTER(1));
   gtk_notebook_append_page(GTK_NOTEBOOK(tabs), plain, NULL);
   gtk_notebook_append_page(GTK_NOTEBOOK(tabs), editor, NULL);
   gtk_widget_show_all(tabs);
   gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 0);
   drain_events();
   g_assert_true(rr_gtk_mdi_find_overlay(first_frame) == overlay);
   for (unsigned large = 0; large < 2; large++) {
      GtkWidget *form = gtk_dialog_new_with_buttons("Property sizing", GTK_WINDOW(window),
         GTK_DIALOG_MODAL, "Close", GTK_RESPONSE_CLOSE, NULL);
      GtkWidget *body = gtk_label_new("Property value");
      if (large) {
         gtk_widget_set_size_request(body, -1, 1600);
      }
      gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(form))), body);
      mdi_fit_test_t test = {.dialog=form, .overflow=large != 0};
      g_idle_add(check_mdi_fit, &test);
      g_assert_cmpint(rr_gtk_mdi_dialog_run(GTK_DIALOG(form), first_frame), ==, GTK_RESPONSE_CLOSE);
      gtk_widget_destroy(form);
   }
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Test modal", GTK_WINDOW(window),
      GTK_DIALOG_MODAL, "Close", GTK_RESPONSE_CLOSE, NULL);
   g_idle_add(hide_mdi_overlay, overlay);
   g_assert_cmpint(rr_gtk_mdi_dialog_run(GTK_DIALOG(dialog), first_frame), ==, GTK_RESPONSE_CANCEL);
   g_assert_null(gtk_grab_get_current());
   gtk_widget_destroy(dialog);
   gtk_widget_show(overlay);
   gtk_notebook_remove_page(GTK_NOTEBOOK(tabs), 1);
   gtk_notebook_remove_page(GTK_NOTEBOOK(tabs), 0);
   drain_events();

   /* Test the actual drag target without requiring the mouse to enter
    * an often-unreachable narrow dock hit-zone. */
   RRChatDocks geometry_docks = {0};
   geometry_docks.root = overlay;
   int min_x, min_y, max_x, max_y;
   panel_hard_bounds(first, first_width, first_height, &min_x, &min_y, &max_x, &max_y);
   first->start_x = first->start_y = 0;
   first->drag_x = first->drag_y = 0;
   g_assert_cmpint(panel_drag_dock_target(first, &geometry_docks, 150, min_y - DOCK_PUSH_DISTANCE), ==, RR_DOCK_TOP);
   g_assert_cmpint(panel_drag_dock_target(first, &geometry_docks, 150, max_y + DOCK_PUSH_DISTANCE), ==, RR_DOCK_BOTTOM);
   g_assert_cmpint(panel_drag_dock_target(first, &geometry_docks, min_x - DOCK_PUSH_DISTANCE, 180), ==, RR_DOCK_LEFT);
   g_assert_cmpint(panel_drag_dock_target(first, &geometry_docks, max_x + DOCK_PUSH_DISTANCE, 180), ==, RR_DOCK_RIGHT);
   g_assert_cmpint(panel_drag_dock_target(first, &geometry_docks, 150, min_y), ==, -1);

   /* A modal may be hidden without destruction (or closed through its
    * default response path). Neither its input grab nor its full-window
    * scrim may survive, including after a later parent show_all(). */
   RRFloatPanel *modal = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "test-modal", "Modal prompt");
   rr_floating_panel_set_modal(modal, TRUE);
   rr_floating_panel_show(modal);
   drain_events();
   g_assert_true(modal->modal_grabbed);
   g_assert_true(gtk_grab_get_current() == modal->frame);
   g_assert_true(gtk_widget_get_visible(modal->scrim));
   g_assert_true(gtk_widget_get_no_show_all(modal->scrim));
   rr_floating_panel_hide(modal);
   drain_events();
   g_assert_false(modal->modal_grabbed);
   g_assert_null(gtk_grab_get_current());
   g_assert_false(gtk_widget_get_visible(modal->frame));
   g_assert_false(gtk_widget_get_visible(modal->scrim));
   gtk_widget_show_all(overlay);
   drain_events();
   g_assert_false(gtk_widget_get_visible(modal->frame));
   g_assert_false(gtk_widget_get_visible(modal->scrim));
   g_assert_null(gtk_grab_get_current());
   rr_floating_panel_show(modal);
   drain_events();
   g_assert_true(modal->modal_grabbed);
   g_assert_true(gtk_grab_get_current() == modal->frame);
   /* Simulate an external dialog owner bypassing the floating-panel API:
    * the watchdog must clean up a still-visible scrim on the next tick. */
   gtk_widget_hide(modal->frame);
   drain_events();
   rr_floating_panels_repair_modal_input();
   g_assert_false(modal->modal_grabbed);
   g_assert_false(gtk_widget_get_visible(modal->scrim));
   g_assert_null(gtk_grab_get_current());
   rr_floating_panel_show(modal);
   drain_events();
   g_assert_true(modal->modal_grabbed);
   rr_floating_panel_destroy(modal);
   drain_events();
   g_assert_null(gtk_grab_get_current());

   /* Reordering a panel on a captured pointer press must be deferred until
    * event dispatch completes. Repeated presses coalesce and destroying a
    * pending panel must not dereference freed RRFloatPanel state. */
   panel_raise_gesture(NULL, 1, 0., 0., first);
   panel_raise_gesture(NULL, 2, 0., 0., first);
   g_assert_nonnull(g_object_get_data(G_OBJECT(first_frame), "rr-panel-raise-pending"));
   drain_events();
   g_assert_null(g_object_get_data(G_OBJECT(first_frame), "rr-panel-raise-pending"));
   RRFloatPanel *pending = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "pending-raise", "Pending raise");
   rr_floating_panel_show(pending);
   panel_raise_gesture(NULL, 1, 0., 0., pending);
   rr_floating_panel_destroy(pending);
   drain_events();

   int upper_y = 0, upper_height = gtk_widget_get_allocated_height(upper);
   int lower_y = 0;
   g_assert_true(gtk_widget_translate_coordinates(upper, overlay, 0, 0, NULL, &upper_y));
   g_assert_true(gtk_widget_translate_coordinates(lower, overlay, 0, 0, NULL, &lower_y));
   int overlay_width = gtk_widget_get_allocated_width(overlay);
   int overlay_height = gtk_widget_get_allocated_height(overlay);
   g_assert_cmpint(first_y, >=, upper_y + upper_height + PANEL_GAP);
   g_assert_cmpint(second_y, >=, upper_y + upper_height + PANEL_GAP);
   g_assert_cmpint(first_x + first_width, <=, overlay_width - RR_FLOATING_PANEL_SCROLLBAR_INSET - PANEL_GAP);
   g_assert_cmpint(second_x + second_width, <=, overlay_width - RR_FLOATING_PANEL_SCROLLBAR_INSET - PANEL_GAP);
   g_assert_cmpint(first_y + first_height, <=, lower_y - PANEL_GAP);
   g_assert_cmpint(second_y + second_height, <=, lower_y - PANEL_GAP);
   g_assert_cmpint(overlay_height, >, lower_y);
   g_assert_true(first_x + first_width <= second_x || second_x + second_width <= first_x || first_y + first_height <= second_y ||
                 second_y + second_height <= first_y);

   /* Resizing snaps to a neighboring edge when their projections overlap,
    * and Shift disables the magnetic guide. */
   first->snapped_x = FALSE;
   first->snap_disabled = FALSE;
   gint neighbor_edge = gtk_widget_get_margin_start(second_frame);
   gint neighbor_top = gtk_widget_get_margin_top(second_frame);
   g_assert_cmpint(panel_resize_snap(first, overlay, neighbor_edge + 5, neighbor_top, second_height, TRUE, overlay_width), ==, neighbor_edge);
   first->snap_disabled = TRUE;
   g_assert_cmpint(panel_resize_snap(first, overlay, neighbor_edge + 5, neighbor_top, second_height, TRUE, overlay_width), ==, neighbor_edge + 5);
   first->snap_disabled = FALSE;
   first->snapped_x = FALSE;

   /* Channel Memories regression: a scrolled content panel must map its
    * original contents after roll-up, tab switches and roll-down. Raising
    * is deferred to avoid reordering the GTK overlay during click dispatch. */
   GtkWidget *memory_view=gtk_tree_view_new();
   GtkListStore *memory_store=gtk_list_store_new(1,G_TYPE_STRING);
   GtkTreeIter memory_row;
   gtk_list_store_append(memory_store,&memory_row);
   gtk_list_store_set(memory_store,&memory_row,0,"Saved channel",-1);
   gtk_tree_view_set_model(GTK_TREE_VIEW(memory_view),GTK_TREE_MODEL(memory_store));
   g_object_unref(memory_store);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(first)),
                      memory_view,TRUE,TRUE,0);
   gtk_widget_show_all(rr_floating_panel_body(first));
   drain_events();
   panel_roll(NULL,first);
   g_assert_true(first->rolled);
   g_assert_false(gtk_widget_get_visible(first->content_scroller));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB,TRUE);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB,FALSE);
   panel_roll(NULL,first);
   drain_events();
   g_assert_false(first->rolled);
   g_assert_true(gtk_widget_get_visible(first->content_scroller));
   g_assert_true(gtk_widget_get_mapped(memory_view));
   g_assert_cmpint(gtk_tree_model_iter_n_children(
      gtk_tree_view_get_model(GTK_TREE_VIEW(memory_view)),NULL),==,1);
   g_assert_cmpint(gtk_widget_get_allocated_height(first->content_scroller),>,1);

   /* Reproducer for Channel Memories: persisted roll-up BEFORE first
    * presentation means the GtkScrolledWindow has NEVER had an expanded
    * allocation. Unroll must allocate the tree and display its rows. */
   RRFloatPanel *initial_rolled=rr_floating_panel_new(
       GTK_OVERLAY(overlay),GTK_NOTEBOOK(tabs),
       "test-first-rolled-memory","First rolled channel memories");
   GtkWidget *saved_rows=gtk_tree_view_new();
   GtkListStore *saved_store=gtk_list_store_new(1,G_TYPE_STRING);
   GtkTreeIter saved_iter;
   gtk_list_store_append(saved_store,&saved_iter);
   gtk_list_store_set(saved_store,&saved_iter,0,"Remembered channel",-1);
   gtk_tree_view_set_model(GTK_TREE_VIEW(saved_rows),GTK_TREE_MODEL(saved_store));
   g_object_unref(saved_store);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(initial_rolled)),
                      saved_rows,TRUE,TRUE,0);
   initial_rolled->rolled=TRUE; /* restore-before-first-show path */
   rr_floating_panel_set_dimensions(initial_rolled,360,260);
   rr_floating_panel_show(initial_rolled);
   drain_events();
   g_assert_true(initial_rolled->rolled);
   g_assert_false(gtk_widget_get_visible(initial_rolled->content_scroller));
   panel_roll(NULL,initial_rolled);
   drain_events();
   g_assert_false(initial_rolled->rolled);
   g_assert_true(gtk_widget_get_mapped(saved_rows));
   g_assert_cmpint(gtk_widget_get_allocated_height(initial_rolled->content_scroller),>,1);
   g_assert_cmpint(gtk_widget_get_allocated_height(saved_rows),>,1);
   g_assert_cmpint(gtk_tree_model_iter_n_children(
       gtk_tree_view_get_model(GTK_TREE_VIEW(saved_rows)),NULL),==,1);
   rr_floating_panel_destroy(initial_rolled);
   drain_events();

   /* Transient hiding is not minimizing: preserve the set of panels that were visible, even when manual and tab reasons overlap. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   g_assert_false(gtk_widget_get_visible(first_frame));
   g_assert_false(gtk_widget_get_visible(second_frame));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_MANUAL, TRUE);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   g_assert_false(gtk_widget_get_visible(first_frame));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_MANUAL, FALSE);
   g_assert_true(gtk_widget_get_visible(first_frame));
   g_assert_true(gtk_widget_get_visible(second_frame));

   /* A panel already explicitly hidden before switching to Status/Log must remain hidden when we leave those pages. */
   rr_floating_panel_hide(second);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   g_assert_true(gtk_widget_get_visible(first_frame));
   g_assert_false(gtk_widget_get_visible(second_frame));
   rr_floating_panel_show(second);
   drain_events();

   /* Server Picker-style explicit open overrides Status/Log auto-hide for that panel only, without revealing any others. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   rr_floating_panel_present(first);
   g_assert_true(gtk_widget_get_visible(first_frame));
   g_assert_false(gtk_widget_get_visible(second_frame));
   rr_floating_panel_hide(first);
   g_assert_false(gtk_widget_get_visible(first_frame));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   g_assert_false(gtk_widget_get_visible(first_frame));
   rr_floating_panel_show(first);
   drain_events();

   /* An explicit close while auto-hidden must cancel restoration. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   rr_floating_panel_hide(second);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   g_assert_false(gtk_widget_get_visible(second_frame));
   rr_floating_panel_show(second);
   drain_events();

   /* Newly opened windows while on Status/Log stay hidden until leaving. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   RRFloatPanel *new_panel = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "transient-new", "Transient");
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(new_panel)), gtk_label_new("New panel"), FALSE, FALSE, 0);
   rr_floating_panel_show(new_panel);
   g_assert_false(gtk_widget_get_visible(rr_floating_panel_widget(new_panel)));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   g_assert_true(gtk_widget_get_visible(rr_floating_panel_widget(new_panel)));
   rr_floating_panel_destroy(new_panel);

   /* Compact indicators retain natural geometry even after zoom and a
    * container transition; a dock must never turn them resizable. */
   RRFloatPanel *compact = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "compact-sizing-test", "ON AIR");
   GtkWidget *compact_canvas = gtk_drawing_area_new();
   gtk_widget_set_size_request(compact_canvas, 95, 42);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(compact)), compact_canvas, FALSE, FALSE, 0);
   rr_floating_panel_set_content_sized(compact);
   rr_floating_panel_show(compact);
   drain_events();
   g_assert_false(compact->resizable);
   g_assert_cmpint(gtk_scrolled_window_get_min_content_width(GTK_SCROLLED_WINDOW(compact->content_scroller)), ==, -1);
   g_assert_cmpint(gtk_scrolled_window_get_min_content_height(GTK_SCROLLED_WINDOW(compact->content_scroller)), ==, -1);
   g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(compact->menu_shrinkwrap)));
   /* The same popover setting is available on ordinary floating panels,
    * and leaving shrinkwrap must restore resize handles and manual sizing. */
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(compact->menu_shrinkwrap), FALSE);
   drain_events();
   g_assert_true(compact->resizable);
   g_assert_false(compact->content_sized);
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(compact->menu_shrinkwrap), TRUE);
   drain_events();
   g_assert_true(compact->content_sized);
   g_assert_false(compact->resizable);
   gint natural_width = gtk_widget_get_allocated_width(compact->frame);
   gint natural_height = gtk_widget_get_allocated_height(compact->frame);
   compact->zoom = 25;
   panel_zoom_apply(compact, 0, natural_width, natural_height);
   drain_events();
   gint requested_width, requested_height;
   gtk_widget_get_size_request(compact->frame, &requested_width, &requested_height);
   g_assert_cmpint(requested_width, ==, -1);
   g_assert_cmpint(requested_height, ==, -1);
   g_assert_cmpint(gtk_widget_get_allocated_width(compact->frame), >, natural_width);
   g_assert_cmpint(gtk_widget_get_allocated_height(compact->frame), >, natural_height);
   /* The single Cairo wrapper must uniformly scale the panel without
    * changing the widget's own geometry or applying a second header zoom. */
   g_assert_nonnull(compact->panel_scale_wrapper);
   g_assert_true(compact->scale_wrapper == compact->body);
   g_assert_true(compact->header_scale_wrapper == compact->header);
   gint native_width = -1, native_height = -1;
   gtk_widget_get_size_request(compact_canvas, &native_width, &native_height);
   g_assert_cmpint(native_width, ==, 95);
   g_assert_cmpint(native_height, ==, 42);
   compact->zoom = -50;
   panel_zoom_apply(compact, 25, -1, -1);
   drain_events();
   g_assert_cmpint(gtk_widget_get_allocated_width(compact->frame), <, natural_width);
   g_assert_cmpint(gtk_widget_get_allocated_height(compact->frame), <, natural_height);
   gint after_width = -1, after_height = -1;
   gtk_widget_get_size_request(compact_canvas, &after_width, &after_height);
   g_assert_cmpint(after_width, ==, native_width);
   g_assert_cmpint(after_height, ==, native_height);
   compact->zoom = 25;
   panel_zoom_apply(compact, -50, -1, -1);
   drain_events();
   /* Persist the operator's choice, then recreate with the original
    * compact default. The explicit manual sizing choice must survive. */
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(compact->menu_shrinkwrap), FALSE);
   rr_floating_panel_set_dimensions(compact, 320, 200);
   drain_events();
   rr_floating_panel_destroy(compact);
   compact = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "compact-sizing-test", "ON AIR");
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(compact)), gtk_label_new("Small"), FALSE, FALSE, 0);
   rr_floating_panel_set_content_sized(compact);
   rr_floating_panel_show(compact);
   drain_events();
   g_assert_true(compact->resizable);
   g_assert_false(compact->content_sized);
   g_assert_cmpint(gtk_scrolled_window_get_min_content_width(GTK_SCROLLED_WINDOW(compact->content_scroller)), ==, 160);
   rr_floating_panel_destroy(compact);

   /* Auto-fit exposes resize grips while following natural geometry. */
   RRFloatPanel *auto_fit = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "auto-fit-test", "Auto fit");
   GtkWidget *auto_content = gtk_drawing_area_new();
   gtk_widget_set_size_request(auto_content, 240, 180);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(auto_fit)), auto_content, FALSE, FALSE, 0);
   rr_floating_panel_set_auto_fit(auto_fit);
   rr_floating_panel_show(auto_fit);
   drain_events();
   g_assert_true(auto_fit->resizable && auto_fit->content_sized);
   g_assert_cmpint(gtk_widget_get_allocated_height(auto_fit->frame), >=, 180);
   /* Auto-fit panels must also roll to chrome height despite their
    * scroller's previous natural requisition, then recover that height. */
   gint auto_expanded_height = gtk_widget_get_allocated_height(auto_fit->frame);
   panel_roll(NULL, auto_fit);
   drain_events();
   g_assert_false(gtk_widget_get_visible(auto_fit->content_scroller));
   g_assert_cmpint(gtk_widget_get_allocated_height(auto_fit->frame), <, 75);
   panel_roll(NULL, auto_fit);
   drain_events();
   g_assert_true(gtk_widget_get_visible(auto_fit->content_scroller));
   g_assert_cmpint(gtk_widget_get_allocated_height(auto_fit->frame), >=, auto_expanded_height);
   gtk_widget_set_size_request(auto_content, 240, 260);
   drain_events();
   g_assert_cmpint(gtk_widget_get_allocated_height(auto_fit->frame), >=, 260);
   GdkEventButton resize_event = {.type = GDK_BUTTON_PRESS, .button = GDK_BUTTON_PRIMARY};
   g_assert_true(panel_resize_press(auto_fit->resize_targets[0], &resize_event, auto_fit));
   g_assert_true(auto_fit->resizable && !auto_fit->content_sized);
   auto_fit->resizing = FALSE;
   rr_floating_panel_destroy(auto_fit);

   /* Graph-like panels fill the titlebar's natural width while shrinkwrapped
    * and expand their canvas when resized; shrinking back must not strand a
    * narrow chart with a blank right-hand strip. */
   RRFloatPanel *graph = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs),
                                              "meter-width-test", "CPU / RAM");
   GtkWidget *graph_canvas = gtk_drawing_area_new();
   gtk_widget_set_size_request(graph_canvas, 64, 118);
   gtk_widget_set_hexpand(graph_canvas, TRUE);
   gtk_widget_set_halign(graph_canvas, GTK_ALIGN_FILL);
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(graph)),
                      graph_canvas, TRUE, TRUE, 0);
   rr_floating_panel_set_auto_fit(graph);
   rr_floating_panel_set_content_fill_width(graph, TRUE);
   rr_floating_panel_show(graph);
   drain_events();
   gint first_chart_width = gtk_widget_get_allocated_width(graph_canvas);
   g_assert_cmpint(first_chart_width, >=, 64);
   g_assert_true(gtk_widget_get_halign(graph->scale_wrapper) == GTK_ALIGN_FILL);
   rr_floating_panel_set_dimensions(graph, 420, 260);
   drain_events();
   g_assert_cmpint(gtk_widget_get_allocated_width(graph_canvas), >, first_chart_width);
   g_assert_true(gtk_widget_get_halign(graph->body) == GTK_ALIGN_FILL);
   rr_floating_panel_set_auto_fit(graph);
   drain_events();
   g_assert_true(gtk_widget_get_halign(graph->scale_wrapper) == GTK_ALIGN_FILL);
   g_assert_true(gtk_widget_get_halign(graph->body) == GTK_ALIGN_FILL);
   rr_floating_panel_destroy(graph);

   /* Roll-up hides the complete body and releases its height request.
    * Roll-down restores the expanded dimensions. */
   rr_floating_panel_set_dimensions(first, 300, 260);
   drain_events();
   gint expanded_h = gtk_widget_get_allocated_height(first_frame);
   panel_roll(NULL, first);
   drain_events();
   g_assert_true(first->rolled);
   g_assert_false(gtk_widget_get_visible(first->content_scroller));
   g_assert_cmpint(gtk_widget_get_allocated_height(first_frame), <, 75);
   g_assert_cmpint(gtk_widget_get_allocated_height(first_frame), <, expanded_h);
   rr_floating_panel_show(first);
   drain_events();
   g_assert_false(gtk_widget_get_visible(first->content_scroller));
   /* Ordinary Show must preserve roll-up, but explicit manager recovery
    * must reveal the complete panel, including its hidden body. */
   g_assert_true(rr_floating_panel_rolled_named(first->id));
   g_assert_true(rr_floating_panel_reveal_named(first->id));
   drain_events();
   g_assert_false(rr_floating_panel_rolled_named(first->id));
   g_assert_false(first->rolled);
   g_assert_true(gtk_widget_get_visible(first->content_scroller));
   g_assert_cmpint(gtk_widget_get_allocated_height(first_frame), >=, expanded_h);

   /* Repeated dock raises must not remove the focused entry. */
   GtkWidget *focus_dock = gtk_fixed_new();
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), focus_dock);
   RRFloatPanel *focus_panel = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "focus-test", "Focus");
   GtkWidget *digit = gtk_entry_new();
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(focus_panel)), digit, FALSE, FALSE, 0);
   rr_floating_panel_show(focus_panel);
   GtkWidget *focus_frame = focus_panel->frame;
   g_object_ref(focus_frame);
   gtk_container_remove(GTK_CONTAINER(overlay), focus_frame);
   gtk_fixed_put(GTK_FIXED(focus_dock), focus_frame, 0, 0);
   g_object_unref(focus_frame);
   focus_panel->dock_edge = RR_DOCK_LEFT;
   gtk_widget_show_all(focus_dock);
   drain_events();
   gtk_widget_grab_focus(digit);
   g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == digit);
   panel_raise(focus_panel);
   g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == digit);
   GtkWidget *peer = gtk_label_new("peer");
   gtk_fixed_put(GTK_FIXED(focus_dock), peer, 300, 0);
   gtk_widget_show(peer);
   panel_raise(focus_panel);
   g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == digit);
   focus_panel->dock_edge = -1;
   g_object_ref(focus_frame);
   gtk_container_remove(GTK_CONTAINER(focus_dock), focus_frame);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), focus_frame);
   g_object_unref(focus_frame);
   rr_floating_panel_destroy(focus_panel);
   gtk_widget_destroy(focus_dock);

   /* A utility must stay in the overlay, never become a dock child. */
   RRFloatPanel *utility = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "utility-float-only", "File Editor");
   rr_floating_panel_set_floating_only(utility);
   g_assert_true(utility->floating_only);
   g_assert_true(utility->pinned);
   g_assert_cmpint(utility->dock_edge, ==, -1);
   g_assert_true(gtk_widget_get_parent(utility->frame) == overlay);
   rr_floating_panel_destroy(utility);

   /* New/Edit Server uses an explicit present, even when the picker remains temporarily masked. Only the requested editor may show. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, TRUE);
   RRFloatPanel *editor_panel = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "serveredit", "New Server");
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(editor_panel)), gtk_label_new("Server editor"), FALSE, FALSE, 0);
   rr_floating_panel_present(editor_panel);
   g_assert_true(gtk_widget_get_visible(rr_floating_panel_widget(editor_panel)));
   g_assert_false(gtk_widget_get_visible(first_frame));
   g_assert_false(gtk_widget_get_visible(second_frame));
   rr_floating_panel_destroy(editor_panel);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   drain_events();

   int neighbor_x = 600;
   gtk_widget_set_margin_start(second_frame, neighbor_x);
   gtk_widget_set_margin_top(second_frame, first_y);
   drain_events();
   int actual_neighbor_x, actual_neighbor_y;
   gtk_widget_translate_coordinates(second_frame, overlay, 0, 0, &actual_neighbor_x, &actual_neighbor_y);
   first_width = gtk_widget_get_allocated_width(first_frame);
   int snapped_x = actual_neighbor_x - first_width;
   GdkEventButton press = {0};
   press.button = GDK_BUTTON_PRIMARY;
   press.x_root = 100;
   press.y_root = 100;
   drag_press(NULL, &press, first);
   GdkEventMotion motion = {0};
   motion.x_root = 100 + snapped_x + 5 - first_x;
   motion.y_root = 100;
   drag_move(NULL, &motion, first);
   g_assert_cmpint(gtk_widget_get_margin_start(first_frame), ==, snapped_x);

   press.state = GDK_SHIFT_MASK;
   drag_press(NULL, &press, first);
   motion.x_root = 105;
   motion.state = GDK_SHIFT_MASK;
   drag_move(NULL, &motion, first);
   g_assert_cmpint(gtk_widget_get_margin_start(first_frame), ==, snapped_x + 5);
   motion.x_root = 5000;
   motion.y_root = 5000;
   drag_move(NULL, &motion, first);
   g_assert_cmpint(gtk_widget_get_margin_start(first_frame), ==,
                   overlay_width - gtk_widget_get_allocated_width(first_frame) - RR_FLOATING_PANEL_SCROLLBAR_INSET - PANEL_GAP);
   g_assert_cmpint(gtk_widget_get_margin_top(first_frame), ==, lower_y - gtk_widget_get_allocated_height(first_frame) - PANEL_GAP);

   GdkEventButton release = {0};
   release.button = GDK_BUTTON_PRIMARY;
   release.x_root = motion.x_root;
   release.y_root = motion.y_root;
   drag_release(NULL, &release, first);
   press.x_root = motion.x_root;
   press.y_root = motion.y_root;
   drag_press(NULL, &press, first);
   motion.x_root = press.x_root + 300 - gtk_widget_get_margin_start(first_frame);
   motion.y_root = press.y_root + 200 - gtk_widget_get_margin_top(first_frame);
   drag_move(NULL, &motion, first);
   release.x_root = motion.x_root;
   release.y_root = motion.y_root;
   drag_release(NULL, &release, first);
   int saved_x = gtk_widget_get_margin_start(first_frame);
   int saved_y = gtk_widget_get_margin_top(first_frame);
   g_assert_cmpint(saved_x, ==, 300);
   g_assert_cmpint(saved_y, ==, 200);
   rr_floating_panel_destroy(first);
   rr_floating_panel_destroy(second);
   first = rr_floating_panel_new(GTK_OVERLAY(overlay), GTK_NOTEBOOK(tabs), "first", "First panel");
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(first)), gtk_label_new("First panel body"), FALSE, FALSE, 0);
   rr_floating_panel_show(first);
   drain_events();
   first_frame = rr_floating_panel_widget(first);
   g_assert_cmpint(gtk_widget_get_margin_start(first_frame), ==, saved_x);
   g_assert_cmpint(gtk_widget_get_margin_top(first_frame), ==, saved_y);
   rr_floating_panel_destroy(first);

   /* One native viewer, but two independent tab presentation records. */
   GtkWidget *view_a=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
   GtkWidget *view_b=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
   gtk_notebook_append_page(GTK_NOTEBOOK(tabs),view_a,gtk_label_new("View A"));
   gtk_notebook_append_page(GTK_NOTEBOOK(tabs),view_b,gtk_label_new("View B"));
   gtk_widget_show_all(tabs);
   RRFloatPanel *shared=rr_floating_panel_new(GTK_OVERLAY(overlay),
      GTK_NOTEBOOK(tabs),"fixture-view-panel","Shared");
   rr_floating_panel_show(shared);
   drain_events();
   rr_floating_panels_view_changed(view_a);
   shared->zoom=15;shared->opacity=80;shared->rolled=FALSE;
   gtk_widget_set_margin_start(shared->frame,45);
   gtk_widget_set_margin_top(shared->frame,115);
   panel_view_snapshot(shared,panel_active_view);
   rr_floating_panels_view_changed(view_b);
   shared->zoom=-20;shared->opacity=55;shared->rolled=TRUE;
   gtk_widget_set_margin_start(shared->frame,120);
   panel_view_snapshot(shared,panel_active_view);
   rr_floating_panels_view_changed(view_a);
   g_assert_cmpint(shared->zoom,==,15);
   g_assert_cmpint(shared->opacity,==,80);
   g_assert_false(shared->rolled);
   g_assert_cmpint(gtk_widget_get_margin_start(shared->frame),==,45);
   rr_floating_panels_view_changed(view_b);
   g_assert_cmpint(shared->zoom,==,-20);
   g_assert_cmpint(shared->opacity,==,55);
   g_assert_true(shared->rolled);
   /* The menu's selection changes visibility, never the live instance. */
   panel_visibility_mode(shared,FALSE);
   panel_visibility_set_known(shared,FALSE);
   g_assert_false(panel_view_allowed(shared,"tab:View A"));
   g_assert_false(panel_view_allowed(shared,"tab:View B"));
   char *view_key=panel_view_pref_named(shared->id,"tab:View A");
   rrclient_database_setting_set(view_key,"true");
   g_free(view_key);
   g_assert_true(panel_view_allowed(shared,"tab:View A"));
   g_assert_false(panel_view_allowed(shared,"tab:View B"));
   panel_visibility_mode(shared,TRUE);
   g_assert_true(panel_view_allowed(shared,"tab:future-new-view"));
   /* The All tabs default must not ignore an individual tab exclusion. */
   g_assert_false(panel_view_allowed(shared,"tab:View B"));
   rrclient_database_setting_set(view_key=panel_view_pref_named(
      shared->id,"tab:View A"),"false");
   g_free(view_key);
   g_assert_false(panel_view_allowed(shared,"tab:View A"));
   g_assert_true(panel_view_allowed(shared,"tab:future-new-view"));
   /* Simulate the Visibility > All checkbox explicitly selecting every
    * known tab again, without dropping the template for future pages. */
   panel_visibility_set_known(shared,TRUE);
   g_assert_true(panel_view_allowed(shared,"tab:View A"));
   g_assert_true(panel_view_allowed(shared,"tab:View B"));
   /* Unselect all preserves the CURRENT tab and excludes future tabs. */
   gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs),
      gtk_notebook_page_num(GTK_NOTEBOOK(tabs),view_b));
   rr_floating_panels_view_changed(view_b);
   GtkWidget *unselect=gtk_button_new_with_label("Unselect");
   panel_visibility_batch(GTK_BUTTON(unselect),shared);
   g_assert_false(panel_view_allowed(shared,"tab:View A"));
   g_assert_true(panel_view_allowed(shared,"tab:View B"));
   g_assert_false(panel_view_allowed(shared,"tab:future-new-view"));
   gtk_widget_destroy(unselect);
   /* A remembered, currently closed tab appears after a separator with a
    * working checkbox. Its setting persists without opening the tab. */
   panel_view_remember("tab:Retired fixture");
   GtkWidget *visibility_menu=gtk_popover_new(shared->frame);
   GtkWidget *visibility_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
   gtk_container_add(GTK_CONTAINER(visibility_menu),visibility_box);
   panel_visibility_menu_show(visibility_menu,shared);
   GList *items=gtk_container_get_children(GTK_CONTAINER(visibility_box));
   gboolean separator_seen=FALSE,found_inactive=FALSE;
   for(GList *it=items;it;it=it->next) {
      GtkWidget *item=GTK_WIDGET(it->data);
      if(GTK_IS_SEPARATOR(item)) {
         separator_seen=TRUE;
         continue;
      }
      if(!GTK_IS_CHECK_BUTTON(item))continue;
      const char *title=gtk_button_get_label(GTK_BUTTON(item));
      if(g_strcmp0(title,"Retired fixture (inactive)"))continue;
      g_assert_true(separator_seen);
      found_inactive=TRUE;
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(item),TRUE);
      g_assert_true(panel_view_allowed(shared,"tab:Retired fixture"));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(item),FALSE);
      g_assert_false(panel_view_allowed(shared,"tab:Retired fixture"));
   }
   g_assert_true(found_inactive);
   g_list_free(items);
   gtk_widget_destroy(visibility_menu);
   /* Bulk Show here must preserve selections on other tabs, while Show
    * only here excludes both known inactive views and future tabs. */
   char *other_key=panel_view_pref_named(shared->id,"tab:View A");
   rrclient_database_setting_set(other_key,"true");
   g_free(other_key);
   const char *bulk_ids[]={"fixture-view-panel"};
   rr_floating_panels_show_in_current_view(bulk_ids,1,FALSE);
   g_assert_true(panel_view_allowed(shared,"tab:View A"));
   g_assert_true(panel_view_allowed(shared,"tab:View B"));
   rr_floating_panels_show_in_current_view(bulk_ids,1,TRUE);
   g_assert_false(panel_view_allowed(shared,"tab:View A"));
   g_assert_true(panel_view_allowed(shared,"tab:View B"));
   g_assert_false(panel_view_allowed(shared,"tab:Retired fixture"));
   g_assert_false(panel_view_allowed(shared,"tab:future-new-view"));
   rr_floating_panel_destroy(shared);

   /* Double click on either ellipsis invokes the ordinary close/hide
    * path; single click must remain available for the settings popover. */
   RRFloatPanel *ellipsis=rr_floating_panel_new(GTK_OVERLAY(overlay),
      GTK_NOTEBOOK(tabs),"fixture-ellipsis","Ellipsis");
   g_assert_nonnull(ellipsis);
   rr_floating_panel_show(ellipsis);
   drain_events();
   GdkEventButton click={0};
   click.type=GDK_BUTTON_PRESS;
   click.button=GDK_BUTTON_PRIMARY;
   g_assert_true(panel_menu_double_press(ellipsis->menu_button,&click,ellipsis));
   g_assert_true(gtk_widget_get_visible(ellipsis->frame));
   g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(
      G_OBJECT(ellipsis->menu_button),PANEL_MENU_CLICK_TIMER)),>,0);
   click.type=GDK_2BUTTON_PRESS;
   g_assert_true(panel_menu_double_press(ellipsis->menu_button,&click,ellipsis));
   g_assert_null(g_object_get_data(
      G_OBJECT(ellipsis->menu_button),PANEL_MENU_CLICK_TIMER));
   drain_events();
   g_assert_false(gtk_widget_get_visible(ellipsis->frame));
   rr_floating_panel_show(ellipsis);
   drain_events();
   GtkWidget *compact_ellipsis=gtk_event_box_new();
   gtk_container_add(GTK_CONTAINER(compact_ellipsis),gtk_label_new("Compact"));
   gtk_box_pack_start(GTK_BOX(rr_floating_panel_body(ellipsis)),
      compact_ellipsis,FALSE,FALSE,0);
   rr_floating_panel_set_compact(ellipsis,compact_ellipsis);
   drain_events();
   g_assert_nonnull(ellipsis->compact_menu_button);
   click.type=GDK_BUTTON_PRESS;
   g_assert_true(panel_menu_double_press(ellipsis->compact_menu_button,
      &click,ellipsis));
   g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(
      G_OBJECT(ellipsis->compact_menu_button),PANEL_MENU_CLICK_TIMER)),>,0);
   click.type=GDK_2BUTTON_PRESS;
   g_assert_true(panel_menu_double_press(ellipsis->compact_menu_button,
      &click,ellipsis));
   drain_events();
   g_assert_false(gtk_widget_get_visible(ellipsis->frame));
   rr_floating_panel_destroy(ellipsis);

   /* Regression: creating the Volume dialog does not present it.
    * Switching to another page must never present it implicitly. */
   RRFloatPanel *volume_fixture=rr_floating_panel_new(GTK_OVERLAY(overlay),
        GTK_NOTEBOOK(tabs),"fixture-unopened-volume","Volume");
   g_assert_nonnull(volume_fixture);
   gtk_widget_hide(volume_fixture->frame);
   g_assert_false(volume_fixture->ever_shown);
   rr_floating_panels_view_changed(view_a);
   rr_floating_panels_view_changed(view_b);
   g_assert_false(gtk_widget_get_visible(volume_fixture->frame));
   g_assert_false(volume_fixture->ever_shown);
   rr_floating_panel_destroy(volume_fixture);
   gtk_widget_destroy(window);

   return 0;
}
