#!/usr/bin/env python3
"""Guard the empty-land/ocean map menu and its toolbar integration."""
from pathlib import Path
s=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
start=s.index("static void map_canvas_menu_add_item(")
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
# Layers are an in-tab, resizable sidebar, not a modal popover.
layers=s[s.index("static void map_layers_sidebar_positioned("):s.index("static gboolean map_settings_button_press(",s.index("static void map_layers_sidebar_positioned("))]
assert "gtk_paned_set_position(" in layers
assert "map.layers.sidebar.width" in layers
assert "map.layers.sidebar.visible" in layers
assert "map_layers_sidebar_new(" in layers
assert "gtk_popover_popup(" not in layers
assert "gtk_popover_popdown(" not in layers
assert 'gtk_box_reorder_child(GTK_BOX(options),layers_shortcut,0);' in s
assert 'gtk_toggle_button_new_with_label("Layers")' in s
assert 'gtk_paned_pack1(GTK_PANED(v->layers_paned),layers_sidebar,FALSE,FALSE);' in s
assert 'gtk_paned_pack2(GTK_PANED(v->layers_paned),v->decodes_paned,TRUE,FALSE);' in s
assert 'gtk_box_pack_start(GTK_BOX(panel),scroll,TRUE,TRUE,0);' in s
assert 'g_signal_connect(close,"clicked",G_CALLBACK(map_layers_sidebar_close),v);' in s
assert 'rrclient_database_setting_get("map.layers.sidebar.visible")' in s
assert 'rrclient_database_setting_get("map.layers.sidebar.width")' in s
assert 'if(!v->layers_visible)' in s
assert "map_great_circle_stroke(" in s
assert 'rr_gtk_graph_photo_button_new_named(' in s
assert 'GTK_ORIENTATION_HORIZONTAL,15,200,5' in s
assert 'GTK_ORIENTATION_HORIZONTAL,.25,16.,.25' in s
assert 'gtk_menu_item_new_with_label("Spatial Query…")' in actions
assert 'gtk_button_new_with_label("Spatial Query")' in s
assert 'rr_map_query_spots(&v->store' in actions
assert 'if(clicked)*query_location=*clicked;' in actions
assert 'v->manual_pan=TRUE;' in actions
# Spatial viewport filtering happens before WKB decoding; country label
# anchors are cached per loaded map scale, including older packages.
assert "map_basemap_probe_indexes(v,i);" in s
assert "FROM SpatialIndex " in s and "MbrIntersects(geometry,BuildMbr" in s
assert "v->render_offset_x" in s[s.index("static gboolean map_viewport_bounds("):s.index("static void map_viewport_bind(")]
places=s[s.index("static void draw_places("):s.index("static GArray *map_country_labels(")]
assert "map_basemap_filter(v,index,\"places\")" in places
assert "SELECT name,X(geometry),Y(geometry)" in places
countries=s[s.index("static void draw_countries("):s.index("/* All geometry is rendered")]
assert "map_country_labels(v,index)" in countries and "ST_PointOnSurface" not in countries
assert "g_clear_pointer(&v->country_labels[i],g_array_unref);" in s
print("PASS: map context menu priority, actions, photo and controls")
