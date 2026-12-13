#!/usr/bin/env python3
"""Check advertised Multimon modes match the core allowlist; no TX escalation."""
from pathlib import Path
import re

routing = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
core = Path("rrclient/local.modem.c").read_text()
registry = Path("inc/rrclient/modem.capabilities.h").read_text()
m = re.search(r'\{"multimon", "([^"]+)", 0\}', routing)
assert m, "Routing multimon presets missing"
ui = set(m.group(1).split("|"))
a = core.index("static bool multimon_mode_supported(")
b = core.index("static bool rtty_mode_supported(", a)
allowed = set(re.findall(r'"([A-Z0-9_]+)"', core[a:b]))
assert ui == allowed, f"Multimon mode mismatch: UI only={sorted(ui-allowed)} core only={sorted(allowed-ui)}"
assert {"POCSAG", "FLEX", "EAS", "AFSK1200", "AFSK2400", "TONES", "MORSE_CW"} <= ui
desc = re.search(r'\{"multimon", "rrmodem-multimon", ([^}]+)\}', registry)
assert desc, "Multimon descriptor missing"
assert "RR_MODEM_CAP_RX" in desc.group(1)
assert "RR_MODEM_CAP_TX_AUDIO" not in desc.group(1), "Unsafe Multimon transmit capability"
print(f"PASS: all {len(ui)} existing Multimon RX demodulators available from Routing, no TX")
