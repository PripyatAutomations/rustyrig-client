#!/usr/bin/env python3
"""Ensure Routing exposes every implemented DominoEX, THOR and Throb RX polarity."""
from pathlib import Path
import re

routing = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
source = Path("rrclient/local.modem.c").read_text()
for engine in ("domino", "thor", "throb"):
    match = re.search(r'\{"' + engine + r'", "([^"]+)", 1500\}', routing)
    assert match, f"{engine}: missing presets"
    presets = set(match.group(1).split("|"))
    start = source.index(f'}} else if (!strcmp(engine, "{engine}"))')
    block = source[start:source.find('};', start) + 2]
    supported = set(re.findall(r'"((?:DOMINOEX|THOR|THROB|THROBX)[0-9]+R?)"', block))
    assert presets == supported, f"{engine}: UI/worker mismatch {sorted(presets ^ supported)}"
    assert all(name + "R" in presets for name in presets if not name.endswith("R"))
    print(f"PASS: {engine} {len(presets)} exact RX polarity presets")
