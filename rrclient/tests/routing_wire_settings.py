#!/usr/bin/env python3
"""Regression: graph wire preferences live in Wire Settings, not the main gear."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
routing = (root / "rrclient/gtk/gtk.audio-routing.c").read_text()
server = (root / "rrclient/gtk/gtk.server-routing.c").read_text()

for source in (routing, server):
    assert 'gtk_button_set_label(GTK_BUTTON(wire_button), "Wire Settings ▸")' in source
    assert 'gtk_menu_button_set_popover(GTK_MENU_BUTTON(wire_button), wire_popover);' in source
    assert 'rr_gtk_routing_wire_style_controls(wire_box);' in source
    assert 'gtk_container_add(GTK_CONTAINER(wire_popover), wire_box);' in source
    assert 'gtk_widget_show_all(wire_box);' in source

assert 'gtk_label_new("Pin snap tolerance")' in routing
assert 'gtk_label_new("Connect")' not in routing
assert 'gtk_box_pack_start(GTK_BOX(wire_box), highlight_check' in routing
assert 'gtk_box_pack_start(GTK_BOX(wire_box), auto_highlight' in server
assert 'settings_box, rr_gtk_routing_wire_sag_get()' not in routing
assert 'settings_body, rr_gtk_routing_wire_sag_get()' not in server
# Both automatic preferences must be first, before the wire submenu.
assert routing.index('gtk_box_pack_start(GTK_BOX(settings_box), autoplace') < routing.index('gtk_box_pack_start(GTK_BOX(settings_box), wire_button')
assert routing.index('gtk_box_pack_start(GTK_BOX(settings_box), autoplumb') < routing.index('gtk_box_pack_start(GTK_BOX(settings_box), wire_button')
assert server.index('gtk_box_pack_start(GTK_BOX(settings_body), autoplace') < server.index('gtk_box_pack_start(GTK_BOX(settings_body), wire_button')
assert server.index('gtk_box_pack_start(GTK_BOX(settings_body), live_apply') < server.index('gtk_box_pack_start(GTK_BOX(settings_body), wire_button')
# A/Z callouts are for endpoints outside the viewport; avoid covering
# perfectly visible trunk and speaker sockets with redundant name plates.
wire_labels = (root / "rrclient/gtk/gtk.wire-labels.h").read_text()
assert "rr_wire_label_inside(f->viewport,ax,ay)" in wire_labels
assert "rr_wire_label_inside(f->viewport,zx,zy)" in wire_labels
assert "if (rr_wire_label_inside(f->viewport,ax,ay) &&" in wire_labels
# Bulk removal must traverse a mutating PCM link array backwards, and
# include persisted trunk legs even when no direct graph link is painted.
assert "for (gint i=(gint)graph_snapshot->link_count-1;i>=0;i--)" in routing
assert "routing_trunk_detach_wire(&wire)" in routing
assert "g_hash_table_contains(ids,w->terminal)" in routing
# A paired AF waterfall has a direct core binding that can be absent from
# the graph snapshot. Only clear the verified, matching physical input.
assert "info.kind==RR_UTILITY_AF_VIEW && channel>=0 && channel<=1" in routing
assert "const char *bound=channel?info.source_b:info.source_a;" in routing
assert "if(!strcmp(bound,source))" in routing
assert "rr_audio_utility_request(&req);" in routing
print("PASS: routing wire submenu and auto-toggle order")
