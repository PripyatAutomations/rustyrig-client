#!/usr/bin/env python3
"""Source-level regression: every reviewed decoder appears in Add Modem.

The dialog must show unavailable workers too, so an operator can see what
needs rebuilding/installation. This checks the common registry that feeds it,
not machine-specific installed binaries.
"""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[2]
descriptors = (root / "inc/rrclient/modem.capabilities.h").read_text()
routing = (root / "rrclient/gtk/gtk.audio-routing.c").read_text()
ui_descriptors = (root / "inc/rrclient/modem.ui.h").read_text()
entries = re.findall(
    r'\{\s*"([a-z][a-z0-9-]*)"\s*,\s*"(rrmodem-[a-z0-9-]+)"\s*,\s*RR_MODEM_CAP_RX',
    descriptors,
)
assert len(entries) >= 18, f"Expected >=18 registered modes, got {len(entries)}"
assert len({name for name, _ in entries}) == len(entries), "Duplicate engine IDs"
assert "rr_local_modem_registry_count()" in routing
assert re.search(r"if\s*\(\s*!rr_local_modem_registry_at\(i,\s*&item\)\s*\)\s*\{?\s*continue;", routing)
assert "[not installed]" in routing
assert "rr_local_modem_worker_available(selected)" in routing
assert re.search(r"GTK_RESPONSE_ACCEPT,\s*installed", routing)
for engine in ("acars", "modem73", "mercury", "data2g", "wefax", "sstv", "ft8", "time", "pi4", "rsid", "ifkp", "fsq",
               "contestia", "domino", "throb", "thor", "olivia", "psk"):
    assert engine in dict(entries), f"Missing decoder registration: {engine}"
    assert re.search(r'\{\s*"' + re.escape(engine) + r'"\s*,', ui_descriptors), f"Missing Add Modem options: {engine}"
# ACARS is a separate RX-only text worker, not a packet TNC or TX encoder.
acars = re.search(r'\{"acars",\s*"rrmodem-acars",\s*([^}]+)\}', descriptors)
assert acars and "RR_MODEM_CAP_NATIVE_PCM" in acars.group(1)
assert "RR_MODEM_CAP_TX_AUDIO" not in acars.group(1)
print(f"PASS: {len(entries)} registered decoder modes visible before install")

# Planned packet modem workers must never auto-advertise TX before PTT and
# receive/transmit PCM are implemented and hardware/regression tested.
for engine in ("modem73", "mercury", "data2g"):
    descriptor = re.search(r'\{"' + engine + r'",\s*"rrmodem-[a-z0-9-]+",\s*([^}]+)\}', descriptors)
    assert descriptor, f"Missing packet worker {engine}"
    assert "RR_MODEM_CAP_PACKET" in descriptor.group(1)
    assert "RR_MODEM_CAP_TX_AUDIO" not in descriptor.group(1), "Unsafe automatic TX capability"

# Non-shippable Python/Node/WASM bridges must not be in the registry.
for engine in ("fmlink", "mt63", "pskr", "psk8"):
    assert engine not in dict(entries), f"External runtime adapter {engine} is still shippable"
modem_core = (root / "rrclient/local.modem.c").read_text()
for runtime in ('g_find_program_in_path("python3")', 'g_find_program_in_path("node")',
                'RR_FLDIGI_WEB_PATH', 'RR_MT63_MODULE_PATH'):
    assert runtime not in modem_core, f"Non-shippable runtime remains: {runtime}"
