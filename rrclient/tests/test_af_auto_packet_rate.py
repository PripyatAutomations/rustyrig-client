#!/usr/bin/env python3
"""AF and native Auto clock contracts; no build required."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
code = (root / "rrclient/audio.blocks.c").read_text()
audio = (root / "rrclient/audio.c").read_text()
feed = code[code.index("static unsigned util_feed_af("):
            code.index("unsigned rr_audio_utility_feed_format_collect(")]
assert "const gint packet_rate=(gint)format->sample_rate_hz;" in feed
assert "g_atomic_int_exchange(&u->af_auto_packet_rate[lane], packet_rate)" in feed
assert "af_auto_last_high_sec" not in code
assert "audio_modem_capture_source_rate(source)" not in feed
assert "if (feed_left)" in feed and "if (feed_right)" in feed
assert "rr_af_spectrum_push_rate(id, pcm, frames, rate, 1);" in code
assert "kind[0]==RR_UTILITY_AF_VIEW" in code
assert 'if(automatic)util_save(slot,"rate","auto")' in code
assert "out->rate_hz = left > 0" in code
assert "static void util_auto_reconcile(void)" in code
assert "util_auto_reconcile();" in code
assert "g_atomic_int_set(&u->auto_input_packet_rate, (gint)format->sample_rate_hz)" in code
assert "selected!=i+1" in code
assert "view.kind==RR_UTILITY_AF_VIEW" in audio
print("AF and native Auto clock contracts: PASS")
