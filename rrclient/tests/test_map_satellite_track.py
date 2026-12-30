#!/usr/bin/env python3
"""Selected satellite ground-track style and seam continuity guards."""
from pathlib import Path

source=(Path(__file__).resolve().parents[1]/"gtk"/"gtk.map.c").read_text()
start=source.index("static void map_sgp4_track_phase(")
end=source.index("static void map_metar_draw(",start)
track=source[start:end]
assert "1440./selected->mean_motion" in track
assert "map_sgp4_track_phase(v,cr,selected,now,w,h," in track
assert ".5*orbit_min,3.5*orbit_min,TRUE" in track
assert "upcoming?.62:.91" in track
assert "if(upcoming)cairo_set_dash" in track
assert "cairo_rectangle(cr,0.,0.,(double)w,(double)h);" in track
assert "cairo_clip(cr);" in track
assert "x+=round((last_x-x)/world)*world" in track
assert "x+=copy*world;" in track
assert "cairo_restore(cr);" in track

# An orbit passing across the antimeridian should unwrap locally, not draw
# a 340-degree horizontal slash or terminate in the middle of a map.
def unwrap(xs,period):
    last=None
    result=[]
    for x in xs:
        x+=round(((500 if last is None else last)-x)/period)*period
        result.append(x)
        last=x
    return result
wrapped=unwrap([950,980,15,45,80],1000)
assert wrapped==[950,980,1015,1045,1080],wrapped
# The translated copy makes the exact edge-crossing segments available to
# Cairo's viewport clip without inventing an artificial extrapolated route.
copy=[x-1000 for x in wrapped]
assert copy[1]<0<copy[2] and copy[-1]>0
print("PASS: satellite pass style, orbit period, and wrapped viewport clipping")
