#!/usr/bin/env python3
"""Map marker hover, scale-owned controls, and compact toolbar guards."""
from pathlib import Path
src=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
scale=src[src.index("static double map_scale_x("):
          src.index("static gboolean map_hf_xml_number(")]
assert "map_scale_control_hit(" in scale
assert 'const char *symbols[]={"−","+","⌖"};' in scale
assert "cairo_rectangle(cr, x - 8., base - 76." in scale
assert "legend_bottom_left" in scale
zoom=src[src.index("static void map_zoom_to_receiver("):
         src.index("static gboolean scroll_event(")]
assert "map_follow_position(v,&lat,&lon)" in zoom
assert 'if(!strcmp(v->follow_target,"station"))return;' in zoom
assert "map_listening_sources(v,gtk_audio_routing_snapshot_view()" in zoom
assert "v->zoom=MAX(v->zoom,4.)" in zoom
assert "v->center_pending=TRUE" in zoom
assert "map_scale_control_hit(" in zoom
options=src[src.index("GtkWidget *options = gtk_box_new("):
            src.index("GtkWidget *follow_combo=gtk_combo_box_text_new();")]
assert "map_zoom_button_clicked" not in options
assert 'gtk_button_new_with_label("−")' not in options
signals=src[src.index('g_signal_connect(v->canvas,"query-tooltip",'):
            src.index('g_signal_connect(v->canvas, "button-release-event"')]
assert "map_scale_tooltip" in signals
assert "map_marker_summary_tooltip" in signals
assert "map_scale_press" in signals
hover=src[src.index("static gboolean map_marker_summary_tooltip("):
          src.index("static gboolean map_layers_window_scroll(")]
for token in ("map_listening_sources(v,","v->receivers","MAP_SEA_TEMP_POINTS","MAP_USGS_QUAKES",
              "MAP_METAR_OBS","MAP_POTA","v->store.spots",
              "sqlite3_finalize(q);","g_strndup(message?message",):
    assert token in hover,token
assert "font-size: 9pt; border-radius: 4px" in src
print("PASS: map hover providers, scale navigation and low-DPI toolbar styles")
