#!/usr/bin/env python3
"""Prevent GTK module dlopen failures from inconsistent optional libnotify guards."""
from pathlib import Path

root=Path(__file__).resolve().parents[1]
rules=(root/"rules.mk").read_text()
core=(root/"gtk/gtk.core.c").read_text()
header=(root/"gtk/gtk.core.h").read_text()
impl=(root/"gtk/gtk.notify.c").read_text()

# Only the branch that adds gtk.notify.o may enable its callers. The generic
# build_config.h USE_LIBNOTIFY macro is not a reliable module-link contract.
assert "gtk_module_objs += gtk/gtk.notify.o" in rules
assert "Always link the GTK notification provider" in rules
assert "GTK_CFLAGS += -DRR_GTK_HAS_LIBNOTIFY=1" in rules
assert 'ifeq (${USE_LIBNOTIFY},true)' in rules
assert "notify_ldflags" in rules and "${notify_ldflags}" in rules
assert "unresolved ui_notify_message" in rules
assert "nm -D --undefined-only $@" in rules
assert "#ifdef USE_LIBNOTIFY" not in core
assert "#ifdef USE_LIBNOTIFY" not in header
assert core.count("#ifdef RR_GTK_HAS_LIBNOTIFY") == 2
assert "#ifdef RR_GTK_HAS_LIBNOTIFY" in header
assert "bool ui_notify_message(" in impl
assert "#ifdef RR_GTK_HAS_LIBNOTIFY" in impl
assert "no-op stub" in rules
assert "return false;" in impl

print("PASS: GTK libnotify calls only compile with the linked optional object")

# Incremental builds must invalidate module objects when feature flags change.
sig=rules.index("# GNU make does not notice changes to a recipe's compiler flags.")
ld=rules.index("GTK_LDFLAGS :=")
assert sig > ld, "GTK signature must include finalized link flags"
assert "GTK_BUILD_SIGNATURE_FILE" in rules[sig:]
assert "rm -f $(gtk_module_real_objs) $(gtk_module)" in rules[sig:]
assert "grep -Eq ' ui_notify_message$'" in rules

# Make recipes must not contain unescaped shell end anchors or duplicate checks.
link=rules[rules.index('${gtk_module}:'):rules.index('${BUILD_DIR}/rrclient/%.o:')]
assert link.count("ui_notify_message") == 2  # one command plus its diagnostic
assert "grep -Fq ' ui_notify_message'" in link
assert "ui_notify_message$'" not in link
assert 'rrui_gtk_schematic_draw)$$' in link

notify_h=(root/"gtk/gtk.notify.h").read_text()
decoders=(root/"gtk/gtk.decoders.c").read_text()
assert "RR_UI_NOTIFY_URGENCY_NORMAL" in notify_h
assert "NOTIFY_URGENCY_NORMAL" not in decoders
assert "RR_UI_NOTIFY_URGENCY_NORMAL" in decoders
assert "#include <libnotify/notify.h>" not in notify_h

# All libnotify API usage stays in the one optional backend translation unit.
notify_c=(root/"gtk/gtk.notify.c").read_text()
for forbidden in ("notify_init(", "notify_uninit(", "notify_notification_"):
    assert forbidden not in decoders
    assert forbidden not in core
import re
assert not re.search(r"(?<!RR_UI_)NOTIFY_URGENCY_NORMAL",decoders)
assert not re.search(r"(?<!RR_UI_)NOTIFY_URGENCY_NORMAL",core)
assert "#ifdef RR_GTK_HAS_LIBNOTIFY" in notify_c
assert notify_c.index("#ifdef RR_GTK_HAS_LIBNOTIFY") < notify_c.index("notify_init(")
assert "#else" in notify_c and "bool ui_notify_message(" in notify_c
