#!/usr/bin/env python3
"""Routing RTTY modes must agree exactly with the guarded core launcher."""
from pathlib import Path
import re

ui = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
core = Path("rrclient/local.modem.c").read_text()
m = re.search(r'\{"rtty", "([^"]+)", 2125\}', ui)
assert m, "RTTY modem picker missing"
present = set(m.group(1).split("|"))
start = core.index("static bool rtty_mode_supported(")
stop = core.index("   if (!mode)", start)
allowed = set(re.findall(r'"([0-9R-]+)"', core[start:stop]))
assert present == allowed, f"Mode mismatch {sorted(present ^ allowed)}"
expected = {f"{speed}{shift}{direction}"
            for speed in (45, 50, 75, 100, 110, 150)
            for shift in ("", "-425", "-850")
            for direction in ("", "R")}
assert present == expected, f"Missing RTTY speed/shift variants: {sorted(expected-present)}"
print(f"PASS: {len(present)} valid RTTY RX presets and accurate picker")
