#!/usr/bin/env bash
# Regression guard: Local and Remote must use the same toolbar compositor.
set -euo pipefail
cd "$(dirname "$0")/../.."
python3 - <<'PY'
from pathlib import Path
local = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
remote = Path("rrclient/gtk/gtk.server-routing.c").read_text()
shared = Path("rrclient/gtk/gtk.graph-toolbar.shared.h").read_text()

def region(source, start, end):
    assert source.count(start) == 1, f"missing/duplicate {start}"
    return source.split(start, 1)[1].split(end, 1)[0]

local_toolbar = region(local, "GtkWidget *tools = rr_gtk_graph_toolbar_new();",
                       "/* Routing gesture help is available")
remote_toolbar = region(remote, "static void remote_host_editor_build(remote_host_tab_t *h) {",
                        "GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);")
for label, body in (("Local", local_toolbar), ("Remote", remote_toolbar)):
    assert body.count("rr_gtk_graph_toolbar_compose(") == 1, label
    assert body.count("rrui_gtk_patch_history_controls(") == 0, label
    assert ".files=" in body and ".settings=" in body and ".history=" in body, label
    assert ".page_menu=" in body and ".view=" in body, label
    # Hidden schematic-specific actions may be inserted separately; the
    # visible canonical controls must never have their own insertion order.
    for name in ("profiles_button", "copy_wiring", "auto_layout", "gear",
                 "history_button", "add_button", "find_button", "refresh_button",
                 "view_selector", "routing_logic_pages_combo", "pages_button",
                 "folder", "splices", "settings", "lock", "add", "find",
                 "refresh", "view", "pages"):
        assert not any("gtk_flow_box_insert(" in line and
                       ("," + name + ",") in line.replace(" ", "")
                       for line in body.splitlines()), (label, name)
assert ".lock=" not in local_toolbar
assert ".lock=lock" in remote_toolbar
assert shared.count("rrui_gtk_patch_history_controls(") == 1
assert "items->lock" in shared and "if(before[i])" in shared
print("PASS: Local and Remote use the same toolbar layout; lock is Remote-only")
PY
