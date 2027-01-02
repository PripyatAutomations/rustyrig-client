#!/usr/bin/env python3
"""Offline civil time zones and top-rail labels."""
from pathlib import Path
root=Path(__file__).resolve().parents[2]
code=(root/"rrclient/gtk/gtk.map.c").read_text()
importer=(root/"tools/mapdata-import.py").read_text()
fetch=(root/"packaging/mapdata-fetch.sh").read_text()
assert "MAP_TIMEZONES, MAP_LAYER_COUNT" in code
assert "i!=MAP_SOLAR_HOUR_LINES && i!=MAP_TIMEZONES" in code
assert "ne%d_timezones" in code and "AsBinary(geometry),zone" in code
assert "map_timezones_labels_draw(v,cr,w,h)" in code
assert "const double top=MAX(0.,north_y)+2." in code
assert "used[j].row==row" in code and "if(row==2)continue;" in code
assert "UTC%c%d:%02d" in code
assert "Standard UTC offsets" in code and "daylight saving is not applied" in code
assert "missing_timezone" in code and "Update maps…" in code
assert "rr_timezone_labels" in importer and "PointOnSurface(geometry)" in importer
assert "ne_10m_time_zones.zip" in fetch
assert '--timezones "$work/ne_10m_time_zones.zip"' in fetch
print("PASS: timezone polygon import, optional dataset and top label rail")
