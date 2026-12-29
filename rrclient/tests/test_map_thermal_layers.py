#!/usr/bin/env python3
"""Static guards for dual-unit measurements, thermal layers and GTK row DnD."""
from pathlib import Path
s=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
section=lambda start,end:s[s.index(start):s.index(end,s.index(start))]
scale=s[s.index("static void map_draw_scale("):s.index("static void map_measure_format(")]
# Use explicit range because the next 'static void' may be a forward helper.
assert 'v->measure_metric?metric:imperial' in scale
assert 'v->measure_metric?imperial:metric' in scale
measure=section("static void map_measure_format(","static void map_measure_units_changed(")
assert '"%s (%s)"' in measure
assert 'v->measure_metric?metric:imperial' in measure
assert 'v->measure_metric?imperial:metric' in measure
for layer in ("MAP_SEA_TEMP_GRADIENT","MAP_SEA_TEMP_POINTS","MAP_LAND_TEMP"):
    assert s.count(layer)>5, layer
assert "map_wms_draw(v,cr,w,h,3)" in s
assert "map_land_temperature_draw(v,cr,w,h)" in s
assert "map_sea_points_draw(v,cr,w,h)" in s
assert "map_sea_points_refresh(NULL)" in s
assert "map_sea_points_load_cache(v)" in s
assert "v->sea_points_stopping=TRUE" in s
assert "fields[18],&celsius" in s, "NDBC WTMP is column 18 (zero-based)"
assert "g_date_time_new_utc(" in s
assert "celsius>=-3. && celsius<=45." in s
land=section("static void map_land_temperature_draw(","static gboolean map_sea_points_context(")
assert "geometry(&reader,cr,v,w,h,0)" in land
assert "cairo_clip(cr)" in land
assert "station->has_temperature" in land
assert "v->metar_snapshot" in land
assert "!v->layer_visible[MAP_LAND_TEMP]" in section("static void map_metar_draw(","static gboolean map_metar_context(")
assert "NCEP_Global_Best:tmp2m" in s and "nesdisBLENDEDsstDNDaily:analysed_sst" in s
assert "version=1.3.0" in s and "bbox=-89.99,-179.99,89.99,180.0" in s
drag=section("static GtkTargetEntry map_layer_drag_targets[]=","/* Layer rows deliberately")
for token in ('gtk_selection_data_set','gtk_selection_data_get_data',
              'GTK_TARGET_SAME_APP','memmove','map_layers_apply(&map_view)',
              'g_idle_add(map_layer_rebuild_idle,NULL)'):
    assert token in drag,token
rows=section("static void map_layers_rebuild(MapView *v) {","static gboolean map_layers_window_scroll(")
assert "gtk_drag_source_set(grip" in rows
assert "gtk_drag_dest_set(group" in rows
assert 'gtk_button_new_with_label(n?"▼":"▲")' not in rows
assert "map_layer_drag_received" in rows
saved=section("static void map_layers_load(","static void map_layers_apply(")
assert "id==MAP_SEA_TEMP_GRADIENT || id==MAP_SEA_TEMP_POINTS" in saved
assert "order[where]!=MAP_APRS_TRAILS" in saved
print("PASS: dual units, independent thermal feeds, safe row DnD and saved order")
