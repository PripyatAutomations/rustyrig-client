#!/usr/bin/env python3
"""Logger Settings: Normal stays useful without routine profiling chatter."""
from pathlib import Path
import re

source = (Path(__file__).resolve().parents[1] / "gtk/gtk.logview.c").read_text()

def preset(name):
    match = re.search(r'\{"' + re.escape(name) + r'",\s*"([^"]+)"', source)
    assert match, f"Missing Logger Settings profile {name}"
    return dict(rule.split(":", 1) for rule in match.group(1).split(","))

normal = preset("Normal")
assert normal["*"] == "info"
assert normal["profiling.*"] == "warn"
assert normal["profile.*"] == "warn"

verbose = preset("Profiling / performance")
assert verbose["profiling.*"] == "debug"
assert verbose["profile.*"] == "debug"

# Logger pattern matching chooses the longest matching subsystem filter.
def threshold(rules, subsystem):
    matches = []
    for pattern, level in rules.items():
        if pattern == "*" or subsystem == pattern.removesuffix(".*") or (
            pattern.endswith(".*") and subsystem.startswith(pattern[:-1])
        ) or pattern == subsystem:
            matches.append((len(pattern), level))
    return max(matches)[1]

for subsystem in ("profiling.audio", "profiling.gtk", "profile.media.rtp", "profile"):
    assert threshold(normal, subsystem) == "warn"
assert threshold(normal, "audio.engine") == "info"
assert threshold(verbose, "profiling.audio") == "debug"
print("PASS: Normal suppresses profiling INFO while profiling profile opts back in")
