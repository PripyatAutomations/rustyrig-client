#!/usr/bin/env python3
"""Guard METAR weather icon parsing, data reuse and decluttering wiring."""
from pathlib import Path
root=Path(__file__).resolve().parents[1]
mapc=(root/"gtk/gtk.map.c").read_text()
parser=(root/"map.metar.c").read_text()
header=(root.parent/"inc/rrclient/map.metar.h").read_text()
tests=(root/"tests/map_metar.c").read_text()

assert "MAP_LAND_TEMP, MAP_WEATHER_ICONS, MAP_LAYER_COUNT" in mapc, "append stable layer ID"
assert 'Weather condition icons (METAR)' in mapc
assert "id==MAP_WEATHER_ICONS" in mapc
assert "i!=MAP_LAND_TEMP && i!=MAP_WEATHER_ICONS &&" in mapc, "default off"
assert "id==MAP_LAND_TEMP || id==MAP_WEATHER_ICONS)" in mapc, "saved-order migration"
assert "v->layer_visible[MAP_WEATHER_ICONS]" in mapc
assert "map_weather_icons_draw(v,cr,w,h);" in mapc
assert "map_weather_icons_tooltip" in mapc
assert "map_weather_icons_context" in mapc
assert "map_metar_refresh(NULL);" in mapc
refresh=mapc[mapc.index("static gboolean map_metar_refresh("):
             mapc.index("static void map_metar_load_cache(",mapc.index("static gboolean map_metar_refresh("))]
assert "v->layer_visible[MAP_METAR_OBS]" in refresh
assert "v->layer_visible[MAP_LAND_TEMP]" in refresh
assert "v->layer_visible[MAP_WEATHER_ICONS]" in refresh
assert "const guint layers[]={MAP_METAR_OBS,MAP_WEATHER_ICONS,MAP_LAND_TEMP};" in refresh
assert refresh.count("g_subprocess_newv(")==1, "reuse existing request"
pins=mapc[mapc.index("static GArray *map_weather_pins("):
          mapc.index("static void map_weather_cloud(")]
assert all(x in pins for x in ("pins->len<cap","fabs(other->x-x)<spacing",
                                 "RR_MAP_METAR_WEATHER_UNKNOWN","p->observed_at",
                                 "10800"))
assert "map_marker_draw_scale" in mapc
assert "rr_map_metar_weather_t weather;" in header
assert 'dict_get(d,key,NULL)' in parser
assert '"[%u].wxString"' in parser
assert '"[%u].clouds[0].cover"' in parser
assert '"[%u].obsTime"' in parser
assert "RR_MAP_METAR_WEATHER_UNKNOWN" in parser
for condition in ("THUNDER","SNOW","RAIN","FOG","CLOUDY","PARTLY_CLOUDY","CLEAR","UNKNOWN"):
    assert f"RR_MAP_METAR_WEATHER_{condition}" in tests
print("PASS: independently toggled, source-reusing, decluttered METAR icons")
