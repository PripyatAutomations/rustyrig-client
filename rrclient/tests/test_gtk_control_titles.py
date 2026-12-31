#!/usr/bin/env python3
"""Guard UI-control titles, UUID identity and Properties dispatch across views.

Source-level regression checks only; GUI behavior is verified manually.
"""
from pathlib import Path

s = (Path(__file__).resolve().parents[1] / "gtk/gtk.audio-routing.c").read_text()

def section(start, end):
    return s[s.index(start):s.index(end, s.index(start) + len(start))]

struct = section("typedef struct routing_compact_control {", "} routing_compact_control_t;")
assert "title[128]" in struct and "uuid[40]" in struct
assert "move_handle" not in struct and "label_widget" not in struct
apply = section("static void routing_compact_apply_widget(", "static double routing_compact_current(")
assert "control->title[0]?control->title:control->label" in apply
assert "rr_floating_panel_set_title(control->panel" in apply

add = section("static void routing_compact_add(", "static void routing_compact_save(")
assert 'g_strlcpy(control->title,control->label,sizeof(control->title));' in add
assert "rr_floating_panel_set_compact(" not in add
assert "GtkWidget *handle = gtk_event_box_new()" not in add
assert "rr_floating_panel_set_properties_callback(" in add

# Switch faces stay compact and centered instead of stretching across the
# entire control body; rocker labels remain inside the narrower face.
switch_draw = section("static gboolean routing_switch_draw(", "static gboolean routing_switch_press(")
assert "switch_round_rect(cr,left,8,width,32" in switch_draw
assert 'const double width = rocker ? 48. : 42.;' in switch_draw
assert "switch_round_rect(cr,29,10,42,28,14)" in switch_draw

save = section("static void routing_compact_save(", "static char *routing_compact_field(")
assert '"title"' in save and "control->title" in save
restore = section("static void routing_compact_restore(", "static ",)
assert 'routing_compact_field(parts[i], "title")' in s
assert "rr_floating_panel_set_title(item->panel,item->title)" in s

switch = section("static const rr_property_descriptor_t switch_properties[]=", "static routing_compact_control_t *compact_control_find(")
numeric = section("static const rr_property_descriptor_t compact_metadata[]=", "static gboolean compact_metadata_visible(")
for descriptors in (switch, numeric):
    assert '.name="title",.label="Title"' in descriptors
    assert '.name="name",.label="Internal name"' in descriptors

sw_preflight = section("static rr_control_result_t switch_configure(", "static const rr_block_property_provider_t switch_provider=")
assert '(!strcmp(key,"title")' in sw_preflight
assert "sizeof(control->title)" in sw_preflight

dispatch = section("static void routing_open_block_properties(const char *id) {", "static void routing_widget_properties(")
assert 'g_uuid_string_is_valid(id+8)' in dispatch
assert 'gtk_block_properties_dialog(id+8,graph_canvas)' in dispatch
context = section("static gboolean routing_compact_context(", "static void routing_compact_restore_one(")
assert 'gtk_menu_item_new_with_label("Properties")' in context
assert "rr_block_property_resolve(control->uuid" not in context
assert 'routing_context_append_actions(menu, control->uuid);' in context

print("PASS: control Title persistence, identity, validation and UI/Routing Properties paths")
