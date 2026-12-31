#!/usr/bin/env python3
"""Source contracts for room transport lifecycle and compact graph faces."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
audio = (root / "gtk/gtk.audio-routing.c").read_text()
logic = (root / "gtk/gtk.control-graph.c").read_text()

assert 'g_str_has_prefix(n->id, "room.audio.")' in audio
assert 'g_str_has_prefix(n->id, "room.ptt.")' in audio
assert '"INACTIVE — join the room to activate its transport"' in audio
assert '"INACTIVE — join the room to activate PTT"' in audio
assert '.deleted = missing_provider' in audio
# Sound sources suppress their three-row diagnostics in both paint and hit geometry.
assert audio.count('!strcmp(n->id, "local.ui.sounds.hq")') >= 2
assert 'nodes[i].pcm_stats = !ui_sound_source' in audio
assert 'face.pcm_stats = !ui_sound_source' in audio
# NOT gates have an independent whole-stream PCM lane, not sample-level data ports.
assert 'whole stream, never interpreted sample by sample' in logic
assert '"PCM IN"' in logic and '"PCM OUT"' in logic
assert '"DATA IN"' not in logic and '"DATA OUT"' not in logic
print("PASS: room lifecycle, compact UI sound face and logic PCM labels")
