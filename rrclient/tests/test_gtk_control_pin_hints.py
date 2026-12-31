#!/usr/bin/env python3
"""Guard inherited numeric pin ranges and suggested control increments.

Source-level checks; GTK behavior is verified during manual testing.
"""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
ui = (root / "gtk/gtk.audio-routing.c").read_text()
audio = (root / "audio.blocks.c").read_text()

def section(source, start, end):
    a = source.index(start)
    return source[a:source.index(end, a + len(start))]

hints = section(ui, "static void routing_compact_apply_hints(", "/* Keep the selector's textual options")
assert 'g_str_has_prefix(control->id, "U|")' in hints
assert "utility_target && hinted_range" in hints
assert "control->has_minimum" in hints and "control->has_maximum" in hints
assert "control->has_step" in hints

adopt = section(ui, "static void routing_compact_adopt_utility_pin(", "static void routing_compact_bind_utility(")
assert "meta->has_range" in adopt
assert "control->hint_min = " in adopt and "control->hint_max = " in adopt
assert "control->hint_step = " in adopt
assert "control->has_minimum =" not in adopt
assert "control->has_maximum =" not in adopt
assert "control->has_step =" not in adopt
assert "control->has_unit = TRUE" in adopt

bind = section(ui, "static void routing_compact_bind_utility(", "static void routing_compact_schedule_save(")
assert "routing_compact_adopt_utility_pin(control, meta)" in bind
assert "routing_compact_apply_hints(control)" in bind
assert "routing_compact_apply_widget(control)" in bind

create = section(ui, "if (utility) {\n               rr_audio_utility_port_t *meta", "routing_compact_save(new_control)")
assert "routing_compact_adopt_utility_pin(new_control, meta)" in create
assert "new_control->has_minimum = " not in create
assert "new_control->has_step = " not in create

drag = section(ui, "const gboolean adopt_range = !item->has_minimum", "g_snprintf(req.source")
assert "routing_compact_adopt_utility_pin(item, &meta[m])" in drag
assert "item->has_step = TRUE" not in drag

restore = section(ui, "static void routing_compact_restore(void) {", "/* Display filters affect only what is painted and hit-tested")
assert "routing_compact_parse_number(hmin, &item->hint_min)" in restore
assert "routing_compact_parse_number(hmax, &item->hint_max)" in restore
assert "routing_compact_parse_number(hstep, &item->hint_step)" in restore

# Beep Buster sensitivity advertises 0..10 with a useful fine increment.
assert "pins[i].bit == RR_UTILITY_SENSITIVITY ? .1" in audio
assert '{RR_UTILITY_SENSITIVITY, "SENSITIVITY", RR_UTILITY_NUMBER, false, "", true, 0, 10}' in audio

print("PASS: numeric controls inherit pin ranges and suggested steps without marking hints as overrides")
