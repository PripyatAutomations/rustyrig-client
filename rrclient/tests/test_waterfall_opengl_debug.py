#!/usr/bin/env python3
"""Source contracts for waterfall OpenGL build/runtime diagnostics."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
rules = (root / "rrclient/rules.mk").read_text()
view = (root / "rrclient/gtk/gtk.spectrum.c").read_text()
gpu = (root / "rrclient/gtk/gtk.waterfall.gpu.h").read_text()
window = (root / "rrclient/gtk/gtk.window.c").read_text()
header = (root / "rrclient/gtk/gtk.spectrum.h").read_text()

assert 'USE_OPENGL ?= true' in rules
assert 'pkg-config --exists epoxy' in rules
assert '-DRR_WATERFALL_GPU_GL=1' in rules
assert 'char *rr_gtk_waterfall_gl_stats(void);' in header
assert 'void rr_gtk_waterfall_gl_reinitialize(void);' in header
assert 'OpenGL compiled=yes libepoxy=yes' in view
assert 'OpenGL compiled=no' in view
assert 'gtk_gl_area_set_error(GTK_GL_AREA(area),NULL);' in view
assert 'state->failed=FALSE;' in view
assert 'waterfall_gpu_queue(drawing);' in view
assert 'state->init_attempts++' in gpu
assert 'state->frames++' in gpu
assert 'rr_debug_menu_with_gl()' in window
assert 'Re-Initialize OpenGL' in window
assert 'OpenGL Stats (Log tab)' in window
assert 'gtk_message_dialog_format_secondary_text' in window
print('waterfall OpenGL debugging source contracts: PASS')
