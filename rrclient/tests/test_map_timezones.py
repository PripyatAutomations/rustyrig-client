#!/usr/bin/env python3
"""Offline civil time zones: cache-on-enable and indexed rendering."""
from pathlib import Path
root=Path(__file__).resolve().parents[2]
code=(root/"rrclient/gtk/gtk.map.c").read_text()
importer=(root/"tools/mapdata-import.py").read_text()
fetch=(root/"packaging/mapdata-fetch.sh").read_text()
assert "MAP_TIMEZONES, MAP_LAYER_COUNT" in code
assert "i!=MAP_SOLAR_HOUR_LINES && i!=MAP_TIMEZONES" in code
assert "map_timezones_labels_draw(v,cr,w,h)" in code
assert "used[j].row==row" in code and "if(row==2)continue;" in code
assert "UTC%c%d:%02d" in code
assert "map_timezone_fetch(v);" in code
assert "map_timezone_db(v,NULL) || v->timezone_attempt" in code
assert 'sqlite3_db_filename(v->store.map,"main")' in code
assert "FROM SpatialIndex WHERE f_table_name='rr_timezones'" in code
assert "CreateSpatialIndex('rr_timezones','geometry')" in importer
assert 'db.execute("BEGIN IMMEDIATE")' in importer
assert "GeomFromWKB(?,4326)" in importer
assert "rr_timezone_labels" in importer
assert "--timezones-only" in fetch and '--cache-db "$cache"' in fetch
assert 'ne_10m_time_zones.zip' not in fetch[fetch.index('for scale in $scales; do'):]
print("PASS: on-demand geography cache and timezone viewport query")
