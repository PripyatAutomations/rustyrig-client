#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# New preference does not inherit legacy configs which defaulted to mute.
grep -Fq '"audio.hear-own-transmissions", "true"' rrclient/defconfig.c
grep -Fq 'cfg_get_bool("audio.hear-own-transmissions", true)' rrclient/audio.c
grep -Fq '!strcmp(def->key, "audio.mute-talkback")' rrclient/gtk/gtk.file-editor.config.c
# Runtime gate applies only to listener mixers, never the TX/decoder source.
grep -Fq 'rr_audio_engine_stream_mute(rx_engine, source, listener_mute)' rrclient/audio.c
grep -Fq 'rr_audio_engine_stream_mute(hq_engine, source, listener_mute)' rrclient/audio.c
grep -Fq 'rr_audio_engine_stream_mute(tx_engine, source, source_mute)' rrclient/audio.c
grep -Fq 'audio_pcm_publish_subscribers(id, interleaved, frames, &source_format)' rrclient/audio.c
grep -Fq 'audio_talkback_monitor_muted(id)' rrclient/audio.c
# The visible control wire must be PTT-confirmed and per room/VFO.
grep -Fq 'RR_AUDIO_TALKBACK_MONITOR_MUTE_SOCKET' rrclient/audio.c
grep -Fq 'rrclient_media_rx_ptt_confirmed(route->uuid)' rrclient/audio.c
grep -Fq 'audio_room_monitor_ptt_changed(rrclient_connection_context()' rrclient/media.c
echo 'PASS: default-on talkback preference gates only monitor PCM'
