// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
// Native GTK RX routing window; playback state belongs to rrclient/audio.c.
#ifndef RRCLIENT_GTK_AUDIO_ROUTING_H
#define RRCLIENT_GTK_AUDIO_ROUTING_H
#include <gtk/gtk.h>
#include <librustyrig/block.registry.h>
#include <librustyrig/audio.graph.h>
/* GTK-owner-thread only, borrowed until the next routing graph refresh. */
const rr_audio_graph_snapshot_t *gtk_audio_routing_snapshot_view(void);
/* 64-bit content fingerprint, including live counters and in-place edits. */
guint64 gtk_audio_routing_snapshot_revision(void);
const rr_block_property_provider_t *gtk_audio_routing_property_provider(const char *id);
void gtk_audio_routing_init(void);
void gtk_audio_routing_shutdown(void);
void gtk_audio_graph_present(void);
/* Locate a stable local block ID, switch to its page, select and center it. */
gboolean gtk_audio_graph_focus_block(const char *id);
/* Reuse the editor's generic descriptor-driven Properties dialog. */
gboolean gtk_audio_graph_edit_block_properties(const char *id);
/* GTK-owned compact widgets (knobs/sliders/toggles/selectors). Stable UUIDs
 * and descriptive metadata are borrowed only for the callback duration. */
typedef void (*rr_gtk_routing_compact_visit_fn)(const char *uuid,
   const char *label,const char *kind,const char *source,
   uint32_t page,void *user);
void gtk_audio_graph_compact_foreach(rr_gtk_routing_compact_visit_fn visit,void *user);
guint64 gtk_audio_graph_compact_revision(void);
gboolean gtk_audio_graph_focus_compact(const char *uuid);
void gtk_audio_graph_hide(void);
void gtk_audio_graph_toggle(void);
void gtk_audio_graph_present_pipeline(const char *pipeline_id);
void gtk_volume_toggle(void);
void gtk_volume_toggle_at(GtkWidget *anchor);
/* Script-owned controls can be physically rooted inside the patchbay. */
GtkOverlay *gtk_audio_graph_patchbay_overlay(void);
gboolean gtk_audio_graph_patchbay_active(void);
const char *gtk_audio_graph_hotkey_context(void);
void gtk_audio_graph_present_patchbay(void);
/* Visibility of the autoloaded Wire Sag floating knob (script-owned). */
gboolean gtk_patchbay_wire_knob_visible(void);
void gtk_patchbay_wire_knob_set_visible(gboolean visible);
/* Refresh app-owned routing themes immediately after Theme tab edits. */
void gtk_audio_routing_theme_refresh(void);
/* Stable UUID annotation operations; all run on the GTK owner thread. */
char *gtk_audio_routing_annotation_list(void);
gboolean gtk_audio_routing_annotation_get(const char *uuid, char **text, char **font, double *x, double *y, double *wrap, bool *underline);
char *gtk_audio_routing_annotation_create(const char *text, double x, double y);
gboolean gtk_audio_routing_annotation_update(const char *uuid, const char *text, const char *font, double wrap, bool underline);
gboolean gtk_audio_routing_annotation_move(const char *uuid, double x, double y);
gboolean gtk_audio_routing_annotation_remove(const char *uuid);
gboolean gtk_audio_routing_annotation_editor_active(bool active);

/* Whitelisted script UI binding: persistent, redraws all wire canvases. */
double rr_gtk_routing_wire_sag_get(void);
void rr_gtk_routing_wire_sag_set(double sag);
/* Global, persistent GTK shadow appearance shared by local/server canvases. */
void rr_gtk_routing_wire_style_restore(void);
void rr_gtk_routing_wire_style_controls(GtkWidget *box);
void rr_gtk_routing_shadows_get(double *block_size, double *block_offset,
                                 double *wire_size, double *wire_offset);
void rr_gtk_routing_shadows_set(double block_size, double block_offset,
                                 double wire_size, double wire_offset);
gboolean rr_gtk_routing_shadows_enabled_get(void);
void rr_gtk_routing_shadows_enabled_set(gboolean enabled);
/* Host-persisted, view-only shared typography setting (0.75 to 1.50).
 * Control is reusable in both Local and Remote editor settings popovers. */
double rr_gtk_routing_text_scale_get(void);
void rr_gtk_routing_text_scale_set(double scale);
GtkWidget *rr_gtk_routing_text_scale_controls(void);
/* Client-wide preference shared by local and server Patchbay views. */
gboolean rr_gtk_routing_auto_highlight_get(void);
void rr_gtk_routing_auto_highlight_set(gboolean enabled);
#endif
