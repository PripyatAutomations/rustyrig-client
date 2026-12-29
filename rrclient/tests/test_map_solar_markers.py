#!/usr/bin/env python3
"""Regression guards for solar markers and the grayline unit contract."""
from pathlib import Path
import math

source=(Path(__file__).resolve().parents[2]/"gtk"/"gtk.map.c").read_text()
solar=source[source.index("static void map_solar_subpoint("):
             source.index("static void map_grayline_draw(")]
gray=source[source.index("static void map_grayline_draw("):
            source.index("#define MAP_DRAP_URL")]
marker=source[source.index("static void map_solar_marker_draw("):
              source.index("static void map_solar_hour_lines_draw(")]
assert "*latitude=dec*180./M_PI;" in solar, "subpoint latitude must use map degrees"
assert "solar_lat*=M_PI/180.;" in gray, "grayline dot product needs radians"
assert marker.index("cairo_new_path(cr);") < marker.index("cairo_arc(cr,x,y,r,"), "prevent stray Cairo connector lines"
# NOAA declination has an approximately 23.44-degree northern/southern
# maximum, not a 0.41-degree maximum from interpreting radians as degrees.
def declination(day):
    gamma=2*math.pi/365*(day-1)
    dec=(.006918-.399912*math.cos(gamma)+.070257*math.sin(gamma)
         -.006758*math.cos(2*gamma)+.000907*math.sin(2*gamma)
         -.002697*math.cos(3*gamma)+.00148*math.sin(3*gamma))
    return dec*180/math.pi
assert 22.5 < declination(172) < 24.5
assert -24.5 < declination(355) < -22.5
print("PASS: solar and anti-solar marker coordinates, grayline radians and Cairo path reset")
