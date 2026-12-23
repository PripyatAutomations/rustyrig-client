#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Verify every exported ALSA PCM has an explicit and correctly directed name.
set -eu
cd "$(dirname "$0")/../.."
python3 - <<'PY'
from pathlib import Path
text = Path("packaging/95-rrclient-vrig.conf").read_text()
for i in range(8):
    legacy = f"pcm.rrclient-vrig{i} {{"
    rx = f"pcm.rrclient-vrig{i}-rx {{"
    tx = f"pcm.rrclient-vrig{i}-tx {{"
    assert text.count(legacy) == 1, legacy
    assert text.count(rx) == 1, rx
    assert text.count(tx) == 1, tx
    combined = text.split(legacy, 1)[1].split("\n}\n", 1)[0]
    capture = text.split(rx, 1)[1].split("\n}\n", 1)[0]
    playback = text.split(tx, 1)[1].split("\n}\n", 1)[0]
    assert "type asym" in combined and "show off" in combined
    assert f'device "rrclient-vrig{i}-rx"' in capture
    assert f'device "rrclient-vrig{i}-tx"' in playback
    assert "show on" in capture and "show on" in playback
print("PASS: directional virtual rig ALSA device aliases 0..7")
PY
