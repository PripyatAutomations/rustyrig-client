/* SPDX-License-Identifier: GPL-2.0-only
 * Run ordinary GtkDialog content in the patchbay's GtkOverlay, without
 * creating another desktop top-level. Native file chooser dialogs remain
 * separate because they are supplied by the OS/portal.
 */
#ifndef RRCLIENT_GTK_MDI_DIALOG_H
#define RRCLIENT_GTK_MDI_DIALOG_H

#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>

typedef struct {
   GMainLoop *loop;
   gint response;
   GtkWidget *dialog, *shade, *original;
   gboolean dialog_dead, shade_dead, original_dead, finished;
} rr_gtk_mdi_response_t;

static void rr_gtk_mdi_dialog_respond(GtkDialog *dialog, gint response, gpointer user) {
   (void)dialog;
   rr_gtk_mdi_response_t *state = user;
   state->response = response;
   state->finished = TRUE;
   if (g_main_loop_is_running(state->loop))
      g_main_loop_quit(state->loop);
}
static void rr_gtk_mdi_dialog_destroyed(GtkWidget *widget, gpointer user) {
   rr_gtk_mdi_response_t *state = user;
   if (widget == state->dialog) state->dialog_dead = TRUE;
   if (widget == state->shade) state->shade_dead = TRUE;
   if (widget == state->original) state->original_dead = TRUE;
   state->response = GTK_RESPONSE_DELETE_EVENT;
   state->finished = TRUE;
   if (g_main_loop_is_running(state->loop))
      g_main_loop_quit(state->loop);
}
static void rr_gtk_mdi_dialog_unmapped(GtkWidget *widget, gpointer user) {
   rr_gtk_mdi_response_t *state = user;
   /* A tab switch or hidden parent can unmap the shade without destroying
    * it. End the modal run rather than leaving an unreachable GTK grab. */
   if (gtk_widget_has_grab(widget)) {
      gtk_grab_remove(widget);
   }
   if (!state->finished) {
      rr_gtk_mdi_dialog_respond(GTK_DIALOG(state->dialog), GTK_RESPONSE_CANCEL, state);
   }
}
static void rr_gtk_mdi_close_clicked(GtkButton *button, gpointer user) {
   (void)button;
   gtk_dialog_response(GTK_DIALOG(user), GTK_RESPONSE_DELETE_EVENT);
}
static gboolean rr_gtk_mdi_key_pressed(GtkWidget *widget, GdkEventKey *event,
                                        gpointer user) {
   (void)widget;
   if (event->keyval == GDK_KEY_Escape) {
      gtk_dialog_response(GTK_DIALOG(user), GTK_RESPONSE_DELETE_EVENT);
      return TRUE;
   }
   return FALSE;
}
static GtkWidget *rr_gtk_mdi_find_marked(GtkWidget *w, const char *marker) {
   if (!w || !gtk_widget_get_mapped(w)) return NULL;
   if (GTK_IS_OVERLAY(w) && g_object_get_data(G_OBJECT(w), marker)) return w;
   if (!GTK_IS_CONTAINER(w)) return NULL;
   if (GTK_IS_NOTEBOOK(w)) {
      gint active_index = gtk_notebook_get_current_page(GTK_NOTEBOOK(w));
      return active_index >= 0 ? rr_gtk_mdi_find_marked(
         gtk_notebook_get_nth_page(GTK_NOTEBOOK(w), active_index), marker) : NULL;
   }
   GList *children = gtk_container_get_children(GTK_CONTAINER(w));
   GtkWidget *found = NULL;
   for (GList *it = children; it && !found; it = it->next) {
      found = rr_gtk_mdi_find_marked(GTK_WIDGET(it->data), marker);
   }
   g_list_free(children);
   return found;
}
static GtkWidget *rr_gtk_mdi_find_overlay(GtkWidget *anchor) {
   /* A global floating meter may be opened while Chat/Log is visible.
    * Never select an unselected Routing page just because it exists. */
   GtkWidget *workspace = NULL;
   for (GtkWidget *w = anchor; w; w = gtk_widget_get_parent(w)) {
      if (!GTK_IS_OVERLAY(w) || !gtk_widget_get_mapped(w)) continue;
      if (g_object_get_data(G_OBJECT(w), "rr-patchbay-mdi-overlay")) return w;
      if (g_object_get_data(G_OBJECT(w), "rr-mdi-workspace-overlay")) workspace = w;
   }
   GtkWidget *top = anchor ? gtk_widget_get_toplevel(anchor) : NULL;
   GtkWidget *found = rr_gtk_mdi_find_marked(top, "rr-patchbay-mdi-overlay");
   if (found) return found;
   if (workspace) return workspace;
   found = rr_gtk_mdi_find_marked(top, "rr-mdi-workspace-overlay");
   if (found) return found;
   GList *windows = gtk_window_list_toplevels();
   for (GList *it = windows; it && !found; it = it->next) {
      GtkWidget *win = GTK_WIDGET(it->data);
      if (GTK_IS_WINDOW(win) && gtk_window_is_active(GTK_WINDOW(win))) {
         found = rr_gtk_mdi_find_marked(win, "rr-patchbay-mdi-overlay");
         if (!found) found = rr_gtk_mdi_find_marked(win, "rr-mdi-workspace-overlay");
      }
   }
   g_list_free(windows);
   return found;
}
/* One outer viewport owns overflow for every MDI form. Recompute from
 * visible child requisitions, never from a previous capped allocation. */
typedef struct {
   GtkWidget *overlay, *content, *titlebar, *actions, *scroll;
   gint default_width, default_height;
   gint width, height, max_width, max_height;
   gboolean overflow;
} rr_gtk_mdi_fit_t;

static void rr_gtk_mdi_fit(GtkWidget *widget, GtkAllocation *allocation,
                           gpointer user) {
   (void)widget;
   (void)allocation;
   rr_gtk_mdi_fit_t *fit = user;
   if (gtk_widget_in_destruction(fit->scroll) ||
       gtk_widget_in_destruction(fit->content) ||
       gtk_widget_in_destruction(fit->titlebar) ||
       (fit->actions && gtk_widget_in_destruction(fit->actions))) {
      return;
   }
   gint content_width = 0, title_width = 0, action_width = 0;
   gtk_widget_get_preferred_width(fit->content, NULL, &content_width);
   gtk_widget_get_preferred_width(fit->titlebar, NULL, &title_width);
   if (fit->actions) {
      gtk_widget_get_preferred_width(fit->actions, NULL, &action_width);
   }
   /* Border, CSS padding, workspace margin and a few pixels of GTK
    * viewport rounding. Never force the form into its old window size. */
   const gint chrome = 18, margin = 28, slack = 4;
   const gint max_width = MAX(1, gtk_widget_get_allocated_width(fit->overlay) - margin - chrome);
   const gint wanted_width = MAX(MAX(content_width + slack, title_width),
                                 MAX(action_width, fit->default_width - chrome));
   const gint width = MIN(max_width, wanted_width);
   gint title_height = 0, action_height = 0, natural_height = 0;
   gtk_widget_get_preferred_height_for_width(fit->titlebar, width, NULL, &title_height);
   if (fit->actions) {
      gtk_widget_get_preferred_height_for_width(fit->actions, width, NULL, &action_height);
   }
   const gint vertical_chrome = chrome + title_height + action_height + (fit->actions ? 16 : 8);
   const gint max_height = MAX(1, gtk_widget_get_allocated_height(fit->overlay) - margin - vertical_chrome);
   gtk_widget_get_preferred_height_for_width(fit->content, width, NULL, &natural_height);
   const gint wanted_height = MAX(natural_height + slack, fit->default_height - vertical_chrome);
   const gint height = MIN(max_height, wanted_height);
   const gboolean overflow = wanted_width > max_width || wanted_height > max_height;
   if (fit->width == width && fit->height == height &&
       fit->max_width == max_width && fit->max_height == max_height &&
       fit->overflow == overflow) {
      return;
   }
   fit->width = width;
   fit->height = height;
   fit->max_width = max_width;
   fit->max_height = max_height;
   fit->overflow = overflow;
   GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(fit->scroll);
   /* When the form fits there is no reason to expose either scrollbar.
    * Re-enable real overflow if the workspace or live contents change. */
   gtk_scrolled_window_set_policy(scroll,
      overflow ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER,
      overflow ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER);
   /* Size the MDI viewport itself, not the scrolled window's *minimum
    * content* allocation.  The latter participates in preferred-size
    * negotiation and feeds the result back into this size-allocate handler:
    * nested tree/scrolled views can oscillate between tiny and full size.
    * A fixed allocation on the viewport (bounded by the live overlay)
    * lets the dialog body scroll normally without hiding its children. */
   gtk_widget_set_size_request(fit->scroll, width, height);
}

/* A synchronous response contract like gtk_dialog_run, but the content is
 * reparented into a centered card in the editor's own graph viewport.
 * Restore the content afterwards: Copy/Apply loops reuse a GtkDialog. */
static gint rr_gtk_mdi_dialog_run(GtkDialog *dialog, GtkWidget *anchor) {
   GtkWidget *overlay = rr_gtk_mdi_find_overlay(anchor);
   if (!overlay || !GTK_IS_DIALOG(dialog))
      return gtk_dialog_run(dialog);
   GtkWidget *content = gtk_dialog_get_content_area(dialog);
   GtkWidget *original = gtk_widget_get_parent(content);
   /* GTK 3 still exposes the action area, but deprecated the accessor. The
    * MDI reparenting path must retain it until a native MDI footer exists. */
   G_GNUC_BEGIN_IGNORE_DEPRECATIONS
   GtkWidget *actions = gtk_dialog_get_action_area(dialog);
   G_GNUC_END_IGNORE_DEPRECATIONS
   GtkWidget *actions_parent = actions ? gtk_widget_get_parent(actions) : NULL;
   if (!original || !GTK_IS_CONTAINER(original) ||
       (actions && (!actions_parent || !GTK_IS_CONTAINER(actions_parent))))
      return gtk_dialog_run(dialog);

   /* Some legacy call sites show_all(dialog) before run. Hide the actual
    * GtkWindow before putting its content into the MDI overlay. */
   gtk_widget_hide(GTK_WIDGET(dialog));
   g_object_ref(content);
   g_object_ref(original);
   g_object_ref(dialog);
   if (actions) {
      g_object_ref(actions);
      g_object_ref(actions_parent);
   }
   gtk_container_remove(GTK_CONTAINER(original), content);
   if (actions) gtk_container_remove(GTK_CONTAINER(actions_parent), actions);

   GtkWidget *shade = gtk_event_box_new();
   gtk_widget_set_no_show_all(shade, TRUE);
   g_object_set_data(G_OBJECT(shade), "rr-mdi-dialog-shade", GINT_TO_POINTER(1));
   gtk_event_box_set_visible_window(GTK_EVENT_BOX(shade), TRUE);
   gtk_widget_set_halign(shade, GTK_ALIGN_FILL);
   gtk_widget_set_valign(shade, GTK_ALIGN_FILL);
   gtk_widget_set_hexpand(shade, TRUE);
   gtk_widget_set_vexpand(shade, TRUE);
   GtkCssProvider *css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(css,
      ".rr-mdi-shade { background-color: rgba(0,0,0,0.52); }"
      ".rr-mdi-card { background-color: @theme_bg_color; border-radius: 7px;"
      " border: 1px solid @borders; padding: 8px; }", -1, NULL);
   GtkStyleContext *style = gtk_widget_get_style_context(shade);
   gtk_style_context_add_class(style, "rr-mdi-shade");
   gtk_style_context_add_provider(style, GTK_STYLE_PROVIDER(css),
                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   GtkWidget *center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   gtk_widget_set_halign(center, GTK_ALIGN_CENTER);
   gtk_widget_set_valign(center, GTK_ALIGN_CENTER);
   gtk_widget_set_hexpand(center, TRUE);
   gtk_widget_set_vexpand(center, TRUE);
   gtk_container_add(GTK_CONTAINER(shade), center);

   GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
   GtkStyleContext *card_style = gtk_widget_get_style_context(card);
   gtk_style_context_add_class(card_style, "rr-mdi-card");
   gtk_style_context_add_provider(card_style, GTK_STYLE_PROVIDER(css),
                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(css);
   GtkWidget *titlebar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   GtkWidget *title = gtk_label_new(gtk_window_get_title(GTK_WINDOW(dialog)));
   gtk_widget_set_halign(title, GTK_ALIGN_START);
   gtk_widget_set_hexpand(title, TRUE);
   gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
   GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic",
                                                     GTK_ICON_SIZE_MENU);
   gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(close, "Close this panel");
   g_signal_connect(close, "clicked", G_CALLBACK(rr_gtk_mdi_close_clicked), dialog);
   gtk_box_pack_start(GTK_BOX(titlebar), title, TRUE, TRUE, 3);
   gtk_box_pack_end(GTK_BOX(titlebar), close, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(card), titlebar, FALSE, FALSE, 0);

   gint width = -1, height = -1;
   gtk_window_get_default_size(GTK_WINDOW(dialog), &width, &height);
   gint available_width = gtk_widget_get_allocated_width(overlay);
   gint available_height = gtk_widget_get_allocated_height(overlay);
   if (available_width < 300 || available_height < 220) {
      /* Unallocated/hidden overlay: preserve the existing dialog behavior. */
      gtk_container_add(GTK_CONTAINER(original), content);
      if (actions) gtk_container_add(GTK_CONTAINER(actions_parent), actions);
      g_object_unref(content);
      if (actions) {
         g_object_unref(actions);
         g_object_unref(actions_parent);
      }
      g_object_unref(original);
      g_object_unref(dialog);
      gtk_widget_destroy(shade);
      return gtk_dialog_run(dialog);
   }
   gtk_widget_show_all(content);
   gtk_widget_show_all(titlebar);
   if (actions) {
      gtk_widget_show_all(actions);
   }
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_NONE);
   gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), TRUE);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
   gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
   gtk_container_add(GTK_CONTAINER(scroll), content);
   gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
   rr_gtk_mdi_fit_t fit = {
      .overlay = overlay, .content = content, .titlebar = titlebar,
      .actions = actions, .scroll = scroll,
      .default_width = width, .default_height = height
   };
   rr_gtk_mdi_fit(NULL, NULL, &fit);
   /* GtkDialog action widgets emit their response signal through the
    * dialog even after reparenting; show them in the MDI card. */
   if (actions) gtk_box_pack_start(GTK_BOX(card), actions, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(center), card, FALSE, FALSE, 0);
   gtk_overlay_add_overlay(GTK_OVERLAY(overlay), shade);
   g_object_ref(overlay);
   g_object_ref(scroll);
   g_object_ref(titlebar);
   gulong fit_overlay_id = g_signal_connect(overlay, "size-allocate",
      G_CALLBACK(rr_gtk_mdi_fit), &fit);
   gulong fit_content_id = g_signal_connect(content, "size-allocate",
      G_CALLBACK(rr_gtk_mdi_fit), &fit);

   rr_gtk_mdi_response_t state = {
      .loop = g_main_loop_new(NULL, FALSE),
      .response = GTK_RESPONSE_DELETE_EVENT,
      .dialog = GTK_WIDGET(dialog), .shade = shade, .original = original
   };
   g_object_ref(shade);
   gulong response_id = g_signal_connect(dialog, "response",
      G_CALLBACK(rr_gtk_mdi_dialog_respond), &state);
   gulong destroy_id = g_signal_connect(dialog, "destroy",
      G_CALLBACK(rr_gtk_mdi_dialog_destroyed), &state);
   gulong shade_id = g_signal_connect(shade, "destroy",
      G_CALLBACK(rr_gtk_mdi_dialog_destroyed), &state);
   gulong original_id = g_signal_connect(original, "destroy",
      G_CALLBACK(rr_gtk_mdi_dialog_destroyed), &state);
   g_signal_connect(shade, "key-press-event",
      G_CALLBACK(rr_gtk_mdi_key_pressed), dialog);
   gulong unmap_id = g_signal_connect(shade, "unmap",
      G_CALLBACK(rr_gtk_mdi_dialog_unmapped), &state);
   gtk_widget_show_all(center);
   gtk_widget_show(shade);
   if (!state.finished && gtk_widget_get_mapped(shade)) {
      gtk_widget_child_focus(content, GTK_DIR_TAB_FORWARD);
      if (!state.finished && gtk_widget_get_mapped(shade)) {
         gtk_grab_add(shade);
         if (!state.finished) g_main_loop_run(state.loop);
      }
   }
   if (!state.shade_dead && gtk_widget_has_grab(shade)) gtk_grab_remove(shade);
   if (!state.shade_dead) g_signal_handler_disconnect(shade, unmap_id);
   if (!state.dialog_dead) {
      g_signal_handler_disconnect(dialog, response_id);
      g_signal_handler_disconnect(dialog, destroy_id);
   }
   if (!state.shade_dead) g_signal_handler_disconnect(shade, shade_id);
   if (!state.original_dead) g_signal_handler_disconnect(original, original_id);
   g_main_loop_unref(state.loop);

   g_signal_handler_disconnect(overlay, fit_overlay_id);
   g_signal_handler_disconnect(content, fit_content_id);
   g_object_unref(overlay);
   g_object_unref(scroll);
   g_object_unref(titlebar);

   /* Restore reusable dialogs for Copy/Apply response loops. A destroyed
    * owner is inert even when referenced, so never query or reparent it. */
   if (!state.shade_dead) {
      GtkWidget *viewport = gtk_widget_get_parent(content);
      if (GTK_IS_CONTAINER(viewport))
         gtk_container_remove(GTK_CONTAINER(viewport), content);
   }
   if (!state.dialog_dead && !state.original_dead &&
       !gtk_widget_get_parent(content))
      gtk_container_add(GTK_CONTAINER(original), content);
   if (actions) {
      GtkWidget *current = gtk_widget_get_parent(actions);
      if (GTK_IS_CONTAINER(current)) gtk_container_remove(GTK_CONTAINER(current), actions);
      if (!state.dialog_dead && !gtk_widget_get_parent(actions))
         gtk_container_add(GTK_CONTAINER(actions_parent), actions);
      g_object_unref(actions);
      g_object_unref(actions_parent);
   }
   g_object_unref(content);
   if (!state.shade_dead) gtk_widget_destroy(shade);
   g_object_unref(shade);
   g_object_unref(original);
   g_object_unref(dialog);
   return state.response;
}
#endif
