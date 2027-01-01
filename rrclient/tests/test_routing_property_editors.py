#!/usr/bin/env python3
"""Static UI/core regression guards; not a substitute for GTK/live PCM tests."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
gtk = (root / "gtk/gtk.audio-routing.c").read_text()
core = (root / "audio.blocks.c").read_text()

for required in (
    "static void routing_modem_edit_dialog(unsigned slot)",
    "routing_modem_edit_dialog(slot);",
    "routing_modem_edit_dialog(modem_slot);",
    "GtkWidget *mode=gtk_combo_box_text_new();",
    "GtkWidget *choices=gtk_combo_box_text_new();",
    "rr_modem_ui_has_value_choices(selected)",
    "rr_local_modem_configure(slot,type,worker_mode,parameter)",
    "static gboolean routing_af_waterfall_properties(unsigned slot)",
    "if(kind==RR_UTILITY_AF_VIEW)",
    "return routing_af_waterfall_properties(existing);",
    'gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate),"auto"',
    'gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate),"16000"',
    'gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate),"44100"',
    'gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rate),"48000"',
):
    assert required in gtk, f"Missing UI property contract: {required}"
for required in (
    "r->kind == RR_UTILITY_AF_VIEW ||",
    "r->action == 'I' || r->action == 'J' || r->action == 'P'",
    "if(u->info.kind==RR_UTILITY_AF_VIEW &&",
    'util_save(slot,"rate","auto")',
    "if (u->info.rate_auto) {",
    "source_rate=audio_modem_capture_source_rate(source);",
    "if (source_rate && format->sample_rate_hz!=source_rate)",
    "rr_audio_graph_set_pcm_rates(graph, id,",
    "u->info.rate_auto ? 0u : u->info.rate_hz, 0u)",
    "(u->info.kind == RR_UTILITY_AF_VIEW && u->info.rate_auto)",
):
    assert required in core, f"Missing AF rate contract: {required}"

assert "rr_audio_utility_request(&req);" in gtk
print("PASS: modem dropdown and AF waterfall Auto/fixed clock property guards")
