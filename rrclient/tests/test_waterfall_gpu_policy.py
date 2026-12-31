#!/usr/bin/env python3
"""Opt-in source contract for AF/RF waterfall GPU policy and history.

Run explicitly; not included in the normal build/CI.
"""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
spectrum = (root / "rrclient/gtk/gtk.spectrum.c").read_text()
gpu = (root / "rrclient/gtk/gtk.waterfall.gpu.h").read_text()

required = {
    "software fallback": "RR_WATERFALL_SOFTWARE",
    "hardware-only setting": "ui.waterfall.3d-require-gpu",
    "hardware-only helper": "waterfall_perspective_enabled(",
    "renderer status": 'Log(LOG_INFO,"gtk.waterfall"',
    "GL error log": "OpenGL context failed:",
    "AF/RF shared toggle": "waterfall_gpu_policy_menu()",
    "all-viewer refresh": "waterfall_queue_all_viewers();",
    "retained AF history": "#define HISTORY 1024",
    "retained RF history": "#define RF_HISTORY 1024",
    "2D fixed row pitch": "WATERFALL_TIME_ROW_PX",
    "3D fixed row pitch": "WATERFALL_3D_ROW_PX",
}
for name, token in required.items():
    assert token in spectrum, f"missing {name}: {token}"
assert spectrum.count("gtk_menu_shell_append(GTK_MENU_SHELL(menu),waterfall_gpu_policy_menu());") == 2
assert spectrum.count("const gboolean gpu=waterfall_perspective_enabled(") == 2
assert "glFinish();" in spectrum and "gpu_frames%12" in spectrum
# GtkGLArea must initialize before an FFT result or 3D preference can
# short-circuit the render callback. A disabled auto-render flag leaves
# GPU-only 3D stuck at 2D until some unrelated event queues a GL frame.
assert "gtk_gl_area_set_auto_render(GTK_GL_AREA(gpu),TRUE);" in spectrum
assert "gtk_gl_area_set_auto_render(GTK_GL_AREA(gpu),FALSE);" not in spectrum
gl_render = spectrum[spectrum.index("static gboolean waterfall_gpu_render(GtkGLArea *area,GdkGLContext *context,\n"): ]
gl_render = gl_render[gl_render.index("   if(gtk_gl_area_get_error(area))"):]
assert gl_render.index("rr_wf_gl_init(area,state)") < gl_render.index("if(is_rf) {")
assert "gtk_widget_queue_draw(drawing);" in gl_render

for name, token in {
    "hardware renderer log": "GPU/OpenGL 3.2 active",
    "software fallback log": "CPU/Cairo fallback",
    "reused FFT columns": "double levels[257];",
    "one sample per frequency column": "levels[i]=CLAMP(scene->sample(",
}.items():
    assert token in gpu, f"missing {name}: {token}"
assert "scene->sample(scene->source,(unsigned)age,i+1,columns)" not in gpu
print("waterfall source contracts: PASS")
