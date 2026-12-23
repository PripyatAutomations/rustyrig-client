#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Source invariants: menu topology, explicit route scope, selected page.
set -eu
cd "$(dirname "$0")/../.."
python3 - <<'PY'
from pathlib import Path
routing = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
media = Path("rrclient/events.c").read_text()
audio = Path("rrclient/audio.c").read_text()
assert 'routing_add_category(menu, "Audio Device")' in routing
assert 'routing_add_subitem(devices, "Physical Device…", "pulse-device")' in routing
assert 'routing_add_subitem(devices, "Virtual Device", "vrig")' in routing
assert 'routing_pending_device_page = rr_logic_canvas_get_page();' in routing
assert 'routing_place_new_block(created, routing_pending_device_page,' in routing
assert 'routing_place_new_block(id, rr_logic_canvas_get_page(), x, y);' in routing
assert 'routing_block_assign_page(id, page);' in routing
assert 'routing_position_save(id, pos);' in routing
assert 'x < xlow || y < ylow' in routing
assert 'rr_vrig_block_request(&(rr_vrig_block_request_t)' in routing
assert 'strcasecmp(cmd, "feedback") == 0' in media
assert 'event_emit_dict("media.feedback", cptr, d)' in media
assert 'rr_audio_engine_jitter_policy(target, id, 2, 4, 15)' in audio
print("PASS: audio device Add menu/page/placement and feedback/jitter wiring")
PY
