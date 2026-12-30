#!/usr/bin/env python3
"""Saved marker creation shares toolbar/canvas editor and persists symbols."""
from pathlib import Path
src=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
assert 'g_key_file_set_integer(key,m->uuid,"symbol"' in src
assert 'g_key_file_get_integer(key,groups[i],"symbol",NULL)' in src
draw=src[src.index("static void map_user_markers_draw("):
         src.index("static MapUserMarker *map_user_marker_at(")]
for n in range(1,6):
    assert f"case {n}:" in draw
edit=src[src.index("static gboolean map_saved_marker_edit("):
         src.index("static void map_saved_marker_edit_clicked(")]
for token in ('"Pushpin","Dot","Star","Diamond","Flag","Cross"',
              'gtk_entry_new(),*lon=gtk_entry_new()',
              'g_ascii_strtod(latitude,&endlat)',
              'g_ascii_strtod(longitude,&endlon)',
              "grid_valid?bounds.lat:latitude_value",
              "grid_valid?bounds.lon:longitude_value",
              "g_strlcpy(marker->name,label",
              "marker->symbol=",
              "if(saved)break;",
              '"Place Marker"'):
    assert token in edit,token
assert 'marker.lat=location->has_location?location->lat:NAN' in edit
assert 'marker.lon=location->has_location?location->lon:NAN' in edit
assert 'map_saved_marker_edit(&marker,TRUE)' in edit
menu=src[src.index("static void map_canvas_menu_add_actions(GtkWidget *menu,GtkWidget *canvas) {"):
         src.index("static gboolean map_prefix_country_context(",src.index("static void map_canvas_menu_add_actions(GtkWidget *menu,GtkWidget *canvas) {"))]
assert 'gtk_menu_item_new_with_label("Place Marker…")' in menu
assert 'map-last-context-location' in menu
assert 'map_measure_pixel_to_geo(&map_view,event->x,event->y,w,h' in menu
assert 'map_place_marker_context_capture' in src
assert 'G_CALLBACK(map_place_marker_button_clicked)' in src
assert 'G_CALLBACK(map_lookup_grid_clicked)' not in src
assert 'map_user_marker_add(' not in src
print("PASS: marker symbols, grid/coordinate validation, canvas context and toolbar")
