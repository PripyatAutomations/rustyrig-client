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
print("PASS: stable native-page coordinates/INSIDE, selection and staged Apply guards")
