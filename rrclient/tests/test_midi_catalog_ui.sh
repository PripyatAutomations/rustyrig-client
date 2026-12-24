#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# The same signed catalog powers Explorer and Remote Routing MIDI pickers.
grep -Fq '"midi-device"' rrclient/gtk/gtk.catalog.inventory.c
grep -Fq '"MIDI Devices"' rrclient/gtk/gtk.catalog.view.c
grep -Fq 'gtk_resources_foreach_midi_device(' rrclient/gtk/gtk.catalog.c
grep -Fq 'resource_local_midi_update();' rrclient/gtk/gtk.catalog.local.c
# Both Local Routing and SrvRouting expose the device administration dialog.
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.audio-routing.c
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.server-routing.c
grep -Fq '"midi-bind"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-remove"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-list"' rrclient/gtk/gtk.server-midi.inc
grep -Fq 'rr_gtk_mdi_dialog_run' rrclient/gtk/gtk.server-midi.inc
grep -Fq 'rrclient_database_setting_foreach_prefix("midi.device."' rrclient/gtk/gtk.audio-routing.c
# No MIDI device mapping may create a PTT or hidden graph route.
! grep -Eq '(media_local_tx|rr_audio_graph_port_connect|set_ptt)' rrclient/gtk/gtk.server-midi.inc
# Runtime consumes explicit saved source blocks and uses the core event domain.
grep -Fq '#include "audio.midi.inc"' rrclient/audio.c
grep -Fq 'audio_midi_start();' rrclient/audio.c
grep -Fq 'audio_midi_stop();' rrclient/audio.c
grep -Fq 'g_source_attach(midi_timer, rrclient_core_context())' rrclient/audio.midi.inc
grep -Fq 'midi_release_note_gates(p, e->channel);' rrclient/audio.midi.inc
grep -Fq 'rr_midi_cc_apply(' rrclient/audio.midi.inc
grep -Fq 'rr_midi_button_apply(' rrclient/audio.midi.inc
grep -Fq '"MIDI CV Output…"' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'RRCLIENT_MIDI_WIDGET,routing_midi_widget_event,NULL,"gtk"' rrclient/gtk/gtk.audio-routing.c
! grep -Eq '(media_local_tx|set_ptt)' rrclient/audio.midi.inc
echo 'PASS: rrclient MIDI administration and explicit core/graph adapter wiring'
