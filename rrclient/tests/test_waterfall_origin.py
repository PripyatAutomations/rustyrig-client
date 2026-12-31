#!/usr/bin/env python3
"""Source-level safeguards for independently persistent waterfall origins."""
from pathlib import Path

root=Path(__file__).resolve().parents[2]
wf=(root/"rrclient/gtk/gtk.spectrum.c").read_text()
gpu=(root/"rrclient/gtk/gtk.waterfall.gpu.h").read_text()
for mode in ("af","rf"):
    assert f'waterfall_origin_load(&p->origin_2d_key,&p->origin_2d,p->gain_setting_key,"{mode}","origin-2d",WF_ORIGIN_TOP)' in wf
    assert f'waterfall_origin_load(&p->origin_3d_key,&p->origin_3d,p->gain_setting_key,"{mode}","origin-3d",WF_ORIGIN_BOTTOM)' in wf
assert wf.count('waterfall_origin_menu(&p->origin_2d,p->origin_2d_key')==2
assert wf.count('waterfall_origin_menu(&p->origin_3d,p->origin_3d_key')==2
assert 'waterfall_origin_reverse_2d(origin)?available-1-y:y' in wf
assert 'origin==WF_ORIGIN_LEFT ? base : height-base' in wf
assert 'cairo_rectangle(cr,0.,0.,w,plot_h);' in wf
assert 'cairo_rectangle(cr,0.,0.,RR_BRIDGE_SPECTRUM_BINS,depth);' in wf
assert 'scene.horizontal=geom.horizontal;' in wf
assert 'scene.reverse_time=waterfall_origin_reverse_3d(origin);' in wf
assert 'rr_wf_gl_peak_vertex' in gpu
assert 'scene->reverse_time?scene->plot_height-base:base' in gpu
assert 'wf_3d_point' in wf
assert 'if(scene->horizontal)' in gpu
assert 'rr_wf_gl_scene_vertex(scene,' in gpu
print("waterfall origin source contracts: PASS")
