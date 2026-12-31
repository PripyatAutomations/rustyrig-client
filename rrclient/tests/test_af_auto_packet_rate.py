#!/usr/bin/env python3
"""Opt-in AF Auto PCM packet-clock source contract (no build required)."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
code = (root / "rrclient/audio.blocks.c").read_text()

# Auto must use the stream packet clock, not a separate stream registry
# lookup that may describe a compatibility copy (e.g. local.sdr.A).
start = code.index("static unsigned util_feed_af(")
end = code.index("unsigned rr_audio_utility_feed_format_collect(", start)
feed = code[start:end]
assert "const gint packet_rate=(gint)format->sample_rate_hz;" in feed
assert "audio_modem_capture_source_rate(source)" not in feed
assert "g_atomic_int_get(&u->af_auto_packet_rate[lane])" in feed
assert "now_sec-last_high>3" in feed
assert "if (feed_left)" in feed
assert "if (feed_right)" in feed
assert 'Log(LOG_INFO,"audio.graph.rate"' in feed

# Rebinding a wire or switching between fixed/auto invalidates the chosen
# clock so a newly connected input never inherits the preceding one.
assert code.count("g_atomic_int_set(&u->af_auto_packet_rate[lane],0);") >= 2
assert "rr_af_spectrum_push_rate(id, pcm, frames, rate, 1);" in code
print("AF Auto PCM packet clock source contract: PASS")
