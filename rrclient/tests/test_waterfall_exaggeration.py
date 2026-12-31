#!/usr/bin/env python3
"""Waterfall exaggeration is per-view and presentation-only (source contract)."""
from pathlib import Path

code = (Path(__file__).resolve().parents[2] / "rrclient/gtk/gtk.spectrum.c").read_text()
assert "waterfall_exaggerate(double v,double factor)" in code
assert "CLAMP(factor,1.,5.)" in code
assert "gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,1.,5.,.1)" in code
# The GTK menu itself may not capture scale dragging. Open an independent
# dialog only after its context-menu input grab is released.
assert 'gtk_menu_item_new_with_label("Exaggeration…")' in code
assert "wf_exaggeration_dialog_idle" in code
assert "g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,wf_exaggeration_dialog_idle" in code
assert 'g_signal_connect(scale,"value-changed"' in code
assert "gtk_dialog_run(GTK_DIALOG(dialog))" in code
assert code.count("waterfall_exaggeration_item(&p->exaggeration") == 2
assert code.count("waterfall_exaggeration_load(p->exaggeration_key)") == 2
assert code.count("g_free(p->exaggeration_key)") == 2
assert "waterfall_exaggeration_load(af->exaggeration_key)" in code
assert "waterfall_exaggeration_load(rf->exaggeration_key)" in code
assert "double normalized=waterfall_exaggerate(level(db,p->display_gain_db),p->exaggeration)" in code
assert "values[i]=waterfall_exaggerate(strength,p->exaggeration)" in code
assert "values[i]=waterfall_exaggerate(level(af_pixel_db(bins,b,half_bin)" in code
assert "palette_pixel(waterfall_exaggerate(CLAMP(p->rows[index].power[bin]" in code
assert "return waterfall_exaggerate(level(af_pixel_db(p->rows[index]" in code
assert "return waterfall_exaggerate(CLAMP(power/255." in code
print("PASS: AF/RF waterfall exaggeration persisted, 2D/Cairo 3D/OpenGL 3D")
