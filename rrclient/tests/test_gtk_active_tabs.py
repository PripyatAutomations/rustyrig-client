#!/usr/bin/env python3
"""Guard GTK main toolbar's active notebook page indicator."""
from pathlib import Path
root=Path(__file__).resolve().parents[1]/"gtk"
window=(root/"gtk.window.c").read_text()
tabs=(root/"gtk.tabs.c").read_text()
start=window.index("static void main_toolbar_page_highlight(")
end=window.index("/* The switch-page emission",start)
highlight=window[start:end]
assert 'page==admin_tab' in highlight
assert 'page==config_tab' in highlight
assert 'gtk_style_context_add_class(style,"rr-active-page")' in highlight
assert 'gtk_style_context_remove_class(style,"rr-active-page")' in highlight
assert 'main_toolbar_page_highlight(page);' in window
assert 'g_object_set_data(G_OBJECT(button),"rr-main-tool"' in window
assert ".rr-main-toolbar button.rr-active-page" in window
colors=tabs[tabs.index("static void tab_apply_color("):
            tabs.index("static void tab_native_color(")]
assert 'tab_server_color(notebook, server) : NULL' in colors
assert 'button.tab:checked' in colors
assert 'inset 0 -3px #9ad3f4' in colors
assert 'button:checked {background-color:rgb(' in colors
print("PASS: notebook-driven toolbar highlight and selected local/server tab styles")
