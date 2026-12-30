#!/usr/bin/env python3
"""Guard the empty-land/ocean map menu and its toolbar integration."""
from pathlib import Path
s=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
start=s.index("static gboolean map_canvas_menu_add_item(")
end=s.index("static gboolean map_prefix_country_context(",start)
actions=s[start:end]
assert 'map_canvas_menu_add_item(menu,"Layers",layers);' in actions
assert 'map_canvas_menu_add_item(menu,"Settings",settings);' in actions
assert '?"Hide Decode Sidebar":"Show Decode Sidebar"' in actions
assert 'g_idle_add_full(' in s[s.index("static void map_canvas_menu_toolbar_action("):start]
country=s[s.index("static gboolean map_prefix_country_context("):s.index("static gboolean map_canvas_background_context(")]
assert "map_canvas_menu_add_actions(menu,widget);" in country
ocean=s[s.index("static gboolean map_canvas_background_context("):s.index("static gboolean map_spot_details(")]
assert 'event->button!=3' in ocean and "map_canvas_menu_add_actions(menu,widget)" in ocean
signals=s[s.index('g_signal_connect(v->canvas,"button-press-event",G_CALLBACK(map_measure_press)'):s.index('g_signal_connect(v->canvas, "button-release-event"')]
assert signals.index("map_prefix_country_context") < signals.index("map_canvas_background_context")
assert signals.index("map_spot_details") < signals.index("map_canvas_background_context")
for key in ("map-layers-button","map-settings-button","map-decodes-button"):
    assert 'g_object_set_data(G_OBJECT(v->canvas),"'+key+'"' in s
# Modal GTK popovers dismiss on Escape and outside clicks, including the
# map canvas, without dismissing for ordinary layer checkbox changes.
layers=s[s.index("static void map_layers_toolbar_clicked("):s.index("static gboolean map_settings_button_press(",s.index("static void map_layers_toolbar_clicked("))]
assert "gtk_popover_set_modal(GTK_POPOVER(window),TRUE);" in layers
assert "gtk_popover_popup(GTK_POPOVER(window));" in layers
assert "gtk_popover_popdown(GTK_POPOVER(v->layers_window));" in layers
assert "map_great_circle_stroke(" in s
assert 'rr_gtk_graph_photo_button_new_named(' in s
assert 'GTK_ORIENTATION_HORIZONTAL,15,200,5' in s
assert 'GTK_ORIENTATION_HORIZONTAL,.25,16.,.25' in s
print("PASS: map context menu priority, actions, photo and controls")
