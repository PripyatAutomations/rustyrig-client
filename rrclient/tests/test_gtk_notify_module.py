#!/usr/bin/env python3
"""Keep optional GTK desktop notifications out of builds without libnotify."""
from pathlib import Path
import re

root=Path(__file__).resolve().parents[1]
rules=(root/"rules.mk").read_text()
core=(root/"gtk/gtk.core.c").read_text()
decoders=(root/"gtk/gtk.decoders.c").read_text()
header=(root/"gtk/gtk.notify.h").read_text()
impl=(root/"gtk/gtk.notify.c").read_text()

# The provider object and compile-time call sites share one explicit feature
# contract. Disabled means no provider object and no references to its API.
assert 'ifeq (${USE_LIBNOTIFY},true)' in rules
assert "gtk_module_objs += gtk/gtk.notify.o" in rules
assert "pkg-config --exists libnotify" in rules
assert "GTK_CFLAGS += -DRR_GTK_HAS_LIBNOTIFY=1" in rules
assert "GTK_LDFLAGS += ${notify_ldflags}" in rules
# Signature input must be written by GNU make, not interpolated into
# shell single quotes: CFLAGS_RRCLI contains nested quoted macro values.
assert "GTK_BUILD_SIGNATURE_INPUT" in rules
assert "$(file >$(GTK_BUILD_SIGNATURE_INPUT)," in rules
assert "printf '%s\\n' '$(CC)' '$(CFLAGS)'" not in rules
debian_rules=(root.parent/"debian/rules").read_text()
assert "RRPK_OPT_NOTIFY" in debian_rules
assert "DEB_WITH_NOTIFY" in debian_rules
assert "USE_LIBNOTIFY=$(DEB_WITH_NOTIFY)" in debian_rules
assert "notify_cflags" in rules and "notify_ldflags" in rules
assert core.count("#ifdef RR_GTK_HAS_LIBNOTIFY") >= 2
assert "#ifdef RR_GTK_HAS_LIBNOTIFY" in decoders
assert "#ifdef RR_GTK_HAS_LIBNOTIFY" in header
assert "#include <libnotify/notify.h>" not in header

# Only the provider translation unit may include or call libnotify APIs.
for source in root.glob("gtk/*.[ch]"):
    if source.name == "gtk.notify.c":
        continue
    body=source.read_text(errors="replace")
    assert "libnotify/notify.h" not in body, source
    assert not re.search(r"\bnotify_(?:init|uninit|notification_)",body), source

assert "#include <libnotify/notify.h>" in impl
assert "notify_init(" in impl and "notify_notification_show(" in impl
assert "bool ui_notify_message(" in impl
assert "bool ui_notify_message(" not in header or "#ifdef RR_GTK_HAS_LIBNOTIFY" in header

# Incremental builds must invalidate GTK objects when optional flags change.
sig=rules.index("# GNU make does not notice changes to a recipe's compiler flags.")
assert "GTK_BUILD_SIGNATURE_FILE" in rules[sig:]
assert "USE_LIBNOTIFY" in rules[sig:]
assert "gtk_module_objs" in rules[sig:]
print("PASS: libnotify is a truly optional GTK backend")
