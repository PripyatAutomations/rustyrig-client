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
assert 'state->context_attempts++' in view
assert 'g_signal_connect_after(gpu,"realize"' in view
assert 'waterfall_gpu_context_check(GTK_GL_AREA(widget));' in view
assert 'offscreen ancestor=%s' in view
assert 'GDK backend=%s' in view
panel = (root / "rrclient/gtk/gtk.floating-panel.c").read_text()
chat = (root / "rrclient/gtk/gtk.chat.c").read_text()
assert 'if (!native_surface) {' in panel
assert 'face = p->panel_scale_wrapper;' in panel
assert 'return panel_new_internal(overlay, tabs, id, title, TRUE);' in panel
assert chat.count('rr_floating_panel_new_native(') == 3
assert 'state->frames++' in gpu
# The only OpenGL indicator is the right-side status/menu button.
assert window.count('rr_gl_indicator_new();') == 1
assert window.count('rr_gl_indicator_new(void)') == 1
assert window.count('gtk_debug_menu_button_new();') == 1
right = window.index('GtkWidget *toolbar_right = gtk_box_new')
debug = window.index('GtkWidget *debug_button = gtk_debug_menu_button_new();', right)
gl = window.index('GtkWidget *gl_button = rr_gl_indicator_new();', right)
minimize = window.index('gtk_box_pack_start(GTK_BOX(toolbar_right), minimize', right)
assert debug < gl < minimize
assert 'gtk_box_pack_start(GTK_BOX(rr_main_toolbar), debug_button' not in window
assert 'gtk_box_pack_start(GTK_BOX(toolbar_right), debug_button' in window
assert 'Re-Initialize OpenGL' in window
assert 'OpenGL Stats (Log tab)' in window
assert 'gtk_message_dialog_format_secondary_text' in window
print('waterfall OpenGL debugging source contracts: PASS')
