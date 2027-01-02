#include <rrclient/gtk.status-log.h>
#include <rrclient/config.layers.h>
// GTK main window construction, layout, fullscreen and confirmation dialogs.
// Part of rustyrig-fw.
// SPDX-License-Identifier: GPL-2.0-only
#include "gtk.toolbar-icons.h"
#include "gtk.catalog.h"
#include <rrclient/gtk/gtk.admin.command.h>
#include <rrclient/rooms.h>
#include "gtk.note.h"
#include "gtk.window.h"
#include "gtk.spectrum.h"
#include "gtk.profile.h"
#include "gtk.resource-meter.h"
#include "gtk.core.h"
#include "gtk.screensaver.h"
#include "gtk.freqentry.h"
#include "gtk.floating-panel.h"
#include "gtk.map.h"
#include "gtk.scripts.h"
#include "gtk.help.h"
#include "gtk.fm-mode.h"
#include "gtk.channel-presets.h"
#include "gtk.serverpick.h"
#include "gtk.chat.h"
#include "gtk.tabs.h"
#include "gtk.winmgr.h"
#include "gtk.hotkey.h"
#include <rrclient/gtk/gtk.file-editor.h>
#include <rrclient/gtk/gtk.resources.h>
#include <rrclient/gtk/gtk.audio-routing.h>
#include <rrclient/gtk/gtk.serial.h>
#include <rrclient/database.h>
#include <rrclient/connman.h>
#include <librustyaxe/event-bus.h>
#include <librustyui/gtk.patchbay.editor.h>
#include <rrclient/gtk/gtk.receiver-directory.h>
#include <rrclient/ui.h>
#include <rrclient/gtk/gtk.connect-button.h>
#include <rrclient/sdr.local.h>
#include <rrclient/audio.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <gtk/gtk.h>
#include <glib.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern GtkWidget *main_window, *main_notebook, *rr_main_toolbar, *status_tab, *log_tab, *host_log_tab;
/* A small extension to the existing Debug menu, rather than an additional
 * diagnostics dialog. The renderer functions report to the normal Log tab. */
static void rr_debug_gl_stats_activate(GtkMenuItem *item,gpointer unused) {
   (void)item;(void)unused;
   char *report=rr_gtk_waterfall_gl_stats();
   GtkWidget *dialog=gtk_message_dialog_new(GTK_WINDOW(main_window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_INFO,GTK_BUTTONS_CLOSE,"OpenGL waterfall statistics");
   gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),"%s",report);
   g_signal_connect(dialog,"response",G_CALLBACK(gtk_widget_destroy),NULL);
   gtk_widget_show(dialog);
   g_free(report);
}
static void rr_debug_gl_reinit_activate(GtkMenuItem *item,gpointer unused) {
   (void)item;(void)unused;
   rr_gtk_waterfall_gl_reinitialize();
}
static GtkWidget *rr_debug_gl_menu_new(void) {
   GtkWidget *menu=gtk_menu_new();
   GtkWidget *retry=gtk_menu_item_new_with_label("Re-Initialize OpenGL");
   GtkWidget *stats=gtk_menu_item_new_with_label("OpenGL Stats (Log tab)");
   g_signal_connect(retry,"activate",G_CALLBACK(rr_debug_gl_reinit_activate),NULL);
   g_signal_connect(stats,"activate",G_CALLBACK(rr_debug_gl_stats_activate),NULL);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),retry);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),stats);
   gtk_widget_show_all(menu);
   return menu;
}
static GtkWidget *rr_debug_menu_with_gl(void) {
   GtkWidget *gtk_debug_menu_button_new(void);
   GtkWidget *button=gtk_debug_menu_button_new();
   if(GTK_IS_MENU_BUTTON(button)) {
      GtkMenu *menu=gtk_menu_button_get_popup(GTK_MENU_BUTTON(button));
      if(GTK_IS_MENU(menu)) {
         GtkWidget *section=gtk_menu_item_new_with_label("OpenGL");
         gtk_menu_item_set_submenu(GTK_MENU_ITEM(section),rr_debug_gl_menu_new());
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
         gtk_menu_shell_append(GTK_MENU_SHELL(menu),section);
         gtk_widget_show_all(section);
         return button;
      }
   }
   /* A non-GtkMenuButton Debug implementation cannot be extended. Keep
    * diagnostics accessible without replacing its existing actions. */
   GtkWidget *fallback=gtk_menu_button_new();
   gtk_button_set_label(GTK_BUTTON(fallback),"OpenGL");
   gtk_menu_button_set_popup(GTK_MENU_BUTTON(fallback),rr_debug_gl_menu_new());
   if(rr_main_toolbar)
      gtk_box_pack_start(GTK_BOX(rr_main_toolbar),fallback,FALSE,FALSE,0);
   gtk_widget_show(fallback);
   return button;
}
/* Compact, noninteractive state indicator: it describes waterfall GPU
 * drawing, not generic OpenGL availability. Debug stays immediately left. */
static gboolean rr_gl_indicator_refresh(gpointer user_data) {
   GtkWidget *label = GTK_WIDGET(user_data);
   if (!GTK_IS_LABEL(label))
      return G_SOURCE_REMOVE;
   const unsigned state = rr_gtk_waterfall_gl_status();
   const char *caption = state == 2 ? "GL: GPU" :
                         state == 3 ? "GL: CPU" :
                         state == 1 ? "GL: idle" : "GL: N/A";
   const char *hint = state == 2 ?
      "Waterfall GPU rendering active" : state == 3 ?
      "Waterfall OpenGL unavailable or failed; CPU fallback in use" :
      state == 1 ? "OpenGL support loaded; no GPU waterfall frames yet" :
                   "Waterfall OpenGL support was not compiled";
   gtk_label_set_text(GTK_LABEL(label), caption);
   gtk_widget_set_tooltip_text(label, hint);
   return G_SOURCE_CONTINUE;
}
static void rr_gl_indicator_destroy(GtkWidget *widget, gpointer user_data) {
   (void)widget;
   g_source_remove(GPOINTER_TO_UINT(user_data));
}
static void rr_gl_indicator_add(GtkWidget *shell) {
   GtkWidget *label = gtk_label_new("GL: idle");
   gtk_widget_set_margin_start(label, 6);
   gtk_widget_set_margin_end(label, 6);
   gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
   gtk_box_pack_start(GTK_BOX(shell), label, FALSE, FALSE, 0);
   gtk_box_reorder_child(GTK_BOX(shell), label, 3);
   rr_gl_indicator_refresh(label);
   guint source = g_timeout_add_seconds(2, rr_gl_indicator_refresh, label);
   g_signal_connect(label, "destroy", G_CALLBACK(rr_gl_indicator_destroy),
                    GUINT_TO_POINTER(source));
}
extern time_t now;
extern GtkWidget *admin_tab, *config_tab, *chat_entry;
extern GtkWidget *init_admin_tab(void);
extern GtkWidget *init_log_tab(void);
extern bool chat_init(void);
extern bool cfg_fullscreen;
/* Bug report implementation shares the main-window snapshot and Debug menu. */
#include "gtk.bug-report.h"

/* Labels are separate widgets so the icon and hit target remain intact when the toolbar is compacted. The scroll viewport provides the usable width. */
/* Shared focus mode for the two routing editors. Keep presentation state
 * separate from audio graph state; this can be reused by other tabs later. */
typedef struct {
   GtkWidget *page, *toolbar, *canvas, *subtabs, *strip, *shell;
   gboolean tabs_visible, strip_no_show, shell_no_show, toolbar_no_show, was_fullscreen;
} rr_focus_state_t;
static rr_focus_state_t rr_focus;
static gboolean rr_focus_wm_transition;
static void auto_toolbar_apply(gboolean enabled);
/* The zoom bar and right-click menu operate the same per-page focus mode. */
static void rr_focus_zoom_icon(GtkWidget *page, gboolean focused) {
   if (!GTK_IS_WIDGET(page)) return;
   GtkWidget *button = g_object_get_data(G_OBJECT(page), "rr-focus-zoom-button");
   if (!GTK_IS_BUTTON(button)) return;
   GtkWidget *icon = gtk_image_new_from_icon_name(
      focused ? "view-restore-symbolic" : "view-fullscreen-symbolic",
      GTK_ICON_SIZE_BUTTON);
   gtk_button_set_image(GTK_BUTTON(button), icon);
   gtk_widget_show(icon);
   gtk_widget_set_tooltip_text(button,
      focused ? "Exit fullscreen focus mode" : "Fullscreen focus mode");
}

/* Recalculate the shared chat page after a Routing/SrvRouting focus
 * transition. The fullscreen WM event may resize the workspace later. */
extern void gtk_tabs_chat_layout_recheck(GtkNotebook *book);
static void rr_focus_leave(void) {
   if (!rr_focus.page) return;
   rr_focus_state_t old=rr_focus;
   memset(&rr_focus,0,sizeof(rr_focus));
   rr_focus_zoom_icon(old.page, FALSE);
   if (GTK_IS_WIDGET(old.toolbar)) {
      gtk_widget_set_no_show_all(old.toolbar,old.toolbar_no_show);
      gtk_widget_show(old.toolbar);
   }
   if (GTK_IS_NOTEBOOK(old.subtabs))
      gtk_notebook_set_show_tabs(GTK_NOTEBOOK(old.subtabs),old.tabs_visible);
   if (GTK_IS_WIDGET(old.strip)) {
      gtk_widget_set_no_show_all(old.strip,old.strip_no_show);
      gtk_widget_show(old.strip);
   }
   if (GTK_IS_WIDGET(old.shell)) {
      gtk_widget_set_no_show_all(old.shell,old.shell_no_show);
      gtk_widget_show(old.shell);
   }
   if (!old.was_fullscreen && GTK_IS_WINDOW(main_window)) {
      rr_focus_wm_transition=TRUE;
      gtk_window_unfullscreen(GTK_WINDOW(main_window));
   }
   /* Focus-mode exit must restore the normal auto-hide preference, not
    * resurrect the main toolbar over the newly revealed tab strip. */
   auto_toolbar_apply(cfg_get_bool("ui.auto-hide-toolbar", true));
   if (GTK_IS_NOTEBOOK(main_notebook))
      gtk_tabs_chat_layout_recheck(GTK_NOTEBOOK(main_notebook));
}
/* The patchbay canvas is stable, but the embedded schematic can be
 * replaced on page/revision changes. Resolve the visible stack child. */
static GtkWidget *rr_focus_active_canvas(GtkWidget *page) {
   GtkWidget *graph=g_object_get_data(G_OBJECT(page),"rr-focus-canvas");
   if (!GTK_IS_WIDGET(graph)) {
      return NULL;
   }
   GtkWidget *stack=gtk_widget_get_ancestor(graph,GTK_TYPE_STACK);
   if (GTK_IS_STACK(stack)) {
      GtkWidget *child=gtk_stack_get_visible_child(GTK_STACK(stack));
      GtkWidget *schematic=child?g_object_get_data(G_OBJECT(child),"rr-focus-canvas"):NULL;
      if (GTK_IS_WIDGET(schematic)) {
         return schematic;
      }
   }
   return graph;
}
static void rr_focus_enter(GtkWidget *page) {
   if (!GTK_IS_WIDGET(page) || !GTK_IS_WINDOW(main_window)) return;
   GtkWidget *toolbar=g_object_get_data(G_OBJECT(page),"rr-focus-toolbar");
   GtkWidget *canvas=rr_focus_active_canvas(page);
   if (!GTK_IS_WIDGET(toolbar) || !GTK_IS_WIDGET(canvas)) return;
   rr_focus_leave();
   GtkWidget *owner=gtk_widget_get_parent(page);
   GtkWidget *strip=GTK_IS_NOTEBOOK(main_notebook) ?
      g_object_get_data(G_OBJECT(main_notebook),"rr-tab-strip-widget"):NULL;
   GtkWidget *shell=g_object_get_data(G_OBJECT(main_window),"rr-main-toolbar-shell");
   GdkWindow *window=gtk_widget_get_window(main_window);
   rr_focus=(rr_focus_state_t){
      .page=page,.toolbar=toolbar,.canvas=canvas,
      .subtabs=GTK_IS_NOTEBOOK(owner)?owner:NULL,.strip=strip,.shell=shell,
      .tabs_visible=GTK_IS_NOTEBOOK(owner)?gtk_notebook_get_show_tabs(GTK_NOTEBOOK(owner)):FALSE,
      .strip_no_show=GTK_IS_WIDGET(strip)?gtk_widget_get_no_show_all(strip):FALSE,
      .shell_no_show=GTK_IS_WIDGET(shell)?gtk_widget_get_no_show_all(shell):FALSE,
      .toolbar_no_show=gtk_widget_get_no_show_all(toolbar),
      .was_fullscreen=window && (gdk_window_get_state(window)&GDK_WINDOW_STATE_FULLSCREEN)
   };
   if (GTK_IS_WIDGET(shell)) {
      gtk_widget_set_no_show_all(shell,TRUE);
      gtk_widget_hide(shell);
   }
   if (GTK_IS_WIDGET(strip)) {
      gtk_widget_set_no_show_all(strip,TRUE);
      gtk_widget_hide(strip);
   }
   if (GTK_IS_NOTEBOOK(owner)) gtk_notebook_set_show_tabs(GTK_NOTEBOOK(owner),FALSE);
   gtk_widget_set_no_show_all(toolbar,TRUE);
   gtk_widget_show(toolbar);
   if (!rr_focus.was_fullscreen) {
      rr_focus_wm_transition=TRUE;
      gtk_window_fullscreen(GTK_WINDOW(main_window));
   }
   rr_focus_zoom_icon(page, TRUE);
   gtk_widget_grab_focus(canvas);
}
static void rr_focus_menu_toggled(GtkCheckMenuItem *item,gpointer page) {
   if (gtk_check_menu_item_get_active(item)) rr_focus_enter(GTK_WIDGET(page));
   else if (rr_focus.page==page) rr_focus_leave();
}
void rr_gtk_routing_focus_append_menu(GtkWidget *menu,GtkWidget *page) {
   if (!GTK_IS_MENU_SHELL(menu) || !GTK_IS_WIDGET(page)) return;
   GtkWidget *item=gtk_check_menu_item_new_with_label("Fullscreen focus mode");
   gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item),rr_focus.page==page);
   g_signal_connect(item,"toggled",G_CALLBACK(rr_focus_menu_toggled),page);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu),item);
}
static void rr_focus_zoom_clicked(GtkButton *button, gpointer page) {
   (void)button;
   if (rr_focus.page == page) rr_focus_leave();
   else rr_focus_enter(GTK_WIDGET(page));
}
GtkWidget *rr_gtk_routing_focus_zoom_button(GtkWidget *page) {
   if (!GTK_IS_WIDGET(page)) return NULL;
   GtkWidget *button = gtk_button_new();
   gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(button, "Fullscreen focus mode");
   g_object_set_data(G_OBJECT(page), "rr-focus-zoom-button", button);
   g_signal_connect(button, "clicked", G_CALLBACK(rr_focus_zoom_clicked), page);
   rr_focus_zoom_icon(page, rr_focus.page == page);
   return button;
}
static gboolean rr_focus_motion(GtkWidget *widget,GdkEventMotion *event,gpointer page) {
   if (rr_focus.page!=page || rr_focus.canvas!=widget) return FALSE;
   if (event->y<=24.) gtk_widget_show(rr_focus.toolbar);
   else if (event->y>=72.) gtk_widget_hide(rr_focus.toolbar);
   return FALSE; /* Preserve the graph's pan/drag/zoom event handlers. */
}
static void rr_focus_schematic_menu(GtkWidget *menu,gpointer page) {
   const rrui_gtk_patch_menu_extension_t *show=g_object_get_data(
      G_OBJECT(page),"rr-routing-show-extension");
   if (show && show->append) {
      show->append(menu,show->user);
   }
   rr_gtk_routing_focus_append_menu(menu,GTK_WIDGET(page));
}
static void rr_focus_stack_changed(GObject *stack,GParamSpec *property,gpointer user) {
   (void)stack;
   (void)property;
   GtkWidget *page=GTK_WIDGET(user);
   GtkWidget *canvas=rr_focus_active_canvas(page);
   GtkWidget *graph=g_object_get_data(G_OBJECT(page),"rr-focus-canvas");
   if (!canvas) {
      return;
   }
   if (canvas!=graph && !g_object_get_data(G_OBJECT(canvas),"rr-focus-schematic-bound")) {
      g_object_set_data(G_OBJECT(canvas),"rr-focus-schematic-bound",GINT_TO_POINTER(1));
      gtk_widget_add_events(canvas,GDK_POINTER_MOTION_MASK);
      g_signal_connect_object(canvas,"motion-notify-event",
         G_CALLBACK(rr_focus_motion),page,G_CONNECT_AFTER);
      rrui_gtk_patch_menu_extension_t *extension=g_new0(rrui_gtk_patch_menu_extension_t,1);
      extension->append=rr_focus_schematic_menu;
      extension->user=page;
      g_object_set_data_full(G_OBJECT(canvas),"rrui-patch-menu-extension",extension,g_free);
   }
   if (rr_focus.page==page) {
      rr_focus.canvas=canvas;
      gtk_widget_grab_focus(canvas);
   }
}
/* Keep fullscreen under explicit F11/toolbar control. Escape remains
 * available to close menus and cancel edits without changing window mode. */
bool gui_fullscreen_toggle(void);
static void fullscreen_save_preference(gboolean fullscreen);
static gboolean fullscreen_request_pending;
static gboolean main_window_fullscreen_keys(GtkWidget *widget, GdkEventKey *event, gpointer unused) {
   (void)widget;
   (void)unused;
   if (event->keyval == GDK_KEY_F11) {
      if (rr_focus.page)
         rr_focus_leave();
      else
         gui_fullscreen_toggle();
      return TRUE;
   }
   return FALSE;
}
static void rr_focus_destroy(GtkWidget *page,gpointer unused) {
   (void)unused;
   if (rr_focus.page==page) rr_focus_leave();
}
static void rr_focus_page_changed(GtkNotebook *book,GtkWidget *page,guint index,gpointer unused) {
   (void)index; (void)unused;
   if (!rr_focus.page) return;
   if (GTK_WIDGET(book)==gtk_widget_get_parent(rr_focus.page) && page!=rr_focus.page)
      rr_focus_leave();
   else if (GTK_WIDGET(book)==main_notebook && page!=rr_focus.page &&
            !gtk_widget_is_ancestor(rr_focus.page,page))
      rr_focus_leave();
}
void rr_gtk_routing_focus_attach(GtkWidget *page,GtkWidget *toolbar,GtkWidget *canvas) {
   if (!GTK_IS_WIDGET(page)||!GTK_IS_WIDGET(toolbar)||!GTK_IS_WIDGET(canvas)) return;
   if (g_object_get_data(G_OBJECT(page),"rr-focus-attached")) return;
   g_object_set_data(G_OBJECT(page),"rr-focus-attached",GINT_TO_POINTER(1));
   g_object_set_data(G_OBJECT(page),"rr-focus-toolbar",toolbar);
   g_object_set_data(G_OBJECT(page),"rr-focus-canvas",canvas);
   g_signal_connect_object(canvas,"motion-notify-event",G_CALLBACK(rr_focus_motion),page,G_CONNECT_AFTER);
   g_signal_connect(page,"destroy",G_CALLBACK(rr_focus_destroy),NULL);
   GtkWidget *stack=gtk_widget_get_ancestor(canvas,GTK_TYPE_STACK);
   if (GTK_IS_STACK(stack)) {
      g_signal_connect_object(stack,"notify::visible-child",
         G_CALLBACK(rr_focus_stack_changed),page,0);
      rr_focus_stack_changed(G_OBJECT(stack),NULL,page);
   }
   GtkWidget *owner=gtk_widget_get_parent(page);
   if (GTK_IS_NOTEBOOK(owner) &&
       !g_object_get_data(G_OBJECT(owner),"rr-focus-switch-hook")) {
      g_signal_connect_after(owner,"switch-page",G_CALLBACK(rr_focus_page_changed),NULL);
      g_object_set_data(G_OBJECT(owner),"rr-focus-switch-hook",GINT_TO_POINTER(1));
   }
   if (GTK_IS_NOTEBOOK(main_notebook) &&
       !g_object_get_data(G_OBJECT(main_notebook),"rr-focus-switch-hook")) {
      g_signal_connect_after(main_notebook,"switch-page",G_CALLBACK(rr_focus_page_changed),NULL);
      g_object_set_data(G_OBJECT(main_notebook),"rr-focus-switch-hook",GINT_TO_POINTER(1));
   }
}
#define RR_TOOLBAR_ACTIONS 16
static GtkWidget *toolbar_action_labels[RR_TOOLBAR_ACTIONS];
static unsigned toolbar_action_count;
static bool toolbar_titles_visible;
static GtkWidget *toolbar_action_viewport;
/* Keep the main toolbar above the canvas without reserving vertical space.
 * The bottom tab/alert strip always remains in the workspace layout. */
static GtkWidget *auto_toolbar_shell, *auto_toolbar_host, *auto_toolbar_overlay;
static GtkWidget *auto_toolbar_edge;
static guint auto_toolbar_hide_id;
static gboolean auto_toolbar_enabled;
static gint64 auto_toolbar_last_hover_us;
/* Keep chrome last without disturbing the saved order of the panels. */
static void auto_toolbar_restack(void) {
   if (!GTK_IS_OVERLAY(auto_toolbar_overlay)) {
      return;
   }
   GtkOverlay *overlay = GTK_OVERLAY(auto_toolbar_overlay);
   GtkWidget *edge = GTK_IS_WIDGET(auto_toolbar_edge) &&
      gtk_widget_get_parent(auto_toolbar_edge) == auto_toolbar_overlay ? auto_toolbar_edge : NULL;
   GtkWidget *shell = GTK_IS_WIDGET(auto_toolbar_shell) &&
      gtk_widget_get_parent(auto_toolbar_shell) == auto_toolbar_overlay ? auto_toolbar_shell : NULL;
   GList *children = gtk_container_get_children(GTK_CONTAINER(overlay));
   GList *last = g_list_last(children);
   const gboolean ordered = last && last->data == (shell ? shell : edge) &&
      (!shell || !edge || (last->prev && last->prev->data == edge));
   g_list_free(children);
   if (!ordered) {
      if (edge) {
         gtk_overlay_reorder_overlay(overlay, edge, -1);
      }
      if (shell) {
         gtk_overlay_reorder_overlay(overlay, shell, -1);
      }
   }
}
static void auto_toolbar_overlay_allocated(GtkWidget *widget, GtkAllocation *allocation, gpointer unused) {
   (void)widget;
   (void)allocation;
   (void)unused;
   auto_toolbar_restack();
}
/* Poll while revealed: GTK crossing events can be lost when moving from a
 * toolbar child to its overlay, and modal popovers can temporarily grab the
 * pointer. A one-shot leave timer otherwise leaves the toolbar up forever. */
static gboolean auto_toolbar_pointer_inside(void) {
   if (!GTK_IS_WIDGET(auto_toolbar_shell) || !GTK_IS_WINDOW(main_window)) return FALSE;
   GdkWindow *window = gtk_widget_get_window(main_window);
   if (!window) return FALSE;
   GdkDisplay *display = gdk_window_get_display(window);
   GdkSeat *seat = display ? gdk_display_get_default_seat(display) : NULL;
   GdkDevice *pointer = seat ? gdk_seat_get_pointer(seat) : NULL;
   gint x = -1, y = -1, left = 0, top = 0;
   if (!pointer || !gtk_widget_translate_coordinates(auto_toolbar_shell,
           main_window, 0, 0, &left, &top))
      return FALSE;
   gdk_window_get_device_position(window, pointer, &x, &y, NULL);
   return x >= left && x < left + gtk_widget_get_allocated_width(auto_toolbar_shell) &&
          y >= top && y < top + gtk_widget_get_allocated_height(auto_toolbar_shell);
}
static gboolean auto_toolbar_hide_poll(gpointer unused) {
   (void)unused;
   if (!auto_toolbar_enabled || rr_focus.page || !GTK_IS_WIDGET(auto_toolbar_shell) ||
       !gtk_widget_get_visible(auto_toolbar_shell)) {
      auto_toolbar_hide_id = 0;
      return G_SOURCE_REMOVE;
   }
   auto_toolbar_restack();
   if (auto_toolbar_pointer_inside()) {
      auto_toolbar_last_hover_us = g_get_monotonic_time();
   } else if (!gtk_grab_get_current() &&
              g_get_monotonic_time() - auto_toolbar_last_hover_us >= 750 * G_TIME_SPAN_MILLISECOND) {
      gtk_widget_hide(auto_toolbar_shell);
      auto_toolbar_hide_id = 0;
      return G_SOURCE_REMOVE;
   }
   return G_SOURCE_CONTINUE;
}
static void auto_toolbar_show(void) {
   if (!auto_toolbar_enabled || rr_focus.page || !GTK_IS_WIDGET(auto_toolbar_shell)) return;
   /* A hidden toolbar can retain the previous connection label until the
    * 500ms polling fallback runs. Refresh from connman synchronously before
    * its first visible frame, including after tab/fullscreen transitions. */
   rr_connect_button_update_all(0);
   auto_toolbar_last_hover_us = g_get_monotonic_time();
   gtk_widget_show(auto_toolbar_shell);
   auto_toolbar_restack();
   if (!auto_toolbar_hide_id)
      auto_toolbar_hide_id = g_timeout_add(160, auto_toolbar_hide_poll, NULL);
}
static gboolean auto_toolbar_edge_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer unused) {
   (void)widget; (void)event; (void)unused;
   auto_toolbar_show();
   return FALSE;
}
static gboolean auto_toolbar_shell_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer unused) {
   (void)widget; (void)event; (void)unused;
   auto_toolbar_last_hover_us = g_get_monotonic_time();
   return FALSE;
}
static gboolean auto_toolbar_shell_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer unused) {
   (void)widget; (void)unused;
   if (event->detail != GDK_NOTIFY_INFERIOR)
      auto_toolbar_last_hover_us = g_get_monotonic_time();
   return FALSE;
}
static void auto_toolbar_apply(gboolean enabled) {
   if (!GTK_IS_WIDGET(auto_toolbar_shell) || !GTK_IS_WIDGET(auto_toolbar_host) ||
       !GTK_IS_OVERLAY(auto_toolbar_overlay)) return;
   if (auto_toolbar_hide_id) {
      g_source_remove(auto_toolbar_hide_id);
      auto_toolbar_hide_id = 0;
   }
   GtkWidget *parent = gtk_widget_get_parent(auto_toolbar_shell);
   GtkWidget *destination = enabled ? auto_toolbar_overlay : auto_toolbar_host;
   if (parent != destination) {
      g_object_ref(auto_toolbar_shell);
      if (GTK_IS_CONTAINER(parent)) gtk_container_remove(GTK_CONTAINER(parent), auto_toolbar_shell);
      if (enabled) {
         gtk_overlay_add_overlay(GTK_OVERLAY(auto_toolbar_overlay), auto_toolbar_shell);
         gtk_widget_set_halign(auto_toolbar_shell, GTK_ALIGN_FILL);
         gtk_widget_set_valign(auto_toolbar_shell, GTK_ALIGN_START);
      } else {
         gtk_box_pack_start(GTK_BOX(auto_toolbar_host), auto_toolbar_shell, FALSE, FALSE, 0);
      }
      g_object_unref(auto_toolbar_shell);
   }
   auto_toolbar_enabled = enabled;
   if (GTK_IS_WIDGET(auto_toolbar_edge)) {
      gtk_widget_set_no_show_all(auto_toolbar_edge, enabled ? FALSE : TRUE);
      gtk_widget_set_visible(auto_toolbar_edge, enabled && !rr_focus.page);
   }
   gtk_widget_set_no_show_all(auto_toolbar_shell, enabled);
   if (enabled) {
      auto_toolbar_restack();
      gtk_widget_hide(auto_toolbar_shell);
   } else {
      rr_connect_button_update_all(0);
      gtk_widget_show_all(auto_toolbar_shell);
   }
}
static GtkWidget *panels_button;
static GtkWidget *rooms_toolbar_button, *admin_toolbar_button;
static GtkWidget *fullscreen_toolbar_button;
static void main_toolbar_fullscreen_refresh(gboolean fullscreen) {
   if (!GTK_IS_BUTTON(fullscreen_toolbar_button)) return;
   GtkWidget *icon = fullscreen ?
      gtk_image_new_from_icon_name("view-restore-symbolic", GTK_ICON_SIZE_BUTTON) :
      rr_icon_new("fullscreen");
   gtk_button_set_image(GTK_BUTTON(fullscreen_toolbar_button), icon);
   gtk_widget_show(icon);
   gtk_widget_set_tooltip_text(fullscreen_toolbar_button,
      fullscreen ? "Exit fullscreen (F11)" : "Enter fullscreen (F11)");
}
static void main_toolbar_fullscreen_clicked(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   if (rr_focus.page)
      rr_focus_leave();
   else
      gui_fullscreen_toggle();
}

extern void gtk_webcam_show(bool show);

static void toolbar_titles_update(int available) {
   if (!GTK_IS_WIDGET(rr_main_toolbar) || available <= 0) {
      return;
   }
   bool show = !cfg_get_bool("ui.status.collapse-buttons", true);

   if (show) {
      int minimum = 0, natural = 0;
      gtk_widget_get_preferred_width(rr_main_toolbar, &minimum, &natural);

      /* In compact mode, calculate the extra width of all labels; while expanded, the preferred width already includes them. */
      if (!toolbar_titles_visible) {
         for (unsigned i = 0; i < toolbar_action_count; ++i) {
            GtkWidget *label = toolbar_action_labels[i];

            if (!label) {
               continue;
            }
            PangoLayout *layout = gtk_widget_create_pango_layout(label, gtk_label_get_text(GTK_LABEL(label)));
            int width = 0;
            pango_layout_get_pixel_size(layout, &width, NULL);
            g_object_unref(layout);
            natural += width + 6;
         }
      }
      show = available >= natural + 8;
   }

   if (show == toolbar_titles_visible) {
      return;
   }
   toolbar_titles_visible = show;

   for (unsigned i = 0; i < toolbar_action_count; ++i) {
      GtkWidget *label = toolbar_action_labels[i];

      if (label) {
         if (show) {
            gtk_widget_show(label);
         } else {
            gtk_widget_hide(label);
         }
      }
   }
}

static void toolbar_viewport_size_allocate(GtkWidget *widget, GtkAllocation *allocation, gpointer unused) {
   (void)widget;
   (void)unused;
   toolbar_titles_update(allocation->width);
}

static int cfg_ui_gtk_main_tabstrip = GTK_POS_BOTTOM; // module-local
/* Ignore transient WM state notifications while the initial fullscreen
 * request and window placement are being negotiated. */
static gboolean fullscreen_startup_settled;
/* fullscreen_request_pending is declared above for the window-state handler. */
static gboolean fullscreen_window_state(GtkWidget *widget, GdkEventWindowState *event, gpointer unused);
extern bool cfg_ui_gtk_vfo_on_top; // Defined by the rrclient host.
extern bool cfg_fullscreen;

void frontend_gtk_config_refresh(const char *key) {
   (void)key;
   cfg_fullscreen = cfg_get_bool("ui.full-screen", false);
   main_toolbar_fullscreen_refresh(cfg_fullscreen);
   if (GTK_IS_WIDGET(auto_toolbar_shell) &&
       auto_toolbar_enabled != cfg_get_bool("ui.auto-hide-toolbar", true))
      auto_toolbar_apply(cfg_get_bool("ui.auto-hide-toolbar", true));

   if (toolbar_action_viewport) {
      toolbar_titles_update(gtk_widget_get_allocated_width(toolbar_action_viewport));
   }
   g_log("RustyRig-GTK", G_LOG_LEVEL_MESSAGE, "Effective startup setting ui.full-screen=%s (raw=%s)", cfg_fullscreen ? "true" : "false",
         cfg_get("ui.full-screen") ? cfg_get("ui.full-screen") : "(absent)");
   cfg_ui_gtk_vfo_on_top = cfg_get_bool("ui.gtk.vfo-on-top", true);
   const char *tabstrip = cfg_get("ui.gtk.main-tabstrip");

   if (tabstrip && strcasecmp(tabstrip, "left") == 0) {
      cfg_ui_gtk_main_tabstrip = GTK_POS_LEFT;
   } else if (tabstrip && strcasecmp(tabstrip, "right") == 0) {
      cfg_ui_gtk_main_tabstrip = GTK_POS_RIGHT;
   } else if (tabstrip && strcasecmp(tabstrip, "top") == 0) {
      cfg_ui_gtk_main_tabstrip = GTK_POS_TOP;
   } else {
      cfg_ui_gtk_main_tabstrip = GTK_POS_BOTTOM;
   }
}

bool frontend_gtk_config_refresh_cb(const char *key) {
   gboolean previous = cfg_fullscreen;
   frontend_gtk_config_refresh(key);

   if (GTK_IS_WINDOW(main_window)) {
      if (previous != cfg_fullscreen) {
         /* Don't let a late WM event overwrite this newly requested value. */
         fullscreen_request_pending = TRUE;
         if (cfg_fullscreen) {
            gtk_window_fullscreen(GTK_WINDOW(main_window));
         } else {
            gtk_window_unfullscreen(GTK_WINDOW(main_window));
         }
      }
      gtk_css_apply_cfg();
      gtk_ui_zoom_recheck();
   }

   return true;
}

void set_combo_box_text_active_by_string(GtkComboBoxText *combo, const char *text) {
   if (!combo || !text) {
      return;
   }
   GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
   GtkTreeIter iter;
   int index = 0;

   if (gtk_tree_model_get_iter_first(model, &iter)) {
      do {
         gchar *str = NULL;
         gtk_tree_model_get(model, &iter, 0, &str, -1);

         if (str && strcasecmp(str, text) == 0) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), index);
            g_free(str);

            return;
         }
         g_free(str);
         index++;
      } while (gtk_tree_model_iter_next(model, &iter));
   }
}

void update_connection_button(int connected, GtkWidget *btn) {
   if (!btn) {
      return;
   }
   GtkStyleContext *ctx = gtk_widget_get_style_context(btn);

   if (!ctx) {
      return;
   }

   if (connected == 1) {
      gtk_button_set_label(GTK_BUTTON(btn), "Online");
      gtk_style_context_remove_class(ctx, "conn-idle");
      gtk_style_context_remove_class(ctx, "conn-pending");
      gtk_style_context_add_class(ctx, "conn-active");
   } else if (connected == 0) {
      gtk_button_set_label(GTK_BUTTON(btn), "Offline");
      gtk_style_context_add_class(ctx, "conn-idle");
      gtk_style_context_remove_class(ctx, "conn-active");
      gtk_style_context_remove_class(ctx, "conn-pending");
   } else if (connected == -1) {
      gtk_button_set_label(GTK_BUTTON(btn), "WAIT");
      gtk_style_context_add_class(ctx, "conn-pending");
      gtk_style_context_remove_class(ctx, "conn-active");
      gtk_style_context_remove_class(ctx, "conn-idle");
   }
}

static gboolean fullscreen_later(gpointer data) {
   (void)data;

   /* cfg_fullscreen is already the requested initial state; toggling here used to unfullscreen the window and flip the setting to false. */
   if (main_window && cfg_fullscreen) {
      gtk_window_fullscreen(GTK_WINDOW(main_window));
      gtk_ui_zoom_recheck();
   }

   return G_SOURCE_REMOVE;
}

/* Report the state the window manager actually applied, not just our fullscreen request. Run once after startup for release diagnostics. */
static gboolean fullscreen_startup_check(gpointer unused) {
   (void)unused;

   if (!main_window || !gtk_widget_get_window(main_window)) {
      return G_SOURCE_REMOVE;
   }
   GdkWindowState state = gdk_window_get_state(gtk_widget_get_window(main_window));
   bool actual = (state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
   g_log("RustyRig-GTK", cfg_fullscreen && !actual ? G_LOG_LEVEL_WARNING : G_LOG_LEVEL_MESSAGE,
         "Startup window state: requested_fullscreen=%s actual_fullscreen=%s maximized=%s", cfg_fullscreen ? "yes" : "no", actual ? "yes" : "no",
         (state & GDK_WINDOW_STATE_MAXIMIZED) ? "yes" : "no");
   fullscreen_startup_settled = TRUE;
   return G_SOURCE_REMOVE;
}

static gboolean on_focus_in(GtkWidget *widget, GdkEventFocus *event, gpointer user_data) {
   if (!widget) {
      return FALSE;
   }
   gtk_window_set_urgency_hint(GTK_WINDOW(widget), FALSE);
   /* A lightweight marker lets user-submitted profiling logs correlate
    * compositor focus changes with audio underruns and W/F reconnects. */
   Log(LOG_DEBUG, "profiling.gtk", "window-focus in");
   if (cfg_get_bool("profiling.gtk.window-focus", false)) {
      rr_gtk_profile_metric("window-focus", "in");
   }

   return FALSE;
}

static gboolean on_focus_out(GtkWidget *widget, GdkEventFocus *event, gpointer unused) {
   (void)widget;
   (void)event;
   (void)unused;
   Log(LOG_DEBUG, "profiling.gtk", "window-focus out");
   if (cfg_get_bool("profiling.gtk.window-focus", false)) {
      rr_gtk_profile_metric("window-focus", "out");
   }
   return FALSE;
}

// Map plain Y/N (and y/n) keys to the dialog's Yes/No responses
static gboolean on_confirm_dialog_key(GtkWidget *widget, GdkEventKey *ev, gpointer data) {
   if (!widget || !ev) {
      return FALSE;
   }

   switch (ev->keyval) {
      case 'y':
      case 'Y': {
         gtk_dialog_response(GTK_DIALOG(widget), GTK_RESPONSE_YES);

         return TRUE;
      }

      case 'n':
      case 'N': {
         gtk_dialog_response(GTK_DIALOG(widget), GTK_RESPONSE_NO);

         return TRUE;
      }
   }

   return FALSE;
}

bool ui_confirm_dialog(GtkWindow *parent, const char *message) {
   if (!message) {
      return false;
   }

   GtkWidget *dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "%s", message);
   /* Keep confirmation prompts in the middle of the display even when the parent is a tab or a partially off-screen window. */
   gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER);
   /* Quit confirmation must remain accessible even if another utility dialog has an always-on-top hint. Transient/modal alone cannot guarantee that. */
   gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
   gtk_window_set_type_hint(GTK_WINDOW(dialog), GDK_WINDOW_TYPE_HINT_DIALOG);
   /* Keep the confirmation above independent always-on-top floating windows. Some WMs do not rank two keep-above windows according to transient order.
    * Temporarily suspend those hints for the lifetime of the modal prompt. */
   GList *top_windows = gtk_window_list_toplevels();
   GList *demoted = NULL;

   for (GList *it = top_windows; it; it = it->next) {
      GtkWidget *window = it->data;
      GdkWindow *gdk_window = GTK_IS_WINDOW(window) ? gtk_widget_get_window(window) : NULL;

      if (window != dialog && gdk_window && gtk_widget_get_visible(window) && (gdk_window_get_state(gdk_window) & GDK_WINDOW_STATE_ABOVE)) {
         gtk_window_set_keep_above(GTK_WINDOW(window), FALSE);
         demoted = g_list_prepend(demoted, g_object_ref(window));
      }
   }

   g_list_free(top_windows);
   /* Floating panels are GTK overlay children, not separate toplevels.
    * Keep the confirmation unobstructed without changing persisted panel state. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_MODAL, TRUE);
   g_signal_connect(dialog, "key-press-event", G_CALLBACK(on_confirm_dialog_key), NULL);
   gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_YES);
   gtk_widget_show(dialog);
   gtk_window_present(GTK_WINDOW(dialog));
   gboolean confirmed = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_YES;
   gtk_widget_destroy(dialog);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_MODAL, FALSE);

   for (GList *it = demoted; it; it = it->next) {
      GtkWidget *window = it->data;

      if (GTK_IS_WINDOW(window)) {
         gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
      }
      g_object_unref(window);
   }

   g_list_free(demoted);

   return confirmed;
}

static gboolean on_window_delete(GtkWidget *widget, GdkEvent *event, gpointer data) {
   (void)widget;
   (void)event;
   (void)data;
   event_emit("client.quit.request", NULL, NULL);

   return TRUE; // core handles shutdown after GTK confirmation
}

static GtkWidget *rr_client_overlay;
/* Keep this independent of panel close/minimize state: manual hiding survives leaving Status/Log until the operator toggles it back. */
/* The right-hand Panels button is a live registry, not a global hide
 * switch. Build it on each opening so script-created and closed panels
 * are represented without stale GtkWidget pointers. */
typedef struct {
   char *id, *title, *location;
   gboolean visible;
} MainPanelEntry;
static void main_panel_entry_free(gpointer value) {
   MainPanelEntry *entry = value;
   g_free(entry->id);
   g_free(entry->title);
   g_free(entry->location);
   g_free(entry);
}
static void main_panel_collect(const char *id, const char *title, gboolean visible, const char *location, gpointer user) {
   GPtrArray *panels = user;
   MainPanelEntry *entry = g_new0(MainPanelEntry, 1);
   entry->id = g_strdup(id);
   entry->title = g_strdup(title && *title ? title : id);
   entry->location = g_strdup(location);
   entry->visible = visible;
   g_ptr_array_add(panels, entry);
}
static gint main_panel_compare(gconstpointer a, gconstpointer b) {
   const MainPanelEntry *left = *(MainPanelEntry *const *)a;
   const MainPanelEntry *right = *(MainPanelEntry *const *)b;
   return g_utf8_collate(left->title, right->title);
}
static unsigned main_panel_category(const char *id) {
   if (g_str_has_prefix(id, "soundboard") || g_str_has_prefix(id, "audio") || !g_strcmp0(id, "volume") || g_str_has_prefix(id, "volume-") ||
       g_str_has_prefix(id, "af-") || g_str_has_prefix(id, "rf-") || g_str_has_prefix(id, "rig-") || g_str_has_prefix(id, "fm-") ||
       g_str_has_prefix(id, "kiwi") || !strcmp(id, "channel-memories")) {
      return 0;
   }
   if (g_str_has_prefix(id, "script")) {
      return 1;
   }
   if (g_str_has_prefix(id, "server") || g_str_has_prefix(id, "tls-") || g_str_has_prefix(id, "connecting") || g_str_has_prefix(id, "supervision")) {
      return 2;
   }
   if (g_str_has_prefix(id, "client-") || g_str_has_prefix(id, "remote-") || g_str_has_prefix(id, "file-")) {
      return 3;
   }
   return 5; /* Other Panels; index 4 is reserved for Window Tools. */
}
/* The four-square window manager is a persistent popover. Its controls
 * stay interactive until Escape, outside-click or notebook switch. */
typedef void (*MainPanelAction)(GtkWidget *, gpointer);
static GtkWidget *main_panels_popover;
static GtkWidget *main_panel_popover_button(GtkWidget *parent,const char *label,
      MainPanelAction callback,const char *id,const char *location) {
   GtkWidget *item=gtk_button_new_with_label(label);
   gtk_button_set_relief(GTK_BUTTON(item),GTK_RELIEF_NONE);
   gtk_widget_set_halign(item,GTK_ALIGN_FILL);
   if(id)g_object_set_data_full(G_OBJECT(item),"rr-panel-id",g_strdup(id),g_free);
   if(location)g_object_set_data_full(G_OBJECT(item),"rr-panel-location",
                                      g_strdup(location),g_free);
   g_signal_connect(item,"clicked",G_CALLBACK(callback),NULL);
   gtk_box_pack_start(GTK_BOX(parent),item,FALSE,FALSE,0);
   return item;
}
static void main_panel_visibility(GtkWidget *item, gpointer unused) {
   (void)unused;
   const char *id = g_object_get_data(G_OBJECT(item), "rr-panel-id");
   if (id) {
      rr_floating_panel_set_visible_named(id, FALSE);
   }
}
static void main_panel_reveal(GtkWidget *item, gpointer unused) {
   (void)unused;
   const char *id = g_object_get_data(G_OBJECT(item), "rr-panel-id");
   if (id) {
      rr_floating_panel_reveal_named(id);
   }
}
static void main_panel_view_visibility(GtkToggleButton *item, gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"rr-panel-id");
   GtkWidget *origin=g_object_get_data(G_OBJECT(item),"rr-panel-origin-page");
   if(id && GTK_IS_WIDGET(origin))
      rr_floating_panel_set_visible_in_page(id,
         gtk_toggle_button_get_active(item),origin);
}
static void main_panel_stacking(GtkWidget *item,gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"rr-panel-id");
   const char *action=g_object_get_data(G_OBJECT(item),"rr-panel-stack-action");
   if(id && action) rr_floating_panel_stack_named(id,action);
}
static void main_panel_move(GtkWidget *item, gpointer unused) {
   (void)unused;
   const char *id = g_object_get_data(G_OBJECT(item), "rr-panel-id");
   const char *where = g_object_get_data(G_OBJECT(item), "rr-panel-location");
   if (id && where) {
      rr_floating_panel_set_visible_named(id, TRUE);
      rr_floating_panel_move_named(id, where, -1, -1);
   }
}
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
/* GTK Debug Settings and the Window Tools launcher share the same panel. */
void gtk_resource_meter_present(void) {
   rr_resource_meter_show();
}
#endif

static void main_panel_open_tool(GtkWidget *item, gpointer unused) {
   (void)unused;
   const char *action = g_object_get_data(G_OBJECT(item), "rr-panel-id");
   if (!action) {
      return;
   }
   if (!strcmp(action, "new-vfo")) {
      gtk_vfo_instance_add();
   } else if (!strcmp(action, "new-rf")) {
      gtk_rf_instance_add();
   } else if (!strcmp(action, "new-af")) {
      gtk_af_instance_add();
   } else if (!strcmp(action, "new-sticky-note")) {
      gtk_note_new_dialog();
   } else if (!strcmp(action, "client-help")) {
      gtk_help_show();
   } else if (!strcmp(action, "window-state")) {
      gtk_config_show_window_state();
   } else if (!strcmp(action, "scripts")) {
      gtk_scripts_open();
   } else if (!strcmp(action, "scripts-debugger")) {
      gtk_scripts_debug_open();
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
   } else if (!strcmp(action, "process-meter")) {
      rr_resource_meter_show();
#endif
   } else if (!strcmp(action, "server-setup") || !strcmp(action, "client-setup")) {
      dict *request = dict_new();
      if (request) {
         dict_add(request, "scope", !strcmp(action, "server-setup") ? "server" : "client");
         dict_add(request, "profile", "");
         event_emit_dict("client.setup.wizard.open", NULL, request);
         dict_free(request);
      }
   } else if (!strcmp(action, "serverpick")) {
      gtk_show_server_chooser();
   } else if (!strcmp(action, "fm-mode")) {
      fm_dialog_show();
   } else if (!strcmp(action, "channel-memories")) {
      gtk_channel_presets_show();
   } else if (!strcmp(action, "webcam")) {
      gtk_webcam_show(true);
   } else if (!strcmp(action, "explorer")) {
      event_emit("client.resources.open", NULL, NULL);
   } else if (!strcmp(action, "sdr-directory")) {
      event_emit("client.receiver-directory.show", NULL, NULL);
   } else if (!strcmp(action, "client-recordings")) {
      event_emit("client.recordings.open", NULL, NULL);
   } else if (!strcmp(action, "remote-files")) {
      event_emit("client.files.open", NULL, NULL);
   } else if (!strcmp(action, "audio")) {
      gtk_audio_graph_present();
   }
}
/* Three-state appearance selector, shared across Windows and Linux GTK.
 * The embedded button handles its own click: unlike GtkMenuItem::activate,
 * it doesn't dismiss the parent Panels menu. */
static const char *main_appearance_mode(void) {
   const char *mode = cfg_get("ui.gtk.appearance");
   if (mode && (!g_ascii_strcasecmp(mode, "dark") || !g_ascii_strcasecmp(mode, "light"))) {
      return !g_ascii_strcasecmp(mode, "dark") ? "dark" : "light";
   }
   return "system";
}
/* Shared with Config > Theme: empty override delegates to GTK's theme.
 * Windows defaults are configured in defconfig, never hard-coded here. */
void rr_gtk_appearance_apply(void) {
   GtkSettings *settings = gtk_settings_get_default();
   if (!settings) return;
   const char *mode = main_appearance_mode();
   gboolean dark = !strcmp(mode, "dark");
#ifdef _WIN32
   extern bool is_windows_dark_mode(void);
   if (!strcmp(mode, "system")) dark = is_windows_dark_mode();
#else
   if (!strcmp(mode, "system")) {
      gtk_settings_reset_property(settings, "gtk-theme-name");
      gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme");
      return;
   }
#endif
   const char *theme = cfg_get(dark ? "ui.gtk.theme.dark" : "ui.gtk.theme");
   g_object_set(settings, "gtk-application-prefer-dark-theme", dark, NULL);
   if (theme && *theme)
      g_object_set(settings, "gtk-theme-name", theme, NULL);
   else
      gtk_settings_reset_property(settings, "gtk-theme-name");
}
/* The four-squares Panels menu can place several existing windows into the
 * current view in one operation. Keep this a deliberate action: merely
 * listing a launcher must not instantiate diagnostic widgets (CPU meter). */
static void main_panel_bulk_set_all(GtkButton *button,gpointer data) {
   GPtrArray *checks=data;
   const gboolean active=GPOINTER_TO_INT(
       g_object_get_data(G_OBJECT(button),"rr-bulk-select"))!=0;
   for(guint i=0;i<checks->len;i++)
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(
          g_ptr_array_index(checks,i)),active);
}
static void main_panel_bulk_selection_changed(GtkToggleButton *button,
                                              gpointer user) {
   (void)button;
   GtkWidget *dialog=user;
   GPtrArray *checks=g_object_get_data(G_OBJECT(dialog),"rr-bulk-checks");
   guint count=0;
   for(guint i=0;checks && i<checks->len;i++)
      count+=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(
          g_ptr_array_index(checks,i)))!=FALSE;
   gtk_widget_set_sensitive(gtk_dialog_get_widget_for_response(
       GTK_DIALOG(dialog),GTK_RESPONSE_ACCEPT),count>0);
   gtk_widget_set_sensitive(gtk_dialog_get_widget_for_response(
       GTK_DIALOG(dialog),GTK_RESPONSE_APPLY),count>0);
   GtkWidget *status=g_object_get_data(G_OBJECT(dialog),"rr-bulk-status");
   if(status) {
      char *text=g_strdup_printf("%u selected",count);
      gtk_label_set_text(GTK_LABEL(status),text);
      g_free(text);
   }
}
static void main_panel_bulk_open(GtkWidget *item,gpointer unused) {
   (void)unused;
   /* The chooser is a separate modal surface; dismiss its parent popover. */
   if(main_panels_popover)
      gtk_popover_popdown(GTK_POPOVER(main_panels_popover));
   /* Preserve the originating tab across deferred menu activation and
    * the dialog's nested GTK event loop. */
   GtkWidget *origin=g_object_get_data(G_OBJECT(item),"rr-panel-origin-page");
   if(!GTK_IS_NOTEBOOK(main_notebook) || !GTK_IS_WIDGET(origin) ||
      gtk_notebook_page_num(GTK_NOTEBOOK(main_notebook),origin)<0)
      return;
   GPtrArray *panels=g_ptr_array_new_with_free_func(main_panel_entry_free);
   rr_floating_panel_foreach(main_panel_collect,panels);
   g_ptr_array_sort(panels,main_panel_compare);

   GtkWidget *dialog=gtk_dialog_new_with_buttons(
       "Panel Visibility",
       GTK_IS_WINDOW(main_window)?GTK_WINDOW(main_window):NULL,
       GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
       "_Cancel",GTK_RESPONSE_CANCEL,
       "Show _here",GTK_RESPONSE_ACCEPT,
       "Show _only here",GTK_RESPONSE_APPLY,NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog),360,-1);
   GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   gtk_container_set_border_width(GTK_CONTAINER(area),12);
   gtk_box_set_spacing(GTK_BOX(area),8);
   GtkWidget *hint=gtk_label_new(
       "Select windows to show in this tab. Show only here also hides "
       "them in other tabs, including remembered ones and new tabs.");
   gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
   gtk_label_set_xalign(GTK_LABEL(hint),0);
   gtk_box_pack_start(GTK_BOX(area),hint,FALSE,FALSE,0);

   GPtrArray *checks=g_ptr_array_new();
   g_object_set_data(G_OBJECT(dialog),"rr-bulk-checks",checks);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                  GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_scrolled_window_set_propagate_natural_height(
       GTK_SCROLLED_WINDOW(scroll),TRUE);
   gtk_scrolled_window_set_min_content_height(
       GTK_SCROLLED_WINDOW(scroll),100);
   gtk_scrolled_window_set_max_content_height(
       GTK_SCROLLED_WINDOW(scroll),420);
   GtkWidget *list=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   gtk_container_add(GTK_CONTAINER(scroll),list);
   gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,0);

   for(guint i=0;i<panels->len;i++) {
      MainPanelEntry *panel=g_ptr_array_index(panels,i);
      char *label=g_strdup_printf("%s%s",panel->title,
          panel->visible?"":" (hidden)");
      GtkWidget *check=gtk_check_button_new_with_label(label);
      g_free(label);
      g_object_set_data(G_OBJECT(check),"rr-panel-id",panel->id);
      gtk_widget_set_tooltip_text(check,panel->id);
      gtk_box_pack_start(GTK_BOX(list),check,FALSE,FALSE,0);
      g_ptr_array_add(checks,check);
      g_signal_connect(check,"toggled",
          G_CALLBACK(main_panel_bulk_selection_changed),dialog);
   }
   if(!panels->len) {
      GtkWidget *empty=gtk_label_new(
          "No windows have been opened yet. Use the Panels menu to open one.");
      gtk_label_set_line_wrap(GTK_LABEL(empty),TRUE);
      gtk_box_pack_start(GTK_BOX(list),empty,FALSE,FALSE,0);
   } else {
      GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
      GtkWidget *all=gtk_button_new_with_label("Select all");
      GtkWidget *none=gtk_button_new_with_label("Clear selection");
      g_object_set_data(G_OBJECT(all),"rr-bulk-select",GINT_TO_POINTER(1));
      g_signal_connect(all,"clicked",G_CALLBACK(main_panel_bulk_set_all),checks);
      g_signal_connect(none,"clicked",G_CALLBACK(main_panel_bulk_set_all),checks);
      gtk_box_pack_start(GTK_BOX(actions),all,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(actions),none,FALSE,FALSE,0);
      GtkWidget *count=gtk_label_new("0 selected");
      gtk_widget_set_hexpand(count,TRUE);
      gtk_label_set_xalign(GTK_LABEL(count),1);
      g_object_set_data(G_OBJECT(dialog),"rr-bulk-status",count);
      gtk_box_pack_end(GTK_BOX(actions),count,FALSE,FALSE,0);
      gtk_box_pack_start(GTK_BOX(area),actions,FALSE,FALSE,0);
   }
   main_panel_bulk_selection_changed(NULL,dialog);
   gtk_widget_show_all(dialog);

   const gint response=gtk_dialog_run(GTK_DIALOG(dialog));
   if(response==GTK_RESPONSE_ACCEPT || response==GTK_RESPONSE_APPLY) {
      GPtrArray *ids=g_ptr_array_new();
      for(guint i=0;i<checks->len;i++) {
         GtkWidget *check=g_ptr_array_index(checks,i);
         if(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)))
            g_ptr_array_add(ids,g_object_get_data(G_OBJECT(check),
                                                 "rr-panel-id"));
      }
      if(ids->len)
         rr_floating_panels_show_in_page(
              (const char *const *)ids->pdata,ids->len,
              response==GTK_RESPONSE_APPLY,origin);
      g_ptr_array_unref(ids);
   }
   gtk_widget_destroy(dialog);
   g_ptr_array_unref(checks);
   g_ptr_array_unref(panels);
}
static gboolean main_panel_action_idle(gpointer data) {
   GtkWidget *item = GTK_WIDGET(data);
   MainPanelAction *callback = g_object_get_data(G_OBJECT(item), "rr-panel-callback");
   if (callback && *callback) {
      (*callback)(item, NULL);
   }
   return G_SOURCE_REMOVE;
}

static void main_panel_action_later(GtkWidget *item, gpointer unused) {
   (void)unused;
   g_idle_add_full(G_PRIORITY_LOW, main_panel_action_idle, g_object_ref(item), g_object_unref);
}

static void main_panel_bind_action(GtkWidget *item, const char *signal, MainPanelAction callback) {
   MainPanelAction *stored = g_new(MainPanelAction, 1);
   *stored = callback;
   g_object_set_data_full(G_OBJECT(item), "rr-panel-callback", stored, g_free);
   g_signal_connect(item, signal, G_CALLBACK(main_panel_action_later), NULL);
}

static gboolean main_panel_menu_destroy_idle(gpointer data) {
   gtk_widget_destroy(GTK_WIDGET(data));
   return G_SOURCE_REMOVE;
}

static void main_panel_menu_done(GtkMenuShell *shell, gpointer unused) {
   (void)unused;
   if (g_object_get_data(G_OBJECT(shell), "rr-panel-destroy-pending")) {
      return;
   }
   g_object_set_data(G_OBJECT(shell), "rr-panel-destroy-pending", GINT_TO_POINTER(1));
   g_idle_add_full(G_PRIORITY_LOW, main_panel_menu_destroy_idle,
      g_object_ref_sink(shell), g_object_unref);
}

static GtkWidget *main_panel_action(GtkWidget *menu, const char *label, MainPanelAction callback, const char *id, const char *location) {
   GtkWidget *item = gtk_menu_item_new_with_label(label);
   if (id) {
      g_object_set_data_full(G_OBJECT(item), "rr-panel-id", g_strdup(id), g_free);
   }
   if (location) {
      g_object_set_data(G_OBJECT(item), "rr-panel-location", (gpointer)location);
   }
   main_panel_bind_action(item, "activate", callback);
   gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
   return item;
}
/* Native-menu visibility uses the originating page, just like the popover. */
static void main_panel_legacy_view_visibility(GtkWidget *item,gpointer unused) {
   (void)unused;
   const char *id=g_object_get_data(G_OBJECT(item),"rr-panel-id");
   GtkWidget *origin=g_object_get_data(G_OBJECT(item),"rr-panel-origin-page");
   if(id && GTK_IS_WIDGET(origin))
      rr_floating_panel_set_visible_in_page(id,
          gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(item)),origin);
}
static void main_panels_popup(GtkButton *button, gpointer unused) {
   (void)unused;
   static const char *groups[]={"Radio & Audio","Scripting",
      "Connections","Resources","Window Tools","Other Panels"};
   static const struct {
      const char *id, *label;
      unsigned group;
   } launchers[] = {{"new-vfo", "Add VFO widget", 0},
                    {"new-rf", "Add RF waterfall", 0},
                    {"new-af", "Add AF waterfall", 0},
                    {"audio", "Routing / Patchbay", 0},
                    {"fm-mode", "FM Settings", 0},
                    {"channel-memories", "Channel Memories", 0},
                    {"webcam", "Webcam", 0},
                    {"scripts", "Scripts Manager", 1},
                    {"scripts-debugger", "Script Console", 1},
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
                    {"process-meter", "CPU / RAM meter (2 min)", 4},
#endif
                    {"serverpick", "Server Picker", 2},
                    {"server-setup", "Server Configuration Wizard", 2},
                    {"client-setup", "Client Configuration Wizard", 2},
                    {"explorer", "Explorer", 3},
                    {"sdr-directory", "Receiver Directory", 3},
                    {"client-recordings", "Recordings", 3},
                    {"remote-files", "Remote Files", 3},
                    {"window-state", "Saved Window States", 4},
                    {"client-help", "Help", 5},
                    {"new-sticky-note", "New Sticky Note", 5}};

   if(!cfg_get_bool("ui.new-panel-menu",false)) {
      if(main_panels_popover && gtk_widget_get_visible(main_panels_popover))
         gtk_popover_popdown(GTK_POPOVER(main_panels_popover));
      GPtrArray *panels = g_ptr_array_new_with_free_func(main_panel_entry_free);
      rr_floating_panel_foreach(main_panel_collect, panels);
      g_ptr_array_sort(panels, main_panel_compare);
      GtkWidget *menu = gtk_menu_new();
      GtkWidget *origin=NULL;
      if(GTK_IS_NOTEBOOK(main_notebook))
         origin=gtk_notebook_get_nth_page(GTK_NOTEBOOK(main_notebook),
            gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook)));
      GtkWidget *bulk=main_panel_action(menu,"Panel Visibility…",
                         main_panel_bulk_open,NULL,NULL);
      if(origin)g_object_set_data_full(G_OBJECT(bulk),"rr-panel-origin-page",
                                       g_object_ref(origin),g_object_unref);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                            gtk_separator_menu_item_new());
      GtkWidget *sections[G_N_ELEMENTS(groups)];
      for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
         GtkWidget *item = gtk_menu_item_new_with_label(groups[group]);
         sections[group] = gtk_menu_new();
         gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sections[group]);
         gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
      }
      for (guint i = 0; i < panels->len; i++) {
         const MainPanelEntry *panel = g_ptr_array_index(panels, i);
         GtkWidget *submenu = gtk_menu_new();
         gboolean rolled = rr_floating_panel_rolled_named(panel->id);
         char *label = g_strdup_printf("%s  [%s]", panel->title,
            !panel->visible ? "Hidden" : rolled ? "Rolled up" : "Shown");
         GtkWidget *entry = gtk_menu_item_new_with_label(label);
         g_free(label);
         gtk_menu_item_set_submenu(GTK_MENU_ITEM(entry), submenu);
         gtk_menu_shell_append(GTK_MENU_SHELL(sections[main_panel_category(panel->id)]), entry);
         main_panel_action(submenu, rolled || !panel->visible ? "Restore / show" : "Bring into view",
            main_panel_reveal, panel->id, NULL);
         if (panel->visible) {
            main_panel_action(submenu, "Hide", main_panel_visibility, panel->id, NULL);
         }
         GtkWidget *this_view = gtk_check_menu_item_new_with_label("Visible in this view");
         g_object_set_data_full(G_OBJECT(this_view), "rr-panel-id", g_strdup(panel->id), g_free);
         gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(this_view), rr_floating_panel_visible_in_view(panel->id));
         if(origin)g_object_set_data_full(G_OBJECT(this_view),"rr-panel-origin-page",
                                         g_object_ref(origin),g_object_unref);
         main_panel_bind_action(this_view, "toggled", main_panel_legacy_view_visibility);
         gtk_menu_shell_append(GTK_MENU_SHELL(submenu), this_view);
         /* Avoid a fourth native menu level: GTK3's idle accessibility
          * focus tracker can abort while traversing deeply nested submenus.
          * All destinations and stacking commands are direct action rows. */
         if (!g_str_has_prefix(panel->id, "connecting-")) {
            gtk_menu_shell_append(GTK_MENU_SHELL(submenu), gtk_separator_menu_item_new());
            static const char *labels[] = {"Move to floating", "Move to left dock", "Move to right dock",
               "Move to top dock", "Move to bottom dock", "Move to top center"};
            static const char *locations[] = {"M", "W", "E", "N", "S", "T"};
            for (guint j = 0; j < G_N_ELEMENTS(labels); j++) {
               main_panel_action(submenu, labels[j], main_panel_move, panel->id, locations[j]);
            }
         }
         gtk_menu_shell_append(GTK_MENU_SHELL(submenu), gtk_separator_menu_item_new());
         static const char *stack_labels[] = {"Send to Back", "Bring to Front", "Raise", "Lower"};
         static const char *stack_actions[] = {"back", "front", "raise", "lower"};
         for (guint j = 0; j < G_N_ELEMENTS(stack_labels); j++) {
            GtkWidget *action_item = main_panel_action(submenu, stack_labels[j],
               main_panel_stacking, panel->id, NULL);
            g_object_set_data(G_OBJECT(action_item), "rr-panel-stack-action", (gpointer)stack_actions[j]);
         }
      }
      for (guint i = 0; i < G_N_ELEMENTS(launchers); i++) {
         gboolean exists = FALSE;
         for (guint j = 0; j < panels->len; j++) {
            MainPanelEntry *p = g_ptr_array_index(panels, j);
            if (!strcmp(p->id, launchers[i].id)) {
               exists = TRUE;
               break;
            }
         }
         if (!exists) {
            char *label = (!strcmp(launchers[i].id, "window-state") || g_str_has_prefix(launchers[i].id, "new-") || g_str_has_suffix(launchers[i].id, "-setup")) ? g_strdup(launchers[i].label) : g_strdup_printf("%s  [Not opened]", launchers[i].label);
            main_panel_action(sections[launchers[i].group], label, main_panel_open_tool, launchers[i].id, NULL);
            g_free(label);
         }
      }
      gtk_widget_show_all(menu);
      g_signal_connect(menu, "selection-done", G_CALLBACK(main_panel_menu_done), NULL);
      gtk_menu_popup_at_widget(GTK_MENU(menu), GTK_WIDGET(button), GDK_GRAVITY_SOUTH_EAST, GDK_GRAVITY_NORTH_EAST, NULL);
      g_ptr_array_unref(panels);
      return;
   }

   /* Never leave an old popover attached to an obsolete tab selection. */
   if(!main_panels_popover) {
      main_panels_popover=gtk_popover_new(GTK_WIDGET(button));
      gtk_popover_set_position(GTK_POPOVER(main_panels_popover),GTK_POS_BOTTOM);
      g_object_add_weak_pointer(G_OBJECT(main_panels_popover),
                                (gpointer *)&main_panels_popover);
   }
   if(gtk_widget_get_visible(main_panels_popover)) {
      gtk_popover_popdown(GTK_POPOVER(main_panels_popover));
      return;
   }
   GtkWidget *old=gtk_bin_get_child(GTK_BIN(main_panels_popover));
   if(old)gtk_widget_destroy(old);
   GPtrArray *panels=g_ptr_array_new_with_free_func(main_panel_entry_free);
   rr_floating_panel_foreach(main_panel_collect,panels);
   g_ptr_array_sort(panels,main_panel_compare);
   GtkWidget *origin=NULL;
   if(GTK_IS_NOTEBOOK(main_notebook))
      origin=gtk_notebook_get_nth_page(GTK_NOTEBOOK(main_notebook),
         gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook)));
   GtkWidget *outer=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);
   gtk_container_set_border_width(GTK_CONTAINER(outer),8);
   gtk_container_add(GTK_CONTAINER(main_panels_popover),outer);
   GtkWidget *heading=gtk_label_new("Panels");
   gtk_label_set_xalign(GTK_LABEL(heading),0.);
   gtk_box_pack_start(GTK_BOX(outer),heading,FALSE,FALSE,2);
   GtkWidget *bulk=main_panel_popover_button(outer,"Panel Visibility…",
                                             main_panel_bulk_open,NULL,NULL);
   if(origin)g_object_set_data_full(G_OBJECT(bulk),"rr-panel-origin-page",
                                    g_object_ref(origin),g_object_unref);
   gtk_box_pack_start(GTK_BOX(outer),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),FALSE,FALSE,3);
   GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
   gtk_widget_set_size_request(scroll,370,MIN(550,
      MAX(240,gtk_widget_get_allocated_height(main_window)-130)));
   gtk_box_pack_start(GTK_BOX(outer),scroll,TRUE,TRUE,0);
   GtkWidget *contents=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
   gtk_container_add(GTK_CONTAINER(scroll),contents);
   GtkWidget *sections[G_N_ELEMENTS(groups)];
   for(guint group=0;group<G_N_ELEMENTS(groups);group++) {
      GtkWidget *expander=gtk_expander_new(groups[group]);
      gtk_expander_set_expanded(GTK_EXPANDER(expander),group==0);
      gtk_box_pack_start(GTK_BOX(contents),expander,FALSE,FALSE,0);
      sections[group]=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
      gtk_container_add(GTK_CONTAINER(expander),sections[group]);
   }
   for(guint i=0;i<panels->len;i++) {
      const MainPanelEntry *panel=g_ptr_array_index(panels,i);
      gboolean rolled=rr_floating_panel_rolled_named(panel->id);
      char *label=g_strdup_printf("%s  [%s]",panel->title,
         !panel->visible?"Hidden":rolled?"Rolled up":"Shown");
      GtkWidget *expander=gtk_expander_new(label);
      g_free(label);
      gtk_box_pack_start(GTK_BOX(sections[main_panel_category(panel->id)]),
                         expander,FALSE,FALSE,0);
      GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_VERTICAL,1);
      gtk_container_set_border_width(GTK_CONTAINER(actions),5);
      gtk_container_add(GTK_CONTAINER(expander),actions);
      GtkWidget *this_view=gtk_check_button_new_with_label("Visible in this view");
      g_object_set_data_full(G_OBJECT(this_view),"rr-panel-id",g_strdup(panel->id),g_free);
      if(origin)
         g_object_set_data_full(G_OBJECT(this_view),"rr-panel-origin-page",
                                g_object_ref(origin),g_object_unref);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(this_view),
                                   rr_floating_panel_visible_in_view(panel->id));
      g_signal_connect(this_view,"toggled",
                       G_CALLBACK(main_panel_view_visibility),NULL);
      gtk_box_pack_start(GTK_BOX(actions),this_view,FALSE,FALSE,0);
      main_panel_popover_button(actions,
         rolled||!panel->visible?"Restore / show":"Bring into view",
         main_panel_reveal,panel->id,NULL);
      if(panel->visible)
         main_panel_popover_button(actions,"Hide",main_panel_visibility,
                                    panel->id,NULL);
      if(!g_str_has_prefix(panel->id,"connecting-")) {
         static const char *labels[]={"Move to floating","Move to left dock",
            "Move to right dock","Move to top dock","Move to bottom dock",
            "Move to top center"};
         static const char *locations[]={"M","W","E","N","S","T"};
         for(guint j=0;j<G_N_ELEMENTS(labels);j++)
            main_panel_popover_button(actions,labels[j],main_panel_move,
                                     panel->id,locations[j]);
      }
      static const char *stack_labels[]={"Send to Back","Bring to Front"};
      static const char *stack_actions[]={"back","front"};
      for(guint j=0;j<G_N_ELEMENTS(stack_labels);j++) {
         GtkWidget *action=main_panel_popover_button(actions,stack_labels[j],
                          main_panel_stacking,panel->id,NULL);
         g_object_set_data(G_OBJECT(action),"rr-panel-stack-action",
                           (gpointer)stack_actions[j]);
      }
   }
   for(guint i=0;i<G_N_ELEMENTS(launchers);i++) {
      gboolean exists=FALSE;
      for(guint j=0;j<panels->len;j++) {
         MainPanelEntry *p=g_ptr_array_index(panels,j);
         if(!strcmp(p->id,launchers[i].id)){exists=TRUE;break;}
      }
      if(!exists)
         main_panel_popover_button(sections[launchers[i].group],
                                   launchers[i].label,main_panel_open_tool,
                                   launchers[i].id,NULL);
   }
   gtk_widget_show_all(main_panels_popover);
   gtk_popover_popup(GTK_POPOVER(main_panels_popover));
   g_ptr_array_unref(panels);
}

/* Toolbar buttons may navigate to notebook pages (Admin / Config), or
 * open independent floating panels. Highlight only true page selectors.
 * Use the switch-page argument: current-page can still be stale in a
 * BEFORE handler, especially during programmatic navigation. */
static void main_toolbar_page_highlight(GtkWidget *page) {
   if(!GTK_IS_CONTAINER(rr_main_toolbar))return;
   GList *children=gtk_container_get_children(GTK_CONTAINER(rr_main_toolbar));
   for(GList *it=children;it;it=it->next) {
      GtkWidget *button=it->data;
      if(!GTK_IS_BUTTON(button))continue;
      const char *tool=g_object_get_data(G_OBJECT(button),"rr-main-tool");
      gboolean active=page && tool &&
         ((!strcmp(tool,"admin") && page==admin_tab) ||
          (!strcmp(tool,"config") && page==config_tab));
      GtkStyleContext *style=gtk_widget_get_style_context(button);
      if(active)gtk_style_context_add_class(style,"rr-active-page");
      else gtk_style_context_remove_class(style,"rr-active-page");
   }
   g_list_free(children);
}

/* The switch-page emission can precede GtkNotebook's current-page update,
 * and fullscreen focus mode restores visibility in an AFTER handler.
 * Reconcile the clock and bottom tabs once both transitions have settled. */
static gboolean main_routing_chrome_sync_idle(gpointer data) {
   GtkNotebook *notebook=GTK_NOTEBOOK(data);
   extern void gtk_routing_clock_sync(GtkNotebook *main);
   gtk_routing_clock_sync(notebook);
   return G_SOURCE_REMOVE;
}
static void main_panels_page_switched(GtkNotebook *book, GtkWidget *page, guint number, gpointer unused) {
   if(main_panels_popover && gtk_widget_get_visible(main_panels_popover))
      gtk_popover_popdown(GTK_POPOVER(main_panels_popover));
   (void)book;
   (void)number;
   (void)unused;
   /* Only explicitly designated utility pages maximize the main region.
    * All other pages keep the shared auxiliary workspace. */
   gboolean zoom = page && (page == status_tab || page == log_tab ||
      g_object_get_data(G_OBJECT(page), "rr-main-zoom") ||
      g_object_get_data(G_OBJECT(page), "rr-terminal-page"));
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, zoom);
   main_toolbar_page_highlight(page);
   rr_floating_panel_chat_activate(page);
   rr_floating_panels_view_changed(page);
   /* Routing borrows the global clock into its fixed canvas overlay. */
   extern void gtk_routing_clock_sync(GtkNotebook *main);
   gtk_routing_clock_sync(GTK_NOTEBOOK(main_notebook));
   if (GTK_IS_NOTEBOOK(main_notebook))
      g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,main_routing_chrome_sync_idle,
                      g_object_ref(main_notebook),g_object_unref);
}

/* Standalone client USB SDRs use rrsdr directly, not rrbridge or a server.
 * Keep this entry point next to the remote SDR directory in the main toolbar. */
static void local_sdr_gain_changed(GtkRange *range, gpointer unused) {
   (void)unused;
   /* Identical trim on each output leg of the mono SDR source. */
   double db = gtk_range_get_value(range);
   audio_request_rx_input_gain("local.sdr.0", 0, db);
   audio_request_rx_input_gain("local.sdr.0", 1, db);
}
static void local_sdr_dialog(void) {
   const char *server = rrclient_sdr_local_server_profile();
   if (rrclient_sdr_local_server_running()) {
      /* Server process ownership is independent of rrclient connection. */
      GtkWidget *notice = gtk_message_dialog_new(GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "RTL-SDRs on this computer are managed by the local rrserver.");
      gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(notice), server ? "Open Remote SDRs → Cluster SDRs and Request Slice. "
                                                                                    "The local server supplies the RX stream."
                                                                                  : "Connect to the local rrserver and use Remote SDRs → "
                                                                                    "Cluster SDRs → Request Slice. Direct USB access is disabled.");
      gtk_dialog_run(GTK_DIALOG(notice));
      gtk_widget_destroy(notice);
      event_emit("client.receiver-directory.show", NULL, NULL);
      return;
   }
   GtkWidget *dialog = gtk_dialog_new_with_buttons("Local RTL-SDR", GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL,
                                                   GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CANCEL, "_Disconnect",
                                                   GTK_RESPONSE_REJECT, "_Connect", GTK_RESPONSE_ACCEPT, NULL);
   gtk_window_set_default_size(GTK_WINDOW(dialog), 480, -1);
   GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *grid = gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
   gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
   gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
   gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);
   GtkWidget *devices = gtk_combo_box_text_new();
   const char *binary = g_file_test("bin/rrsdr", G_FILE_TEST_IS_EXECUTABLE) ? "bin/rrsdr" : "/usr/libexec/rustyrig/rrsdr";
   gchar *stdout_text = NULL, *stderr_text = NULL;
   gint exit_status = 0;
   GError *error = NULL;
   gboolean available = g_file_test(binary, G_FILE_TEST_IS_EXECUTABLE);
   if (available) {
      gchar *argv[] = {(gchar *)binary, (gchar *)"--list", NULL};
      gboolean spawned = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &stdout_text, &stderr_text, &exit_status, &error);
      available = spawned && g_spawn_check_wait_status(exit_status, NULL);
   }
   guint count = 0;
   if (stdout_text) {
      gchar **lines = g_strsplit(stdout_text, "\n", -1);
      for (guint i = 0; lines[i]; i++) {
         gchar **fields = g_strsplit(lines[i], "\t", 4);
         if (fields[0] && fields[1] && fields[2] && fields[3] && *fields[1] &&
             strspn(fields[1], "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == strlen(fields[1]) && strlen(fields[1]) < 128) {
            char *label = g_strdup_printf("%s — %s %s", fields[1], fields[2], fields[3]);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(devices), fields[1], label);
            g_free(label);
            count++;
         }
         g_strfreev(fields);
      }
      g_strfreev(lines);
   }
   if (count) {
      gtk_combo_box_set_active(GTK_COMBO_BOX(devices), 0);
   }
   GtkWidget *center = gtk_spin_button_new_with_range(24., 1700., 0.1);
   GtkWidget *frequency = gtk_spin_button_new_with_range(24., 1700., 0.1);
   gtk_spin_button_set_digits(GTK_SPIN_BUTTON(center), 3);
   gtk_spin_button_set_digits(GTK_SPIN_BUTTON(frequency), 3);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(center), 100.);
   gtk_spin_button_set_value(GTK_SPIN_BUTTON(frequency), 100.);
   GtkWidget *mode = gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), "NFM", "NFM");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode), "AM", "AM");
   gtk_combo_box_set_active(GTK_COMBO_BOX(mode), 0);
   GtkWidget *gain = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -60., 12., 1.);
   gtk_scale_set_digits(GTK_SCALE(gain), 0);
   gtk_range_set_value(GTK_RANGE(gain), 0.);
   gtk_widget_set_tooltip_text(gain, "Per-slice RX input gain in dB; also adjustable on the Routing block");
   g_signal_connect(gain, "value-changed", G_CALLBACK(local_sdr_gain_changed), NULL);
   gtk_widget_set_sensitive(gain, rrclient_sdr_local_running());
   const char *labels[] = {"USB receiver", "Hardware center (MHz)", "Slice frequency (MHz)", "Demodulation", "RX gain (dB)"};
   GtkWidget *fields[] = {devices, center, frequency, mode, gain};
   for (int i = 0; i < 5; i++) {
      GtkWidget *label = gtk_label_new(labels[i]);
      gtk_widget_set_halign(label, GTK_ALIGN_START);
      gtk_widget_set_hexpand(fields[i], TRUE);
      gtk_grid_attach(GTK_GRID(grid), label, 0, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), fields[i], 1, i, 1, 1);
   }
   char *status_text = NULL;
   if (rrclient_sdr_local_running()) {
      status_text = g_strdup_printf("Connected: %s", rrclient_sdr_local_serial());
   } else if (!g_file_test(binary, G_FILE_TEST_IS_EXECUTABLE)) {
      status_text = g_strdup("rrsdr is not installed. Build with USE_RTLSDR=true.");
   } else if (!count) {
      status_text = g_strdup_printf("No usable RTL-SDR receivers. %s", error                         ? error->message
                                                                       : stderr_text && *stderr_text ? stderr_text
                                                                                                     : "Check USB permissions or rtl_test -t.");
   } else {
      status_text = g_strdup("Ready. RX audio source: local.sdr.0");
   }
   GtkWidget *status = gtk_label_new(status_text);
   rr_gtk_status_watch(status,"gtk.local-sdr",LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(status), 0.);
   gtk_label_set_line_wrap(GTK_LABEL(status), TRUE);
   gtk_grid_attach(GTK_GRID(grid), status, 0, 5, 2, 1);
   g_free(status_text);
   GtkWidget *hint = gtk_label_new("Connect creates local.sdr.0 in the client Routing graph. "
                                   "It is a full RX source block with independent volume gain in Routing. "
                                   "For SDRs owned by another RustyRig server, use Remote SDRs → Cluster SDRs.");
   gtk_label_set_xalign(GTK_LABEL(hint), 0.);
   gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
   gtk_grid_attach(GTK_GRID(grid), hint, 0, 6, 2, 1);
   gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, count > 0);
   gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_REJECT, rrclient_sdr_local_running());
   gtk_widget_show_all(dialog);
   gint response;
   while ((response = gtk_dialog_run(GTK_DIALOG(dialog))) != GTK_RESPONSE_CANCEL && response != GTK_RESPONSE_DELETE_EVENT) {
      if (response == GTK_RESPONSE_REJECT) {
         rrclient_sdr_local_stop();
         gtk_widget_set_sensitive(gain, FALSE);
         gtk_label_set_text(GTK_LABEL(status), "Disconnected local RTL-SDR.");
         gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_REJECT, FALSE);
      } else if (response == GTK_RESPONSE_ACCEPT) {
         const char *serial = gtk_combo_box_get_active_id(GTK_COMBO_BOX(devices));
         guint64 chz = (guint64)(gtk_spin_button_get_value(GTK_SPIN_BUTTON(center)) * 1000000. + .5);
         guint64 hz = (guint64)(gtk_spin_button_get_value(GTK_SPIN_BUTTON(frequency)) * 1000000. + .5);
         const char *selected_mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(mode));
         if (chz >= 1000000 && chz <= UINT32_MAX && hz >= 1000000 && hz <= UINT32_MAX && llabs((long long)hz - (long long)chz) <= 1000000 && serial &&
             selected_mode && rrclient_sdr_local_open(serial, (uint32_t)chz, (uint32_t)hz, selected_mode)) {
            gtk_label_set_text(GTK_LABEL(status), "Connected. Local RX: local.sdr.0 (gain and output route in Routing).");
            gtk_widget_set_sensitive(gain, TRUE);
            local_sdr_gain_changed(GTK_RANGE(gain), NULL);
            gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_REJECT, TRUE);
         } else {
            gtk_label_set_text(GTK_LABEL(status), "Unable to connect: check USB access, center ±1 MHz tuning range, "
                                                  "and whether another process owns the receiver.");
         }
      }
   }
   gtk_widget_destroy(dialog);
   /* The SDR Directory is a projection of current local state. Refresh it
    * after an explicitly requested connect/disconnect, never by scanning
    * USB periodically or on normal Directory startup. */
   event_emit("client.resources.inventory-updated", NULL, NULL);
   g_free(stdout_text);
   g_free(stderr_text);
   g_clear_error(&error);
}

/* Reuse the same USB-owner-aware dialog from the SDR Directory. */
void gtk_local_sdr_dialog_show(void) {
   local_sdr_dialog();
}


/* An IRC connection or an SDR receiver is not an rrserver session. */
static gboolean room_server_online(const char *profile) {
   const rrconn_t *connection = profile ? rrclient_connection_find(profile) : NULL;
   return connection && connection->is_ws && connection->authenticated &&
          rrclient_connection_state(profile) == 1;
}

static gboolean room_any_server_online(void) {
   for (unsigned i = 0;; i++) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) {
         return FALSE;
      }
      if (room_server_online(profile)) {
         return TRUE;
      }
   }
}

/* Never send a destructive request to a catalog relay instead of the owner. */
static const char *room_owner_profile(const char *owner) {
   if (!owner || !g_uuid_string_is_valid(owner)) {
      return NULL;
   }
   for (unsigned i = 0;; i++) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) {
         return NULL;
      }
      if (room_server_online(profile)) {
         const char *uuid = rrclient_connection_server_uuid(rrclient_connection_find(profile));
         if (uuid && !g_ascii_strcasecmp(owner, uuid)) {
            return profile;
         }
      }
   }
}

enum { RB_ROOM, RB_SITE, RB_PROFILE, RB_TOPIC, RB_STATE, RB_OWNER, RB_COLS };
typedef struct {
   char *room, *owner, *profile, *topic;
} RoomBrowserRecord;
typedef struct {
   GtkWidget *dialog, *tree, *search, *servers, *status, *join, *moderate;
   gulong servers_handler;
   GtkListStore *store;
   GtkTreeModelFilter *filter;
   GtkTreeSelection *selection;
   GHashTable *banned, *purged;
   char *pending_room, *pending_profile, *pending_owner;
   gboolean pending_purge;
   guint timeout;
} RoomBrowser;
static RoomBrowser *room_browser;
static rr_event_token_t room_browser_inventory_token;
static rr_event_token_t room_browser_server_token;

static void room_browser_record_free(gpointer data) {
   RoomBrowserRecord *record = data;
   g_free(record->room);
   g_free(record->owner);
   g_free(record->profile);
   g_free(record->topic);
   g_free(record);
}

static gchar *room_browser_key(const char *owner, const char *profile, const char *room) {
   gchar *key = g_strdup_printf("%s:%s", owner && *owner ? owner : profile, room);
   gchar *folded = g_ascii_strdown(key, -1);
   g_free(key);
   return folded;
}

static void room_browser_status(RoomBrowser *rb, const char *message) {
   gtk_label_set_text(GTK_LABEL(rb->status), message);
}

/* Catalog UUID is the mutation destination; profile is only a transport. */
static const char *room_browser_route(const char *owner, const char *transport) {
   const char *direct = room_owner_profile(owner);
   if (direct) return direct;
   if (!owner || !g_uuid_string_is_valid(owner)) return NULL;
   if (room_server_online(transport)) return transport;
   /* A signed catalog entry may have been discovered through a different
    * connected rrserver. Any authenticated hop may route to its owner UUID;
    * the relay and destination enforce reachability and authorization. */
   for (unsigned i = 0;; ++i) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) return NULL;
      if (room_server_online(profile)) return profile;
   }
}
static gboolean room_browser_send(RoomBrowser *rb, const char *profile, const char *owner,
                                  const char *command, const char *tail, const char *target) {
   dict *fields = dict_new();
   if (!fields) return FALSE;
   if (!room_owner_profile(owner) && owner && g_uuid_string_is_valid(owner))
      dict_add(fields, "mesh.owner", owner);
   gboolean sent = gtk_admin_command_event(rb->status, profile, command, tail, target, fields);
   dict_free(fields);
   return sent;
}

static void room_browser_selection_changed(GtkTreeSelection *selection, gpointer data) {
   RoomBrowser *rb = data;
   GtkTreeModel *model;
   GtkTreeIter it;
   gchar *state = NULL, *profile = NULL, *owner = NULL;
   if (gtk_tree_selection_get_selected(selection, &model, &it)) {
      gtk_tree_model_get(model, &it, RB_STATE, &state, RB_PROFILE, &profile, RB_OWNER, &owner, -1);
   }
   gboolean banned = !g_strcmp0(state, "Banned");
   gboolean reachable = room_browser_route(owner, profile) != NULL;
   gtk_widget_set_sensitive(rb->join, !banned && room_server_online(profile));
   gtk_widget_set_sensitive(rb->moderate, reachable && !rb->pending_room);
   const char *label = banned ? "Delete room" : "Ban room";
   if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(rb->moderate)), label)) {
      gtk_button_set_label(GTK_BUTTON(rb->moderate), label);
   }
   const char *tip = reachable ?
      (banned ? "Delete on the owner server (destination permissions required)" :
                "Ban on owner server (remote-admin plus admin/owner if relayed)") :
      "Owning server unreachable or signed owner UUID unavailable";
   if (g_strcmp0(g_object_get_data(G_OBJECT(rb->moderate), "rr-room-tip"), tip)) {
      gtk_widget_set_tooltip_text(rb->moderate, tip);
      g_object_set_data(G_OBJECT(rb->moderate), "rr-room-tip", (gpointer)tip);
   }
   g_free(state);
   g_free(profile);
   g_free(owner);
}

void frontend_gtk_room_controls_refresh(void) {
   gboolean online = room_any_server_online();
   if (rooms_toolbar_button) {
      gtk_widget_set_sensitive(rooms_toolbar_button, online);
   }
   if (admin_toolbar_button) {
      gtk_widget_set_sensitive(admin_toolbar_button, online);
   }
   if (room_browser && room_browser->selection) {
      room_browser_selection_changed(room_browser->selection, room_browser);
   }
}

static void room_browser_servers_refresh(RoomBrowser *rb, const char *wanted) {
   if (!rb || !rb->servers) return;
   gchar *prior = gtk_combo_box_get_active_id(GTK_COMBO_BOX(rb->servers)) ?
      g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(rb->servers))) : NULL;
   if (rb->servers_handler) g_signal_handler_block(rb->servers, rb->servers_handler);
   gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(rb->servers));
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rb->servers), "all", "All rrservers");
   for (unsigned i = 0;; ++i) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) break;
      if (room_server_online(profile))
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rb->servers), profile, profile);
   }
   const char *selected = wanted && *wanted ? wanted : prior && *prior ? prior : "all";
   if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(rb->servers), selected))
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(rb->servers), "all");
   if (rb->servers_handler) g_signal_handler_unblock(rb->servers, rb->servers_handler);
   g_free(prior);
}
static void room_browser_server_changed(GtkComboBox *combo, gpointer data) {
   RoomBrowser *rb = data;
   const char *profile = gtk_combo_box_get_active_id(combo);
   if (profile && strcmp(profile, "all"))
      event_emit("client.admin.select-profile", NULL, profile);
   gtk_tree_model_filter_refilter(rb->filter);
   room_browser_selection_changed(rb->selection, rb);
}
static void room_browser_profile_selected(const char *event, const char *profile,
                                          rrconn_t *connection, void *unused) {
   (void)event; (void)connection; (void)unused;
   if (!room_browser || !profile || !*profile) return;
   room_browser_servers_refresh(room_browser, profile);
   gtk_tree_model_filter_refilter(room_browser->filter);
   room_browser_selection_changed(room_browser->selection, room_browser);
}

static gboolean room_browser_filter(GtkTreeModel *model, GtkTreeIter *it, gpointer data) {
   RoomBrowser *rb = data;
   const char *selected_server = rb->servers ?
      gtk_combo_box_get_active_id(GTK_COMBO_BOX(rb->servers)) : NULL;
   if (selected_server && strcmp(selected_server, "all")) {
      gchar *row_profile = NULL;
      gtk_tree_model_get(model, it, RB_PROFILE, &row_profile, -1);
      gboolean selected = !g_strcmp0(row_profile, selected_server);
      g_free(row_profile);
      if (!selected) return FALSE;
   }
   const char *needle = gtk_entry_get_text(GTK_ENTRY(rb->search));
   if (!needle || !*needle) {
      return TRUE;
   }
   gchar *room = NULL, *site = NULL, *topic = NULL, *state = NULL;
   gtk_tree_model_get(model, it, RB_ROOM, &room, RB_SITE, &site, RB_TOPIC, &topic, RB_STATE, &state, -1);
   gchar *haystack = g_strjoin(" ", room ? room : "", site ? site : "", topic ? topic : "", state ? state : "", NULL);
   gchar *folded = g_utf8_casefold(haystack, -1);
   gchar *query = g_utf8_casefold(needle, -1);
   gboolean match = folded && query && strstr(folded, query);
   g_free(query);
   g_free(folded);
   g_free(haystack);
   g_free(room);
   g_free(site);
   g_free(topic);
   g_free(state);
   return match;
}

static void room_browser_search_changed(GtkEditable *entry, gpointer data) {
   (void)entry;
   gtk_tree_model_filter_refilter(((RoomBrowser *)data)->filter);
}

typedef struct {
   RoomBrowser *rb;
   GHashTable *seen;
   guint count;
} RoomBrowserBuild;

static void room_browser_add(const char *profile, const char *name, const char *site,
                             const char *topic, const char *owner, void *data) {
   RoomBrowserBuild *b = data;
   gchar *key = room_browser_key(owner, profile, name);
   if (g_hash_table_contains(b->rb->banned, key) || g_hash_table_contains(b->rb->purged, key) ||
       g_hash_table_contains(b->seen, key)) {
      g_free(key);
      return;
   }
   g_hash_table_add(b->seen, key);
   GtkTreeIter it;
   gtk_list_store_append(b->rb->store, &it);
   gtk_list_store_set(b->rb->store, &it, RB_ROOM, name, RB_SITE, site,
                      RB_PROFILE, profile, RB_TOPIC, topic, RB_STATE, "Available",
                      RB_OWNER, owner, -1);
   b->count++;
}

static void room_browser_rebuild(RoomBrowser *rb) {
   if (!rb || !GTK_IS_LIST_STORE(rb->store)) {
      return;
   }
   GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree));
   GtkTreeModel *model;
   GtkTreeIter it;
   gchar *selected_room = NULL, *selected_owner = NULL, *selected_profile = NULL;
   if (gtk_tree_selection_get_selected(sel, &model, &it)) {
      gtk_tree_model_get(model, &it, RB_ROOM, &selected_room, RB_OWNER, &selected_owner,
                         RB_PROFILE, &selected_profile, -1);
   }
   gchar *selected = selected_room ? room_browser_key(selected_owner, selected_profile, selected_room) :
      rb->pending_room ? room_browser_key(rb->pending_owner, rb->pending_profile, rb->pending_room) : NULL;
   gtk_list_store_clear(rb->store);
   RoomBrowserBuild b = {rb, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), 0};
   gtk_resources_foreach_room(room_browser_add, &b);
   g_hash_table_destroy(b.seen);
   GHashTableIter iter;
   gpointer value;
   guint banned = 0;
   g_hash_table_iter_init(&iter, rb->banned);
   while (g_hash_table_iter_next(&iter, NULL, &value)) {
      RoomBrowserRecord *record = value;
      const char *profile = room_browser_route(record->owner, record->profile);
      if (!profile) {
         continue;
      }
      const char *domain = rrclient_connection_domain(rrclient_connection_find(profile));
      gtk_list_store_append(rb->store, &it);
      gtk_list_store_set(rb->store, &it, RB_ROOM, record->room, RB_SITE, domain ? domain : profile,
                         RB_PROFILE, profile, RB_TOPIC, record->topic, RB_STATE, "Banned",
                         RB_OWNER, record->owner, -1);
      banned++;
   }
   if (selected) {
      model = GTK_TREE_MODEL(rb->filter);
      for (gboolean more = gtk_tree_model_get_iter_first(model, &it); more;
           more = gtk_tree_model_iter_next(model, &it)) {
         gchar *name = NULL, *owner = NULL, *profile = NULL;
         gtk_tree_model_get(model, &it, RB_ROOM, &name, RB_OWNER, &owner, RB_PROFILE, &profile, -1);
         gchar *key = room_browser_key(owner, profile, name);
         gboolean match = !g_strcmp0(key, selected);
         g_free(name);
         g_free(owner);
         g_free(profile);
         g_free(key);
         if (match) {
            gtk_tree_selection_select_iter(sel, &it);
            break;
         }
      }
   }
   g_free(selected);
   g_free(selected_room);
   g_free(selected_owner);
   g_free(selected_profile);
   if (!rb->pending_room) {
      gchar *status = g_strdup_printf("%u available rooms, %u banned rooms.", b.count, banned);
      room_browser_status(rb, status);
      g_free(status);
   }
   room_browser_selection_changed(sel, rb);
}

static void room_browser_inventory_changed(const char *event, const char *payload,
                                            rrconn_t *connection, void *data) {
   (void)event;
   (void)payload;
   (void)connection;
   (void)data;
   if (room_browser) {
      room_browser_rebuild(room_browser);
   }
}

static void room_browser_refresh(GtkButton *button, gpointer data) {
   (void)button;
   RoomBrowser *rb = data;
   gtk_resources_ensure_sdr_inventory();
   room_browser_servers_refresh(rb, NULL);
   g_hash_table_remove_all(rb->purged);
   room_browser_rebuild(rb);
   for (unsigned i = 0;; i++) {
      const char *profile = rrclient_connection_iter(i);
      if (!profile) {
         break;
      }
      if (room_server_online(profile)) {
         gtk_admin_command_event(rb->status, profile, "room-browser-list", "", NULL, NULL);
      }
   }
   /* Query each distinct remote owner via the authenticated transport
    * profile supplied by signed inventory. Deduplicate by owner UUID so
    * a busy catalog cannot trigger one admin request per room. */
   GHashTable *queried = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   GtkTreeModel *model = GTK_TREE_MODEL(rb->store);
   GtkTreeIter iter;
   for (gboolean valid = gtk_tree_model_get_iter_first(model, &iter); valid;
        valid = gtk_tree_model_iter_next(model, &iter)) {
      gchar *owner = NULL, *profile = NULL;
      gtk_tree_model_get(model, &iter, RB_OWNER, &owner, RB_PROFILE, &profile, -1);
      const char *route = room_browser_route(owner, profile);
      if (owner && g_uuid_string_is_valid(owner) &&
          !room_owner_profile(owner) && route &&
          !g_hash_table_contains(queried, owner)) {
         g_hash_table_add(queried, g_strdup(owner));
         room_browser_send(rb, route, owner, "room-browser-list", "", NULL);
      }
      g_free(owner);
      g_free(profile);
   }
   g_hash_table_destroy(queried);
}

static void room_browser_join(GtkButton *button, gpointer data) {
   (void)button;
   RoomBrowser *rb = data;
   GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree));
   GtkTreeModel *model;
   GtkTreeIter it;
   if (!gtk_tree_selection_get_selected(sel, &model, &it)) {
      return;
   }
   gchar *room = NULL, *profile = NULL, *state = NULL;
   gtk_tree_model_get(model, &it, RB_ROOM, &room, RB_PROFILE, &profile, RB_STATE, &state, -1);
   if (g_strcmp0(state, "Banned") && room_server_online(profile)) {
      gboolean sent = room && rrclient_room_request_join_on_server(profile, room);
      gchar *status = g_strdup_printf(sent ? "JOIN requested: %s on %s" :
                                             "JOIN could not be sent: %s on %s", room ? room : "?", profile);
      room_browser_status(rb, status);
      g_free(status);
   }
   g_free(room);
   g_free(profile);
   g_free(state);
}

static void room_browser_clear_pending(RoomBrowser *rb) {
   if (rb->timeout) {
      g_source_remove(rb->timeout);
      rb->timeout = 0;
   }
   g_clear_pointer(&rb->pending_room, g_free);
   g_clear_pointer(&rb->pending_profile, g_free);
   g_clear_pointer(&rb->pending_owner, g_free);
   rb->pending_purge = FALSE;
   room_browser_selection_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree)), rb);
}

static gboolean room_browser_timeout(gpointer data) {
   RoomBrowser *rb = data;
   rb->timeout = 0;
   room_browser_clear_pending(rb);
   room_browser_status(rb, "Room moderation timed out; refresh before retrying.");
   return G_SOURCE_REMOVE;
}

static void room_browser_moderate(GtkButton *button, gpointer data) {
   (void)button;
   RoomBrowser *rb = data;
   GtkTreeModel *model;
   GtkTreeIter it;
   if (rb->pending_room || !gtk_tree_selection_get_selected(
          gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree)), &model, &it)) {
      return;
   }
   gchar *room = NULL, *owner = NULL, *state = NULL, *transport = NULL;
   gtk_tree_model_get(model, &it, RB_ROOM, &room, RB_OWNER, &owner,
                      RB_STATE, &state, RB_PROFILE, &transport, -1);
   const char *profile = room_browser_route(owner, transport);
   gboolean purge = !g_strcmp0(state, "Banned");
   if (profile && room && *room) {
      if (purge) {
         GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(rb->dialog),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING,
            GTK_BUTTONS_OK_CANCEL, "Permanently delete %s?", room);
         gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
            "This erases the room and its stored history. This cannot be undone.");
         gboolean yes = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK;
         gtk_widget_destroy(dialog);
         profile = room_browser_route(owner, transport);
         if (!yes || !profile) {
            goto done;
         }
      }
      rb->pending_room = g_strdup(room);
      rb->pending_profile = g_strdup(profile);
      rb->pending_owner = g_strdup(owner);
      rb->pending_purge = purge;
      room_browser_selection_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree)), rb);
      if (room_browser_send(rb, profile, owner, purge ? "room-browser-purge" : "room-browser-ban",
                            purge ? room : "", room)) {
         room_browser_status(rb, purge ? "Deleting room; awaiting server…" : "Banning room; awaiting server…");
         rb->timeout = g_timeout_add_seconds(15, room_browser_timeout, rb);
      } else {
         room_browser_clear_pending(rb);
         room_browser_status(rb, "Unable to send moderation request");
      }
   }
done:
   g_free(room);
   g_free(owner);
   g_free(state);
   g_free(transport);
}

static void room_browser_remember_banned(RoomBrowser *rb, const char *profile, const char *owner,
                                         const char *room, const char *topic) {
   RoomBrowserRecord *record = g_new0(RoomBrowserRecord, 1);
   record->profile = g_strdup(profile);
   record->owner = g_strdup(owner);
   record->room = g_strdup(room);
   record->topic = g_strdup(topic);
   gchar *key = room_browser_key(owner, profile, room);
   g_hash_table_remove(rb->purged, key);
   g_hash_table_replace(rb->banned, key, record);
}

void gtk_room_browser_result(const char *data, const char *profile) {
   RoomBrowser *rb = room_browser;
   if (!rb || !room_server_online(profile)) {
      return;
   }
   dict *reply = data ? json2dict(data) : NULL;
   if (!reply) {
      return;
   }
   dict *row = json2dict(dict_get(reply, "talk.data", "{}"));
   const char *action = dict_get(reply, "talk.action", "");
   const char *room = row ? dict_get(row, "room", "") : "";
   const char *reported_owner = row ? dict_get(row, "owner", "") : "";
   const char *routed_owner = dict_get(reply, "talk.server", "");
   const char *owner = g_uuid_string_is_valid(reported_owner) ? reported_owner :
                       g_uuid_string_is_valid(routed_owner) ? routed_owner :
                       rrclient_connection_server_uuid(rrclient_connection_find(profile));
   if (!strcmp(action, "list-begin")) {
      GHashTableIter it;
      gpointer value;
      g_hash_table_iter_init(&it, rb->banned);
      while (g_hash_table_iter_next(&it, NULL, &value)) {
         RoomBrowserRecord *record = value;
         if (!g_strcmp0(owner, record->owner)) {
            g_hash_table_iter_remove(&it);
         }
      }
   } else if (!strcmp(action, "list-row") && *room && owner && *owner) {
      room_browser_remember_banned(rb, profile, owner, room, dict_get(row, "topic", ""));
   } else if (!strcmp(action, "list-end")) {
      room_browser_rebuild(rb);
   } else if (rb->pending_room && !g_strcmp0(profile, rb->pending_profile) &&
              !g_strcmp0(room, rb->pending_room) && !g_strcmp0(owner, rb->pending_owner)) {
      if (!strcmp(action, "confirm") && !rb->pending_purge) {
         const char *token = dict_get(row, "confirmation", "");
         if (rb->timeout) {
            g_source_remove(rb->timeout);
            rb->timeout = 0;
         }
         /* The original click authorizes the ban; the server's session-bound
          * token is still required and is never reused for permanent deletion. */
         if (*token && room_browser_send(rb, profile, owner, "room-browser-ban", token, room)) {
            rb->timeout = g_timeout_add_seconds(15, room_browser_timeout, rb);
         } else {
            room_browser_clear_pending(rb);
            room_browser_status(rb, "Unable to confirm room ban");
         }
      } else if (!strcmp(action, "banned") && !rb->pending_purge) {
         room_browser_remember_banned(rb, profile, owner, room, "");
         room_browser_rebuild(rb);
         room_browser_clear_pending(rb);
         room_browser_status(rb, "Room banned. Select Delete room to permanently remove it.");
      } else if (!strcmp(action, "purged") && rb->pending_purge) {
         gchar *key = room_browser_key(owner, profile, room);
         g_hash_table_remove(rb->banned, key);
         g_hash_table_add(rb->purged, key);
         room_browser_clear_pending(rb);
         room_browser_rebuild(rb);
         room_browser_status(rb, "Room permanently deleted.");
      } else if (!strcmp(action, "error")) {
         const char *message = dict_get(row, "message", "Room moderation denied");
         room_browser_clear_pending(rb);
         room_browser_status(rb, message);
         GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(rb->dialog),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR,
            GTK_BUTTONS_CLOSE, "%s", message);
         g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_widget_destroy), dialog);
         gtk_widget_show(dialog);
      }
   }
   dict_free(row);
   dict_free(reply);
}

static void room_browser_row_activated(GtkTreeView *tree, GtkTreePath *path,
                                       GtkTreeViewColumn *column, gpointer data) {
   (void)tree;
   (void)path;
   (void)column;
   room_browser_join(NULL, data);
}

static void room_browser_destroy(GtkWidget *widget, gpointer data) {
   (void)widget;
   RoomBrowser *rb = data;
   if (room_browser_inventory_token) {
      event_off_token(room_browser_inventory_token);
      room_browser_inventory_token = NULL;
   }
   if (room_browser_server_token) {
      event_off_token(room_browser_server_token);
      room_browser_server_token = NULL;
   }
   if (rb->timeout) {
      g_source_remove(rb->timeout);
   }
   room_browser = NULL;
   if (rb->selection) {
      g_signal_handlers_disconnect_by_data(rb->selection, rb);
      g_object_unref(rb->selection);
   }
   g_free(rb->pending_room);
   g_free(rb->pending_profile);
   g_free(rb->pending_owner);
   g_hash_table_destroy(rb->banned);
   g_hash_table_destroy(rb->purged);
   g_object_unref(rb->filter);
   g_object_unref(rb->store);
   g_free(rb);
}

void frontend_gtk_room_browser_open(void) {
   if (!room_any_server_online()) {
      return;
   }
   if (room_browser) {
      room_browser_refresh(NULL, room_browser);
      gtk_window_present(GTK_WINDOW(room_browser->dialog));
      return;
   }
   RoomBrowser *rb = g_new0(RoomBrowser, 1);
   room_browser = rb;
   rb->banned = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, room_browser_record_free);
   rb->purged = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   rb->dialog = gtk_dialog_new_with_buttons("Room Browser",
      GTK_IS_WINDOW(main_window) ? GTK_WINDOW(main_window) : NULL,
      GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, NULL);
   gtk_window_set_default_size(GTK_WINDOW(rb->dialog), 740, 460);
   GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(rb->dialog));
   gtk_container_set_border_width(GTK_CONTAINER(box), 8);
   gtk_box_set_spacing(GTK_BOX(box), 7);
   GtkWidget *filters = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
   gtk_box_pack_start(GTK_BOX(filters), gtk_label_new("rrserver:"), FALSE, FALSE, 0);
   rb->servers = gtk_combo_box_text_new();
   gtk_widget_set_tooltip_text(rb->servers,
      "Choose the connected rrserver for this browser; All rrservers shows the cluster catalog");
   gtk_box_pack_start(GTK_BOX(filters), rb->servers, FALSE, FALSE, 0);
   rb->search = gtk_search_entry_new();
   gtk_entry_set_placeholder_text(GTK_ENTRY(rb->search), "Search room, site, topic or state");
   gtk_widget_set_hexpand(rb->search, TRUE);
   gtk_box_pack_start(GTK_BOX(filters), rb->search, TRUE, TRUE, 0);
   gtk_box_pack_start(GTK_BOX(box), filters, FALSE, FALSE, 0);
   rb->servers_handler = g_signal_connect(rb->servers, "changed",
      G_CALLBACK(room_browser_server_changed), rb);
   room_browser_servers_refresh(rb, gtk_admin_selected_profile());
   rb->store = gtk_list_store_new(RB_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
   gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(rb->store), RB_ROOM, GTK_SORT_ASCENDING);
   rb->filter = GTK_TREE_MODEL_FILTER(gtk_tree_model_filter_new(GTK_TREE_MODEL(rb->store), NULL));
   gtk_tree_model_filter_set_visible_func(rb->filter, room_browser_filter, rb, NULL);
   rb->tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(rb->filter));
   const char *titles[] = {"Room", "Site / domain", "Connected profile", "Topic", "State"};
   for (guint i = 0; i < G_N_ELEMENTS(titles); i++) {
      GtkCellRenderer *cell = gtk_cell_renderer_text_new();
      GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(titles[i], cell, "text", i, NULL);
      gtk_tree_view_column_set_resizable(col, TRUE);
      gtk_tree_view_append_column(GTK_TREE_VIEW(rb->tree), col);
   }
   GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
   gtk_container_add(GTK_CONTAINER(scroll), rb->tree);
   gtk_widget_set_vexpand(scroll, TRUE);
   gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);
   GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
   GtkWidget *refresh = gtk_button_new_with_label("Refresh catalog");
   rb->join = gtk_button_new_with_label("Join selected");
   rb->moderate = gtk_button_new_with_label("Ban room");
   gtk_box_pack_start(GTK_BOX(actions), refresh, FALSE, FALSE, 0);
   gtk_box_pack_end(GTK_BOX(actions), rb->join, FALSE, FALSE, 0);
   gtk_box_pack_end(GTK_BOX(actions), rb->moderate, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(box), actions, FALSE, FALSE, 0);
   rb->status = gtk_label_new("");
   rr_gtk_status_watch(rb->status, "gtk.rooms", LOG_INFO);
   gtk_label_set_xalign(GTK_LABEL(rb->status), 0.);
   gtk_box_pack_start(GTK_BOX(box), rb->status, FALSE, FALSE, 0);
   g_signal_connect(rb->search, "changed", G_CALLBACK(room_browser_search_changed), rb);
   g_signal_connect(refresh, "clicked", G_CALLBACK(room_browser_refresh), rb);
   g_signal_connect(rb->join, "clicked", G_CALLBACK(room_browser_join), rb);
   g_signal_connect(rb->moderate, "clicked", G_CALLBACK(room_browser_moderate), rb);
   rb->selection = g_object_ref(gtk_tree_view_get_selection(GTK_TREE_VIEW(rb->tree)));
   g_signal_connect(rb->selection, "changed", G_CALLBACK(room_browser_selection_changed), rb);
   g_signal_connect(rb->tree, "row-activated", G_CALLBACK(room_browser_row_activated), rb);
   g_signal_connect_swapped(rb->dialog, "response", G_CALLBACK(gtk_widget_destroy), rb->dialog);
   g_signal_connect(rb->dialog, "destroy", G_CALLBACK(room_browser_destroy), rb);
   room_browser_inventory_token = event_on_domain_token(
      "client.resources.inventory-updated", room_browser_inventory_changed, NULL, "gtk");
   room_browser_server_token = event_on_domain_token(
      "client.server.selected", room_browser_profile_selected, NULL, "gtk");
   gtk_widget_show_all(rb->dialog);
   room_browser_refresh(NULL, rb);
}

static void main_toolbar_tool_clicked(GtkButton *button, gpointer data) {
   (void)button;
   const char *tool = data;
   if ((!strcmp(tool, "admin") || !strcmp(tool, "room-browser")) && !room_any_server_online()) {
      return;
   }

   if (!strcmp(tool, "explorer")) {
      event_emit("client.resources.open", NULL, NULL);
   } else if (!strcmp(tool, "room-browser")) {
      /* Keep the browser and any in-flight moderation request alive while
       * hidden. Other callers of the open action still present the window. */
      if (room_browser && gtk_widget_get_visible(room_browser->dialog)) {
         gtk_widget_hide(room_browser->dialog);
      } else {
         frontend_gtk_room_browser_open();
      }
   } else if (!strcmp(tool, "channel-memories")) {
      gtk_channel_presets_show();
   } else if (!strcmp(tool, "sdr-directory")) {
      /* Same GTK event-domain action as Alt-Z. */
      event_emit("client.receiver-directory.show", NULL, NULL);
   } else if (!strcmp(tool, "map")) {
      rr_gtk_map_show();
   } else if (!strcmp(tool, "recordings")) {
      if (rr_floating_panel_visible_named("client-recordings")) {
         rr_floating_panel_set_visible_named("client-recordings", FALSE);
      } else {
         event_emit("client.recordings.open", NULL, NULL);
      }
   } else if (!strcmp(tool, "scripts")) {
      if (rr_floating_panel_visible_named("scripts-manager")) {
         rr_floating_panel_set_visible_named("scripts-manager", FALSE);
      } else {
         gtk_scripts_open();
      }
   } else if (!strcmp(tool, "macro-recorder")) {
      gtk_scripts_macro_open();
   } else if (!strcmp(tool, "audio")) {
      gtk_audio_graph_toggle();
   } else {
      GtkWidget *page = !strcmp(tool, "admin") ? admin_tab : config_tab;

      if (page && GTK_IS_NOTEBOOK(main_notebook)) {
         int index = gtk_notebook_page_num(GTK_NOTEBOOK(main_notebook), page);

         if (index >= 0) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(main_notebook), index);
         }

         if (!strcmp(tool, "admin")) {
            extern void gtk_admin_refresh(void);
            gtk_admin_refresh();
         }
      }
   }
}

static void main_toolbar_tool(GtkWidget *toolbar, const char *text, const char *icon, const char *tool, const char *tooltip) {
   GtkWidget *button = gtk_button_new();
   GtkWidget *contents = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   GtkWidget *image = rr_icon_new(icon);
   GtkWidget *label = gtk_label_new(text);
   gtk_box_pack_start(GTK_BOX(contents), image, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(contents), label, FALSE, FALSE, 0);
   gtk_container_add(GTK_CONTAINER(button), contents);
   /* no-show-all preserves compact layout during the initial show_all(). */
   gtk_widget_set_no_show_all(label, TRUE);
   gtk_widget_hide(label);

   if (toolbar_action_count < RR_TOOLBAR_ACTIONS) {
      toolbar_action_labels[toolbar_action_count++] = label;
   }
   /* The toolbar sits inside a clipped viewport. GTK's tooltip hit testing can resolve the innermost image/label instead of the enclosing button. Give every
    * visible hover target the same tooltip. */
   gtk_widget_set_tooltip_text(button, tooltip);
   gtk_widget_set_tooltip_text(contents, tooltip);
   gtk_widget_set_tooltip_text(image, tooltip);
   gtk_widget_set_tooltip_text(label, tooltip);
   gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
   g_object_set_data(G_OBJECT(button),"rr-main-tool",(gpointer)tool);
   /* GTK themes may render a 16px icon, but keep an easy finger target. */
   gtk_widget_set_size_request(button, 30, 28);
   g_signal_connect(button, "clicked", G_CALLBACK(main_toolbar_tool_clicked), (gpointer)tool);
   gtk_box_pack_start(GTK_BOX(toolbar), button, FALSE, FALSE, 0);
   if (!strcmp(tool, "room-browser")) {
      rooms_toolbar_button = button;
      g_object_add_weak_pointer(G_OBJECT(button), (gpointer *)&rooms_toolbar_button);
      gtk_widget_set_sensitive(button, room_any_server_online());
   } else if (!strcmp(tool, "admin")) {
      admin_toolbar_button = button;
      g_object_add_weak_pointer(G_OBJECT(button), (gpointer *)&admin_toolbar_button);
      gtk_widget_set_sensitive(button, room_any_server_online());
   }
}

/* The main window uses its own small chrome. Delegate drags to the WM so xfwm4 edge tiling and keyboard window operations keep working. */
static gboolean main_toolbar_drag_press(GtkWidget *widget, GdkEventButton *event, gpointer unused) {
   (void)widget;
   (void)unused;

   if (!GTK_IS_WINDOW(main_window) || event->button != GDK_BUTTON_PRIMARY) {
      return FALSE;
   }

   if (event->type == GDK_2BUTTON_PRESS) {
      GdkWindow *gdk = gtk_widget_get_window(main_window);

      if (gdk && (gdk_window_get_state(gdk) & GDK_WINDOW_STATE_MAXIMIZED)) {
         gtk_window_unmaximize(GTK_WINDOW(main_window));
      } else {
         gtk_window_maximize(GTK_WINDOW(main_window));
      }

      return TRUE;
   }

   if (event->type == GDK_BUTTON_PRESS) {
      gtk_window_begin_move_drag(GTK_WINDOW(main_window), event->button, (gint)event->x_root, (gint)event->y_root, event->time);

      return TRUE;
   }

   return FALSE;
}

/* Client-side resize edges for the undecorated main window. All dragging is handed to the WM (xfwm4), so tiling, limits and screen-edge behavior stay native.
 * Each edge has its own small input-only-looking GtkEventBox. */
static GtkWidget *main_resize_handles[8];
static const GdkWindowEdge main_resize_edges[8] = {GDK_WINDOW_EDGE_NORTH,      GDK_WINDOW_EDGE_SOUTH,      GDK_WINDOW_EDGE_WEST,
                                                   GDK_WINDOW_EDGE_EAST,       GDK_WINDOW_EDGE_NORTH_WEST, GDK_WINDOW_EDGE_NORTH_EAST,
                                                   GDK_WINDOW_EDGE_SOUTH_WEST, GDK_WINDOW_EDGE_SOUTH_EAST};

static const char *main_resize_cursors[8] = {"n-resize", "s-resize", "w-resize", "e-resize", "nw-resize", "ne-resize", "sw-resize", "se-resize"};
static gboolean main_window_resize_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
   (void)widget;
   guint index = GPOINTER_TO_UINT(data) - 1;

   if (index >= G_N_ELEMENTS(main_resize_edges) || !GTK_IS_WINDOW(main_window) || event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY ||
       !gtk_window_get_resizable(GTK_WINDOW(main_window))) {
      return FALSE;
   }
   GdkWindow *gdk = gtk_widget_get_window(main_window);

   if (!gdk || (gdk_window_get_state(gdk) & (GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_FULLSCREEN))) {
      return FALSE;
   }
   gtk_window_begin_resize_drag(GTK_WINDOW(main_window), main_resize_edges[index], event->button, (gint)event->x_root, (gint)event->y_root, event->time);

   return TRUE;
}

static gboolean main_window_resize_hover(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
   guint index = GPOINTER_TO_UINT(data) - 1;

   if (index >= G_N_ELEMENTS(main_resize_edges)) {
      return FALSE;
   }
   gboolean enter = event->type == GDK_ENTER_NOTIFY;
   gtk_widget_set_opacity(widget, enter ? .75 : .18);
   GdkWindow *window = gtk_widget_get_window(widget);

   if (window) {
      GdkDisplay *display = gdk_window_get_display(window);
      GdkCursor *cursor = enter ? gdk_cursor_new_from_name(display, main_resize_cursors[index]) : NULL;
      gdk_window_set_cursor(window, cursor);

      if (cursor) {
         g_object_unref(cursor);
      }
   }

   return FALSE;
}

static gboolean main_window_resize_state(GtkWidget *widget, GdkEventWindowState *event, gpointer unused) {
   (void)widget;
   (void)unused;
   gboolean shown = !(event->new_window_state & (GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_FULLSCREEN));

   for (guint i = 0; i < G_N_ELEMENTS(main_resize_handles); i++) {
      if (main_resize_handles[i]) {
         gtk_widget_set_visible(main_resize_handles[i], shown);
      }
   }

   return FALSE;
}

static void main_window_resize_handles_add(GtkOverlay *overlay) {
   static const GtkAlign horizontal[8] = {GTK_ALIGN_FILL,  GTK_ALIGN_FILL, GTK_ALIGN_START, GTK_ALIGN_END,
                                          GTK_ALIGN_START, GTK_ALIGN_END,  GTK_ALIGN_START, GTK_ALIGN_END};
   static const GtkAlign vertical[8] = {GTK_ALIGN_START, GTK_ALIGN_END,   GTK_ALIGN_FILL, GTK_ALIGN_FILL,
                                        GTK_ALIGN_START, GTK_ALIGN_START, GTK_ALIGN_END,  GTK_ALIGN_END};
   GtkCssProvider *css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(css,
                                   ".rr-main-resize-edge { background-color: rgba(35,195,230,.12); }"
                                   ".rr-main-resize-edge:hover { background-color: rgba(35,195,230,.45); }",
                                   -1, NULL);
   GdkScreen *screen = gtk_widget_get_screen(GTK_WIDGET(overlay));

   if (screen) {
      gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   }
   g_object_unref(css);

   for (guint i = 0; i < G_N_ELEMENTS(main_resize_handles); i++) {
      GtkWidget *handle = gtk_event_box_new();
      gtk_event_box_set_visible_window(GTK_EVENT_BOX(handle), TRUE);
      gtk_widget_set_halign(handle, horizontal[i]);
      gtk_widget_set_valign(handle, vertical[i]);
      gtk_widget_set_size_request(handle, (i < 2) ? -1 : (i < 4) ? 4 : 10, (i < 2) ? 4 : (i < 4) ? -1 : 10);
      gtk_widget_set_opacity(handle, .18);
      gtk_style_context_add_class(gtk_widget_get_style_context(handle), "rr-main-resize-edge");
      gtk_widget_add_events(handle, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
      g_signal_connect(handle, "button-press-event", G_CALLBACK(main_window_resize_press), GUINT_TO_POINTER(i + 1));
      g_signal_connect(handle, "enter-notify-event", G_CALLBACK(main_window_resize_hover), GUINT_TO_POINTER(i + 1));
      g_signal_connect(handle, "leave-notify-event", G_CALLBACK(main_window_resize_hover), GUINT_TO_POINTER(i + 1));
      gtk_widget_set_tooltip_text(handle, "Drag to resize window");
      gtk_overlay_add_overlay(overlay, handle);
      gtk_widget_show(handle);
      main_resize_handles[i] = handle;
   }

   g_signal_connect(main_window, "window-state-event", G_CALLBACK(main_window_resize_state), NULL);
}

static void main_toolbar_minimize(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;

   if (main_window) {
      gtk_window_iconify(GTK_WINDOW(main_window));
   }
}

static void main_toolbar_quit(GtkButton *button, gpointer unused) {
   (void)button;
   (void)unused;
   event_emit("client.quit.request", NULL, NULL);
}

static void frontend_gtk_main_window_destroy(GtkWidget *widget, gpointer unused) {
   (void)unused;
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
   rr_resource_meter_stop();
#endif

   gtk_notes_stop();
   if (auto_toolbar_hide_id) {
      g_source_remove(auto_toolbar_hide_id);
      auto_toolbar_hide_id = 0;
   }
   auto_toolbar_shell = auto_toolbar_host = auto_toolbar_overlay = auto_toolbar_edge = NULL;
   if (main_window == widget) {
      main_window = NULL;
   }

   if (gtk_main_level() > 0) {
      gtk_main_quit();
   }
}

bool gui_init(void) {
   rr_gtk_appearance_apply();
   // Apply user CSS (from [gtk-css] config section) or the default from
   // defconfig.c. See cfg.gtkcss.c, reloadable at runtime with /css-reload
   gtk_css_apply_cfg();

   /* Reinitialization must never retain label pointers from a destroyed GUI. */
   toolbar_action_count = 0;
   memset(toolbar_action_labels, 0, sizeof(toolbar_action_labels));
   toolbar_titles_visible = false;
   toolbar_action_viewport = NULL;
   auto_toolbar_shell = auto_toolbar_host = auto_toolbar_overlay = auto_toolbar_edge = NULL;
   auto_toolbar_hide_id = 0;
   auto_toolbar_enabled = FALSE;
   panels_button = NULL;
   fullscreen_startup_settled = FALSE;
   fullscreen_request_pending = FALSE;
   /* Rebuilt UIs must not inherit a stale previous window's manual mask. */
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_MANUAL, FALSE);
   rr_floating_panels_set_hidden(RR_FLOATING_HIDE_TAB, FALSE);
   main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
   gui_window_t *main_window_t = ui_new_window(main_window, "main");
#ifndef RR_CLIENT_VERSION
#define RR_CLIENT_VERSION "development"
#endif
   gtk_window_set_title(GTK_WINDOW(main_window), "RustyRig Remote Client v" RR_CLIENT_VERSION);
   /* Give xfwm4 a standard top-level, with normal borders and WM tiling. It must remain resizable even with the routing editor selected. */
   gtk_window_set_type_hint(GTK_WINDOW(main_window), GDK_WINDOW_TYPE_HINT_NORMAL);
   gtk_window_set_skip_taskbar_hint(GTK_WINDOW(main_window), FALSE);
   gtk_window_set_skip_pager_hint(GTK_WINDOW(main_window), FALSE);
   gtk_window_set_resizable(GTK_WINDOW(main_window), TRUE);
   gtk_window_set_decorated(GTK_WINDOW(main_window), FALSE);

   // Apply the default UI font to the whole window tree. Widgets which set
   // their own font (chat, frequency entry, etc) keep it; everything else
   // (labels, buttons, tabs, ...) inherits this one.
   // Attach the notebook to the main window for tabs
   main_notebook = rr_adaptive_notebook_new();
   /* The shared status/command toolbar belongs above every notebook page. */
   GtkWidget *main_content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   /* GtkScrolledWindow must never give the complete UI a horizontal minimum derived from a wide notebook page or transient toolbar text. */
   gtk_widget_set_size_request(main_content, 1, -1);
   rr_main_toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
   gtk_widget_set_hexpand(rr_main_toolbar, TRUE);
   gtk_widget_set_margin_start(rr_main_toolbar, 4);
   GtkWidget *minimize = rr_icon_button("minimize");
   gtk_button_set_relief(GTK_BUTTON(minimize), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(minimize, "Minimize the main window (VFO locator stays open)");
   GtkWidget *minimize_icon = gtk_button_get_image(GTK_BUTTON(minimize));

   if (minimize_icon) {
      gtk_widget_set_tooltip_text(minimize_icon, "Minimize the main window (VFO locator stays open)");
   }
   g_signal_connect(minimize, "clicked", G_CALLBACK(main_toolbar_minimize), NULL);
   /* The quit control is packed last into the fixed right-hand cluster. */
   GtkWidget *quit_button = rr_icon_button("close");
   gtk_button_set_relief(GTK_BUTTON(quit_button), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(quit_button, "Quit RustyRig");
   GtkWidget *quit_icon = gtk_button_get_image(GTK_BUTTON(quit_button));

   if (quit_icon) {
      gtk_widget_set_tooltip_text(quit_icon, "Quit RustyRig");
   }
   g_signal_connect(quit_button, "clicked", G_CALLBACK(main_toolbar_quit), NULL);
   /* Keep Quit outside the clipped notebook/toolbar viewport. Dynamic room content may exceed its horizontal allocation, but the close control must remain
    * anchored to the visible toplevel's right edge. */
   gtk_widget_set_valign(quit_button, GTK_ALIGN_CENTER);
   gtk_widget_set_margin_end(quit_button, 2);
   /* Fixed right status cluster never shares the oversized minimum width of the left toolbar or the notebook. Give each side its own allocation. */
   GtkWidget *toolbar_shell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
   /* A compact app-owned row: icons remain usable, without 42px button minimums or theme padding doubling the available vertical space. */
   GtkCssProvider *toolbar_css = gtk_css_provider_new();
   gtk_css_provider_load_from_data(toolbar_css,
                                   ".rr-main-toolbar button { min-height: 23px; min-width: 24px;"
                                   " padding: 0 2px; margin: 0; border-width: 0;"
                                   /* GTK themes can resume a stale color transition
                                    * when a previously hidden button is mapped.
                                    * Status chrome must paint its current state. */
                                   " transition: none; }"
                                   ".rr-main-toolbar button.rr-active-page {"
                                   " background-image:none;"
                                   " background-color:rgba(90,151,188,.38);"
                                   " box-shadow:inset 0 -3px #9ad3f4, inset 0 0 0 1px #79b9df;"
                                   " border-color:#79b9df; }"
                                   ".rr-main-toolbar button.rr-active-page:hover {"
                                   " background-color:rgba(90,151,188,.55); }"
                                   ".rr-main-toolbar button * { transition: none; }"
                                   ".rr-main-toolbar entry { min-height: 22px; padding: 0 2px; }"
                                   ".rr-main-toolbar .rr-connection-button { min-height: 23px;"
                                   " padding: 0 5px; margin: 0; }"
                                   /* Keep GTK's horizontal scroll functionality without
                                    * end-cap undershoot/overshoot decorations. */
                                   ".rr-main-toolbar-scroll undershoot.left,"
                                   ".rr-main-toolbar-scroll undershoot.right,"
                                   ".rr-main-toolbar-scroll overshoot.left,"
                                   ".rr-main-toolbar-scroll overshoot.right {"
                                   " background: none; background-image: none; box-shadow: none; }"
                                   ".rr-main-toolbar.rr-auto-toolbar-popup {"
                                   /* Resolve GTK's actual foreground/background at paint
                                    * time, including a live Dark/Light appearance switch.
                                    * Hardcoded dark chrome made the toolbar unreadable
                                    * after choosing Light. */
                                   " background-image:none; background-color:@theme_bg_color;"
                                   " color:@theme_fg_color;"
                                   " border-bottom:1px solid alpha(@theme_fg_color,.30);"
                                   " box-shadow:0 3px 9px rgba(0,0,0,.20); }"
                                   ".rr-main-toolbar.rr-auto-toolbar-popup button,"
                                   ".rr-main-toolbar.rr-auto-toolbar-popup label {"
                                   " color:@theme_fg_color; }",
                                   -1, NULL);
   gtk_style_context_add_class(gtk_widget_get_style_context(toolbar_shell), "rr-main-toolbar");
   gtk_style_context_add_class(gtk_widget_get_style_context(toolbar_shell), "rr-auto-toolbar-popup");
   /* A provider on only the shell's style context does not cascade all selector rules to its descendants. Register at screen scope. */
   GdkScreen *toolbar_screen = gtk_widget_get_screen(main_window);

   if (toolbar_screen) {
      gtk_style_context_add_provider_for_screen(toolbar_screen, GTK_STYLE_PROVIDER(toolbar_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   }
   g_object_unref(toolbar_css);
   /* Small dedicated drag target: other toolbar controls remain clickable. */
   GtkWidget *move_handle = gtk_event_box_new();
   GtkWidget *move_label = gtk_label_new("⠿");
   gtk_container_add(GTK_CONTAINER(move_handle), move_label);
   gtk_widget_set_size_request(move_handle, 26, 24);
   gtk_widget_set_tooltip_text(move_handle, "Drag to move or tile with XFCE; double-click to maximize/restore");
   gtk_widget_add_events(move_handle, GDK_BUTTON_PRESS_MASK);
   g_signal_connect(move_handle, "button-press-event", G_CALLBACK(main_toolbar_drag_press), NULL);
   gtk_box_pack_start(GTK_BOX(toolbar_shell), move_handle, FALSE, FALSE, 0);
   GtkWidget *toolbar_viewport = gtk_scrolled_window_new(NULL, NULL);
   gtk_style_context_add_class(gtk_widget_get_style_context(toolbar_viewport),
                               "rr-main-toolbar-scroll");
   /* With NEVER, the toolbar's full child requisition can set the WM's minimum window width despite min-content-width=1. */
   gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(toolbar_viewport), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
   gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(toolbar_viewport), TRUE);
   gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(toolbar_viewport), 1);
   gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(toolbar_viewport), FALSE);
   gtk_widget_set_hexpand(toolbar_viewport, TRUE);
   gtk_container_add(GTK_CONTAINER(toolbar_viewport), rr_main_toolbar);
   toolbar_action_viewport = toolbar_viewport;
   g_signal_connect(toolbar_viewport, "size-allocate", G_CALLBACK(toolbar_viewport_size_allocate), NULL);
   gtk_box_pack_start(GTK_BOX(toolbar_shell), toolbar_viewport, TRUE, TRUE, 0);
   GtkWidget *toolbar_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
   gtk_widget_set_valign(toolbar_right, GTK_ALIGN_CENTER);
   gtk_box_pack_end(GTK_BOX(toolbar_shell), toolbar_right, FALSE, FALSE, 0);
   g_object_set_data(G_OBJECT(main_window), "rr-main-toolbar-right", toolbar_right);
   g_object_set_data(G_OBJECT(main_window), "rr-main-quit-button", quit_button);
   /* Attach the toolbar outside the scrolling content below. */
   GtkWidget *tabs_wrapper = gtk_wrapping_tabs_new(GTK_NOTEBOOK(main_notebook), cfg_ui_gtk_main_tabstrip);
   gtk_widget_set_size_request(tabs_wrapper, 1, -1);
   GtkWidget *workspace = rr_floating_panel_main_workspace(tabs_wrapper, main_notebook);
   gtk_box_pack_start(GTK_BOX(main_content), workspace, TRUE, TRUE, 0);
   /* Tab navigation and the clock are global chrome, not dock contents.
    * Pack them after the workspace so dock layout and saved dock sizes
    * cannot push the status strip upward or leave space below it. */
   GtkWidget *bottom_status = g_object_get_data(G_OBJECT(main_notebook), "rr-bottom-tab-bar");
   if (GTK_IS_WIDGET(bottom_status))
      gtk_box_pack_end(GTK_BOX(main_content), bottom_status, FALSE, FALSE, 0);

   gtk_ui_zoom_attach(main_window, main_content);
   /* gtk_ui_zoom_attach installs the viewport as the window child. Reparent it into an overlay so the screensaver covers the whole content area. */
   GtkWidget *viewport = gtk_bin_get_child(GTK_BIN(main_window));
   g_object_ref(viewport);
   gtk_container_remove(GTK_CONTAINER(main_window), viewport);
   rr_client_overlay = gtk_overlay_new();
   gtk_widget_set_hexpand(rr_client_overlay, TRUE);
   gtk_widget_set_vexpand(rr_client_overlay, TRUE);
   gtk_container_add(GTK_CONTAINER(main_window), rr_client_overlay);
   /* GtkOverlay has special placement semantics when its main child is a GtkScrolledWindow: overlays are positioned relative to the scrolled contents*, not the
    * visible viewport. On connected rooms the content may be wider than the window, pushing floating panels and the clock/X offscreen. Make an ordinary box the
    * overlay's main child instead. */
   GtkWidget *viewport_host = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
   gtk_widget_set_hexpand(viewport_host, TRUE);
   gtk_widget_set_vexpand(viewport_host, TRUE);
   gtk_container_add(GTK_CONTAINER(rr_client_overlay), viewport_host);
   main_window_resize_handles_add(GTK_OVERLAY(rr_client_overlay));
   /* The entire toolbar must be outside the app-wide scroll viewport. Otherwise the content can exceed the viewport and shift even the fixed right cluster off
    * screen when a rig room is opened. */
   g_object_set_data(G_OBJECT(main_window),"rr-main-toolbar-shell",toolbar_shell);
   auto_toolbar_shell = toolbar_shell;
   auto_toolbar_host = viewport_host;
   auto_toolbar_overlay = rr_client_overlay;
   /* Shared with the floating-panel stack manager: app chrome outranks
    * pinned and manually raised panels, regardless of their stack rank. */
   g_object_set_data(G_OBJECT(rr_client_overlay), "rr-app-toolbar-shell", toolbar_shell);
   gtk_widget_add_events(toolbar_shell, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
   g_signal_connect(toolbar_shell, "enter-notify-event", G_CALLBACK(auto_toolbar_shell_enter), NULL);
   g_signal_connect(toolbar_shell, "leave-notify-event", G_CALLBACK(auto_toolbar_shell_leave), NULL);
   /* An invisible-at-rest top-edge handle reveals the overlay. Its allocation
    * never changes the viewport or the bottom tab/alert strip geometry. */
   auto_toolbar_edge = gtk_event_box_new();
   gtk_widget_set_size_request(auto_toolbar_edge, -1, 7);
   gtk_widget_set_halign(auto_toolbar_edge, GTK_ALIGN_FILL);
   gtk_widget_set_valign(auto_toolbar_edge, GTK_ALIGN_START);
   gtk_widget_add_events(auto_toolbar_edge, GDK_ENTER_NOTIFY_MASK);
   g_signal_connect(auto_toolbar_edge, "enter-notify-event",
                    G_CALLBACK(auto_toolbar_edge_enter), NULL);
   gtk_overlay_add_overlay(GTK_OVERLAY(rr_client_overlay), auto_toolbar_edge);
   g_object_set_data(G_OBJECT(rr_client_overlay), "rr-app-toolbar-edge", auto_toolbar_edge);
   g_signal_connect_after(rr_client_overlay, "size-allocate", G_CALLBACK(auto_toolbar_overlay_allocated), NULL);
   /* With auto-hide off, retain the traditional toolbar's allocated row. */
   if (cfg_get_bool("ui.auto-hide-toolbar", true)) {
      gtk_overlay_add_overlay(GTK_OVERLAY(rr_client_overlay), toolbar_shell);
      gtk_widget_set_halign(toolbar_shell, GTK_ALIGN_FILL);
      gtk_widget_set_valign(toolbar_shell, GTK_ALIGN_START);
   } else {
      gtk_box_pack_start(GTK_BOX(viewport_host), toolbar_shell, FALSE, FALSE, 0);
   }
   gtk_box_pack_start(GTK_BOX(viewport_host), viewport, TRUE, TRUE, 0);
   GtkWidget *tab_strip = g_object_get_data(G_OBJECT(main_notebook), "rr-tab-strip-widget");
   GtkWidget *upper_extra = cfg_ui_gtk_main_tabstrip == GTK_POS_TOP ? tab_strip : NULL;
   GtkWidget *lower = cfg_ui_gtk_main_tabstrip == GTK_POS_BOTTOM ? tab_strip : NULL;
   rr_floating_panel_set_reserved_widgets(GTK_OVERLAY(rr_client_overlay), rr_main_toolbar, upper_extra, lower, RR_FLOATING_PANEL_SCROLLBAR_INSET);
#if defined(__linux__) && !defined(RR_DISABLE_RESOURCE_METER)
   rr_resource_meter_init(GTK_OVERLAY(rr_client_overlay), GTK_NOTEBOOK(main_notebook));
#endif
   g_object_unref(viewport);
   /* Ensure F11/Esc work even when the routing canvas or toolbar has focus. */
   g_signal_connect(main_window, "key-press-event", G_CALLBACK(main_window_fullscreen_keys), NULL);
   g_signal_connect(main_window, "key-press-event", G_CALLBACK(gtk_screensaver_key_press), NULL);
   g_signal_connect(main_window, "event", G_CALLBACK(gtk_screensaver_activity_event), NULL);
   gtk_screensaver_activity();
   g_timeout_add_seconds(1, gtk_screensaver_idle_check, NULL);
   gtk_notebook_set_scrollable(GTK_NOTEBOOK(main_notebook), FALSE);
   gtk_notebook_set_tab_pos(GTK_NOTEBOOK(main_notebook), cfg_ui_gtk_main_tabstrip);

   /* Tool pages occupy the main notebook but never appear in the tab strip. Toolbar actions (and named focus commands) select them directly. */
   admin_tab = init_admin_tab();
   config_tab = init_config_tab();

   if (admin_tab) {
      g_object_set_data(G_OBJECT(admin_tab), "rr-tab-hidden", GINT_TO_POINTER(1));
      g_object_set_data(G_OBJECT(admin_tab), "rr-main-zoom", GINT_TO_POINTER(1));
      GtkWidget *label = gtk_label_new("Admin");
      gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), admin_tab, label);
      gtk_widget_set_no_show_all(label, TRUE);
      gtk_widget_hide(label);
   }

   if (config_tab) {
      gtk_style_context_add_class(gtk_widget_get_style_context(config_tab), "rr-config-compact");
      g_object_set_data(G_OBJECT(config_tab), "rr-tab-hidden", GINT_TO_POINTER(1));
      g_object_set_data(G_OBJECT(config_tab), "rr-main-zoom", GINT_TO_POINTER(1));
      GtkWidget *label = gtk_label_new("Config");
      gtk_notebook_append_page(GTK_NOTEBOOK(main_notebook), config_tab, label);
      gtk_widget_set_no_show_all(label, TRUE);
      gtk_widget_hide(label);
   }
   // One GTK Log tab combines Client and Host streams; TUI tabs stay separate.
   log_tab = init_log_tab();
   host_log_tab = log_tab;

   //// CHAT stuff (alt-5+)...
   chat_init();

   /* Tool pages are selected from the toolbar, not the tab strip. */
   main_toolbar_tool(rr_main_toolbar, "Explorer", "explorer", "explorer", "Explorer: Explore available resources in the cluster");
   main_toolbar_tool(rr_main_toolbar, "Rooms", "rooms", "room-browser", "Browse and join rooms from the authenticated global catalog");
   main_toolbar_tool(rr_main_toolbar, "SDR Directory", "directory", "sdr-directory",
                     "SDR Directory: Local SDRs, KiwiSDR, OpenWebRX, and Cluster RTL-SDR slices");
   main_toolbar_tool(rr_main_toolbar, "Channel Memories", "channels", "channel-memories", "Channel Memories: Browse, edit and tune saved channels");
   main_toolbar_tool(rr_main_toolbar, "Map", "globe", "map", "Open the world map, Maidenhead grids and decoded station spots");
   main_toolbar_tool(rr_main_toolbar, "Recordings", "recordings", "recordings", "Record and manage client audio recordings");
   main_toolbar_tool(rr_main_toolbar, "Scripts", "scripts", "scripts", "Manage RustyScript files, loading and editing");
   main_toolbar_tool(rr_main_toolbar, "Macro Recorder", "macro-recorder", "macro-recorder",
                     "Macro Recorder: Capture supported control graph layout actions as RustyScript");
   main_toolbar_tool(rr_main_toolbar, "Routing", "routing", "audio", "Routing: Audio, control signals, serial ports, virtual rigs and DSP pipelines");
   /* Always-visible manager for instantiated and not-yet-opened panels. */
   panels_button = gtk_button_new();
   GtkWidget *panels_icon = rr_icon_new("panels");
   gtk_container_add(GTK_CONTAINER(panels_button), panels_icon);
   gtk_button_set_relief(GTK_BUTTON(panels_button), GTK_RELIEF_NONE);
   gtk_widget_set_tooltip_text(panels_button, "Browse panels, show or hide them, and move them between docks");
   g_signal_connect(panels_button, "clicked", G_CALLBACK(main_panels_popup), NULL);
   /* Fixed window controls, from left to right: minimize the main window, browse/manage panels, and quit. Keep all three outside the
    * clipped/scrollable toolbar so the X stays reachable. */
   /* Debug belongs immediately to the LEFT of the fixed right-hand
    * indicator/window-control group, not inside it (especially not among
    * the four-square panel menu, fullscreen and quit buttons). Keep it
    * outside the scrolling toolbar so it remains accessible. */
   GtkWidget *debug_button = rr_debug_menu_with_gl();
   gtk_box_pack_start(GTK_BOX(toolbar_shell), debug_button, FALSE, FALSE, 0);
   gtk_box_reorder_child(GTK_BOX(toolbar_shell), debug_button, 2);
   rr_gl_indicator_add(toolbar_shell);
   gtk_box_pack_start(GTK_BOX(toolbar_right), minimize, FALSE, FALSE, 0);
   gtk_box_pack_start(GTK_BOX(toolbar_right), panels_button, FALSE, FALSE, 0);
   /* Keep fullscreen and Quit outside the scrolling toolbar viewport.
    * Fullscreen sits immediately left of Quit, which anchors the right edge. */
   fullscreen_toolbar_button = rr_icon_button("fullscreen");
   g_object_add_weak_pointer(G_OBJECT(fullscreen_toolbar_button),
                             (gpointer *)&fullscreen_toolbar_button);
   gtk_button_set_relief(GTK_BUTTON(fullscreen_toolbar_button), GTK_RELIEF_NONE);
   main_toolbar_fullscreen_refresh(cfg_fullscreen);
   g_signal_connect(fullscreen_toolbar_button, "clicked",
                    G_CALLBACK(main_toolbar_fullscreen_clicked), NULL);
   gtk_box_pack_start(GTK_BOX(toolbar_right), fullscreen_toolbar_button,
                      FALSE, FALSE, 0);
   gtk_box_pack_end(GTK_BOX(toolbar_right), quit_button, FALSE, FALSE, 0);
   main_toolbar_tool(rr_main_toolbar, "Admin", "admin", "admin", "Admin: Administer the server/cluster");
   main_toolbar_tool(rr_main_toolbar, "Config", "settings", "config", "Config: Edit client configuration");


   // Shared serial console page, with top-aligned endpoint subtabs.
   extern GtkWidget *init_terminal_tab(void);
   init_terminal_tab();

   /* Attach after pages exist. This also handles Status/Log tab selection via mouse, keyboard, commands and programmatic navigation. */
   g_signal_connect(main_notebook, "switch-page", G_CALLBACK(main_panels_page_switched), NULL);
   main_toolbar_page_highlight(gtk_notebook_get_nth_page(GTK_NOTEBOOK(main_notebook),
      gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook))));

   // GTK Signals
   g_signal_connect(main_window, "window-state-event", G_CALLBACK(on_window_state), NULL);
   g_signal_connect(main_window, "window-state-event", G_CALLBACK(fullscreen_window_state), NULL);
   g_signal_connect(main_window, "destroy", G_CALLBACK(frontend_gtk_main_window_destroy), NULL);
   g_signal_connect(main_window, "focus-in-event", G_CALLBACK(on_focus_in), NULL);
   g_signal_connect(main_window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
   g_signal_connect(main_window, "delete-event", G_CALLBACK(on_window_delete), NULL);

   // bind our hotkeys
   gui_hotkey_register(main_window);

   // Video (webcam) frame listener
   extern void rrclient_webcam_register(void); // gtk.webcam.c
   rrclient_webcam_register();

   /* Ask GTK for fullscreen before the window is mapped. An idle callback after show_all() can lose the race against the initial WM placement. */
   if (cfg_fullscreen) {
      g_log("RustyRig-GTK", G_LOG_LEVEL_MESSAGE, "Startup requests fullscreen (ui.full-screen=true)");
      gtk_window_fullscreen(GTK_WINDOW(main_window));
   } else {
      gtk_window_unfullscreen(GTK_WINDOW(main_window));
      g_log("RustyRig-GTK", G_LOG_LEVEL_MESSAGE, "Startup requests normal, resizable window (ui.full-screen=false)");
   }

   // Make the main window on screen
   gtk_widget_show_all(main_window);
   auto_toolbar_apply(cfg_get_bool("ui.auto-hide-toolbar", true));
   gtk_notes_start();
   main_panels_page_switched(GTK_NOTEBOOK(main_notebook),
                             gtk_notebook_get_nth_page(GTK_NOTEBOOK(main_notebook), gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook))),
                             (guint)gtk_notebook_get_current_page(GTK_NOTEBOOK(main_notebook)), NULL);
   toolbar_titles_update(gtk_widget_get_allocated_width(toolbar_action_viewport));
   gtk_widget_realize(main_window);
   place_window(main_window);

   /* Never restore an oversized normal window beyond its monitor workarea. The zoom layer can then shrink the 100% layout to the available size. */
   if (!cfg_fullscreen) {
      GdkWindow *gdk_window = gtk_widget_get_window(main_window);
      GdkDisplay *display = gtk_widget_get_display(main_window);
      GdkMonitor *monitor = gdk_window ? gdk_display_get_monitor_at_window(display, gdk_window) : gdk_display_get_primary_monitor(display);

      if (monitor) {
         GdkRectangle work;
         gdk_monitor_get_workarea(monitor, &work);
         int width = 0, height = 0;
         gtk_window_get_size(GTK_WINDOW(main_window), &width, &height);

         if (width > work.width || height > work.height) {
            gtk_window_resize(GTK_WINDOW(main_window), MIN(width, work.width), MIN(height, work.height));
         }
      }
      gtk_ui_zoom_recheck();
   }
   // Fonts are handled entirely by the [gtk-css] section (see cfg.gtkcss.c)
   int index = gtk_notebook_page_num(GTK_NOTEBOOK(main_notebook), status_tab);

   if (index != -1) {
      gtk_notebook_set_current_page(GTK_NOTEBOOK(main_notebook), index);
   }

   /* Window placement runs after mapping; reassert once after it finishes. The helper is idempotent and does not toggle the configured flag. */
   if (cfg_fullscreen) {
      g_idle_add(fullscreen_later, NULL);
   }
   g_timeout_add(1000, fullscreen_startup_check, NULL);
   gtk_widget_grab_focus(GTK_WIDGET(chat_entry));

   ui_print(NULL, "%srustyrig client started", get_chat_ts(now));

   return false;
}

gboolean is_widget_or_descendant_focused(GtkWidget *ancestor) {
   if (!ancestor) {
      return FALSE;
   }
   GtkWidget *toplevel = gtk_widget_get_toplevel(ancestor);

   if (!GTK_IS_WINDOW(toplevel)) {
      return FALSE;
   }
   GtkWidget *focused = gtk_window_get_focus(GTK_WINDOW(toplevel));

   for (GtkWidget *w = focused; w; w = gtk_widget_get_parent(w)) {
      if (w == ancestor) {
         return TRUE;
      }
   }

   return FALSE;
}

static void fullscreen_save_preference(gboolean fullscreen) {
   cfg_fullscreen = fullscreen != FALSE;
   main_toolbar_fullscreen_refresh(cfg_fullscreen);
   dict_add_bool(cfg, "ui.full-screen", cfg_fullscreen);
   if (!rrclient_database_config_override_set("ui.full-screen", cfg_fullscreen ? "true" : "false")) {
      g_warning("Could not persist ui.full-screen in client.db");
   }
}

static gboolean fullscreen_window_state(GtkWidget *widget, GdkEventWindowState *event, gpointer unused) {
   (void)unused;
   if (!fullscreen_startup_settled || widget != main_window || !(event->changed_mask & GDK_WINDOW_STATE_FULLSCREEN)) {
      return FALSE;
   }
   gboolean actual = (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
   main_toolbar_fullscreen_refresh(actual);
   if (rr_focus_wm_transition) {
      rr_focus_wm_transition=FALSE;
      return FALSE; /* Do not persist focus-mode fullscreen as a user setting. */
   }
   if (fullscreen_request_pending) {
      if (actual == cfg_fullscreen) {
         fullscreen_request_pending = FALSE;
      }
      return FALSE;
   }
   if (actual != cfg_fullscreen) {
      /* Includes WM-driven fullscreen changes outside RustyRig hotkeys. */
      fullscreen_save_preference(actual);
   }
   return FALSE;
}

bool gui_fullscreen_toggle(void) {
   if (!GTK_IS_WINDOW(main_window)) {
      return false;
   }
   GdkWindow *gdk = gtk_widget_get_window(main_window);
   gboolean actual_fullscreen = gdk && (gdk_window_get_state(gdk) & GDK_WINDOW_STATE_FULLSCREEN);

   if (actual_fullscreen || cfg_fullscreen) {
      fullscreen_request_pending = TRUE;
      gtk_window_unfullscreen(GTK_WINDOW(main_window));
      gtk_window_set_resizable(GTK_WINDOW(main_window), TRUE);
      fullscreen_save_preference(FALSE);
   } else {
      /* Fullscreen suppresses the decorations itself. Do not disable them explicitly, or they can remain missing after returning to normal. */
      fullscreen_request_pending = TRUE;
      gtk_window_fullscreen(GTK_WINDOW(main_window));
      fullscreen_save_preference(TRUE);
   }
   gtk_ui_zoom_recheck();

   return false;
}
