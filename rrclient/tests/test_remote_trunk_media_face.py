#!/usr/bin/env python3
"""Source contract: Remote Trunk UI must distinguish requested PCM from live media."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] / "gtk/gtk.server-routing.c").read_text()

# The canonical profile parser validates the saved caps before they are
# displayed or exposed as PCM sockets. Never infer a working media stream.
assert 'const gboolean profile_valid=!remote_pair ||' in source
assert 'rr_remote_audio_profile_from_trunk(addon,&audio_profile);' in source
assert 'const gboolean media_selected=remote_pair && profile_valid &&' in source
assert '" · INVALID AUDIO PROFILE"' in source
assert '" · codec and wiring agreed; media inactive"' in source
assert '" · PCM peer lane unwired"' in source
assert '!strcmp(comma,"unwired")?5u:0u' in source
assert '" · CODEC MISMATCH"' in source
assert '"Audio: OFF (MESSAGE only)"' in source
assert '"Audio requested: %s · %u Hz · %s · raw %.1f kbit/s per direction"' in source
assert '"Audio requested: %s · %u Hz · %s · codec bitrate unobserved"' in source
assert '(double)audio_profile.rate_hz *' in source
assert '(double)audio_profile.channels * 16./1000.' in source
assert 'const guint pcm_channels=remote_pair &&' in source
assert 'media_selected?audio_profile.channels:0u;' in source
assert 'g_free(media_caps);' in source
print("PASS: remote trunk requested media caps and honest stream status")
