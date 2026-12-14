#!/usr/bin/env python3
"""Source-level safeguards for modem live reconfiguration (no GTK dependency)."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
header = (root / "inc/rrclient/local.modem.h").read_text()
core = (root / "rrclient/local.modem.c").read_text()
gtk = (root / "rrclient/gtk/gtk.audio-routing.c").read_text()
script = (root / "rrclient/script.c").read_text()
assert "RR_LOCAL_MODEM_RECONFIGURE" in header
arm = core.split("req->action == RR_LOCAL_MODEM_RECONFIGURE", 1)[1].split(
    "req->action == RR_LOCAL_MODEM_SEND_TEXT", 1
)[0]
for guard in (
    "d->ptt_owned", "d->tx_running", "d->stream_active",
    "worker_path(req->engine)", "rr_modem_pcm_rate_compatible",
    "rr_modem_ui_mode_supported", "rr_modem_ui_value_allowed",
    "g_strlcpy(next.source, previous.source", "start_one(&next)",
    "start_one(&previous)", "next.tx_enabled = !strcmp",
):
    assert guard in arm, f"missing reconfigure safety condition: {guard}"
assert "rr_local_modem_request(&request);" in gtk
assert ".action = RR_LOCAL_MODEM_RECONFIGURE" in gtk
assert '"modem.configure", native_modem_configure' in script
assert '"modem.get", native_modem_get' in script
assert '"modem.get_config", native_modem_get_config' in script
assert '"modem.get_schema", native_modem_get_schema' in script
for guard in ("rrs_value_type(argv[1]) != RRS_DICT", 'rrs_value_field(config, "type")', 'rrs_value_field(config, mode_key)', 'rrs_value_field(config, value_key)', "rr_modem_ui_mode_supported", "rr_modem_ui_value_allowed", "!changed_type"):
    assert guard in script, f"missing named modem configuration guard: {guard}"
assert "rr_local_modem_get(" in script
assert "g_mutex_lock(&decoder_lock);" in core
assert ".action = RR_LOCAL_MODEM_RECONFIGURE" in script
assert "rr_modem_ui_mode_supported(schema, mode)" in script
assert "rr_modem_ui_value_allowed(schema, (unsigned)value)" in script
print("PASS: script and GTK use shared, guarded core modem restart")
