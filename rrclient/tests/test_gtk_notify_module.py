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

print("PASS: GTK libnotify calls only compile with the linked optional object")
