#!/usr/bin/env python3
"""Regression guard: GStreamer typed pages expose a separate LV2 Add browser."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] / "gtk/gtk.typed-factory.menu.h").read_text()
assert 'scan->type==RR_AUDIO_PAGE_LV2 && !lv2' in source
assert 'scan->type!=RR_AUDIO_PAGE_GSTREAMER' in source
assert 'if(type==RR_AUDIO_PAGE_LV2 || type==RR_AUDIO_PAGE_GSTREAMER)' in source
assert 'rr_gtk_graph_menu_category(menu,"LV2")' in source
assert 'g_signal_connect(browse,"activate",G_CALLBACK(rr_gtk_lv2_browse),b)' in source
assert 'strcmp(provider,"gst") && strcmp(provider,"lv2")' in source
assert 'g_strdup("lv2")' in source
assert 'rr_gtk_typed_factory_pads(factory)' in source
assert 'type==RR_AUDIO_PAGE_GSTREAMER && (lv2 || gr)' in source
local = (Path(__file__).resolve().parents[1] / "gtk/gtk.audio-routing.c").read_text()
remote = (Path(__file__).resolve().parents[1] / "gtk/gtk.server-routing.c").read_text()
assert 'rr_gtk_typed_factory_menu(menu,domain,' in local
assert 'rr_gtk_typed_factory_menu_rows(menu,type,' in remote
print("PASS: local and remote GStreamer Add > LV2 browser and typed insertion")
