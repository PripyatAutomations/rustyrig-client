#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Non-destructive source-level coverage for opt-in PCM route proposals.
set -eu
cd "$(dirname "$0")/../.."
python3 - <<'PY'
from pathlib import Path
s = Path("rrclient/gtk/gtk.audio-routing.c").read_text()
proposals = s.split("static guint routing_pcm_suggestions(", 1)[1].split(
    "static gboolean routing_pcm_suggestion_at(", 1)[0]
draw = s.split("static void routing_pcm_suggestions_draw(", 1)[1].split(
    "static void routing_pcm_suggestion_accept(", 1)[0]
accept = s.split("static void routing_pcm_suggestion_accept(", 1)[1].split(
    "/* Resolve a local IC cable", 1)[0]
expected = [
    '"local.dsp0.mic.hq"',
    '"local.dsp0.mic.resample.lq"',
    '"local.dsp0.mic.lq"',
    '"local.mix.tx.lq"',
    '"local.mix.tx.hq"',
    '"local.mix.rx.lq"',
    '"local.mix.rx.hq"',
    '"local.dsp0.speaker.hq"',
    'room.audio.%s.transport.lq',
    'room.audio.%s.transport.hq',
    'room.audio.%s.rx',
]
for item in expected:
    assert item in proposals, item
assert "candidate->active_rx" in proposals
assert "available > 1 && !rx->active_rx" in proposals
assert "cairo_set_dash(cr, dots, 2, 0)" in draw
assert "CAIRO_LINE_CAP_ROUND" in draw
assert ".16, .78, .91" in draw and ".76, .38, .88" in draw
assert "rr_roomtx_request_bind_port(" in accept
assert "audio_request_mic_tx_channel(" in accept
assert "audio_request_tx_hq_mic_binding_channel(" in accept
assert "audio_request_mic_rate_edge_channel(" in accept
assert "audio_request_rx_stream_route(" in accept
assert "audio_request_device_mixer(" in accept
assert "routing_pcm_suggestion_accept(&suggested)" in s
assert "routing_pcm_suggestion_at(gx, gy, &suggested)" in s
assert 'gtk_label_new(\n         "Cable states:' in s
assert "PTT ACTIVE" in s
assert 'rr_roomtx_control_source(src->id, 1, controller, 64)' in s
roomtx = Path("rrclient/roomtx.c").read_text()
assert 'const bool transmitting = granted && g_atomic_int_get(&r->ptt_asserted) != 0;' in roomtx
assert 'const unsigned levels = (granted ? 1u : 0u) | (transmitting ? 2u : 0u);' in roomtx
assert "routing_pcm_suggestions_draw(cr);" in s
print("PASS: suggested PCM cables are preview-only until explicit acceptance")
PY
