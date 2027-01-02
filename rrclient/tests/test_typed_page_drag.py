#!/usr/bin/env python3
"""Source regression guard for native typed-page selection and drag routing."""
from pathlib import Path
root = Path(__file__).resolve().parents[1] / "gtk"
shared = (root / "gtk.typed-factory.menu.h").read_text()
local = (root / "gtk.audio-routing.c").read_text()
remote = (root / "gtk.server-routing.c").read_text()
assert "rr_gtk_typed_page_block_hit(" in shared
assert "rr_gtk_typed_page_block_position(" in shared
assert "rr_compound_graph_set_position(draft,instance," in shared
assert "rr_compound_catalog_publish(cat,name," in shared
assert "if(selected && *selected)" in shared
# Face rendering, INSIDE hit tests and motion must share fixed world coords.
assert "const double face_x=20.;" in shared
assert ".x=20.,.y=80.," in shared
assert "n->x=identity[i].x;" in shared
assert "const double nx=node.x,ny=node.y;" in shared
assert "const double shift=MAX(0.,290.-min_x)" not in shared
assert "MAX(300.,x)" in shared

assert "if(routing_typed_block_press(event))" in local
assert "if(routing_typed_block_motion(event))" in local
assert "routing_typed_origin_x+x-routing_typed_pointer_x" in local
assert "routing_typed_drag[0]=0;" in local
assert "if(audio_typed_block_press(event))" in remote
assert "if(audio_typed_block_motion(event))" in remote
assert "audio_typed_origin_x+x-audio_typed_start_x" in remote
assert "!audio_editable || !audio_lock_mine" in remote
assert "rr_audio_route_document_compounds_put(" in remote
assert "audio_dirty=TRUE;" in remote
assert "audio_status_set(\"IC block moved in typed-page draft; Apply pending.\")" in remote
# Both ordinary graph contexts offer a new destination even with only
# one page. Creation uses the existing dialog, and move targets are retained
# across its nested loop. The typed-page selector cannot hide moved blocks.
editor = (root / "gtk.compound-editor.h").read_text()
assert "if (!routing_only)" in editor
for source in (local, remote):
    assert 'gtk_menu_item_new_with_label("New Page...")' in source
    assert 'gtk_separator_menu_item_new()' in source
    assert '&new_type,move_ids != NULL)' in source
assert 'routing_send_selection_to_page(move_ids, id);' in local
assert 'g_ptr_array_ref(ids);' in local
assert 'audio_page_move_group_ids(g_ptr_array_index(move_ids, 0), id, move_ids)' in remote
assert 'if (ids && found != ids->len)' in remote
assert 'audio_page_new_menu_item(pages, id);' in remote
print("PASS: stable native-page coordinates/INSIDE, selection and staged Apply guards")
