#!/usr/bin/env python3
"""Guard unified SDR/rig map sources, rings, spot paths and quake symbols."""
from pathlib import Path
s=(Path(__file__).resolve().parents[1]/"gtk/gtk.map.c").read_text()
def section(begin,end):
    return s[s.index(begin):s.index(end,s.index(begin))]
sources=section("static guint map_listening_sources(","static void map_path_distance_bearing(")
assert "rrclient_receiver_is_connected_any(r->url)" in sources
assert "rrclient_local_bridge_ui_connected(r->url)" in sources
assert "v->rig_locator_count" in sources
assert "rig->online" in sources
assert "rr_map_grid_bounds(rig->grid" in sources
rings=section("static void map_listening_distance_rings(","static gint map_listening_match(")
assert "sources[k].lat" in rings and "sources[k].lon" in rings
assert "MAP_DISTANCE_RINGS" in rings
assert all(x in rings for x in ("1000.","3000.","5000.","10000."))
assert "station_lat" not in rings and "station_lon" not in rings
paths=section("static void map_listening_overlay_draw(","/* Never read the core-owned receiver directory")
assert "map_listening_distance_rings(v,cr,w,h,sources,count)" in paths
assert "PARTITION BY receiver_origin,callsign COLLATE NOCASE" in paths
assert "receiver_origin<>''" in paths
match=section("static gint map_listening_match(","static gchar *map_marker_receiver_distance(")
assert 'g_str_has_prefix(source,"url:")' in match
assert 'g_str_has_prefix(source,"room:")' in match
assert "return count==1" not in match
assert "map_listening_match(graph,sources,count,source)" in paths
assert "receiver_grid" in paths
assert "map_path_distance_bearing(receiver.lat,receiver.lon" in paths
assert "map_path_distance_bearing(sources[k].lat,sources[k].lon" not in paths
assert "map_captured_receiver_details" in s
assert "map_great_circle_stroke(v,cr,w,h," in paths
assert all(x in paths for x in ("MAP_LOCAL_PATHS","MAP_WSPR","MAP_LOCAL_FT_PATHS"))
assert "map_local_paths_draw(" not in s
assert "map_distance_rings_draw(" not in s
quakes=section("static void map_quakes_draw(","static gboolean map_quakes_context(")
assert "Seismograph waveform" in quakes
assert "cairo_line_to(cr,x+trace*.25,y-trace*.38)" in quakes
assert "cairo_arc(cr,x,y,r" not in quakes
defaults=section("static void map_layers_load(","static void map_layers_apply(")
assert "i!=MAP_DISTANCE_RINGS" not in defaults, "rings should default on"
print("PASS: live SDR/rig rings, source-specific great-circle paths, earthquake glyph")
