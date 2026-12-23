#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Static contract checks; these need no running GTK compositor or server.
set -eu
cd "$(dirname "$0")/../.."
python3 - <<'PY'
from pathlib import Path
ui = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
logic = Path("rrclient/gtk/gtk.control-graph.c").read_text()
core = Path("rrclient/audio.blocks.c").read_text()
logging = Path("rrclient/gtk/gtk.logview.c").read_text()
for value, title in [
    ('"900", "15 minutes"', "15 minutes"),
    ('"1800", "30 minutes"', "30 minutes"),
    ('"3600", "1 hour"', "1 hour"),
    ('"4294967295", "Until Restart"', "Until Restart")
]:
    assert value in logging, title
assert 'remaining == G_MAXUINT' in logging
assert 'routing_add_category(logic, "Constants")' not in ui
assert '"Constant TRUE"' in ui and '"Constant FALSE"' in ui
assert 'routing_open_block_properties(' in ui
assert 'routing_utility_dialog(\'Y\', slot)' in ui
assert 'routing_open_block_properties(b->id)' in ui
assert 'routing_onair_ptt_properties(which);' in ui
assert 'Virtual Rig Properties' in ui
assert 'properties(b, parent);' in logic
assert 'RR_UTILITY_TONE_FREQ, RR_UTILITY_TONE_TOL' in ui
assert 'tone_pin_check[i] = gtk_check_button_new();' in ui
assert "req.action = 'H'" not in ui or " .action = 'H'" in ui
assert "if (r->action == 'H')" in core
assert 'disconnect its control cable first' in core
assert 'rr_audio_utility_pin_exposed(slot, pins[i].bit)' in core
assert 'rr_audio_utility_pin_exposed(slot, r->port_id)' in core
print("PASS: Logging TTL menu, no duplicate constants, block properties and safe pin exposure")
PY
